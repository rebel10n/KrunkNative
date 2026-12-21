#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Modular player accessory slots for runtime custom attachments.
typedef enum KnSdkAccessorySlot {
    KN_ACC_HEAD  = 0,
    KN_ACC_BACK  = 1,
    KN_ACC_FACE  = 2,
    KN_ACC_HANDS = 3,
    KN_ACC_AURA  = 4,
    KN_ACC_SLOT_COUNT = 5
} KnSdkAccessorySlot;

// KNW1 custom event opcode used for host <-> client binary event framing.
#define KN_SDK_KNW_OP_CUSTOM_EVENT 0x80u

// Runtime client settings mirror (applied to the engine when running inside client_bin).
typedef struct KnSdkClientSettings {
    float fov;
    float weapon_fov;
    float sensitivity_x;
    float sensitivity_y;
    float aim_sensitivity;
    int invert_y;
    float render_scale;
    char preset[16];          // "low", "medium", "high", "ultra", "cinematic"
    int shadows;
    int antialias;
    int lighting;             // 0 = low, 1 = normal, 2 = high (Phong/PBR)
    int pbr;                  // 1 = enable GGX PBR materials + weapon shine
    int bloom;                // 1 = HDR bloom (rtBloom)
    int taa;                  // 1 = temporal anti-aliasing (rtTaa)
    int physical_sky;         // 1 = physical atmosphere sky dome (rtSky)
    int volumetric_shafts;    // 1 = volumetric sun shafts (rtShafts)
    int local_light_shadows;  // 1 = point/spot light shadows (rtLocalLights)
    int sharpen;              // 0..3 contrast-adaptive sharpening (rtSharpen)
    int rt_mode;              // 0 = off, 1 = shadows+PBR, 2 = AO+GI, 3 = reflections
    int rt_preset;            // 0 = custom, 1 = cinematic filmic ACES tone-mapping + grading
    float rt_scale;           // 0.25..1.0
    int rt_samples;           // 1..8
    int rt_denoise;           // 0/1
    float master_volume;
    float sfx_volume;
    int show_viewmodel;
    int left_handed;
    int hide_default_hud;
    int hide_crosshair;
    int hide_default_weapon;
    int bhop_mode;            // -1 = unset, 0..5 = UI_BHOP_* mode
    int third_person;         // 0/1 SDK native third-person camera toggle
    float third_person_dist;  // < 0 = default shoulder distance (14), >= 0 = custom distance (0..42.8)
    int third_person_shoulder; // 0 = centered unarmed, 1 = over-the-shoulder armed
    int wall_lean;            // 0/1 wall-slide camera roll (wallLean)
    float weapon_bob;         // viewmodel bob multiplier (weaponBob)
    float weapon_lean;        // viewmodel lean multiplier (weaponLean)
    float screen_shake;       // camera shake intensity/toggle (> 0 enables screenShake)
    int use_damage_overlay;   // 0/1 Krunker blood vignette (defaults to 0 when hide_default_hud)
    int use_damage_overlay_set; // 1 when useDamageOverlay was explicitly set in JSON
    int disable_gamepad;      // 0/1 disable controller polling (disableCons)
    float env_map_intensity;  // PMREM IBL intensity for standard PBR GLBs (0..4.0; KN_SDK_EMBED default 0.85)
    float bloom_strength;     // bloom composite weight override (< 0 = engine default; KN_SDK_EMBED default 0.12)
    float exposure;           // tone-mapping exposure multiplier (0.2..3.0, default 1.0)
    float normal_scale;       // global normal-map scale multiplier (0..3.0, default 1.0)
    float ao_strength;        // global occlusion-map strength multiplier (0..2.0, default 1.0)
    char crosshair_json[512]; // raw JSON object string, e.g. "{}"
    char keybinds_json[1024]; // raw JSON object string, e.g. "{}"
} KnSdkClientSettings;

