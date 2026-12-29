// Krunker v3.1.1 sun shadow port.
//
// JS reference (render.js, three.js r121):
//   renderer.shadowMap = {enabled: true, autoUpdate: false, type: BasicShadowMap}  (settings
//   "shadows" on, "softShad"/"highResShad"/"shadowsDynamic" off by default)
//   skyLight.position = lightD * (cos v, sin v sin u, sin v cos u), target at the origin
//   skyLight.shadow.mapSize = shadowR || 1024; shadow.camera.far = shadowD || 1200 (near 0.5)
//   skyLight.shadow.bias = -0.0004
//   updateLightMap(): camera left/right = -/+shadWidth, top/bottom = +/-shadLength, from
//   map.js generate(): over CUBE objects without l/col, starting from 0,
//     a7 = min(x - sx), a8 = max(x + sx), a9 = min(z - sz), aa = max(z + sz)
//     shadLength = round(|a8 - a7| / 2.5), shadWidth = round(|aa - a9| / 2.5)
//   The map is only re-rendered on needsUpdate (map load / mesh adds), so players never
//   cast. Receivers: getShadowMask() scales the direct light only, single nearest-texel
//   compare (shadowCoord.z + bias <= depth), lit outside the camera frustum.
// Casters render their back faces (three.js shadowSide[FrontSide] = BackSide).
// Settings (render_settings.h): "shadows" off clears the map to fully lit (toggleShadowMap),
// "highResShad" uses a 4096 map; "softShad" is toggleShadQual's PCFShadowMap (deob-10.0.7.js:205957-205959;
// basic.frag krunker_shadow_mask: three r18x's 5-tap Vogel PCF); "shadowsDynamic" is toggleShadowAuto
// (:205966-205971): skyLight.shadow.autoUpdate, the map re-rendered every frame, with the players' head, body and
// legs casting (genHead / genBody / genLeg castShadow = dynamicShadows, :206746, :206770, :206791) through
// shadow_dynamic_caster, and with "highResShad" also a full model's arms and guns (:206820, :174143).
#include <gl.h>
#include <client.h>
#include <shadow.h>
#include <render_settings.h>
#include <prefabs.h>
#include <terrain.h>
#include <class_camera.h> // class_camera_player_third_person: a full (third-person) model
#include <player_class_model.h> // player_class_model_replaces_body
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- tunables (Krunker config.js / render.js defaults) -------------------------------
#define SHADOW_DEFAULT_RES 1024       // config.shadowRes (map shadowR overrides)
#define SHADOW_HIGH_RES 4096          // highResShad (restart) size, also the upper clamp
#define SHADOW_DEFAULT_FAR 1200.0f    // config.shadowDst (map shadowD overrides)
#define SHADOW_NEAR 0.5f              // three.js DirectionalLightShadow camera near
#define SHADOW_BIAS -0.0004f          // skyLight.shadow.bias
static float g_shadow_normal_bias;    // v10 skyLight.shadow.normalBias (map shadowNB), 0 in v7
#define SHADOW_LIGHT_DISTANCE 500.0f  // config.lightDistance (map lightD overrides)
#define SHADOW_EXTENT_DIVISOR 2.5f    // map.js shadLength/shadWidth = extent / 2.5

typedef struct {
    Mesh *mesh;
    unsigned char double_sided;
} ShadowCaster;

typedef struct {
    int enabled;      // a DirectionalLight exists (map.light or mode lightCol) and lighting is on
    int dirty;
    int resolution;
    float light_view_projection[16];
    float shadow_matrix[16]; // bias * projection * view: world -> [0,1] shadow coords
    float frustum_planes[6][4];

    size_t caster_count;
    size_t caster_capacity;
    ShadowCaster *casters;

    int world_active;

    unsigned int fbo;
    unsigned int depth_texture;
    unsigned int texture_resolution;
    unsigned int program;
} ShadowState;

static ShadowState shadow;

// shadowsDynamic: this frame's extra casters (shadow_dynamic_caster), drawn by shadow_update and then forgotten
static Mesh **g_dynamic_casters;
static size_t g_dynamic_count, g_dynamic_capacity;

void shadow_dynamic_caster(Mesh *mesh) {
    if (!mesh || !shadow.enabled) return;
    if (g_dynamic_count == g_dynamic_capacity) {
        const size_t capacity = g_dynamic_capacity ? g_dynamic_capacity * 2 : 128;
        Mesh **grown = realloc(g_dynamic_casters, capacity * sizeof(Mesh *));
        if (!grown) return;
        g_dynamic_casters = grown;
        g_dynamic_capacity = capacity;
    }
    g_dynamic_casters[g_dynamic_count++] = mesh;
}

static float json_number_or(const cJSON *json, const float fallback) {
    return cJSON_IsNumber(json) ? (float) cJSON_GetNumberValue(json) : fallback;
}

