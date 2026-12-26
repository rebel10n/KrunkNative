// KrunkNative C Client WebGL2 OffscreenCanvas Worker Renderer for KrunkBots Live Panel.
// Drives the full KrunkNative 3D rendering engine (map_init, prefabs, textures, skybox,
// shadows, lighting, player_mesh, weapon OBJ/GLB models, FPS viewmodel) inside a
// Web Worker on an OffscreenCanvas with zero GLFW, zero DOM, and zero FPS cap.

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

#include <gl.h>
#include <client.h>
#include <ai.h>
#include <asset_fetch.h>
#include <env_map.h>
#include <gltf.h>
#include <kn_sdk_client.h>
#include <map_environment.h>
#include <map_post.h>
#include <ocean.h>
#include <pets.h>
#include <player_class_model.h>
#include <player_pose_render.h>
#include <render_settings.h>
#include <rt.h>
#include <shadow.h>
#include <skin_fx.h>
#include <sky.h>
#include <ruleset.h>
#include <ui_logic.h>
#include <user_asset.h>
#include <cJSON.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define PANEL_MAX_PEERS 64
#define PANEL_MAX_SLOTS 16

typedef struct {
    int sid;
    int valid;
    float prev_pos[3];
    float prev_yaw;
    float prev_pitch;
    float prev_vy;
    int prev_on_ground;
    int shooting;
    float target_crouch;
    float target_ads;
    int prev_reloading;
    int sticky_weapon_id;
} PanelFeelState;

typedef struct {
    int in_use;
    Scene *players_scene;
    Scene *fps_scene;
    Player **players;
    size_t player_count;
    Player *me;
    int pinned_follow_sid;
    int killer_sid;
    int camera_mode;
    int has_last_cam;
    float last_cam_pos[3];
    float last_cam_eye_y;
    float last_cam_yaw;
    float last_cam_pitch;
    double last_render_ms;
    PanelFeelState feel[PANEL_MAX_PEERS];
} PanelMatchSlot;

typedef struct {
    int sid;
    float pos[3];
    float vel[3];
    float yaw;
    float pitch;
    float hp;
    int active;
    float crouch;
    int class_index;
    int weapon_index;
    int weapon_id;
    int shooting;
    int ads;
    int reloading;
} PanelPeerInput;

geometry_cache_map g_geometry_cache;
texture_cache_map g_texture_cache;
glyph_cache_map g_glyph_cache;

FT_Library g_freetype;
FT_Face g_game_font;

Geometry *g_cube_geometry;
Geometry *g_plane_geometry;
Geometry *g_ramp_geometry;

unsigned int g_blank_texture;
unsigned int g_active_texture;
unsigned int g_active_shader;
RenderLighting g_render_lighting = {
    .ambient_color = {0.592f, 0.627f, 0.659f, 1.0f},
    .light_color = {0.949f, 0.973f, 0.988f, 1.0f},
    .sky_color = {0.863f, 0.910f, 0.929f, 1.0f},
    .fog_color = {0.553f, 0.604f, 0.627f, 1.0f},
    .light_direction = {0.0f, 0.809f, -0.588f},
    .ambient_intensity = 1.0f,
    .light_intensity = 1.3f,
    .fog_near = 1.0f,
    .fog_far = 2000.0f,
    .enabled = 1,
    .fog_enabled = 1,
    .tone_mapping = 0,
    .tone_mapping_exposure = 1.0f,
};

static Client g_client;
static PanelMatchSlot g_slots[PANEL_MAX_SLOTS];
static int g_active_slot = 0;
static int g_initialized = 0;
static int g_fb_width = 320;
static int g_fb_height = 180;
static int g_loaded_map_index = -1;
static int g_follow_sid = 0;
static int g_self_sid = 0;
static int g_camera_mode = 0; // 0 = first-person, 1 = orbit
static double g_last_render_ms = 0.0;
static unsigned long g_frame_count = 0;
static int g_map_bounds_valid = 0;
static float g_map_min[3] = {0.0f, 0.0f, 0.0f};
static float g_map_max[3] = {0.0f, 0.0f, 0.0f};
static float g_map_center[3] = {0.0f, 25.0f, 0.0f};
static char g_peers_json_buf[24576];
static char g_stats_json_buf[768];
static float g_state_fbuf[PANEL_MAX_PEERS * 9];
static int32_t g_state_ibuf[PANEL_MAX_PEERS * 7];
static float g_cam_buf[6];
static unsigned long g_ncomp_decoded_files = 0;
static unsigned long g_ncomp_wire_bytes = 0;
static unsigned long g_ncomp_decoded_bytes = 0;
static double g_ncomp_decode_ms = 0.0;

#define KN_NCOMP_MAGIC_0 0x4Eu // 'N'
#define KN_NCOMP_MAGIC_1 0x43u // 'C'
#define KN_NCOMP_MAGIC_2 0x4Du // 'M'
#define KN_NCOMP_MAGIC_3 0x50u // 'P'

static int panel_is_ncomp_magic(const unsigned char *buf, const size_t len) {
    return buf && len >= 4 &&
           buf[0] == KN_NCOMP_MAGIC_0 &&
           buf[1] == KN_NCOMP_MAGIC_1 &&
           buf[2] == KN_NCOMP_MAGIC_2 &&
           buf[3] == KN_NCOMP_MAGIC_3;
}

#ifdef __EMSCRIPTEN__
EM_JS(int, kn_panel_ncomp_decode_js, (const char *path_ptr, const unsigned char *src_ptr, int src_len,
                                      unsigned char **out_ptr, int *out_len, double *out_ms), {
    var fn = (typeof Module !== 'undefined' && Module && typeof Module.knNcompDecode === 'function')
             ? Module.knNcompDecode : null;
    if (!fn || !src_ptr || src_len < 32) return 0;
    try {
        var src = HEAPU8.slice(src_ptr, src_ptr + src_len);
        var t0 = performance.now();
        var dec = fn(src);
        var dt = performance.now() - t0;
        if (!dec || !dec.byteLength) return 0;
        var dst = _malloc(dec.byteLength);
        if (!dst) return 0;
        HEAPU8.set(dec, dst);
        HEAP32[out_ptr >> 2] = dst;
        HEAP32[out_len >> 2] = dec.byteLength;
        if (out_ms) HEAPF64[out_ms >> 3] = dt;
        if (typeof Module.onKnNcompDecoded === "function") {
            Module.onKnNcompDecoded(path_ptr ? UTF8ToString(path_ptr) : "", src_len, dec.byteLength, dt);
        }
        return 1;
    } catch (e) {
        return 0;
    }
});
#endif

