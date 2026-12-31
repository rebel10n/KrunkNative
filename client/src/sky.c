// Krunker v7.1.4 sky dome port (src/libs/SkyDome.js + render.js init/render).
//
// JS reference:
//   if (map.skyDome && mode && mode.skyCol == null) skyDome = SkyDome.fromConfig(map, render)
//   SphereGeometry(50, 32, 16), BackSide, depthWrite false, transparent, colour #ffffff, in the
//   backgroundScene (no lights, no fog), drawn first each frame at the camera position.
//   Material: MeshBasicMaterial, or StrippedLambertMaterial with an emissive colour when
//   skyDomeTex && (skyDomeEmisTex ? #ffffff : skyDomeEmis unless #000000): with no light in the
//   background scene only the emissive part shows.
//   map: skyDomeTex ? (skyDomeTexA ? "<id>/texture" (user asset) : "sky_6") : none, scrolled by
//   skyDomeMovT / 1e6 per ms along skyDomeMovD (0: u); emissiveMap "<skyDomeEmisTex>/texture",
//   else "<src>_e".
//   the gradient getGradient(uv): mix(mix(col2, col1, v / 0.5), mix(col1, col0, (v - 0.5) / 0.5),
//   step(0.5, v)) with v the sphere's uv.y (1 at the top). v7 multiplied it after tone mapping and
//   output encoding (onBeforeCompile); v10.0.3 sets it as the material's outputNode
//   (deob-10.0.3.js:108785-108793), so it is tone mapped after, and there is no output encoding
//   (ColorManagement off, assets/shaders/basic.frag). v10.0.3's sky dome also passes the emissive
//   texture as an asset (`asset: true`, deob:223062-223064, the "checkered sky" fix): KN always
//   loaded skyDomeEmisTex from user-assets/<id>/texture.png, so the fix needs no change here.
// The ENVIRONMENT_ZONE records carry the same keys (map_environment.c reloads the dome).
#include <gl.h>
#include <client.h>
#include <sky.h>
#include <render_settings.h>
#include <rt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKY_RADIUS 50.0f
#define SKY_WIDTH_SEGMENTS 32
#define SKY_HEIGHT_SEGMENTS 16
#define SKY_VERTEX_FLOATS 5 // position(3) + uv(2)
#define SKY_EMISSIVE_TEXTURE_UNIT 2

typedef struct {
    int enabled;
    int textured;
    unsigned int texture;
    int emissive;          // StrippedLambert: only emissive * emissiveMap shows
    vec3 emissive_color;
    unsigned int emissive_texture;
    int mov_dir;      // skyDomeMovD: 0 scrolls U, anything else scrolls V
    float mov_speed;  // skyDomeMovT / 1e6 (offset per millisecond)
    float tex_offset;
    vec3 stops[3];

    unsigned int program;
    unsigned int vao;
    unsigned int vbo;
    unsigned int ebo;
    int index_count;
    int uniforms_dirty;
} SkyDome;

static SkyDome sky;

// COLORS.skyDome (src/data/colors.js).
static const char *const sky_default_colors[3] = {"#74a4b9", "#dce8ed", "#dce8ed"};

// `new THREE.Color(value || COLORS.skyDome[i])`: a falsy value (absent, 0, "") falls back.
static vec3 sky_color_or_default(const cJSON *json, const int index) {
    vec4 color = {1.0f, 1.0f, 1.0f, 1.0f};

    if (cJSON_IsNumber(json) && cJSON_GetNumberValue(json) != 0) {
        color = hex_to_vec((int) cJSON_GetNumberValue(json));
    } else if (cJSON_IsString(json) && cJSON_GetStringValue(json)[0]) {
        parse_hex_color(cJSON_GetStringValue(json), &color);
    } else {
        parse_hex_color(sky_default_colors[index], &color);
    }

    return (vec3) {color.x, color.y, color.z};
}

