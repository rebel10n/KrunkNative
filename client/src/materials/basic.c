#include <gl.h>
#include <client.h>
#include <render_settings.h>
#include <rt.h> // rt_world_effects: RT AO replaces the ambient_0/1 planes
#include <env_map.h> // env_map_sky_up / env_map_has_dome: the sky-dome ambient
#include <sky.h>     // sky_physical_*: the Box Office rtSky (fog tint, the PMREM table it paints)
#include <ruleset.h> // light_unit_factor: v10 PI (THREE r186 light units)
#include <gltf.h>    // gltf_clock: the paint shaders' time
#include <mod_shader.h> // mod_shader_graph_compile_paint: a paint's node graph (basic_paint_graph)
#include <GLFW/glfw3.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static struct {
    float env_map_intensity;
    float exposure;
    float normal_scale;
    float ao_strength;
} g_sdk_pbr = {0.0f, 1.0f, 1.0f, 1.0f};

void basic_material_set_sdk_pbr(const float env_map_intensity, const float exposure,
                                const float normal_scale, const float ao_strength) {
    g_sdk_pbr.env_map_intensity = env_map_intensity >= 0.0f ? env_map_intensity : 0.0f;
    g_sdk_pbr.exposure = exposure > 0.0f ? exposure : 1.0f;
    g_sdk_pbr.normal_scale = normal_scale >= 0.0f ? normal_scale : 1.0f;
    g_sdk_pbr.ao_strength = ao_strength >= 0.0f ? ao_strength : 1.0f;
}

static unsigned int shader_program = 0; // the Krunker variant (KN_RT 0): every material's program between draws
static int g_basic_failed; // the Krunker variant did not build: tried once, materials keep program 0

int basic_material_failed(void) { return g_basic_failed; }

// basic.frag's compile-time variants (the header of basic.frag): [0..2] keep clip/alpha-test discard,
// [3..5] define KN_NO_DISCARD (early_fragment_tests on GLSL 420+) for opaque draws without clip or alpha test.
// [0]/[3] Krunker's path, every Box Office ray-tracing block compiled out; [1]/[4] ray tracing without
// Cinematic-only blocks; [2]/[5] everything. [1..5] compile on first use (or via prewarm); failures fall back
// to the discard twin, then [2], then [0].
#define BASIC_VARIANT_COUNT 6
static unsigned int g_basic_variants[BASIC_VARIANT_COUNT];
static unsigned char g_basic_variant_tried[BASIC_VARIANT_COUNT];
static const char *const BASIC_VARIANT_DEFINES[BASIC_VARIANT_COUNT] = {
    "#define KN_RT 0\n#define KN_RT_CINE 0\n",
    "#define KN_RT 1\n#define KN_RT_CINE 0\n",
    "#define KN_RT 1\n#define KN_RT_CINE 1\n",
    "#define KN_RT 0\n#define KN_RT_CINE 0\n#define KN_NO_DISCARD 1\n",
    "#define KN_RT 1\n#define KN_RT_CINE 0\n#define KN_NO_DISCARD 1\n",
    "#define KN_RT 1\n#define KN_RT_CINE 1\n#define KN_NO_DISCARD 1\n",
};

static unsigned int g_basic_variant_started[BASIC_VARIANT_COUNT]; // basic_material_prewarm_rt's shader_compile_async id

static float g_clip_plane[4];
static int g_clip_enabled;

static void basic_prewarm_one(const int variant) {
    if (variant < 0 || variant >= BASIC_VARIANT_COUNT || g_basic_variant_tried[variant] || g_basic_variant_started[variant]) return;
    char *vert_shader = concat(assets_path(), "shaders/basic.vert");
    char *frag_shader = concat(assets_path(), "shaders/basic.frag");
    if (vert_shader && frag_shader) g_basic_variant_started[variant] = shader_compile_async(vert_shader, frag_shader, BASIC_VARIANT_DEFINES[variant]);
    free(vert_shader);
    free(frag_shader);
}

void basic_material_prewarm_rt(const int variant) {
    if (variant < 1 || variant > 2) return;
    basic_prewarm_one(variant);
    basic_prewarm_one(variant + 3);
}

static unsigned int basic_variant_program(const int variant) {
    if (!g_basic_variant_tried[variant] && g_basic_variant_started[variant]) { // started early: take it (waits only for the rest)
        g_basic_variant_tried[variant] = 1;
        g_basic_variants[variant] = shader_compile_async_finish(g_basic_variant_started[variant]);
        g_basic_variant_started[variant] = 0;
        if (!g_basic_variants[variant]) fprintf(stderr, "basic.frag: variant %d failed to compile\n", variant);
    }
    if (!g_basic_variant_tried[variant]) {
        g_basic_variant_tried[variant] = 1;
        // shader_fail_e2e: the build a GPU refused (WebGL's 16 texture units, 2026-11-26), without such a GPU
        const char *fail = variant == 0 ? getenv("KRUNKNATIVE_TEST_FAIL_BASIC_SHADER") : NULL;
        if (fail && *fail && *fail != '0') {
            fprintf(stderr, "basic.frag: variant 0 failed to compile (KRUNKNATIVE_TEST_FAIL_BASIC_SHADER)\n");
            return 0;
        }
        char *vert_shader = concat(assets_path(), "shaders/basic.vert");
        char *frag_shader = concat(assets_path(), "shaders/basic.frag");
        g_basic_variants[variant] = shader_compile_defines(vert_shader, frag_shader, BASIC_VARIANT_DEFINES[variant]);
        free(vert_shader);
        free(frag_shader);
        if (!g_basic_variants[variant]) fprintf(stderr, "basic.frag: variant %d failed to compile\n", variant);
    }
    return g_basic_variants[variant];
}

// ---- a paint's node graph (client.h basic_paint_graph): basic.frag's Krunker variant with the graph's chunk, one
// program per graph. The chunk (mod_shader_graph_compile_paint) is one line of the macro KN_PAINT_GRAPH_FUNCS, which
// basic.frag expands before paint_apply; its host names are macros too. A slot is reused oldest first, so a handle
// names its graph (serial) and a stale one finds none.
#define BASIC_PAINT_GRAPHS 8
typedef struct {
    int serial;   // the handle, 0 = free
    char *json;   // the graph it was compiled from (cJSON_PrintUnformatted)
    unsigned int program; // 0 = did not compile
    ModShaderUniform uniforms[MOD_SHADER_MAX_UNIFORMS];
    int uniform_count;
    int location[MOD_SHADER_MAX_UNIFORMS];
} BasicPaintGraph;
static BasicPaintGraph g_paint_graphs[BASIC_PAINT_GRAPHS];
static int g_paint_graph_serial;

static const BasicPaintGraph *basic_paint_graph_find(const int handle) {
    if (handle <= 0) return NULL;
    for (int i = 0; i < BASIC_PAINT_GRAPHS; i++)
        if (g_paint_graphs[i].serial == handle) return g_paint_graphs[i].program ? &g_paint_graphs[i] : NULL;
    return NULL;
}