static int panel_decode_ncomp_memfs_file(const char *path) {
#ifdef __EMSCRIPTEN__
    if (!path || !*path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char hdr[4] = {0, 0, 0, 0};
    const size_t nread = fread(hdr, 1, 4, f);
    if (nread != 4 || !panel_is_ncomp_magic(hdr, 4)) {
        fclose(f);
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    const long fsize = ftell(f);
    if (fsize < 32 || fsize > 64 * 1024 * 1024) {
        fclose(f);
        return 0;
    }
    rewind(f);
    unsigned char *wire = (unsigned char *) malloc((size_t) fsize);
    if (!wire) {
        fclose(f);
        return 0;
    }
    const size_t got = fread(wire, 1, (size_t) fsize, f);
    fclose(f);
    if (got != (size_t) fsize) {
        free(wire);
        return 0;
    }
    unsigned char *dec = NULL;
    int dec_len = 0;
    double decode_ms = 0.0;
    const int ok = kn_panel_ncomp_decode_js(path, wire, (int) fsize, &dec, &dec_len, &decode_ms);
    free(wire);
    if (!ok || !dec || dec_len <= 0) {
        free(dec);
        return 0;
    }
    FILE *wf = fopen(path, "wb");
    if (!wf) {
        free(dec);
        return 0;
    }
    const size_t wrote = fwrite(dec, 1, (size_t) dec_len, wf);
    fclose(wf);
    free(dec);
    if (wrote != (size_t) dec_len) return 0;
    g_ncomp_decoded_files++;
    g_ncomp_wire_bytes += (unsigned long) fsize;
    g_ncomp_decoded_bytes += (unsigned long) dec_len;
    g_ncomp_decode_ms += decode_ms;
    return 1;
#else
    (void) path;
    return 0;
#endif
}

static void panel_drain_arrived_assets(void) {
    char arrival_path[1024];
    int drained = 0;
    while (drained < 64 && web_asset_poll_arrived(arrival_path, sizeof(arrival_path))) {
        panel_decode_ncomp_memfs_file(arrival_path);
        texture_cache_reload(arrival_path);
        geometry_cache_reload(arrival_path);
        gltf_model_forget(arrival_path);
        user_asset_arrived(arrival_path);
        drained++;
    }
    if (drained > 0) asset_arrival_bump();
}

// ------------------------------------------------------------------
// Worker-safe GLFW / main.c shims (no window/document required)
// ------------------------------------------------------------------

double glfwGetTime(void) {
#ifdef __EMSCRIPTEN__
    return emscripten_get_now() * 0.001;
#else
    return 0.0;
#endif
}

void glfwGetFramebufferSize(GLFWwindow *window, int *width, int *height) {
    (void) window;
    if (width) *width = g_fb_width;
    if (height) *height = g_fb_height;
}

void glfwGetWindowSize(GLFWwindow *window, int *width, int *height) {
    (void) window;
    if (width) *width = g_fb_width;
    if (height) *height = g_fb_height;
}

void glfwSetInputMode(GLFWwindow *window, int mode, int value) {
    (void) window;
    (void) mode;
    (void) value;
}

int glfwGetKey(GLFWwindow *window, int key) {
    (void) window;
    (void) key;
    return 0;
}

int glfwGetMouseButton(GLFWwindow *window, int button) {
    (void) window;
    (void) button;
    return 0;
}

void glfwGetCursorPos(GLFWwindow *window, double *xpos, double *ypos) {
    (void) window;
    if (xpos) *xpos = 0.0;
    if (ypos) *ypos = 0.0;
}

void glfwSetWindowSize(GLFWwindow *window, int width, int height) {
    (void) window;
    if (width > 0) g_fb_width = width;
    if (height > 0) g_fb_height = height;
}

void glfwSwapInterval(int interval) {
    (void) interval;
}

void client_animate_object_texture(Object *object, const float now) {
    (void) object;
    (void) now;
}

void client_clear_players(Client *client) { (void) client; }
void client_enter_game(Client *client) { (void) client; }
Player *client_find_player(Client *client, const int uid) {
    if (!client) return NULL;
    for (size_t i = 0; i < client->game.player_count; i++) {
        if (client->game.players[i] && client->game.players[i]->uid == uid) return client->game.players[i];
    }
    return NULL;
}
void client_force_player_positions(Client *client) { (void) client; }
void client_mouse_settings_changed(void) {}
void sandbox_disconnect(void) {}
void sandbox_stop(void) {}

// ------------------------------------------------------------------
// Map lighting (mirrors client/src/main.c client_apply_map_lighting)
// ------------------------------------------------------------------

static float panel_json_number_or(const cJSON *json, const float fallback) {
    if (!json) return fallback;
    if (cJSON_IsNumber(json)) {
        const float v = (float) json->valuedouble;
        return isfinite(v) ? v : fallback;
    }
    if (cJSON_IsString(json) && json->valuestring && json->valuestring[0]) {
        char *end = NULL;
        const float v = strtof(json->valuestring, &end);
        if (end && end != json->valuestring && isfinite(v)) return v;
    }
    return fallback;
}

static vec4 panel_json_color_or(const cJSON *json, const vec4 fallback) {
    if (!json) return fallback;
    if (cJSON_IsNumber(json)) {
        return hex_to_vec((int) json->valuedouble);
    }
    if (cJSON_IsString(json) && json->valuestring && json->valuestring[0]) {
        const char *s = json->valuestring;
        if (s[0] == '#') s++;
        else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
        char *end = NULL;
        const unsigned long hex = strtoul(s, &end, 16);
        if (end && end != s) return hex_to_vec((int) hex);
    }
    return fallback;
}

static float panel_json_finite_or(const cJSON *json, const float fallback) {
    return panel_json_number_or(json, fallback);
}

static int panel_json_truthy(const cJSON *json) {
    if (!json || cJSON_IsNull(json) || cJSON_IsFalse(json)) return 0;
    if (cJSON_IsNumber(json)) return cJSON_GetNumberValue(json) != 0;
    if (cJSON_IsString(json)) return cJSON_GetStringValue(json)[0] != 0;
    return 1;
}

static void panel_apply_map_lighting(const Map *map) {
    if (!map || !map->raw_data) return;

    const cJSON *raw = map->raw_data;
    const vec4 black = {0.0f, 0.0f, 0.0f, 1.0f};
    const vec4 white = {1.0f, 1.0f, 1.0f, 1.0f};
    const vec4 default_sky = {0.58f, 0.78f, 0.96f, 1.0f};

    const cJSON *ambient = cJSON_GetObjectItem(raw, "ambient");
    const cJSON *light = cJSON_GetObjectItem(raw, "light");
    const cJSON *fog_far = cJSON_GetObjectItem(raw, "fogD");

    g_render_lighting.ambient_color = panel_json_truthy(ambient) ? panel_json_color_or(ambient, white) : (vec4){0.6f, 0.6f, 0.6f, 1.0f};
    g_render_lighting.ambient_intensity = panel_json_truthy(ambient) ? panel_json_finite_or(cJSON_GetObjectItem(raw, "ambientI"), 1.0f) : 0.7f;
    g_render_lighting.light_color = panel_json_truthy(light) ? panel_json_color_or(light, white) : white;
    g_render_lighting.light_intensity = panel_json_truthy(light) ? panel_json_finite_or(cJSON_GetObjectItem(raw, "lightI"), 1.3f) : 1.1f;

    const cJSON *j_sky = cJSON_GetObjectItem(raw, "sky");
    vec4 sky_col = panel_json_color_or(j_sky, default_sky);
    if (sky_col.x < 0.01f && sky_col.y < 0.01f && sky_col.z < 0.01f) {
        const cJSON *dome0 = cJSON_GetObjectItem(raw, "skyDomeCol0");
        if (dome0) {
            sky_col = panel_json_color_or(dome0, default_sky);
        } else {
            sky_col = default_sky;
        }
    }
    g_render_lighting.sky_color = sky_col;
    g_render_lighting.fog_color = panel_json_color_or(cJSON_GetObjectItem(raw, "fog"), white);
    g_render_lighting.fog_near = 1.0f;

    const float fog_far_value = panel_json_number_or(fog_far, NAN);
    g_render_lighting.fog_far = isfinite(fog_far_value) ? fog_far_value : 0.0f;
    g_render_lighting.enabled = 1;
    g_render_lighting.fog_enabled = isfinite(fog_far_value) && g_render_lighting.fog_far > g_render_lighting.fog_near;

    const float sun_y = panel_json_finite_or(cJSON_GetObjectItem(raw, "sunAngY"), 54.0f);
    const float sun_x = panel_json_finite_or(cJSON_GetObjectItem(raw, "sunAngX"), 90.0f);
    const float u = (float) M_PI * (sun_y / -180.0f);
    const float v = (float) M_PI * (sun_x / -180.0f);

    g_render_lighting.light_direction.x = cosf(v);
    g_render_lighting.light_direction.y = sinf(v) * sinf(u);
    g_render_lighting.light_direction.z = sinf(v) * cosf(u);

    const float len = sqrtf(
        g_render_lighting.light_direction.x * g_render_lighting.light_direction.x +
        g_render_lighting.light_direction.y * g_render_lighting.light_direction.y +
        g_render_lighting.light_direction.z * g_render_lighting.light_direction.z
    );
    if (len > 0.0f) {
        g_render_lighting.light_direction.x /= len;
        g_render_lighting.light_direction.y /= len;
        g_render_lighting.light_direction.z /= len;
    }

    glClearColor(g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z, 1.0f);
    sky_load(raw);
    sky_physical_set_map(map);
    map_environment_map_loaded(map, NULL);
    (void) black;
}

static void panel_unload_map(void) {
    if (!g_client.game.map) return;
    shadow_unload_map();
    rt_unload_map();
    map_post_unload(g_client.scene);
    map_environment_unload();
    scene_remove_map_meshes(g_client.scene, g_client.game.map);
    cJSON *raw = (cJSON *) g_client.game.map->raw_data;
    map_fini(g_client.game.map);
    if (raw) cJSON_Delete(raw);
    g_client.game.map = NULL;
    g_client.map_loaded = 0;
    g_loaded_map_index = -1;
    g_map_bounds_valid = 0;
}

static PanelMatchSlot *panel_get_slot(const int slot_idx) {
    const int idx = (slot_idx >= 0 && slot_idx < PANEL_MAX_SLOTS) ? slot_idx : 0;
    PanelMatchSlot *s = &g_slots[idx];
    if (!s->in_use) {
        memset(s, 0, sizeof(*s));
        s->players_scene = scene_init();
        s->fps_scene = scene_init();
        s->in_use = 1;
    }
    return s;
}

static void panel_bind_slot(const int slot_idx) {
    const int idx = (slot_idx >= 0 && slot_idx < PANEL_MAX_SLOTS) ? slot_idx : 0;
    g_active_slot = idx;
    PanelMatchSlot *s = panel_get_slot(idx);
    g_client.game.players = s->players;
    g_client.game.player_count = s->player_count;
    g_client.me = s->me;
    g_client.fps_scene = s->fps_scene;
    g_follow_sid = s->pinned_follow_sid;
    g_camera_mode = s->camera_mode;
}

static void panel_save_active_slot(void) {
    PanelMatchSlot *s = &g_slots[g_active_slot];
    if (!s->in_use) return;
    s->players = g_client.game.players;
    s->player_count = g_client.game.player_count;
    s->me = g_client.me;
    s->pinned_follow_sid = g_follow_sid;
    s->camera_mode = g_camera_mode;
}

static void panel_clear_slot(const int slot_idx) {
    if (slot_idx < 0 || slot_idx >= PANEL_MAX_SLOTS) return;
    PanelMatchSlot *s = &g_slots[slot_idx];
    if (!s->in_use) return;
    for (size_t i = 0; i < s->player_count; i++) {
        Player *player = s->players[i];
        if (!player) continue;
        if (player->mesh) {
            Scene *target_scene = player->render_you ? s->fps_scene : s->players_scene;
            if (target_scene) scene_remove_player_mesh(target_scene, player->mesh, player->loadout_size);
            player_meshes_fini(player);
        }
        free(player->loadout);
        free(player->ammo);
        free(player->reloads);
        free(player->input_queue);
        free(player);
    }
    free(s->players);
    s->players = NULL;
    s->player_count = 0;
    s->me = NULL;
    s->pinned_follow_sid = 0;
    s->killer_sid = 0;
    s->camera_mode = 0;
    s->has_last_cam = 0;
    memset(s->feel, 0, sizeof(s->feel));
    if (g_active_slot == slot_idx) {
        g_client.game.players = NULL;
        g_client.game.player_count = 0;
        g_client.me = NULL;
        g_follow_sid = 0;
    }
}

static Player *panel_find_player(const int sid) {
    for (size_t i = 0; i < g_client.game.player_count; i++) {
        if (g_client.game.players[i] && g_client.game.players[i]->uid == sid) {
            return g_client.game.players[i];
        }
    }
    return NULL;
}

static void panel_sync_arms_visibility(Player *p) {
    if (!p || !p->mesh) return;
    const PlayerMesh *pm = (const PlayerMesh *) p->mesh;
    if (!pm->arms) return;
    for (int s = 0; s < p->loadout_size; s++) {
        const PlayerArms *arms = pm->arms[s];
        if (!arms) continue;
        const int vis = (s == p->loadout_index) ? 1 : 0;
        if (arms->weapon_right) arms->weapon_right->visible = vis;
        if (arms->weapon_left) arms->weapon_left->visible = vis;
        if (arms->attachment) arms->attachment->visible = vis;
        if (arms->charm_mount) arms->charm_mount->visible = vis;
        if (arms->charm) arms->charm->visible = vis;
        if (arms->flap) arms->flap->visible = vis;
        if (arms->wrist) arms->wrist->visible = vis;
        for (int j = 0; j < 2; j++) {
            const PlayerArmMesh *arm = j ? arms->left : arms->right;
            if (!arm) continue;
            if (arm->extender) arm->extender->visible = vis;
            if (arm->upper) arm->upper->visible = vis;
            if (arm->joint) arm->joint->visible = vis;
            for (size_t k = 0; arm->lower && k < arm->lower->mesh_count; k++) {
                arm->lower->meshes[k]->visible = vis;
            }
        }
    }
}

static void panel_rebuild_player_mesh(Player *p, const int render_you) {
    if (!p) return;
    PanelMatchSlot *slot = panel_get_slot(g_active_slot);
    if (p->mesh) {
        Scene *old_scene = p->render_you ? slot->fps_scene : slot->players_scene;
        if (old_scene) scene_remove_player_mesh(old_scene, p->mesh, p->loadout_size);
        player_meshes_fini(p);
    }
    p->render_you = render_you ? 1 : 0;
    player_generate_meshes(p, p->render_you);
    if (p->mesh) {
        panel_sync_arms_visibility(p);
        Scene *new_scene = p->render_you ? slot->fps_scene : slot->players_scene;
        if (new_scene) scene_add_player_mesh(new_scene, p->mesh, p->loadout_size);
    }
}

static int panel_weapon_has_model(const int wid) {
    if (wid < 0 || !g_client.game.weapons || (size_t) wid >= g_client.game.weapon_count) return 0;
    const Weapon *w = g_client.game.weapons[wid];
    if (!w) return 0;
    return (w->src && w->src[0]) ? 1 : 0;
}

static int panel_resolve_weapon_id(const int class_index, const int raw_weapon_id) {
    const int ci = (class_index >= 0 && (size_t) class_index < g_client.game.class_count) ? class_index : 0;
    int class_primary = 1; // Triggerman Assault Rifle (weapon_2.obj) fallback
    if (g_client.game.classes && g_client.game.classes[ci].loadout) {
        const int cand = g_client.game.classes[ci].loadout[0];
        if (panel_weapon_has_model(cand)) class_primary = cand;
    }
    // Wire ticks often emit weapon=0 when unset. Weapon 0 is Hunter's Sniper Rifle (weapon_1.obj),
    // so only keep weapon=0 when class_index == 1 (Hunter); otherwise use the class's real primary.
    if (raw_weapon_id < 0 || (raw_weapon_id == 0 && ci != 1)) {
        return class_primary;
    }
    if (panel_weapon_has_model(raw_weapon_id)) {
        return raw_weapon_id;
    }
    return class_primary;
}

static PanelFeelState *panel_get_feel(PanelMatchSlot *slot, const int sid) {
    if (!slot || sid <= 0) return NULL;
    PanelFeelState *empty = NULL;
    for (int i = 0; i < PANEL_MAX_PEERS; i++) {
        if (slot->feel[i].valid && slot->feel[i].sid == sid) return &slot->feel[i];
        if (!slot->feel[i].valid && !empty) empty = &slot->feel[i];
    }
    if (empty) {
        memset(empty, 0, sizeof(*empty));
        empty->sid = sid;
        empty->sticky_weapon_id = -1;
        return empty;
    }
    return NULL;
}

extern void player_step(Player *player, float distance);

typedef struct {
    float lean_pull;
    float lean_pull_z;
    float bob_pull_y;
    float bob_pull_z;
    float step_pull;
    float land_bob_pull;
    float recoil_pull;
    float recoil_y_pull;
} PanelFrameDecay;

static void panel_update_weapon_feel(PanelMatchSlot *slot, Player *p, const float dt_ms, const PanelFrameDecay *decay) {
    if (!slot || !p || !p->active) return;
    const float delta = dt_ms * 0.001f;

    // 1. Real KrunkNative idle breathing animation (shared/src/player.c:4882)
    p->idle_anim += game_constants.idle_anim_speed * delta;

    PanelFeelState *fs = panel_get_feel(slot, p->uid);
    if (!fs) return;
    if (!fs->valid) {
        fs->valid = 1;
        fs->sid = p->uid;
        fs->prev_pos[0] = p->position.x;
        fs->prev_pos[1] = p->position.y;
        fs->prev_pos[2] = p->position.z;
        fs->prev_yaw = p->direction.y;
        fs->prev_pitch = p->direction.x;
        fs->prev_vy = p->velocity.y;
        fs->prev_on_ground = p->on_ground;
        return;
    }

    // 2. Real KrunkNative look sway (shared/src/player.c:2309-2320)
    float yaw_delta = normalize_angle(fs->prev_yaw - p->direction.y);
    float pitch_delta = normalize_angle(fs->prev_pitch - p->direction.x);
    yaw_delta = CLAMP(yaw_delta, -0.35f, 0.35f);
    pitch_delta = CLAMP(pitch_delta, -0.25f, 0.25f);

    if (p->render_you) {
        p->lean_anim.x -= yaw_delta * game_constants.lean_sensitivity;
        p->lean_anim.x = CLAMP(p->lean_anim.x, -game_constants.lean_max, game_constants.lean_max);

        p->lean_anim.y -= pitch_delta * game_constants.lean_sensitivity;
        p->lean_anim.y = CLAMP(p->lean_anim.y, -game_constants.lean_max, game_constants.lean_max);

        p->lean_anim.x *= decay->lean_pull;
        p->lean_anim.y *= decay->lean_pull;
        p->lean_anim.z *= decay->lean_pull_z;

        p->bob_anim.y *= decay->bob_pull_y;
        p->bob_anim.z *= decay->bob_pull_z;

        p->recoil.x *= decay->lean_pull;
        p->recoil.z *= decay->lean_pull;
    }

    // 3. Real KrunkNative movement step bob & strafe lean (shared/src/player.c:2740-2765)
    const float dx = p->position.x - fs->prev_pos[0];
    const float dy = p->position.y - fs->prev_pos[1];
    const float dz = p->position.z - fs->prev_pos[2];
    const float disp2d = hypotf(dx, dz);
    const int teleported = (disp2d > 25.0f || fabsf(dy) > 25.0f);
    float step_dist = teleported ? 0.0f : disp2d;
    if (step_dist > 3.5f) step_dist = 3.5f;

    if (p->render_you && !teleported) {
        p->bob_anim.z += step_dist * game_constants.bob_mlt_z;
        p->bob_anim.y += dy * game_constants.bob_mlt_y;
        p->bob_anim.y = CLAMP(p->bob_anim.y, -0.35f, 0.35f);
        p->bob_anim.z = CLAMP(p->bob_anim.z, -0.35f, 0.35f);
    }

    if (p->on_ground && step_dist >= 0.02f) {
        player_step(p, step_dist);
        if (p->render_you) {
            const float right_x = cosf(p->direction.y);
            const float right_z = -sinf(p->direction.y);
            const float strafe = p->velocity.x * right_x + p->velocity.z * right_z;
            const float z_lean_mlt = (p->weapon && p->weapon->z_lean_mlt) ? p->weapon->z_lean_mlt : 1.0f;
            p->lean_anim.z -= (strafe * delta) * game_constants.lean_mlt_z * z_lean_mlt;
            p->lean_anim.z = CLAMP(p->lean_anim.z, -game_constants.lean_max, game_constants.lean_max);
        }
    } else if (p->render_you) {
        p->step_val *= decay->step_pull;
    }
    const float chase_alpha = fminf(1.0f, 0.15f * (dt_ms / 16.667f));
    p->step_chase += (p->step_val - p->step_chase) * chase_alpha;

    // 4. Landing bob (when touching down from air)
    if (!fs->prev_on_ground && p->on_ground && fs->prev_vy < -0.05f) {
        p->land_bob_y = CLAMP(fs->prev_vy * 0.25f, -0.45f, 0.0f);
    }
    p->land_bob_y *= decay->land_bob_pull;

    // 5. Firing recoil impulse & decay
    if (fs->shooting) {
        const float rec = (p->weapon && p->weapon->recoil > 0.0f) ? p->weapon->recoil : 0.003f;
        p->recoil_anim = fminf(1.0f, p->recoil_anim + 0.35f);
        p->recoil_anim_y = fminf(0.35f, p->recoil_anim_y + rec * 12.0f);
        fs->shooting = 0;
    }
    p->recoil_anim *= decay->recoil_pull;
    p->recoil_anim_y *= decay->recoil_y_pull;

    // 6. Smooth crouch/slide interpolation (matches shared/src/player.c:2475-2494)
    {
        const float crouch_spd = (game_constants.crouch_speed > 0.0f) ? game_constants.crouch_speed : 0.0075f;
        const float target_c = CLAMP(fs->target_crouch, 0.0f, 1.0f);
        const float step_c = crouch_spd * dt_ms;
        if (p->crouch_val < target_c) {
            p->crouch_val = fminf(target_c, p->crouch_val + step_c);
            if (p->render_you && p->on_ground) {
                p->bob_anim.y -= game_constants.crouch_anim * 1.4f * dt_ms;
            }
        } else if (p->crouch_val > target_c) {
            p->crouch_val = fmaxf(target_c, p->crouch_val - step_c);
            if (p->render_you && p->on_ground) {
                p->bob_anim.y += game_constants.crouch_anim * dt_ms;
            }
        }
        p->crouch_val = CLAMP(p->crouch_val, 0.0f, 1.0f);
    }

    // 7. Smooth ADS ramp and reload timer decay
    {
        const float aim_ms = (p->weapon && p->weapon->aim_speed > 0.0f) ? (p->weapon->aim_speed * 1000.0f) : 130.0f;
        const float aim_step = dt_ms / aim_ms;
        if (p->aim_val < fs->target_ads) {
            p->aim_val = fminf(fs->target_ads, p->aim_val + aim_step);
        } else if (p->aim_val > fs->target_ads) {
            p->aim_val = fmaxf(fs->target_ads, p->aim_val - aim_step);
        }
        p->aim_val = CLAMP(p->aim_val, 0.0f, 1.0f);
    }
    p->reload_timer = fmaxf(0.0f, p->reload_timer - dt_ms * 0.001f);
    if (!fs->prev_reloading && p->reload_timer <= 0.0f) {
        p->reload_timer = 0.0f;
    }

    fs->prev_pos[0] = p->position.x;
    fs->prev_pos[1] = p->position.y;
    fs->prev_pos[2] = p->position.z;
    fs->prev_yaw = p->direction.y;
    fs->prev_pitch = p->direction.x;
    fs->prev_vy = p->velocity.y;
    fs->prev_on_ground = p->on_ground;
}

static Player *panel_get_or_create_player(const int sid, const int class_index, const int render_you,
                                          const int desired_wid, const int weapon_index) {
    Player *p = panel_find_player(sid);
    if (p) {
        int rebuild = (p->render_you != (render_you ? 1 : 0) || !p->mesh);
        if (class_index >= 0 && (size_t) class_index < g_client.game.class_count && p->class_index != class_index) {
            p->class_index = class_index;
            rebuild = 1;
        }
        if (desired_wid >= 0 && p->game->weapons &&
            (size_t) desired_wid < p->game->weapon_count &&
            p->game->weapons[desired_wid]) {
            if (p->loadout && p->loadout_size > 0) {
                if (p->loadout[0] != desired_wid) {
                    p->loadout[0] = desired_wid;
                    rebuild = 1;
                }
                p->loadout_index = 0;
            }
            p->weapon = p->game->weapons[desired_wid];
        } else if (weapon_index >= 0 && weapon_index < p->loadout_size) {
            p->loadout_index = weapon_index;
            if (p->loadout && p->game->weapons) {
                const int wid = p->loadout[p->loadout_index];
                if (wid >= 0 && (size_t) wid < p->game->weapon_count && p->game->weapons[wid]) {
                    p->weapon = p->game->weapons[wid];
                }
            }
        }
        if (rebuild) {
            panel_rebuild_player_mesh(p, render_you);
        }
        return p;
    }

    p = player_init(&g_client.game);
    if (!p) return NULL;

    p->uid = sid;
    p->class_index = class_index >= 0 ? class_index : 0;
    snprintf(p->name, sizeof(p->name), "SID_%d", sid);
    player_spawn(p);
    p->swap_timer = 0.0f;
    p->reload_timer = 0.0f;
    p->aim_val = 0.0f;
    p->active = 1;

    if (desired_wid >= 0 && p->game->weapons &&
        (size_t) desired_wid < p->game->weapon_count &&
        p->game->weapons[desired_wid]) {
        if (p->loadout && p->loadout_size > 0) {
            p->loadout[0] = desired_wid;
            p->loadout_index = 0;
        }
        p->weapon = p->game->weapons[desired_wid];
    } else if (weapon_index >= 0 && weapon_index < p->loadout_size) {
        p->loadout_index = weapon_index;
        if (p->loadout && p->game->weapons) {
            const int wid = p->loadout[p->loadout_index];
            if (wid >= 0 && (size_t) wid < p->game->weapon_count && p->game->weapons[wid]) {
                p->weapon = p->game->weapons[wid];
            }
        }
    }

    Player **next = realloc(g_client.game.players, (g_client.game.player_count + 1) * sizeof(Player *));
    if (!next) {
        free(p);
        return NULL;
    }
    g_client.game.players = next;
    g_client.game.players[g_client.game.player_count++] = p;

    panel_rebuild_player_mesh(p, render_you);
    return p;
}

static void panel_retain_players(const int *sids, const int count) {
    PanelMatchSlot *slot = panel_get_slot(g_active_slot);
    size_t write_idx = 0;
    for (size_t i = 0; i < g_client.game.player_count; i++) {
        Player *p = g_client.game.players[i];
        int keep = 0;
        if (p) {
            for (int k = 0; k < count; k++) {
                if (sids[k] == p->uid) {
                    keep = 1;
                    break;
                }
            }
        }
        if (keep) {
            g_client.game.players[write_idx++] = p;
        } else if (p) {
            if (p->mesh) {
                Scene *old_scene = p->render_you ? slot->fps_scene : slot->players_scene;
                if (old_scene) scene_remove_player_mesh(old_scene, p->mesh, p->loadout_size);
                player_meshes_fini(p);
            }
            if (g_client.me == p) g_client.me = NULL;
            for (int f = 0; f < PANEL_MAX_PEERS; f++) {
                if (slot->feel[f].valid && slot->feel[f].sid == p->uid) {
                    memset(&slot->feel[f], 0, sizeof(slot->feel[f]));
                    break;
                }
            }
            if (slot->killer_sid == p->uid) slot->killer_sid = 0;
            free(p->loadout);
            free(p->ammo);
            free(p->reloads);
            free(p->input_queue);
            free(p);
        }
    }
    g_client.game.player_count = write_idx;
}

static int parse_vec3_json(const cJSON *v, float out[3]) {
    if (!cJSON_IsArray(v) || cJSON_GetArraySize(v) < 3) return 0;
    const cJSON *x = cJSON_GetArrayItem(v, 0);
    const cJSON *y = cJSON_GetArrayItem(v, 1);
    const cJSON *z = cJSON_GetArrayItem(v, 2);
    if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || !cJSON_IsNumber(z)) return 0;
    out[0] = (float) x->valuedouble;
    out[1] = (float) y->valuedouble;
    out[2] = (float) z->valuedouble;
    return 1;
}

static int panel_pos_nonzero(const float pos[3]) {
    if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2])) return 0;
    if (fabsf(pos[0]) > 15000.0f || fabsf(pos[1]) > 15000.0f || fabsf(pos[2]) > 15000.0f) return 0;
    return fabsf(pos[0]) > 0.05f || fabsf(pos[1]) > 0.05f || fabsf(pos[2]) > 0.05f;
}

