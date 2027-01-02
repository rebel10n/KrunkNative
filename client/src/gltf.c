// GLTF 2.0 / GLB models on cgltf (client/include/gltf.h has the scope and the limits).
#include <gl.h>
#include <client.h>
#include <rt.h> // rt_materials_hint_*: Box Office material classes
#include <gltf.h>
#include <gltf_meshopt.h>
#include <kn_client_asm.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stb_image.h>
#ifdef KRUNKNATIVE_HTML_ENGINE
#include "html/engine/webp.h" // EXT_texture_webp (gltf_decode_image)
#endif

#define CGLTF_IMPLEMENTATION
#include "../lib/cgltf/cgltf.h"

int fbx_to_glb(const char *path, unsigned char **out, size_t *out_size); // client/src/fbx_gltf.c

#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
// Weak link keeps standalone gltf_test linking cleanly when kn_client_simd.c is not compiled in.
extern void kn_gltf_skin_verts(float *out_pos,
                               size_t out_pos_stride_bytes,
                               float *out_normals,
                               const float *in_pos,
                               size_t in_pos_stride_bytes,
                               const float *in_normals,
                               const uint16_t *joints,
                               const float *weights,
                               const float *joint_mats,
                               size_t joint_count,
                               size_t vertex_count) __attribute__((weak));

extern void kn_rgba_flip_y(uint8_t *out_rgba,
                           const uint8_t *in_rgba,
                           size_t width,
                           size_t height) __attribute__((weak));

extern void kn_mat4_mul_batch(float *out,
                              const float *a,
                              const float *b,
                              size_t count,
                              int broadcast_a) __attribute__((weak));

extern void kn_vec3_cross_batch(float *out_xyz,
                                const float *a_xyz,
                                const float *b_xyz,
                                size_t count) __attribute__((weak));

extern void kn_vec3_normalize_batch(float *out_xyz,
                                    const float *in_xyz,
                                    size_t count) __attribute__((weak));

extern void kn_mat4_transpose4(float out[64],
                               const float in[64]) __attribute__((weak));

extern void kn_mat4_trs_batch(float *out_mats,
                              const float *trans,
                              const float *quats,
                              const float *scales,
                              size_t count) __attribute__((weak));
#endif

#define GLTF_MAX_JOINT_INFLUENCES 4

typedef struct {
    vec4 color;               // baseColorFactor
    int base_image;           // baseColorTexture image index, -1 = none
    int base_sampler;         // its sampler index, -1 = default
    vec4 emissive;            // emissiveFactor (w = 1 when non-black)
    int emissive_image;
    int emissive_sampler;
    float alpha_test;         // alphaMode MASK: alphaCutoff
    int blend;                // alphaMode BLEND
    int double_sided;
    int mr_image;             // metallicRoughnessTexture (G roughness, B metalness; linear), -1 = none
    int mr_sampler;
    int ao_image;             // occlusionTexture (R channel; linear), -1 = none
    int ao_sampler;
    int normal_image;         // normalTexture (tangent space; linear), -1 = none
    int normal_sampler;
    float metallic;           // metallicFactor (glTF default 1)
    float roughness;          // roughnessFactor (glTF default 1)
    float ao_strength;        // occlusionTexture.scale (glTF default 1)
    float normal_scale;       // normalTexture.scale
    // the material's extras (GLTFLoader: material.userData), read by v10.0.3's model setup (deob-10.0.3.js:233662-233669)
    float env;                // parseFloat(userData.env): > 0 opts the material into getEnvMap reflections
    int env_override;         // explicit SDK override (allows env = 0 to disable fallback IBL)
    float emissive_scale;     // explicit SDK emissive scale multiplier (default 1.0)
    int no_fog;               // userData.noFog: material.fog = false
    unsigned int dynamic_base_texture; // owned override from gltf_update_material_texture (0 = none)
} GltfMaterial;

typedef struct {
    int node;                 // node owning the mesh
    int material;             // GltfMaterial index, -1 = default
    int skin;                 // cgltf skin index, -1 = none
    Geometry *geometry;       // static primitives: shared by every instance
    unsigned int static_vbo;  // static primitives: vertex buffer owned by the model
    unsigned int ebo;         // dynamic primitives: shared index buffer
    unsigned int color_vbo;   // COLOR_0 (vec3, attribute 2, three.js vertexColors), 0 = none
    unsigned int normal_vbo;  // NORMAL, else computed (vec3, attribute 3: the custom skin shaders' normalLocal), 0 = none
    int index_count;
    // dynamic (morph targets or skin): the CPU data an instance re-evaluates
    int dynamic;
    vertex *base;             // positions + UVs
    float *base_normals;      // vertex_count * 3 rest-pose normals for CPU skinning
    size_t vertex_count;
    unsigned int *indices;    // the index list (rt.h: every instance geometry's geometry_set_triangles)
    float *morph;             // morph_count * vertex_count * 3 position deltas
    int morph_count;
    unsigned short *joints;   // vertex_count * 4
    float *weights;           // vertex_count * 4
} GltfPrimitive;

struct GltfModel {
    char *path;
    int shadowed;    // a gltf_model_override replaced it: lookups skip it (instances keep it)
    int is_override; // loaded by gltf_model_override for another file's path
    cgltf_data *data;
    GltfPrimitive *primitives;
    size_t primitive_count;
    GltfMaterial *materials;
    size_t material_count;
    unsigned int *textures;   // per image: GL texture, 0 = not loaded / failed
    unsigned char *texture_tried;
    float **inverse_bind;     // per skin: joint_count row-major 4x4 matrices
    unsigned char *in_scene;  // per node: reachable from the default scene
    struct GltfModel *next;
};

struct GltfInstanceNode {
    MeshTransform transform;
    vec3 applied_rot;
    float t[3], r[4], s[3];   // current TRS
    float blend_t[3], blend_r[4], blend_s[3]; // snapshot for clip crossfade
    float *weights;           // morph weights of the node's mesh (instance-owned)
    int weight_count;
    float local[16];          // row-major local and model-root matrices (skins)
    float root[16];
    int root_valid;
};

struct GltfDynamicPrimitive {
    const GltfPrimitive *primitive;
    Mesh *mesh;
    unsigned int vbo;
    unsigned int normal_vbo;
    vertex *scratch;
    float *normal_scratch;
};

static GltfModel *g_gltf_models;
static GltfInstance *g_gltf_instances;
static double g_gltf_clock_override = -1.0;

double gltf_clock(void) {
    return g_gltf_clock_override >= 0.0 ? g_gltf_clock_override : glfwGetTime();
}

void gltf_set_clock_override(const double seconds) {
    g_gltf_clock_override = seconds;
}

// ---------------------------------------------------------------- math (row-major 4x4)

static void m4_identity(float *m) {
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static void m4_mul(const float *a, const float *b, float *out) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    if (kn_mat4_mul_batch != NULL) {
        kn_mat4_mul_batch(out, a, b, 1u, 0);
        return;
    }
#elif defined(__EMSCRIPTEN__)
    kn_mat4_mul_batch(out, a, b, 1u, 0);
    return;
#endif
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(out, r, sizeof(r));
}

// three.js Euler.setFromRotationMatrix, order XYZ: mesh.c's ROTATION_ORDER_INTRINSIC is
// R = Rx * Ry * Rz, so a node's quaternion maps onto MeshTransform.rotation exactly.
static vec3 quat_to_euler_xyz(const float *q) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float m11 = 1 - 2 * (y * y + z * z), m12 = 2 * (x * y - w * z), m13 = 2 * (x * z + w * y);
    const float m22 = 1 - 2 * (x * x + z * z), m23 = 2 * (y * z - w * x);
    const float m32 = 2 * (y * z + w * x), m33 = 1 - 2 * (x * x + y * y);
    vec3 e;
    e.y = asinf(m13 < -1.0f ? -1.0f : m13 > 1.0f ? 1.0f : m13);
    if (fabsf(m13) < 0.9999999f) {
        e.x = atan2f(-m23, m33);
        e.z = atan2f(-m12, m11);
    } else {
        e.x = atan2f(m32, m22);
        e.z = 0.0f;
    }
    return e;
}

static void quat_normalize(float *q) {
    const float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l > 0.0f) for (int i = 0; i < 4; i++) q[i] /= l;
    else { q[0] = q[1] = q[2] = 0.0f; q[3] = 1.0f; }
}

static void quat_slerp(const float *a, const float *b, const float t, float *out) {
    float bb[4] = {b[0], b[1], b[2], b[3]};
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (d < 0.0f) { d = -d; for (int i = 0; i < 4; i++) bb[i] = -bb[i]; }
    float ka, kb;
    if (d > 0.9995f) {
        ka = 1.0f - t;
        kb = t;
    } else {
        const float theta = acosf(d), st = sinf(theta);
        ka = sinf((1.0f - t) * theta) / st;
        kb = sinf(t * theta) / st;
    }
    for (int i = 0; i < 4; i++) out[i] = ka * a[i] + kb * bb[i];
    quat_normalize(out);
}

// matrix-only node: T * R * S without shear
static void decompose(const float *cm, float *t, float *q, float *s) {
    // cgltf node matrices are column-major
    t[0] = cm[12]; t[1] = cm[13]; t[2] = cm[14];
    float c[3][3];
    for (int i = 0; i < 3; i++) {
        s[i] = sqrtf(cm[i * 4] * cm[i * 4] + cm[i * 4 + 1] * cm[i * 4 + 1] + cm[i * 4 + 2] * cm[i * 4 + 2]);
        for (int j = 0; j < 3; j++) c[i][j] = s[i] > 0.0f ? cm[i * 4 + j] / s[i] : 0.0f;
    }
    // c[i] is column i: rotation matrix element (row j, col i) = c[i][j]
    const float m00 = c[0][0], m11 = c[1][1], m22 = c[2][2];
    const float tr = m00 + m11 + m22;
    if (tr > 0.0f) {
        const float k = 0.5f / sqrtf(tr + 1.0f);
        q[3] = 0.25f / k;
        q[0] = (c[1][2] - c[2][1]) * k;
        q[1] = (c[2][0] - c[0][2]) * k;
        q[2] = (c[0][1] - c[1][0]) * k;
    } else if (m00 > m11 && m00 > m22) {
        const float k = 2.0f * sqrtf(1.0f + m00 - m11 - m22);
        q[3] = (c[1][2] - c[2][1]) / k;
        q[0] = 0.25f * k;
        q[1] = (c[1][0] + c[0][1]) / k;
        q[2] = (c[2][0] + c[0][2]) / k;
    } else if (m11 > m22) {
        const float k = 2.0f * sqrtf(1.0f + m11 - m00 - m22);
        q[3] = (c[2][0] - c[0][2]) / k;
        q[0] = (c[1][0] + c[0][1]) / k;
        q[1] = 0.25f * k;
        q[2] = (c[2][1] + c[1][2]) / k;
    } else {
        const float k = 2.0f * sqrtf(1.0f + m22 - m00 - m11);
        q[3] = (c[0][1] - c[1][0]) / k;
        q[0] = (c[2][0] + c[0][2]) / k;
        q[1] = (c[2][1] + c[1][2]) / k;
        q[2] = 0.25f * k;
    }
    quat_normalize(q);
}

// ---------------------------------------------------------------- files

// cgltf file reader: every open goes through ensure_asset_file (web: fetched into MEMFS) and
// the resource swapper, like load_texture / load_obj_model.
static cgltf_result gltf_read_file(const struct cgltf_memory_options *memory, const struct cgltf_file_options *file, const char *path, cgltf_size *size, void **data) {
    (void) memory;
    (void) file;
    ensure_asset_file(path);
    char swapped[1024];
    FILE *fp = fopen(file_redirect(path, swapped, sizeof(swapped)), "rb");
    if (!fp) return cgltf_result_file_not_found;
    fseek(fp, 0, SEEK_END);
    const long length = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (length < 0) {
        fclose(fp);
        return cgltf_result_io_error;
    }
    void *buffer = malloc(length ? (size_t) length : 1);
    if (!buffer) {
        fclose(fp);
        return cgltf_result_out_of_memory;
    }
    if (fread(buffer, 1, (size_t) length, fp) != (size_t) length) {
        free(buffer);
        fclose(fp);
        return cgltf_result_io_error;
    }
    fclose(fp);
    *size = (cgltf_size) length;
    *data = buffer;
    return cgltf_result_success;
}

static void gltf_release_file(const struct cgltf_memory_options *memory, const struct cgltf_file_options *file, void *data) {
    (void) memory;
    (void) file;
    free(data);
}

// ---------------------------------------------------------------- textures

static GLint gl_filter(const int filter, const GLint fallback) {
    switch (filter) {
        case 9728: case 9729: case 9984: case 9985: case 9986: case 9987: return filter; // NEAREST .. LINEAR_MIPMAP_LINEAR
        default: return fallback;
    }
}

static GLint gl_wrap(const int wrap) {
    return wrap == 33071 ? GL_CLAMP_TO_EDGE : wrap == 33648 ? GL_MIRRORED_REPEAT : GL_REPEAT;
}