static int json_truthy(const cJSON *json) {
    if (!json || cJSON_IsNull(json) || cJSON_IsFalse(json)) return 0;
    if (cJSON_IsNumber(json)) return cJSON_GetNumberValue(json) != 0;
    if (cJSON_IsString(json)) return cJSON_GetStringValue(json)[0] != 0;
    return 1;
}

// three.js Matrix4.lookAt(eye, target, up) composed with the eye translation, inverted:
// the shadow camera's matrixWorldInverse (row-major).
static void shadow_look_at_inverse(const vec3 eye, float out[16]) {
    vec3 z = {eye.x, eye.y, eye.z}; // eye - target (target = origin)
    float len = sqrtf(z.x * z.x + z.y * z.y + z.z * z.z);
    if (len == 0.0f) z.z = 1.0f, len = 1.0f;
    z.x /= len; z.y /= len; z.z /= len;

    // x = up(0,1,0) x z
    vec3 x = {z.z, 0.0f, -z.x};
    if (x.x * x.x + x.z * x.z == 0.0f) {
        z.z += 0.0001f;
        len = sqrtf(z.x * z.x + z.y * z.y + z.z * z.z);
        z.x /= len; z.y /= len; z.z /= len;
        x = (vec3) {z.z, 0.0f, -z.x};
    }
    len = sqrtf(x.x * x.x + x.y * x.y + x.z * x.z);
    x.x /= len; x.y /= len; x.z /= len;

    const vec3 y = {z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};

    const float view[16] = {
        x.x, x.y, x.z, -(x.x * eye.x + x.y * eye.y + x.z * eye.z),
        y.x, y.y, y.z, -(y.x * eye.x + y.y * eye.y + y.z * eye.z),
        z.x, z.y, z.z, -(z.x * eye.x + z.y * eye.y + z.z * eye.z),
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(out, view, sizeof(view));
}

// three.js Matrix4.makeOrthographic(left, right, top, bottom, near, far) (row-major).
static void shadow_orthographic(const float left, const float right, const float top, const float bottom,
                                const float near, const float far, float out[16]) {
    const float w = 1.0f / (right - left);
    const float h = 1.0f / (top - bottom);
    const float p = 1.0f / (far - near);
    const float projection[16] = {
        2.0f * w, 0.0f, 0.0f, -(right + left) * w,
        0.0f, 2.0f * h, 0.0f, -(top + bottom) * h,
        0.0f, 0.0f, -2.0f * p, -(far + near) * p,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(out, projection, sizeof(projection));
}

// map.js generate(): shadLength (x extent) and shadWidth (z extent) of the solid cubes.
static void shadow_map_extents(const cJSON *raw, float *shad_length, float *shad_width) {
    // v7.1.4 map.js: a terrain map takes terrain.sizeX / sizeY * 1.2 (map-G)
    if (terrain_enabled_json(raw)) {
        const cJSON *w = cJSON_GetObjectItem(raw, "terrainWidth"), *h = cJSON_GetObjectItem(raw, "terrainHeight");
        const float size_x = fminf(fmaxf(cJSON_IsNumber(w) ? (float) cJSON_GetNumberValue(w) : 0.0f, 0.0f), 8000.0f);
        const float size_y = fminf(fmaxf(cJSON_IsNumber(h) ? (float) cJSON_GetNumberValue(h) : 0.0f, 0.0f), 8000.0f);
        *shad_length = size_x * 1.2f;
        *shad_width = size_y * 1.2f;
        return;
    }
    float min_x = 0.0f, max_x = 0.0f, min_z = 0.0f, max_z = 0.0f;
    const cJSON *objects = cJSON_GetObjectItem(raw, "objects");
    const cJSON *object;

    cJSON_ArrayForEach(object, objects) {
        const cJSON *id = cJSON_GetObjectItem(object, "i");
        if (cJSON_IsNumber(id) && cJSON_GetNumberValue(id) != PREFAB_CUBE) continue;
        if (json_truthy(cJSON_GetObjectItem(object, "l")) || json_truthy(cJSON_GetObjectItem(object, "col"))) continue;

        const cJSON *p = cJSON_GetObjectItem(object, "p");
        const cJSON *s = cJSON_GetObjectItem(object, "s");
        if (cJSON_GetArraySize(p) < 3 || cJSON_GetArraySize(s) < 3) continue;

        const float x = json_number_or(cJSON_GetArrayItem(p, 0), 0.0f);
        const float z = json_number_or(cJSON_GetArrayItem(p, 2), 0.0f);
        const float sx = json_number_or(cJSON_GetArrayItem(s, 0), 0.0f);
        const float sz = json_number_or(cJSON_GetArrayItem(s, 2), 0.0f);

        if (x - sx < min_x) min_x = x - sx;
        if (x + sx > max_x) max_x = x + sx;
        if (z - sz < min_z) min_z = z - sz;
        if (z + sz > max_z) max_z = z + sz;
    }

    *shad_length = roundf(fabsf(max_x - min_x) / SHADOW_EXTENT_DIVISOR);
    *shad_width = roundf(fabsf(max_z - min_z) / SHADOW_EXTENT_DIVISOR);
}

// castShadow / receiveShadow of a map object's mesh, from the v3.1.1 builders that
// map.js generate() calls (src/data/objects.js; RENDER.add sets castShadow = shadows,
// receiveShadow = shadows || shadowsR):
//   addBlock / addCylinder / addGate / addBank / addTrigger / addTerminal:
//       shadows = !shadowsR && opacity == 1                    -> both when opaque
//   addLadder: shadows = true; addPad (boost pad), addAsset: shadows + shadowsR -> both
//   addMesh (props incl. ghost/pumpkin/skeleton/knight): prefab castShadow/receiveShadow
//   addRamp, addPlane (PLANE, BILLBOARD, RUNE), addLiquid, addGrass, addWeapon,
//   addShowcase, addBombSite: shadowsR only                   -> receive only
//   addCanvas (SIGN), addLightCone, addSphere, addObjective, flags (noShadow): neither
//   zones, check points, teleporters, spawns, cameras, particles, sound emitters,
//   point lights: no mesh in v3.1.1                            -> neither
//   addMesh (the OBJ props): prefab castShadow / receiveShadow (both true for all of them)
// BOT (addAI) receives but does not cast. Caster sides follow three.js r121
// getDepthMaterial: shadowSide[material.side] (FrontSide -> BackSide, DoubleSide -> both);
// only cylinders (addCylinder: DoubleSide) and boost pads are double-sided casters.
static void shadow_prefab_flags(const Object *object, const Mesh *mesh, int *cast, int *receive, int *double_sided) {
    const int opaque = !mesh->material->transparent;
    *double_sided = 0;

    switch (object->prefab) {
        case PREFAB_CUBE:
        case PREFAB_GATE:
        case PREFAB_DEPOSIT_BOX:
        case PREFAB_TRIGGER:
        case PREFAB_TERMINAL:
            *cast = *receive = opaque;
            return;
        case PREFAB_CYLINDER:
            *cast = *receive = opaque;
            *double_sided = 1;
            return;
        case PREFAB_LADDER:
        case PREFAB_CUSTOM_ASSET:
        case PREFAB_CRATE: case PREFAB_BARREL: case PREFAB_VEHICLE: case PREFAB_STACK:
        case PREFAB_TREE: case PREFAB_CONE: case PREFAB_CONTAINER: case PREFAB_CONTAINER_R:
        case PREFAB_ACID_BARREL: case PREFAB_DOOR: case PREFAB_WINDOW: case PREFAB_TEDDY:
        case PREFAB_CARD_B: case PREFAB_PALLET: case PREFAB_EVENT: case PREFAB_POLICE:
        case PREFAB_CAGE: case PREFAB_E_BARREL:
        case PREFAB_GHOST: case PREFAB_PUMPKIN: case PREFAB_SKELETON: case PREFAB_KNIGHT:
            // FrontSide materials (addMesh: side = prefab doubleSide ? DoubleSide : FrontSide,
            // and no prop prefab is doubleSide): three.js r121 renders them into the shadow
            // map with shadowSide[FrontSide] = BackSide, i.e. back faces only. Drawing the
            // front faces too self-shadows the lit side (stripes on the vehicle).
            *cast = *receive = 1;
            return;
        case PREFAB_BOOST_PAD: // addPad: loadMesh side 2 (DoubleSide)
            *cast = *receive = 1;
            *double_sided = 1;
            return;
        case PREFAB_RAMP:
        case PREFAB_PLANE:
        case PREFAB_BILLBOARD:
        case PREFAB_RUNE:
        case PREFAB_LIQUID:
        case PREFAB_GRASS:
        case PREFAB_WEAPON_PICKUP:
        case PREFAB_SHOWCASE:
        case PREFAB_BOMB_SITE:
        case PREFAB_BOT: // addAI
            *cast = 0;
            *receive = 1;
            return;
        // v7.1.4 (map-G): ROPE_LADDER addCube shadows = opacity == 1; SPRAY / SPRITE / LIGHT_BAR
        // shadowsR (a sprite or an additive bar never shows it); the machines shadows false
        case PREFAB_ROPE_LADDER:
            *cast = *receive = opaque;
            return;
        case PREFAB_SPRAY:
            *cast = 0;
            *receive = 1;
            return;
        default: { // SIGN, LIGHT_CONE, SPHERE, OBJECTIVE, FLAG, zones, helpers, machines
            const PrefabInfo *info = prefab_info(object->prefab);
            if (info && info->geometry == PREFAB_GEO_MODEL) {
                // MapManager.addMesh: shadows = prefab castShadow, shadowsR = receiveShadow
                *cast = prefab_has_flag(object->prefab, PF_CASTSHADOW);
                *receive = *cast || prefab_has_flag(object->prefab, PF_RECEIVESHADOW);
                return;
            }
            *cast = *receive = 0;
            return;
        }
    }
}

static void shadow_add_caster(Mesh *mesh, const int double_sided) {
    if (shadow.caster_count == shadow.caster_capacity) {
        const size_t capacity = shadow.caster_capacity ? shadow.caster_capacity * 2 : 256;
        ShadowCaster *casters = realloc(shadow.casters, capacity * sizeof(ShadowCaster));
        if (!casters) return;
        shadow.casters = casters;
        shadow.caster_capacity = capacity;
    }

    shadow.casters[shadow.caster_count++] = (ShadowCaster) {mesh, (unsigned char) double_sided};
}

static int shadow_caster_cmp(const void *a, const void *b) {
    const ShadowCaster *ca = (const ShadowCaster *) a;
    const ShadowCaster *cb = (const ShadowCaster *) b;
    if (ca->double_sided != cb->double_sided) return (int) ca->double_sided - (int) cb->double_sided;
    const unsigned int va = ca->mesh && ca->mesh->geometry ? ca->mesh->geometry->vao : 0;
    const unsigned int vb = cb->mesh && cb->mesh->geometry ? cb->mesh->geometry->vao : 0;
    return (va > vb) - (va < vb);
}

static void shadow_extract_frustum(const float m[16], float planes[6][4]) {
    // Row-major clip planes: row3 +/- row0, row3 +/- row1, row3 +/- row2.
    const float raw[6][4] = {
        {m[12] + m[0], m[13] + m[1], m[14] + m[2], m[15] + m[3]},
        {m[12] - m[0], m[13] - m[1], m[14] - m[2], m[15] - m[3]},
        {m[12] + m[4], m[13] + m[5], m[14] + m[6], m[15] + m[7]},
        {m[12] - m[4], m[13] - m[5], m[14] - m[6], m[15] - m[7]},
        {m[12] + m[8], m[13] + m[9], m[14] + m[10], m[15] + m[11]},
        {m[12] - m[8], m[13] - m[9], m[14] - m[10], m[15] - m[11]},
    };
    for (int i = 0; i < 6; i++) {
        const float len = sqrtf(raw[i][0] * raw[i][0] + raw[i][1] * raw[i][1] + raw[i][2] * raw[i][2]);
        const float inv = len > 0.0f ? 1.0f / len : 0.0f;
        planes[i][0] = raw[i][0] * inv;
        planes[i][1] = raw[i][1] * inv;
        planes[i][2] = raw[i][2] * inv;
        planes[i][3] = raw[i][3] * inv;
    }
}

static int shadow_in_frustum(const Mesh *mesh) {
    const Geometry *g = mesh->geometry;
    if (!(g->bound_radius > 0.0f)) return 1;
    const float *m = mesh->transform_matrix;
    const float cx = m[0] * g->bound_center[0] + m[1] * g->bound_center[1] + m[2] * g->bound_center[2] + m[3];
    const float cy = m[4] * g->bound_center[0] + m[5] * g->bound_center[1] + m[6] * g->bound_center[2] + m[7];
    const float cz = m[8] * g->bound_center[0] + m[9] * g->bound_center[1] + m[10] * g->bound_center[2] + m[11];
    const float sx = m[0] * m[0] + m[4] * m[4] + m[8] * m[8];
    const float sy = m[1] * m[1] + m[5] * m[5] + m[9] * m[9];
    const float sz = m[2] * m[2] + m[6] * m[6] + m[10] * m[10];
    const float r = g->bound_radius * sqrtf(fmaxf(sx, fmaxf(sy, sz)));
    for (int i = 0; i < 6; i++) {
        const float *p = shadow.frustum_planes[i];
        if (p[0] * cx + p[1] * cy + p[2] * cz + p[3] < -r) return 0;
    }
    return 1;
}

// shadow_mesh_casts: every map-object mesh with its cast flag, sorted by pointer (shadow_load_map)
typedef struct {
    const Mesh *mesh;
    unsigned char casts;
} MapMeshCast;
static MapMeshCast *g_map_mesh_casts;
static size_t g_map_mesh_cast_count, g_map_mesh_cast_cap;

static int map_mesh_cast_cmp(const void *a, const void *b) {
    const Mesh *ma = ((const MapMeshCast *) a)->mesh, *mb = ((const MapMeshCast *) b)->mesh;
    return ma < mb ? -1 : ma > mb;
}

static void map_mesh_cast_add(const Mesh *mesh, const int casts) {
    if (g_map_mesh_cast_count == g_map_mesh_cast_cap) {
        const size_t cap = g_map_mesh_cast_cap ? g_map_mesh_cast_cap * 2 : 1024;
        MapMeshCast *grown = realloc(g_map_mesh_casts, cap * sizeof(MapMeshCast));
        if (!grown) return;
        g_map_mesh_casts = grown;
        g_map_mesh_cast_cap = cap;
    }
    g_map_mesh_casts[g_map_mesh_cast_count++] = (MapMeshCast) {mesh, (unsigned char) (casts ? 1 : 0)};
}

int shadow_mesh_casts(const Mesh *mesh) {
    const MapMeshCast key = {mesh, 0};
    const MapMeshCast *found = g_map_mesh_cast_count
        ? bsearch(&key, g_map_mesh_casts, g_map_mesh_cast_count, sizeof(MapMeshCast), map_mesh_cast_cmp) : NULL;
    return found ? found->casts : -1;
}

static const cJSON *g_shadow_raw; // the loaded map's JSON (shadow_environment)

// The light camera of the sun (map-G: shared by the map load and the environment zones).
static void shadow_setup_light(const int shadow_r, const int shadow_d, const float light_d) {
    const cJSON *raw = g_shadow_raw;
    shadow.enabled = g_render_lighting.enabled && g_render_lighting.light_intensity > 0.0f;
    if (!shadow.enabled || !raw) return;

    // highResShad ? 4096 : p.shadowR || shadowRes
    int resolution = shadow_r >= 0 ? shadow_r : (int) json_number_or(cJSON_GetObjectItem(raw, "shadowR"), 0.0f);
    if (resolution <= 0) resolution = SHADOW_DEFAULT_RES;
    if (client_render_settings()->high_res_shadows) resolution = SHADOW_HIGH_RES;
    if (resolution > SHADOW_HIGH_RES) resolution = SHADOW_HIGH_RES;
    shadow.resolution = resolution;

    float far = shadow_d >= 0 ? (float) shadow_d : json_number_or(cJSON_GetObjectItem(raw, "shadowD"), 0.0f); // p.shadowD || shadowDst
    if (far <= 0.0f) far = SHADOW_DEFAULT_FAR;

    const float distance = light_d >= 0.0f ? light_d : json_number_or(cJSON_GetObjectItem(raw, "lightD"), SHADOW_LIGHT_DISTANCE);
    const vec3 eye = {
        g_render_lighting.light_direction.x * distance,
        g_render_lighting.light_direction.y * distance,
        g_render_lighting.light_direction.z * distance,
    };

    float shad_length, shad_width;
    shadow_map_extents(raw, &shad_length, &shad_width);

    float view[16], projection[16];
    shadow_look_at_inverse(eye, view);
    shadow_orthographic(-shad_width, shad_width, shad_length, -shad_length, SHADOW_NEAR, far, projection);
    mat4x4(projection, view, shadow.light_view_projection);
    shadow_extract_frustum(shadow.light_view_projection, shadow.frustum_planes);

    static const float bias[16] = {
        0.5f, 0.0f, 0.0f, 0.5f,
        0.0f, 0.5f, 0.0f, 0.5f,
        0.0f, 0.0f, 0.5f, 0.5f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    mat4x4(bias, shadow.light_view_projection, shadow.shadow_matrix);
    shadow.dirty = 1;
}


void shadow_load_map(const Map *map) {
    shadow_unload_map();
    if (!map || !map->raw_data) return;

    const cJSON *raw = map->raw_data;
    // A DirectionalLight exists when map.light or the mode's lightCol is set
    // (client_apply_map_lighting gives it a non-zero intensity then); Low lighting
    // (MeshBasicMaterial) receives no light and so no shadow.
    shadow.enabled = g_render_lighting.enabled && g_render_lighting.light_intensity > 0.0f;

    for (size_t i = 0; i < map->object_count; i++) {
        const Object *object = map->objects[i];
        Mesh *mesh = object->mesh;
        if (!mesh || !mesh->material) continue;

        int cast, receive, double_sided;
        shadow_prefab_flags(object, mesh, &cast, &receive, &double_sided);
        mesh->no_shadow_receive = !receive;
        if (cast && mesh->visible) shadow_add_caster(mesh, double_sided);
        map_mesh_cast_add(mesh, cast);
    }
    if (shadow.caster_count > 1) qsort(shadow.casters, shadow.caster_count, sizeof(ShadowCaster), shadow_caster_cmp);
    if (g_map_mesh_cast_count) qsort(g_map_mesh_casts, g_map_mesh_cast_count, sizeof(MapMeshCast), map_mesh_cast_cmp);

    g_shadow_raw = raw;
    g_shadow_normal_bias = map->env.shadow_nb;
    shadow_setup_light(-1, -1, -1.0f);
}

void shadow_set_normal_bias(const float normal_bias) {
    g_shadow_normal_bias = normal_bias;
}

void shadow_mark_dirty(void) {
    if (shadow.enabled) shadow.dirty = 1;
}

// v7 render.js updateEnvironment: an ENVIRONMENT_ZONE re-creates the sun with its own
// shadowR / shadowD / lightD (and direction, already in g_render_lighting) over the map's
// shadow extents; -1 = the map's raw values.
void shadow_environment(const int shadow_r, const int shadow_d, const float light_d) {
    if (!g_shadow_raw) return;
    shadow_setup_light(shadow_r, shadow_d, light_d);
}

void shadow_unload_map(void) {
    g_shadow_raw = NULL;
    shadow.caster_count = 0;
    g_map_mesh_cast_count = 0;
    shadow.enabled = 0;
    shadow.dirty = 0;
}

static int shadow_ensure_target(void) {
    if (!shadow.program) {
        char *vert = concat(assets_path(), "shaders/shadow.vert");
        char *frag = concat(assets_path(), "shaders/shadow.frag");
        shadow.program = shader_compile(vert, frag);
        free(vert);
        free(frag);
        if (!shadow.program) return 0;
    }

    if (shadow.depth_texture && shadow.texture_resolution == (unsigned int) shadow.resolution) return 1;

    if (!shadow.fbo) glGenFramebuffers(1, &shadow.fbo);
    if (!shadow.depth_texture) glGenTextures(1, &shadow.depth_texture);

    glActiveTexture(GL_TEXTURE0 + SHADOW_TEXTURE_UNIT);
    glBindTexture(GL_TEXTURE_2D, shadow.depth_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadow.resolution, shadow.resolution, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    // BasicShadowMap: nearest texel, no hardware compare (basic.frag compares manually).
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE0);

    int previous_fbo;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, shadow.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow.depth_texture, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    const int complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, (unsigned int) previous_fbo);

    shadow.texture_resolution = (unsigned int) shadow.resolution;
    return complete;
}

static float shadow_determinant3(const float m[16]) {
    return m[0] * (m[5] * m[10] - m[6] * m[9])
         - m[1] * (m[4] * m[10] - m[6] * m[8])
         + m[2] * (m[4] * m[9] - m[5] * m[8]);
}

typedef struct {
    unsigned int vao;
    int cull;
    int front_cw;
} ShadowPassState;

static void shadow_draw_caster(Mesh *mesh, const int double_sided, const int transform, ShadowPassState *st) {
    if (!mesh->visible || !mesh->geometry || !mesh->geometry->index_count) return;
    mesh_update_transform_matrix(mesh);
    if (!shadow_in_frustum(mesh)) return;
    if (double_sided) {
        if (st->cull != 0) { glDisable(GL_CULL_FACE); st->cull = 0; }
    } else {
        // Native geometry is counter-clockwise outward; draw only back faces, and keep
        // that true for mirrored (negative-determinant) transforms.
        if (st->cull != 1) { glEnable(GL_CULL_FACE); st->cull = 1; }
        const int cw = shadow_determinant3(mesh->transform_matrix) < 0.0f ? 1 : 0;
        if (st->front_cw != cw) { glFrontFace(cw ? GL_CW : GL_CCW); st->front_cw = cw; }
    }
    glUniformMatrix4fv(transform, 1, GL_TRUE, mesh->transform_matrix);
    if (st->vao != mesh->geometry->vao) {
        glBindVertexArray(mesh->geometry->vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->geometry->ebo);
        st->vao = mesh->geometry->vao;
    }
    glDrawElements(GL_TRIANGLES, mesh->geometry->index_count, GL_UNSIGNED_INT, NULL);
}

static void shadow_color_cube_casters(const ColorCube *cube) {
    for (size_t i = 0; cube && i < cube->mesh_count; i++) shadow_dynamic_caster(cube->meshes[i]);
}

// highResShad: a full model's arms and gun meshes (deob-10.0.7.js:206820 genArms castShadow = !firstPerson && highResShad;
// :174143 the weapon loadMesh's `shadows: highResShad`, castShadow = shadows :207421). The melee, the sight, the flap and
// the charm load without `shadows` and do not cast. The first-person viewmodel is on layer 1 (:174260-174262), which the
// sun's shadow camera does not see (it takes the camera's layer 0 mask, :69767-69768): its arms and weapon never cast.
// The last frame's player casters, per player (shadow_player_casters_describe, input_script's `shadows` probe): the
// meshes shadow_draw_caster draws (visible, with geometry), split into the default body, the arms and the guns.
#define SHADOW_PROBE_PLAYERS 64
typedef struct {
    int uid, body, arms, guns;
} ShadowPlayerProbe;
static ShadowPlayerProbe g_probe[SHADOW_PROBE_PLAYERS];
static int g_probe_count;

static int shadow_drawable_since(const size_t from) {
    int n = 0;
    for (size_t i = from; i < g_dynamic_count; i++) n += g_dynamic_casters[i]->visible && g_dynamic_casters[i]->geometry;
    return n;
}

void shadow_player_casters_describe(char *out, const size_t size) {
    if (!out || !size) return;
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < g_probe_count && o + 48 < size; i++) {
        const ShadowPlayerProbe *p = &g_probe[i];
        o += (size_t) snprintf(out + o, size - o, " %d:body=%d,arms=%d,guns=%d", p->uid, p->body, p->arms, p->guns);
    }
}

static void shadow_arms_casters(const Player *player, const PlayerMesh *pm, ShadowPlayerProbe *probe) {
    if (!pm->arms || !player->loadout || !player->game) return;
    for (int slot = 0; slot < (int) player->loadout_size; slot++) {
        const PlayerArms *arms = pm->arms[slot];
        if (!arms) continue;
        const size_t arms_from = g_dynamic_count;
        for (int side = 0; side < 2; side++) {
            const PlayerArmMesh *arm = side ? arms->left : arms->right;
            if (!arm) continue;
            if (arm->upper) shadow_dynamic_caster(arm->upper);
            if (arm->joint) shadow_dynamic_caster(arm->joint);
            shadow_color_cube_casters(arm->lower);
        }
        if (probe) probe->arms += shadow_drawable_since(arms_from);
        const Weapon *weapon = player_slot_weapon(player, slot);
        if (!weapon || weapon->melee || !weapon->src) continue; // `weapon.src`: the gun's loadMesh (:174118)
        Mesh *guns[2] = {arms->weapon_right, arms->weapon_left};
        const size_t guns_from = g_dynamic_count;
        for (int j = 0; j < 2; j++) {
            // a hasAnim skin's GLTF carrier (an empty mesh) and KrunkNative's procedural hose stay out
            if (guns[j] && guns[j] != arms->hose && !arms->weapon_models[j]) shadow_dynamic_caster(guns[j]);
        }
        if (probe) probe->guns += shadow_drawable_since(guns_from);
    }
}

void shadow_player_casters(const Client *client) {
    const ClientRenderSettings *settings = client_render_settings();
    g_probe_count = 0;
    if (!shadow.enabled || !settings->dynamic_shadows || !settings->shadows || !client) return;
    for (size_t i = 0; i < client->game.player_count; i++) {
        const Player *player = client->game.players[i];
        const PlayerMesh *pm = player && player->active ? player->mesh : NULL;
        if (!pm) continue;
        ShadowPlayerProbe *probe = g_probe_count < SHADOW_PROBE_PLAYERS ? &g_probe[g_probe_count++] : NULL;
        if (probe) *probe = (ShadowPlayerProbe) {player->uid, 0, 0, 0};
        // a class model or a Prop Hunt prop stands in for the body, arms and weapons: those stay out of the scene
        // (scene_add_player_mesh), so they do not cast either
        if ((pm->class_model && player_class_model_replaces_body(pm->class_model)) || pm->prop) continue;
        // generateMeshes' full model (deob-10.0.7.js:173703): another player, or ours in a third-person camera
        const int full_model = !pm->render_you || pm->kn_third_person || class_camera_player_third_person(player);
        if (settings->high_res_shadows && full_model) shadow_arms_casters(player, pm, probe);
        const size_t body_from = g_dynamic_count;
        shadow_color_cube_casters(pm->head);
        shadow_color_cube_casters(pm->body);
        for (int k = 0; k < 2; k++) {
            shadow_color_cube_casters(pm->legs[k]);
            const PlayerCrouchedLeg *leg = pm->crouched_legs[k];
            if (!leg) continue;
            shadow_dynamic_caster(leg->upper);
            shadow_dynamic_caster(leg->joint);
            shadow_color_cube_casters(leg->lower);
        }
        if (probe) probe->body = shadow_drawable_since(body_from);
    }
}

void shadow_update(void) {
    // shadowsDynamic: skyLight.shadow.autoUpdate, a render every frame (deob-10.0.7.js:205969); toggleShadowAuto
    // also asks for one render when it changes (updateShadowMap, :205970)
    static int last_dynamic = -1;
    const ClientRenderSettings *settings = client_render_settings();
    const int dynamic = settings->dynamic_shadows && settings->shadows;
    if (shadow.enabled && (dynamic || (last_dynamic >= 0 && last_dynamic != dynamic))) shadow.dirty = 1;
    last_dynamic = dynamic;
    if (!shadow.enabled || !shadow.dirty) {
        g_dynamic_count = 0;
        return;
    }
    shadow.dirty = 0;
    if (!shadow_ensure_target()) {
        shadow.enabled = 0;
        return;
    }

    // The world may be drawn into the scaled scene target (render_target.c): restore
    // whatever framebuffer and viewport were bound.
    int viewport[4], previous_fbo;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_fbo);

    // the depth map stays on SHADOW_TEXTURE_UNIT from the last lit pass (shadow_begin_world);
    // drawing into it while bound is a feedback loop on WebGL / ANGLE
    gl_release_texture(shadow.depth_texture);
    glBindFramebuffer(GL_FRAMEBUFFER, shadow.fbo);
    glViewport(0, 0, shadow.resolution, shadow.resolution);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClearDepthf(1.0f); // GLES3 has only the float variant
    glClear(GL_DEPTH_BUFFER_BIT);
#ifndef KN_GLES
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif

    glUseProgram(shadow.program);
    g_active_shader = shadow.program;
    static unsigned int u_shadow_prog;
    static int u_light_vp = -1, u_transform = -1;
    if (u_shadow_prog != shadow.program) {
        u_shadow_prog = shadow.program;
        u_light_vp = glGetUniformLocation(shadow.program, "light_view_projection");
        u_transform = glGetUniformLocation(shadow.program, "transform");
    }
    glUniformMatrix4fv(u_light_vp, 1, GL_TRUE, shadow.light_view_projection);

    glCullFace(GL_FRONT);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    ShadowPassState st = {.vao = 0, .cull = -1, .front_cw = -1};
    for (size_t i = 0; i < shadow.caster_count; i++) shadow_draw_caster(shadow.casters[i].mesh, shadow.casters[i].double_sided, u_transform, &st);
    for (size_t i = 0; i < g_dynamic_count; i++) shadow_draw_caster(g_dynamic_casters[i], 0, u_transform, &st);
    g_dynamic_count = 0;

    glDisable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glCullFace(GL_BACK);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, (unsigned int) previous_fbo);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
}