static int panel_peer_is_alive_valid(const PanelPeerInput *p) {
    if (!p || !p->active || p->hp <= 0.0f) return 0;
    return panel_pos_nonzero(p->pos);
}

static int panel_pos_in_map_bounds(const float pos[3]) {
    if (!g_map_bounds_valid) return 1;
    const float margin = 450.0f;
    return pos[0] >= g_map_min[0] - margin && pos[0] <= g_map_max[0] + margin &&
           pos[1] >= g_map_min[1] - margin && pos[1] <= g_map_max[1] + margin &&
           pos[2] >= g_map_min[2] - margin && pos[2] <= g_map_max[2] + margin;
}

static float panel_dist2(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

static void push_or_update_peer(PanelPeerInput *peers, int *count, const PanelPeerInput *in) {
    if (in->sid <= 0) return;
    for (int i = 0; i < *count; i++) {
        if (peers[i].sid == in->sid) {
            PanelPeerInput merged = *in;
            if (!panel_pos_nonzero(merged.pos) && panel_pos_nonzero(peers[i].pos)) {
                memcpy(merged.pos, peers[i].pos, sizeof(merged.pos));
            }
            if (merged.hp <= 0.0f && peers[i].hp > 0.0f) {
                merged.hp = peers[i].hp;
            }
            if (merged.weapon_id < 0 && peers[i].weapon_id >= 0) {
                merged.weapon_id = peers[i].weapon_id;
            }
            peers[i] = merged;
            return;
        }
    }
    if (*count < PANEL_MAX_PEERS) {
        peers[(*count)++] = *in;
    }
}

// ------------------------------------------------------------------
// Public WASM exports for Web Worker + OffscreenCanvas
// ------------------------------------------------------------------

#ifdef __EMSCRIPTEN__
EM_JS(int, kn_panel_create_webgl2_context, (void), {
    var c = (typeof Module !== 'undefined' && Module.canvas) ? Module.canvas : null;
    if (!c || typeof c.getContext !== 'function') return 0;
    var gl = c.getContext('webgl2', {
        alpha: false,
        depth: true,
        stencil: false,
        antialias: Module.knAntialias !== false,
        premultipliedAlpha: false,
        preserveDrawingBuffer: false,
        powerPreference: 'high-performance'
    });
    if (!gl) return 0;
    var handle = GL.registerContext(gl, {
        majorVersion: 2,
        minorVersion: 0,
        enableExtensionsByDefault: true
    });
    if (!handle) return 0;
    GL.makeContextCurrent(handle);
    return handle;
});
#endif

EMSCRIPTEN_KEEPALIVE
int kn_panel_init(int width, int height) {
    if (width > 0) g_fb_width = width;
    if (height > 0) g_fb_height = height;

    if (g_initialized) {
        glViewport(0, 0, g_fb_width, g_fb_height);
        return 1;
    }

#ifdef __EMSCRIPTEN__
    const int ctx = kn_panel_create_webgl2_context();
    if (ctx <= 0) {
        fprintf(stderr, "[kn_panel_wasm] WebGL2 context creation failed on Module.canvas: %d\n", ctx);
        return 0;
    }
#endif

    memset(&g_client, 0, sizeof(g_client));
    memset(g_slots, 0, sizeof(g_slots));
    g_active_slot = 0;
    vt_init(&g_geometry_cache);
    vt_init(&g_texture_cache);
    vt_init(&g_glyph_cache);
    g_client.game.classes = (ClassConfig *) rules_classes();
    g_client.game.class_count = rules_class_count();
    g_client.game.weapons = (Weapon **) rules_weapons();
    g_client.game.weapon_count = rules_weapon_count();

    client_menu_bind(&g_client);
    kn_sdk_client_bind(&g_client);
    client_render_settings_init(&g_client);

    // Enable full KrunkNative rendering quality (high lighting, weapon shine, textures, skybox, viewmodel)
    kn_sdk_client_apply_settings_json(
        "{\"fov\":90,\"weaponFov\":70,\"shadows\":false,\"antialias\":true,\"lighting\":2,"
        "\"pbr\":false,\"bloom\":false,\"taa\":false,\"physicalSky\":false,\"rtMode\":0,"
        "\"showViewmodel\":true,\"hideDefaultHud\":true,\"hideCrosshair\":true}"
    );
    ui_settings_set_string("weaponShine", "true");
    ui_settings_set_string("weaponOffX", "1");
    ui_settings_set_string("weaponOffY", "1");
    ui_settings_set_string("weaponOffZ", "1");
    ui_settings_set_string("weaponADSOffY", "1");
    ui_settings_set_string("weaponBob", "0.9");
    ui_settings_set_string("weaponLean", "1");
    ui_settings_set_string("showWeapon", "true");
    ui_settings_set_string("showWeaponSec", "true");
    ui_settings_set_string("showWeaponMel", "true");

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glViewport(0, 0, g_fb_width, g_fb_height);
    glClearColor(0.55f, 0.74f, 0.92f, 1.0f);

    g_client.scene = scene_init();
    g_pet_world_scene = g_client.scene;
    if (!g_client.scene) {
        fprintf(stderr, "[kn_panel_wasm] scene_init failed\n");
        return 0;
    }
    panel_bind_slot(0);

    g_client.camera.near = 0.6f;
    g_client.camera.far = 2000.0f;
    g_client.camera.fov = 90.0f * (float) M_PI / 180.0f;
    g_client.camera.zoom = 1.0f;
    g_client.camera.position = (vec3){0.0f, 25.0f, 50.0f};

    g_last_render_ms = glfwGetTime() * 1000.0;
    g_initialized = 1;
    return 1;
}

EMSCRIPTEN_KEEPALIVE
void kn_panel_resize(int width, int height) {
    if (width > 0) g_fb_width = width;
    if (height > 0) g_fb_height = height;
    if (g_initialized) {
        glViewport(0, 0, g_fb_width, g_fb_height);
    }
}

EMSCRIPTEN_KEEPALIVE
int kn_panel_load_map_json(int map_index, const char *json_str) {
    if (!g_initialized || !json_str || !*json_str) return 0;
    panel_drain_arrived_assets();
    if (g_client.map_loaded && g_loaded_map_index == map_index) return 1;

    panel_unload_map();

    cJSON *raw = cJSON_Parse(json_str);
    if (!raw || !cJSON_IsObject(raw)) {
        if (raw) cJSON_Delete(raw);
        fprintf(stderr, "[kn_panel_wasm] failed to parse map JSON for map_index=%d\n", map_index);
        return 0;
    }

    Map *map = map_init(raw);
    if (!map) {
        cJSON_Delete(raw);
        fprintf(stderr, "[kn_panel_wasm] map_init failed for map_index=%d\n", map_index);
        return 0;
    }

    g_client.game.map = map;
    g_client.game.ready = 1;
    panel_apply_map_lighting(map);

    scene_reserve(g_client.scene, g_client.scene->mesh_count + map->object_count + 128);
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *obj = map->objects[i];
        if (obj && obj->mesh) {
            scene_add_mesh(g_client.scene, obj->mesh);
        }
    }

    map_post_load(g_client.scene, map);

    // Compute playable bounds and spawn centroid for out-of-bounds / dead camera fallback
    g_map_min[0] = map->dimensions.min.x;
    g_map_min[1] = map->dimensions.min.y;
    g_map_min[2] = map->dimensions.min.z;
    g_map_max[0] = map->dimensions.max.x;
    g_map_max[1] = map->dimensions.max.y;
    g_map_max[2] = map->dimensions.max.z;
    g_map_bounds_valid = (g_map_max[0] > g_map_min[0] && g_map_max[2] > g_map_min[2]);
    if (map->spawn_count > 0 && map->spawns) {
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        int sc = 0;
        for (size_t i = 0; i < map->spawn_count; i++) {
            if (!map->spawns[i]) continue;
            sx += map->spawns[i]->position.x;
            sy += map->spawns[i]->position.y;
            sz += map->spawns[i]->position.z;
            sc++;
        }
        if (sc > 0) {
            g_map_center[0] = sx / (float) sc;
            g_map_center[1] = sy / (float) sc + 20.0f;
            g_map_center[2] = sz / (float) sc;
        }
    } else if (g_map_bounds_valid) {
        g_map_center[0] = 0.5f * (g_map_min[0] + g_map_max[0]);
        g_map_center[1] = 0.5f * (g_map_min[1] + g_map_max[1]) + 20.0f;
        g_map_center[2] = 0.5f * (g_map_min[2] + g_map_max[2]);
    }

    g_client.map_loaded = 1;
    g_loaded_map_index = map_index;
    return 1;
}