// Texture of image `index`: external URIs through load_texture (texture cache, flipped like
// every texture); embedded ones (bufferView / data URI) decoded here, flipped the same way (gltf UVs
// are flipped at load, so both kinds sample alike). No sRGB decode at upload: v10.0.3 keeps
// GLTFLoader's sRGB tag only for an asset with env (BasicMaterial.gltf_srgb_maps, decoded when
// sampled). Sampler filters as three.js: default LINEAR_MIPMAP_LINEAR / LINEAR.
// An embedded image as RGBA, bottom row first (as stbi with its vertical flip): PNG / JPEG through stb_image, WebP
// (EXT_texture_webp, three.js GLTFLoader's) through the HTML engine's simplewebp decoder (html/engine/webp.h; a build
// without the engine has none: NULL, the checker). Freed with stbi_image_free (free()).
static unsigned char *gltf_decode_image(const unsigned char *bytes, const size_t size, int *width, int *height, int *channels) {
#ifdef KRUNKNATIVE_HTML_ENGINE
    if (webp_is_webp(bytes, size)) {
        unsigned char *rgba = webp_decode_rgba(bytes, size, width, height);
        if (!rgba) return NULL;
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
        if (kn_rgba_flip_y != NULL) {
            kn_rgba_flip_y(rgba, rgba, (size_t) *width, (size_t) *height);
        } else
#elif defined(__EMSCRIPTEN__)
        kn_rgba_flip_y(rgba, rgba, (size_t) *width, (size_t) *height);
        if (0)
#endif
        {
            const size_t row = (size_t) *width * 4;
            unsigned char *tmp = malloc(row);
            for (int y = 0; tmp && y < *height / 2; y++) { // top row first -> bottom row first
                unsigned char *a = rgba + (size_t) y * row, *b = rgba + (size_t) (*height - 1 - y) * row;
                memcpy(tmp, a, row);
                memcpy(a, b, row);
                memcpy(b, tmp, row);
            }
            free(tmp);
        }
        *channels = 4;
        return rgba;
    }
#endif
    stbi_set_flip_vertically_on_load_thread(1);
    unsigned char *pixels = stbi_load_from_memory(bytes, (int) size, width, height, channels, 4);
    stbi_set_flip_vertically_on_load_thread(0);
    return pixels;
}

#define GLTF_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GLTF_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#define GLTF_ANISOTROPY_CAP 8.0f

static float gltf_max_anisotropy(void) {
    static int checked = 0;
    static float aniso = 0.0f;
    if (checked) return aniso;
    checked = 1;
    int extensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
    int have = 0;
    for (int i = 0; i < extensions && !have; i++) {
        const char *name = (const char *) glGetStringi(GL_EXTENSIONS, (unsigned int) i);
        if (!name) continue;
        have = !strcmp(name, "GL_EXT_texture_filter_anisotropic") ||
               !strcmp(name, "GL_ARB_texture_filter_anisotropic") ||
               !strcmp(name, "EXT_texture_filter_anisotropic");
    }
    if (have) {
        float max_val = 0.0f;
        glGetFloatv(GLTF_MAX_TEXTURE_MAX_ANISOTROPY, &max_val);
        while (glGetError() != GL_NO_ERROR) {} // avoid stale errors if the driver rejects the query
        if (max_val > 1.0f) aniso = max_val < GLTF_ANISOTROPY_CAP ? max_val : GLTF_ANISOTROPY_CAP;
    }
    return aniso;
}

static unsigned int gltf_texture(GltfModel *model, const int index, const int sampler_index) {
    if (index < 0 || (size_t) index >= model->data->images_count) return 0;
    if (model->texture_tried[index]) return model->textures[index];
    model->texture_tried[index] = 1;

    const cgltf_image *image = &model->data->images[index];

    unsigned char *pixels = NULL;
    int width = 0, height = 0, channels = 0;
    unsigned int texture = 0;

    if (image->buffer_view) {
        const unsigned char *bytes = cgltf_buffer_view_data(image->buffer_view);
        if (bytes) pixels = gltf_decode_image(bytes, image->buffer_view->size, &width, &height, &channels);
    } else if (image->uri && !strncmp(image->uri, "data:", 5)) {
        const char *comma = strchr(image->uri, ',');
        if (comma && strstr(image->uri, ";base64")) {
            const size_t encoded = strlen(comma + 1);
            size_t size = encoded / 4 * 3;
            if (encoded >= 1 && comma[encoded] == '=') size--;
            if (encoded >= 2 && comma[encoded - 1] == '=') size--;
            void *bytes = NULL;
            cgltf_options options = {0};
            if (cgltf_load_buffer_base64(&options, size, comma + 1, &bytes) == cgltf_result_success) {
                pixels = gltf_decode_image(bytes, size, &width, &height, &channels);
                free(bytes);
            }
        }
    } else if (image->uri) {
        // relative to the model file
        char decoded[512];
        snprintf(decoded, sizeof(decoded), "%s", image->uri);
        cgltf_decode_uri(decoded);
        const char *slash = strrchr(model->path, '/');
        const size_t dir = slash ? (size_t) (slash - model->path + 1) : 0;
        char *full = malloc(dir + strlen(decoded) + 1);
        if (full) {
            memcpy(full, model->path, dir);
            strcpy(full + dir, decoded);
            texture = load_texture(full);
            free(full);
        }
        model->textures[index] = texture;
        return texture;
    }

    if (!pixels) {
        fprintf(stderr, "gltf: %s: cannot decode image %d: %s\n", model->path, index, stbi_failure_reason());
        model->textures[index] = texture_checker(); // the checker, like an external image that does not load
        return model->textures[index];
    }

    const cgltf_sampler *sampler = sampler_index >= 0 && (size_t) sampler_index < model->data->samplers_count ? &model->data->samplers[sampler_index] : NULL;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    g_active_texture = texture;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, sampler ? gl_wrap(sampler->wrap_s) : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, sampler ? gl_wrap(sampler->wrap_t) : GL_REPEAT);
    const GLint min_filter = gl_filter(sampler ? sampler->min_filter : 0, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter(sampler ? sampler->mag_filter : 0, GL_LINEAR) == GL_NEAREST ? GL_NEAREST : GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (min_filter != GL_NEAREST && min_filter != GL_LINEAR) {
        glGenerateMipmap(GL_TEXTURE_2D);
        const float aniso = gltf_max_anisotropy();
        if (aniso > 1.0f) glTexParameterf(GL_TEXTURE_2D, GLTF_TEXTURE_MAX_ANISOTROPY, aniso);
    }
    stbi_image_free(pixels);

    model->textures[index] = texture;
    return texture;
}

// ---------------------------------------------------------------- loading

static int texture_view_image(const cgltf_texture_view *view, const cgltf_data *data, int *sampler) {
    *sampler = -1;
    if (!view->texture) return -1;
    const cgltf_texture *texture = view->texture;
    if (texture->sampler) *sampler = (int) cgltf_sampler_index(data, texture->sampler);
    if (texture->image) return (int) cgltf_image_index(data, texture->image);
    if (texture->has_webp && texture->webp_image) return (int) cgltf_image_index(data, texture->webp_image);
    return -1;
}

// GLTFLoader assignExtrasToUserData: an object `extras` becomes material.userData. v10.0.3 reads two keys of it:
//   env:   parseFloat(userData.env) (> 0: envMap = getEnvMap(), envMapIntensity = limitMM(env, 0, 4))
//   noFog: truthy -> material.fog = false (deob-10.0.3.js:233662-233669)
static void material_extras(const cgltf_material *src, GltfMaterial *m) {
    if (!src->extras.data) return;
    cJSON *extras = cJSON_Parse(src->extras.data);
    if (!cJSON_IsObject(extras)) {
        cJSON_Delete(extras);
        return;
    }
    const cJSON *env = cJSON_GetObjectItem(extras, "env");
    if (cJSON_IsNumber(env)) m->env = (float) cJSON_GetNumberValue(env);
    else if (cJSON_IsString(env)) m->env = strtof(cJSON_GetStringValue(env), NULL); // parseFloat: a leading number
    if (!(m->env > 0.0f)) m->env = 0.0f; // NaN, 0 or negative: no reflections
    const cJSON *no_fog = cJSON_GetObjectItem(extras, "noFog");
    m->no_fog = no_fog && !cJSON_IsNull(no_fog) && !cJSON_IsFalse(no_fog) &&
                !(cJSON_IsNumber(no_fog) && cJSON_GetNumberValue(no_fog) == 0.0) &&
                !(cJSON_IsString(no_fog) && !cJSON_GetStringValue(no_fog)[0]);
    cJSON_Delete(extras);
}

static void load_materials(GltfModel *model) {
    const cgltf_data *data = model->data;
    model->material_count = data->materials_count;
    model->materials = calloc(data->materials_count ? data->materials_count : 1, sizeof(GltfMaterial));
    for (size_t i = 0; i < data->materials_count; i++) {
        const cgltf_material *src = &data->materials[i];
        GltfMaterial *m = &model->materials[i];
        m->color = (vec4) {1.0f, 1.0f, 1.0f, 1.0f};
        m->base_image = m->emissive_image = m->mr_image = m->ao_image = m->normal_image = -1;
        m->base_sampler = m->emissive_sampler = m->mr_sampler = m->ao_sampler = m->normal_sampler = -1;
        m->metallic = m->roughness = m->ao_strength = m->normal_scale = 1.0f;
        m->emissive_scale = 1.0f;
        if (src->has_pbr_metallic_roughness) {
            const float *f = src->pbr_metallic_roughness.base_color_factor;
            m->color = (vec4) {f[0], f[1], f[2], f[3]};
            m->base_image = texture_view_image(&src->pbr_metallic_roughness.base_color_texture, data, &m->base_sampler);
            m->metallic = src->pbr_metallic_roughness.metallic_factor;
            m->roughness = src->pbr_metallic_roughness.roughness_factor;
            m->mr_image = texture_view_image(&src->pbr_metallic_roughness.metallic_roughness_texture, data, &m->mr_sampler);
        } else if (src->has_pbr_specular_glossiness) {
            const float *f = src->pbr_specular_glossiness.diffuse_factor;
            m->color = (vec4) {f[0], f[1], f[2], f[3]};
            m->base_image = texture_view_image(&src->pbr_specular_glossiness.diffuse_texture, data, &m->base_sampler);
        }
        const float *e = src->emissive_factor;
        float strength = src->has_emissive_strength ? src->emissive_strength.emissive_strength : 1.0f;
        m->emissive_image = texture_view_image(&src->emissive_texture, data, &m->emissive_sampler);
        m->ao_image = texture_view_image(&src->occlusion_texture, data, &m->ao_sampler);
        if (m->ao_image >= 0) m->ao_strength = src->occlusion_texture.scale;
        m->normal_image = texture_view_image(&src->normal_texture, data, &m->normal_sampler);
        if (m->normal_image >= 0) m->normal_scale = src->normal_texture.scale;
        if (e[0] > 0.0f || e[1] > 0.0f || e[2] > 0.0f) m->emissive = (vec4) {e[0], e[1], e[2], strength};
        if (src->alpha_mode == cgltf_alpha_mode_mask) m->alpha_test = src->alpha_cutoff;
        m->blend = src->alpha_mode == cgltf_alpha_mode_blend;
        m->double_sided = src->double_sided;
        material_extras(src, m);
    }
}

// KHR_texture_transform baked into the single vertex UV set: uv' = T * R * S * uv.
// Picks the base/diffuse transform first, then falls back to secondary PBR maps
// (normal, metallic-roughness, emissive, occlusion) when the base texture has none.
static void apply_texture_transform(const cgltf_texture_transform *t, float *u, float *v) {
    const float su = *u * t->scale[0], sv = *v * t->scale[1];
    const float c = cosf(t->rotation), s = sinf(t->rotation);
    *u = c * su + s * sv + t->offset[0];
    *v = -s * su + c * sv + t->offset[1];
}

static const cgltf_texture_transform *material_uv_transform(const cgltf_material *m) {
    if (!m) return NULL;
    if (m->has_pbr_metallic_roughness && m->pbr_metallic_roughness.base_color_texture.has_transform)
        return &m->pbr_metallic_roughness.base_color_texture.transform;
    if (m->has_pbr_specular_glossiness && m->pbr_specular_glossiness.diffuse_texture.has_transform)
        return &m->pbr_specular_glossiness.diffuse_texture.transform;
    if (m->normal_texture.has_transform)
        return &m->normal_texture.transform;
    if (m->has_pbr_metallic_roughness && m->pbr_metallic_roughness.metallic_roughness_texture.has_transform)
        return &m->pbr_metallic_roughness.metallic_roughness_texture.transform;
    if (m->emissive_texture.has_transform)
        return &m->emissive_texture.transform;
    if (m->occlusion_texture.has_transform)
        return &m->occlusion_texture.transform;
    return NULL;
}

// attribute 2 = basic.vert v_color (BasicMaterial.use_vertex_color), in the bound VAO
static void bind_color_attribute(const unsigned int vbo) {
    if (!vbo) return;
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);
    glEnableVertexAttribArray(2);
}

// attribute 3 = skin_custom.vert v_normal (client.h geometry_bind_normals), in the bound VAO
static void bind_normal_attribute(const unsigned int vbo) {
    if (!vbo) return;
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);
    glEnableVertexAttribArray(3);
}

