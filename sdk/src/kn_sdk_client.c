#include <kn_sdk_client.h>
#include <kn_wire.h>
#include <cJSON.h>

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <time.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define KN_SDK_EXPORT EMSCRIPTEN_KEEPALIVE

EM_JS(void, kn_sdk_js_on_pointer_lock, (int locked), {
    if (typeof Module !== 'undefined' && typeof Module.knSdkOnPointerLock === 'function') {
        Module.knSdkOnPointerLock(!!locked);
    }
});

EM_JS(void, kn_sdk_js_set_pointer_lock, (int want), {
    if (typeof document === 'undefined') return;
    var canvas = (typeof Module !== 'undefined' && Module.canvas) ? Module.canvas : document.querySelector('canvas');
    if (want) {
        if (canvas && canvas.requestPointerLock) {
            try {
                var p = canvas.requestPointerLock();
                if (p && typeof p.catch === 'function') p.catch(function(){});
            } catch (e) {}
        }
    } else {
        if ((document.pointerLockElement || document.webkitPointerLockElement) && document.exitPointerLock) {
            try { document.exitPointerLock(); } catch (e) {}
        }
    }
});

EM_JS(void, kn_sdk_js_on_custom_event, (const uint8_t *frame, int flen, const char *channel, const uint8_t *payload, int plen), {
    if (typeof Module === 'undefined') return;
    if (typeof Module.knSdkOnCustomEventFrame === 'function') {
        var fcopy = new Uint8Array(HEAPU8.subarray(frame, frame + flen));
        Module.knSdkOnCustomEventFrame(fcopy);
    }
});

EM_JS(void, kn_sdk_js_deliver_custom_event, (const char *channel, const uint8_t *payload, int plen), {
    if (typeof Module === 'undefined' || typeof Module.knSdkOnCustomEvent !== 'function') return;
    var ch = UTF8ToString(channel);
    var pcopy = plen > 0 ? new Uint8Array(HEAPU8.subarray(payload, payload + plen)) : new Uint8Array(0);
    Module.knSdkOnCustomEvent(ch, pcopy);
});
#else
#define KN_SDK_EXPORT
#endif

#ifdef KRUNKNATIVE_CLIENT
#include <client.h>
#include <env_map.h>
#include <gltf.h>
#include <ks_client.h>
#include <render_settings.h>
#include <spectate.h>
#include <third_person.h>
#include <ui_logic.h>
extern FT_Library g_freetype;
extern FT_Face g_game_font;
#endif

#define KN_SDK_MAX_CLASS_MODELS  64
#define KN_SDK_MAX_VIEWMODELS    128
#define KN_SDK_MAX_WORLD_WEAPONS 128
#define KN_SDK_MAX_ACC_PLAYERS   64
#define KN_SDK_MAX_WORLD_MESH_BYTES (64u * 1024u * 1024u)

typedef struct {
    int used;
    KnSdkModelInfo info;
    uint8_t *bytes;
} SdkModelEntry;

typedef struct {
    int used;
    KnSdkWorldMeshInfo info;
    uint8_t *bytes;
} SdkWorldMeshEntry;

typedef struct {
    int used;
    int player_uid;
    KnSdkAccessoryInfo slots[KN_ACC_SLOT_COUNT];
    uint8_t *bytes[KN_ACC_SLOT_COUNT];
} SdkPlayerAccEntry;

static struct {
    int initialized;
    int pending_spawn;
    int pending_spawn_class;
    int input_focus;      // 1 = canvas gameplay input active, 0 = host UI modal active
    int pointer_locked;   // current pointer lock state
    unsigned registry_gen;
    unsigned world_mesh_gen;
    unsigned world_mesh_transform_gen;

    KnSdkClientSettings settings;

    KnSdkPointerLockCb pointer_lock_cb;
    void *pointer_lock_user;

    KnSdkCustomEventCb custom_event_cb;
    void *custom_event_user;

    KnSdkKnwFrameCb knw_tx_cb;
    void *knw_tx_user;

    SdkModelEntry class_models[KN_SDK_MAX_CLASS_MODELS];
    SdkModelEntry viewmodels[KN_SDK_MAX_VIEWMODELS];
    SdkModelEntry world_weapons[KN_SDK_MAX_WORLD_WEAPONS];
    SdkPlayerAccEntry player_accs[KN_SDK_MAX_ACC_PLAYERS];
    SdkWorldMeshEntry world_meshes[KN_SDK_MAX_WORLD_MESHES];

    char script_brand[64];
    char editor_theme_json[1024];
    uint8_t *font_buf;
    size_t font_buf_len;

#ifdef KRUNKNATIVE_CLIENT
    Client *client;
#endif
} g_sdk;

static void sdk_init_defaults(void) {
    if (g_sdk.initialized) return;
    g_sdk.initialized = 1;
    g_sdk.input_focus = 1;
    g_sdk.pointer_locked = 0;
    if (g_sdk.registry_gen == 0) g_sdk.registry_gen = 1;
    if (g_sdk.world_mesh_gen == 0) g_sdk.world_mesh_gen = 1;
    if (g_sdk.world_mesh_transform_gen == 0) g_sdk.world_mesh_transform_gen = 1;

    KnSdkClientSettings *s = &g_sdk.settings;
    s->fov = 90.0f;
    s->weapon_fov = 70.0f;
    s->sensitivity_x = 1.0f;
    s->sensitivity_y = 1.0f;
    s->aim_sensitivity = 1.0f;
    s->invert_y = 0;
    s->render_scale = 1.0f;
    snprintf(s->preset, sizeof(s->preset), "high");
    s->shadows = 1;
    s->antialias = 1;
    s->lighting = 2;
    s->pbr = 1;
    s->bloom = 1;
    s->taa = 1;
    s->physical_sky = 1;
    s->volumetric_shafts = 0;
    s->local_light_shadows = 1;
    s->sharpen = 1;
    s->rt_mode = 1;
    s->rt_preset = 0;
    s->rt_scale = 0.5f;
    s->rt_samples = 1;
    s->rt_denoise = 1;
    s->master_volume = 0.7f;
    s->sfx_volume = 1.0f;
    s->show_viewmodel = 1;
    s->left_handed = 0;
    s->hide_default_hud = 0;
    s->hide_crosshair = 0;
    s->hide_default_weapon = 0;
    s->bhop_mode = -1;
    s->third_person = 0;
    s->third_person_dist = -1.0f;
    s->wall_lean = 0;
    s->weapon_bob = 0.9f;
    s->weapon_lean = 1.0f;
    s->screen_shake = 1.0f;
    s->use_damage_overlay = 1;
    s->use_damage_overlay_set = 0;
    s->disable_gamepad = 0;
#ifdef KN_SDK_EMBED
    s->env_map_intensity = 0.85f;
    s->bloom_strength = 0.12f;
#else
    s->env_map_intensity = 0.0f;
    s->bloom_strength = -1.0f;
#endif
    s->exposure = 1.0f;
    s->normal_scale = 1.0f;
    s->ao_strength = 1.0f;
    snprintf(s->crosshair_json, sizeof(s->crosshair_json), "{}");
    snprintf(s->keybinds_json, sizeof(s->keybinds_json), "{}");
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

// Parse OBJ text buffer on CPU to validate and compute vertical bounds + recenter_y.
static int parse_obj_bounds(const uint8_t *data, const size_t len,
                            float *out_min_y, float *out_max_y, float *out_recenter_y,
                            size_t *out_verts, size_t *out_faces) {
    if (!data || len == 0) return 0;
    float min_y = FLT_MAX;
    float max_y = -FLT_MAX;
    size_t verts = 0;
    size_t faces = 0;

    size_t pos = 0;
    while (pos < len) {
        size_t line_start = pos;
        while (pos < len && data[pos] != '\n' && data[pos] != '\r') pos++;
        size_t line_len = pos - line_start;
        while (pos < len && (data[pos] == '\n' || data[pos] == '\r')) pos++;

        // Trim leading whitespace
        size_t i = 0;
        while (i < line_len && (data[line_start + i] == ' ' || data[line_start + i] == '\t')) i++;
        if (i >= line_len || data[line_start + i] == '#') continue;

        if (i + 2 <= line_len && data[line_start + i] == 'v' &&
            (data[line_start + i + 1] == ' ' || data[line_start + i + 1] == '\t')) {
            char buf[256];
            size_t copy_len = line_len - (i + 1);
            if (copy_len >= sizeof(buf)) copy_len = sizeof(buf) - 1;
            memcpy(buf, data + line_start + i + 1, copy_len);
            buf[copy_len] = '\0';
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (sscanf(buf, "%f %f %f", &x, &y, &z) >= 3) {
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
                verts++;
            }
        } else if (i + 2 <= line_len && data[line_start + i] == 'f' &&
                   (data[line_start + i + 1] == ' ' || data[line_start + i + 1] == '\t')) {
            faces++;
        }
    }

    if (verts == 0) return 0;
    if (out_min_y) *out_min_y = min_y;
    if (out_max_y) *out_max_y = max_y;
    if (out_recenter_y) *out_recenter_y = -0.5f * (min_y + max_y);
    if (out_verts) *out_verts = verts;
    if (out_faces) *out_faces = faces;
    return 1;
}

// Validate a GLB 2.0 binary container and extract vertical bounds from POSITION accessors if present.
static int parse_glb_bounds(const uint8_t *data, const size_t len,
                            float *out_min_y, float *out_max_y, float *out_recenter_y,
                            size_t *out_verts, size_t *out_faces) {
    if (!data || len < 20) return 0;
    const uint32_t magic = read_le32(data);
    const uint32_t version = read_le32(data + 4);
    const uint32_t total_len = read_le32(data + 8);
    if (magic != 0x46546C67u || version != 2u || total_len < 20u || total_len > len) return 0;

    const uint32_t chunk0_len = read_le32(data + 12);
    const uint32_t chunk0_type = read_le32(data + 16);
    if (chunk0_type != 0x4E4F534Au || chunk0_len > total_len - 20u) return 0;

    float min_y = FLT_MAX;
    float max_y = -FLT_MAX;
    size_t verts = 0;
    size_t faces = 0;

    char *json_str = malloc((size_t) chunk0_len + 1);
    if (!json_str) return 0;
    memcpy(json_str, data + 20, chunk0_len);
    json_str[chunk0_len] = '\0';
    cJSON *root = cJSON_Parse(json_str);
    free(json_str);
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return 0;
    }

    const cJSON *accessors = cJSON_GetObjectItemCaseSensitive(root, "accessors");
    if (cJSON_IsArray(accessors)) {
        const cJSON *acc = NULL;
        cJSON_ArrayForEach(acc, accessors) {
            const cJSON *type = cJSON_GetObjectItemCaseSensitive(acc, "type");
            const cJSON *count = cJSON_GetObjectItemCaseSensitive(acc, "count");
            const cJSON *mn = cJSON_GetObjectItemCaseSensitive(acc, "min");
            const cJSON *mx = cJSON_GetObjectItemCaseSensitive(acc, "max");
            if (cJSON_IsString(type) && !strcmp(type->valuestring, "VEC3") &&
                cJSON_IsArray(mn) && cJSON_GetArraySize(mn) >= 3 &&
                cJSON_IsArray(mx) && cJSON_GetArraySize(mx) >= 3) {
                const cJSON *mn_y = cJSON_GetArrayItem(mn, 1);
                const cJSON *mx_y = cJSON_GetArrayItem(mx, 1);
                if (cJSON_IsNumber(mn_y) && cJSON_IsNumber(mx_y)) {
                    const float y0 = (float) mn_y->valuedouble;
                    const float y1 = (float) mx_y->valuedouble;
                    if (isfinite(y0) && isfinite(y1)) {
                        if (y0 < min_y) min_y = y0;
                        if (y1 > max_y) max_y = y1;
                    }
                }
                if (cJSON_IsNumber(count) && count->valuedouble > 0) verts += (size_t) count->valuedouble;
            }
        }
    }
    cJSON_Delete(root);

    if (min_y > max_y) {
        min_y = 0.0f;
        max_y = 0.0f;
    }
    if (out_min_y) *out_min_y = min_y;
    if (out_max_y) *out_max_y = max_y;
    if (out_recenter_y) *out_recenter_y = -0.5f * (min_y + max_y);
    if (out_verts) *out_verts = verts;
    if (out_faces) *out_faces = faces;
    return 1;
}