// Metadata for a runtime-registered class model or viewmodel.
typedef struct KnSdkModelInfo {
    char key[64];
    int format_glb;
    float scale;
    float y_offset;
    float off_x;
    float off_y;
    float off_z;
    float recenter_y;
    float min_y;
    float max_y;
    size_t vertex_count;
    size_t face_count;
    size_t byte_len;
    unsigned generation;
    float rot_y;
} KnSdkModelInfo;

// Metadata for a per-player runtime accessory slot.
typedef struct KnSdkAccessoryInfo {
    int player_uid;
    int slot;
    int active;
    int format_glb;
    float scale;
    float recenter_y;
    size_t vertex_count;
    size_t face_count;
    size_t byte_len;
    unsigned generation;
    float off_x;
    float off_y;
    float off_z;
} KnSdkAccessoryInfo;

// Maximum number of runtime-registered static world/scene GLB meshes.
#define KN_SDK_MAX_WORLD_MESHES 64

// Metadata for a runtime-registered static world/scene GLB mesh.
typedef struct KnSdkWorldMeshInfo {
    char id[64];
    float px, py, pz;
    float rx, ry, rz;
    float sx, sy, sz;
    int cast_shadow;
    int receive_shadow;
    size_t byte_len;
    unsigned generation;
    uint32_t transform_gen;
} KnSdkWorldMeshInfo;

// Callbacks for host integrations (native C or JS/WASM bridge).
typedef void (*KnSdkPointerLockCb)(int locked, void *user);
typedef void (*KnSdkCustomEventCb)(const char *channel, const uint8_t *payload, size_t len, void *user);
typedef void (*KnSdkKnwFrameCb)(const uint8_t *frame, size_t frame_len, void *user);

// Lifecycle / reset (primarily for tests and clean unmount).
void kn_sdk_client_reset(void);

// Input focus gating: 1 = canvas owns keyboard/mouse gameplay input, 0 = host UI modal owns input.
void kn_sdk_client_set_input_focus(int canvas_focused);
int  kn_sdk_client_get_input_focus(void);

// Pointer lock control and state observation.
void kn_sdk_client_set_pointer_lock(int locked);
int  kn_sdk_client_get_pointer_lock(void);
void kn_sdk_client_notify_pointer_lock(int locked);
void kn_sdk_client_set_pointer_lock_cb(KnSdkPointerLockCb cb, void *user);

// Settings JSON bridge (returns 1 on success, 0 on error for apply; returns written length for get).
int    kn_sdk_client_apply_settings_json(const char *json);
size_t kn_sdk_client_get_settings_json(char *out, size_t cap);
void   kn_sdk_client_get_settings(KnSdkClientSettings *out);
int    kn_sdk_client_hide_default_hud(void);
int    kn_sdk_client_hide_crosshair(void);
int    kn_sdk_client_hide_default_weapon(void);
int    kn_sdk_client_show_viewmodel(void);
float  kn_sdk_client_viewmodel_raise_factor(void);
int    kn_sdk_client_viewmodel_anim_visible(void);

// Custom events over KNW1 binary framing.
void kn_sdk_client_set_custom_event_cb(KnSdkCustomEventCb cb, void *user);
void kn_sdk_client_set_knw_tx_cb(KnSdkKnwFrameCb cb, void *user);
int  kn_sdk_client_send_custom_event(const char *channel, const uint8_t *payload, size_t len);
void kn_sdk_client_deliver_custom_event(const char *channel, const uint8_t *payload, size_t len);
int  kn_sdk_client_receive_knw_frame(const uint8_t *frame, size_t frame_len);

// Runtime custom player models, viewmodels, and modular accessories (in-memory GLB or OBJ).
int kn_sdk_register_class_model(const char *key, const uint8_t *data, size_t len,
                                int format_glb, float scale, float y_offset);
int kn_sdk_set_class_model_rot_y(const char *key, float rot_y);
int kn_sdk_register_viewmodel(const char *weapon_key, const uint8_t *data, size_t len,
                              int format_glb, float scale, float off_x, float off_y, float off_z);
int kn_sdk_register_world_weapon(const char *weapon_key, const uint8_t *data, size_t len,
                                 int format_glb, float scale, float off_x, float off_y, float off_z);