// Batched area-weighted vertex normals matching geometry_compute_normals().
static void gltf_compute_normals_batch(const vertex *vertices, const size_t vertex_count,
                                       const unsigned int *indices, const size_t index_count,
                                       float *out) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    if (kn_vec3_cross_batch == NULL || kn_vec3_normalize_batch == NULL) {
        geometry_compute_normals(vertices, vertex_count, indices, index_count, out);
        return;
    }
#endif
    memset(out, 0, vertex_count * 3 * sizeof(float));
    enum { CHUNK = 64 };
    float e1[CHUNK * 3], e2[CHUNK * 3], fn[CHUNK * 3];
    unsigned int tri_idx[CHUNK * 3];
    size_t n = 0;
    for (size_t t = 0; t + 2 < index_count; t += 3) {
        const unsigned int a = indices[t], b = indices[t + 1], c = indices[t + 2];
        if (a >= vertex_count || b >= vertex_count || c >= vertex_count) continue;
        const vec3 pa = vertices[a].position, pb = vertices[b].position, pc = vertices[c].position;
        e1[n * 3 + 0] = pb.x - pa.x; e1[n * 3 + 1] = pb.y - pa.y; e1[n * 3 + 2] = pb.z - pa.z;
        e2[n * 3 + 0] = pc.x - pa.x; e2[n * 3 + 1] = pc.y - pa.y; e2[n * 3 + 2] = pc.z - pa.z;
        tri_idx[n * 3 + 0] = a; tri_idx[n * 3 + 1] = b; tri_idx[n * 3 + 2] = c;
        n++;
        if (n == CHUNK) {
            kn_vec3_cross_batch(fn, e1, e2, n);
            for (size_t i = 0; i < n; i++) {
                const float nx = fn[i * 3 + 0], ny = fn[i * 3 + 1], nz = fn[i * 3 + 2];
                for (int k = 0; k < 3; k++) {
                    const unsigned int vi = tri_idx[i * 3 + k];
                    out[vi * 3 + 0] += nx;
                    out[vi * 3 + 1] += ny;
                    out[vi * 3 + 2] += nz;
                }
            }
            n = 0;
        }
    }
    if (n > 0) {
        kn_vec3_cross_batch(fn, e1, e2, n);
        for (size_t i = 0; i < n; i++) {
            const float nx = fn[i * 3 + 0], ny = fn[i * 3 + 1], nz = fn[i * 3 + 2];
            for (int k = 0; k < 3; k++) {
                const unsigned int vi = tri_idx[i * 3 + k];
                out[vi * 3 + 0] += nx;
                out[vi * 3 + 1] += ny;
                out[vi * 3 + 2] += nz;
            }
        }
    }
    if (vertex_count > 0) {
        kn_vec3_normalize_batch(out, out, vertex_count);
    }
}

static void load_inverse_bind_matrices(GltfModel *model, const cgltf_data *data) {
    for (size_t s = 0; s < data->skins_count; s++) {
        const cgltf_skin *skin = &data->skins[s];
        float *m = calloc(skin->joints_count ? skin->joints_count * 16 : 1, sizeof(float));
        model->inverse_bind[s] = m;
        if (!m) continue;
        size_t j = 0;
        for (; j + 4 <= skin->joints_count; j += 4) {
            int ok_mask = 0;
            for (size_t k = 0; k < 4; k++) {
                if (skin->inverse_bind_matrices &&
                    cgltf_accessor_read_float(skin->inverse_bind_matrices, j + k, &m[(j + k) * 16], 16)) {
                    ok_mask |= (1 << (int) k);
                } else {
                    m4_identity(&m[(j + k) * 16]);
                }
            }
            if (ok_mask != 0) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
                if (kn_mat4_transpose4 != NULL) {
                    kn_mat4_transpose4(&m[j * 16], &m[j * 16]);
                } else {
                    for (size_t k = 0; k < 4; k++) {
                        float cm[16];
                        memcpy(cm, &m[(j + k) * 16], sizeof(cm));
                        for (int r = 0; r < 4; r++)
                            for (int c = 0; c < 4; c++) m[(j + k) * 16 + r * 4 + c] = cm[c * 4 + r];
                    }
                }
#else
                kn_mat4_transpose4(&m[j * 16], &m[j * 16]);
#endif
            }
        }
        for (; j < skin->joints_count; j++) {
            float cm[16];
            if (!skin->inverse_bind_matrices || !cgltf_accessor_read_float(skin->inverse_bind_matrices, j, cm, 16)) {
                m4_identity(&m[j * 16]);
                continue;
            }
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) m[j * 16 + r * 4 + c] = cm[c * 4 + r];
        }
    }
}

static int load_primitive(GltfModel *model, const cgltf_node *node, const cgltf_primitive *prim, GltfPrimitive *out) {
    const cgltf_data *data = model->data;
    memset(out, 0, sizeof(*out));
    out->node = (int) cgltf_node_index(data, node);
    out->material = prim->material ? (int) cgltf_material_index(data, prim->material) : -1;
    out->skin = node->skin ? (int) cgltf_skin_index(data, node->skin) : -1;

    if (prim->type != cgltf_primitive_type_triangles) {
        fprintf(stderr, "gltf: %s: skipping a non-triangle primitive (mode %d)\n", model->path, (int) prim->type);
        return 0;
    }

    const cgltf_accessor *position = NULL, *texcoord = NULL, *joints = NULL, *weights = NULL, *color = NULL, *normal = NULL;
    for (size_t i = 0; i < prim->attributes_count; i++) {
        const cgltf_attribute *a = &prim->attributes[i];
        if (a->type == cgltf_attribute_type_position) position = a->data;
        else if (a->type == cgltf_attribute_type_texcoord && a->index == 0) texcoord = a->data;
        else if (a->type == cgltf_attribute_type_joints && a->index == 0) joints = a->data;
        else if (a->type == cgltf_attribute_type_weights && a->index == 0) weights = a->data;
        else if (a->type == cgltf_attribute_type_color && a->index == 0) color = a->data;
        else if (a->type == cgltf_attribute_type_normal) normal = a->data;
    }
    if (!position || !position->count) return 0;

    const size_t count = position->count;
    vertex *vertices = calloc(count, sizeof(vertex));
    if (!vertices) return 0;

    const cgltf_texture_transform *uv_transform = material_uv_transform(prim->material);

    for (size_t i = 0; i < count; i++) {
        float p[3] = {0}, uv[2] = {0};
        cgltf_accessor_read_float(position, i, p, 3);
        if (texcoord) cgltf_accessor_read_float(texcoord, i, uv, 2);
        if (uv_transform) apply_texture_transform(uv_transform, &uv[0], &uv[1]);
        vertices[i].position = (vec3) {p[0], p[1], p[2]};
        // GLTF UV origin is the image's top-left; textures are uploaded bottom row first
        vertices[i].tex_coord = (vec2) {uv[0], 1.0f - uv[1]};
    }

    size_t index_count = prim->indices ? prim->indices->count : count;
    index_count -= index_count % 3;
    unsigned int *indices = malloc((index_count ? index_count : 1) * sizeof(unsigned int));
    if (!indices) {
        free(vertices);
        return 0;
    }
    for (size_t i = 0; i < index_count; i++) {
        const size_t idx = prim->indices ? cgltf_accessor_read_index(prim->indices, i) : i;
        indices[i] = idx < count ? (unsigned int) idx : 0;
    }

    // vertex normals (attribute 3): the file's NORMAL, else three.js GLTFLoader's computeVertexNormals
    float *normals = malloc(count * 3 * sizeof(float));
    if (normals) {
        if (normal && normal->count >= count) {
            for (size_t i = 0; i < count; i++) cgltf_accessor_read_float(normal, i, &normals[i * 3], 3);
        } else {
            gltf_compute_normals_batch(vertices, count, indices, index_count, normals);
        }
        glGenBuffers(1, &out->normal_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, out->normal_vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (count * 3 * sizeof(float)), normals, GL_STATIC_DRAW);
    }

    // morph targets (positions only)
    int morph_count = 0;
    for (size_t t = 0; t < prim->targets_count; t++)
        for (size_t a = 0; a < prim->targets[t].attributes_count; a++)
            if (prim->targets[t].attributes[a].type == cgltf_attribute_type_position) morph_count = (int) t + 1;
    if (morph_count) {
        out->morph = calloc((size_t) morph_count * count * 3, sizeof(float));
        out->morph_count = morph_count;
        for (int t = 0; out->morph && t < morph_count; t++) {
            for (size_t a = 0; a < prim->targets[t].attributes_count; a++) {
                const cgltf_attribute *attr = &prim->targets[t].attributes[a];
                if (attr->type != cgltf_attribute_type_position) continue;
                for (size_t i = 0; i < count && i < attr->data->count; i++)
                    cgltf_accessor_read_float(attr->data, i, &out->morph[((size_t) t * count + i) * 3], 3);
            }
        }
    }

    if (out->skin >= 0 && joints && weights) {
        out->joints = calloc(count * 4, sizeof(unsigned short));
        out->weights = calloc(count * 4, sizeof(float));
        for (size_t i = 0; out->joints && out->weights && i < count; i++) {
            cgltf_uint j[4] = {0};
            cgltf_accessor_read_uint(joints, i, j, 4);
            cgltf_accessor_read_float(weights, i, &out->weights[i * 4], 4);
            for (int k = 0; k < 4; k++) out->joints[i * 4 + k] = (unsigned short) j[k];
        }
    } else {
        out->skin = -1;
    }

    // Only skinned primitives deform normals on the CPU; static and morph-only primitives
    // bind out->normal_vbo directly and do not need a persistent CPU copy.
    if (out->skin >= 0) out->base_normals = normals;
    else free(normals);

    out->dynamic = out->morph_count > 0 || out->skin >= 0;
    out->index_count = (int) index_count;

    if (color) {
        float *colors = malloc(count * 3 * sizeof(float));
        if (colors) {
            for (size_t i = 0; i < count; i++) {
                float c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                if (i >= color->count || !cgltf_accessor_read_float(color, i, c, 4)) c[0] = c[1] = c[2] = 1.0f;
                memcpy(&colors[i * 3], c, 3 * sizeof(float));
            }
            glGenBuffers(1, &out->color_vbo);
            glBindBuffer(GL_ARRAY_BUFFER, out->color_vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (count * 3 * sizeof(float)), colors, GL_STATIC_DRAW);
            free(colors);
        }
    }

    if (out->dynamic) {
        out->base = vertices;
        out->vertex_count = count;
        out->indices = indices;
        indices = NULL; // kept with the primitive
        glGenBuffers(1, &out->ebo);
        glBindVertexArray(0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) (index_count * sizeof(unsigned int)), out->indices, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    } else {
        Geometry *geometry = calloc(1, sizeof(Geometry));
        if (!geometry) {
            if (out->color_vbo) glDeleteBuffers(1, &out->color_vbo);
            if (out->normal_vbo) glDeleteBuffers(1, &out->normal_vbo);
            out->color_vbo = 0;
            out->normal_vbo = 0;
            free(vertices);
            free(indices);
            return 0;
        }
        unsigned int vbo;
        glGenVertexArrays(1, &geometry->vao);
        glGenBuffers(1, &geometry->ebo);
        glGenBuffers(1, &vbo);
        out->static_vbo = vbo;
        glBindVertexArray(geometry->vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (count * sizeof(vertex)), vertices, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, geometry->ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) (index_count * sizeof(unsigned int)), indices, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vertex), NULL);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertex), (void *) (3 * sizeof(float)));
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        bind_color_attribute(out->color_vbo);
        bind_normal_attribute(out->normal_vbo);
        glBindVertexArray(0);
        geometry->index_count = (int) index_count;
        geometry_set_bounds(geometry, vertices, count);
        geometry_set_triangles(geometry, (const float *) vertices, (int) count, 5, indices, (int) index_count); // rt.h
        out->geometry = geometry;
        free(vertices);
    }
    free(indices);
    return 1;
}

static int node_in_scene(const cgltf_data *data, const cgltf_node *node) {
    const cgltf_scene *scene = data->scene ? data->scene : data->scenes_count ? &data->scenes[0] : NULL;
    while (node->parent) node = node->parent;
    if (!scene) return 1;
    for (size_t i = 0; i < scene->nodes_count; i++)
        if (scene->nodes[i] == node) return 1;
    return 0;
}

static int extension_supported(const char *name) {
    static const char *const supported[] = {"KHR_mesh_quantization", "KHR_texture_transform", "KHR_materials_emissive_strength",
                                            "KHR_materials_pbrSpecularGlossiness", "KHR_materials_unlit",
                                            "EXT_meshopt_compression"};
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++)
        if (!strcmp(name, supported[i])) return 1;
#ifdef KRUNKNATIVE_HTML_ENGINE
    if (!strcmp(name, "EXT_texture_webp")) return 1; // gltf_decode_image (the engine's simplewebp)
#endif
    return 0;
}