static unsigned int g_shadow_world_gen;

typedef struct {
    unsigned int program;
    unsigned int epoch;
    unsigned int world_gen;
    int has_uniform;
    int uploaded_pass;
    int last_receive;
} ShadowUniformMemo;

static ShadowUniformMemo g_shadow_memo[4];
static unsigned int g_shadow_memo_next;

void shadow_begin_world(void) {
    // settings "shadows" off: toggleShadowMap(false) clears the map, so everything is lit.
    g_shadow_world_gen++;
    shadow.world_active = shadow.enabled && shadow.texture_resolution > 0 && client_render_settings()->shadows;
    if (!shadow.world_active) return;

    glActiveTexture(GL_TEXTURE0 + SHADOW_TEXTURE_UNIT);
    glBindTexture(GL_TEXTURE_2D, shadow.depth_texture);
    glActiveTexture(GL_TEXTURE0); // g_active_texture tracks unit 0 only
}

void shadow_end_world(void) {
    shadow.world_active = 0;
}

static GlUniform u_shadow_enabled = GL_UNIFORM_INIT("shadow_enabled");
static GlUniform u_shadow_matrix = GL_UNIFORM_INIT("shadow_matrix");
static GlUniform u_shadow_bias = GL_UNIFORM_INIT("shadow_bias");
static GlUniform u_shadow_normal_bias = GL_UNIFORM_INIT("shadow_normal_bias");
static GlUniform u_shadow_map = GL_UNIFORM_INIT("shadow_map");
static GlUniform u_shadow_soft = GL_UNIFORM_INIT("shadow_soft");