static int json_truthy(const cJSON *json) {
    if (!json || cJSON_IsNull(json) || cJSON_IsFalse(json)) return 0;
    if (cJSON_IsNumber(json)) return cJSON_GetNumberValue(json) != 0;
    if (cJSON_IsString(json)) return cJSON_GetStringValue(json)[0] != 0;
    return 1;
}

// parseInt(value || 0) of an asset id ("12345" or "12345e"), 0 none
static int sky_asset_id(const cJSON *json) {
    if (cJSON_IsNumber(json)) return (int) cJSON_GetNumberValue(json);
    if (cJSON_IsString(json)) return atoi(cJSON_GetStringValue(json));
    return 0;
}

// THREE.SphereGeometry(50, 32, 16): rows from the top pole, u = ix / 32 (+-0.5 / 32 at the
// poles), v = 1 - iy / 16.
static void sky_build_geometry(void) {
    if (sky.vao && sky.index_count > 0) return; // static unit-topology sphere: reuse across map/zone loads
    const int row = SKY_WIDTH_SEGMENTS + 1;
    const int vertex_count = row * (SKY_HEIGHT_SEGMENTS + 1);
    float *vertices = malloc(sizeof(float) * SKY_VERTEX_FLOATS * vertex_count);
    unsigned int *indices = malloc(sizeof(unsigned int) * SKY_WIDTH_SEGMENTS * SKY_HEIGHT_SEGMENTS * 6);

    if (!vertices || !indices) {
        free(vertices);
        free(indices);
        return;
    }

    for (int iy = 0; iy <= SKY_HEIGHT_SEGMENTS; iy++) {
        const float v = (float) iy / SKY_HEIGHT_SEGMENTS;
        float u_offset = 0.0f;
        if (iy == 0) u_offset = 0.5f / SKY_WIDTH_SEGMENTS;
        else if (iy == SKY_HEIGHT_SEGMENTS) u_offset = -0.5f / SKY_WIDTH_SEGMENTS;

        for (int ix = 0; ix <= SKY_WIDTH_SEGMENTS; ix++) {
            const float u = (float) ix / SKY_WIDTH_SEGMENTS;
            const float phi = u * 2.0f * (float) M_PI;
            const float theta = v * (float) M_PI;
            float *out = &vertices[(iy * row + ix) * SKY_VERTEX_FLOATS];

            out[0] = -SKY_RADIUS * cosf(phi) * sinf(theta);
            out[1] = SKY_RADIUS * cosf(theta);
            out[2] = SKY_RADIUS * sinf(phi) * sinf(theta);
            out[3] = u + u_offset;
            out[4] = 1.0f - v;
        }
    }

    int index_count = 0;
    for (int iy = 0; iy < SKY_HEIGHT_SEGMENTS; iy++) {
        for (int ix = 0; ix < SKY_WIDTH_SEGMENTS; ix++) {
            const unsigned int a = iy * row + ix + 1;
            const unsigned int b = iy * row + ix;
            const unsigned int c = (iy + 1) * row + ix;
            const unsigned int d = (iy + 1) * row + ix + 1;

            if (iy != 0) {
                indices[index_count++] = a;
                indices[index_count++] = b;
                indices[index_count++] = d;
            }
            if (iy != SKY_HEIGHT_SEGMENTS - 1) {
                indices[index_count++] = b;
                indices[index_count++] = c;
                indices[index_count++] = d;
            }
        }
    }

    if (!sky.vao) {
        glGenVertexArrays(1, &sky.vao);
        glGenBuffers(1, &sky.vbo);
        glGenBuffers(1, &sky.ebo);
    }

    glBindVertexArray(sky.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sky.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof(float) * SKY_VERTEX_FLOATS * vertex_count), vertices, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sky.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) (sizeof(unsigned int) * index_count), indices, GL_STATIC_DRAW);

    const GLsizei stride = sizeof(float) * SKY_VERTEX_FLOATS;
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *) 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void *) (sizeof(float) * 3));
    glDisableVertexAttribArray(2);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    sky.index_count = index_count;

    free(vertices);
    free(indices);
}