GltfModel *gltf_model_load(const char *path) {
    if (!path) return NULL;
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (!m->shadowed && !strcmp(m->path, path)) return m->data ? m : NULL;

    GltfModel *model = calloc(1, sizeof(GltfModel));
    if (!model) return NULL;
    const size_t path_length = strlen(path);
    model->path = malloc(path_length + 1);
    if (!model->path) {
        free(model);
        return NULL;
    }
    memcpy(model->path, path, path_length + 1);
    model->next = g_gltf_models;
    g_gltf_models = model; // failures are cached too (data NULL): not retried every frame

    cgltf_options options = {0};
    options.file.read = gltf_read_file;
    options.file.release = gltf_release_file;
    cgltf_data *data = NULL;
    cgltf_result result;
    const size_t path_len = strlen(path);
    if (path_len > 4 && !strcasecmp(path + path_len - 4, ".fbx")) {
        // FBX class models (user assets): converted to a GLB in memory by ufbx (client/src/fbx_gltf.c)
        unsigned char *glb = NULL;
        size_t glb_size = 0;
        if (!fbx_to_glb(path, &glb, &glb_size)) return NULL;
        result = cgltf_parse(&options, glb, glb_size, &data);
        free(glb);
    } else {
        result = cgltf_parse_file(&options, path, &data);
    }
    if (result != cgltf_result_success) {
        fprintf(stderr, "gltf: cannot parse %s (cgltf result %d)\n", path, (int) result);
        return NULL;
    }
    for (size_t i = 0; i < data->extensions_required_count; i++) {
        if (!extension_supported(data->extensions_required[i])) {
            fprintf(stderr, "gltf: %s requires %s, not supported\n", path, data->extensions_required[i]);
            cgltf_free(data);
            return NULL;
        }
    }
    // Five GLTF remodels of the v7.1.4 reference (weapon_2_12, 4_9, 15_5, 16_3, 17_5) carry
    // corrupt base64 buffers (melee_63's v7.1.4 copy did too; v10.0.3 serves a valid one, now installed) (length % 4 == 1, the stream shifted mid-way). v7's GLTFLoader rejects
    // them ("Failed to load buffer") and draws nothing; cgltf would decode garbage. Refuse them, so
    // the callers fall back (plain weapon / default knife) instead of drawing broken geometry.
    for (size_t i = 0; i < data->buffers_count; i++) {
        const char *uri = data->buffers[i].uri;
        const char *comma = uri && !strncmp(uri, "data:", 5) ? strchr(uri, ',') : NULL;
        if (comma && strstr(uri, ";base64") && strlen(comma + 1) % 4 == 1) {
            fprintf(stderr, "gltf: %s: buffer %zu is not valid base64 (corrupt file)\n", path, i);
            cgltf_free(data);
            return NULL;
        }
    }
    result = cgltf_load_buffers(&options, data, path);
    if (result != cgltf_result_success) {
        fprintf(stderr, "gltf: cannot load the buffers of %s (cgltf result %d)\n", path, (int) result);
        cgltf_free(data);
        return NULL;
    }
    // EXT_meshopt_compression (v7's AI / map .glb user assets): decode into the views' own data
    char meshopt_error[128];
    if (!gltf_meshopt_decode(data, meshopt_error, sizeof(meshopt_error))) {
        fprintf(stderr, "gltf: %s: EXT_meshopt_compression: %s\n", path, meshopt_error);
        cgltf_free(data);
        return NULL;
    }
    model->data = data;

    model->textures = calloc(data->images_count ? data->images_count : 1, sizeof(unsigned int));
    model->texture_tried = calloc(data->images_count ? data->images_count : 1, 1);
    model->in_scene = calloc(data->nodes_count ? data->nodes_count : 1, 1);
    model->inverse_bind = calloc(data->skins_count ? data->skins_count : 1, sizeof(float *));
    load_materials(model);
    load_inverse_bind_matrices(model, data);

    size_t capacity = 0;
    for (size_t n = 0; n < data->nodes_count; n++) {
        model->in_scene[n] = (unsigned char) node_in_scene(data, &data->nodes[n]);
        if (data->nodes[n].mesh && model->in_scene[n]) capacity += data->nodes[n].mesh->primitives_count;
    }
    model->primitives = calloc(capacity ? capacity : 1, sizeof(GltfPrimitive));
    for (size_t n = 0; model->primitives && n < data->nodes_count; n++) {
        const cgltf_node *node = &data->nodes[n];
        if (!node->mesh || !model->in_scene[n]) continue;
        for (size_t p = 0; p < node->mesh->primitives_count; p++)
            if (load_primitive(model, node, &node->mesh->primitives[p], &model->primitives[model->primitive_count]))
                model->primitive_count++;
    }
    glBindVertexArray(0);
    return model;
}

GltfModel *gltf_model_load_memory(const char *cache_key, const uint8_t *bytes, const size_t len) {
    if (!cache_key || !*cache_key || !bytes || len == 0) return NULL;
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (!m->shadowed && !strcmp(m->path, cache_key)) return m->data ? m : NULL;

    cgltf_options options = {0};
    cgltf_data *data = NULL;
    if (cgltf_parse(&options, bytes, len, &data) != cgltf_result_success) return NULL;
    for (size_t i = 0; i < data->extensions_required_count; i++) {
        if (!extension_supported(data->extensions_required[i])) {
            cgltf_free(data);
            return NULL;
        }
    }
    if (cgltf_load_buffers(&options, data, "") != cgltf_result_success) {
        cgltf_free(data);
        return NULL;
    }
    char meshopt_error[128];
    if (!gltf_meshopt_decode(data, meshopt_error, sizeof(meshopt_error))) {
        cgltf_free(data);
        return NULL;
    }

    // Link into g_gltf_models only after parsing, buffer loading, and decoding succeed
    // so failed loads never leave a zombie data == NULL cache node.
    GltfModel *model = calloc(1, sizeof(GltfModel));
    if (!model) {
        cgltf_free(data);
        return NULL;
    }
    const size_t key_len = strlen(cache_key);
    model->path = malloc(key_len + 1);
    if (!model->path) {
        free(model);
        cgltf_free(data);
        return NULL;
    }
    memcpy(model->path, cache_key, key_len + 1);
    model->data = data;
    model->next = g_gltf_models;
    g_gltf_models = model;
    model->textures = calloc(data->images_count ? data->images_count : 1, sizeof(unsigned int));
    model->texture_tried = calloc(data->images_count ? data->images_count : 1, 1);
    model->in_scene = calloc(data->nodes_count ? data->nodes_count : 1, 1);
    model->inverse_bind = calloc(data->skins_count ? data->skins_count : 1, sizeof(float *));
    load_materials(model);
    load_inverse_bind_matrices(model, data);

    size_t capacity = 0;
    for (size_t n = 0; n < data->nodes_count; n++) {
        model->in_scene[n] = (unsigned char) node_in_scene(data, &data->nodes[n]);
        if (data->nodes[n].mesh && model->in_scene[n]) capacity += data->nodes[n].mesh->primitives_count;
    }
    model->primitives = calloc(capacity ? capacity : 1, sizeof(GltfPrimitive));
    for (size_t n = 0; model->primitives && n < data->nodes_count; n++) {
        const cgltf_node *node = &data->nodes[n];
        if (!node->mesh || !model->in_scene[n]) continue;
        for (size_t p = 0; p < node->mesh->primitives_count; p++)
            if (load_primitive(model, node, &node->mesh->primitives[p], &model->primitives[model->primitive_count]))
                model->primitive_count++;
    }
    glBindVertexArray(0);
    return model;
}

int gltf_model_override(const char *path, const char *source) {
    if (!path || !source) return 0;
    // a fresh parse of `source` (a cached copy of it would be the model of an earlier import)
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (!m->shadowed && !strcmp(m->path, source)) m->shadowed = 1;
    GltfModel *fresh = gltf_model_load(source);
    if (!fresh) return 0;

    const size_t length = strlen(path);
    char *renamed = malloc(length + 1);
    if (!renamed) return 0;
    memcpy(renamed, path, length + 1);
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (m != fresh && !m->shadowed && !strcmp(m->path, path)) m->shadowed = 1;
    free(fresh->path);
    fresh->path = renamed;
    fresh->is_override = 1;
    return 1;
}

void gltf_model_restore(const char *path) {
    if (!path) return;
    for (GltfModel *m = g_gltf_models; m; m = m->next) {
        if (strcmp(m->path, path) != 0) continue;
        m->shadowed = m->is_override; // overrides out of the way for good, the original back
    }
}

void gltf_model_forget(const char *path) {
    if (!path) return;
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (!m->shadowed && !strcmp(m->path, path)) m->shadowed = 1;
}

void gltf_model_forget_all(void) {
    for (GltfModel *m = g_gltf_models; m; m = m->next)
        if (!m->shadowed && !m->is_override) m->shadowed = 1;
}

void gltf_model_evict(const char *cache_key) {
    if (!cache_key || !*cache_key) return;
    GltfModel **pp = &g_gltf_models;
    while (*pp) {
        GltfModel *m = *pp;
        if (!m->path || strcmp(m->path, cache_key) != 0) {
            pp = &m->next;
            continue;
        }
        *pp = m->next;
        if (m->data) {
            const unsigned int checker = texture_checker();
            for (size_t i = 0; i < m->data->images_count; i++) {
                const cgltf_image *img = &m->data->images[i];
                const int embedded = img->buffer_view != NULL || (img->uri && !strncmp(img->uri, "data:", 5));
                if (embedded && m->textures && m->textures[i] && m->textures[i] != checker) {
                    gl_release_texture(m->textures[i]);
                    glDeleteTextures(1, &m->textures[i]);
                }
            }
            if (m->inverse_bind) {
                for (size_t s = 0; s < m->data->skins_count; s++) free(m->inverse_bind[s]);
            }
        }
        for (size_t p = 0; p < m->primitive_count; p++) {
            GltfPrimitive *pr = &m->primitives[p];
            if (pr->geometry) {
                if (pr->geometry->vao) glDeleteVertexArrays(1, &pr->geometry->vao);
                if (pr->geometry->ebo) glDeleteBuffers(1, &pr->geometry->ebo);
                geometry_free_wire(pr->geometry);
                free(pr->geometry);
            }
            if (pr->static_vbo) glDeleteBuffers(1, &pr->static_vbo);
            if (pr->ebo) glDeleteBuffers(1, &pr->ebo);
            if (pr->color_vbo) glDeleteBuffers(1, &pr->color_vbo);
            if (pr->normal_vbo) glDeleteBuffers(1, &pr->normal_vbo);
            free(pr->base);
            free(pr->base_normals);
            free(pr->indices);
            free(pr->morph);
            free(pr->joints);
            free(pr->weights);
        }
        if (m->materials) {
            for (size_t i = 0; i < m->material_count; i++) {
                if (m->materials[i].dynamic_base_texture) {
                    gl_release_texture(m->materials[i].dynamic_base_texture);
                    glDeleteTextures(1, &m->materials[i].dynamic_base_texture);
                    m->materials[i].dynamic_base_texture = 0;
                }
            }
        }
        free(m->primitives);
        free(m->materials);
        free(m->textures);
        free(m->texture_tried);
        free(m->inverse_bind);
        free(m->in_scene);
        if (m->data) cgltf_free(m->data);
        free(m->path);
        free(m);
        return;
    }
}

size_t gltf_model_triangles(const GltfModel *model, float **out) {
    *out = NULL;
    if (!model || !model->data) return 0;
    const cgltf_data *data = model->data;
    size_t count = 0, cap = 0;
    float *tris = NULL;
    for (size_t n = 0; n < data->nodes_count; n++) {
        const cgltf_node *node = &data->nodes[n];
        if (!node->mesh || !model->in_scene[n]) continue;
        float world[16]; // column-major
        cgltf_node_transform_world(node, world);
        for (size_t p = 0; p < node->mesh->primitives_count; p++) {
            const cgltf_primitive *prim = &node->mesh->primitives[p];
            const cgltf_accessor *pos = NULL;
            for (size_t a = 0; a < prim->attributes_count; a++)
                if (prim->attributes[a].type == cgltf_attribute_type_position) pos = prim->attributes[a].data;
            if (prim->type != cgltf_primitive_type_triangles || !pos) continue;
            const size_t verts = prim->indices ? prim->indices->count : pos->count;
            for (size_t v = 0; v + 2 < verts; v += 3) {
                if (count == cap) {
                    cap = cap ? cap * 2 : 256;
                    float *grown = realloc(tris, cap * 9 * sizeof(float));
                    if (!grown) {
                        free(tris);
                        return 0;
                    }
                    tris = grown;
                }
                for (int k = 0; k < 3; k++) {
                    const size_t idx = prim->indices ? cgltf_accessor_read_index(prim->indices, v + (size_t) k) : v + (size_t) k;
                    float l[3] = {0, 0, 0};
                    cgltf_accessor_read_float(pos, idx, l, 3); // quantized / normalized as the loader reads them
                    float *o = &tris[count * 9 + (size_t) k * 3];
                    for (int r = 0; r < 3; r++) o[r] = world[r] * l[0] + world[4 + r] * l[1] + world[8 + r] * l[2] + world[12 + r];
                }
                count++;
            }
        }
    }
    *out = tris;
    return count;
}

int gltf_model_animated(const GltfModel *model) {
    return model && model->data && model->data->animations_count > 0;
}

// ---------------------------------------------------------------- instances