static unsigned int basic_paint_graph_program(const char *chunk) {
    static const char head[] = "#define KN_RT 0\n#define KN_RT_CINE 0\n#define KN_PAINT_GRAPH 1\n#define kn_map tex\n#define kn_has_map 1.0\n"
                               "#define KN_TEX(kn_tex_uv) texture(tex, kn_tex_uv)\n#define KN_PAINT_GRAPH_FUNCS ";
    const size_t n = strlen(chunk);
    char *defines = malloc(sizeof(head) + n + 2);
    if (!defines) return 0;
    memcpy(defines, head, sizeof(head) - 1);
    char *o = defines + sizeof(head) - 1;
    for (size_t i = 0; i < n; i++) *o++ = chunk[i] == '\n' || chunk[i] == '\r' ? ' ' : chunk[i]; // one line: no continuation (GLSL 4.10)
    *o++ = '\n';
    *o = 0;
    char *vert_shader = concat(assets_path(), "shaders/basic.vert");
    char *frag_shader = concat(assets_path(), "shaders/basic.frag");
    const unsigned int program = vert_shader && frag_shader ? shader_compile_defines(vert_shader, frag_shader, defines) : 0;
    free(vert_shader);
    free(frag_shader);
    free(defines);
    return program;
}

int basic_paint_graph(const cJSON *graph) {
    char *json = graph ? cJSON_PrintUnformatted(graph) : NULL;
    if (!json) return 0;
    int slot = -1;
    for (int i = 0; i < BASIC_PAINT_GRAPHS; i++) {
        BasicPaintGraph *g = &g_paint_graphs[i];
        if (g->serial && !strcmp(g->json, json)) {
            free(json);
            return g->program ? g->serial : 0;
        }
        if (slot < 0 || !g->serial || (g_paint_graphs[slot].serial && g->serial < g_paint_graphs[slot].serial)) slot = i;
    }
    BasicPaintGraph *g = &g_paint_graphs[slot];
    if (g->program) glDeleteProgram(g->program);
    free(g->json);
    memset(g, 0, sizeof(*g));
    g->serial = ++g_paint_graph_serial;
    g->json = json;
    ModShaderProgram prog;
    char err[256] = "";
    if (!mod_shader_graph_compile_paint(graph, NULL, &prog, err, sizeof(err))) {
        fprintf(stderr, "[basic] paint graph %d: %s\n", g->serial, err);
        return 0;
    }
    g->program = basic_paint_graph_program(prog.fragment);
    g->uniform_count = prog.uniform_count;
    memcpy(g->uniforms, prog.uniforms, sizeof(g->uniforms));
    mod_shader_program_free(&prog);
    if (!g->program) {
        fprintf(stderr, "[basic] paint graph %d: basic.frag's paint variant did not compile\n", g->serial);
        return 0;
    }
    for (int u = 0; u < g->uniform_count; u++) {
        char name[16];
        snprintf(name, sizeof(name), "u_p%d", u);
        g->location[u] = glGetUniformLocation(g->program, name);
    }
    fprintf(stderr, "[basic] paint graph %d: compiled (%d params)\n", g->serial, g->uniform_count);
    return g->serial;
}

// the graph's params (u_p<i>, their defaults); `program` is bound
static void basic_paint_graph_uniforms(const BasicPaintGraph *g) {
    for (int u = 0; u < g->uniform_count; u++) {
        const float *v = g->uniforms[u].value;
        if (g->location[u] < 0) continue;
        switch (g->uniforms[u].width) {
        case 1: glUniform1f(g->location[u], v[0]); break;
        case 2: glUniform2f(g->location[u], v[0], v[1]); break;
        case 3: glUniform3f(g->location[u], v[0], v[1], v[2]); break;
        default: glUniform4f(g->location[u], v[0], v[1], v[2], v[3]); break;
        }
    }
}

void basic_material_select_program(Material *base) {
    if (!base || base->vtable != &basic_material_vtable || !shader_program) return;
    const BasicMaterial *material = (const BasicMaterial *) base;
    const ClientRenderSettings *render_settings = client_render_settings();
    const int hide_ao_planes = material->ambient_group && (!render_settings->ambient_shading || (rt_world_effects() & RT_EFFECT_AO));
    const int no_discard = material->alpha_test <= 0.0f && !hide_ao_planes && !base->transparent && !g_clip_enabled;
    unsigned int program = shader_program;
    if (rt_world_effects()) {
        const int rt_idx = rt_cinematic() ? 2 : 1;
        program = no_discard ? basic_variant_program(rt_idx + 3) : 0;
        if (!program) program = basic_variant_program(rt_idx);
        if (!program) program = basic_variant_program(2);
        if (!program) program = shader_program;
    } else {
        const BasicPaintGraph *g = material->paint_enabled && material->paint_shader == 100 ? basic_paint_graph_find(material->paint_graph) : NULL;
        if (g) {
            program = g->program;
        } else if (no_discard) {
            program = basic_variant_program(3);
            if (!program) program = shader_program;
        }
    }
    base->program = program;
}

// ---- map-G: the forward light list (client.h BasicLight). Slot i is used when
// g_lights_used[i]; handles are slot + 1. The v3.1.1 basic_material_set_point_lights() set is
// a group of slots of its own (g_lights_legacy) so both APIs can coexist.
static BasicLight g_lights[BASIC_MAX_LIGHTS];
static unsigned char g_lights_used[BASIC_MAX_LIGHTS];
static unsigned char g_lights_legacy[BASIC_MAX_LIGHTS];
// Bumped by every change to the lights or the clip plane (basic_globals_unchanged's key).
static unsigned int g_lights_gen = 1;

int basic_lights_add(const BasicLight *light) {
    if (!light) return 0;
    for (int i = 0; i < BASIC_MAX_LIGHTS; i++) {
        if (g_lights_used[i]) continue;
        g_lights[i] = *light;
        g_lights_used[i] = 1;
        g_lights_legacy[i] = 0;
        g_lights_gen++;
        return i + 1;
    }
    return 0;
}

void basic_lights_update(const int handle, const BasicLight *light) {
    if (handle < 1 || handle > BASIC_MAX_LIGHTS || !light || !g_lights_used[handle - 1]) return;
    g_lights[handle - 1] = *light;
    g_lights_gen++;
}

static BasicLight g_lights_override[BASIC_MAX_LIGHTS];
static int g_lights_override_count = -1;

void basic_lights_override(const BasicLight *lights, int count) {
    if (count > BASIC_MAX_LIGHTS) count = BASIC_MAX_LIGHTS;
    if (count > 0 && lights) memcpy(g_lights_override, lights, (size_t) count * sizeof(BasicLight));
    g_lights_override_count = lights || count <= 0 ? count : -1;
    g_lights_gen++;
}

void basic_lights_remove(const int handle) {
    if (handle < 1 || handle > BASIC_MAX_LIGHTS) return;
    g_lights_used[handle - 1] = 0;
    g_lights_legacy[handle - 1] = 0;
    g_lights_gen++;
}

// The lights basic_upload_lights() sends for the `lighting` setting, in slot order: out[i] is
// basic.frag's light i (lt_* [i]). The ray tracer (rt_pass.c) traces shadow rays to a subset of
// these and hands basic.frag their visibility by that slot index, so the two must agree.
int basic_lights_list(BasicLight *out, const int max, const int lighting) {
    const int overridden = g_lights_override_count >= 0;
    int count = 0;
    for (int i = 0; i < (overridden ? g_lights_override_count : BASIC_MAX_LIGHTS) && lighting > 0 && count < max; i++) {
        const BasicLight *light = overridden ? &g_lights_override[i] : &g_lights[i];
        if ((!overridden && !g_lights_used[i]) || !light->visible) continue;
        if (light->type == BASIC_LIGHT_RECT && lighting < 2) continue; // as basic_upload_lights
        out[count++] = *light;
    }
    return count;
}

void basic_material_set_clip_plane(const float plane[4]) {
    g_clip_enabled = plane != NULL;
    if (plane) memcpy(g_clip_plane, plane, sizeof(g_clip_plane));
    g_lights_gen++;
}