static int panel_apply_peers(PanelMatchSlot *slot, const PanelPeerInput *peers, int peer_count,
                             int self_sid, int follow_sid, int camera_mode);

EMSCRIPTEN_KEEPALIVE
int kn_panel_set_state_json(const char *tick_json, int default_self_sid, int follow_sid, int camera_mode) {
    if (!g_initialized || !tick_json || !*tick_json) return 0;
    panel_drain_arrived_assets();

    cJSON *root = cJSON_Parse(tick_json);
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return 0;
    }

    const cJSON *j_evict = cJSON_GetObjectItem(root, "_evict_slot");
    if (cJSON_IsNumber(j_evict)) {
        panel_clear_slot((int) j_evict->valuedouble);
        cJSON_Delete(root);
        return 0;
    }

    int slot_idx = 0;
    const cJSON *j_slot = cJSON_GetObjectItem(root, "_slot");
    if (cJSON_IsNumber(j_slot)) {
        slot_idx = (int) j_slot->valuedouble;
    }
    panel_bind_slot(slot_idx);
    PanelMatchSlot *slot = panel_get_slot(g_active_slot);

    const cJSON *j_killer = cJSON_GetObjectItem(root, "killer_sid");
    if (cJSON_IsNumber(j_killer)) {
        slot->killer_sid = (int) j_killer->valuedouble;
    }

    int self_sid = default_self_sid;
    const cJSON *j_src = cJSON_GetObjectItem(root, "source");
    const int is_self_source = (cJSON_IsString(j_src) && strcmp(j_src->valuestring, "krunker_ws_self") == 0);
    const cJSON *j_self = cJSON_GetObjectItem(root, "self_sid");
    if (cJSON_IsNumber(j_self) && j_self->valuedouble > 0) {
        self_sid = (int) j_self->valuedouble;
    } else if (self_sid <= 0 && is_self_source) {
        const cJSON *j_pid = cJSON_GetObjectItem(root, "player_id");
        if (!cJSON_IsNumber(j_pid)) j_pid = cJSON_GetObjectItem(root, "uid");
        if (cJSON_IsNumber(j_pid) && j_pid->valuedouble > 0) {
            self_sid = (int) j_pid->valuedouble;
        }
    }
    g_self_sid = self_sid;
    g_camera_mode = camera_mode ? 1 : 0;

    PanelPeerInput peers[PANEL_MAX_PEERS];
    int peer_count = 0;

    // 1. Self state directly on tick object (ONLY when source is krunker_ws_self or absent, never krunker_ws_peer)
    const int is_peer_source = (cJSON_IsString(j_src) && strcmp(j_src->valuestring, "krunker_ws_peer") == 0);
    float self_pos[3];
    if (!is_peer_source && parse_vec3_json(cJSON_GetObjectItem(root, "pos"), self_pos) && self_sid > 0) {
        PanelPeerInput p;
        memset(&p, 0, sizeof(p));
        p.sid = self_sid;
        p.weapon_id = -1;
        memcpy(p.pos, self_pos, sizeof(self_pos));
        parse_vec3_json(cJSON_GetObjectItem(root, "vel"), p.vel);
        p.yaw = panel_json_number_or(cJSON_GetObjectItem(root, "yaw"), 0.0f);
        p.pitch = panel_json_number_or(cJSON_GetObjectItem(root, "pitch"), 0.0f);
        p.hp = panel_json_number_or(cJSON_GetObjectItem(root, "hp"), 100.0f);
        p.active = (int) panel_json_number_or(cJSON_GetObjectItem(root, "active"), 1.0f) != 0;
        p.crouch = CLAMP(panel_json_number_or(cJSON_GetObjectItem(root, "crouch"), 0.0f), 0.0f, 1.0f);
        p.class_index = (int) panel_json_number_or(cJSON_GetObjectItem(root, "class_index"), 0.0f);
        p.weapon_index = (int) panel_json_number_or(cJSON_GetObjectItem(root, "weapon_index"), 0.0f);
        const cJSON *jw = cJSON_GetObjectItem(root, "weapon");
        if (cJSON_IsNumber(jw)) p.weapon_id = (int) jw->valuedouble;
        p.shooting = panel_json_truthy(cJSON_GetObjectItem(root, "shooting")) ||
                     panel_json_truthy(cJSON_GetObjectItem(root, "shoot"));
        const cJSON *j_input = cJSON_GetObjectItem(root, "input");
        p.ads = panel_json_truthy(cJSON_GetObjectItem(root, "ads")) ||
                (cJSON_IsObject(j_input) && panel_json_truthy(cJSON_GetObjectItem(j_input, "ads")));
        p.reloading = panel_json_truthy(cJSON_GetObjectItem(root, "reloading")) ||
                      (cJSON_IsObject(j_input) && panel_json_truthy(cJSON_GetObjectItem(j_input, "reload")));
        push_or_update_peer(peers, &peer_count, &p);
    }

    // 2. Peer list (`peers` or `players`)
    const cJSON *arr = cJSON_GetObjectItem(root, "peers");
    if (!cJSON_IsArray(arr)) arr = cJSON_GetObjectItem(root, "players");
    if (cJSON_IsArray(arr)) {
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, arr) {
            if (!cJSON_IsObject(item)) continue;
            const cJSON *jsid = cJSON_GetObjectItem(item, "sid");
            if (!cJSON_IsNumber(jsid)) jsid = cJSON_GetObjectItem(item, "id");
            if (!cJSON_IsNumber(jsid)) jsid = cJSON_GetObjectItem(item, "player_id");
            if (!cJSON_IsNumber(jsid) || jsid->valuedouble <= 0) continue;

            PanelPeerInput p;
            memset(&p, 0, sizeof(p));
            p.sid = (int) jsid->valuedouble;
            p.weapon_id = -1;
            if (!parse_vec3_json(cJSON_GetObjectItem(item, "pos"), p.pos)) {
                p.pos[0] = panel_json_number_or(cJSON_GetObjectItem(item, "x"), 0.0f);
                p.pos[1] = panel_json_number_or(cJSON_GetObjectItem(item, "y"), 0.0f);
                p.pos[2] = panel_json_number_or(cJSON_GetObjectItem(item, "z"), 0.0f);
            }
            parse_vec3_json(cJSON_GetObjectItem(item, "vel"), p.vel);
            p.yaw = panel_json_number_or(cJSON_GetObjectItem(item, "yaw"), 0.0f);
            p.pitch = panel_json_number_or(cJSON_GetObjectItem(item, "pitch"), 0.0f);
            p.hp = panel_json_number_or(cJSON_GetObjectItem(item, "hp"), 100.0f);
            p.active = (int) panel_json_number_or(cJSON_GetObjectItem(item, "active"), 1.0f) != 0;
            p.crouch = CLAMP(panel_json_number_or(cJSON_GetObjectItem(item, "crouch"), 0.0f), 0.0f, 1.0f);
            p.class_index = (int) panel_json_number_or(cJSON_GetObjectItem(item, "class_index"), 0.0f);
            p.weapon_index = (int) panel_json_number_or(cJSON_GetObjectItem(item, "weapon_index"), 0.0f);
            const cJSON *jw = cJSON_GetObjectItem(item, "weapon");
            if (cJSON_IsNumber(jw)) p.weapon_id = (int) jw->valuedouble;
            p.shooting = panel_json_truthy(cJSON_GetObjectItem(item, "shooting")) ||
                         panel_json_truthy(cJSON_GetObjectItem(item, "shoot"));
            const cJSON *j_input = cJSON_GetObjectItem(item, "input");
            p.ads = panel_json_truthy(cJSON_GetObjectItem(item, "ads")) ||
                    (cJSON_IsObject(j_input) && panel_json_truthy(cJSON_GetObjectItem(j_input, "ads")));
            p.reloading = panel_json_truthy(cJSON_GetObjectItem(item, "reloading")) ||
                          (cJSON_IsObject(j_input) && panel_json_truthy(cJSON_GetObjectItem(j_input, "reload")));
            push_or_update_peer(peers, &peer_count, &p);
        }
    }

    // 3. Raw S2C "k" 13-stride frames
    const cJSON *frames = cJSON_GetObjectItem(root, "raw_frames");
    if (cJSON_IsArray(frames)) {
        const cJSON *f = NULL;
        cJSON_ArrayForEach(f, frames) {
            if (!cJSON_IsObject(f)) continue;
            const cJSON *ft = cJSON_GetObjectItem(f, "type");
            if (!cJSON_IsString(ft) || strcmp(ft->valuestring, "k") != 0) continue;
            const cJSON *args = cJSON_GetObjectItem(f, "args");
            if (!cJSON_IsArray(args) || cJSON_GetArraySize(args) < 2) continue;
            const cJSON *stride = cJSON_GetArrayItem(args, 1);
            if (!cJSON_IsArray(stride)) continue;
            const int n = cJSON_GetArraySize(stride);
            for (int idx = 0; idx + 12 < n; idx += 13) {
                const int sid = (int) panel_json_number_or(cJSON_GetArrayItem(stride, idx), 0.0f);
                if (sid <= 0) continue;
                PanelPeerInput p;
                memset(&p, 0, sizeof(p));
                p.sid = sid;
                p.weapon_id = -1;
                p.pos[0] = panel_json_number_or(cJSON_GetArrayItem(stride, idx + 1), 0.0f);
                p.pos[1] = panel_json_number_or(cJSON_GetArrayItem(stride, idx + 2), 0.0f);
                p.pos[2] = panel_json_number_or(cJSON_GetArrayItem(stride, idx + 3), 0.0f);
                p.yaw = panel_json_number_or(cJSON_GetArrayItem(stride, idx + 4), 0.0f) * (float) M_PI / 180.0f;
                p.pitch = panel_json_number_or(cJSON_GetArrayItem(stride, idx + 5), 0.0f) * (float) M_PI / 180.0f;
                p.crouch = CLAMP(panel_json_number_or(cJSON_GetArrayItem(stride, idx + 8), 0.0f), 0.0f, 1.0f);
                p.hp = 100.0f;
                p.active = 1;
                push_or_update_peer(peers, &peer_count, &p);
            }
        }
    }

    cJSON_Delete(root);
    return panel_apply_peers(slot, peers, peer_count, self_sid, follow_sid, camera_mode);
}