static void node_rest_pose(GltfInstanceNode *node, const cgltf_node *src) {
    node->t[0] = node->t[1] = node->t[2] = 0.0f;
    node->r[0] = node->r[1] = node->r[2] = 0.0f;
    node->r[3] = 1.0f;
    node->s[0] = node->s[1] = node->s[2] = 1.0f;
    if (src->has_matrix) {
        decompose(src->matrix, node->t, node->r, node->s);
        return;
    }
    if (src->has_translation) memcpy(node->t, src->translation, sizeof(node->t));
    if (src->has_rotation) memcpy(node->r, src->rotation, sizeof(node->r));
    if (src->has_scale) memcpy(node->s, src->scale, sizeof(node->s));
}

static void node_apply(GltfInstanceNode *node) {
    node->transform.position = (vec3) {node->t[0], node->t[1], node->t[2]};
    node->transform.rotation = quat_to_euler_xyz(node->r);
    node->transform.scale = (vec3) {node->s[0], node->s[1], node->s[2]};
    node->applied_rot = node->transform.rotation;
    node->root_valid = 0;
}

// The node's local matrix from its MeshTransform (T * Rx * Ry * Rz * S, mesh.c's intrinsic order),
// so a bone moved through gltf_instance_bone() deforms the skin like a sampled one.
static void node_local_from_transform(GltfInstanceNode *node) {
    const MeshTransform *tr = &node->transform;
    const float cx = cosf(tr->rotation.x), sx = sinf(tr->rotation.x);
    const float cy = cosf(tr->rotation.y), sy = sinf(tr->rotation.y);
    const float cz = cosf(tr->rotation.z), sz = sinf(tr->rotation.z);
    // R = Rx * Ry * Rz (three.js Euler XYZ)
    const float r[9] = {
        cy * cz, -cy * sz, sy,
        cx * sz + sx * sy * cz, cx * cz - sx * sy * sz, -sx * cy,
        sx * sz - cx * sy * cz, sx * cz + cx * sy * sz, cx * cy,
    };
    const float sc[3] = {tr->scale.x, tr->scale.y, tr->scale.z};
    float *m = node->local;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m[i * 4 + j] = r[i * 3 + j] * sc[j];
    }
    m[3] = tr->position.x;
    m[7] = tr->position.y;
    m[11] = tr->position.z;
    m[12] = m[13] = m[14] = 0.0f;
    m[15] = 1.0f;
    node->root_valid = 0;
}

static const float *node_root_matrix(GltfInstance *instance, const int index) {
    GltfInstanceNode *node = &instance->nodes[index];
    if (node->root_valid) return node->root;
    const cgltf_node *src = &instance->model->data->nodes[index];
    if (src->parent) {
        const float *parent = node_root_matrix(instance, (int) cgltf_node_index(instance->model->data, src->parent));
        m4_mul(parent, node->local, node->root);
    } else {
        memcpy(node->root, node->local, sizeof(node->root));
    }
    node->root_valid = 1;
    return node->root;
}

static Mesh *instance_mesh(const GltfModel *model, const GltfPrimitive *prim, Geometry *geometry) {
    BasicMaterial *material = basic_material_init();
    if (!material) return NULL;
    material->double_sided = 0;
    if (model->path) rt_materials_hint_model(material, model->path); // rt.h material classes
    if (prim->material >= 0 && (size_t) prim->material < model->material_count) {
        const GltfMaterial *m = &model->materials[prim->material];
        material->color = m->color;
        material->texture = m->dynamic_base_texture
                                ? m->dynamic_base_texture
                                : gltf_texture((GltfModel *) model, m->base_image, m->base_sampler);
        material->emissive = m->emissive;
        if (m->emissive_image >= 0) {
            material->emissive_texture =
                (m->dynamic_base_texture && m->emissive_image == m->base_image)
                    ? m->dynamic_base_texture
                    : gltf_texture((GltfModel *) model, m->emissive_image, m->emissive_sampler);
            if (material->emissive.w == 0.0f) material->emissive = (vec4) {1.0f, 1.0f, 1.0f, 1.0f};
        }
        if (m->emissive_scale != 1.0f) {
            material->emissive.x *= m->emissive_scale;
            material->emissive.y *= m->emissive_scale;
            material->emissive.z *= m->emissive_scale;
        }
        // PBR maps (basic.frag's PBR path): a map that fails to load leaves 0 and the material unchanged
        material->metal_rough_texture = gltf_texture((GltfModel *) model, m->mr_image, m->mr_sampler);
        material->ao_texture = gltf_texture((GltfModel *) model, m->ao_image, m->ao_sampler);
        material->normal_texture = gltf_texture((GltfModel *) model, m->normal_image, m->normal_sampler);
        material->metalness_factor = m->metallic;
        material->roughness_factor = m->roughness;
        material->ao_strength = m->ao_strength;
        material->normal_scale = m->normal_scale;
        material->alpha_test = m->alpha_test;
        material->base.transparent = m->blend;
        // render.js loadAnimMesh: depthWrite = !transparent for gltf/glb
        material->no_depth_write = m->blend;
        material->double_sided = m->double_sided;
        // GLTFLoader's sRGB base colour / emissive maps (kept by v10.0.3 for an asset with env, client.h)
        material->gltf_srgb_maps = m->dynamic_base_texture || m->base_image >= 0 || m->emissive_image >= 0;
        // v10.0.3 model setup (deob-10.0.3.js:233662-233669): userData.noFog, and the opt-in reflections
        if (m->no_fog) material->fog_enabled = 0;
        material->scene_env_override = m->env_override;
        if (m->env_override) material->scene_env_intensity = m->env < 4.0f ? m->env : 4.0f;
        else if (m->env > 0.0f) material->scene_env_intensity = m->env < 4.0f ? m->env : 4.0f;
    }
    material->use_vertex_color = prim->color_vbo != 0; // three.js GLTFLoader: vertexColors with COLOR_0
    // Dynamic primitives update normal_vbo alongside positions during CPU skinning.
    material->use_vertex_normal = prim->normal_vbo != 0;
    Mesh *mesh = mesh_init(geometry, (Material *) material);
    if (!mesh) material_fini((Material *) material);
    return mesh;
}

static void instance_update_skin_nodes(GltfInstance *instance) {
    const size_t nodes_count = instance->model->data->nodes_count;
#if ((defined(__GNUC__) || defined(__clang__)) && !defined(_WIN32)) || defined(__EMSCRIPTEN__)
#if !defined(__EMSCRIPTEN__)
    if (kn_mat4_trs_batch != NULL) {
#endif
        enum { CHUNK = 64 };
        size_t idx[CHUNK];
        float ts[CHUNK * 3];
        float rs[CHUNK * 4];
        float ss[CHUNK * 3];
        float mats[CHUNK * 16];
        size_t pending = 0;
        for (size_t n = 0; n < nodes_count; n++) {
            GltfInstanceNode *node = &instance->nodes[n];
            const int script_dirty =
                memcmp(&node->transform.position, node->t, sizeof(node->t)) != 0 ||
                memcmp(&node->transform.scale, node->s, sizeof(node->s)) != 0 ||
                memcmp(&node->transform.rotation, &node->applied_rot, sizeof(node->applied_rot)) != 0;
            if (script_dirty) {
                node_local_from_transform(node);
                continue;
            }
            idx[pending] = n;
            memcpy(&ts[pending * 3], node->t, sizeof(node->t));
            memcpy(&rs[pending * 4], node->r, sizeof(node->r));
            memcpy(&ss[pending * 3], node->s, sizeof(node->s));
            pending++;
            if (pending == CHUNK) {
                kn_mat4_trs_batch(mats, ts, rs, ss, pending);
                for (size_t k = 0; k < pending; k++) {
                    GltfInstanceNode *dst = &instance->nodes[idx[k]];
                    memcpy(dst->local, &mats[k * 16], sizeof(dst->local));
                    dst->root_valid = 0;
                }
                pending = 0;
            }
        }
        if (pending > 0) {
            kn_mat4_trs_batch(mats, ts, rs, ss, pending);
            for (size_t k = 0; k < pending; k++) {
                GltfInstanceNode *dst = &instance->nodes[idx[k]];
                memcpy(dst->local, &mats[k * 16], sizeof(dst->local));
                dst->root_valid = 0;
            }
        }
        return;
#if !defined(__EMSCRIPTEN__)
    }
#endif
#endif
    for (size_t n = 0; n < nodes_count; n++) node_local_from_transform(&instance->nodes[n]);
}

static void dynamic_upload(GltfInstance *instance, GltfDynamicPrimitive *d, const int update_nodes) {
    const GltfPrimitive *prim = d->primitive;
    const GltfInstanceNode *node = &instance->nodes[prim->node];
    const size_t count = prim->vertex_count;
    memcpy(d->scratch, prim->base, count * sizeof(vertex));

    if (prim->morph_count && node->weights) {
        for (int t = 0; t < prim->morph_count && t < node->weight_count; t++) {
            const float w = node->weights[t];
            if (w == 0.0f) continue;
            const float *delta = &prim->morph[(size_t) t * count * 3];
            for (size_t i = 0; i < count; i++) {
                d->scratch[i].position.x += w * delta[i * 3];
                d->scratch[i].position.y += w * delta[i * 3 + 1];
                d->scratch[i].position.z += w * delta[i * 3 + 2];
            }
        }
    }

    if (prim->skin >= 0) {
        if (update_nodes) instance_update_skin_nodes(instance);
        const cgltf_skin *skin = &instance->model->data->skins[prim->skin];
        const float *inverse_bind = instance->model->inverse_bind[prim->skin];
        float joint_stack[128 * 16];
        float *joint = skin->joints_count <= 128 ? joint_stack : malloc(skin->joints_count * 16 * sizeof(float));
        if (joint && inverse_bind) {
            float root_stack[128 * 16];
            float *roots = skin->joints_count <= 128 ? root_stack : malloc(skin->joints_count * 16 * sizeof(float));
            if (roots) {
                for (size_t j = 0; j < skin->joints_count; j++) {
                    memcpy(&roots[j * 16],
                           node_root_matrix(instance, (int) cgltf_node_index(instance->model->data, skin->joints[j])),
                           16 * sizeof(float));
                }
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
                if (kn_mat4_mul_batch != NULL) {
                    kn_mat4_mul_batch(joint, roots, inverse_bind, skin->joints_count, 0);
                } else {
                    for (size_t j = 0; j < skin->joints_count; j++)
                        m4_mul(&roots[j * 16], &inverse_bind[j * 16], &joint[j * 16]);
                }
#elif defined(__EMSCRIPTEN__)
                kn_mat4_mul_batch(joint, roots, inverse_bind, skin->joints_count, 0);
#else
                for (size_t j = 0; j < skin->joints_count; j++)
                    m4_mul(&roots[j * 16], &inverse_bind[j * 16], &joint[j * 16]);
#endif
                if (roots != root_stack) free(roots);
            } else {
                for (size_t j = 0; j < skin->joints_count; j++)
                    m4_mul(node_root_matrix(instance, (int) cgltf_node_index(instance->model->data, skin->joints[j])), &inverse_bind[j * 16], &joint[j * 16]);
            }
            const int skin_normals = prim->base_normals && d->normal_scratch && d->normal_vbo;
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
            if (kn_gltf_skin_verts != NULL) {
                if (count > 0) {
                    kn_gltf_skin_verts(&d->scratch[0].position.x, sizeof(vertex),
                                       skin_normals ? d->normal_scratch : NULL,
                                       &d->scratch[0].position.x, sizeof(vertex),
                                       skin_normals ? prim->base_normals : NULL,
                                       prim->joints, prim->weights,
                                       joint, skin->joints_count, count);
                }
                if (skin_normals) {
                    glBindBuffer(GL_ARRAY_BUFFER, d->normal_vbo);
                    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr) (count * 3 * sizeof(float)), d->normal_scratch);
                }
            } else
#elif defined(__EMSCRIPTEN__)
            {
                if (count > 0) {
                    kn_gltf_skin_verts(&d->scratch[0].position.x, sizeof(vertex),
                                       skin_normals ? d->normal_scratch : NULL,
                                       &d->scratch[0].position.x, sizeof(vertex),
                                       skin_normals ? prim->base_normals : NULL,
                                       prim->joints, prim->weights,
                                       joint, skin->joints_count, count);
                }
                if (skin_normals) {
                    glBindBuffer(GL_ARRAY_BUFFER, d->normal_vbo);
                    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr) (count * 3 * sizeof(float)), d->normal_scratch);
                }
            }
            if (0)