static unsigned sdk_next_gen(void) {
    g_sdk.registry_gen++;
    if (g_sdk.registry_gen == 0) g_sdk.registry_gen = 1;
    return g_sdk.registry_gen;
}

static unsigned sdk_next_world_mesh_gen(void) {
    g_sdk.world_mesh_gen++;
    if (g_sdk.world_mesh_gen == 0) g_sdk.world_mesh_gen = 1;
    return g_sdk.world_mesh_gen;
}

static unsigned sdk_next_world_mesh_transform_gen(void) {
    g_sdk.world_mesh_transform_gen++;
    if (g_sdk.world_mesh_transform_gen == 0) g_sdk.world_mesh_transform_gen = 1;
    return g_sdk.world_mesh_transform_gen;
}

static void free_model_entry(SdkModelEntry *e) {
    if (!e) return;
    free(e->bytes);
    memset(e, 0, sizeof(*e));
}

static void free_world_mesh_entry(SdkWorldMeshEntry *e) {
    if (!e) return;
    free(e->bytes);
    memset(e, 0, sizeof(*e));
}

KN_SDK_EXPORT void kn_sdk_client_reset(void) {
    for (int i = 0; i < KN_SDK_MAX_CLASS_MODELS; i++) free_model_entry(&g_sdk.class_models[i]);
    for (int i = 0; i < KN_SDK_MAX_VIEWMODELS; i++) free_model_entry(&g_sdk.viewmodels[i]);
    for (int i = 0; i < KN_SDK_MAX_WORLD_WEAPONS; i++) free_model_entry(&g_sdk.world_weapons[i]);
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) free_world_mesh_entry(&g_sdk.world_meshes[i]);
    for (int i = 0; i < KN_SDK_MAX_ACC_PLAYERS; i++) {
        for (int s = 0; s < KN_ACC_SLOT_COUNT; s++) {
            free(g_sdk.player_accs[i].bytes[s]);
        }
        memset(&g_sdk.player_accs[i], 0, sizeof(g_sdk.player_accs[i]));
    }
    g_sdk.pointer_lock_cb = NULL;
    g_sdk.pointer_lock_user = NULL;
    g_sdk.custom_event_cb = NULL;
    g_sdk.custom_event_user = NULL;
    g_sdk.knw_tx_cb = NULL;
    g_sdk.knw_tx_user = NULL;
    g_sdk.initialized = 0;
    g_sdk.registry_gen++;
    if (g_sdk.registry_gen == 0) g_sdk.registry_gen = 1;
    g_sdk.world_mesh_gen++;
    if (g_sdk.world_mesh_gen == 0) g_sdk.world_mesh_gen = 1;
    g_sdk.world_mesh_transform_gen++;
    if (g_sdk.world_mesh_transform_gen == 0) g_sdk.world_mesh_transform_gen = 1;
    sdk_init_defaults();
}

#ifdef KRUNKNATIVE_CLIENT
static void sdk_apply_settings_to_engine(const KnSdkClientSettings *s);

void kn_sdk_client_bind(void *client) {
    sdk_init_defaults();
    g_sdk.client = (Client *) client;
    sdk_apply_settings_to_engine(&g_sdk.settings);
    // Flush any font registered before FreeType finished initializing.
    if (g_sdk.font_buf && g_sdk.font_buf_len > 0 && g_freetype) {
        FT_Face next_face = NULL;
        if (FT_New_Memory_Face(g_freetype, (const FT_Byte *) g_sdk.font_buf, (FT_Long) g_sdk.font_buf_len, 0, &next_face) == 0) {
            if (g_game_font) FT_Done_Face(g_game_font);
            g_game_font = next_face;
        }
    }
}
#endif

KN_SDK_EXPORT void kn_sdk_client_set_input_focus(int canvas_focused) {
    sdk_init_defaults();
    const int focused = canvas_focused ? 1 : 0;
    g_sdk.input_focus = focused;
    if (!focused) {
        kn_sdk_client_set_pointer_lock(0);
#ifdef KRUNKNATIVE_CLIENT
        if (g_sdk.client) g_sdk.client->mouse_state.locked = 0;
        ui_controls_reset_keys();
#endif
    }
}

KN_SDK_EXPORT int kn_sdk_client_get_input_focus(void) {
    sdk_init_defaults();
    return g_sdk.input_focus;
}

KN_SDK_EXPORT void kn_sdk_client_notify_pointer_lock(int locked) {
    sdk_init_defaults();
    int next = locked ? 1 : 0;
    if (next && !g_sdk.input_focus) {
#ifdef __EMSCRIPTEN__
        kn_sdk_js_set_pointer_lock(0);
#endif
        next = 0;
    }
#ifdef KRUNKNATIVE_CLIENT
    if (g_sdk.client) {
        g_sdk.client->mouse_state.locked = next;
        if (!next) ui_controls_reset_keys();
    }
#endif
    if (g_sdk.pointer_locked == next) return;
    g_sdk.pointer_locked = next;
    if (g_sdk.pointer_lock_cb) {
        g_sdk.pointer_lock_cb(next, g_sdk.pointer_lock_user);
    }
#ifdef __EMSCRIPTEN__
    kn_sdk_js_on_pointer_lock(next);
#endif
}