static int panel_apply_peers(PanelMatchSlot *slot, const PanelPeerInput *peers, int peer_count,
                             int self_sid, int follow_sid, int camera_mode) {
    g_self_sid = self_sid;
    g_camera_mode = camera_mode ? 1 : 0;

    // Hard-lock follow target strictly to explicit follow_sid (from expanded Follow dropdown)
    // or self_sid. NEVER cut over to random peers or auto-jump via pinned_follow_sid.
    int target_sid = 0;
    if (follow_sid > 0) {
        target_sid = follow_sid;
    } else if (self_sid > 0) {
        target_sid = self_sid;
    }
    g_follow_sid = target_sid;
    slot->pinned_follow_sid = target_sid;

    int keep_sids[PANEL_MAX_PEERS];
    for (int i = 0; i < peer_count; i++) keep_sids[i] = peers[i].sid;
    panel_retain_players(keep_sids, peer_count);

    g_client.me = NULL;
    for (int i = 0; i < peer_count; i++) {
        const PanelPeerInput *in = &peers[i];
        const int is_followed_fps = (in->sid == target_sid && g_camera_mode == 0);
        PanelFeelState *fs = panel_get_feel(slot, in->sid);
        int resolved_wid = panel_resolve_weapon_id(in->class_index, in->weapon_id);
        if (in->weapon_id <= 0 && fs && fs->sticky_weapon_id >= 0 && in->class_index != 1) {
            resolved_wid = fs->sticky_weapon_id;
        }
        if (resolved_wid >= 0 && g_client.game.weapons &&
            (size_t) resolved_wid < g_client.game.weapon_count &&
            g_client.game.weapons[resolved_wid] && fs) {
            fs->sticky_weapon_id = resolved_wid;
        }
        Player *p = panel_get_or_create_player(in->sid, in->class_index, is_followed_fps, resolved_wid, in->weapon_index);
        if (!p) continue;

        p->position.x = in->pos[0];
        p->position.y = in->pos[1];
        p->position.z = in->pos[2];
        p->velocity.x = in->vel[0];
        p->velocity.y = in->vel[1];
        p->velocity.z = in->vel[2];
        p->direction.x = isfinite(in->pitch) ? player_clamp_pitch(in->pitch) : 0.0f;
        p->direction.y = isfinite(in->yaw) ? normalize_angle(in->yaw) : 0.0f;
        p->health = in->hp;
        p->active = in->active ? 1 : 0;
        p->is_you = is_followed_fps ? 1 : 0;
        {
            const float target_c = CLAMP(in->crouch, 0.0f, 1.0f);
            if (fs) {
                if (!fs->valid) {
                    p->crouch_val = target_c;
                }
                fs->target_crouch = target_c;
            } else {
                p->crouch_val = target_c;
            }
        }
        p->on_ground = fabsf(in->vel[1]) < 0.05f ? 1 : 0;
        // Keep weapon raised (player_spawn sets swap_timer to weapon->swap_time,
        // which would otherwise leave the viewmodel permanently lowered off-screen).
        p->swap_timer = 0.0f;
        if (fs) {
            fs->target_ads = in->ads ? 1.0f : 0.0f;
        }

        if (in->shooting && fs) {
            fs->shooting = 1;
        }

        if (fs) {
            if (in->reloading && !fs->prev_reloading) {
                p->reload_timer = (p->weapon && p->weapon->reload_time > 0.0f) ? p->weapon->reload_time : 1.2f;
            }
            fs->prev_reloading = in->reloading ? 1 : 0;
        }

        player_update_height(p);
        panel_sync_arms_visibility(p);

        if (in->sid == target_sid) {
            g_client.me = p;
        }
    }

    panel_save_active_slot();
    return peer_count;
}