#endif
            if (skin_normals) {
                for (size_t i = 0; i < count; i++) {
                    const vec3 p = d->scratch[i].position;
                    const float *n = &prim->base_normals[i * 3];
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                    float total = 0.0f;
                    for (int k = 0; k < GLTF_MAX_JOINT_INFLUENCES; k++) {
                        const float w = prim->weights[i * 4 + k];
                        const unsigned short j = prim->joints[i * 4 + k];
                        if (w == 0.0f || j >= skin->joints_count) continue;
                        const float *m = &joint[j * 16];
                        px += w * (m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]);
                        py += w * (m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]);
                        pz += w * (m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]);
                        nx += w * (m[0] * n[0] + m[1] * n[1] + m[2] * n[2]);
                        ny += w * (m[4] * n[0] + m[5] * n[1] + m[6] * n[2]);
                        nz += w * (m[8] * n[0] + m[9] * n[1] + m[10] * n[2]);
                        total += w;
                    }
                    if (total > 0.0f) {
                        const float inv_total = 1.0f / total;
                        d->scratch[i].position = (vec3) {px * inv_total, py * inv_total, pz * inv_total};
                        const float len = sqrtf(nx * nx + ny * ny + nz * nz);
                        if (len > 1e-6f) {
                            const float inv_len = 1.0f / len;
                            d->normal_scratch[i * 3] = nx * inv_len;
                            d->normal_scratch[i * 3 + 1] = ny * inv_len;
                            d->normal_scratch[i * 3 + 2] = nz * inv_len;
                        } else {
                            d->normal_scratch[i * 3] = 0.0f;
                            d->normal_scratch[i * 3 + 1] = 1.0f;
                            d->normal_scratch[i * 3 + 2] = 0.0f;
                        }
                    } else {
                        d->normal_scratch[i * 3] = n[0];
                        d->normal_scratch[i * 3 + 1] = n[1];
                        d->normal_scratch[i * 3 + 2] = n[2];
                    }
                }
                glBindBuffer(GL_ARRAY_BUFFER, d->normal_vbo);
                glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr) (count * 3 * sizeof(float)), d->normal_scratch);
            } else {
                for (size_t i = 0; i < count; i++) {
                    const vec3 p = d->scratch[i].position;
                    float out[3] = {0}, total = 0.0f;
                    for (int k = 0; k < GLTF_MAX_JOINT_INFLUENCES; k++) {
                        const float w = prim->weights[i * 4 + k];
                        const unsigned short j = prim->joints[i * 4 + k];
                        if (w == 0.0f || j >= skin->joints_count) continue;
                        const float *m = &joint[j * 16];
                        out[0] += w * (m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]);
                        out[1] += w * (m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]);
                        out[2] += w * (m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]);
                        total += w;
                    }
                    if (total > 0.0f) {
                        const float inv_total = 1.0f / total;
                        d->scratch[i].position = (vec3) {out[0] * inv_total, out[1] * inv_total, out[2] * inv_total};
                    }
                }
            }
        }
        if (joint != joint_stack) free(joint);
    }

    glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr) (count * sizeof(vertex)), d->scratch);

    // rt.h: the tracer's CPU copy follows the pose (rt_scene.c refits the BLAS when tri_epoch moved)
    Geometry *geometry = d->mesh ? d->mesh->geometry : NULL;
    if (geometry && geometry->tri_positions && (size_t) geometry->tri_vertex_count == count) {
        for (size_t i = 0; i < count; i++) memcpy(&geometry->tri_positions[i * 3], &d->scratch[i].position, 3 * sizeof(float));
        geometry->tri_epoch++;
    }
}

GltfInstance *gltf_instance_create(GltfModel *model, const float time_scale) {
    if (!model || !model->data) return NULL;
    const cgltf_data *data = model->data;
    GltfInstance *instance = calloc(1, sizeof(GltfInstance));
    if (!instance) return NULL;
    instance->model = model;
    instance->root.scale = (vec3) {1.0f, 1.0f, 1.0f};
    instance->time_scale = time_scale > 0.0f ? time_scale : 1.0f;
    instance->last_now = -1.0;
    instance->nodes = calloc(data->nodes_count ? data->nodes_count : 1, sizeof(GltfInstanceNode));
    instance->meshes = calloc(model->primitive_count ? model->primitive_count : 1, sizeof(Mesh *));
    instance->mesh_names = calloc(model->primitive_count ? model->primitive_count : 1, sizeof(const char *));
    instance->mesh_materials = calloc(model->primitive_count ? model->primitive_count : 1, sizeof(int));
    instance->dynamic = calloc(model->primitive_count ? model->primitive_count : 1, sizeof(GltfDynamicPrimitive));
    if (!instance->nodes || !instance->meshes || !instance->mesh_names || !instance->mesh_materials || !instance->dynamic) {
        gltf_instance_fini(instance);
        return NULL;
    }

    for (size_t n = 0; n < data->nodes_count; n++) {
        GltfInstanceNode *node = &instance->nodes[n];
        const cgltf_node *src = &data->nodes[n];
        node->transform.rotation_order = ROTATION_ORDER_INTRINSIC;
        node->transform.parent = src->parent ? &instance->nodes[cgltf_node_index(data, src->parent)].transform : &instance->root;
        node_rest_pose(node, src);
        node_apply(node);
        if (src->mesh) {
            size_t targets = 0;
            for (size_t p = 0; p < src->mesh->primitives_count; p++)
                if (src->mesh->primitives[p].targets_count > targets) targets = src->mesh->primitives[p].targets_count;
            if (targets) {
                node->weights = calloc(targets, sizeof(float));
                node->weight_count = (int) targets;
                const float *w = src->weights_count ? src->weights : src->mesh->weights;
                const size_t wc = src->weights_count ? src->weights_count : src->mesh->weights_count;
                for (size_t i = 0; node->weights && w && i < wc && i < targets; i++) node->weights[i] = w[i];
            }
        }
    }

    for (size_t p = 0; p < model->primitive_count; p++) {
        const GltfPrimitive *prim = &model->primitives[p];
        Mesh *mesh;
        if (!prim->dynamic) {
            mesh = instance_mesh(model, prim, prim->geometry);
            if (!mesh) continue;
            mesh->transform.parent = &instance->nodes[prim->node].transform;
        } else {
            Geometry *geometry = calloc(1, sizeof(Geometry));
            GltfDynamicPrimitive *d = &instance->dynamic[instance->dynamic_count];
            d->scratch = malloc(prim->vertex_count * sizeof(vertex));
            if (!geometry || !d->scratch) {
                free(geometry);
                free(d->scratch);
                d->scratch = NULL;
                continue;
            }
            glGenVertexArrays(1, &geometry->vao);
            glGenBuffers(1, &d->vbo);
            glBindVertexArray(geometry->vao);
            glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (prim->vertex_count * sizeof(vertex)), prim->base, GL_DYNAMIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, prim->ebo);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vertex), NULL);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertex), (void *) (3 * sizeof(float)));
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            bind_color_attribute(prim->color_vbo);
            if (prim->base_normals) {
                d->normal_scratch = malloc(prim->vertex_count * 3 * sizeof(float));
                if (d->normal_scratch) {
                    memcpy(d->normal_scratch, prim->base_normals, prim->vertex_count * 3 * sizeof(float));
                    glGenBuffers(1, &d->normal_vbo);
                    glBindBuffer(GL_ARRAY_BUFFER, d->normal_vbo);
                    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (prim->vertex_count * 3 * sizeof(float)), d->normal_scratch, GL_DYNAMIC_DRAW);
                    bind_normal_attribute(d->normal_vbo);
                } else {
                    bind_normal_attribute(prim->normal_vbo);
                }
            } else {
                bind_normal_attribute(prim->normal_vbo);
            }
            glBindVertexArray(0);
            geometry->ebo = prim->ebo;
            geometry->index_count = prim->index_count;
            geometry->bound_radius = 0.0f; // deforms: never frustum-culled
            // rt.h: the bind pose; a skinned refit from d->scratch is phase 6 of doc/raytracing-plan.md
            geometry_set_triangles(geometry, (const float *) prim->base, (int) prim->vertex_count, 5, prim->indices, prim->index_count);
            mesh = instance_mesh(model, prim, geometry);
            if (!mesh) {
                glDeleteVertexArrays(1, &geometry->vao);
                glDeleteBuffers(1, &d->vbo);
                if (d->normal_vbo) glDeleteBuffers(1, &d->normal_vbo);
                geometry_free_wire(geometry);
                free(geometry);
                free(d->scratch);
                free(d->normal_scratch);
                d->vbo = 0;
                d->normal_vbo = 0;
                d->scratch = NULL;
                d->normal_scratch = NULL;
                continue;
            }
            // skinned vertices are in model-root space (the mesh node's own transform is
            // ignored, as the GLTF spec says); morph-only ones stay under their node
            mesh->transform.parent = prim->skin >= 0 ? &instance->root : &instance->nodes[prim->node].transform;
            d->primitive = prim;
            d->mesh = mesh;
            instance->dynamic_count++;
            dynamic_upload(instance, d, 1);
        }
        instance->mesh_names[instance->mesh_count] = prim->node >= 0 && data->nodes[prim->node].name ? data->nodes[prim->node].name : "";
        instance->mesh_materials[instance->mesh_count] = prim->material;
        instance->meshes[instance->mesh_count++] = mesh;
    }
    instance->next = g_gltf_instances;
    g_gltf_instances = instance;
    return instance;
}

const char *gltf_instance_mesh_name(const GltfInstance *instance, const size_t i) {
    return instance && instance->mesh_names && i < instance->mesh_count ? instance->mesh_names[i] : "";
}

// ---------------------------------------------------------------- animation

static size_t keyframe(const cgltf_accessor *input, const float t, float *u) {
    const size_t n = input->count;
    float t0 = 0.0f, t1 = 0.0f;
    cgltf_accessor_read_float(input, 0, &t0, 1);
    if (n < 2 || t <= t0) {
        *u = 0.0f;
        return 0;
    }
    cgltf_accessor_read_float(input, n - 1, &t1, 1);
    if (t >= t1) {
        *u = 1.0f;
        return n - 2;
    }
    size_t lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        float tm;
        cgltf_accessor_read_float(input, mid, &tm, 1);
        if (tm <= t) lo = mid;
        else hi = mid;
    }
    cgltf_accessor_read_float(input, lo, &t0, 1);
    cgltf_accessor_read_float(input, lo + 1, &t1, 1);
    *u = t1 > t0 ? (t - t0) / (t1 - t0) : 0.0f;
    return lo;
}

// Value `value` (width floats) of an output accessor: one VEC3/VEC4 element, or `width`
// consecutive scalars (morph weights: SCALAR accessor, one weight per target).
static void read_value(const cgltf_accessor *accessor, const size_t value, const int width, float *out) {
    if ((int) cgltf_num_components(accessor->type) == width) {
        if (!cgltf_accessor_read_float(accessor, value, out, (cgltf_size) width)) memset(out, 0, (size_t) width * sizeof(float));
        return;
    }
    for (int i = 0; i < width; i++)
        if (!cgltf_accessor_read_float(accessor, value * (size_t) width + (size_t) i, &out[i], 1)) out[i] = 0.0f;
}

// Sample a channel at time t into out[width] (rotation: quaternion, width 4).
static void sample(const cgltf_animation_sampler *sampler, const float t, const int width, const int is_rotation, float *out) {
    float u;
    const size_t k = keyframe(sampler->input, t, &u);
    const size_t keys = sampler->input->count;
    float a[64], b[64];
    if (width > 64 || !keys) return;

    if (sampler->interpolation == cgltf_interpolation_type_cubic_spline) {
        // output: (in-tangent, value, out-tangent) per key
        float in1[64], p0[64], m0[64], p1[64], t0 = 0.0f, t1 = 0.0f;
        read_value(sampler->output, k * 3 + 1, width, p0);
        if (keys < 2) {
            memcpy(out, p0, (size_t) width * sizeof(float));
            if (is_rotation) quat_normalize(out);
            return;
        }
        read_value(sampler->output, k * 3 + 2, width, m0);
        read_value(sampler->output, (k + 1) * 3, width, in1);
        read_value(sampler->output, (k + 1) * 3 + 1, width, p1);
        cgltf_accessor_read_float(sampler->input, k, &t0, 1);
        cgltf_accessor_read_float(sampler->input, k + 1, &t1, 1);
        const float dt = t1 - t0;
        const float u2 = u * u, u3 = u2 * u;
        for (int i = 0; i < width; i++)
            out[i] = (2 * u3 - 3 * u2 + 1) * p0[i] + (u3 - 2 * u2 + u) * dt * m0[i] + (-2 * u3 + 3 * u2) * p1[i] + (u3 - u2) * dt * in1[i];
        if (is_rotation) quat_normalize(out);
        return;
    }

    read_value(sampler->output, k, width, a);
    if (keys > 1) read_value(sampler->output, k + 1, width, b);
    else memcpy(b, a, (size_t) width * sizeof(float));
    if (sampler->interpolation == cgltf_interpolation_type_step) u = u >= 1.0f ? 1.0f : 0.0f;
    if (is_rotation) {
        quat_slerp(a, b, u, out);
        return;
    }
    for (int i = 0; i < width; i++) out[i] = a[i] + (b[i] - a[i]) * u;
}

static float clip_duration(const cgltf_animation *anim) {
    float duration = 0.0f;
    for (size_t s = 0; s < anim->samplers_count; s++) {
        const cgltf_accessor *input = anim->samplers[s].input;
        if (input->has_max && input->max[0] > duration) duration = input->max[0];
        else if (!input->has_max && input->count) {
            float last;
            cgltf_accessor_read_float(input, input->count - 1, &last, 1);
            if (last > duration) duration = last;
        }
    }
    return duration;
}