static unsigned int sky_texture(const char *relative) {
    char *path = concat(assets_path(), relative);
    if (!path) return 0;
    const char *const wait[] = {path};
    asset_prefetch_wait(wait, 1); // natively: a user asset being downloaded (asset_fetch.h)
    FILE *f = ensure_asset_file(path) ? fopen(path, "rb") : NULL;
    unsigned int texture = 0;
    if (f) {
        fclose(f);
        texture = load_texture(path); // cached by path; owned by the texture cache
    } else if (asset_prefetch(path) == 0) {
        texture = load_texture(path); // still downloading: its placeholder, filled when it arrives
    } else {
        texture = texture_checker(); // missing: the checker, as a map texture (not a flat sky)
    }
    free(path);
    return texture;
}

unsigned int sky_texture_id(void) {
    return sky.textured ? sky.texture : 0;
}

void sky_load(const cJSON *map_raw) {
    sky.enabled = 0;
    sky.textured = 0;
    sky.emissive = 0;
    sky.emissive_texture = 0;
    sky.tex_offset = 0.0f;
    sky.mov_speed = 0.0f;
    sky.mov_dir = 0;

    if (!map_raw || !json_truthy(cJSON_GetObjectItem(map_raw, "skyDome"))) return;

    if (!sky.program) {
        char *vert = concat(assets_path(), "shaders/sky.vert");
        char *frag = concat(assets_path(), "shaders/sky.frag");
        sky.program = shader_compile(vert, frag);
        free(vert);
        free(frag);
        if (!sky.program) return;
    }

    sky.stops[0] = sky_color_or_default(cJSON_GetObjectItem(map_raw, "skyDomeCol0"), 0);
    sky.stops[1] = sky_color_or_default(cJSON_GetObjectItem(map_raw, "skyDomeCol1"), 1);
    sky.stops[2] = sky_color_or_default(cJSON_GetObjectItem(map_raw, "skyDomeCol2"), 2);

    if (json_truthy(cJSON_GetObjectItem(map_raw, "skyDomeTex"))) {
        char src[64], relative[96];
        const int asset = sky_asset_id(cJSON_GetObjectItem(map_raw, "skyDomeTexA"));
        if (asset) snprintf(src, sizeof(src), "user-assets/%d/texture", asset);
        else snprintf(src, sizeof(src), "textures/sky_6");
        snprintf(relative, sizeof(relative), "%s.png", src);
        sky.texture = sky_texture(relative);
        sky.textured = sky.texture != 0;

        // emissive: skyDomeEmisTex ? #ffffff : skyDomeEmis (not #000000)
        const int emis_tex = sky_asset_id(cJSON_GetObjectItem(map_raw, "skyDomeEmisTex"));
        const cJSON *emis = cJSON_GetObjectItem(map_raw, "skyDomeEmis");
        vec4 emissive = {0.0f, 0.0f, 0.0f, 1.0f};
        int has_emissive = 0;
        if (emis_tex) {
            emissive = (vec4) {1.0f, 1.0f, 1.0f, 1.0f};
            has_emissive = 1;
        } else if (cJSON_IsString(emis) && cJSON_GetStringValue(emis)[0] && strcmp(cJSON_GetStringValue(emis), "#000000")) {
            parse_hex_color(cJSON_GetStringValue(emis), &emissive);
            has_emissive = 1;
        }
        if (has_emissive) {
            sky.emissive = 1;
            sky.emissive_color = (vec3) {emissive.x, emissive.y, emissive.z};
            if (emis_tex) snprintf(relative, sizeof(relative), "user-assets/%d/texture.png", emis_tex);
            else snprintf(relative, sizeof(relative), "%s_e.png", src);
            sky.emissive_texture = sky_texture(relative);
        }

        // movT: D != null && D / 1000000 ; movD: skyDomeMovD (0 / absent = U axis).
        const cJSON *mov_t = cJSON_GetObjectItem(map_raw, "skyDomeMovT");
        const cJSON *mov_d = cJSON_GetObjectItem(map_raw, "skyDomeMovD");
        if (cJSON_IsNumber(mov_t)) sky.mov_speed = (float) cJSON_GetNumberValue(mov_t) / 1000000.0f;
        if (cJSON_IsNumber(mov_d)) sky.mov_dir = (int) cJSON_GetNumberValue(mov_d);
    }

    sky_build_geometry();
    sky.uniforms_dirty = 1;
    sky.enabled = sky.index_count > 0;
}