KN_SDK_EXPORT void kn_sdk_client_set_pointer_lock(int locked) {
    sdk_init_defaults();
    const int want = (locked && g_sdk.input_focus) ? 1 : 0;
#ifdef __EMSCRIPTEN__
    kn_sdk_js_set_pointer_lock(want);
#endif
#ifdef KRUNKNATIVE_CLIENT
    if (g_sdk.client && g_sdk.client->window) {
        if (!want) {
            glfwSetInputMode(g_sdk.client->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        }
#ifndef __EMSCRIPTEN__
        else {
            glfwSetInputMode(g_sdk.client->window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        }
#endif
        g_sdk.client->mouse_state.locked = want;
        if (!want) ui_controls_reset_keys();
    }
#endif
    kn_sdk_client_notify_pointer_lock(want);
}

KN_SDK_EXPORT int kn_sdk_client_get_pointer_lock(void) {
    sdk_init_defaults();
    return g_sdk.pointer_locked;
}

void kn_sdk_client_set_pointer_lock_cb(KnSdkPointerLockCb cb, void *user) {
    sdk_init_defaults();
    g_sdk.pointer_lock_cb = cb;
    g_sdk.pointer_lock_user = user;
}

#ifdef KRUNKNATIVE_CLIENT
static void sdk_push_setting_float(const char *key, float val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.4g", (double) val);
    ui_settings_set_string(key, buf);
}

static void sdk_push_setting_bool(const char *key, int val) {
    ui_settings_set_string(key, val ? "true" : "false");
}

static void sdk_apply_settings_to_engine(const KnSdkClientSettings *s) {
    if (!ui_settings_loaded()) ui_settings_load();
    sdk_push_setting_float("fov", s->fov);
    sdk_push_setting_float("fpsFOV", s->weapon_fov);
    sdk_push_setting_float("sensitivityX", s->sensitivity_x);
    sdk_push_setting_float("sensitivityY", s->sensitivity_y);
    sdk_push_setting_float("aimSensitivityX", s->aim_sensitivity);
    sdk_push_setting_float("aimSensitivityY", s->aim_sensitivity);
    sdk_push_setting_bool("invertY", s->invert_y);
    sdk_push_setting_float("resolution", s->render_scale);
    sdk_push_setting_bool("shadows", s->shadows);
    sdk_push_setting_bool("antiAlias", s->antialias);
    sdk_push_setting_float("lighting", (float) s->lighting);
    sdk_push_setting_bool("weaponShine", s->pbr);
    const int eff_rt_mode = (s->rt_mode > 0) ? s->rt_mode : (s->pbr ? 1 : 0);
    sdk_push_setting_float("rtMode", (float) eff_rt_mode);
    sdk_push_setting_float("rtPreset", (float) s->rt_preset);
    sdk_push_setting_bool("rtBloom", s->bloom);
    sdk_push_setting_bool("rtTaa", s->taa);
    sdk_push_setting_bool("rtSky", s->physical_sky);
    sdk_push_setting_bool("rtShafts", s->volumetric_shafts);
    sdk_push_setting_bool("rtLocalLights", s->local_light_shadows);
    sdk_push_setting_float("rtSharpen", (float) s->sharpen);
    sdk_push_setting_float("rtScale", s->rt_scale);
    sdk_push_setting_float("rtSamples", (float) s->rt_samples);
    sdk_push_setting_bool("rtDenoise", s->rt_denoise);
    sdk_push_setting_float("sound", s->master_volume);
    sdk_push_setting_float("assetVolume", s->sfx_volume);
    sdk_push_setting_bool("showWeapon", s->show_viewmodel);
    sdk_push_setting_bool("showWeaponSec", s->show_viewmodel);
    sdk_push_setting_bool("showWeaponMel", s->show_viewmodel);
    sdk_push_setting_bool("leftHand", s->left_handed);

    // Forward recognized crosshair sub-keys if crosshair_json is a JSON object.
    cJSON *ch = cJSON_Parse(s->crosshair_json);
    if (cJSON_IsObject(ch)) {
        const cJSON *item = NULL;
        if ((item = cJSON_GetObjectItemCaseSensitive(ch, "type")) && cJSON_IsNumber(item))
            sdk_push_setting_float("crosshairSho", (float) item->valuedouble);
        if ((item = cJSON_GetObjectItemCaseSensitive(ch, "color")) && cJSON_IsString(item))
            ui_settings_set_string("crosshairColor", item->valuestring);
        if ((item = cJSON_GetObjectItemCaseSensitive(ch, "shadow")) && cJSON_IsString(item))
            ui_settings_set_string("crosshairShadow", item->valuestring);
        if ((item = cJSON_GetObjectItemCaseSensitive(ch, "image")) && cJSON_IsString(item))
            ui_settings_set_string("crosshairImage", item->valuestring);
        if ((item = cJSON_GetObjectItemCaseSensitive(ch, "always")) && cJSON_IsBool(item))
            sdk_push_setting_bool("crosshairAlways", cJSON_IsTrue(item));
    }
    if (ch) cJSON_Delete(ch);

    if (s->hide_crosshair) {
        sdk_push_setting_float("crosshairSho", 0.0f);
        sdk_push_setting_float("crosshairShoM", 0.0f);
        sdk_push_setting_bool("crosshairDot", 0);
        sdk_push_setting_bool("crosshairDotM", 0);
        sdk_push_setting_bool("crosshairAlways", 0);
        sdk_push_setting_bool("crosshairAlwaysM", 0);
    }
    if (s->hide_default_hud) {
        sdk_push_setting_bool("showUI", 0);
    }

    if (s->bhop_mode >= 0) {
        ui_bhop_set_mode(s->bhop_mode);
        ui_bhop_set_bind("");
    }

    third_person_set_sdk(g_sdk.client, s->third_person, s->third_person_dist, s->third_person_shoulder);

    sdk_push_setting_bool("wallLean", s->wall_lean);
    sdk_push_setting_float("weaponBob", s->weapon_bob);
    sdk_push_setting_float("weaponLean", s->weapon_lean);
    sdk_push_setting_bool("screenShake", s->screen_shake > 0.0f ? 1 : 0);
    const int eff_damage_overlay = s->use_damage_overlay_set ? s->use_damage_overlay : (s->hide_default_hud ? 0 : 1);
    sdk_push_setting_bool("useDamageOverlay", eff_damage_overlay);
    sdk_push_setting_bool("disableCons", s->disable_gamepad);
    basic_material_set_sdk_pbr(s->env_map_intensity, s->exposure, s->normal_scale, s->ao_strength);
    render_target_set_sdk_bloom_strength(s->bloom_strength);
}
#endif

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void apply_preset_defaults(KnSdkClientSettings *s, const char *preset) {
    if (!preset) return;
    if (!strcmp(preset, "low")) {
        snprintf(s->preset, sizeof(s->preset), "low");
        s->render_scale = 0.6f;
        s->shadows = 0;
        s->antialias = 0;
        s->lighting = 0;
        s->pbr = 0;
        s->bloom = 0;
        s->taa = 0;
        s->physical_sky = 0;
        s->volumetric_shafts = 0;
        s->local_light_shadows = 0;
        s->sharpen = 0;
        s->rt_mode = 0;
        s->rt_preset = 0;
    } else if (!strcmp(preset, "medium")) {
        snprintf(s->preset, sizeof(s->preset), "medium");
        s->render_scale = 0.85f;
        s->shadows = 0;
        s->antialias = 1;
        s->lighting = 1;
        s->pbr = 0;
        s->bloom = 0;
        s->taa = 0;
        s->physical_sky = 0;
        s->volumetric_shafts = 0;
        s->local_light_shadows = 0;
        s->sharpen = 0;
        s->rt_mode = 0;
        s->rt_preset = 0;
    } else if (!strcmp(preset, "cinematic")) {
        snprintf(s->preset, sizeof(s->preset), "cinematic");
        s->render_scale = 1.0f;
        s->shadows = 1;
        s->antialias = 1;
        s->lighting = 2;
        s->pbr = 1;
        s->bloom = 1;
        s->taa = 1;
        s->physical_sky = 1;
        s->volumetric_shafts = 1;
        s->local_light_shadows = 1;
        s->sharpen = 1;
        s->rt_mode = 3;
        s->rt_preset = 1;
        s->rt_samples = 2;
        s->rt_denoise = 1;
    } else if (!strcmp(preset, "ultra")) {
        snprintf(s->preset, sizeof(s->preset), "ultra");
        s->render_scale = 1.0f;
        s->shadows = 1;
        s->antialias = 1;
        s->lighting = 2;
        s->pbr = 1;
        s->bloom = 1;
        s->taa = 1;
        s->physical_sky = 1;
        s->volumetric_shafts = 1;
        s->local_light_shadows = 1;
        s->sharpen = 2;
        s->rt_mode = 3;
        s->rt_preset = 0;
        s->rt_samples = 2;
        s->rt_denoise = 1;
    } else {
        snprintf(s->preset, sizeof(s->preset), "high");
        s->render_scale = 1.0f;
        s->shadows = 1;
        s->antialias = 1;
        s->lighting = 2;
        s->pbr = 1;
        s->bloom = 1;
        s->taa = 1;
        s->physical_sky = 1;
        s->volumetric_shafts = 0;
        s->local_light_shadows = 1;
        s->sharpen = 1;
        s->rt_mode = 1;
        s->rt_preset = 0;
    }
}

KN_SDK_EXPORT int kn_sdk_client_apply_settings_json(const char *json) {
    sdk_init_defaults();
    if (!json || !*json) return 0;

    cJSON *root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return 0;
    }

    KnSdkClientSettings *s = &g_sdk.settings;
    const cJSON *it = NULL;

    // Apply preset first so explicit overrides in the same JSON object take precedence.
    it = cJSON_GetObjectItemCaseSensitive(root, "preset");
    if (!cJSON_IsString(it)) it = cJSON_GetObjectItemCaseSensitive(root, "graphicsPreset");
    if (cJSON_IsString(it) && it->valuestring) apply_preset_defaults(s, it->valuestring);

    if ((it = cJSON_GetObjectItemCaseSensitive(root, "fov")) && cJSON_IsNumber(it))
        s->fov = clampf((float) it->valuedouble, 50.0f, 150.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "weaponFov")) && cJSON_IsNumber(it))
        s->weapon_fov = clampf((float) it->valuedouble, 40.0f, 140.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "sensitivityX")) && cJSON_IsNumber(it))
        s->sensitivity_x = clampf((float) it->valuedouble, 0.05f, 20.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "sensitivityY")) && cJSON_IsNumber(it))
        s->sensitivity_y = clampf((float) it->valuedouble, 0.05f, 20.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "aimSensitivity")) && cJSON_IsNumber(it))
        s->aim_sensitivity = clampf((float) it->valuedouble, 0.05f, 20.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "invertY")) && cJSON_IsBool(it))
        s->invert_y = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "renderScale")) && cJSON_IsNumber(it))
        s->render_scale = clampf((float) it->valuedouble, 0.25f, 2.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "shadows")) && cJSON_IsBool(it))
        s->shadows = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "antialias")) && cJSON_IsBool(it))
        s->antialias = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "lighting")) && cJSON_IsNumber(it))
        s->lighting = (int) clampf((float) it->valuedouble, 0.0f, 2.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "pbr")) && cJSON_IsBool(it))
        s->pbr = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "bloom")) && cJSON_IsBool(it))
        s->bloom = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "taa")) && cJSON_IsBool(it))
        s->taa = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "physicalSky")) && cJSON_IsBool(it))
        s->physical_sky = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "volumetricShafts")) && cJSON_IsBool(it))
        s->volumetric_shafts = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "localLightShadows")) && cJSON_IsBool(it))
        s->local_light_shadows = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "sharpen")) && cJSON_IsNumber(it))
        s->sharpen = (int) clampf((float) it->valuedouble, 0.0f, 3.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "rtMode")) && cJSON_IsNumber(it))
        s->rt_mode = (int) clampf((float) it->valuedouble, 0.0f, 3.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "rtPreset")) && cJSON_IsNumber(it))
        s->rt_preset = (int) clampf((float) it->valuedouble, 0.0f, 1.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "rtScale")) && cJSON_IsNumber(it))
        s->rt_scale = clampf((float) it->valuedouble, 0.25f, 1.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "rtSamples")) && cJSON_IsNumber(it))
        s->rt_samples = (int) clampf((float) it->valuedouble, 1.0f, 8.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "rtDenoise")) && cJSON_IsBool(it))
        s->rt_denoise = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "masterVolume")) && cJSON_IsNumber(it))
        s->master_volume = clampf((float) it->valuedouble, 0.0f, 1.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "sfxVolume")) && cJSON_IsNumber(it))
        s->sfx_volume = clampf((float) it->valuedouble, 0.0f, 1.0f);
    const int prev_show_viewmodel = s->show_viewmodel;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "showViewmodel")) && cJSON_IsBool(it))
        s->show_viewmodel = cJSON_IsTrue(it) ? 1 : 0;