EMSCRIPTEN_KEEPALIVE
float *kn_panel_get_state_fbuf(void) {
    return g_state_fbuf;
}

EMSCRIPTEN_KEEPALIVE
int32_t *kn_panel_get_state_ibuf(void) {
    return g_state_ibuf;
}

EMSCRIPTEN_KEEPALIVE
float *kn_panel_get_cam_buf(void) {
    return g_cam_buf;
}

EMSCRIPTEN_KEEPALIVE
int kn_panel_los_visible(float x0, float y0, float z0, float x1, float y1, float z1) {
    if (!g_client.map_loaded || !g_client.game.map || !g_client.game.map->objects) return 1;
    const Map *map = g_client.game.map;
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float dz = z1 - z0;
    const float inv_dx = fabsf(dx) > 1e-6f ? (1.0f / dx) : 0.0f;
    const float inv_dy = fabsf(dy) > 1e-6f ? (1.0f / dy) : 0.0f;
    const float inv_dz = fabsf(dz) > 1e-6f ? (1.0f / dz) : 0.0f;

    for (size_t i = 0; i < map->object_count; i++) {
        const Object *obj = map->objects[i];
        if (!obj || obj->pickup || obj->flag || obj->ladder || obj->ramp) continue;
        switch (obj->prefab) {
            case PREFAB_TEAM_ZONE:
            case PREFAB_SPAWN_POINT:
            case PREFAB_CAMERA_POSITION:
            case PREFAB_SPECTATE_CAM:
            case PREFAB_OBJECTIVE:
            case PREFAB_BOMB_SITE:
                continue;
            default:
                break;
        }
        const vec3 sz = object_box_size(obj);
        if (sz.x < 0.25f || sz.y < 0.25f || sz.z < 0.25f) continue;

        const float min_x = obj->position.x - sz.x * 0.5f;
        const float max_x = obj->position.x + sz.x * 0.5f;
        const float min_y = obj->position.y;
        const float max_y = obj->position.y + sz.y;
        const float min_z = obj->position.z - sz.z * 0.5f;
        const float max_z = obj->position.z + sz.z * 0.5f;

        float tmin = 0.01f;
        float tmax = 0.99f;

        if (inv_dx != 0.0f) {
            float t1 = (min_x - x0) * inv_dx;
            float t2 = (max_x - x0) * inv_dx;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) continue;
        } else if (x0 < min_x || x0 > max_x) {
            continue;
        }

        if (inv_dy != 0.0f) {
            float t1 = (min_y - y0) * inv_dy;
            float t2 = (max_y - y0) * inv_dy;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) continue;
        } else if (y0 < min_y || y0 > max_y) {
            continue;
        }

        if (inv_dz != 0.0f) {
            float t1 = (min_z - z0) * inv_dz;
            float t2 = (max_z - z0) * inv_dz;
            if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) continue;
        } else if (z0 < min_z || z0 > max_z) {
            continue;
        }

        return 0;
    }
    return 1;
}