int sky_dome_gradient(vec3 stops[3]) {
    if (!sky.enabled) return 0;
    if (sky.textured) return -1;
    for (int i = 0; i < 3; i++) stops[i] = sky.stops[i];
    return 1;
}

void sky_tick(const float delta) {
    sky_physical_frame(delta); // Box Office physical sky constants (sky_physical.c; nothing while rtSky is off)
    // render.js render(): movTextures only advance while the textureAnim setting is on.
    if (!sky.enabled || !sky.textured || sky.mov_speed == 0.0f || !client_render_settings()->texture_anim) return;
    sky.tex_offset = fmodf(sky.tex_offset + sky.mov_speed * delta, 1.0f);
}

void sky_render(Camera *camera) {
    if (sky_physical_is_deferred()) {
        sky_physical_prepare(camera);
        return;
    }
    if (sky_physical_render(camera)) return; // Box Office rtSky replaces the dome / clear colour (sky_physical.c)
    if (!sky.enabled) return;

    int viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    camera_update_projection_matrix(camera, (float) viewport[2] / (float) viewport[3]);
    camera_update_world_inverse_matrix(camera);

    const float transform[16] = {
        1.0f, 0.0f, 0.0f, camera->position.x,
        0.0f, 1.0f, 0.0f, camera->position.y,
        0.0f, 0.0f, 1.0f, camera->position.z,
        0.0f, 0.0f, 0.0f, 1.0f,
    };

    glUseProgram(sky.program);
    g_active_shader = sky.program;

    // Cache uniform locations per program to avoid 17 WebGL glGetUniformLocation() calls every frame.
    static unsigned int u_prog;
    static int u_transform, u_cam_inv, u_cam_proj, u_tex_off, u_use_tex, u_tex, u_emissive_mode, u_emissive_col,
               u_use_emissive_map, u_emissive_map, u_first_col, u_mid_col, u_end_col, u_tone_map, u_tone_exp, u_cine_exp;
    static int dyn_valid, last_tone_map;
    static float last_off_x, last_off_y, last_tone_exp, last_cine_exp;
    if (u_prog != sky.program) {
        u_prog = sky.program;
        u_transform = glGetUniformLocation(sky.program, "transform");
        u_cam_inv = glGetUniformLocation(sky.program, "camera_world_inverse");
        u_cam_proj = glGetUniformLocation(sky.program, "camera_projection");
        u_tex_off = glGetUniformLocation(sky.program, "tex_offset");
        u_use_tex = glGetUniformLocation(sky.program, "use_texture");
        u_tex = glGetUniformLocation(sky.program, "tex");
        u_emissive_mode = glGetUniformLocation(sky.program, "emissive_mode");
        u_emissive_col = glGetUniformLocation(sky.program, "emissive_color");
        u_use_emissive_map = glGetUniformLocation(sky.program, "use_emissive_map");
        u_emissive_map = glGetUniformLocation(sky.program, "emissive_map");
        u_first_col = glGetUniformLocation(sky.program, "first_color");
        u_mid_col = glGetUniformLocation(sky.program, "middle_color");
        u_end_col = glGetUniformLocation(sky.program, "end_color");
        u_tone_map = glGetUniformLocation(sky.program, "tone_mapping");
        u_tone_exp = glGetUniformLocation(sky.program, "tone_mapping_exposure");
        u_cine_exp = glGetUniformLocation(sky.program, "cine_exposure");
        sky.uniforms_dirty = 1;
        dyn_valid = 0;
    }

    glUniformMatrix4fv(u_transform, 1, GL_TRUE, transform);
    glUniformMatrix4fv(u_cam_inv, 1, GL_TRUE, camera->world_inverse_matrix);
    glUniformMatrix4fv(u_cam_proj, 1, GL_TRUE, camera->projection_matrix);

    if (sky.uniforms_dirty) {
        glUniform1i(u_use_tex, sky.textured);
        glUniform1i(u_tex, 0);
        glUniform1i(u_emissive_mode, sky.emissive);
        glUniform3f(u_emissive_col, sky.emissive_color.x, sky.emissive_color.y, sky.emissive_color.z);
        glUniform1i(u_use_emissive_map, sky.emissive_texture != 0);
        glUniform1i(u_emissive_map, SKY_EMISSIVE_TEXTURE_UNIT);
        glUniform3f(u_first_col, sky.stops[0].x, sky.stops[0].y, sky.stops[0].z);
        glUniform3f(u_mid_col, sky.stops[1].x, sky.stops[1].y, sky.stops[1].z);
        glUniform3f(u_end_col, sky.stops[2].x, sky.stops[2].y, sky.stops[2].z);
        sky.uniforms_dirty = 0;
    }

    const float off_x = sky.mov_dir == 0 ? sky.tex_offset : 0.0f;
    const float off_y = sky.mov_dir == 0 ? 0.0f : sky.tex_offset;
    const int tone_map = g_render_lighting.tone_mapping;
    const float tone_exp = g_render_lighting.tone_mapping_exposure;
    const float cine_exp = rt_grade_exposure(); // Cinematic curve (rt_grade.c), 0 off
    if (!dyn_valid || off_x != last_off_x || off_y != last_off_y) {
        glUniform2f(u_tex_off, off_x, off_y);
        last_off_x = off_x;
        last_off_y = off_y;
    }
    if (!dyn_valid || tone_map != last_tone_map) {
        glUniform1i(u_tone_map, tone_map);
        last_tone_map = tone_map;
    }
    if (!dyn_valid || tone_exp != last_tone_exp) {
        glUniform1f(u_tone_exp, tone_exp);
        last_tone_exp = tone_exp;
    }
    if (!dyn_valid || cine_exp != last_cine_exp) {
        glUniform1f(u_cine_exp, cine_exp);
        last_cine_exp = cine_exp;
    }
    dyn_valid = 1;

    if (sky.textured) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sky.texture);
        g_active_texture = sky.texture;
    }
    if (sky.emissive_texture) {
        glActiveTexture(GL_TEXTURE0 + SKY_EMISSIVE_TEXTURE_UNIT);
        glBindTexture(GL_TEXTURE_2D, sky.emissive_texture);
        glActiveTexture(GL_TEXTURE0);
    }

    // Drawn first over a freshly cleared depth buffer: depth test is redundant (matches sky_physical_render).
    // Untextured gradient skies output alpha == 1.0 unconditionally, so skip destination blend reads.
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    if (sky.textured) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); // the renderer-wide default (main.c)
    } else {
        glDisable(GL_BLEND);
    }
#ifndef KN_GLES
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif

    glBindVertexArray(sky.vao);
    glDrawElements(GL_TRIANGLES, sky.index_count, GL_UNSIGNED_INT, NULL);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    if (sky.textured) glDisable(GL_BLEND);
}

void sky_fini(void) {
    sky_physical_fini();
    if (sky.vao) glDeleteVertexArrays(1, &sky.vao);
    if (sky.vbo) glDeleteBuffers(1, &sky.vbo);
    if (sky.ebo) glDeleteBuffers(1, &sky.ebo);
    if (sky.program) glDeleteProgram(sky.program);
    if (g_active_shader == sky.program) g_active_shader = 0;
    memset(&sky, 0, sizeof(sky));
}