void basic_material_set_point_lights(const BasicPointLight *lights, int count) {
    for (int i = 0; i < BASIC_MAX_LIGHTS; i++) {
        if (g_lights_legacy[i]) basic_lights_remove(i + 1);
    }
    if (count < 0 || !lights) count = 0;
    for (int i = 0; i < count; i++) {
        // color is colour * intensity already
        const BasicLight light = {
            .type = BASIC_LIGHT_POINT, .visible = 1, .color = lights[i].color, .intensity = 1.0f,
            .distance = lights[i].distance, .decay = lights[i].decay, .position = lights[i].position,
        };
        const int handle = basic_lights_add(&light);
        if (!handle) break;
        g_lights_legacy[handle - 1] = 1;
    }
}

// Uniform handles (client.h GlUniform): locations and last values are cached per program,
// so the lighting/fog uniforms that repeat on every draw are uploaded once per change.
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_point_light_count, "point_light_count");
U(u_uv_mode, "uv_mode");
U(u_uv_size, "uv_size");
U(u_uv_flip_sides, "uv_flip_sides");
U(u_uv_flip_top, "uv_flip_top");
U(u_use_color_gradient, "use_color_gradient");
U(u_color_bottom, "color_bottom");
U(u_use_vertex_color, "use_vertex_color");
U(u_alpha_test, "alpha_test");
U(u_ramp_shade_width, "ramp_shade_width");
U(u_unlit, "unlit");
U(u_ambient_enabled, "ambient_enabled");
U(u_material_fog_enabled, "material_fog_enabled");
U(u_use_flat_normal, "use_flat_normal");
U(u_use_vertex_normal, "use_vertex_normal");
U(u_flat_normal, "flat_normal");
U(u_color, "color");
U(u_emissive, "emissive");
U(u_ambient_color, "ambient_color");
U(u_light_color, "light_color");
U(u_fog_color, "fog_color");
U(u_light_direction, "light_direction");
U(u_ambient_intensity, "ambient_intensity");
U(u_light_intensity, "light_intensity");
U(u_fog_near, "fog_near");
U(u_fog_far, "fog_far");
U(u_lighting_enabled, "lighting_enabled");
U(u_fog_enabled, "fog_enabled");
U(u_tex_transform, "tex_transform");
U(u_tex, "tex");
U(u_lighting_mode, "lighting_mode");
U(u_wave_height, "wave_height");
U(u_wave_speed, "wave_speed");
U(u_liquid_value, "liquid_value");
U(u_use_emissive_map, "use_emissive_map");
U(u_emissive_map, "emissive_map");
#undef U

// map-G uniforms (v7.1.4 materials, lights and renderer output)
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_tex_srgb, "tex_srgb");
U(u_sprite, "sprite");
U(u_correct_lights, "correct_lights");
U(u_tone_mapping, "tone_mapping");
U(u_tone_mapping_exposure, "tone_mapping_exposure");
U(u_use_light_map, "use_light_map");
U(u_clip_enabled, "clip_enabled");
U(u_clip_plane, "clip_plane");
U(u_light_map, "light_map");
U(u_light_map_intensity, "light_map_intensity");
#undef U

// WP-F store-item effects (skin_fx.c): env map and projected texture coordinates
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_use_env_map, "use_env_map");
U(u_env_map, "env_map");
U(u_env_map_intensity, "env_map_intensity");
U(u_projection_uv, "projection_uv");
#undef U

// Per-copy paint (skin_fx_apply_paint): v10.0.3's paint node (basic.frag paint_apply)
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_paint_enabled, "paint_enabled");
U(u_paint_color, "paint_color");
U(u_paint_intensity, "paint_intensity");
U(u_paint_shader, "paint_shader");
U(u_paint_time, "paint_time");
U(u_paint_mask_enabled, "paint_mask_enabled");
U(u_paint_mask, "paint_mask");
U(u_paint_env_map, "paint_env_map");
// Per-copy wear (skin_fx_apply_wear): v10's wearMap node (basic.frag wear_apply)
U(u_wear_enabled, "wear_enabled");
U(u_wear_level, "wear_level");
U(u_wear_map, "wear_map");
#undef U

// glTF PBR maps (gltf.c): metallicRoughness (texture unit 5) and normal (unit 6) textures
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_use_metal_rough_map, "use_metal_rough_map");
U(u_metal_rough_map, "metal_rough_map");
U(u_metalness_factor, "metalness_factor");
U(u_roughness_factor, "roughness_factor");
U(u_use_ao_map, "use_ao_map");
U(u_ao_in_mr_map, "ao_in_mr_map");
U(u_ao_strength, "ao_strength");
// Box Office material classes (rt.h RT_EFFECT_MATERIALS)
U(u_rt_mat_enabled, "rt_mat_enabled");
U(u_rt_mat_metalness, "rt_mat_metalness");
U(u_rt_mat_roughness, "rt_mat_roughness");
U(u_rt_mat_reflect, "rt_mat_reflect");
U(u_rt_mat_f0, "rt_mat_f0");
U(u_rt_cine, "rt_cine");                       // Cinematic surface detail (rt.h rt_cinematic)
U(u_rt_cine_detail, "rt_cine_detail");
U(u_rt_cine_untextured, "rt_cine_untextured");
U(u_rt_cine_cavity, "rt_cine_cavity");
U(u_rt_filmic, "rt_filmic");       // basic.frag krunker_filmic_shoulder (any rtMode > 0)
U(u_rt_bloom_out, "rt_bloom_out"); // basic.frag: alpha = 1 + bloom weight (rtBloom, render_target.c)
U(u_rt_bloom_scale, "rt_bloom_scale"); // basic.frag: RT_VM_BLOOM_SCALE for the viewmodel, else 1
U(u_use_normal_map, "use_normal_map");
U(u_normal_map, "normal_map");
U(u_normal_scale, "normal_scale");
// user-asset companion maps (player_class_model.c): the specular map (unit 11) and the OBJ's (u, 1 - v) sampling
U(u_use_specular_map, "use_specular_map");
U(u_specular_map, "specular_map");
U(u_maps_flip_v, "maps_flip_v");
U(u_material_phong, "material_phong");         // BasicMaterial.phong: the weapon's own Phong options (weaponShine)
U(u_material_shininess, "material_shininess");
U(u_material_specular, "material_specular");
// v10.0.3 decal (wars_banners.c's clan logo): the decalMap (unit 12) in its local box
U(u_decal_enabled, "decal_enabled");
U(u_decal_map, "decal_map");
U(u_decal_position, "decal_position");
U(u_decal_half_scale, "decal_half_scale");
#undef U

// v10.0.3 GLB environment reflections (env_map.h): getEnvMap's PMREM table (unit 9) and the DFG LUT (unit 10)
#define U(var, name) static GlUniform var = GL_UNIFORM_INIT(name)
U(u_use_scene_env, "use_scene_env");
U(u_scene_env_map, "scene_env_map");
U(u_scene_env_dfg, "scene_env_dfg");
U(u_scene_env_intensity, "scene_env_intensity");
U(u_scene_env_equirect, "scene_env_equirect");
U(u_hemi_enabled, "hemi_enabled");
U(u_emissive_srgb, "emissive_srgb");
// Box Office sky-dome ambient (rt.h RT_EFFECT_SKY_AMBIENT): basic.frag krunker_ambient_irradiance
U(u_sky_ambient_mode, "sky_ambient_mode");   // 0 constant ambient, 1 the PMREM table (unit 9), 2 sky_color / fog blend
U(u_sky_ambient_scale, "sky_ambient_scale"); // luminance match (basic_sky_ambient_scale)
U(u_sky_color, "sky_color");
#undef U

static unsigned int g_scene_env_texture, g_scene_env_dfg;