static void q_mul_axis(float q[4], const float ax, const float ay, const float az, const float angle) {
    const float half = angle * 0.5f;
    const float s = sinf(half);
    const float bx = ax * s, by = ay * s, bz = az * s, bw = cosf(half);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    float ox = w * bx + x * bw + y * bz - z * by;
    float oy = w * by - x * bz + y * bw + z * bx;
    float oz = w * bz + x * by - y * bx + z * bw;
    float ow = w * bw - x * bx - y * by - z * bz;
    const float len = sqrtf(ox * ox + oy * oy + oz * oz + ow * ow);
    if (len > 1e-6f) {
        q[0] = ox / len;
        q[1] = oy / len;
        q[2] = oz / len;
        q[3] = ow / len;
    }
}

static void gltf_apply_crouch_overlay(GltfInstance *instance) {
    if (!instance || instance->crouch_val <= 0.001f || !instance->model || !instance->model->data) return;
    const cgltf_data *data = instance->model->data;
    const float c = instance->crouch_val;
    for (size_t n = 0; n < data->nodes_count; n++) {
        const char *name = data->nodes[n].name;
        if (!name) continue;
        GltfInstanceNode *node = &instance->nodes[n];
        if (!strcmp(name, "Hips")) {
            node->t[1] -= 0.34f * c;
            node->t[2] -= 0.08f * c;
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, 0.22f * c);
        } else if (!strcmp(name, "Spine") || !strcmp(name, "Spine1")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, 0.16f * c);
        } else if (!strcmp(name, "Neck") || !strcmp(name, "Head")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.14f * c);
        } else if (!strcmp(name, "LeftUpLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.85f * c);
            q_mul_axis(node->r, 0.0f, 1.0f, 0.0f, 0.18f * c);
        } else if (!strcmp(name, "RightUpLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.85f * c);
            q_mul_axis(node->r, 0.0f, 1.0f, 0.0f, -0.18f * c);
        } else if (!strcmp(name, "LeftLeg") || !strcmp(name, "RightLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, 1.35f * c);
        } else if (!strcmp(name, "LeftFoot") || !strcmp(name, "RightFoot")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.45f * c);
        }
    }
}

void gltf_instance_set_crouch(GltfInstance *instance, float crouch) {
    if (!instance) return;
    if (crouch < 0.0f) crouch = 0.0f;
    if (crouch > 1.0f) crouch = 1.0f;
    instance->crouch_val = crouch;
}

static void gltf_apply_sit_overlay(GltfInstance *instance) {
    if (!instance || instance->sit_val <= 0.001f || !instance->model || !instance->model->data) return;
    const cgltf_data *data = instance->model->data;
    const float s = instance->sit_val;
    for (size_t n = 0; n < data->nodes_count; n++) {
        const char *name = data->nodes[n].name;
        if (!name) continue;
        GltfInstanceNode *node = &instance->nodes[n];
        if (!strcmp(name, "Hips")) {
            node->t[1] -= 0.42f * s;
            node->t[2] -= 0.10f * s;
        } else if (!strcmp(name, "LeftUpLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -1.52f * s);
            q_mul_axis(node->r, 0.0f, 1.0f, 0.0f, 0.10f * s);
        } else if (!strcmp(name, "RightUpLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -1.52f * s);
            q_mul_axis(node->r, 0.0f, 1.0f, 0.0f, -0.10f * s);
        } else if (!strcmp(name, "LeftLeg") || !strcmp(name, "RightLeg")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, 1.52f * s);
        } else if (!strcmp(name, "LeftArm") || !strcmp(name, "RightArm")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.35f * s);
        } else if (!strcmp(name, "LeftForeArm") || !strcmp(name, "RightForeArm")) {
            q_mul_axis(node->r, 1.0f, 0.0f, 0.0f, -0.45f * s);
        }
    }
}

void gltf_instance_set_sit(GltfInstance *instance, float sit) {
    if (!instance) return;
    if (sit < 0.0f) sit = 0.0f;
    if (sit > 1.0f) sit = 1.0f;
    instance->sit_val = sit;
}

static void instance_upload_skinned(GltfInstance *instance) {
    int nodes_updated = 0;
    for (size_t i = 0; i < instance->dynamic_count; i++) {
        if (instance->dynamic[i].primitive->skin < 0) continue;
        if (!nodes_updated) {
            instance_update_skin_nodes(instance);
            nodes_updated = 1;
        }
        dynamic_upload(instance, &instance->dynamic[i], 0);
    }
}

void gltf_instance_update(GltfInstance *instance, const double now) {
    if (!instance || !instance->model || !instance->model->data) return;
    const cgltf_data *data = instance->model->data;
    if (!data->animations_count) {
        // no clips: only script bone writes can move a skin
        instance_upload_skinned(instance);
        return;
    }

    const double dt = instance->last_now < 0.0 ? 0.0 : now - instance->last_now;
    instance->last_now = now;
    if (dt > 0.0) instance->time += dt * instance->time_scale;

    if (instance->clip_mode == GLTF_CLIPS_STOPPED) {
        // stopAllClips(): no clip drives the nodes; the pose (and script bone writes) stays
        instance_upload_skinned(instance);
        return;
    }

    // three.js playAllClips() (the default): every clip at once, LoopRepeat; playClip(name, reps):
    // that clip alone, looping (reps 0) or `reps` times then clamped on its last frame
    for (size_t a = 0; a < data->animations_count; a++) {
        if (instance->clip_mode != GLTF_CLIPS_ALL && (int) a != instance->clip) continue;
        const cgltf_animation *anim = &data->animations[a];
        const float duration = clip_duration(anim);
        float t;
        if (instance->clip_mode == GLTF_CLIPS_ALL) {
            t = duration > 0.0f ? (float) fmod(instance->time, (double) duration) : 0.0f;
        } else {
            const double elapsed = instance->time - instance->clip_start;
            if (instance->clip_mode == GLTF_CLIPS_ONCE && elapsed >= (double) duration * instance->clip_reps) t = duration;
            else t = duration > 0.0f ? (float) fmod(elapsed < 0.0 ? 0.0 : elapsed, (double) duration) : 0.0f;
        }

        for (size_t c = 0; c < anim->channels_count; c++) {
            const cgltf_animation_channel *channel = &anim->channels[c];
            if (!channel->target_node || !channel->sampler) continue;
            GltfInstanceNode *node = &instance->nodes[cgltf_node_index(data, channel->target_node)];
            switch (channel->target_path) {
                case cgltf_animation_path_type_translation: sample(channel->sampler, t, 3, 0, node->t); break;
                case cgltf_animation_path_type_rotation: sample(channel->sampler, t, 4, 1, node->r); break;
                case cgltf_animation_path_type_scale: sample(channel->sampler, t, 3, 0, node->s); break;
                case cgltf_animation_path_type_weights:
                    if (node->weights && node->weight_count <= 64) sample(channel->sampler, t, node->weight_count, 0, node->weights);
                    break;
                default: break;
            }
        }
    }

    if (instance->blend_active) {
        instance->blend_time += (float) (dt > 0.0 ? dt : 0.0);
        float u = instance->blend_duration > 0.0f ? instance->blend_time / instance->blend_duration : 1.0f;
        if (u > 1.0f) u = 1.0f;
        const float w = u * u * (3.0f - 2.0f * u);
        for (size_t n = 0; n < data->nodes_count; n++) {
            GltfInstanceNode *node = &instance->nodes[n];
            for (int k = 0; k < 3; k++) {
                node->t[k] = node->blend_t[k] + (node->t[k] - node->blend_t[k]) * w;
                node->s[k] = node->blend_s[k] + (node->s[k] - node->blend_s[k]) * w;
            }
            float b0 = node->blend_r[0], b1 = node->blend_r[1], b2 = node->blend_r[2], b3 = node->blend_r[3];
            float t0 = node->r[0], t1 = node->r[1], t2 = node->r[2], t3 = node->r[3];
            if (b0 * t0 + b1 * t1 + b2 * t2 + b3 * t3 < 0.0f) {
                t0 = -t0; t1 = -t1; t2 = -t2; t3 = -t3;
            }
            float r0 = b0 + (t0 - b0) * w;
            float r1 = b1 + (t1 - b1) * w;
            float r2 = b2 + (t2 - b2) * w;
            float r3 = b3 + (t3 - b3) * w;
            const float rlen = sqrtf(r0 * r0 + r1 * r1 + r2 * r2 + r3 * r3);
            if (rlen > 1e-6f) {
                node->r[0] = r0 / rlen;
                node->r[1] = r1 / rlen;
                node->r[2] = r2 / rlen;
                node->r[3] = r3 / rlen;
            }
        }
        if (u >= 1.0f) instance->blend_active = 0;
    }

    gltf_apply_crouch_overlay(instance);
    gltf_apply_sit_overlay(instance);

    for (size_t n = 0; n < data->nodes_count; n++) node_apply(&instance->nodes[n]);
    int nodes_updated = 0;
    for (size_t i = 0; i < instance->dynamic_count; i++) {
        if (instance->dynamic[i].primitive->skin >= 0 && !nodes_updated) {
            instance_update_skin_nodes(instance);
            nodes_updated = 1;
        }
        dynamic_upload(instance, &instance->dynamic[i], 0);
    }
}

// ---------------------------------------------------------------- script API (KrunkScript GAME.SCENE)

MeshTransform *gltf_instance_bone(GltfInstance *instance, const char *name) {
    if (!instance || !name || !instance->model || !instance->model->data) return NULL;
    const cgltf_data *data = instance->model->data;
    for (size_t s = 0; s < data->skins_count; s++) {
        for (size_t j = 0; j < data->skins[s].joints_count; j++) {
            const cgltf_node *joint = data->skins[s].joints[j];
            if (joint && joint->name && !strcmp(joint->name, name)) return &instance->nodes[cgltf_node_index(data, joint)].transform;
        }
    }
    return NULL;
}

size_t gltf_instance_node_count(const GltfInstance *instance) {
    return instance && instance->model && instance->model->data ? instance->model->data->nodes_count : 0;
}

const MeshTransform *gltf_instance_node(const GltfInstance *instance, const size_t index) {
    return index < gltf_instance_node_count(instance) ? &instance->nodes[index].transform : NULL;
}

int gltf_instance_clip_running(const GltfInstance *instance) {
    if (!instance || instance->clip_mode != GLTF_CLIPS_ONCE || !instance->model || !instance->model->data) return 0;
    if (instance->clip < 0 || (size_t) instance->clip >= instance->model->data->animations_count) return 0;
    const float duration = clip_duration(&instance->model->data->animations[instance->clip]);
    return instance->time - instance->clip_start < (double) duration * instance->clip_reps;
}

int gltf_instance_has_clip(const GltfInstance *instance, const char *clip) {
    if (!instance || !clip || !instance->model || !instance->model->data) return 0;
    const cgltf_data *data = instance->model->data;
    for (size_t a = 0; a < data->animations_count; a++)
        if (data->animations[a].name && !strcmp(data->animations[a].name, clip)) return 1;
    return 0;
}

static void gltf_snapshot_blend(GltfInstance *instance, const float duration) {
    if (!instance || !instance->nodes || !instance->model || !instance->model->data) return;
    const size_t count = instance->model->data->nodes_count;
    for (size_t n = 0; n < count; n++) {
        GltfInstanceNode *node = &instance->nodes[n];
        memcpy(node->blend_t, node->t, sizeof(node->blend_t));
        memcpy(node->blend_r, node->r, sizeof(node->blend_r));
        memcpy(node->blend_s, node->s, sizeof(node->blend_s));
    }
    instance->blend_active = 1;
    instance->blend_time = 0.0f;
    instance->blend_duration = duration;
}

void gltf_instance_play_clip(GltfInstance *instance, const char *clip, const int reps) {
    if (!instance || !clip || !instance->model || !instance->model->data) return;
    const cgltf_data *data = instance->model->data;
    int index = -1;
    for (size_t a = 0; a < data->animations_count && index < 0; a++)
        if (data->animations[a].name && !strcmp(data->animations[a].name, clip)) index = (int) a;
    if (index < 0) return; // this.anims[name] undefined: nothing happens
    if (reps > 0) {
        instance->clip_mode = GLTF_CLIPS_ONCE;
        instance->clip_reps = reps;
    } else {
        // already the looping main clip: keep playing it from where it is
        if (instance->clip_mode == GLTF_CLIPS_LOOP && instance->clip == index) return;
        // render.js playClip(name, 0): `!currAnim || !isFinite(currAnim.repetitions) ||
        // !currAnim.isRunning()`, so a loop never cuts a one-shot that is still playing
        if (gltf_instance_clip_running(instance)) return;
        instance->clip_mode = GLTF_CLIPS_LOOP;
        instance->clip_reps = 0;
    }
    if (instance->last_now >= 0.0) gltf_snapshot_blend(instance, 0.22f);
    instance->clip = index;
    instance->clip_start = instance->time;
}

void gltf_instance_stop_clips(GltfInstance *instance) {
    if (instance) instance->clip_mode = GLTF_CLIPS_STOPPED;
}

int gltf_instance_morph_weights(const GltfInstance *instance, float *out, const int max) {
    if (!instance || !instance->model || !instance->model->data) return 0;
    int count = 0;
    for (size_t n = 0; n < instance->model->data->nodes_count; n++) {
        const GltfInstanceNode *node = &instance->nodes[n];
        for (int w = 0; node->weights && w < node->weight_count; w++) {
            if (out && count < max) out[count] = node->weights[w];
            count++;
        }
    }
    return count;
}