#ifdef KRUNKNATIVE_CLIENT
    if (s->show_viewmodel && !prev_show_viewmodel && g_sdk.client && g_sdk.client->me) {
        player_trigger_swap_anim(g_sdk.client->me);
    }
#endif
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "leftHanded")) && cJSON_IsBool(it))
        s->left_handed = cJSON_IsTrue(it) ? 1 : 0;
    const int prev_hide_default_weapon = s->hide_default_weapon;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "hideDefaultHud")) && cJSON_IsBool(it))
        s->hide_default_hud = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "hideCrosshair")) && cJSON_IsBool(it))
        s->hide_crosshair = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "hideDefaultWeapon")) && cJSON_IsBool(it))
        s->hide_default_weapon = cJSON_IsTrue(it) ? 1 : 0;
    if (s->hide_default_weapon != prev_hide_default_weapon) sdk_next_gen();

    if ((it = cJSON_GetObjectItemCaseSensitive(root, "bhopMode")) && cJSON_IsNumber(it))
        s->bhop_mode = (int) clampf((float) it->valuedouble, 0.0f, 5.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "thirdPerson")) && cJSON_IsBool(it))
        s->third_person = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "thirdPersonDist")) && cJSON_IsNumber(it))
        s->third_person_dist = clampf((float) it->valuedouble, 0.0f, 64.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "thirdPersonShoulder")) && cJSON_IsBool(it))
        s->third_person_shoulder = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "wallLean")) && cJSON_IsBool(it))
        s->wall_lean = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "weaponBob")) && cJSON_IsNumber(it))
        s->weapon_bob = clampf((float) it->valuedouble, 0.0f, 2.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "weaponLean")) && cJSON_IsNumber(it))
        s->weapon_lean = clampf((float) it->valuedouble, 0.0f, 2.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "screenShake"))) {
        if (cJSON_IsBool(it)) s->screen_shake = cJSON_IsTrue(it) ? 1.0f : 0.0f;
        else if (cJSON_IsNumber(it)) s->screen_shake = clampf((float) it->valuedouble, 0.0f, 2.0f);
    }
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "useDamageOverlay")) && cJSON_IsBool(it)) {
        s->use_damage_overlay = cJSON_IsTrue(it) ? 1 : 0;
        s->use_damage_overlay_set = 1;
    }
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "disableGamepad")) && cJSON_IsBool(it))
        s->disable_gamepad = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "disableCons")) && cJSON_IsBool(it))
        s->disable_gamepad = cJSON_IsTrue(it) ? 1 : 0;
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "envMapIntensity")) && cJSON_IsNumber(it))
        s->env_map_intensity = clampf((float) it->valuedouble, 0.0f, 4.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "bloomStrength")) && cJSON_IsNumber(it)) {
        const float v = (float) it->valuedouble;
        s->bloom_strength = v < 0.0f ? -1.0f : clampf(v, 0.0f, 2.0f);
    }
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "exposure")) && cJSON_IsNumber(it))
        s->exposure = clampf((float) it->valuedouble, 0.2f, 3.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "normalScale")) && cJSON_IsNumber(it))
        s->normal_scale = clampf((float) it->valuedouble, 0.0f, 3.0f);
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "aoStrength")) && cJSON_IsNumber(it))
        s->ao_strength = clampf((float) it->valuedouble, 0.0f, 2.0f);

    if ((it = cJSON_GetObjectItemCaseSensitive(root, "crosshair")) && cJSON_IsObject(it)) {
        char *printed = cJSON_PrintUnformatted(it);
        if (printed) {
            if (strlen(printed) < sizeof(s->crosshair_json)) {
                snprintf(s->crosshair_json, sizeof(s->crosshair_json), "%s", printed);
            }
            cJSON_free(printed);
        }
    }
    if ((it = cJSON_GetObjectItemCaseSensitive(root, "keybinds")) && cJSON_IsObject(it)) {
        char *printed = cJSON_PrintUnformatted(it);
        if (printed) {
            if (strlen(printed) < sizeof(s->keybinds_json)) {
                snprintf(s->keybinds_json, sizeof(s->keybinds_json), "%s", printed);
            }
            cJSON_free(printed);
        }
    }

    cJSON_Delete(root);
#ifdef KRUNKNATIVE_CLIENT
    sdk_apply_settings_to_engine(s);
#endif
    return 1;
}