// Per-unit GL_TEXTURE_2D binding cache for texture units 0..15, valid within one scene_render()
// call. Eliminates redundant glActiveTexture/glBindTexture calls for persistent units such as
// g_scene_env_texture (9), g_scene_env_dfg (10), normal_texture (6), etc. Reset by scene_render()
// at pass boundaries and after any non-basic material or RT water copy.
#define BASIC_TEX_CACHE_UNITS 16
static unsigned int g_bound_textures[BASIC_TEX_CACHE_UNITS];
static int g_active_tex_unit = 0;
static unsigned int g_scene_serial = 1;
static int g_in_scene = 0;

void basic_material_reset_texture_cache(void) {
    memset(g_bound_textures, 0, sizeof(g_bound_textures));
    g_active_tex_unit = 0;
}

void basic_material_begin_scene(void) {
    basic_material_reset_texture_cache();
    g_scene_serial++;
    if (!g_scene_serial) g_scene_serial = 1;
    g_in_scene = 1;
}

void basic_material_end_scene(void) {
    basic_material_reset_texture_cache();
    g_in_scene = 0;
}

static void basic_bind_texture_unit(const int unit, const unsigned int tex) {
    if (unit >= 0 && unit < BASIC_TEX_CACHE_UNITS && tex != 0 && g_bound_textures[unit] == tex) return;
    if (g_active_tex_unit != unit) {
        glActiveTexture(GL_TEXTURE0 + (GLenum) unit);
        g_active_tex_unit = unit;
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    if (unit >= 0 && unit < BASIC_TEX_CACHE_UNITS) g_bound_textures[unit] = tex;
}

// Sky ambient energy match: the scale that makes the sky irradiance of an upward normal as bright (Rec. 709
// luminance) as Krunker's AmbientLight, ambient_color * ambientI (* light units; the shader's legacy PI applies
// to both), so turning the effect on changes the hue and direction dependence of the indirect light, not the
// exposure of open ground. `up` is the sky radiance the shader will sample for n = +y.
static float basic_sky_ambient_scale(const float up[3], const float light_units) {
    const vec4 a = g_render_lighting.ambient_color;
    const float ai = g_render_lighting.ambient_intensity * light_units;
    const float target = (0.2126f * a.x + 0.7152f * a.y + 0.0722f * a.z) * ai;
    const float sky = 0.2126f * up[0] + 0.7152f * up[1] + 0.0722f * up[2];
    if (sky <= 1e-5f) return 0.0f;
    return target / sky;
}

void basic_material_set_scene_env(const unsigned int env, const unsigned int dfg) {
    g_scene_env_texture = env;
    g_scene_env_dfg = dfg;
}

// basic.frag light arrays (MAX_LIGHTS): lt_type 0 point, 1 spot, 2 directional, 3 rect
enum { LU_TYPE, LU_POSITION, LU_DIRECTION, LU_COLOR, LU_PARAMS, LU_HALF_WIDTH, LU_HALF_HEIGHT, LU_COUNT };
static GlUniform u_lights[LU_COUNT][BASIC_MAX_LIGHTS];

static void basic_light_uniforms_init(void) {
    static const char *const fields[LU_COUNT] = {"lt_type", "lt_position", "lt_direction", "lt_color", "lt_params", "lt_half_width", "lt_half_height"};
    static char names[LU_COUNT][BASIC_MAX_LIGHTS][40];
    if (u_lights[0][0].name) return;

    for (int f = 0; f < LU_COUNT; f++) {
        for (int i = 0; i < BASIC_MAX_LIGHTS; i++) {
            snprintf(names[f][i], sizeof(names[f][i]), "%s[%d]", fields[f], i);
            u_lights[f][i] = (GlUniform) GL_UNIFORM_INIT(names[f][i]);
        }
    }
}

static vec3 basic_vec3_normalize(const vec3 v) {
    const float length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    return length > 0.0f ? (vec3) {v.x / length, v.y / length, v.z / length} : (vec3) {0.0f, 1.0f, 0.0f};
}

// three.js r150 WebGLLights.setup: colour * intensity * (useLegacyLights ? PI : 1) for point,
// spot and directional lights, colour * intensity for rect-area lights; the PI cancels against
// BRDF_Lambert in basic.frag. Light directions point from the target to the light.
// v10.0.2 (THREE r186, physical lights only) multiplies the map's point / spot / directional
// intensities by config.lightIntensityScaling = PI instead (render.js addPointLight etc.,
// L200274-200296); rect-area lights keep intensity || 1. The factor is the ruleset's.
static void basic_upload_lights(const unsigned int program, const int lighting) {
    if (gl_uniform_location(&u_point_light_count, program) < 0) return;

    basic_light_uniforms_init();
    const float scale = (g_render_lighting.correct_lights ? 1.0f : (float) M_PI) * ruleset_current()->light_unit_factor;
    int count = 0;

    const int overridden = g_lights_override_count >= 0;
    for (int i = 0; i < (overridden ? g_lights_override_count : BASIC_MAX_LIGHTS) && lighting > 0; i++) {
        const BasicLight *light = overridden ? &g_lights_override[i] : &g_lights[i];
        if ((!overridden && !g_lights_used[i]) || !light->visible) continue;
        if (light->type == BASIC_LIGHT_RECT && lighting < 2) continue; // rect-area diffuse fill at High lighting and above

        const float s = light->type == BASIC_LIGHT_RECT ? 1.0f : scale;
        vec3 direction = basic_vec3_normalize((vec3) {light->position.x - light->target.x, light->position.y - light->target.y, light->position.z - light->target.z});
        float params[4] = {light->distance, light->decay, 0.0f, 0.0f};
        vec3 half_width = {0}, half_height = {0};

        if (light->type == BASIC_LIGHT_SPOT) {
            params[2] = cosf(light->angle);                                 // coneCos
            params[3] = cosf(light->angle * (1.0f - light->penumbra));      // penumbraCos
        } else if (light->type == BASIC_LIGHT_RECT) {
            // rotateY(ry) rotateX(rx) rotateZ(rz): R = Ry * Rx * Rz applied to (w/2, 0, 0) / (0, h/2, 0)
            const float cx = cosf(light->rotation.x), sx = sinf(light->rotation.x);
            const float cy = cosf(light->rotation.y), sy = sinf(light->rotation.y);
            const float cz = cosf(light->rotation.z), sz = sinf(light->rotation.z);
            const float m[9] = { // row-major Ry(ry) * Rx(rx) * Rz(rz) (three makeRotationFromEuler "YXZ")
                cy * cz + sy * sx * sz, sy * sx * cz - cy * sz, sy * cx,
                cx * sz, cx * cz, -sx,
                cy * sx * sz - sy * cz, sz * sy + cy * sx * cz, cy * cx,
            };
            const float hw = light->width * 0.5f, hh = light->height * 0.5f;
            half_width = (vec3) {m[0] * hw, m[3] * hw, m[6] * hw};
            half_height = (vec3) {m[1] * hh, m[4] * hh, m[7] * hh};
        }

        const int type = light->type == BASIC_LIGHT_POINT ? 0 : light->type == BASIC_LIGHT_SPOT ? 1 : light->type == BASIC_LIGHT_DIRECTIONAL ? 2 : 3;
        gl_uniform_1i(&u_lights[LU_TYPE][count], program, type);
        gl_uniform_3f(&u_lights[LU_POSITION][count], program, light->position.x, light->position.y, light->position.z);
        gl_uniform_3f(&u_lights[LU_DIRECTION][count], program, direction.x, direction.y, direction.z);
        gl_uniform_3f(&u_lights[LU_COLOR][count], program, light->color.x * light->intensity * s, light->color.y * light->intensity * s, light->color.z * light->intensity * s);
        gl_uniform_4f(&u_lights[LU_PARAMS][count], program, params[0], params[1], params[2], params[3]);
        gl_uniform_3f(&u_lights[LU_HALF_WIDTH][count], program, half_width.x, half_width.y, half_width.z);
        gl_uniform_3f(&u_lights[LU_HALF_HEIGHT][count], program, half_height.x, half_height.y, half_height.z);
        count++;
    }

    gl_uniform_1i(&u_point_light_count, program, count);
}

// The scene-wide uniforms only this file writes (sun, ambient, lighting mode, the light arrays,
// fog, tone mapping, clip plane, RT sky ambient / physical sky) are the same for every draw of
// a program within a scene_render() call until one of their inputs changes. One key per program
// records what was last uploaded; an unchanged key skips ~40 cached uniform calls, the light-array
// rebuild, and sky_physical_uniforms() per draw.
typedef struct {
    unsigned int program, epoch, lights_gen, scene_serial;
    int lighting, enabled, correct_lights;
    float light_units;
    vec4 ambient_color, light_color, fog_color;
    vec3 light_direction;
    float ambient_intensity, light_intensity;
    float fog_near, fog_far;
    int fog_enabled, tone_mapping;
    float tone_mapping_exposure;
    int equirect, hemi_enabled;
    int rt_effects, rt_cine, vm_drawing, rt_program;
    vec3 sky_color;
    unsigned int scene_env_texture;
} BasicGlobalsKey;

typedef struct {
    BasicGlobalsKey key;
    int sky_ambient_mode_lit;
} BasicGlobalsEntry;

#define BASIC_GLOBALS_MEMO 16
static BasicGlobalsEntry g_globals_memo[BASIC_GLOBALS_MEMO];

// Returns the memo slot for `program` if its globals are already uploaded for these inputs
// (*unchanged_out = 1); else records `key` in the slot and sets *unchanged_out = 0 so the
// caller uploads them now. Outside scene_render() (g_in_scene == 0), never hits so ad-hoc draws
// always refresh sky/time uniforms.
static BasicGlobalsEntry *basic_globals_lookup(const BasicGlobalsKey *key, int *unchanged_out) {
    int slot = -1;
    for (int i = 0; i < BASIC_GLOBALS_MEMO; i++) {
        if (g_globals_memo[i].key.program == key->program) {
            if (g_in_scene && !memcmp(&g_globals_memo[i].key, key, sizeof(*key))) {
                *unchanged_out = 1;
                return &g_globals_memo[i];
            }
            slot = i;
            break;
        }
        if (slot < 0 && !g_globals_memo[i].key.program) slot = i;
    }
    if (slot < 0) slot = (int) (key->program % BASIC_GLOBALS_MEMO);
    g_globals_memo[slot].key = *key;
    g_globals_memo[slot].sky_ambient_mode_lit = 0;
    *unchanged_out = 0;
    return &g_globals_memo[slot];
}

void basic_material_update_uniforms(Material *base) {
    BasicMaterial *material = (BasicMaterial *) base;
    const unsigned int program = material->base.program;
    const ClientRenderSettings *render_settings = client_render_settings();

    gl_uniform_1i(&u_uv_mode, program, (int) material->uv_mode);
    if (material->uv_mode != BASIC_UV_MESH) {
        gl_uniform_3f(&u_uv_size, program, material->uv_size.x, material->uv_size.y, material->uv_size.z);
        gl_uniform_1i(&u_uv_flip_sides, program, material->uv_flip_sides);
        gl_uniform_1i(&u_uv_flip_top, program, material->uv_flip_top);
    }
    gl_uniform_1i(&u_use_color_gradient, program, material->use_color_gradient);
    if (material->use_color_gradient) {
        gl_uniform_4f(&u_color_bottom, program, material->color_bottom.x, material->color_bottom.y, material->color_bottom.z, material->color_bottom.w);
    }
    gl_uniform_1i(&u_use_vertex_color, program, material->use_vertex_color);
    // ambientShading off: 134.js toggleMeshGroup("ambient_0"/"ambient_1", false) hides the AO planes.
    // Box Office RT AO (rt.h RT_EFFECT_AO) hides them too: the traced occlusion replaces them, so
    // the corners are not darkened twice.
    const int hide_ao_planes = material->ambient_group && (!render_settings->ambient_shading || (rt_world_effects() & RT_EFFECT_AO));
    gl_uniform_1f(&u_alpha_test, program, hide_ao_planes ? 2.0f : material->alpha_test);
    // ambientShading: 134.js toggleMeshGroup("ambient_1") shows/hides the ramp edge strips
    gl_uniform_1f(&u_ramp_shade_width, program, render_settings->ambient_shading ? material->ramp_shade_width : 0.0f);
    gl_uniform_1i(&u_unlit, program, material->unlit);
    gl_uniform_1i(&u_ambient_enabled, program, material->ambient_enabled);
    gl_uniform_1i(&u_material_fog_enabled, program, material->fog_enabled);
    gl_uniform_1i(&u_use_flat_normal, program, material->use_flat_normal);
    gl_uniform_1i(&u_use_vertex_normal, program, material->use_vertex_normal);
    if (material->use_flat_normal) {
        gl_uniform_3f(&u_flat_normal, program, material->flat_normal.x, material->flat_normal.y, material->flat_normal.z);
    }

    // three.js Texture.updateMatrix: setUvTransform(offset, repeat, rotation, center (0, 0)):
    //   u' = sx * (c * u + s * v) + tx,  v' = sy * (-s * u + c * v) + ty
    // with offset = map tox/toy + the animation offset (kept in repeat units: frame index /
    // scroll progress, main.c) and rotation the map "tro" (v7 Texture.rotation).
    const float sx = material->texture_repeat.x, sy = material->texture_repeat.y;
    float rc = 1.0f, rs = 0.0f;
    if (material->texture_rotation != 0.0f) {
        rc = cosf(material->texture_rotation);
        rs = sinf(material->texture_rotation);
    }
    const float transform[9] = {
        sx * rc, sx * rs, material->texture_offset.x * sx + material->texture_base_offset.x,
        -sy * rs, sy * rc, material->texture_offset.y * sy + material->texture_base_offset.y,
        0.0f, 0.0f, 1.0f,
    };

    // three.js side: FrontSide culls back faces (CCW front), BackSide front faces; blend
    // function and depth writes. scene_render() resets them to their defaults before every
    // draw and applies only the changes (scene_draw_state), so other materials never inherit them.
    scene_draw_state(!material->double_sided, material->additive_blend, !material->no_depth_write);
    if (!material->double_sided && material->cull_front) scene_draw_cull_front();

    gl_uniform_4f(&u_color, program, material->color.x, material->color.y, material->color.z, material->color.w);
    gl_uniform_4f(&u_emissive, program, material->emissive.x, material->emissive.y, material->emissive.z, material->emissive.w);
    // v10 sceneInit: ambientI / lightI * lightIntensityScaling (L201738, L201743)
    const float light_units = ruleset_current()->light_unit_factor;
    const int rt_effects_now = rt_world_effects();
    const int rt_program = program != 0 && (program == g_basic_variants[1] || program == g_basic_variants[2] ||
                                            program == g_basic_variants[4] || program == g_basic_variants[5]);
    const int rt_cine_now = rt_cinematic();
    const int vm_drawing_now = rt_viewmodel_drawing();
    static int no_filmic = -1;
    if (no_filmic < 0) { const char *v = getenv("KRUNKNATIVE_RT_NO_FILMIC"); no_filmic = v && *v && *v != '0'; }

    BasicGlobalsKey gkey;
    memset(&gkey, 0, sizeof(gkey));
    gkey.program = program;
    gkey.epoch = gl_uniform_epoch();
    gkey.lights_gen = g_lights_gen;
    gkey.scene_serial = g_in_scene ? g_scene_serial : 0u;
    gkey.lighting = render_settings->lighting;
    gkey.enabled = g_render_lighting.enabled;
    gkey.correct_lights = g_render_lighting.correct_lights;
    gkey.light_units = light_units;
    gkey.ambient_color = g_render_lighting.ambient_color;
    gkey.light_color = g_render_lighting.light_color;
    gkey.fog_color = g_render_lighting.fog_color;
    gkey.light_direction = g_render_lighting.light_direction;
    gkey.ambient_intensity = g_render_lighting.ambient_intensity;
    gkey.light_intensity = g_render_lighting.light_intensity;
    gkey.fog_near = g_render_lighting.fog_near;
    gkey.fog_far = g_render_lighting.fog_far;
    gkey.fog_enabled = g_render_lighting.fog_enabled;
    gkey.tone_mapping = g_render_lighting.tone_mapping;
    gkey.tone_mapping_exposure = g_render_lighting.tone_mapping_exposure * g_sdk_pbr.exposure;
    gkey.equirect = env_map_is_equirect();
    gkey.hemi_enabled = env_map_has_dome();
    gkey.rt_effects = rt_effects_now;
    gkey.rt_cine = rt_cine_now;
    gkey.vm_drawing = vm_drawing_now;
    gkey.rt_program = rt_program;
    gkey.sky_color = (vec3) {g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z};
    gkey.scene_env_texture = g_scene_env_texture;

    int globals_unchanged = 0;
    BasicGlobalsEntry *gentry = basic_globals_lookup(&gkey, &globals_unchanged);
    if (!globals_unchanged) {
        gl_uniform_4f(&u_fog_color, program, g_render_lighting.fog_color.x, g_render_lighting.fog_color.y, g_render_lighting.fog_color.z, g_render_lighting.fog_color.w);
        gl_uniform_1f(&u_fog_near, program, g_render_lighting.fog_near);
        gl_uniform_1f(&u_fog_far, program, g_render_lighting.fog_far);
        gl_uniform_1i(&u_fog_enabled, program, g_render_lighting.fog_enabled);
        gl_uniform_4f(&u_ambient_color, program, g_render_lighting.ambient_color.x, g_render_lighting.ambient_color.y, g_render_lighting.ambient_color.z, g_render_lighting.ambient_color.w);
        gl_uniform_4f(&u_light_color, program, g_render_lighting.light_color.x, g_render_lighting.light_color.y, g_render_lighting.light_color.z, g_render_lighting.light_color.w);
        gl_uniform_3f(&u_light_direction, program, g_render_lighting.light_direction.x, g_render_lighting.light_direction.y, g_render_lighting.light_direction.z);
        gl_uniform_1f(&u_ambient_intensity, program, g_render_lighting.ambient_intensity * light_units);
        gl_uniform_1f(&u_light_intensity, program, g_render_lighting.light_intensity * light_units);
        gl_uniform_1i(&u_lighting_enabled, program, g_render_lighting.enabled);
        // lighting (restart in v7.1.4; applied per draw here): 0 Basic, 1 Lambert, 2 Phong,
        // 3 Physical (MeshStandardMaterial, roughness 1, metalness 0)
        gl_uniform_1i(&u_lighting_mode, program, render_settings->lighting);
        basic_upload_lights(program, render_settings->lighting);
        gl_uniform_1i(&u_correct_lights, program, g_render_lighting.correct_lights);
        gl_uniform_1i(&u_clip_enabled, program, g_clip_enabled);
        if (g_clip_enabled) gl_uniform_4f(&u_clip_plane, program, g_clip_plane[0], g_clip_plane[1], g_clip_plane[2], g_clip_plane[3]);
        gl_uniform_1i(&u_tex, program, 0);
        gl_uniform_1i(&u_tone_mapping, program, g_render_lighting.tone_mapping);
        gl_uniform_1f(&u_tone_mapping_exposure, program, gkey.tone_mapping_exposure);
        gl_uniform_1i(&u_scene_env_equirect, program, gkey.equirect);
        gl_uniform_1i(&u_hemi_enabled, program, gkey.hemi_enabled);
        gl_uniform_1f(&u_rt_bloom_scale, program, vm_drawing_now ? RT_VM_BLOOM_SCALE : 1.0f);
        if (rt_program) {
            gl_uniform_1i(&u_rt_filmic, program, rt_effects_now != 0 && !no_filmic);
            sky_physical_uniforms(program, rt_effects_now != 0); // rtSky's aerial fog tint (psky_on 0 outside the traced passes)
            if (rt_effects_now & RT_EFFECT_SKY_AMBIENT) {
                float up[3];
                if ((gkey.hemi_enabled || sky_physical_active()) && g_scene_env_texture && env_map_sky_up(up)) {
                    gentry->sky_ambient_mode_lit = 1;
                } else {
                    up[0] = g_render_lighting.sky_color.x; up[1] = g_render_lighting.sky_color.y; up[2] = g_render_lighting.sky_color.z;
                    gentry->sky_ambient_mode_lit = 2;
                }
                gl_uniform_1f(&u_sky_ambient_scale, program, basic_sky_ambient_scale(up, light_units));
                gl_uniform_3f(&u_sky_color, program, g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z);
            }
        }
    }

    gl_uniform_mat3(&u_tex_transform, program, GL_TRUE, transform);
    // v10.0.3 GLB environment reflections: only "if (!material.envMap)" (deob:233666), so a skin env map wins.
    // In SDK embed mode, standard GLBs without Krunker's proprietary extras.env inherit g_sdk_pbr.env_map_intensity
    // so PMREM IBL stays active on raster PBR (rtMode=0).
    float eff_scene_env = material->scene_env_intensity;
    // Drop the texture-only gate for PBR materials so untextured GLB metals reflect the PMREM environment map.
    // Default BasicMaterial map cubes leave both metalness_factor and roughness_factor at 0.
    if (!material->scene_env_override && eff_scene_env <= 0.0f && g_sdk_pbr.env_map_intensity > 0.0f && !material->unlit &&
        (material->metal_rough_texture || material->normal_texture || material->ao_texture || material->gltf_srgb_maps ||
         material->metalness_factor > 0.0f || material->roughness_factor > 0.0f)) {
        eff_scene_env = g_sdk_pbr.env_map_intensity;
    }
    const int scene_env = eff_scene_env > 0.0f && !material->env_map && g_scene_env_texture && g_scene_env_dfg;
    // GLB maps keep GLTFLoader's sRGB for env or PBR metal-rough materials (deob-10.0.3.js:233656-233658, client.h)
    const int gltf_srgb = material->gltf_srgb_maps && (material->env_map || scene_env || material->metal_rough_texture != 0);
    gl_uniform_1i(&u_tex_srgb, program, material->texture_srgb || gltf_srgb);
    gl_uniform_1i(&u_emissive_srgb, program, material->emissive_srgb || gltf_srgb);
    gl_uniform_1i(&u_sprite, program, material->sprite);

    // liquids: 55.js render() adds delta * 0.003 to liquidVal every frame and re-displaces the
    // vertices every liquidFreq (50) ms; objectAnim off never displaces them (flat)
    // (basic.vert reads liquid_value and wave_speed only when wave_height != 0)
    const float wave_height = render_settings->object_anim ? material->wave_height : 0.0f;
    gl_uniform_1f(&u_wave_height, program, wave_height);
    if (wave_height != 0.0f) {
        gl_uniform_1f(&u_wave_speed, program, material->wave_speed);
        const double now_ms = glfwGetTime() * 1000.0;
        gl_uniform_1f(&u_liquid_value, program, (float) (floor(now_ms / 50.0) * 50.0 * 0.003));
    }

    gl_uniform_1i(&u_use_emissive_map, program, material->emissive_texture != 0);
    if (material->emissive_texture) {
        gl_uniform_1i(&u_emissive_map, program, BASIC_EMISSIVE_TEXTURE_UNIT);
        basic_bind_texture_unit(BASIC_EMISSIVE_TEXTURE_UNIT, material->emissive_texture);
    }

    // lightMap: legacy lights upload lightMapIntensity * PI (three r150 refreshUniformsCommon);
    // v10 sets lightMapIntensity = i * lightIntensityScaling (L199446)
    gl_uniform_1i(&u_use_light_map, program, material->light_map != 0);
    if (material->light_map) {
        gl_uniform_1i(&u_light_map, program, BASIC_LIGHT_MAP_TEXTURE_UNIT);
        gl_uniform_1f(&u_light_map_intensity, program,
                      material->light_map_intensity * (g_render_lighting.correct_lights ? 1.0f : (float) M_PI) * light_units);
        basic_bind_texture_unit(BASIC_LIGHT_MAP_TEXTURE_UNIT, material->light_map);
    }

    // WP-F: skin env map (texture unit 4) and projection
    gl_uniform_1i(&u_use_env_map, program, material->env_map != 0);
    if (material->env_map) {
        gl_uniform_1i(&u_env_map, program, BASIC_ENV_MAP_TEXTURE_UNIT);
        gl_uniform_1f(&u_env_map_intensity, program, material->env_map_intensity);
        basic_bind_texture_unit(BASIC_ENV_MAP_TEXTURE_UNIT, material->env_map);
    }
    gl_uniform_1i(&u_projection_uv, program, material->projection_uv);

    // Per-copy paint: the colour or shader paint of a worn skin (basic.frag paint_apply)
    gl_uniform_1i(&u_paint_enabled, program, material->paint_enabled);
    if (material->paint_enabled) {
        gl_uniform_3f(&u_paint_color, program, material->paint_color.x, material->paint_color.y, material->paint_color.z);
        gl_uniform_1f(&u_paint_intensity, program, material->paint_intensity);
        gl_uniform_1i(&u_paint_shader, program, material->paint_shader);
        if (material->paint_shader == 100) { // a paint's node graph: its variant's params (basic_paint_graph)
            const BasicPaintGraph *g = basic_paint_graph_find(material->paint_graph);
            if (g && g->program == program) basic_paint_graph_uniforms(g);
        }
        // the TSL `time` node: seconds on gltf_clock(), so --render-scenario captures pin the shader paints
        gl_uniform_1f(&u_paint_time, program, (float) gltf_clock());
        gl_uniform_1i(&u_paint_mask_enabled, program, material->paint_mask_texture != 0);
        gl_uniform_1i(&u_paint_mask, program, BASIC_PAINT_MASK_TEXTURE_UNIT);
        gl_uniform_1i(&u_paint_env_map, program, BASIC_PAINT_ENV_TEXTURE_UNIT);
        if (material->paint_mask_texture) {
            basic_bind_texture_unit(BASIC_PAINT_MASK_TEXTURE_UNIT, material->paint_mask_texture);
        }
        if (material->paint_env_texture) {
            basic_bind_texture_unit(BASIC_PAINT_ENV_TEXTURE_UNIT, material->paint_env_texture);
        }
    }

    // Per-copy wear: the wearMap's masks before the paint (deob-10.0.6.js:204868; basic.frag wear_apply)
    gl_uniform_1i(&u_wear_enabled, program, material->wear_texture != 0);
    if (material->wear_texture) {
        gl_uniform_1f(&u_wear_level, program, material->wear_level);
        gl_uniform_1i(&u_wear_map, program, BASIC_WEAR_TEXTURE_UNIT);
        basic_bind_texture_unit(BASIC_WEAR_TEXTURE_UNIT, material->wear_texture);
    }

    gl_uniform_1i(&u_use_scene_env, program, scene_env);
    // Box Office sky-dome ambient (rt.h RT_EFFECT_SKY_AMBIENT): scale, sky_color, and
    // sky_physical_uniforms were uploaded once per scene_render() in the globals block above.
    const int sky_ambient_mode = (rt_program && !material->unlit) ? gentry->sky_ambient_mode_lit : 0;
    if (rt_program) {
        if (sky_ambient_mode == 1 && !scene_env) {
            gl_uniform_1i(&u_scene_env_map, program, BASIC_SCENE_ENV_TEXTURE_UNIT);
            basic_bind_texture_unit(BASIC_SCENE_ENV_TEXTURE_UNIT, g_scene_env_texture);
        }
        gl_uniform_1i(&u_sky_ambient_mode, program, sky_ambient_mode);
    }
    if (scene_env) {
        gl_uniform_1i(&u_scene_env_map, program, BASIC_SCENE_ENV_TEXTURE_UNIT);
        gl_uniform_1i(&u_scene_env_dfg, program, BASIC_SCENE_ENV_DFG_TEXTURE_UNIT);
        gl_uniform_1f(&u_scene_env_intensity, program, eff_scene_env);
        basic_bind_texture_unit(BASIC_SCENE_ENV_TEXTURE_UNIT, g_scene_env_texture);
        basic_bind_texture_unit(BASIC_SCENE_ENV_DFG_TEXTURE_UNIT, g_scene_env_dfg);
    }

    // glTF PBR maps: a material without them is lit by the lighting setting, as before (an env material is
    // shaded as the MeshStandardMaterial it is in v10: its factors are uploaded without a map too)
    gl_uniform_1i(&u_use_metal_rough_map, program, material->metal_rough_texture != 0);
    if (material->metal_rough_texture || scene_env) {
        gl_uniform_1f(&u_metalness_factor, program, material->metalness_factor);
        gl_uniform_1f(&u_roughness_factor, program, material->roughness_factor);
    }
    if (material->metal_rough_texture) {
        gl_uniform_1i(&u_metal_rough_map, program, BASIC_METAL_ROUGHNESS_TEXTURE_UNIT);
        basic_bind_texture_unit(BASIC_METAL_ROUGHNESS_TEXTURE_UNIT, material->metal_rough_texture);
    }
    const int ao_in_mr = material->ao_texture != 0 && material->ao_texture == material->metal_rough_texture;
    const int ao_separate = material->ao_texture != 0 && !ao_in_mr && !material->light_map;
    const int use_ao = ao_in_mr || ao_separate;
    gl_uniform_1i(&u_use_ao_map, program, use_ao);
    gl_uniform_1i(&u_ao_in_mr_map, program, ao_in_mr);
    if (use_ao) {
        gl_uniform_1f(&u_ao_strength, program, fminf(2.0f, material->ao_strength * g_sdk_pbr.ao_strength));
        if (ao_separate) {
            // Reuse unit 3 (light_map) when no Krunker lightMap is bound so zero extra samplers are declared.
            gl_uniform_1i(&u_light_map, program, BASIC_LIGHT_MAP_TEXTURE_UNIT);
            basic_bind_texture_unit(BASIC_LIGHT_MAP_TEXTURE_UNIT, material->ao_texture);
        }
    }
    // Box Office tone mapping and bloom: rt_filmic and rt_bloom_scale are uploaded in the globals block above.
    gl_uniform_1i(&u_rt_bloom_out, program, !material->base.transparent && render_target_bloom_active());

    // Box Office material classes (rt.h "material classes", rt_materials.c): resolved on demand for the world draw
    // while RT_EFFECT_MATERIALS is set; basic.frag then runs its PBR branch with the class factors. The DFG LUT
    // is bound for a reflective class (the traced reflection's weighting) when scene_env did not bind it already.
    int rt_mat = 0;
    if (rt_program && (rt_effects_now & RT_EFFECT_MATERIALS)) {
        rt_materials_resolve((BasicMaterial *) material); // a resolution cache on the material, not a draw-state change
        rt_mat = material->rt_class != NULL;
    }
    if (rt_program) gl_uniform_1i(&u_rt_mat_enabled, program, rt_mat);
    if (rt_mat) {
        gl_uniform_1f(&u_rt_mat_metalness, program, material->rt_metalness);
        gl_uniform_1f(&u_rt_mat_roughness, program, material->rt_roughness);
        gl_uniform_1f(&u_rt_mat_reflect, program, material->rt_reflect);
        gl_uniform_1f(&u_rt_mat_f0, program, material->rt_f0);
        if (!scene_env && g_scene_env_dfg) { // the class specular (traced or sky fallback) needs the DFG LUT
            gl_uniform_1i(&u_scene_env_dfg, program, BASIC_SCENE_ENV_DFG_TEXTURE_UNIT);
            basic_bind_texture_unit(BASIC_SCENE_ENV_DFG_TEXTURE_UNIT, g_scene_env_dfg);
        }
    }
    unsigned int normal_texture = material->normal_texture;
    float normal_scale = material->normal_scale;
    // Box Office generated relief (rt.h "generated normal maps", rt_normals.c): a classed material without a normal
    // map of its own takes the map built from its base texture, at the class's `bump` strength. Not for materials
    // whose companion maps sample flipped (maps_flip_v: the generated map shares the base texture's layout).
    int rt_bump_generated = 0;
    if (rt_mat && !normal_texture && !material->maps_flip_v) {
        normal_texture = rt_normals_material((BasicMaterial *) material);
        normal_scale = material->rt_bump;
        rt_bump_generated = normal_texture != 0;
    }
    // Box Office Cinematic preset (rt.h rt_cinematic, doc/raytracing.md "Cinematic preset", surface detail): a classed
    // material reads as its material on purpose. The generated relief doubles (capped so pixel-art stays relief, not
    // noise) and its cavity darkens seams; basic.frag adds procedural micro-detail on map cubes by the class's
    // `detail`, per-object colour variation, wider bevels with contact creases and glossier metal / plastic.
    static int no_cine_detail = -1; // KRUNKNATIVE_RT_NO_DETAIL=1 (dev): the preset without its surface detail, for A/B
    if (no_cine_detail < 0) { const char *v = getenv("KRUNKNATIVE_RT_NO_DETAIL"); no_cine_detail = v && *v && *v != '0'; }
    const int rt_cine = rt_mat && !no_cine_detail && rt_cine_now;
    if (rt_cine && rt_bump_generated) normal_scale = fminf(normal_scale * 2.0f, 1.6f);
    if (rt_program) gl_uniform_1i(&u_rt_cine, program, rt_cine);
    if (rt_cine) {
        const RtMaterialClass *cls = (const RtMaterialClass *) material->rt_class;
        gl_uniform_1i(&u_rt_cine_detail, program, cls ? cls->detail : 0);
        gl_uniform_1i(&u_rt_cine_untextured, program, material->texture == 0);
        gl_uniform_1i(&u_rt_cine_cavity, program, rt_bump_generated);
    }
    gl_uniform_1i(&u_use_normal_map, program, normal_texture != 0);
    if (normal_texture) {
        gl_uniform_1i(&u_normal_map, program, BASIC_NORMAL_TEXTURE_UNIT);
        gl_uniform_1f(&u_normal_scale, program, normal_scale * g_sdk_pbr.normal_scale);
        basic_bind_texture_unit(BASIC_NORMAL_TEXTURE_UNIT, normal_texture);
    }
    gl_uniform_1i(&u_use_specular_map, program, material->specular_texture != 0);
    gl_uniform_1i(&u_maps_flip_v, program, material->maps_flip_v);
    gl_uniform_1i(&u_material_phong, program, material->phong);
    if (material->phong) {
        gl_uniform_1f(&u_material_shininess, program, material->shininess);
        gl_uniform_3f(&u_material_specular, program, material->specular.x, material->specular.y, material->specular.z);
    }
    if (material->specular_texture) {
        gl_uniform_1i(&u_specular_map, program, BASIC_SPECULAR_TEXTURE_UNIT);
        basic_bind_texture_unit(BASIC_SPECULAR_TEXTURE_UNIT, material->specular_texture);
    }
    gl_uniform_1i(&u_decal_enabled, program, material->decal_texture != 0);
    if (material->decal_texture) {
        gl_uniform_1i(&u_decal_map, program, BASIC_DECAL_TEXTURE_UNIT);
        gl_uniform_3f(&u_decal_position, program, material->decal_position.x, material->decal_position.y, material->decal_position.z);
        gl_uniform_3f(&u_decal_half_scale, program, material->decal_half_scale.x, material->decal_half_scale.y, material->decal_half_scale.z);
        basic_bind_texture_unit(BASIC_DECAL_TEXTURE_UNIT, material->decal_texture);
    }

    if (g_active_tex_unit != 0) {
        glActiveTexture(GL_TEXTURE0);
        g_active_tex_unit = 0;
    }

    if ((material->texture && g_active_texture == material->texture) ||
        (!material->texture && g_blank_texture && g_active_texture == g_blank_texture)) {
        g_bound_textures[0] = g_active_texture;
        return;
    }

    if (material->texture) {
        glBindTexture(GL_TEXTURE_2D, material->texture);
        g_active_texture = material->texture;
    } else {
        if (!g_blank_texture) {
            glGenTextures(1, &g_blank_texture);
            glBindTexture(GL_TEXTURE_2D, g_blank_texture);

            const unsigned char blank[] = {255, 255, 255};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, blank);
        }

        glBindTexture(GL_TEXTURE_2D, g_blank_texture);
        g_active_texture = g_blank_texture;
    }
    g_bound_textures[0] = g_active_texture;
}