EMSCRIPTEN_KEEPALIVE
void kn_panel_set_killer_sid(int slot_idx, int killer_sid) {
    if (!g_initialized) return;
    PanelMatchSlot *slot = panel_get_slot(slot_idx);
    if (slot) slot->killer_sid = killer_sid > 0 ? killer_sid : 0;
}

EMSCRIPTEN_KEEPALIVE
int kn_panel_set_state_bin(int slot_idx, int peer_count, int self_sid, int follow_sid, int camera_mode) {
    if (!g_initialized) return 0;
    panel_drain_arrived_assets();
    panel_bind_slot(slot_idx);
    PanelMatchSlot *slot = panel_get_slot(g_active_slot);
    if (peer_count < 0) peer_count = 0;
    if (peer_count > PANEL_MAX_PEERS) peer_count = PANEL_MAX_PEERS;
    PanelPeerInput peers[PANEL_MAX_PEERS];
    for (int i = 0; i < peer_count; i++) {
        const float *f = g_state_fbuf + i * 9;
        const int32_t *iv = g_state_ibuf + i * 7;
        PanelPeerInput *p = &peers[i];
        p->sid = iv[0];
        p->pos[0] = f[0];
        p->pos[1] = f[1];
        p->pos[2] = f[2];
        p->vel[0] = f[3];
        p->vel[1] = f[4];
        p->vel[2] = f[5];
        p->yaw = f[6];
        p->pitch = f[7];
        p->hp = f[8];
        p->active = iv[1] != 0;
        p->crouch = CLAMP((float) iv[2] * 0.001f, 0.0f, 1.0f);
        p->class_index = iv[3];
        p->weapon_index = iv[4];
        p->weapon_id = iv[5];
        p->shooting = (iv[6] & 1) != 0;
        p->ads = (iv[6] & 2) != 0;
        p->reloading = (iv[6] & 4) != 0;
    }
    return panel_apply_peers(slot, peers, peer_count, self_sid, follow_sid, camera_mode);
}