void shadow_apply_mesh_uniforms(const Mesh *mesh) {
    const unsigned int program = mesh->material->program;
    const unsigned int epoch = gl_uniform_epoch();
    ShadowUniformMemo *memo = NULL;
    for (int i = 0; i < 4; i++) {
        if (g_shadow_memo[i].program == program && g_shadow_memo[i].epoch == epoch) {
            memo = &g_shadow_memo[i];
            break;
        }
    }
    if (!memo) {
        memo = &g_shadow_memo[g_shadow_memo_next++ & 3u];
        memo->program = program;
        memo->epoch = epoch;
        memo->world_gen = 0;
        memo->has_uniform = gl_uniform_location(&u_shadow_enabled, program) >= 0;
        memo->uploaded_pass = 0;
        memo->last_receive = -1;
    }
    if (!memo->has_uniform) return;

    const int receive = shadow.world_active && !mesh->no_shadow_receive;
    if (memo->last_receive != receive) {
        gl_uniform_1i(&u_shadow_enabled, program, receive);
        memo->last_receive = receive;
    }
    if (!receive) return;

    if (memo->world_gen != g_shadow_world_gen || !memo->uploaded_pass) {
        gl_uniform_mat4(&u_shadow_matrix, program, GL_TRUE, shadow.shadow_matrix);
        gl_uniform_1f(&u_shadow_bias, program, SHADOW_BIAS);
        gl_uniform_1f(&u_shadow_normal_bias, program, g_shadow_normal_bias);
        gl_uniform_1i(&u_shadow_soft, program, client_render_settings()->soft_shadows); // softShad: PCFShadowMap
        gl_uniform_1i(&u_shadow_map, program, SHADOW_TEXTURE_UNIT);
        memo->world_gen = g_shadow_world_gen;
        memo->uploaded_pass = 1;
    }
}

void shadow_fini(void) {
    free(g_map_mesh_casts);
    g_map_mesh_casts = NULL;
    g_map_mesh_cast_count = g_map_mesh_cast_cap = 0;
    free(g_dynamic_casters);
    g_dynamic_casters = NULL;
    g_dynamic_count = g_dynamic_capacity = 0;
    memset(g_shadow_memo, 0, sizeof(g_shadow_memo));
    g_shadow_memo_next = 0;
    if (shadow.fbo) glDeleteFramebuffers(1, &shadow.fbo);
    if (shadow.depth_texture) glDeleteTextures(1, &shadow.depth_texture);
    if (shadow.program) glDeleteProgram(shadow.program);
    if (g_active_shader == shadow.program) g_active_shader = 0;
    free(shadow.casters);
    memset(&shadow, 0, sizeof(shadow));
}

int shadow_sun_map(unsigned int *texture, float matrix[16], float *bias) {
    if (!shadow.world_active || !shadow.depth_texture) return 0;
    *texture = shadow.depth_texture;
    memcpy(matrix, shadow.shadow_matrix, sizeof(shadow.shadow_matrix));
    *bias = SHADOW_BIAS;
    return 1;
}