KN_SDK_EXPORT size_t kn_sdk_client_get_settings_json(char *out, size_t cap) {
    sdk_init_defaults();
    const KnSdkClientSettings *s = &g_sdk.settings;

    cJSON *root = cJSON_CreateObject();
    if (!root) return 0;

    cJSON_AddNumberToObject(root, "fov", s->fov);
    cJSON_AddNumberToObject(root, "weaponFov", s->weapon_fov);
    cJSON_AddNumberToObject(root, "sensitivityX", s->sensitivity_x);
    cJSON_AddNumberToObject(root, "sensitivityY", s->sensitivity_y);
    cJSON_AddNumberToObject(root, "aimSensitivity", s->aim_sensitivity);
    cJSON_AddBoolToObject(root, "invertY", s->invert_y);
    cJSON_AddNumberToObject(root, "renderScale", s->render_scale);
    cJSON_AddStringToObject(root, "preset", s->preset);
    cJSON_AddStringToObject(root, "graphicsPreset", s->preset);
    cJSON_AddBoolToObject(root, "shadows", s->shadows);
    cJSON_AddBoolToObject(root, "antialias", s->antialias);
    cJSON_AddNumberToObject(root, "lighting", s->lighting);
    cJSON_AddBoolToObject(root, "pbr", s->pbr);
    cJSON_AddBoolToObject(root, "bloom", s->bloom);
    cJSON_AddBoolToObject(root, "taa", s->taa);
    cJSON_AddBoolToObject(root, "physicalSky", s->physical_sky);
    cJSON_AddBoolToObject(root, "volumetricShafts", s->volumetric_shafts);
    cJSON_AddBoolToObject(root, "localLightShadows", s->local_light_shadows);
    cJSON_AddNumberToObject(root, "sharpen", s->sharpen);
    cJSON_AddNumberToObject(root, "rtMode", s->rt_mode);
    cJSON_AddNumberToObject(root, "rtPreset", s->rt_preset);
    cJSON_AddNumberToObject(root, "rtScale", s->rt_scale);
    cJSON_AddNumberToObject(root, "rtSamples", s->rt_samples);
    cJSON_AddBoolToObject(root, "rtDenoise", s->rt_denoise);
    cJSON_AddNumberToObject(root, "masterVolume", s->master_volume);
    cJSON_AddNumberToObject(root, "sfxVolume", s->sfx_volume);
    cJSON_AddBoolToObject(root, "showViewmodel", s->show_viewmodel);
    cJSON_AddBoolToObject(root, "leftHanded", s->left_handed);
    cJSON_AddBoolToObject(root, "hideDefaultHud", s->hide_default_hud);
    cJSON_AddBoolToObject(root, "hideCrosshair", s->hide_crosshair);
    cJSON_AddBoolToObject(root, "hideDefaultWeapon", s->hide_default_weapon);
    cJSON_AddNumberToObject(root, "bhopMode", s->bhop_mode >= 0 ? s->bhop_mode : 0);
    cJSON_AddBoolToObject(root, "thirdPerson", s->third_person);
    if (s->third_person_dist >= 0.0f) cJSON_AddNumberToObject(root, "thirdPersonDist", s->third_person_dist);
    cJSON_AddBoolToObject(root, "thirdPersonShoulder", s->third_person_shoulder);
    cJSON_AddBoolToObject(root, "wallLean", s->wall_lean);
    cJSON_AddNumberToObject(root, "weaponBob", s->weapon_bob);
    cJSON_AddNumberToObject(root, "weaponLean", s->weapon_lean);
    cJSON_AddNumberToObject(root, "screenShake", s->screen_shake);
    cJSON_AddBoolToObject(root, "useDamageOverlay",
                          s->use_damage_overlay_set ? s->use_damage_overlay : (s->hide_default_hud ? 0 : 1));
    cJSON_AddBoolToObject(root, "disableGamepad", s->disable_gamepad);
    cJSON_AddBoolToObject(root, "disableCons", s->disable_gamepad);
    cJSON_AddNumberToObject(root, "envMapIntensity", s->env_map_intensity);
    if (s->bloom_strength >= 0.0f) cJSON_AddNumberToObject(root, "bloomStrength", s->bloom_strength);
    cJSON_AddNumberToObject(root, "exposure", s->exposure);
    cJSON_AddNumberToObject(root, "normalScale", s->normal_scale);
    cJSON_AddNumberToObject(root, "aoStrength", s->ao_strength);

    cJSON *ch = cJSON_Parse(s->crosshair_json);
    if (!cJSON_IsObject(ch)) {
        if (ch) cJSON_Delete(ch);
        ch = cJSON_CreateObject();
    }
    cJSON_AddItemToObject(root, "crosshair", ch);
    cJSON *kb = cJSON_Parse(s->keybinds_json);
    if (!cJSON_IsObject(kb)) {
        if (kb) cJSON_Delete(kb);
        kb = cJSON_CreateObject();
    }
    cJSON_AddItemToObject(root, "keybinds", kb);

    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return 0;

    const size_t len = strlen(printed);
    if (out && cap > 0) {
        const size_t copy_len = len < cap - 1 ? len : cap - 1;
        memcpy(out, printed, copy_len);
        out[copy_len] = '\0';
    }
    cJSON_free(printed);
    return len;
}

#ifdef __EMSCRIPTEN__
KN_SDK_EXPORT char *kn_sdk_client_get_settings_json_alloc(void) {
    const size_t need = kn_sdk_client_get_settings_json(NULL, 0);
    char *buf = malloc(need + 1);
    if (!buf) return NULL;
    kn_sdk_client_get_settings_json(buf, need + 1);
    return buf;
}
#endif

void kn_sdk_client_get_settings(KnSdkClientSettings *out) {
    sdk_init_defaults();
    if (out) *out = g_sdk.settings;
}

KN_SDK_EXPORT int kn_sdk_client_hide_default_hud(void) {
    sdk_init_defaults();
    return g_sdk.settings.hide_default_hud;
}

KN_SDK_EXPORT int kn_sdk_client_hide_crosshair(void) {
    sdk_init_defaults();
    return g_sdk.settings.hide_crosshair;
}

KN_SDK_EXPORT int kn_sdk_client_hide_default_weapon(void) {
    sdk_init_defaults();
    return g_sdk.settings.hide_default_weapon;
}

KN_SDK_EXPORT int kn_sdk_client_show_viewmodel(void) {
    sdk_init_defaults();
    return g_sdk.settings.show_viewmodel;
}

static float sdk_vm_t = 0.0f;
static double sdk_vm_last_clock = 0.0;

static double sdk_monotonic_clock(void) {
#ifdef KRUNKNATIVE_CLIENT
    return gltf_clock();
#elif defined(__EMSCRIPTEN__)
    return emscripten_get_now() * 0.001;
#elif defined(_WIN32)
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (freq.QuadPart > 0) ? ((double) now.QuadPart / (double) freq.QuadPart) : 0.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
#endif
}

static void sdk_vm_step(void) {
    sdk_init_defaults();
    const double now = sdk_monotonic_clock();
    float dt = 0.0f;
    if (sdk_vm_last_clock > 0.0 && now > sdk_vm_last_clock) {
        dt = (float) (now - sdk_vm_last_clock);
        if (dt > 0.05f) dt = 0.05f;
    }
    sdk_vm_last_clock = now;
    if (g_sdk.settings.show_viewmodel) {
        sdk_vm_t += dt * (1.0f / 0.22f);
        if (sdk_vm_t > 1.0f) sdk_vm_t = 1.0f;
    } else {
        sdk_vm_t -= dt * (1.0f / 0.18f);
        if (sdk_vm_t < 0.0f) sdk_vm_t = 0.0f;
    }
}

KN_SDK_EXPORT float kn_sdk_client_viewmodel_raise_factor(void) {
    sdk_vm_step();
    if (g_sdk.settings.show_viewmodel) {
        const float inv = 1.0f - sdk_vm_t;
        return 1.0f - inv * inv * inv;
    }
    return sdk_vm_t * sdk_vm_t * (3.0f - 2.0f * sdk_vm_t);
}

KN_SDK_EXPORT int kn_sdk_client_viewmodel_anim_visible(void) {
    sdk_vm_step();
    return (sdk_vm_t > 0.001f || g_sdk.settings.show_viewmodel) ? 1 : 0;
}

void kn_sdk_client_set_custom_event_cb(KnSdkCustomEventCb cb, void *user) {
    sdk_init_defaults();
    g_sdk.custom_event_cb = cb;
    g_sdk.custom_event_user = user;
}

void kn_sdk_client_set_knw_tx_cb(KnSdkKnwFrameCb cb, void *user) {
    sdk_init_defaults();
    g_sdk.knw_tx_cb = cb;
    g_sdk.knw_tx_user = user;
}