const MaterialVTable basic_material_vtable = { basic_material_update_uniforms };

BasicMaterial *basic_material_init() {
    BasicMaterial *material = calloc(1, sizeof(BasicMaterial));
    material->base.vtable = &basic_material_vtable;

    material->color.x = 1.0f;
    material->color.y = 1.0f;
    material->color.z = 1.0f;
    material->color.w = 1.0f;

    material->texture_repeat.x = 1.0f;
    material->texture_repeat.y = 1.0f;
    material->uv_mode = BASIC_UV_MESH;
    material->uv_size = (vec3) {1.0f, 1.0f, 1.0f};
    material->color_bottom = material->color;
    material->double_sided = 1;
    material->ambient_enabled = 1;
    material->fog_enabled = 1;
    material->flat_normal.y = 1.0f;

    if (!shader_program && !g_basic_failed) shader_program = basic_variant_program(0);
    // The core program did not build (2026-11-26: a WebGL2 link refused over the GPU's texture unit limit). The 54
    // callers dereference the material, and a NULL here ended in a "null function" trap a frame later: the material
    // is kept with program 0, scene_render skips such draws, and client_frame leaves the game with the reason
    // (basic_material_failed).
    if (!shader_program) g_basic_failed = 1;

    material->base.program = shader_program;
    return material;
}