void gltf_instance_set_morph(GltfInstance *instance, const char *target_name, float weight) {
    if (!instance || !target_name || !instance->model || !instance->model->data) return;
    weight = weight < 0.0f ? 0.0f : weight > 1.0f ? 1.0f : weight; // UTILS.limitMM(value, 0, 1)
    const cgltf_data *data = instance->model->data;
    int changed = 0;
    for (size_t n = 0; n < data->nodes_count; n++) {
        const cgltf_mesh *mesh = data->nodes[n].mesh;
        GltfInstanceNode *node = &instance->nodes[n];
        if (!mesh || !node->weights) continue;
        for (size_t t = 0; t < mesh->target_names_count && (int) t < node->weight_count; t++) {
            if (mesh->target_names[t] && !strcmp(mesh->target_names[t], target_name)) {
                node->weights[t] = weight;
                changed = 1;
            }
        }
    }
    if (!changed) return;
    int nodes_updated = 0;
    for (size_t i = 0; i < instance->dynamic_count; i++) {
        if (!instance->dynamic[i].primitive->morph_count) continue;
        if (instance->dynamic[i].primitive->skin >= 0 && !nodes_updated) {
            instance_update_skin_nodes(instance);
            nodes_updated = 1;
        }
        dynamic_upload(instance, &instance->dynamic[i], 0);
    }
}

void gltf_instance_set_time_scale(GltfInstance *instance, const float time_scale) {
    if (instance) instance->time_scale = time_scale;
}

void gltf_instance_set_visible(GltfInstance *instance, const int visible) {
    if (!instance) return;
    for (size_t i = 0; i < instance->mesh_count; i++) instance->meshes[i]->visible = visible;
}

Geometry *gltf_empty_geometry(void) {
    static Geometry geometry;
    if (!geometry.vao) {
        static const unsigned int indices[3] = {0, 0, 0};
        glGenVertexArrays(1, &geometry.vao);
        glGenBuffers(1, &geometry.ebo);
        glBindVertexArray(geometry.vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, geometry.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
        glBindVertexArray(0);
        geometry.index_count = 0; // bound_radius 0: never culled, and nothing to draw
    }
    return &geometry;
}

void scene_add_gltf(Scene *scene, const GltfInstance *instance) {
    if (!instance) return;
    for (size_t i = 0; i < instance->mesh_count; i++) scene_add_mesh(scene, instance->meshes[i]);
}

void scene_remove_gltf(Scene *scene, const GltfInstance *instance) {
    if (!instance) return;
    for (size_t i = 0; i < instance->mesh_count; i++) scene_remove_mesh(scene, instance->meshes[i]);
}

void gltf_instance_fini(GltfInstance *instance) {
    if (!instance) return;
    for (GltfInstance **pp = &g_gltf_instances; *pp; pp = &(*pp)->next) {
        if (*pp == instance) {
            *pp = instance->next;
            break;
        }
    }
    instance->next = NULL;
    for (size_t i = 0; i < instance->dynamic_count; i++) {
        GltfDynamicPrimitive *d = &instance->dynamic[i];
        if (d->mesh && d->mesh->geometry) {
            glDeleteVertexArrays(1, &d->mesh->geometry->vao); // the EBO is the model's
            geometry_free_wire(d->mesh->geometry);
            free(d->mesh->geometry);
            d->mesh->geometry = NULL;
        }
        glDeleteBuffers(1, &d->vbo);
        if (d->normal_vbo) glDeleteBuffers(1, &d->normal_vbo);
        free(d->scratch);
        free(d->normal_scratch);
    }
    for (size_t i = 0; i < instance->mesh_count; i++) mesh_fini(instance->meshes[i]);
    if (instance->nodes && instance->model && instance->model->data)
        for (size_t n = 0; n < instance->model->data->nodes_count; n++) free(instance->nodes[n].weights);
    free(instance->nodes);
    free(instance->meshes);
    free(instance->mesh_names);
    free(instance->mesh_materials);
    free(instance->dynamic);
    free(instance);
}

static int str_eq_or_icontains(const char *haystack, const char *needle) {
    if (!haystack || !haystack[0] || !needle || !needle[0]) return 0;
    if (strcmp(haystack, needle) == 0) return 1;
    const size_t nlen = strlen(needle);
    for (const char *h = haystack; *h; h++) {
        size_t i = 0;
        while (i < nlen && h[i] &&
               tolower((unsigned char) h[i]) == tolower((unsigned char) needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int gltf_material_matches(const cgltf_material *src, const char *mat_name) {
    if (!src || !mat_name || !mat_name[0]) return 0;
    if (str_eq_or_icontains(src->name, mat_name)) return 1;
    const cgltf_texture *base_tex = NULL;
    if (src->has_pbr_metallic_roughness && src->pbr_metallic_roughness.base_color_texture.texture) {
        base_tex = src->pbr_metallic_roughness.base_color_texture.texture;
    } else if (src->has_pbr_specular_glossiness && src->pbr_specular_glossiness.diffuse_texture.texture) {
        base_tex = src->pbr_specular_glossiness.diffuse_texture.texture;
    }
    if (base_tex) {
        if (str_eq_or_icontains(base_tex->name, mat_name)) return 1;
        if (base_tex->image && str_eq_or_icontains(base_tex->image->name, mat_name)) return 1;
    }
    return 0;
}

int gltf_update_material_texture(const char *mat_name, const unsigned char *rgba, const int width, const int height) {
    if (!mat_name || !mat_name[0] || !rgba) return 0;
    if (width <= 0 || width > 2048 || height <= 0 || height > 2048) return 0;
    if (!g_gltf_models) return 0;
#ifndef __EMSCRIPTEN__
    if (!glGetIntegerv || !glActiveTexture || !glBindTexture || !glGenTextures || !glTexImage2D ||
        !glTexParameteri || !glGenerateMipmap) {
        return 0;
    }
#endif

    const size_t row_bytes = (size_t) width * 4;
    unsigned char *flipped = malloc(row_bytes * (size_t) height);
    if (!flipped) return 0;
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
    if (kn_rgba_flip_y != NULL) {
        kn_rgba_flip_y(flipped, rgba, (size_t) width, (size_t) height);
    } else
#elif defined(__EMSCRIPTEN__)
    kn_rgba_flip_y(flipped, rgba, (size_t) width, (size_t) height);
    if (0)
#endif
    {
        for (int y = 0; y < height; y++) {
            // Match gltf_decode_image() bottom-row-first upload for GLTF top-left UVs (1.0f - uv[1]).
            memcpy(flipped + (size_t) (height - 1 - y) * row_bytes, rgba + (size_t) y * row_bytes, row_bytes);
        }
    }

    const unsigned int checker = texture_checker();
    const float aniso = gltf_max_anisotropy();
    int saved_gl = 0;
    GLint prev_active_unit = GL_TEXTURE0;
    GLint prev_binding_2d = 0;
    int updated = 0;
    unsigned int updated_tex[64];
    int updated_tex_count = 0;

    for (GltfModel *model = g_gltf_models; model; model = model->next) {
        if (model->shadowed || !model->data || !model->materials) continue;
        const cgltf_data *data = model->data;
        for (size_t i = 0; i < model->material_count && i < data->materials_count; i++) {
            if (!gltf_material_matches(&data->materials[i], mat_name)) continue;

            GltfMaterial *m = &model->materials[i];
            unsigned int tex = m->dynamic_base_texture;
            int created = 0;
            if (!tex && m->base_image >= 0 && (size_t) m->base_image < data->images_count && model->textures) {
                const unsigned int existing = model->textures[m->base_image];
                if (existing && existing != checker) tex = existing;
            }

            if (!saved_gl) {
                glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active_unit);
                glActiveTexture(GL_TEXTURE0);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_binding_2d);
                saved_gl = 1;
            }

            if (!tex) {
                glGenTextures(1, &tex);
                if (!tex) continue;
                m->dynamic_base_texture = tex;
                created = 1;
            }

            // Avoid re-uploading the same GL texture twice when matching materials share an image.
            int already = 0;
            if (!created) {
                for (int u = 0; u < updated_tex_count; u++) {
                    if (updated_tex[u] == tex) {
                        already = 1;
                        break;
                    }
                }
            }
            if (already) continue;

            const cgltf_sampler *sampler =
                m->base_sampler >= 0 && (size_t) m->base_sampler < data->samplers_count
                    ? &data->samplers[m->base_sampler]
                    : NULL;
            glBindTexture(GL_TEXTURE_2D, tex);
            g_active_texture = tex;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, sampler ? gl_wrap(sampler->wrap_s) : GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, sampler ? gl_wrap(sampler->wrap_t) : GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, flipped);
            glGenerateMipmap(GL_TEXTURE_2D);
            if (aniso > 1.0f) glTexParameterf(GL_TEXTURE_2D, GLTF_TEXTURE_MAX_ANISOTROPY, aniso);

            if (created) {
                for (GltfInstance *inst = g_gltf_instances; inst; inst = inst->next) {
                    if (inst->model != model || !inst->meshes || !inst->mesh_materials) continue;
                    for (size_t k = 0; k < inst->mesh_count; k++) {
                        if (inst->mesh_materials[k] != (int) i) continue;
                        Mesh *mesh = inst->meshes[k];
                        if (!mesh || !mesh->material || mesh->material->vtable != &basic_material_vtable) continue;
                        BasicMaterial *bm = (BasicMaterial *) mesh->material;
                        bm->texture = tex;
                        if (m->emissive_image >= 0 && m->emissive_image == m->base_image) bm->emissive_texture = tex;
                        bm->gltf_srgb_maps = 1;
                    }
                }
            }
            // Leave distinct emissive_image textures intact instead of overwriting them with base-color RGBA.

            if (updated_tex_count < (int) (sizeof(updated_tex) / sizeof(updated_tex[0]))) {
                updated_tex[updated_tex_count++] = tex;
            }
            updated++;
        }
    }

    if (saved_gl) {
        glBindTexture(GL_TEXTURE_2D, (GLuint) prev_binding_2d);
        g_active_texture = (unsigned int) prev_binding_2d;
        glActiveTexture((GLenum) prev_active_unit);
    }
    free(flipped);
    return updated;
}

static float gltf_clampf(const float v, const float lo, const float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int gltf_set_material_pbr(const char *mat_name, const float roughness, const float metalness,
                          const float env_intensity, const float normal_scale, const float ao_strength,
                          const float emissive_scale) {
    if (!mat_name || !mat_name[0]) return 0;
    const int match_all = strcmp(mat_name, "*") == 0;
    int updated = 0;

    for (GltfModel *model = g_gltf_models; model; model = model->next) {
        if (model->shadowed || !model->data || !model->materials) continue;
        const cgltf_data *data = model->data;
        for (size_t i = 0; i < model->material_count && i < data->materials_count; i++) {
            if (!match_all && !gltf_material_matches(&data->materials[i], mat_name)) continue;

            GltfMaterial *m = &model->materials[i];
            if (roughness >= 0.0f) m->roughness = gltf_clampf(roughness, 0.0f, 1.0f);
            if (metalness >= 0.0f) m->metallic = gltf_clampf(metalness, 0.0f, 1.0f);
            if (env_intensity >= 0.0f) {
                m->env = gltf_clampf(env_intensity, 0.0f, 4.0f);
                m->env_override = 1;
            }
            if (normal_scale >= 0.0f) m->normal_scale = gltf_clampf(normal_scale, 0.0f, 4.0f);
            if (ao_strength >= 0.0f) m->ao_strength = gltf_clampf(ao_strength, 0.0f, 2.0f);
            if (emissive_scale >= 0.0f) m->emissive_scale = gltf_clampf(emissive_scale, 0.0f, 8.0f);

            for (GltfInstance *inst = g_gltf_instances; inst; inst = inst->next) {
                if (inst->model != model || !inst->meshes || !inst->mesh_materials) continue;
                for (size_t k = 0; k < inst->mesh_count; k++) {
                    if (inst->mesh_materials[k] != (int) i) continue;
                    Mesh *mesh = inst->meshes[k];
                    if (!mesh || !mesh->material || mesh->material->vtable != &basic_material_vtable) continue;
                    BasicMaterial *bm = (BasicMaterial *) mesh->material;
                    if (roughness >= 0.0f) bm->roughness_factor = m->roughness;
                    if (metalness >= 0.0f) bm->metalness_factor = m->metallic;
                    if (env_intensity >= 0.0f) {
                        bm->scene_env_intensity = m->env;
                        bm->scene_env_override = 1;
                    }
                    if (normal_scale >= 0.0f) bm->normal_scale = m->normal_scale;
                    if (ao_strength >= 0.0f) bm->ao_strength = m->ao_strength;
                    if (emissive_scale >= 0.0f) {
                        bm->emissive.x = m->emissive.x * m->emissive_scale;
                        bm->emissive.y = m->emissive.y * m->emissive_scale;
                        bm->emissive.z = m->emissive.z * m->emissive_scale;
                    }
                }
            }
            updated++;
        }
    }
    return updated;
}