KN_SDK_EXPORT int kn_sdk_client_send_custom_event(const char *channel, const uint8_t *payload, size_t len) {
    sdk_init_defaults();
    if (!channel || !*channel || strlen(channel) >= 128) return 0;
    if (len > 0 && !payload) return 0;

    KnwWriter w;
    knw_writer_init(&w, 32 + strlen(channel) + len);
    knw_val_array(&w, 2);
    knw_val_cstr(&w, channel);
    knw_val_bytes(&w, payload ? payload : (const uint8_t *) "", len);
    if (w.err) {
        knw_writer_free(&w);
        return 0;
    }

    size_t frame_len = 0;
    uint8_t *frame = knw_encode_frame(KN_SDK_KNW_OP_CUSTOM_EVENT, 0, 0, w.data, w.len, &frame_len);
    knw_writer_free(&w);
    if (!frame) return 0;

    if (g_sdk.knw_tx_cb) {
        g_sdk.knw_tx_cb(frame, frame_len, g_sdk.knw_tx_user);
    }

#ifdef KRUNKNATIVE_CLIENT
    if (g_sdk.client && (g_sdk.client->net_connected || g_sdk.client->offline)) {
        ks_client_send_sdk_custom_event(g_sdk.client, channel, payload, len);
    }
#endif

#ifdef __EMSCRIPTEN__
    kn_sdk_js_on_custom_event(frame, (int) frame_len, channel, payload, (int) len);
#endif

    free(frame);
    return 1;
}

void kn_sdk_client_deliver_custom_event(const char *channel, const uint8_t *payload, size_t len) {
    sdk_init_defaults();
    if (!channel || !*channel) return;
    if (g_sdk.custom_event_cb) {
        g_sdk.custom_event_cb(channel, payload ? payload : (const uint8_t *) "", len, g_sdk.custom_event_user);
    }
#ifdef __EMSCRIPTEN__
    kn_sdk_js_deliver_custom_event(channel, payload ? payload : (const uint8_t *) "", (int) len);
#endif
}

KN_SDK_EXPORT int kn_sdk_client_receive_knw_frame(const uint8_t *frame, size_t frame_len) {
    sdk_init_defaults();
    if (!frame || frame_len == 0) return 0;

    KnwFrame f;
    if (!knw_decode_frame(frame, frame_len, &f)) return 0;
    if (f.opcode != KN_SDK_KNW_OP_CUSTOM_EVENT) {
        knw_frame_free(&f);
        return 0;
    }

    KnwReader r;
    knw_reader_init(&r, f.payload, f.payload_len);
    const uint8_t arr_tag = knw_read_u8(&r);
    const uint64_t arr_cnt = knw_read_varuint(&r);
    const uint8_t ch_tag = knw_read_u8(&r);
    const uint64_t ch_len = knw_read_varuint(&r);
    if (r.err || arr_tag != KNW_VAL_ARRAY || arr_cnt < 2 ||
        ch_tag != KNW_VAL_STRING || ch_len == 0 || ch_len >= 128 || ch_len > f.payload_len) {
        knw_frame_free(&f);
        return 0;
    }
    const uint8_t *ch_bytes = knw_read_bytes(&r, (size_t) ch_len);
    const uint8_t pay_tag = knw_read_u8(&r);
    const uint64_t pay_len = knw_read_varuint(&r);
    if (r.err || !ch_bytes || pay_tag != KNW_VAL_BYTES || pay_len > f.payload_len) {
        knw_frame_free(&f);
        return 0;
    }
    const uint8_t *pay_bytes = knw_read_bytes(&r, (size_t) pay_len);
    if (r.err || (!pay_bytes && pay_len > 0)) {
        knw_frame_free(&f);
        return 0;
    }

    char channel[128];
    memcpy(channel, ch_bytes, (size_t) ch_len);
    channel[ch_len] = '\0';

    if (g_sdk.custom_event_cb) {
        g_sdk.custom_event_cb(channel, pay_bytes, (size_t) pay_len, g_sdk.custom_event_user);
    }
#ifdef __EMSCRIPTEN__
    kn_sdk_js_deliver_custom_event(channel, pay_bytes, (int) pay_len);
#endif

    knw_frame_free(&f);
    return 1;
}

static int sdk_stricmp(const char *a, const char *b) {
    if (!a || !b) return (a != b);
    while (*a && *b) {
        const int ca = tolower((unsigned char) *a++);
        const int cb = tolower((unsigned char) *b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char) *a) - tolower((unsigned char) *b);
}