EMSCRIPTEN_KEEPALIVE
int kn_panel_render(int width, int height, int camera_mode, float orbit_angle) {
    if (!g_initialized) return 0;

    if (width > 0 && height > 0 && (width != g_fb_width || height != g_fb_height)) {
        g_fb_width = width;
        g_fb_height = height;
    }

    PanelMatchSlot *slot = panel_get_slot(g_active_slot);

    // If camera_mode changed between FPS and Orbit, rebuild followed player mesh for FPS vs 3P
    const int next_mode = camera_mode ? 1 : 0;
    if (next_mode != g_camera_mode) {
        g_camera_mode = next_mode;
        slot->camera_mode = next_mode;
        if (g_client.me) {
            panel_rebuild_player_mesh(g_client.me, g_camera_mode == 0);
            player_update_meshes(g_client.me, 0);
        }
    }

    const double now_ms = glfwGetTime() * 1000.0;
    const double prev_ms = slot->last_render_ms > 0.0 ? slot->last_render_ms : g_last_render_ms;
    const float dt_ms = (float) fmin(100.0, fmax(1.0, now_ms - prev_ms));
    slot->last_render_ms = now_ms;
    g_last_render_ms = now_ms;

    // Drain all arrived KrunkNative textures & weapon/prop OBJ models immediately
    // (decoding any .ncomp MEMFS payloads in place before loaders touch them)
    panel_drain_arrived_assets();
    texture_placeholders_check();

    // Smooth per-frame player/weapon bobbing, sway, land-bob, recoil, and mesh animation
    const PanelFrameDecay decay = {
        .lean_pull = powf(game_constants.lean_pull, dt_ms),
        .lean_pull_z = powf(game_constants.lean_pull_z, dt_ms),
        .bob_pull_y = powf(game_constants.bob_pull_y, dt_ms),
        .bob_pull_z = powf(game_constants.bob_pull_z, dt_ms),
        .step_pull = powf(game_constants.step_pull, dt_ms),
        .land_bob_pull = powf(0.988f, dt_ms),
        .recoil_pull = powf(0.985f, dt_ms),
        .recoil_y_pull = powf(0.988f, dt_ms),
    };
    for (size_t i = 0; i < g_client.game.player_count; i++) {
        Player *p = g_client.game.players[i];
        if (p && p->mesh) {
            panel_update_weapon_feel(slot, p, dt_ms, &decay);
            player_update_height(p);
            player_update_meshes(p, dt_ms);
            panel_sync_arms_visibility(p);
        }
    }

    // Update camera from followed player (or map overview fallback if no players yet)
    Camera *cam = &g_client.camera;
    cam->near = 0.6f;
    cam->far = 2000.0f;
    cam->fov = 90.0f * (float) M_PI / 180.0f;
    cam->zoom = 1.0f;

    float me_pos[3] = {0.0f, 0.0f, 0.0f};
    if (g_client.me) {
        me_pos[0] = g_client.me->position.x;
        me_pos[1] = g_client.me->position.y;
        me_pos[2] = g_client.me->position.z;
    }
    const int me_pos_ok = g_client.me && panel_pos_nonzero(me_pos);
    const int me_dead = g_client.me && (!g_client.me->active || g_client.me->health <= 0.0f);
    Player *killer_cam_p = NULL;
    if (g_camera_mode == 0 && me_dead) {
        if (slot->killer_sid > 0 && slot->killer_sid != g_follow_sid) {
            Player *cand = panel_find_player(slot->killer_sid);
            if (cand && cand->active && cand->health > 0.0f) {
                float kpos[3] = {cand->position.x, cand->position.y, cand->position.z};
                if (panel_pos_nonzero(kpos)) killer_cam_p = cand;
            }
        }
        // Fallback: if killer_sid is missing or dead, smoothly look toward the nearest live enemy.
        if (!killer_cam_p) {
            Player *best_enemy = NULL;
            Player *best_any = NULL;
            float best_enemy_d2 = 1e30f;
            float best_any_d2 = 1e30f;
            const int my_team = g_client.me ? g_client.me->team : 0;
            const float ref_x = slot->has_last_cam ? slot->last_cam_pos[0] : me_pos[0];
            const float ref_y = slot->has_last_cam ? slot->last_cam_pos[1] : me_pos[1];
            const float ref_z = slot->has_last_cam ? slot->last_cam_pos[2] : me_pos[2];
            for (size_t i = 0; i < g_client.game.player_count; i++) {
                Player *cand = g_client.game.players[i];
                if (!cand || cand == g_client.me || !cand->active || cand->health <= 0.0f) continue;
                float kpos[3] = {cand->position.x, cand->position.y, cand->position.z};
                if (!panel_pos_nonzero(kpos)) continue;
                const float dx = kpos[0] - ref_x;
                const float dy = kpos[1] - ref_y;
                const float dz = kpos[2] - ref_z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                const int is_enemy = (my_team <= 0 || cand->team != my_team);
                if (is_enemy && d2 < best_enemy_d2) {
                    best_enemy_d2 = d2;
                    best_enemy = cand;
                }
                if (d2 < best_any_d2) {
                    best_any_d2 = d2;
                    best_any = cand;
                }
            }
            killer_cam_p = best_enemy ? best_enemy : best_any;
        }
    }

    if (killer_cam_p) {
        // Real Krunker death-cam: stay anchored at death spot (+4Y) and smoothly rotate to track killer.
        const float ox = me_pos_ok ? me_pos[0] : slot->last_cam_pos[0];
        const float oy = (me_pos_ok ? (me_pos[1] + 4.0f) : slot->last_cam_eye_y);
        const float oz = me_pos_ok ? me_pos[2] : slot->last_cam_pos[2];
        const float tx = killer_cam_p->position.x;
        const float ty = killer_cam_p->position.y + killer_cam_p->height * 0.65f;
        const float tz = killer_cam_p->position.z;
        const float dx = tx - ox;
        const float dy = ty - oy;
        const float dz = tz - oz;
        const float horiz = sqrtf(dx * dx + dz * dz);
        const float target_yaw = atan2f(-dx, -dz);
        const float target_pitch = player_clamp_pitch(atan2f(dy, horiz > 0.001f ? horiz : 0.001f));
        const float rot_alpha = 1.0f - expf(-8.0f * dt_ms * 0.001f);
        const float dyaw = normalize_angle(target_yaw - slot->last_cam_yaw);
        slot->last_cam_yaw = normalize_angle(slot->last_cam_yaw + dyaw * rot_alpha);
        slot->last_cam_pitch = player_clamp_pitch(slot->last_cam_pitch + (target_pitch - slot->last_cam_pitch) * rot_alpha);
        cam->position.x = ox;
        cam->position.y = oy;
        cam->position.z = oz;
        cam->rotation.y = slot->last_cam_yaw;
        cam->rotation.x = slot->last_cam_pitch;
        cam->rotation.z = 0.0f;
    } else if (me_pos_ok) {
        const Player *me = g_client.me;
        const float eye_y = me->position.y + me->height - game_constants.camera_height;
        slot->last_cam_pos[0] = me->position.x;
        slot->last_cam_pos[1] = me->position.y;
        slot->last_cam_pos[2] = me->position.z;
        slot->last_cam_eye_y = eye_y;
        slot->last_cam_yaw = me->direction.y;
        slot->last_cam_pitch = me->direction.x;
        slot->has_last_cam = 1;
        if (g_camera_mode == 0) {
            const float zoom = (me->weapon && me->weapon->zoom > 1.0f) ? me->weapon->zoom : 1.4f;
            cam->fov = (90.0f / (1.0f + me->aim_val * (zoom - 1.0f))) * (float) M_PI / 180.0f;
            cam->position.x = me->position.x;
            cam->position.y = eye_y;
            cam->position.z = me->position.z;
            cam->rotation.x = player_clamp_pitch(me->direction.x + me->recoil_anim_y * game_constants.recoil_mlt + me->land_bob_y * 0.1f);
            cam->rotation.y = me->direction.y;
            cam->rotation.z = 0.0f;
        } else {
            const float dist = 34.0f;
            const float tx = me->position.x;
            const float ty = me->position.y + me->height * 0.65f;
            const float tz = me->position.z;
            cam->position.x = tx + sinf(orbit_angle) * dist;
            cam->position.y = ty + 14.0f;
            cam->position.z = tz + cosf(orbit_angle) * dist;
            const float dx = tx - cam->position.x;
            const float dy = ty - cam->position.y;
            const float dz = tz - cam->position.z;
            const float horiz = sqrtf(dx * dx + dz * dz);
            cam->rotation.y = atan2f(-dx, -dz);
            cam->rotation.x = atan2f(dy, horiz > 0.001f ? horiz : 0.001f);
            cam->rotation.z = 0.0f;
        }
    } else if (slot->has_last_cam) {
        // Hold smoothly at self_sid's last known pose / deathcam while dead or respawning
        if (g_camera_mode == 0) {
            cam->position.x = slot->last_cam_pos[0];
            cam->position.y = slot->last_cam_eye_y;
            cam->position.z = slot->last_cam_pos[2];
            cam->rotation.x = player_clamp_pitch(slot->last_cam_pitch);
            cam->rotation.y = slot->last_cam_yaw;
            cam->rotation.z = 0.0f;
        } else {
            const float dist = 34.0f;
            const float tx = slot->last_cam_pos[0];
            const float ty = slot->last_cam_pos[1] + 7.5f;
            const float tz = slot->last_cam_pos[2];
            cam->position.x = tx + sinf(orbit_angle) * dist;
            cam->position.y = ty + 14.0f;
            cam->position.z = tz + cosf(orbit_angle) * dist;
            const float dx = tx - cam->position.x;
            const float dy = ty - cam->position.y;
            const float dz = tz - cam->position.z;
            const float horiz = sqrtf(dx * dx + dz * dz);
            cam->rotation.y = atan2f(-dx, -dz);
            cam->rotation.x = atan2f(dy, horiz > 0.001f ? horiz : 0.001f);
            cam->rotation.z = 0.0f;
        }
    } else {
        const float dist = 120.0f;
        const float tx = g_map_center[0];
        const float ty = g_map_center[1];
        const float tz = g_map_center[2];
        cam->position.x = tx + sinf(orbit_angle) * dist;
        cam->position.y = ty + 45.0f;
        cam->position.z = tz + cosf(orbit_angle) * dist;
        const float dx = tx - cam->position.x;
        const float dy = ty - cam->position.y;
        const float dz = tz - cam->position.z;
        const float horiz = sqrtf(dx * dx + dz * dz);
        cam->rotation.y = atan2f(-dx, -dz);
        cam->rotation.x = atan2f(dy, horiz > 0.001f ? horiz : 0.001f);
        cam->rotation.z = 0.0f;
    }

    const float aspect = (float) g_fb_width / (float) (g_fb_height > 0 ? g_fb_height : 1);
    camera_update_projection_matrix(cam, aspect);
    camera_update_world_inverse_matrix(cam);

    // Per-frame KrunkNative visual updates
    skin_fx_tick(dt_ms, 1, 0);
    if (g_client.game.map) {
        map_post_frame(g_client.scene, &g_client.game, cam, dt_ms);
        ocean_update(g_client.scene, cam, dt_ms);
    }
    sky_tick(dt_ms);

    glViewport(0, 0, g_fb_width, g_fb_height);
    glClearColor(g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    sky_render(cam);
    scene_render(g_client.scene, cam);
    if (slot->players_scene) {
        scene_render(slot->players_scene, cam);
    }

    // First-person KrunkNative weapon viewmodel pass (hidden when fully scoped, matching vfx.c)
    const int me_scoped = g_client.me && g_client.me->weapon &&
                          g_client.me->weapon->scope && g_client.me->aim_val >= 1.0f;
    if (g_camera_mode == 0 && me_pos_ok && !me_scoped &&
        g_client.me->active && g_client.me->health > 0.0f &&
        g_client.me->mesh && g_client.me->render_you && slot->fps_scene) {
        glClear(GL_DEPTH_BUFFER_BIT);
        Camera fps_cam = *cam;
        fps_cam.fov = 70.0f * (float) M_PI / 180.0f;
        camera_update_projection_matrix(&fps_cam, aspect);
        camera_update_world_inverse_matrix(&fps_cam);
        scene_render(slot->fps_scene, &fps_cam);
    }

    g_cam_buf[0] = cam->position.x;
    g_cam_buf[1] = cam->position.y;
    g_cam_buf[2] = cam->position.z;
    g_cam_buf[3] = cam->rotation.y;
    g_cam_buf[4] = cam->rotation.x;
    g_cam_buf[5] = cam->fov;
    g_frame_count++;
    return (int) g_client.scene->mesh_count;
}

EMSCRIPTEN_KEEPALIVE
const char *kn_panel_get_peers_json(void) {
    size_t pos = 0;
    pos += (size_t) snprintf(g_peers_json_buf + pos, sizeof(g_peers_json_buf) - pos, "[");
    for (size_t i = 0; i < g_client.game.player_count; i++) {
        const Player *p = g_client.game.players[i];
        if (!p) continue;
        if (pos + 350 >= sizeof(g_peers_json_buf)) break;
        const int wid = (p->loadout && p->loadout_index >= 0 && p->loadout_index < p->loadout_size)
                            ? p->loadout[p->loadout_index] : 0;
        const char *wname = (p->weapon && p->weapon->name && p->weapon->name[0]) ? p->weapon->name : "Assault Rifle";
        const int max_ammo = (p->weapon && p->weapon->ammo > 0) ? p->weapon->ammo : 30;
        pos += (size_t) snprintf(
            g_peers_json_buf + pos,
            sizeof(g_peers_json_buf) - pos,
            "%s{\"sid\":%d,\"class_index\":%d,\"pos\":[%.2f,%.2f,%.2f],\"vel\":[%.2f,%.2f,%.2f],\"yaw\":%.4f,\"pitch\":%.4f,\"hp\":%.1f,\"active\":%d,\"weapon\":%d,\"weapon_name\":\"%s\",\"max_ammo\":%d}",
            i > 0 ? "," : "",
            p->uid,
            p->class_index,
            p->position.x, p->position.y, p->position.z,
            p->velocity.x, p->velocity.y, p->velocity.z,
            p->direction.y, p->direction.x,
            p->health,
            p->active ? 1 : 0,
            wid,
            wname,
            max_ammo
        );
    }
    snprintf(g_peers_json_buf + pos, sizeof(g_peers_json_buf) - pos, "]");
    return g_peers_json_buf;
}

EMSCRIPTEN_KEEPALIVE
const char *kn_panel_get_stats_json(void) {
    const Player *me = g_client.me;
    const int wid = (me && me->loadout && me->loadout_index >= 0 && me->loadout_index < me->loadout_size)
                        ? me->loadout[me->loadout_index] : -1;
    snprintf(
        g_stats_json_buf,
        sizeof(g_stats_json_buf),
        "{\"initialized\":%d,\"map_index\":%d,\"follow_sid\":%d,\"weapon_id\":%d,\"step_val\":%.4f,\"idle_anim\":%.4f,\"bob_z\":%.4f,\"lean_x\":%.4f,\"scene_meshes\":%zu,\"fps_meshes\":%zu,\"players\":%zu,\"frames\":%lu,\"width\":%d,\"height\":%d,\"cam_mode\":%d,\"ncomp_files\":%lu,\"ncomp_wire_bytes\":%lu,\"ncomp_decoded_bytes\":%lu,\"ncomp_decode_ms\":%.2f,\"cam\":[%.3f,%.3f,%.3f,%.5f,%.5f,%.5f]}",
        g_initialized,
        g_loaded_map_index,
        g_follow_sid,
        wid,
        me ? me->step_val : 0.0f,
        me ? me->idle_anim : 0.0f,
        me ? me->bob_anim.z : 0.0f,
        me ? me->lean_anim.x : 0.0f,
        g_client.scene ? g_client.scene->mesh_count : 0u,
        g_client.fps_scene ? g_client.fps_scene->mesh_count : 0u,
        g_client.game.player_count,
        g_frame_count,
        g_fb_width,
        g_fb_height,
        g_camera_mode,
        g_ncomp_decoded_files,
        g_ncomp_wire_bytes,
        g_ncomp_decoded_bytes,
        g_ncomp_decode_ms,
        g_client.camera.position.x,
        g_client.camera.position.y,
        g_client.camera.position.z,
        g_client.camera.rotation.y,
        g_client.camera.rotation.x,
        g_client.camera.fov
    );
    return g_stats_json_buf;
}