int kn_sdk_set_player_accessory(int player_uid, int slot, const uint8_t *data, size_t len,
                                int format_glb, float scale);
int kn_sdk_set_player_accessory_offset(int player_uid, int slot, const uint8_t *data, size_t len,
                                       int format_glb, float scale,
                                       float off_x, float off_y, float off_z);

// Registry inspection helpers (used by client renderer and unit tests).
int kn_sdk_find_class_model(const char *key, KnSdkModelInfo *out_info,
                            const uint8_t **out_bytes, size_t *out_len);
int kn_sdk_find_viewmodel(const char *weapon_key, KnSdkModelInfo *out_info,
                          const uint8_t **out_bytes, size_t *out_len);
int kn_sdk_find_world_weapon(const char *weapon_key, KnSdkModelInfo *out_info,
                             const uint8_t **out_bytes, size_t *out_len);
int kn_sdk_get_player_accessory(int player_uid, int slot, KnSdkAccessoryInfo *out_info,
                                const uint8_t **out_bytes, size_t *out_len);
unsigned kn_sdk_registry_generation(void);

// Runtime static world/scene GLB mesh mounting (up to KN_SDK_MAX_WORLD_MESHES).
int kn_sdk_register_world_mesh(const char *id, const uint8_t *data, size_t len,
                               float px, float py, float pz,
                               float rx, float ry, float rz,
                               float sx, float sy, float sz,
                               int cast_shadow, int receive_shadow);
int kn_sdk_set_world_mesh_transform(const char *id,
                                    float px, float py, float pz,
                                    float rx, float ry, float rz,
                                    float sx, float sy, float sz);
int kn_sdk_remove_world_mesh(const char *id);
void kn_sdk_clear_world_meshes(void);
unsigned kn_sdk_world_mesh_generation(void);
unsigned kn_sdk_world_mesh_transform_generation(void);
int kn_sdk_world_mesh_count(void);
int kn_sdk_world_mesh_at(int idx, KnSdkWorldMeshInfo *out_info,
                         const uint8_t **out_bytes, size_t *out_len);

// Rebrandable scripting language name (defaults to "KrunkScript").
void        kn_sdk_client_set_script_brand(const char *name);
const char *kn_sdk_client_script_brand(void);

// Custom editor theme JSON (bg, surface, accent, text, border) and in-memory TTF/OTF font loader.
int    kn_sdk_client_set_editor_theme_json(const char *json);
size_t kn_sdk_client_get_editor_theme_json(char *out, size_t cap);
int    kn_sdk_client_load_font_memory(const uint8_t *bytes, size_t len);

// Direct gameplay entry & spectator mode control for embedders without Krunker's built-in menu.
int kn_sdk_client_spawn(int class_index);
int kn_sdk_client_set_spectate(int enabled);

// Request an immediate direct-WS reconnect on web builds (no-op returning 0 on native).
int kn_sdk_client_reconnect(void);

// Update the base-color RGBA texture of loaded GLTF/GLB materials matching mat_name
// (exact or case-insensitive substring match against material or base-color texture name).
// Returns the count of updated textures (0 if none matched or GL is unavailable).
int kn_sdk_client_update_gltf_material_texture(const char *mat_name, const unsigned char *rgba,
                                               int width, int height);

// Live-update PBR parameters on loaded GLTF/GLB materials matching mat_name (exact or
// case-insensitive substring; "*" updates all loaded GLTF materials). Any negative float leaves
// that parameter unchanged. Returns the count of matched materials updated.
int kn_sdk_client_set_material_pbr(const char *mat_name, float roughness, float metalness,
                                   float env_intensity, float normal_scale, float ao_strength,
                                   float emissive_scale);

// Re-capture the 3D scene equirectangular IBL reflection probe at (x, y, z) on demand.
// Returns 1 on success, 0 if no scene/GL context is bound.
int kn_sdk_client_recapture_env_probe(float x, float y, float z);

#ifdef KRUNKNATIVE_CLIENT
void kn_sdk_client_bind(void *client);
void kn_sdk_client_tick_pending_spawn(void *client);
#endif

#ifdef __cplusplus
}
#endif