static int register_model_in_table(SdkModelEntry *table, int cap, const char *key,
                                   const uint8_t *data, size_t len, int format_glb,
                                   float scale, float y_offset,
                                   float off_x, float off_y, float off_z) {
    sdk_init_defaults();
    if (!key || !*key || strlen(key) >= sizeof(table[0].info.key)) return 0;

    // Passing NULL/0 removes the entry if present.
    if (!data || len == 0) {
        for (int i = 0; i < cap; i++) {
            if (table[i].used && !sdk_stricmp(table[i].info.key, key)) {
                free_model_entry(&table[i]);
                sdk_next_gen();
                return 1;
            }
        }
        return 0;
    }

    float min_y = 0.0f, max_y = 0.0f, recenter_y = 0.0f;
    size_t verts = 0, faces = 0;
    const int ok = format_glb
        ? parse_glb_bounds(data, len, &min_y, &max_y, &recenter_y, &verts, &faces)
        : parse_obj_bounds(data, len, &min_y, &max_y, &recenter_y, &verts, &faces);
    if (!ok) return 0;

    int slot = -1;
    for (int i = 0; i < cap; i++) {
        if (table[i].used && !sdk_stricmp(table[i].info.key, key)) {
            slot = i;
            break;
        }
        if (!table[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return 0;

    uint8_t *copy = malloc(len);
    if (!copy) return 0;
    memcpy(copy, data, len);

    free_model_entry(&table[slot]);
    table[slot].used = 1;
    table[slot].bytes = copy;
    KnSdkModelInfo *info = &table[slot].info;
    snprintf(info->key, sizeof(info->key), "%s", key);
    info->format_glb = format_glb ? 1 : 0;
    info->scale = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    info->y_offset = isfinite(y_offset) ? y_offset : 0.0f;
    info->off_x = isfinite(off_x) ? off_x : 0.0f;
    info->off_y = isfinite(off_y) ? off_y : 0.0f;
    info->off_z = isfinite(off_z) ? off_z : 0.0f;
    info->recenter_y = recenter_y;
    info->min_y = min_y;
    info->max_y = max_y;
    info->vertex_count = verts;
    info->face_count = faces;
    info->byte_len = len;
    info->generation = sdk_next_gen();
    return 1;
}

KN_SDK_EXPORT int kn_sdk_register_class_model(const char *key, const uint8_t *data, size_t len,
                                              int format_glb, float scale, float y_offset) {
    return register_model_in_table(g_sdk.class_models, KN_SDK_MAX_CLASS_MODELS,
                                   key, data, len, format_glb, scale, y_offset,
                                   0.0f, 0.0f, 0.0f);
}

KN_SDK_EXPORT int kn_sdk_set_class_model_rot_y(const char *key, float rot_y) {
    sdk_init_defaults();
    if (!key || !*key || !isfinite(rot_y)) return 0;
    for (int i = 0; i < KN_SDK_MAX_CLASS_MODELS; i++) {
        if (g_sdk.class_models[i].used && !sdk_stricmp(g_sdk.class_models[i].info.key, key)) {
            g_sdk.class_models[i].info.rot_y = rot_y;
            g_sdk.class_models[i].info.generation = sdk_next_gen();
            return 1;
        }
    }
    return 0;
}

KN_SDK_EXPORT int kn_sdk_register_viewmodel(const char *weapon_key, const uint8_t *data, size_t len,
                                            int format_glb, float scale,
                                            float off_x, float off_y, float off_z) {
    return register_model_in_table(g_sdk.viewmodels, KN_SDK_MAX_VIEWMODELS,
                                   weapon_key, data, len, format_glb, scale, 0.0f,
                                   off_x, off_y, off_z);
}

KN_SDK_EXPORT int kn_sdk_register_world_weapon(const char *weapon_key, const uint8_t *data, size_t len,
                                               int format_glb, float scale,
                                               float off_x, float off_y, float off_z) {
    return register_model_in_table(g_sdk.world_weapons, KN_SDK_MAX_WORLD_WEAPONS,
                                   weapon_key, data, len, format_glb, scale, 0.0f,
                                   off_x, off_y, off_z);
}

KN_SDK_EXPORT int kn_sdk_set_player_accessory_offset(int player_uid, int slot, const uint8_t *data, size_t len,
                                                     int format_glb, float scale,
                                                     float off_x, float off_y, float off_z) {
    sdk_init_defaults();
    if (slot < 0 || slot >= KN_ACC_SLOT_COUNT) return 0;

    int idx = -1;
    for (int i = 0; i < KN_SDK_MAX_ACC_PLAYERS; i++) {
        if (g_sdk.player_accs[i].used && g_sdk.player_accs[i].player_uid == player_uid) {
            idx = i;
            break;
        }
        if (!g_sdk.player_accs[i].used && idx < 0) idx = i;
    }
    if (idx < 0) return 0;

    SdkPlayerAccEntry *entry = &g_sdk.player_accs[idx];

    // Clear slot when data is NULL or empty.
    if (!data || len == 0) {
        if (!entry->used) return 1;
        free(entry->bytes[slot]);
        entry->bytes[slot] = NULL;
        memset(&entry->slots[slot], 0, sizeof(entry->slots[slot]));
        entry->slots[slot].player_uid = player_uid;
        entry->slots[slot].slot = slot;
        entry->slots[slot].generation = sdk_next_gen();

        int any_active = 0;
        for (int s = 0; s < KN_ACC_SLOT_COUNT; s++) {
            if (entry->slots[s].active) { any_active = 1; break; }
        }
        if (!any_active) entry->used = 0;
        return 1;
    }

    float min_y = 0.0f, max_y = 0.0f, recenter_y = 0.0f;
    size_t verts = 0, faces = 0;
    const int ok = format_glb
        ? parse_glb_bounds(data, len, &min_y, &max_y, &recenter_y, &verts, &faces)
        : parse_obj_bounds(data, len, &min_y, &max_y, &recenter_y, &verts, &faces);
    if (!ok) return 0;

    uint8_t *copy = malloc(len);
    if (!copy) return 0;
    memcpy(copy, data, len);

    entry->used = 1;
    entry->player_uid = player_uid;
    free(entry->bytes[slot]);
    entry->bytes[slot] = copy;

    KnSdkAccessoryInfo *info = &entry->slots[slot];
    memset(info, 0, sizeof(*info));
    info->player_uid = player_uid;
    info->slot = slot;
    info->active = 1;
    info->format_glb = format_glb ? 1 : 0;
    info->scale = (isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    info->off_x = isfinite(off_x) ? off_x : 0.0f;
    info->off_y = isfinite(off_y) ? off_y : 0.0f;
    info->off_z = isfinite(off_z) ? off_z : 0.0f;
    info->recenter_y = recenter_y;
    info->vertex_count = verts;
    info->face_count = faces;
    info->byte_len = len;
    info->generation = sdk_next_gen();
    return 1;
}

KN_SDK_EXPORT int kn_sdk_set_player_accessory(int player_uid, int slot, const uint8_t *data, size_t len,
                                              int format_glb, float scale) {
    return kn_sdk_set_player_accessory_offset(player_uid, slot, data, len, format_glb, scale, 0.0f, 0.0f, 0.0f);
}

static int find_model_in_table(const SdkModelEntry *table, int cap, const char *key,
                               KnSdkModelInfo *out_info, const uint8_t **out_bytes, size_t *out_len) {
    sdk_init_defaults();
    if (!key || !*key) return 0;
    for (int i = 0; i < cap; i++) {
        if (table[i].used && !sdk_stricmp(table[i].info.key, key)) {
            if (out_info) *out_info = table[i].info;
            if (out_bytes) *out_bytes = table[i].bytes;
            if (out_len) *out_len = table[i].info.byte_len;
            return 1;
        }
    }
    return 0;
}

int kn_sdk_find_class_model(const char *key, KnSdkModelInfo *out_info,
                            const uint8_t **out_bytes, size_t *out_len) {
    return find_model_in_table(g_sdk.class_models, KN_SDK_MAX_CLASS_MODELS,
                               key, out_info, out_bytes, out_len);
}

int kn_sdk_find_viewmodel(const char *weapon_key, KnSdkModelInfo *out_info,
                          const uint8_t **out_bytes, size_t *out_len) {
    return find_model_in_table(g_sdk.viewmodels, KN_SDK_MAX_VIEWMODELS,
                               weapon_key, out_info, out_bytes, out_len);
}

int kn_sdk_find_world_weapon(const char *weapon_key, KnSdkModelInfo *out_info,
                             const uint8_t **out_bytes, size_t *out_len) {
    return find_model_in_table(g_sdk.world_weapons, KN_SDK_MAX_WORLD_WEAPONS,
                               weapon_key, out_info, out_bytes, out_len);
}

int kn_sdk_get_player_accessory(int player_uid, int slot, KnSdkAccessoryInfo *out_info,
                                const uint8_t **out_bytes, size_t *out_len) {
    sdk_init_defaults();
    if (slot < 0 || slot >= KN_ACC_SLOT_COUNT) return 0;
    for (int i = 0; i < KN_SDK_MAX_ACC_PLAYERS; i++) {
        if (g_sdk.player_accs[i].used && g_sdk.player_accs[i].player_uid == player_uid) {
            const KnSdkAccessoryInfo *info = &g_sdk.player_accs[i].slots[slot];
            if (!info->active) return 0;
            if (out_info) *out_info = *info;
            if (out_bytes) *out_bytes = g_sdk.player_accs[i].bytes[slot];
            if (out_len) *out_len = info->byte_len;
            return 1;
        }
    }
    return 0;
}

unsigned kn_sdk_registry_generation(void) {
    sdk_init_defaults();
    return g_sdk.registry_gen;
}

KN_SDK_EXPORT int kn_sdk_register_world_mesh(const char *id, const uint8_t *data, size_t len,
                                             float px, float py, float pz,
                                             float rx, float ry, float rz,
                                             float sx, float sy, float sz,
                                             int cast_shadow, int receive_shadow) {
    sdk_init_defaults();
    if (!id || !*id || strlen(id) >= sizeof(g_sdk.world_meshes[0].info.id)) return 0;
    if (!data || len == 0 || len > KN_SDK_MAX_WORLD_MESH_BYTES) return 0;

    // Validate GLB 2.0 header and JSON chunk before allocating a copy.
    if (!parse_glb_bounds(data, len, NULL, NULL, NULL, NULL, NULL)) return 0;

    int slot = -1;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (g_sdk.world_meshes[i].used && !strcmp(g_sdk.world_meshes[i].info.id, id)) {
            slot = i;
            break;
        }
        if (!g_sdk.world_meshes[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return 0;

    uint8_t *copy = malloc(len);
    if (!copy) return 0;
    memcpy(copy, data, len);

    free_world_mesh_entry(&g_sdk.world_meshes[slot]);
    g_sdk.world_meshes[slot].used = 1;
    g_sdk.world_meshes[slot].bytes = copy;

    KnSdkWorldMeshInfo *info = &g_sdk.world_meshes[slot].info;
    snprintf(info->id, sizeof(info->id), "%s", id);
    info->px = isfinite(px) ? px : 0.0f;
    info->py = isfinite(py) ? py : 0.0f;
    info->pz = isfinite(pz) ? pz : 0.0f;
    info->rx = isfinite(rx) ? rx : 0.0f;
    info->ry = isfinite(ry) ? ry : 0.0f;
    info->rz = isfinite(rz) ? rz : 0.0f;
    info->sx = (isfinite(sx) && sx != 0.0f) ? sx : 1.0f;
    info->sy = (isfinite(sy) && sy != 0.0f) ? sy : 1.0f;
    info->sz = (isfinite(sz) && sz != 0.0f) ? sz : 1.0f;
    info->cast_shadow = cast_shadow ? 1 : 0;
    info->receive_shadow = receive_shadow ? 1 : 0;
    info->byte_len = len;
    info->generation = sdk_next_world_mesh_gen();
    info->transform_gen = sdk_next_world_mesh_transform_gen();
    return 1;
}

KN_SDK_EXPORT int kn_sdk_set_world_mesh_transform(const char *id,
                                                  float px, float py, float pz,
                                                  float rx, float ry, float rz,
                                                  float sx, float sy, float sz) {
    sdk_init_defaults();
    if (!id || !*id) return 0;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (g_sdk.world_meshes[i].used && !strcmp(g_sdk.world_meshes[i].info.id, id)) {
            KnSdkWorldMeshInfo *info = &g_sdk.world_meshes[i].info;
            info->px = isfinite(px) ? px : 0.0f;
            info->py = isfinite(py) ? py : 0.0f;
            info->pz = isfinite(pz) ? pz : 0.0f;
            info->rx = isfinite(rx) ? rx : 0.0f;
            info->ry = isfinite(ry) ? ry : 0.0f;
            info->rz = isfinite(rz) ? rz : 0.0f;
            info->sx = (isfinite(sx) && sx != 0.0f) ? sx : 1.0f;
            info->sy = (isfinite(sy) && sy != 0.0f) ? sy : 1.0f;
            info->sz = (isfinite(sz) && sz != 0.0f) ? sz : 1.0f;
            // Bump only transform_gen so callers do not evict or reload the GLB.
            info->transform_gen = sdk_next_world_mesh_transform_gen();
            return 1;
        }
    }
    return 0;
}

KN_SDK_EXPORT int kn_sdk_remove_world_mesh(const char *id) {
    sdk_init_defaults();
    if (!id || !*id) return 0;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (g_sdk.world_meshes[i].used && !strcmp(g_sdk.world_meshes[i].info.id, id)) {
            free_world_mesh_entry(&g_sdk.world_meshes[i]);
            sdk_next_world_mesh_gen();
            return 1;
        }
    }
    return 0;
}

KN_SDK_EXPORT void kn_sdk_clear_world_meshes(void) {
    sdk_init_defaults();
    int removed = 0;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (g_sdk.world_meshes[i].used) {
            free_world_mesh_entry(&g_sdk.world_meshes[i]);
            removed = 1;
        }
    }
    if (removed) sdk_next_world_mesh_gen();
}

KN_SDK_EXPORT unsigned kn_sdk_world_mesh_generation(void) {
    sdk_init_defaults();
    return g_sdk.world_mesh_gen;
}

KN_SDK_EXPORT unsigned kn_sdk_world_mesh_transform_generation(void) {
    sdk_init_defaults();
    return g_sdk.world_mesh_transform_gen;
}

KN_SDK_EXPORT int kn_sdk_world_mesh_count(void) {
    sdk_init_defaults();
    int count = 0;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (g_sdk.world_meshes[i].used) count++;
    }
    return count;
}

KN_SDK_EXPORT int kn_sdk_world_mesh_at(int idx, KnSdkWorldMeshInfo *out_info,
                                       const uint8_t **out_bytes, size_t *out_len) {
    sdk_init_defaults();
    if (idx < 0) return 0;
    int seen = 0;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        if (!g_sdk.world_meshes[i].used) continue;
        if (seen == idx) {
            if (out_info) *out_info = g_sdk.world_meshes[i].info;
            if (out_bytes) *out_bytes = g_sdk.world_meshes[i].bytes;
            if (out_len) *out_len = g_sdk.world_meshes[i].info.byte_len;
            return 1;
        }
        seen++;
    }
    return 0;
}

KN_SDK_EXPORT void kn_sdk_client_set_script_brand(const char *name) {
    sdk_init_defaults();
    if (!name || !name[0]) {
        g_sdk.script_brand[0] = '\0';
        return;
    }
    snprintf(g_sdk.script_brand, sizeof(g_sdk.script_brand), "%s", name);
}

const char *kn_sdk_client_script_brand(void) {
    sdk_init_defaults();
    return g_sdk.script_brand[0] ? g_sdk.script_brand : "KrunkScript";
}

KN_SDK_EXPORT int kn_sdk_client_set_editor_theme_json(const char *json) {
    sdk_init_defaults();
    if (!json || !json[0]) {
        g_sdk.editor_theme_json[0] = '\0';
        return 1;
    }
    cJSON *root = cJSON_Parse(json);
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return 0;
    }
    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return 0;
    const size_t n = strlen(printed);
    if (n >= sizeof(g_sdk.editor_theme_json)) {
        free(printed);
        return 0;
    }
    memcpy(g_sdk.editor_theme_json, printed, n + 1);
    free(printed);
    return 1;
}

size_t kn_sdk_client_get_editor_theme_json(char *out, size_t cap) {
    sdk_init_defaults();
    const char *src = g_sdk.editor_theme_json[0] ? g_sdk.editor_theme_json : "{}";
    const size_t n = strlen(src);
    if (!out || cap == 0) return n;
    if (n >= cap) return 0;
    memcpy(out, src, n + 1);
    return n;
}

KN_SDK_EXPORT int kn_sdk_client_load_font_memory(const uint8_t *bytes, size_t len) {
    sdk_init_defaults();
    if (!bytes || len == 0 || len > 16u * 1024u * 1024u) return 0;
    uint8_t *copy = malloc(len);
    if (!copy) return 0;
    memcpy(copy, bytes, len);
#ifdef KRUNKNATIVE_CLIENT
    if (g_freetype) {
        FT_Face next_face = NULL;
        if (FT_New_Memory_Face(g_freetype, (const FT_Byte *) copy, (FT_Long) len, 0, &next_face) != 0) {
            free(copy);
            return 0;
        }
        if (g_game_font) FT_Done_Face(g_game_font);
        g_game_font = next_face;
    }
#endif
    free(g_sdk.font_buf);
    g_sdk.font_buf = copy;
    g_sdk.font_buf_len = len;
    return 1;
}

KN_SDK_EXPORT int kn_sdk_client_spawn(int class_index) {
    sdk_init_defaults();
#ifdef KRUNKNATIVE_CLIENT
    g_sdk.pending_spawn = 1;
    g_sdk.pending_spawn_class = class_index;
    if (!g_sdk.client) return 0;
    if (class_index >= 0) g_sdk.client->menu_class_index = class_index;
    spectate_set_requested(0);
    if (!g_sdk.client->me) {
        g_sdk.client->in_game = 0;
        g_sdk.client->spawn_requested = 0;
    }
    kn_sdk_client_set_input_focus(1);
    client_enter_game(g_sdk.client);
    return 1;
#else
    (void) class_index;
    return 1;
#endif
}

KN_SDK_EXPORT int kn_sdk_client_set_spectate(int enabled) {
    sdk_init_defaults();
#ifdef KRUNKNATIVE_CLIENT
    if (!g_sdk.client) return 0;
    if (enabled) g_sdk.pending_spawn = 0;
    spectate_set_requested(enabled ? 1 : 0);
    if (enabled) {
        ks_client_camera_attach();
        kn_sdk_client_set_input_focus(1);
        client_enter_game(g_sdk.client);
        if (!spectate_active()) spectate_begin(g_sdk.client);
    } else {
        spectate_end(g_sdk.client);
    }
    return 1;
#else
    (void) enabled;
    return 1;
#endif
}

#ifdef KRUNKNATIVE_CLIENT
void kn_sdk_client_tick_pending_spawn(void *client_ptr) {
    Client *client = (Client *) client_ptr;
    if (!client || !g_sdk.pending_spawn) return;
    if (client->me && client->me->active) {
        g_sdk.pending_spawn = 0;
        return;
    }
    if (spectate_active() || spectate_requested()) {
        g_sdk.pending_spawn = 0;
        return;
    }
    if (client->game.ready) {
        if (client->spawn_requested && glfwGetTime() - client->spawn_requested_at < 2.5) return;
        if (g_sdk.pending_spawn_class >= 0) client->menu_class_index = g_sdk.pending_spawn_class;
        if (!client->me) {
            client->in_game = 0;
            client->spawn_requested = 0;
        }
        client_enter_game(client);
    }
}
#endif

KN_SDK_EXPORT int kn_sdk_client_reconnect(void) {
#if defined(__EMSCRIPTEN__) && defined(KRUNKNATIVE_CLIENT)
    sdk_init_defaults();
    if (!g_sdk.client) return 0;
    net_web_request_reconnect(g_sdk.client);
    return 1;
#else
    return 0;
#endif
}

KN_SDK_EXPORT int kn_sdk_client_update_gltf_material_texture(const char *mat_name, const unsigned char *rgba,
                                                             int width, int height) {
    if (!mat_name || !mat_name[0] || !rgba) return 0;
    if (width <= 0 || width > 2048 || height <= 0 || height > 2048) return 0;
#ifdef KRUNKNATIVE_CLIENT
    return gltf_update_material_texture(mat_name, rgba, width, height);
#else
    return 0;
#endif
}

KN_SDK_EXPORT int kn_sdk_client_set_material_pbr(const char *mat_name, float roughness, float metalness,
                                                 float env_intensity, float normal_scale, float ao_strength,
                                                 float emissive_scale) {
    if (!mat_name || !mat_name[0]) return 0;
#ifdef KRUNKNATIVE_CLIENT
    return gltf_set_material_pbr(mat_name, roughness, metalness, env_intensity, normal_scale, ao_strength,
                                 emissive_scale);
#else
    return 0;
#endif
}

KN_SDK_EXPORT int kn_sdk_client_recapture_env_probe(float x, float y, float z) {
#ifdef KRUNKNATIVE_CLIENT
    sdk_init_defaults();
    if (!g_sdk.client || !g_sdk.client->scene) return 0;
    return env_map_capture_probe(g_sdk.client->scene, (vec3) {x, y, z});
#else
    (void) x; (void) y; (void) z;
    return 0;
#endif
}
