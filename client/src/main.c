#include <gl.h>
#include "klog.h"
#include <GLFW/glfw3.h>
#include <client.h>
#include <cosmetics.h>
#include <skin_fx.h>
#include <pets.h>
#include <player_class_model.h> // a spawn builds a class model again
#include <build_info.h>
#include <vfx.h>
#include <ai_render.h>
#include <nametags.h>
#include <sprays.h> // WP-E: the v7 spray wheel overlay
#include <prop_hunt_client.h> // Prop Hunt
#include <hud_social.h> // WP-E: social_reset_server
#include <camera_feel.h>
#include <third_person.h>
#include <class_camera.h> // v10.0.3 class camera: offsets, camTypes, freeMouse aim, the locks
#include <input_script.h> // KRUNKNATIVE_INPUT_SCRIPT movement/feel test driver
#include <frame_target.h>  // web: the frame draws offscreen, the canvas gets it whole
#include <html_ui.h>
#include <html_dom.h> // html_storage_*: the version toggle's old knRuleset entry
#include <ruleset.h>  // the startup log: Krunker v10.0.3
#include <flavor.h>   // --flavor / KN_FLAVOR: the product flavor (Krunker Strike branding)
#include <strike_ui.h> // Krunker Strike: FRVR's mobile page ui/strike/ and its touch controls
#include <strike_ftue.h> // Krunker Strike: the desktop tutorial hooks (the press, the keys and the look)
#include <object_manager.h> // object_manager_restore_map (client_unload_map)
#include <om_interp.h>     // om_interp_frame
#include <ui_logic.h> // keybinds, chat and input settings (client/src/ui/ui_controls.c), every build
#include <quick_play_retry.h> // Escape stops a Quick Play search (quick_play_retry.h)
#include <seek_prefs.h> // seek_prefs_migrate_servers: the one-time Server Type reset at startup
#include <console.h>   // developer console pointer hooks (client/src/ui/ui_console.c)
#include <debug_capture.h>
#include <crash_report.h> // crash handlers, the freeze watchdog, the crash notice (crash_report.c)
#include <install_root.h> // startup chdir of packaged installs
#include <map_post.h>
#include <sky.h>
#include <shadow.h>
#include <rt.h> // --rt-selftest: the ray tracer's CPU BVH against brute force (client/src/rt/rt_selftest.c)
#include <rt.h> // Box Office ray tracing: rt_frame / rt_begin_world / rt_end_world (client/src/rt/)
#include <nav_overlay.h>
#include <ent_bbox.h> // the console's ent_bbox overlay (ent_bbox.c)
#include <map_environment.h> // v7 environment zones, tone mapping, ocean (map_environment.c)
#include <env_map.h> // v10.0.3 GLB reflections: getEnvMap (env_map.c)
#include <ocean.h>
#include <zombies_render.h> // map-logic WP-H in-world (zombies_render.c)
#include <prize_wheel_render.h> // v10.0.3 map prize wheels (prize_wheel_render.c)
#include <wars_banners.h>      // v10.0.3 Turf Wars map banners (wars_banners.c)
#include <hud_gui.h> // map "gui" custom HUD (ui/hud_gui.c)
#include <player_pose_render.h> // player_pose_forget on LEAVE (player_pose_render.c)
#include <math.h>
#include <signal.h> // Ctrl+C / SIGTERM: a clean shutdown (install_quit_signals)
#include <stdio.h>
#include <stdlib.h>
#include <pcg_basic.h>
#include <string.h>
#include <time.h>
#include <stb_image.h>
#include <audio.h>
#include <gltf.h>     // gltf_model_forget (mod_pack.c hooks)
#include <kn_sdk_client.h>
#include <mod_shader.h>
#include <mod_pack.h> // map resource packs (mod_pack.c)
#include <live_events_client.h> // v10.0.3 live events: the EVENT prefab's meshes (event_objects.c)
#ifndef __EMSCRIPTEN__
#include <kn_install.h> // kn_console_init: client.exe's output on Windows (launcher/src/install.c)
#endif
#include <sound_events.h>
#include <voice_chat.h> // voice chat: recorder interval, clips, playback (voice.c)
#include <render_settings.h> // render/display/game settings, frame pacing, scene target (ui_render_settings.c, render_target.c)
#include <remote_images.h>   // the native engine's <img src="http(s)..."> fetcher (streams thumbnails, clan logos)
#include <menu_view.h> // the world behind the menu: menu/death cameras, end slow motion (menu_view.c)
#include <v10_menu.h>  // --sandbox / ?sandbox: the sandbox menu (v10_menu_set_sandbox)
#include <spectate.h> // Krunker spectating (window.Bf5): cameras, controls, #spectateUI (spectate.c, ui/hud_spectate.c)
#include <stalker_client.h> // v10 Stalker: the model's look (stalker_render.c)
#include <hud_map.h>  // WP-E part 2a: minimap + death markers
#include <gamepad.h> // game controllers: v3.1.1 gamepad.js + the controller half of CONTROLS (gamepad.c)
#include <ui_mobile.h> // Krunker's #mobileUI touch controls (ui/ui_mobile.c)
#include <app_mode.h> // game / social hub / editor / viewer pages (app_mode.c)
#include <viewer_embed.h> // the store item view's 3D showcase (viewer/viewer.c)
#include <backend_ui.h> // brain backend: account, matchmaker, --brain / --connect (net/backend_startup.c)
#include <kio_checkout.h> // kio_checkout_window_focused: a payment waiting for the browser
#include <startup_banner.h> // startup log: build, platform, GL (startup_banner.c)
#include <headless.h> // KRUNKNATIVE_HEADLESS / --headless: EGL device context, no window (headless.c)
#include <gl_driver_env.h> // NVIDIA + V-Sync off: relaunch once with __GL_SYNC_TO_VBLANK=0 (gl_driver_relaunch.c)
#include <client_settings.h> // Settings > Client startup options + Exit (ui/ui_client_settings.c)
#include <spin_wheel.h> // the Store's prize wheel canvas + confetti (ui/spin_wheel.c, ui/store_ui.c)
#include <ks_overlay.h> // KrunkScript GAME.OVERLAY canvas (ks/ks_overlay.c, ks/canvas2d.c)
#include <lobby_ui.h> // WP-E: lobby packets, match vote cards (net/lobby_events.c)
#include <krunker_captcha.h> // krunker_captcha_needs_player: the challenge modal takes the pointer
#include <kn_webview.h>       // the challenge drawn in the game UI: its pointer / key codes
#include <krunker_net.h>
#include <krunker_link.h> // KN_KRUNKER_OFFICIAL: --krunker / ?krunker= joins an official krunker.io game (net/krunker_net.c)
#include <game_config.h> // WP-E: GAME_CONFIG on INIT, the round's networkData
#include <map_catalog.h> // startup map lookup (--map, --sandbox, ?map=, ?sandbox)
#include <game_reload.h> // F5: the full reload (game_reload.c)
#include <ks_client.h> // KrunkScript client host: the map's client script (ks/ks_client_host.c)
#include <ks_game.h> // ks_game_free
#include <gpu_timer.h> // KRUNKNATIVE_GPU_TIMING: per-pass GPU / CPU frame times (gpu_timer.c)

#ifdef WIN32
#include <direct.h>
#else
#include <unistd.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

// `--render-scenario` (tools/uidiff, client/src/ui/ui_scenario.c): native engine builds only.
#include <entities.h> // v10 KrunkScript entities / runtime blocks (official lobbies), web builds too
#include <player_names.h> // Hide player names: the game-leave and SPAWN hooks, web builds too
#include <scene_warm.h> // v10.0.4 warmScene: the match-start warm frames, every build
#include <demo_play.h>  // the K.P.D replay player (net/demo_play.c)
#include <hud_replay.h> // its viewer (ui/hud_replay.c) and hitbox outlines (replay_hitbox.c)
#include <asset_fetch.h>
#if defined(KRUNKNATIVE_HTML_ENGINE) && !defined(__EMSCRIPTEN__)
#include <ui_logic.h>
#define SCENARIO_ACTIVE() ui_scenario_active()
#define SCENARIO_PREVIEW() ui_scenario_draws_preview()
#define SCENARIO_NAMETAGS() ui_scenario_draws_nametags()
#else
#define SCENARIO_ACTIVE() 0
#define SCENARIO_PREVIEW() 0
#define SCENARIO_NAMETAGS() 0
#endif

#define DEFAULT_SERVER_ADDRESS "127.0.0.1"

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
};

void client_load_map(Client*);
void client_unload_map(Client*);
void client_tick(Client*, float, float);
void client_tick_net(Client*);
void resize_viewport(GLFWwindow*, int, int);
static void client_sync_window_size(Client*);
void scroll_callback(GLFWwindow*, double, double);
static void cursor_pos_callback(GLFWwindow*, double, double);
static void mouse_button_callback(GLFWwindow*, int, int, int);
static void key_callback(GLFWwindow*, int, int, int, int);
static void window_focus_callback(GLFWwindow*, int);
static void char_callback(GLFWwindow*, unsigned int);

typedef struct {
    int used;
    char id[64];
    char cache_key[96];
    unsigned generation;
    uint32_t transform_gen;
    int cast_shadow;
    GltfInstance *inst;
} SdkMountedWorldMesh;

static SdkMountedWorldMesh g_sdk_world_meshes[KN_SDK_MAX_WORLD_MESHES];
static unsigned g_sdk_world_mesh_gen = 0;
static unsigned g_sdk_world_mesh_transform_gen = 0;
static int g_sdk_world_probe_pending = 0;

static void sdk_world_mesh_unmount(Client *client, SdkMountedWorldMesh *e) {
    if (!e || !e->used) return;
    if (e->inst) {
        if (client && client->scene) scene_remove_gltf(client->scene, e->inst);
        gltf_instance_fini(e->inst);
    }
    if (e->cache_key[0]) gltf_model_evict(e->cache_key);
    memset(e, 0, sizeof(*e));
}

static void sdk_world_meshes_sync(Client *client) {
    if (!client || !client->scene) return;
    const unsigned gen = kn_sdk_world_mesh_generation();
    if (gen != g_sdk_world_mesh_gen) {
        g_sdk_world_mesh_gen = gen;
        const int count = kn_sdk_world_mesh_count();

        // Remove entries that were deleted or replaced with a newer generation.
        for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
            SdkMountedWorldMesh *m = &g_sdk_world_meshes[i];
            if (!m->used) continue;
            int keep = 0;
            for (int j = 0; j < count; j++) {
                KnSdkWorldMeshInfo info;
                if (kn_sdk_world_mesh_at(j, &info, NULL, NULL) &&
                    !strcmp(info.id, m->id) && info.generation == m->generation) {
                    keep = 1;
                    break;
                }
            }
            if (!keep) sdk_world_mesh_unmount(client, m);
        }

        // Mount any new or updated world meshes into client->scene.
        for (int j = 0; j < count; j++) {
            KnSdkWorldMeshInfo info;
            const uint8_t *bytes = NULL;
            size_t len = 0;
            if (!kn_sdk_world_mesh_at(j, &info, &bytes, &len) || !bytes || len == 0) continue;

            int already = 0;
            int free_slot = -1;
            for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
                if (g_sdk_world_meshes[i].used) {
                    if (!strcmp(g_sdk_world_meshes[i].id, info.id) &&
                        g_sdk_world_meshes[i].generation == info.generation) {
                        already = 1;
                        break;
                    }
                } else if (free_slot < 0) {
                    free_slot = i;
                }
            }
            if (already || free_slot < 0) continue;

            char cache_key[96];
            snprintf(cache_key, sizeof(cache_key), "sdk_wm_%s_%u", info.id, info.generation);
            GltfModel *gm = gltf_model_load_memory(cache_key, bytes, len);
            if (!gm) continue;
            GltfInstance *inst = gltf_instance_create(gm, 1.0f);
            if (!inst) {
                gltf_model_evict(cache_key);
                continue;
            }
            inst->root.position = (vec3) {info.px, info.py, info.pz};
            inst->root.rotation = (vec3) {info.rx, info.ry, info.rz};
            inst->root.scale = (vec3) {info.sx, info.sy, info.sz};
            for (size_t k = 0; k < inst->mesh_count; k++) {
                if (inst->meshes[k]) inst->meshes[k]->no_shadow_receive = !info.receive_shadow;
            }
            scene_add_gltf(client->scene, inst);

            SdkMountedWorldMesh *dst = &g_sdk_world_meshes[free_slot];
            dst->used = 1;
            snprintf(dst->id, sizeof(dst->id), "%s", info.id);
            snprintf(dst->cache_key, sizeof(dst->cache_key), "%s", cache_key);
            dst->generation = info.generation;
            dst->transform_gen = info.transform_gen;
            dst->cast_shadow = info.cast_shadow;
            dst->inst = inst;
            g_sdk_world_probe_pending = 1;
        }
        if (count == 0) {
            g_sdk_world_probe_pending = 0;
            env_map_clear_probe();
        }
        shadow_mark_dirty();
    }

    const unsigned tgen = kn_sdk_world_mesh_transform_generation();
    if (tgen != g_sdk_world_mesh_transform_gen) {
        g_sdk_world_mesh_transform_gen = tgen;
        const int count = kn_sdk_world_mesh_count();
        int any_shadow_dirty = 0;
        for (int j = 0; j < count; j++) {
            KnSdkWorldMeshInfo info;
            if (!kn_sdk_world_mesh_at(j, &info, NULL, NULL)) continue;
            for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
                SdkMountedWorldMesh *m = &g_sdk_world_meshes[i];
                if (!m->used || !m->inst) continue;
                if (!strcmp(m->id, info.id) && m->generation == info.generation &&
                    m->transform_gen != info.transform_gen) {
                    m->inst->root.position = (vec3) {info.px, info.py, info.pz};
                    m->inst->root.rotation = (vec3) {info.rx, info.ry, info.rz};
                    m->inst->root.scale = (vec3) {info.sx, info.sy, info.sz};
                    m->transform_gen = info.transform_gen;
                    if (m->cast_shadow) any_shadow_dirty = 1;
                    break;
                }
            }
        }
        if (any_shadow_dirty) shadow_mark_dirty();
    }

    const double now_s = gltf_clock();
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        SdkMountedWorldMesh *m = &g_sdk_world_meshes[i];
        if (!m->used || !m->inst) continue;
        gltf_instance_update(m->inst, now_s);
        if (m->cast_shadow) {
            for (size_t k = 0; k < m->inst->mesh_count; k++) {
                if (m->inst->meshes[k]) shadow_dynamic_caster(m->inst->meshes[k]);
            }
        }
    }
}

static void sdk_world_probe_capture_if_pending(const Client *client) {
    if (!g_sdk_world_probe_pending || !client || !client->scene) return;
    g_sdk_world_probe_pending = 0;

    int have_bounds = 0;
    float min_x = 0.0f, min_y = 0.0f, min_z = 0.0f;
    float max_x = 0.0f, max_y = 0.0f, max_z = 0.0f;
    for (int i = 0; i < KN_SDK_MAX_WORLD_MESHES; i++) {
        const SdkMountedWorldMesh *wm = &g_sdk_world_meshes[i];
        if (!wm->used || !wm->inst) continue;
        for (size_t k = 0; k < wm->inst->mesh_count; k++) {
            Mesh *mesh = wm->inst->meshes[k];
            if (!mesh || !mesh->geometry || mesh->geometry->bound_radius <= 0.0f) continue;
            mesh_update_transform_matrix(mesh);
            const float *mat = mesh->transform_matrix;
            const float *c = mesh->geometry->bound_center;
            const float cx = mat[0] * c[0] + mat[1] * c[1] + mat[2] * c[2] + mat[3];
            const float cy = mat[4] * c[0] + mat[5] * c[1] + mat[6] * c[2] + mat[7];
            const float cz = mat[8] * c[0] + mat[9] * c[1] + mat[10] * c[2] + mat[11];
            float max_s2 = 0.0f;
            for (int col = 0; col < 3; col++) {
                const float s2 = mat[col] * mat[col] + mat[4 + col] * mat[4 + col] + mat[8 + col] * mat[8 + col];
                if (s2 > max_s2) max_s2 = s2;
            }
            const float r = mesh->geometry->bound_radius * sqrtf(max_s2);
            const float bx0 = cx - r, bx1 = cx + r;
            const float by0 = cy - r, by1 = cy + r;
            const float bz0 = cz - r, bz1 = cz + r;
            if (!have_bounds) {
                min_x = bx0; max_x = bx1;
                min_y = by0; max_y = by1;
                min_z = bz0; max_z = bz1;
                have_bounds = 1;
            } else {
                if (bx0 < min_x) min_x = bx0;
                if (bx1 > max_x) max_x = bx1;
                if (by0 < min_y) min_y = by0;
                if (by1 > max_y) max_y = by1;
                if (bz0 < min_z) min_z = bz0;
                if (bz1 > max_z) max_z = bz1;
            }
        }
    }

    // Default to Roulette pit interior center for large casino world meshes, else bounding box center.
    vec3 probe_pos = {0.55f, 9.2f, -0.1f};
    if (have_bounds) {
        const float span_x = max_x - min_x;
        const float span_z = max_z - min_z;
        const int contains_pit = probe_pos.x >= min_x && probe_pos.x <= max_x &&
                                 probe_pos.y >= min_y && probe_pos.y <= max_y &&
                                 probe_pos.z >= min_z && probe_pos.z <= max_z;
        if (!(contains_pit && (span_x > 40.0f || span_z > 40.0f))) {
            probe_pos = (vec3) {0.5f * (min_x + max_x), 0.5f * (min_y + max_y), 0.5f * (min_z + max_z)};
        }
    }
    env_map_capture_probe(client->scene, probe_pos);
}

static vec4 json_color_or(const cJSON *json, const vec4 fallback) {
    if (cJSON_IsNumber(json)) return hex_to_vec((int) cJSON_GetNumberValue(json));

    if (cJSON_IsString(json)) {
        vec4 parsed = fallback;
        if (!parse_hex_color(cJSON_GetStringValue(json), &parsed)) return parsed;
    }

    return fallback;
}

// JS `(value ?? fallback)` used as a number (sceneInit's `(map.lightI ?? 1.3) * PI`): undefined / null give the
// fallback, a number itself, a string Number(string) ("" 0, not numeric NaN), true 1, false 0, anything else NaN.
static float json_js_number_or(const cJSON *json, const float fallback) {
    if (!json || cJSON_IsNull(json)) return fallback;
    if (cJSON_IsNumber(json)) return (float) cJSON_GetNumberValue(json);
    if (cJSON_IsBool(json)) return cJSON_IsTrue(json) ? 1.0f : 0.0f;
    if (cJSON_IsString(json)) {
        const char *text = cJSON_GetStringValue(json);
        while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') text++;
        if (!*text) return 0.0f;
        char *end = NULL;
        const float value = strtof(text, &end);
        while (end && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) end++;
        return end && end != text && !*end ? value : NAN;
    }
    return NAN;
}

// json_js_number_or for a light's intensity or angle: NaN (a non-numeric string) is 0, no NaN light
static float json_js_finite_or(const cJSON *json, const float fallback) {
    const float value = json_js_number_or(json, fallback);
    return isfinite(value) ? value : 0.0f;
}

static int json_truthy(const cJSON *json) {
    if (!json || cJSON_IsNull(json) || cJSON_IsFalse(json)) return 0;
    if (cJSON_IsNumber(json)) return cJSON_GetNumberValue(json) != 0;
    if (cJSON_IsString(json)) return cJSON_GetStringValue(json)[0] != 0;
    return 1;
}

// Krunker v10.0.3 render sceneInit(map, mode) (deob-10.0.3.js:234561-234634, the same rules as
// v3.1.1 / v7.1.4 initScene); the mode's ambCol / lightCol / fogC / fogD / skyCol win over the map's
// (Stalker), and skyCol also drops the sky dome:
//   if (mode.ambCol != null || map.ambient) AmbientLight(ambCol ?? map.ambient, (map.ambientI ?? 1) * PI)
//   if (mode.lightCol != null || map.light) DirectionalLight(lightCol ?? map.light, (map.lightI ?? 1.3) * PI),
//       position = (map.lightD ?? 500) * (cos v, sin v sin u, sin v cos u) (500: deob:21136),
//       u = PI * (sunAngY ?? 54) / -180, v = PI * (sunAngX ?? 90) / -180; shadow mapSize
//       highResShad ? 4096 : shadowR || 1024, camera.far shadowD || 1200 (deob:21134-21135), bias
//       -0.0004, normalBias shadowNB (shadow.c)
//   scene.fog = new THREE.Fog(fogC ?? map.fog, 1, fogD ?? map.fogD)  (smoothstep(1, far, view depth))
//   renderer.setClearColor(skyCol ?? map.sky)
// The x PI is Ruleset.light_unit_factor (basic.c). A missing light/ambient means no such light at all
// (intensity 0), not a default; the ENVIRONMENT_ZONE defaults are MapManager.addEnvironmentZone's
// (shared/src/map.c), and leaving a zone keeps its lights where the map has none (map_environment.c).
static void client_apply_map_lighting(const Map *map, const GameMode *mode) {
    if (!map || !map->raw_data) return;

    const cJSON *raw = map->raw_data;
    const vec4 black = {0.0f, 0.0f, 0.0f, 1.0f};
    const vec4 white = {1.0f, 1.0f, 1.0f, 1.0f};

    const cJSON *ambient = cJSON_GetObjectItem(raw, "ambient");
    const cJSON *light = cJSON_GetObjectItem(raw, "light");
    const cJSON *fog_far = cJSON_GetObjectItem(raw, "fogD");

    g_render_lighting.ambient_color = json_truthy(ambient) ? json_color_or(ambient, black) : black;
    g_render_lighting.ambient_intensity = json_truthy(ambient) ? json_js_finite_or(cJSON_GetObjectItem(raw, "ambientI"), 1.0f) : 0.0f;
    g_render_lighting.light_color = json_truthy(light) ? json_color_or(light, black) : black;
    g_render_lighting.light_intensity = json_truthy(light) ? json_js_finite_or(cJSON_GetObjectItem(raw, "lightI"), 1.3f) : 0.0f;

    // setClearColor(undefined) keeps the previous colour.
    g_render_lighting.sky_color = json_color_or(cJSON_GetObjectItem(raw, "sky"), g_render_lighting.sky_color);
    // new THREE.Color(undefined) is white.
    g_render_lighting.fog_color = json_color_or(cJSON_GetObjectItem(raw, "fog"), white);
    g_render_lighting.fog_near = 1.0f;
    // Fog.far = map.fogD as given (a numeric string works as a number; undefined uploads NaN, null 0)
    const float fog_far_value = json_js_number_or(fog_far, NAN);
    g_render_lighting.fog_far = isfinite(fog_far_value) ? fog_far_value : 0.0f;
    // settings "lighting" (restart): 0 = Low swaps map materials for MeshBasicMaterial (unlit,
    // still fogged); 1 = Normal (Lambert, default); 2 = High (Phong: Blinn-Phong specular, map
    // point / spot lights); 3 = Physical (GGX, rect-area lights too). basic.frag krunker_direct
    // (lighting_mode 2 / 3) and basic.c basic_upload_lights draw 2 and 3.
    g_render_lighting.enabled = client_render_settings()->lighting != 0;
    // Without fogD the fog's far is undefined: smoothstep(1, NaN, depth) is 0 on the GPUs v10 runs on (WGSL / GLSL
    // clamp of NaN), so no fog; a far at or under the near (1) fogs nothing past the near either.
    g_render_lighting.fog_enabled = isfinite(fog_far_value) && g_render_lighting.fog_far > g_render_lighting.fog_near;

    const float sun_y = json_js_finite_or(cJSON_GetObjectItem(raw, "sunAngY"), 54.0f);
    const float sun_x = json_js_finite_or(cJSON_GetObjectItem(raw, "sunAngX"), 90.0f);
    const float u = (float) M_PI * (sun_y / -180.0f);
    const float v = (float) M_PI * (sun_x / -180.0f);

    // Direction towards the light (position - target at the origin), normalised.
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

    // mode overrides (q.ambCol != null ? q.ambCol : p.ambient, ...)
    const GameModeConfig *mode_config = mode ? &mode->config : NULL;
    if (mode_config && mode_config->has_amb_col) {
        g_render_lighting.ambient_color = hex_to_vec(mode_config->amb_col);
        if (!json_truthy(ambient)) g_render_lighting.ambient_intensity = json_js_finite_or(cJSON_GetObjectItem(raw, "ambientI"), 1.0f);
    }
    if (mode_config && mode_config->has_light_col) {
        g_render_lighting.light_color = hex_to_vec(mode_config->light_col);
        if (!json_truthy(light)) g_render_lighting.light_intensity = json_js_finite_or(cJSON_GetObjectItem(raw, "lightI"), 1.3f);
    }
    if (mode_config && mode_config->has_fog_col) g_render_lighting.fog_color = hex_to_vec(mode_config->fog_col);
    if (mode_config && mode_config->has_fog_dist) {
        g_render_lighting.fog_far = mode_config->fog_dist;
        g_render_lighting.fog_enabled = g_render_lighting.fog_far > g_render_lighting.fog_near;
    }
    const int mode_sky = mode_config && mode_config->has_sky_col;
    if (mode_sky) g_render_lighting.sky_color = hex_to_vec(mode_config->sky_col);

    glClearColor(g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z, 1.0f);
    sky_load(mode_sky ? NULL : raw); // renderer.init: no sky dome when the mode sets skyCol
    sky_physical_set_map(map); // rtSky: the sun the map draws itself, after the light direction above (sky_physical.c)
    map_environment_map_loaded(map, mode); // toneMapping / exposure, physical lights, ocean, zone -1, getEnvMap (map_environment.c)
}

// CONTROLS.skipScroll (index.js b9): an input frame that carried a wheel step swallows the
// first wheel event before the next input frame (which clears it again).
static int g_skip_scroll;

// The unrounded look the input frames are built from (client_tick, CONTROLS xDr/yDr).
static vec2 g_look;
static vec2 g_look_sent;      // WP-C: g_look as the last sampled input frame took it (me->direction after it)
static int g_look_unsampled;  // WP-C: this frame sampled no input frame (netRate), the camera shows g_look
static int g_look_valid;
static vec2 g_look_shown;     // the look an unsampled frame put on me->direction (player_look_follows_camera)
static int g_look_shown_valid;

// Our spawn: the look restarts from the spawn's (me->direction from SPAWN) instead of the last life's,
// whatever the resync test in the input stage would make of it (v7.1.4 / v10 "start" ->
// CONTROLS.reset(true): xDr = yDr = 0, pchObjc / object rotation 0, then io_addPlayers sets them
// from the spawned player's xDire / yDire).
static void client_look_reset(void) {
    g_look_valid = 0;
    g_look_shown_valid = 0;
    g_look_unsampled = 0;
}

static void print_usage_to(FILE *out, const char *program) {
    // Every flag a parser takes (parse_startup_args here, client_resolve_flavor, headless_parse_args,
    // backend_parse_args, app_mode_parse_args) is listed: server/tests/strike_flavor_e2e.py checks it.
    fprintf(out, "Usage: %s [--offline|--sandbox] [--map <name>] [--headless] [--windowed|--fullscreen|--borderless]\n"
                 "          [--flavor base|strike] [--game|--hub|--viewer [query]] [--brain <url>] [--connect <host[:port]>]\n"
                 "          [--mode online|offline] [--finder <url>] [--debug[=N]] [map.json]\n"
                 "  --offline       play on the in-process sandbox server (no network); a random rotation map\n"
                 "                  unless --map / map.json (console `offline`, web ?offline=1)\n"
                 "  --sandbox       --offline on the sandbox map, v7's blank Test map (console `sandbox`, web ?sandbox)\n"
                 "  --map <name>    start on a catalogue map: key, name or path under assets/maps (web ?map=)\n"
                 "  map.json        start on this map file (offline: the sandbox server plays it)\n"
                 "  --demo <file>[:ct]  play a K.P.D demo file (.kndemo; ct: the call token whose suspect it follows)\n"
                 "  --demo-link <tok>[:ct]  open a K.P.D demo's case on the brain (web ?demo=<tok>&sus=<ct>)\n"
                 "  --krunker [id]  join an official krunker.io game (that game id, else any) over Krunker's own\n"
                 "                  protocol (web ?krunker=<id|1>; client/include/krunker_net.h)\n"
                 "  --flavor base|strike  the product flavor: base = Krunker Box Office, strike = Krunker Strike\n"
                 "                  (its brand and FRVR's Strike rules); also --flavor=<key>. Default: the env\n"
                 "                  KN_FLAVOR=base|strike, else the build's flavor (-DKRUNKNATIVE_FLAVOR)\n"
                 "  --headless      no window on any display: GLFW's null platform and an EGL pbuffer (also\n"
                 "                  KRUNKNATIVE_HEADLESS=1; KRUNKNATIVE_EGL_DEVICE=nvidia|mesa|<n> picks the GPU)\n"
                 "  --windowed | --fullscreen | --borderless   the window mode for this run (the stored Settings >\n"
                 "                  Display window mode is not changed)\n"
                 "  --game | --hub | --social | --viewer [query]   start on that page: the game (default), the\n"
                 "                  social hub (--social is the same page) or the model viewer, with an optional\n"
                 "                  page query (the page's ?query)\n"
                 "  --brain <url>   the account / matchmaking service (default https://coordinator.krunk.io)\n"
                 "  --connect <host[:port]>   join that dedicated server directly (no matchmaking)\n"
                 "  --mode online|offline     account mode (Settings > Game > Gameplay > Account Mode): offline = no account\n"
                 "                  service at all, every skin owned, nothing saved\n"
                 "  --finder <url>  the community server list (default https://matchmaker.krunk.io/servers; off = none)\n"
                 KN_DEBUG_USAGE
                 "       %s --editor [query] [editor flags] [map.json ...]   (map editor, one project per map)\n"
                 "       %s --render-scenario <scenario.json> <out.png>   (tools/uidiff; HTML_ENGINE=ON builds)\n"
                 "       %s --rt-selftest <map.json>   (ray tracer: CPU BVH vs brute force on that map, headless)\n"
                 "       %s --help | -h | --version | --voice-info   (--voice-info: the linked Opus version)\n",
            program, program, program, program, program);
    editor_usage(out); // client/src/editor/editor_bus_link.c
}

static void print_usage(const char *program) {
    print_usage_to(stderr, program);
}

#ifdef __EMSCRIPTEN__

// Query parameters replace command line arguments on the web:
//   ?offline=1     run the in-process local server (same as --offline): a random rotation
//                  map unless ?map
//   ?sandbox       offline on v7.1.4's sandbox map (--sandbox; ?test too, as in v7's index.js)
//   ?map=<name>    start on that map (--map: local_game_map_lookup, else assets/maps/<name>.json)
// While offline the address bar keeps ?offline=1&map=<key> / ?sandbox up to date
// (servers_ui.c), so a reload (F5) lands on the same map.
//   social.html, editor.html, viewer.html boot in that page's app mode (app_mode.c)
//   ?ws=<url>      WebSocket server URL (see net_web.c)
//   ?debug=<0-2>   the debug output level (--debug=N / KRUNKNATIVE_DEBUG natively, klog.h); bare ?debug = 1
static int web_query_flag(const char *name) {
    return EM_ASM_INT({
        var value = null;
        try { value = new URLSearchParams(location.search).get(UTF8ToString($0)); } catch (e) {}
        return value !== null && value !== '0' && value !== 'false' ? 1 : 0;
    }, name);
}

// Returned string is malloc'd and owned by the caller; NULL when absent.
static char *web_query_string(const char *name) {
    return (char *) EM_ASM_PTR({
        var value = null;
        try { value = new URLSearchParams(location.search).get(UTF8ToString($0)); } catch (e) {}
        return value ? stringToNewUTF8(value) : 0;
    }, name);
}

// The product flavor of this page (flavor.h): the Krunker Strike app is its own page, /strike/
// (platform/web/pwa.py), installed as its own home-screen app, so it starts as Krunker Strike with
// no flag: its <meta name="kn-flavor" content="strike">, else a page under a strike/ directory.
// None of these: the build's default (Krunker Box Office). Runs first in main(), before
// client_resolve_flavor (KN_FLAVOR / --flavor, which a page never has).
static void web_resolve_flavor(void) {
    char *f = (char *) EM_ASM_PTR({
        var f = "";
        try {
            var tag = document.querySelector('meta[name="kn-flavor"]');
            if (tag) f = String(tag.getAttribute("content") || "");
            else if (/[/]strike([/]|[/]index[.]html)?$/.test(location.pathname)) f = "strike";
        } catch (e) {}
        return stringToNewUTF8(f);
    });
    if (f && f[0]) flavor_set_key(f);
    free(f);
}

// The GL framebuffer follows the CSS size of the #canvas element as the stylesheet lays
// it out (ui/css/krunknative.css: fixed, 100% x 100%). The HiDPI GLFW canvas pins inline
// style.width/height to the last window size, so those are dropped while measuring;
// otherwise the canvas would keep its first size forever (glfwSetWindowSize sets them
// again right after).
static void web_canvas_size(int *width, int *height) {
    double css_width = 0.0;
    double css_height = 0.0;

    EM_ASM({
        var c = (typeof Module !== 'undefined' && Module.canvas) || document.getElementById('canvas');
        if (!c) return;
        var w = c.style.width;
        var h = c.style.height;
        c.style.width = "";
        c.style.height = "";
        var r = c.getBoundingClientRect();
        c.style.width = w;
        c.style.height = h;
        HEAPF64[$0 >> 3] = r.width;
        HEAPF64[$1 >> 3] = r.height;
    }, &css_width, &css_height);

    *width = css_width >= 1.0 ? (int) css_width : 1280;
    *height = css_height >= 1.0 ? (int) css_height : 720;
}

// Browser resizes are only noted here and applied by the next frame (web_sync_canvas_size): the
// callback is registered right after the window exists, and startup yields to the browser at every
// asset fetch (ASYNCIFY), so a resize while the page, the settings or the map load must not be lost
// (it was, with the callback registered after startup) nor resize the canvas in the middle of a
// startup step. 1 at start: the first frame measures the canvas.
static int g_web_resize_pending = 1;

static bool web_on_resize(const int event_type, const EmscriptenUiEvent *event, void *user_data) {
    (void) event_type;
    (void) event;
    (void) user_data;
    g_web_resize_pending = 1;
    return true;
}

static void web_sync_canvas_size(Client *client) {
    if (!g_web_resize_pending) return;
    g_web_resize_pending = 0;

    int width, height;
    web_canvas_size(&width, &height);
    glfwSetWindowSize(client->window, width, height); // emscripten GLFW resizes the canvas and fires resize_viewport()
}

// aimFreezeFix (v10.js:221778, "Possible fix for jittery/freezing aiming"): while shoot is held, v10's
// loop alternates a requestAnimationFrame frame with a setTimeout one paced to 16 ms
// (requestAnimFrameF); otherwise every frame is rAF. Browser frame scheduling only: natively the
// client paces its own frames (vsync / updateRate), there is nothing to alternate.
static void web_main_loop(void *user_data) {
    static int raf = 1, timing = EM_TIMING_RAF;
    client_frame(user_data);
    const int fix = ui_controls_settings()->aim_freeze_fix && ui_controls_down(UI_CONTROL_SHOOT);
    raf = fix ? !raf : 1;
    const int want = raf ? EM_TIMING_RAF : EM_TIMING_SETTIMEOUT;
    if (want != timing || want == EM_TIMING_SETTIMEOUT) {
        emscripten_set_main_loop_timing(want, want == EM_TIMING_RAF ? 1 : 16);
        timing = want;
    }
}

// Mouse look on the web, as v3.1.1 CONTROLS reads it: the canvas mousemove handler sums
// movementX/Y while the canvas holds the pointer lock (a4/a5 in a8) and updateMouseInp
// consumes the sums once per frame. Emscripten's GLFW cursor is no substitute: under the
// lock it is the running sum of movementX, but the first move after the lock goes
// (Escape, alt-tab) snaps it back to the absolute page position, and the game applied
// that jump as one huge look delta before the menu came up. Returns the movement since
// the last call (0 while unlocked).
//
// v10 (CONTROLS, v10.js:202299..202402) on top: with rawMouse the sums come from pointerrawupdate's
// coalesced events instead of mousemove (when the browser has them), and with mouseFlick an event's
// axis delta at or beyond flickClamp is replaced by that axis' last accepted delta (Module.knMouse,
// client_mouse_settings_changed).
EM_JS(void, web_take_look, (double *dx, double *dy), {
    var look = Module.knLook;
    if (!look) {
        look = Module.knLook = {x: 0, y: 0, lx: 0, ly: 0};
        var canvas = (typeof Module !== 'undefined' && Module.canvas) || document.getElementById('canvas');
        var rawOk = canvas && canvas.onpointerrawupdate !== undefined && PointerEvent.prototype.getCoalescedEvents != null;
        var add = function (e) {
            var m = Module.knMouse || {flick: 0, clamp: 200, raw: 0};
            var x = e.movementX || 0, y = e.movementY || 0;
            if (!m.flick || (x < m.clamp && x > -m.clamp)) look.lx = x;
            look.x += look.lx || 0;
            if (!m.flick || (y < m.clamp && y > -m.clamp)) look.ly = y;
            look.y += look.ly || 0;
        };
        if (canvas) canvas.addEventListener('mousemove', function (e) {
            var lockEl = document.pointerLockElement || document.webkitPointerLockElement;
            if (lockEl !== canvas || (rawOk && Module.knMouse && Module.knMouse.raw)) return;
            add(e);
        });
        if (canvas && rawOk) canvas.addEventListener('pointerrawupdate', function (e) {
            var lockEl = document.pointerLockElement || document.webkitPointerLockElement;
            if (lockEl !== canvas || !(Module.knMouse && Module.knMouse.raw)) return;
            var list = e.getCoalescedEvents();
            for (var i = 0; i < list.length; i++) if (list[i].isTrusted) add(list[i]);
        });
    }
    HEAPF64[dx >> 3] = look.x;
    HEAPF64[dy >> 3] = look.y;
    look.x = look.y = 0;
});

// Web look probe for the pointer-lock e2e (tools/kref/pointer-lock-e2e.js), like net_wt.c's
// kn_wt_stats: the camera look, the lock state, and the mouse movement the game threw away while
// it was showing with the pointer locked (the "mouse freeze": the cursor is captured, the menu is
// closed, the mouse turns nothing). Updated once a frame by web_look_note.
static struct {
    double moved, applied, frozen; // pixels of movement: taken from the canvas / turned the camera / dropped in game
    int frozen_frames;
} g_web_look;

static void web_look_note(const Client *client, const double dx, const double dy, const int allowed) {
    const double px = fabs(dx) + fabs(dy);
    g_web_look.moved += px;
    if (allowed) g_web_look.applied += px;
    else if (px > 0.0 && client->in_game && client->me && client->me->active && !html_ui_is_menu_open() &&
             EM_ASM_INT({ return (document.pointerLockElement || document.webkitPointerLockElement) ? 1 : 0; })) {
        g_web_look.frozen += px;
        g_web_look.frozen_frames++;
    }
}

EMSCRIPTEN_KEEPALIVE const char *kn_look_probe(void) {
    static char out[256];
    snprintf(out, sizeof(out), "{\"yaw\":%.4f,\"pitch\":%.4f,\"moved\":%.0f,\"applied\":%.0f,\"frozen\":%.0f,\"frozenFrames\":%d}",
             (double) g_look.y, (double) g_look.x, g_web_look.moved, g_web_look.applied, g_web_look.frozen, g_web_look.frozen_frames);
    return out;
}

#endif

// --rt-selftest <map.json>: once the offline map is loaded and drawn, rt_selftest() runs on the world
// scene and the client exits with its code (rt.h)
static const char *g_rt_selftest_path;
static int g_rt_selftest_code;
static int g_rt_selftest_frames;

#ifndef __EMSCRIPTEN__
// Ctrl+C / SIGTERM / SIGHUP (native): the handler only records the signal; the main loop sees it
// and leaves through the normal shutdown below it (window state, net thread, audio, GL, Discord),
// so the process exits 0 with the same output as closing the window. Settings are already on
// disk (every change is saved when it is made). A second signal before that finishes ends the
// process at once (_exit, async-signal-safe), for a shutdown that hangs.
static volatile sig_atomic_t g_quit_signal;

static void quit_signal_handler(const int signo) {
    if (g_quit_signal) _exit(128 + signo);
    g_quit_signal = signo;
}

static void install_quit_signals(void) {
#ifdef _WIN32
    signal(SIGINT, quit_signal_handler);
    signal(SIGTERM, quit_signal_handler);
#else
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = quit_signal_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART; // other threads' blocking calls carry on
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
#endif
}

static const char *quit_signal_name(const int signo) {
    switch (signo) {
        case SIGINT: return "SIGINT";
        case SIGTERM: return "SIGTERM";
#ifndef _WIN32
        case SIGHUP: return "SIGHUP";
#endif
        default: return "signal";
    }
}
#endif

static int file_exists(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file) fclose(file);
    return file != NULL;
}

// --krunker [gameId] / ?krunker=<gameId|1>: start in an official krunker.io game (krunker_net.h)
static int g_krunker_start;
static const char *g_krunker_game;
// --demo <file>[:<call token>]: play a K.P.D demo file (demo_play.h), no server; --demo-link <tok>[:<ct>] /
// ?demo=<tok>&sus=<ct>: the case popup of a demo on the brain (openDemoLink, hud_replay.h)
static char g_demo_file[512], g_demo_ct[48], g_demo_link[48], g_demo_link_ct[48];
// the page's ?profile=<name>&autoGift=<n>&mn=<asset> and ?leaderboards=<category> (deob-10.0.7.js:230147-230153,
// 230168): openPlayerProfile / openLeaderboards once the page is up (web)
static char g_link_profile[64], g_link_asset[128], g_link_leaderboards[32];
static int g_link_auto_gift;

static void split_demo_arg(const char *arg, char *head, const size_t head_size, char *tail, const size_t tail_size) {
    const char *colon = strrchr(arg, ':');
    if (colon && colon[1] && !strchr(colon, '/')) {
        snprintf(head, head_size, "%.*s", (int) (colon - arg), arg);
        snprintf(tail, tail_size, "%s", colon + 1);
    } else {
        snprintf(head, head_size, "%s", arg);
        tail[0] = 0;
    }
}

static int parse_startup_args(int argc, char **argv, int *offline, int *sandbox, const char **map_name, const char **map_path, const char **scenario, const char **scenario_out) {
    *offline = 0;
    *sandbox = 0;
    *map_name = NULL;
    *map_path = NULL;
    *scenario = NULL;
    *scenario_out = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            print_usage_to(stdout, argv[0]);
            exit(0);
        }
        if (!strcmp(argv[i], "--offline")) {
            *offline = 1;
        } else if (!strcmp(argv[i], "--sandbox")) {
            *offline = *sandbox = 1;
        } else if (!strcmp(argv[i], "--map") && i + 1 < argc) {
            *map_name = argv[++i];
        } else if (!strcmp(argv[i], "--krunker")) {
            g_krunker_start = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-' && !strstr(argv[i + 1], ".json")) g_krunker_game = argv[++i];
        } else if (!strcmp(argv[i], "--windowed") || !strcmp(argv[i], "--fullscreen") || !strcmp(argv[i], "--borderless")) {
            // window mode for this session (render_settings.h); overrides the stored windowMode
            client_render_force_window_mode(argv[i][2] == 'w' ? RS_WINDOWED : argv[i][2] == 'f' ? RS_FULLSCREEN : RS_BORDERLESS);
        } else if (!strcmp(argv[i], "--render-scenario") && i + 2 < argc) {
            *scenario = argv[++i];
            *scenario_out = argv[++i];
        } else if (!strcmp(argv[i], "--demo") && i + 1 < argc) {
            split_demo_arg(argv[++i], g_demo_file, sizeof(g_demo_file), g_demo_ct, sizeof(g_demo_ct));
        } else if (!strcmp(argv[i], "--demo-link") && i + 1 < argc) {
            split_demo_arg(argv[++i], g_demo_link, sizeof(g_demo_link), g_demo_link_ct, sizeof(g_demo_link_ct));
        } else if (!strcmp(argv[i], "--rt-selftest") && i + 1 < argc) {
            g_rt_selftest_path = argv[++i]; // an offline game on that map, then rt_selftest() (client_frame)
            *map_path = g_rt_selftest_path;
            *offline = 1;
        } else if (argv[i][0] == '-') {
            print_usage(argv[0]);
            return 0;
        } else if (!*map_path) {
            *map_path = argv[i];
        } else {
            print_usage(argv[0]);
            return 0;
        }
    }

    return 1;
}

// The window's class (X11 WM_CLASS, Wayland app_id). Not its title: a taskbar looks a window up in the
// installed .desktop entries by its class, a GIO search for "Krunker Box Office" finds the user's own
// Brave shortcut of that name, and its Icon= is shown instead of the window's _NET_WM_ICON.
#ifndef __EMSCRIPTEN__
static const char *window_wm_class(void) {
    return flavor_get() == FLAVOR_STRIKE ? "krunknative-strike" : "krunknative";
}
#endif

// The product flavor (flavor.h): --flavor base|strike wins, then KN_FLAVOR, then the compile-time
// default (base, or Strike for a -DKRUNKNATIVE_FLAVOR=strike build). The flavor brands the client and,
// for Strike, swaps in FRVR's rules (ruleset_current(), strike_rules.h) before any game is configured.
// Sets the flavor from KN_FLAVOR / --flavor and REMOVES --flavor[=key] (and a separate key
// argument) from argv so the ordinary argument parser below never sees it and treats it as unknown.
static void client_resolve_flavor(int *argc, char **argv) {
    const char *env = getenv("KN_FLAVOR");
    if (env && env[0]) flavor_set_key(env);
#ifdef __EMSCRIPTEN__
    // The web build's Krunker Strike page is strike/index.html (ui/strike/, strike_ui.h); ?flavor=
    // also picks it. The page decides: its document is the UI the browser shows.
    char *web_flavor = (char *) EM_ASM_PTR({
        var f = "";
        try {
            var q = /[?&]flavor=([a-z]+)/.exec(location.search);
            if (q) f = q[1];
            // no backslash in EM_ASM text (a regex's \/ reaches the JS as //, a comment)
            else if (location.pathname.indexOf("/strike/") >= 0 || location.pathname.slice(-7) === "/strike") f = "strike";
        } catch (e) {}
        return stringToNewUTF8(f);
    });
    if (web_flavor && web_flavor[0]) flavor_set_key(web_flavor);
    free(web_flavor);
#endif
    int out = 1;
    for (int i = 1; i < *argc; i++) {
        if (!strncmp(argv[i], "--flavor=", 9)) {
            flavor_set_key(argv[i] + 9);
        } else if (!strcmp(argv[i], "--flavor")) {
            if (i + 1 < *argc) flavor_set_key(argv[++i]); // consume the key too
        } else {
            // --debug, --debug=N, -d N: the debug output level (klog.h), not an argument of the game
            const int dbg = kn_debug_parse_arg(argv[i], i + 1 < *argc ? argv[i + 1] : NULL);
            if (dbg < 0) exit(2);
            if (dbg) i += dbg - 1;
            else argv[out++] = argv[i];
        }
    }
    if (out < *argc) argv[out] = NULL;
    *argc = out;
}

static NetPacket *g_net_drain_buf = NULL;
static size_t g_net_drain_cap = 0;

static void client_net_queue_fini(Client *client) {
    pthread_mutex_lock(&client->net_lock);
    free(client->net_packets);
    client->net_packets = NULL;
    client->net_packet_count = 0;
    client->net_packets_cap = 0;
    pthread_mutex_unlock(&client->net_lock);
    free(g_net_drain_buf);
    g_net_drain_buf = NULL;
    g_net_drain_cap = 0;
}

// Start compiling core gameplay shaders on driver threads during GL init so shader_compile()
// adopts the in-flight jobs on first use instead of hitching on first shot or map load.
static void prewarm_core_shaders(void) {
    static const char *const pairs[][2] = {
        {"shaders/vfx.vert", "shaders/vfx.frag"},
        {"shaders/sky.vert", "shaders/sky.frag"},
        {"shaders/shadow.vert", "shaders/shadow.frag"},
        {"shaders/quad.vert", "shaders/quad.frag"},
        {"shaders/quad.vert", "shaders/text.frag"},
    };
    const char *base = assets_path();
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        char *vert = concat(base, pairs[i][0]);
        char *frag = concat(base, pairs[i][1]);
        if (vert && frag) shader_compile_async(vert, frag, NULL);
        free(vert);
        free(frag);
    }
}

int main(int argc, char **argv) {
    kn_debug_init_env(); // KRUNKNATIVE_DEBUG; a --debug flag on the command line overrides it (klog.h)
#ifdef __EMSCRIPTEN__
    web_resolve_flavor(); // the web build has no command line: the page picks the flavor
    char *debug = web_query_string("debug"); // ?debug=N: the page's --debug=N (klog.h)
    if (debug) {
        char arg[48];
        snprintf(arg, sizeof(arg), "--debug=%s", debug);
        kn_debug_parse_arg(arg, NULL); // a bad value is reported and ignored
        free(debug);
    } else if (web_query_flag("debug")) g_kn_debug_level = 1;
#else
    kn_console_init("client.log"); // client.exe is a GUI-subsystem exe on Windows: the terminal, or a log file
#endif
    // The captcha's WebView2 runs on this thread and needs a single-threaded apartment: before the audio (kn_webview.h)
    kn_webview_apartment_init();
    // NVIDIA's GL driver reads __GL_SYNC_TO_VBLANK when it loads, so V-Sync off on NVIDIA re-executes the client
    // once with it set (gl_driver_env.h). The relaunch reads the stored V-Sync of the flavor it will run as (each
    // flavor has its own knSettings), so the flavor is resolved first. The re-exec needs argv as typed, so the
    // relaunch gets a copy taken before client_resolve_flavor strips --flavor from argv. The relaunch runs before
    // the banner below, so a relaunched process is the only one that prints it.
    const int typed_argc = argc;
    char **typed_argv = malloc(((size_t) argc + 1) * sizeof(*typed_argv));
    if (typed_argv) {
        memcpy(typed_argv, argv, (size_t) argc * sizeof(*argv));
        typed_argv[argc] = NULL;
    }
    client_resolve_flavor(&argc, argv); // branding for --version, the banner and the window title; strips --flavor
    if (typed_argv) gl_driver_vsync_relaunch(typed_argc, typed_argv);
    free(typed_argv);
    // --version before anything needs assets or a GL context (build identity: build_info.h)
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) {
            // "KrunkNative client" stays in the line: launchers check it before installing a
            // staged update (launcher.c staged_client_runs), the installed ones included
        #ifndef KN_SDK_EMBED
    printf("%s (KrunkNative client) %s\n", flavor_display_name(flavor_get()), kn_build_string());
#endif
            return 0;
        }
        if (!strcmp(argv[i], "--voice-info")) { // packaging checks: the voice codec is linked in
            printf("opus=%s\n", voice_opus_version());
            return 0;
        }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { // no display or GL needed either
            print_usage_to(stdout, argv[0]);
            return 0;
        }
    }
#ifndef KN_SDK_EMBED
    printf("%s (KrunkNative client) %s\n", flavor_display_name(flavor_get()), kn_build_string());
#endif
    install_root_chdir(); // packaged installs started from elsewhere: ui/ + assets/ (install_root.h)
    debug_capture_startup(); // KRUNKNATIVE_CAMERA/SCREENSHOT runs ignore stored settings (debug_capture.c)
    crash_report_init();     // crash handlers: a native crash leaves a report in <config>/krunknative/crash
    game_reload_startup();   // F5: files changed from now on are new; the session an F5 restart hands over

    char *rand_memory = malloc(1);
    pcg32_srandom(time(NULL), *(unsigned int *) &rand_memory);
    free(rand_memory);

    vt_init(&g_geometry_cache);
    vt_init(&g_texture_cache);
    // map resource packs: what is already loaded follows a pack coming or going (mod_pack.c)
    const ModPackHooks mod_hooks = {texture_cache_reload, geometry_cache_reload, gltf_model_forget, audio_reload,
                                     mod_shader_insert_json, mod_shader_reset, // + shaders/ post passes (mod_shader.c)
                                     mods_ui_can_load, mods_ui_pack_logo, mods_ui_pack_settings, // canLoadMods, logo, settings.txt
                                     mods_ui_map_pack}; // a map's pack: the Mod Manager's "Server Mod"
    mod_pack_set_hooks(&mod_hooks);
    vt_init(&g_glyph_cache);
#ifndef __EMSCRIPTEN__
    asset_fetch_client_init(); // missing game content is downloaded in the background (asset_fetch.h)
#endif

#ifdef KN_SDK_EMBED
    if (FT_Init_FreeType(&g_freetype)) {
        fprintf(stderr, "Failed to initialize FreeType\n");
        return -1;
    }
    char *game_font_path = concat(assets_path(), "css/fonts/font2.ttf");
    if (ensure_asset_file(game_font_path)) {
        if (FT_New_Face(g_freetype, game_font_path, 0, &g_game_font)) {
            g_game_font = NULL;
        }
    }
    free(game_font_path);
#else
    char *game_font_path = concat(assets_path(), "css/fonts/font2.ttf");
    ensure_asset_file(game_font_path);

    if (FT_Init_FreeType(&g_freetype) || FT_New_Face(g_freetype, game_font_path, 0, &g_game_font)) {
        fprintf(stderr, "Failed to load font %s\n", game_font_path);
        return -1;
    }

    free(game_font_path);
#endif

    // --headless / KRUNKNATIVE_HEADLESS=1: GLFW's null platform + an EGL pbuffer context, no
    // window on any display (client/include/headless.h). Headless sessions keep the window
    // size unless --fullscreen/--borderless asks otherwise (parse_startup_args below).
    if (headless_parse_args(&argc, argv)) client_render_force_window_mode(RS_WINDOWED);
    if (!headless_glfw_init()) return -1;

    cJSON *startup_map = NULL;
    int offline = 0;
    int sandbox = 0;
    const char *startup_map_name = NULL;
    const char *startup_map_path = NULL;
    const char *scenario_path = NULL;
    const char *scenario_out = NULL;

    backend_parse_args(&argc, argv);  // --brain <url> / --connect <host[:port]> (net/backend_startup.c)
    app_mode_parse_args(&argc, argv); // --hub/--editor/--viewer [query] (app_mode.c)
    if (!parse_startup_args(argc, argv, &offline, &sandbox, &startup_map_name, &startup_map_path, &scenario_path, &scenario_out)) {
        return -1;
    }

    if (scenario_path) {
#ifdef UI_SCENARIO_SUPPORTED
        // Offline local server on the scenario's map; the window gets the scenario size below.
        if (!ui_scenario_begin(scenario_path, scenario_out)) return 2;
        offline = 1;
        if (!startup_map_path) startup_map_path = ui_scenario_map_path();
#else
        fprintf(stderr, "--render-scenario needs the in-house HTML engine (make HTML_ENGINE=ON)\n");
        return 2;
#endif
    }

#ifdef __EMSCRIPTEN__
    // the page's query instead of the command line (web_query_flag above)
    if (web_query_flag("offline")) offline = 1;
    if (web_query_flag("sandbox") || web_query_flag("test")) offline = sandbox = 1;
    char *web_map_name = web_query_string("map");
    if (web_map_name && web_map_name[0]) startup_map_name = web_map_name;
    char *web_demo = web_query_string("demo"); // ?demo=<tok>&sus=<ct> (deob-10.0.7.js:230167)
    if (web_demo && web_demo[0]) {
        char *web_sus = web_query_string("sus");
        snprintf(g_demo_link, sizeof(g_demo_link), "%s", web_demo);
        snprintf(g_demo_link_ct, sizeof(g_demo_link_ct), "%s", web_sus ? web_sus : "");
        free(web_sus);
    }
    free(web_demo);
    char *web_profile = web_query_string("profile");
    if (web_profile && web_profile[0]) {
        char *gift = web_query_string("autoGift"), *mn = web_query_string("mn");
        snprintf(g_link_profile, sizeof(g_link_profile), "%s", web_profile);
        g_link_auto_gift = gift ? atoi(gift) : 0; // parseInt(autoGift || '0') || null
        snprintf(g_link_asset, sizeof(g_link_asset), "%s", mn ? mn : "");
        free(gift);
        free(mn);
    }
    free(web_profile);
    char *web_lb = web_query_string("leaderboards");
    if (web_lb && web_lb[0]) snprintf(g_link_leaderboards, sizeof(g_link_leaderboards), "%s", web_lb);
    free(web_lb);
    char *web_krunker = web_query_string("krunker");
    if (web_krunker) {
        g_krunker_start = 1;
        if (web_krunker[0] && strcmp(web_krunker, "1") != 0) g_krunker_game = web_krunker;
    }
#endif
    if (offline || scenario_path) g_krunker_start = 0; // an offline / scenario run stays local
#ifdef KN_SDK_EMBED
    g_krunker_start = 0; // embed builds never auto-join official krunker.io matchmaker
#endif
    if (g_demo_file[0]) offline = g_krunker_start = 0;  // a demo file plays alone
    // the startup seek's request goes out now, while the window, GL and the menu page are set up
    // (backend_hot_start, net_hot.h); F5's relaunch rejoins its own lobby instead (servers_ui_hot_start)
#ifndef KN_SDK_EMBED
    if (!game_reload_resume_online()) backend_hot_start(offline || g_krunker_start || g_demo_file[0], scenario_path != NULL);
#endif

    // --sandbox / ?sandbox without a map: v7.1.4 loadSandbox(config.blankMap)
    if (sandbox && !startup_map_name && !startup_map_path) startup_map_name = LOCAL_GAME_SANDBOX_MAP;
    // a map.json argument that is no file may name a catalogue map ("client_bin --offline kanji")
    if (startup_map_path && !startup_map_name && !file_exists(startup_map_path) && local_game_map_lookup(startup_map_path) >= 0) {
        startup_map_name = startup_map_path;
        startup_map_path = NULL;
    }
    char *named_map_path = NULL;
    if (startup_map_name) {
        // the catalogue's own (cached, sanitised) JSON, so the game knows which map it plays
        // (the address bar's ?map=, servers_ui.c); otherwise a file under assets/maps
        const int index = local_game_map_lookup(startup_map_name);
        if (index >= 0) {
            startup_map = (cJSON *) map_catalog_json((size_t) index);
            if (!startup_map) {
                fprintf(stderr, "Failed to load map %s (%s)\n", startup_map_name, map_catalog_at((size_t) index)->path);
                return -1;
            }
            printf("startup map %s: %s\n", startup_map_name, map_catalog_at((size_t) index)->path);
            startup_map_path = NULL;
        } else {
            const size_t name_length = strlen(startup_map_name);
            const int has_extension = name_length > 5 && !strcmp(startup_map_name + name_length - 5, ".json");
            char *relative = concat("maps/", startup_map_name);
            char *with_extension = relative && !has_extension ? concat(relative, ".json") : relative;
            if (with_extension) named_map_path = concat(assets_path(), with_extension);
            if (with_extension != relative) free(with_extension);
            free(relative);
            startup_map_path = named_map_path;
        }
    }

    // map_catalog_load_file: a renamed map's old path (assets/maps/v7/kanji.json) loads its new file
    if (startup_map_path && map_catalog_load_file(startup_map_path, &startup_map)) {
        fprintf(stderr, "Failed to load map JSON: %s\n", startup_map_path);
        return -1;
    }

    free(named_map_path);
#ifdef __EMSCRIPTEN__
    free(web_map_name);
#endif

    static Client INSTANCE = {};
    INSTANCE.startup_map = startup_map;

    pthread_mutex_init(&INSTANCE.net_lock, NULL);
    INSTANCE.net_socket = -1;
    INSTANCE.net_ping_ms = -1;             // Krunker pingText "-" until the first pong
    client_game_events_reset(&INSTANCE);   // no round clock / end screen / death yet
    strncpy(INSTANCE.net_address, DEFAULT_SERVER_ADDRESS, sizeof(INSTANCE.net_address) - 1);
    INSTANCE.net_port = NET_DEFAULT_PORT;
    {
        // KRUNKNATIVE_SERVER_PORT: connect to another native server port (tests, several servers on one host)
        const char *port = getenv("KRUNKNATIVE_SERVER_PORT");
        const long value = port ? strtol(port, NULL, 10) : 0;
        if (value > 0 && value < 65536) INSTANCE.net_port = (unsigned short) value;
    }

    INSTANCE.camera.zoom = 1.0f;
    INSTANCE.camera.fov = M_PI / 2.0f;
    INSTANCE.camera.near = 0.1f;
    INSTANCE.camera.far = 10000.0f;

    int window_width = 1280;
    int window_height = 720;
    {
        // KRUNKNATIVE_WINDOW_SIZE=<w>x<h>: initial window (headless: pbuffer) size
        const char *size = getenv("KRUNKNATIVE_WINDOW_SIZE");
        int w = 0, h = 0;
        if (size && sscanf(size, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
            window_width = w;
            window_height = h;
        }
    }

#ifdef __EMSCRIPTEN__
    // WebGL2 is exposed as OpenGL ES 3.0; the canvas starts at its CSS size.
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    // The canvas sits under the HTML UI, never over it, so it needs no alpha
    // channel: an opaque WebGL context avoids browser premultiplied compositing
    // (translucent draws would otherwise show the page background through the
    // canvas) and is cheaper to composite.
    glfwWindowHint(GLFW_ALPHA_BITS, 0);
    // v3.1.1 draws at the device's pixel density: renderer.setPixelRatio(devicePixelRatio
    // * resolution) with the canvas at window size (55.js setResMlt). A HiDPI-aware GLFW
    // canvas makes the framebuffer CSS px x devicePixelRatio (window/cursor sizes stay CSS
    // px); render_target.c then scales the scene by `resolution` on top of it.
    // Cap web HiDPI scaling at 2.0 so 3x displays do not multiply fill-rate cost by 9x.
    EM_ASM({
        if (typeof GLFW === "object" && GLFW && typeof GLFW.getDevicePixelRatio === "function") {
            if (!GLFW._knDprCapped) {
                GLFW._knDprCapped = true;
                var origGetDpr = GLFW.getDevicePixelRatio;
                GLFW.getDevicePixelRatio = function() {
                    var dpr = origGetDpr.call(GLFW);
                    return dpr > 2.0 ? 2.0 : dpr;
                };
            }
            GLFW.scale = GLFW.getDevicePixelRatio();
        }
    });
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    web_canvas_size(&window_width, &window_height);
#elif defined(KRUNKNATIVE_GL_ANGLE)
    // OpenGL ES 3.0 on ANGLE (gl.h KN_GLES; the macOS default, rendering through Metal):
    // GLFW's EGL backend on the ANGLE display headless_glfw_init picked (GLFW_ANGLE_PLATFORM_TYPE).
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#elif defined(__APPLE__)
    // KRUNKNATIVE_GL_BACKEND=desktop on macOS (fallback to Apple's deprecated OpenGL):
    // macOS only offers forward-compatible core profiles up to 4.1; shader.c
    // rewrites the shaders' `#version 450 core` line to `410 core` there.
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#else
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
#endif
#ifdef UI_SCENARIO_SUPPORTED
    if (SCENARIO_ACTIVE()) {
        // exactly the scenario size; hidden unless KRUNKNATIVE_SCENARIO_VISIBLE=1 (debugging)
        const char *visible = getenv("KRUNKNATIVE_SCENARIO_VISIBLE");
        ui_scenario_window_size(&window_width, &window_height);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        glfwWindowHint(GLFW_VISIBLE, visible && !strcmp(visible, "1") ? GLFW_TRUE : GLFW_FALSE);
    }
#endif

#ifndef __EMSCRIPTEN__
    // The window as it was before F4 / a Settings restart (KRUNKNATIVE_RESTORE_WINDOW), else the
    // stored mode + kept rect: created hidden at the windowed rect, then placed, switched and
    // shown before the first frame (client_render_window_created), so it never flashes windowed.
    if (client_render_window_prepare(&window_width, &window_height, !SCENARIO_ACTIVE() && !headless_enabled()))
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
#endif
#ifndef __EMSCRIPTEN__
    glfwWindowHintString(GLFW_X11_CLASS_NAME, window_wm_class());
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, window_wm_class());
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, window_wm_class());
#endif
    headless_window_hints(); // headless: no GLFW context (headless_make_context_current creates it)
#ifdef KN_SDK_EMBED
    const char *win_title = "";
#ifdef __EMSCRIPTEN__
    char *sdk_brand = (char *) EM_ASM_PTR({
        var b = (typeof Module !== "undefined" && Module && typeof Module.knSdkBrandName === "string")
            ? Module.knSdkBrandName : (typeof document !== "undefined" ? (document.title || "") : "");
        return stringToNewUTF8(b);
    });
    if (sdk_brand) win_title = sdk_brand;
#endif
    INSTANCE.window = glfwCreateWindow(window_width, window_height, win_title, NULL, NULL);
#ifdef __EMSCRIPTEN__
    free(sdk_brand);
#endif
#else
    INSTANCE.window = glfwCreateWindow(window_width, window_height, flavor_display_name(flavor_get()), NULL, NULL);
#endif
    if (!INSTANCE.window) {
        const char *reason = NULL;
#ifndef __EMSCRIPTEN__ // emscripten's GLFW port has no glfwGetError
        glfwGetError(&reason);
#endif
        fprintf(stderr, "glfwCreateWindow failed: %s\n", reason ? reason : "unknown error");
        return -1;
    }

#ifndef __EMSCRIPTEN__ // browsers have no window icon (the page's favicon / PWA icons)
    // assets/img/icon.png: krunker.io's 256 px app icon (tools/branding/fetch_branding.py).
    // macOS windows have no icon (the .app's .icns is the Dock's).
    GLFWimage icon = {0};
    char *icon_path = concat(assets_path(), "img/icon.png");

    int icon_channels;
    icon.pixels = stbi_load(icon_path, &icon.width, &icon.height, &icon_channels, 4);

    if (icon.pixels) {
#ifndef __APPLE__
        glfwSetWindowIcon(INSTANCE.window, 1, &icon);
#endif
        stbi_image_free(icon.pixels);
    }
    KN_LOG_DEBUG1("[window] title \"%s\", class \"%s\", icon %s (%dx%d)\n", glfwGetWindowTitle(INSTANCE.window), window_wm_class(),
           icon.pixels ? icon_path : "none", icon.width, icon.height);

    free(icon_path);
#endif

    if (!headless_make_context_current(INSTANCE.window)) return -1;
    glfwSetWindowUserPointer(INSTANCE.window, &INSTANCE);
#ifndef __EMSCRIPTEN__
    client_render_window_created(&INSTANCE); // mode / position / maximized, then shown
#endif
    glfwSetFramebufferSizeCallback(INSTANCE.window, resize_viewport);
    glfwSetScrollCallback(INSTANCE.window, scroll_callback);
    glfwSetCursorPosCallback(INSTANCE.window, cursor_pos_callback);
    glfwSetMouseButtonCallback(INSTANCE.window, mouse_button_callback);
    glfwSetKeyCallback(INSTANCE.window, key_callback);
    glfwSetCharCallback(INSTANCE.window, char_callback);
#ifdef __EMSCRIPTEN__
    emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, NULL, 0, web_on_resize); // before startup's fetches yield
#else
    glfwSetWindowFocusCallback(INSTANCE.window, window_focus_callback); // alt-tab = pointer lock lost
#endif
    if (!SCENARIO_ACTIVE()) gamepad_init(&INSTANCE); // controller hotplug (GLFW joysticks / browser gamepads)
    ks_client_init(&INSTANCE); // KrunkScript client host (scripts load per INIT: ks_client_round)

    if (glfwRawMouseMotionSupported()) {
        glfwSetInputMode(INSTANCE.window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
    }

#ifndef __EMSCRIPTEN__
    // On the web GL functions are provided by the WebGL binding, no loader needed.
    if (!kn_gl_load(headless_get_proc_address)) return -1;
    fprintf(stderr, "[gl] GL_RENDERER %s | GL_VERSION %s\n", (const char *) glGetString(GL_RENDERER), (const char *) glGetString(GL_VERSION));

    // emscripten's glfwSwapInterval(0) would switch the main loop from
    // requestAnimationFrame to setTimeout(0); keep vsync-paced frames there.
    // Natively the vsync/updateRate settings re-sync it (client_render_frame_end).
    headless_swap_interval(0);
#endif
    startup_banner(); // build, platform, GL backend + renderer (web: v7's console badges)
    prewarm_core_shaders();
    // v3.1.1 render defaults (camera far from renderDist, window mode, KRUNKNATIVE_RESOLUTION
    // / _FRAME_CAP / _VSYNC overrides) before the page pushes the stored settings.
    if (!SCENARIO_ACTIVE()) client_render_settings_init(&INSTANCE);

    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    INSTANCE.scene = scene_init();
    INSTANCE.fps_scene = scene_init();
    g_pet_world_scene = INSTANCE.scene; // the local player's pet flies in the world (pets.h)
    INSTANCE.ui = ui_init();

    if (!INSTANCE.scene || !INSTANCE.fps_scene || !INSTANCE.ui) return -1;

    // Sound (client/src/audio.c); not for the scenario renderer. Failure leaves the game silent.
    // Settings > Client startup options (audio backend env, priority, raw input, resolution,
    // Start Offline, resource swapper, Discord RPC) before the audio device and the page.
    if (!SCENARIO_ACTIVE()) client_settings_startup(&INSTANCE, &offline);

#ifdef __EMSCRIPTEN__
    if (!SCENARIO_ACTIVE() && !EM_ASM_INT({
            return (typeof Module !== 'undefined' && Module.knSdkDisableAudio === true) ? 1 : 0;
        })) {
        audio_init();
    }
#else
#ifdef __EMSCRIPTEN__
    if (!SCENARIO_ACTIVE() && !krunker_pov_mirror_enabled()) audio_init();
#else
    if (!SCENARIO_ACTIVE()) audio_init();
#endif
#endif

    // Krunker v10.0.3 is the only version (shared/include/ruleset.h): the version toggle's saved
    // choice (storage "knRuleset") means nothing any more and is removed
    if (html_storage_get("knRuleset", NULL, 0) >= 0) html_storage_set("knRuleset", NULL);
#ifndef KN_SDK_EMBED
    printf("[client] Krunker v%s\n", ruleset_current()->version);
#endif

    // HTML/CSS menu (doc/html-ui-engine.md). ui/ sits next to assets/; natively the
    // in-house engine (client/src/html/engine) renders it over the scene, on the web
    // the browser renders the same page and the C UI logic drives it through web_dom.c.
    {
        const char *ui_dir_override = getenv("KRUNKNATIVE_UI_DIR"); // alternate page tree (tests/dev)
        char *base_dir = ui_dir_override && *ui_dir_override ? concat(ui_dir_override, "/") : concat(ui_default_path(), "");
        // Krunker Strike shows FRVR's Strike page (ui/strike/index.html) instead of Krunker's
        char *ui_dir = strike_ui_page_dir(base_dir);
        free(base_dir);
        int fb_width, fb_height;
        glfwGetFramebufferSize(INSTANCE.window, &fb_width, &fb_height);

        client_menu_bind(&INSTANCE);
        kn_sdk_client_bind(&INSTANCE);

#ifdef KN_SDK_EMBED
        // Embed SDK mode: suppress Krunker built-in menu, matchmaker, server browser, and social overlays.
        (void) ui_dir;
        (void) fb_width;
        (void) fb_height;
        free(ui_dir);
        if (!SCENARIO_ACTIVE()) {
            ui_settings_load();
            ui_settings_push_saved();
            kn_sdk_client_bind(&INSTANCE);
        }
#else
        if (html_ui_available() && !html_ui_init(&INSTANCE, ui_dir, fb_width, fb_height)) {
            fprintf(stderr, "HTML UI unavailable, falling back to the built-in menu\n");
        }
        remote_images_init(); // a no-op on the web (the browser loads remote images itself)

        free(ui_dir);

        if (html_ui_available()) client_set_menu_open(&INSTANCE, 1);
        if (!SCENARIO_ACTIVE()) app_mode_start(&INSTANCE); // startup page: --hub/--editor/--viewer, web: the page URL

        // Apply the stored settings now, before the first map is built (noTex, mapDet,
        // ambientShading, lighting, resolution, ... affect map/mesh construction); the
        // menu pushes them again once its DOM is set up, which is idempotent.
        if (!SCENARIO_ACTIVE()) {
            ui_settings_load();
            seek_prefs_migrate_servers(); // once per profile: knSeekServersMigrated
            ui_settings_push_saved();
#ifdef __EMSCRIPTEN__
            {
                char *kn_preset = web_query_string("kn_preset");
                if (kn_preset) {
                    const int target = ui_settings_parse_preset_name(kn_preset);
                    free(kn_preset);
                    if (target >= 0) {
                        ui_settings_apply_preset_silent(target);
                        printf("[ui] kn_preset=%d applied (rtMode=%d, lowSpec=%d, noTex=%d, res=%.2f)\n",
                               target,
                               client_render_settings()->rt_mode,
                               client_render_settings()->low_spec,
                               client_render_settings()->no_textures,
                               client_render_settings()->resolution);
                    }
                }
                char *kn_fps = web_query_string("kn_fps");
                if (kn_fps) {
                    int fps = atoi(kn_fps);
                    free(kn_fps);
                    if (fps >= 10 && fps <= 240) {
                        char fps_buf[16];
                        snprintf(fps_buf, sizeof(fps_buf), "%d", fps);
                        client_apply_setting(&INSTANCE, "updateRate", fps_buf);
                    }
                }
            }
#endif
            if (!krunker_pov_mirror_enabled()) mods_ui_autoload_last(); // autoLoadLast: the last loaded mod again
        }
#endif
    }

    size_t startup_map_count = 0;
    const cJSON **startup_maps = map_list_with_custom(startup_map, &startup_map_count);

    if (startup_map && !startup_maps) {
        fprintf(stderr, "Failed to allocate startup map list\n");
        return -1;
    }

    if (!startup_map_count && !offline && !g_demo_file[0]) game_configure_lazy(&INSTANCE.game);
    else game_configure(&INSTANCE.game, NULL, startup_maps, startup_map_count, NULL, 0, NULL, 0, NULL, 0);

    NetMainArgs net_args = {
        .client = &INSTANCE,
        .address = INSTANCE.net_address, // DEFAULT_SERVER_ADDRESS unless --connect
    };

    // F5's relaunch runs the same command line: the new process goes back into the old one's lobby,
    // direct server or official game (game_reload.c resume_tick / servers_ui_reload_resume), never
    // into what that command line starts (--offline / Start Offline's local game, --krunker's any
    // official game, which was a random one)
    if (!SCENARIO_ACTIVE() && game_reload_resume_online()) offline = g_krunker_start = 0;

    // brain backend (backend_ui.h): with a brain URL the matchmaker picks the game
    // server (servers_ui.c starts the transport); offline / --connect / no brain: as before
    // an official krunker.io start skips the brain's matchmaking like an offline one
#ifdef KN_SDK_EMBED
    const int brain_mode = 0;
#else
    const int brain_mode = backend_startup(&INSTANCE, offline || g_krunker_start || g_demo_file[0], SCENARIO_ACTIVE());
#endif

    if (g_demo_file[0]) {
        (void) net_args;
        char err[64] = "";
        if (!demo_play_start_file(&INSTANCE, g_demo_file, g_demo_ct, err, sizeof(err))) {
            fprintf(stderr, "--demo %s: %s\n", g_demo_file, err);
            return -1;
        }
    } else if (g_krunker_start) {
        (void) net_args;
        krunker_net_join(&INSTANCE, g_krunker_game, NULL); // matchmaker, then Krunker's WebSocket (krunker_net.c)
    } else if (offline) {
        if (!local_game_start(&INSTANCE)) return -1; // the in-process sandbox server, joined like any server (net/offline.c)
        // --sandbox / ?sandbox / ?test: v10's /?sandbox page, whose menu is the sandbox's (v10_menu.c sandbox_apply);
        // a plain --offline / ?offline=1 is KrunkNative's local game and keeps the live menu
        if (sandbox && !SCENARIO_ACTIVE()) v10_menu_set_sandbox(1);
    } else if (!SCENARIO_ACTIVE() && game_reload_resume_official(&INSTANCE)) {
        (void) net_args; // F5's relaunch from an official krunker.io game: that game again, by its id
    } else {
#ifdef __EMSCRIPTEN__
        (void) net_args;
        // Not fatal: the failure is reported to the menu (connection error screen,
        // which can retry or host an offline game) and net_web.c keeps retrying.
        // editor.html / viewer.html need no game server (app_mode.c)
        if (app_mode_needs_server() && !brain_mode && !net_web_connect(&INSTANCE)) {
#ifndef KN_SDK_EMBED
            fprintf(stderr, "Failed to open websocket connection\n");
#endif
        }
#else
        if (brain_mode) {
            // the matchmaker starts the transport once seek-game answers (client_net_switch_server)
        } else if (pthread_create(&INSTANCE.net_thread, NULL, net_main, &net_args)) {
            fprintf(stderr, "Failed to start network thread\n");
            return -1;
        } else {
            INSTANCE.net_thread_running = 1;
        }
#endif
    }

    INSTANCE.last_frame_time = glfwGetTime();

#ifdef UI_SCENARIO_SUPPORTED
    if (SCENARIO_ACTIVE()) {
        const int status = ui_scenario_run(&INSTANCE);
        INSTANCE.net_should_quit = 1;
        local_game_stop(&INSTANCE);
        client_net_queue_fini(&INSTANCE);
        client_class_preview_fini(&INSTANCE);
        viewer_embed_fini();
        spin_wheel_fini();
        ui_scenario_end();
        html_ui_fini();
        headless_shutdown();
        glfwTerminate();
        return status;
    }
#endif

#ifdef __EMSCRIPTEN__
    // The browser drives the frame loop (requestAnimationFrame). main() returns
    // and the emscripten runtime stays alive because EXIT_RUNTIME is off; the
    // page going away is the only shutdown.
    emscripten_set_main_loop_arg(web_main_loop, &INSTANCE, 0, 0);
    return 0;
#else
    install_quit_signals();
    while (!glfwWindowShouldClose(INSTANCE.window) && !g_quit_signal) {
        client_frame(&INSTANCE);
    }
    if (g_quit_signal) printf("[client] %s: shutting down\n", quit_signal_name(g_quit_signal));

    client_render_window_exit(&INSTANCE); // keep the windowed rect + maximized flag for the next start
    INSTANCE.net_should_quit = 1;

    if (INSTANCE.net_thread_running) {
        pthread_join(INSTANCE.net_thread, NULL);
        INSTANCE.net_thread_running = 0;
    }

    local_game_stop(&INSTANCE);
    client_net_queue_fini(&INSTANCE);
    asset_fetch_client_shutdown(); // stops the content downloads before the caches go
    mod_pack_shutdown(); // the extracted resource pack files
    ks_client_unload(&INSTANCE); // KrunkScript: script objects / DIVs / sounds
    ks_game_free(&INSTANCE.game);
    client_class_preview_fini(&INSTANCE);
    viewer_embed_fini();
    spin_wheel_fini();
    vfx_fini();
    ai_render_reset(&INSTANCE); // AI meshes in the world scene (ai_render.c)
    nav_overlay_fini(); // show_navmeshes: waits for a running build, GL buffers, the line program
    replay_hitbox_fini(); // the replay's hitbox outlines (replay_hitbox.c)
    ent_bbox_fini();      // the console's ent_bbox overlay (ent_bbox.c)
    om_build_fini();    // the Object Manager overlay's GL buffers (om_gizmo.c)
    shadow_fini(); // sun shadow FBO/texture/program (shadow.c)
    rt_fini();     // ray tracing targets, programs, BVH tables (rt.h)
    sky_fini();    // sky dome VAO/buffers/program (sky.c)
    env_map_fini(); // GLB reflections' getEnvMap table and DFG LUT (env_map.c)
    render_target_fini();
    mod_shader_fini(); // the mod shader passes' programs and targets
    frame_target_fini();
    html_ui_fini();
    voice_fini();
    sprays_wheel_fini(); // its canvas (GL)
    prop_hunt_fini();    // the prop wheel's canvas
    hud_objectives_fini(); // the objective markers canvas (GL)
    build_ui_fini();     // the charge bar / build wheel canvas (GL)
    audio_fini();
    headless_shutdown();
    client_settings_exit(); // Discord RPC close; relaunch when a "*" setting asked for a restart
    crash_report_shutdown(); // the watchdog ends with the process (a hang in the teardown above is still a freeze)

    return g_rt_selftest_code; // 0, or --rt-selftest's result
#endif
}

static unsigned long g_frames_presented; // client_frame's presented frames (client_init_defer_tick)
static void map_mark_built(const cJSON *map); // client_init_begin's didLoad set (below)

// KRUNKNATIVE_FRAME_TRACE=N: the work time of the N frames after each client_load_map, one "[frametrace]" line
// each (the match-start stutter, scene_warm.h): "<frame> <work ms> t=<ms since the load> warm=<0|1>"; the
// frame-cap sleep is not counted.
static int g_frame_trace_left, g_frame_trace_n;
static double g_frame_trace_load;
static void frame_trace_arm(void) {
    static int n = -1;
    if (n < 0) {
        const char *v = getenv("KRUNKNATIVE_FRAME_TRACE");
        n = v ? atoi(v) : 0;
    }
    g_frame_trace_left = n;
    g_frame_trace_n = 0;
    g_frame_trace_load = glfwGetTime();
}

// One main-loop iteration, shared by the native while loop and the emscripten
// main loop callback: advance time, tick/render (offline included: the sandbox server
// steps inside the frame, net/offline.c), present and poll input.
void client_frame(Client *client) {
    crash_report_tick(); // the freeze watchdog: the loop is alive (crash_report.c); before any frame-cap sleep
    crash_report_notice_tick(); // the notice of a report an earlier run saved (once, when the page is up)
    // updateRate on the web: Krunker skips whole animation frames (index.js gP); the
    // canvas keeps the last frame. Natively the cap sleeps in client_render_frame_end.
    if (!client_render_frame_due()) {
        gamepad_frame(client, 0); // v3.1.1's gamepad loop is its own requestAnimationFrame: it runs on skipped frames
        return;
    }

    static int shaders_failed_shown;
    if (basic_material_failed() && !shaders_failed_shown) { // the game cannot draw: leave with the reason, no retry
        shaders_failed_shown = 1;
#ifdef __EMSCRIPTEN__
        const char *why = "Your browser could not build the game's shaders (WebGL). Update your browser and graphics driver";
#else
        const char *why = "Your graphics driver could not build the game's shaders. Update your graphics driver";
#endif
        fprintf(stderr, "[render] %s\n", why);
        client_net_disconnect(client, why, NET_ERROR_CODE_GPU);
        client->net_hold_retry = 1;
    }

    const double frame_time = glfwGetTime();
    const float now = (float) frame_time;
    const float delta = input_script_delta((float) (frame_time - client->last_frame_time)); // KRUNKNATIVE_FIXED_DELTA

    client->last_frame_time = frame_time;

#ifdef __EMSCRIPTEN__
    web_sync_canvas_size(client); // a browser resize since the last frame (startup included)
#endif
    client_sync_window_size(client); // before anything draws: viewport, HTML layout, pbuffer
    asset_fetch_client_frame(); // fetched game content pops in (placeholders filled in place, native + web)
    gamepad_frame_begin(); // updateMouseInp's gamepad.active reset leads the game frame (gamepad.c)
    // Web: asset fetches inside the frame yield to the browser, which then composites the
    // canvas; the frame draws offscreen and reaches the canvas whole (frame_target.h).
    frame_target_begin(client);
    client_tick(client, now, delta);
    gamepad_frame(client, 1); // the gamepad loop after the game frame (its rAF is registered after the game's)
    frame_target_present(client);
    headless_swap_buffers(client->window); // glfwSwapBuffers; headless: the pbuffer flushes (at most 2 frames in flight)
    g_frames_presented++; // client_init_defer_tick: a held INIT waits for one
    glfwPollEvents();
    if (g_frame_trace_left > 0) {
        g_frame_trace_left--;
        // stderr: in order with the input script's probes (stdout to a file is buffered)
        fprintf(stderr, "[frametrace] %d %.2f ms t=%.0f warm=%d\n", g_frame_trace_n++, (glfwGetTime() - frame_time) * 1000.0,
                (frame_time - g_frame_trace_load) * 1000.0, scene_warm_active());
    }
    client_render_frame_end(client); // swap interval (vsync), frame cap sleep, FPS count
}

void client_load_map(Client *client) {
    if (!client->game.map) return;
    frame_trace_arm();

    client_apply_map_lighting(client->game.map, client->game.mode);

    scene_reserve(client->scene, client->scene->mesh_count + client->game.map->object_count + 128);
    for (size_t i = 0; i < client->game.map->object_count; i++) {
        const Object *object = client->game.map->objects[i];
        if (object->mesh) scene_add_mesh(client->scene, object->mesh);
    }

    shadow_load_map(client->game.map); // caster/receiver flags + light camera (shadow.c)
    map_post_load(client->scene, client->game.map); // AO planes, noise planes, point lights (map_post.c)
    zombies_render_load(client->scene, client->game.map); // WP-H machine weapons, beams, airdrops (zombies_render.c)
    prize_wheel_render_load(client->scene, client->game.map); // the prize wheels' canvas planes (prize_wheel_render.c)
    wars_banners_load(client->scene, client->game.map); // the Turf Wars banners' nodes (wars_banners.c)
    client_event_objects_load(client); // the EVENT prefab's objects, in the last "start"'s state (event_objects.c)
    scene_warm_preload(client->game.map); // the map's AI models load now, not when the AIs first sync (scene_warm_preload.c)
    scene_warm_begin(client->scene, glfwGetTime() * 1000.0); // v10.0.4 warmScene: every mesh draws once behind the card
}

// Same-map round switch: game_init() kept the Map and its meshes in client->scene, so skip
// tearing down and rebuilding scene meshes, RT caches, map_post (AO/noise/lights/terrain/user
// assets), and warm frames. Only refresh state that can change across rounds or modes.
static void client_reload_same_map(Client *client) {
    if (!client->game.map) return;
    frame_trace_arm();

    client_apply_map_lighting(client->game.map, client->game.mode);
    shadow_load_map(client->game.map); // mode may change sun intensity; map_reset may restore caster visibility
    zombies_render_load(client->scene, client->game.map); // drops prior round's box weapons, airdrops, fire-sale audio
    prize_wheel_render_load(client->scene, client->game.map); // resets prior round's spinner canvases and won items
    wars_banners_load(client->scene, client->game.map); // clears prior round's clan banners
    client_event_objects_load(client); // event_index reset to 0
}

void client_unload_map(Client *client) {
    if (!client->game.map) return;
    object_manager_restore_map(&client->game); // the Object Manager's map edits: the map's own objects (and meshes) back first

    shadow_unload_map();
    rt_unload_map(); // denoiser history, BLAS cache (rt.h)
    map_post_unload(client->scene);
    zombies_render_unload();
    prize_wheel_render_unload();
    wars_banners_unload();
    map_environment_unload(); // ocean, v7 output state (map_environment.c)
    hud_gui_clear();          // map "gui" elements (ui/hud_gui.c)

    scene_remove_map_meshes(client->scene, client->game.map);
}

void client_clear_players(Client *client) {
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (!player) continue;

        if (player->mesh) {
            scene_remove_player_mesh(player->render_you ? client->fps_scene : client->scene, player->mesh, player->loadout_size);
            player_meshes_fini(player);
        }

        free(player->loadout);
        free(player->ammo);
        free(player->reloads);
        free(player->input_queue);
        free(player);
    }

    free(client->game.players);
    client->game.players = NULL;
    client->game.player_count = 0;
    client->me = NULL;
    client->in_game = 0;
    client->spawn_requested = 0;
    client_recon_reset(client); // net_next_input_seq 0, no pending inputs
    client->last_swap_key = 0;
    spectate_end(client); // new round / lost session: the server re-sends SPECTATE to spectators
}

Player *client_find_player(Client *client, const int uid) {
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (player && player->uid == uid) return player;
    }

    return NULL;
}

// ENT showBadges: SETTINGS.tmp.verifiedBadge / premiumBadge / rankBadge / customBadge (default on;
// deob-10.0.7.js:215052 sends them as ent[22], [23], [33], [24]), PLAYER_SHOW_BADGE_* bit order
static uint8_t client_show_badges(void) {
    static const char *const keys[4] = {"verifiedBadge", "premiumBadge", "rankBadge", "customBadge"};
    uint8_t show = 0;
    for (int i = 0; i < 4; i++) {
        if (!ui_setting_is_false(keys[i])) show |= (uint8_t) (1u << i);
    }
    return show;
}

void client_add_player_mesh(Client *client, Player *player, const int render_you) {
    if (player->mesh) return;

    player_generate_meshes(player, render_you);
    player_swap_weapon(player, player->loadout_index, 1, 1, 1);
    player_update_meshes(player, 0);

    if (render_you) {
        scene_add_player_mesh(client->fps_scene, player->mesh, player->loadout_size);
    } else {
        // players.add / updateLoadout prewarm a player that is not you (deob-10.0.7.js:174280, :174456): its meshes draw
        // once before it comes on screen, the first-sight stutter 10.0.7 fixed (scene_prewarm_since)
        const size_t first = client->scene->mesh_count;
        scene_add_player_mesh(client->scene, player->mesh, player->loadout_size);
        if (!player->is_you) scene_prewarm_since(client->scene, first);
    }
}

// A weapon skin whose model was still downloading when a player was built showed the plain weapon; once the
// model is on disk the player is rebuilt the way a respawn rebuilds it (client_drop_player_mesh + add), not on the
// next death.
static void client_refresh_weapon_skins(Client *client) {
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (!player || !player_weapon_skin_ready(player)) continue;
        scene_remove_player_mesh(player->render_you ? client->fps_scene : client->scene, player->mesh, player->loadout_size);
        player_meshes_fini(player);
        client_add_player_mesh(client, player, player->render_you);
    }
}

void client_drop_player_mesh(Client *client, Player *player) {
    if (!player->mesh) return;

    scene_remove_player_mesh(player->render_you ? client->fps_scene : client->scene, player->mesh, player->loadout_size);
    player_meshes_fini(player);
}

// SKINS (sent right before every SPAWN): a player's validated weapon / melee skins, kept by uid
// for its SPAWN (servers without SKINS: none). A full table recycles slot uid % CLIENT_SKINS_MAX.
#define CLIENT_SKINS_MAX 256
static NetSkinsPacketV2 g_client_skins[CLIENT_SKINS_MAX];
static int g_client_skins_count;

PlayerSkins client_pending_skins(const int uid);

static PlayerSkins client_skins_of(const int uid) {
    for (int i = 0; i < g_client_skins_count; i++) {
        if (g_client_skins[i].uid == uid) return g_client_skins[i].skins;
    }
    return PLAYER_SKINS_NONE;
}

PlayerSkins client_pending_skins(const int uid) { return client_skins_of(uid); }

// the paint of each of those skins (SKINS V2, patch 6; a V1 SKINS or none: no paint)
static PlayerSkinPaints client_skin_paints_of(const int uid) {
    for (int i = 0; i < g_client_skins_count; i++) {
        if (g_client_skins[i].uid == uid) return g_client_skins[i].paints;
    }
    return PLAYER_SKIN_PAINTS_NONE;
}

static void client_apply_skins(const NetSkinsPacketV2 *packet) {
    int slot = 0;
    while (slot < g_client_skins_count && g_client_skins[slot].uid != packet->uid) slot++;
    if (slot == g_client_skins_count) {
        if (g_client_skins_count < CLIENT_SKINS_MAX) g_client_skins_count++;
        else slot = (int) ((unsigned) packet->uid % CLIENT_SKINS_MAX);
    }
    g_client_skins[slot] = *packet;
}

// SPAWN: a player (re)spawned, or (active = 0) a player the server knows who is
// dead right now: kept without meshes so the scoreboard and kill feed have its name.
void client_apply_spawn(Client *client, const NetSpawnPacket *packet) {
    Player *player = client_find_player(client, packet->uid);
    if (!packet->is_you) player_names_see(packet->uid, packet->name); // Hide player names: the others, numbered in the order the client first sees them

    if (!packet->active) {
        if (!player) {
            player = player_init(&client->game);
            if (!player) return;

            player->uid = packet->uid;
            player->class_index = packet->class_index;
            game_players_add(&client->game, player);
        }

        snprintf(player->name, sizeof(player->name), "%.*s", (int) sizeof(packet->name) - 1, packet->name);
        player->active = 0;
        client_drop_player_mesh(client, player);
        return;
    }

    const PlayerSkins skins = client_skins_of(packet->uid);
    PlayerSkinPaints paints = client_skin_paints_of(packet->uid);
    // Our own model wears our account's own painted copies (v10.0.3: the local match reads $account.skins,
    // deob-10.0.3.js:252090-252095), whatever the server's SKINS said (offline the sandbox has no account).
    if (packet->is_you) ui_loadout_skin_paints(&skins, ui_loadout_ent_copies(), &paints); // the copies our last ENT named
    const int render_you = packet->is_you ? 1 : 0;
    const int look_same = player && player->loadout_size > 0 &&
                          player->class_index == packet->class_index &&
                          player->secondary_index == packet->secondary_index &&
                          memcmp(&player->cosmetics, &packet->cosmetics, sizeof(packet->cosmetics)) == 0 &&
                          memcmp(&player->cosmetics_v7, &packet->cosmetics_v7, sizeof(packet->cosmetics_v7)) == 0 &&
                          memcmp(&player->skins, &skins, sizeof(skins)) == 0 &&
                          memcmp(&player->skin_paints, &paints, sizeof(paints)) == 0 &&
                          player->attach_index == packet->attach_index &&
                          player->head_mlt == packet->head_mlt;
    int reused_mesh = 0;

    if (!player) {
        player = player_init(&client->game);
        if (!player) return;

        player->uid = packet->uid;
        player->class_index = packet->class_index;
        player->secondary_index = packet->secondary_index;
        player->cosmetics = packet->cosmetics;
        player->cosmetics_v7 = packet->cosmetics_v7;
        player->skins = skins;
        player->skin_paints = paints;
        game_players_add(&client->game, player);
        player_spawn(player);
    } else if (player->active && look_same && (!player->mesh || player->render_you == render_you)) {
        // players.add runs player.init on every spawn: a player alive already with the same look keeps
        // its loadout and meshes, but its look feel (recoilAnim(Y), landBobY, leanAnim*, aimVal,
        // crouchVal) starts from rest like any spawn's.
        player_reset_feel(player);
        player->aim_val = 0.0f;
        player->crouch_val = 0.0f;
        player_update_height(player);
        // ...and generateMeshes again (players.add :195119): a v10.0.3 class model showing a "uai" swap goes back to
        // the class's aID, a waiting assetTxt is taken (player_class_model.h); client_player_spawned builds it
        if (player_class_model_spawn_rebuild(player)) client_drop_player_mesh(client, player);
    } else if (!player->active && look_same && player->mesh && player->render_you == render_you &&
               !player_class_model_spawn_rebuild(player) && player->loadout_size <= 8) {
        // Respawn with an intact mesh and identical look: run player_spawn() to reset timers and
        // loadout, and keep the mesh unless the mode or Prop Hunt changed the loadout or prop.
        const int old_loadout_size = player->loadout_size;
        int old_loadout[8];
        memcpy(old_loadout, player->loadout, (size_t) old_loadout_size * sizeof(int));
        const int old_prop_id = player->prop_id;
        player_spawn(player);
        if (player->loadout && player->loadout_size == old_loadout_size &&
            memcmp(player->loadout, old_loadout, (size_t) old_loadout_size * sizeof(int)) == 0 &&
            player->prop_id == old_prop_id) {
            reused_mesh = 1;
        } else {
            // Drop with the old arm count because player_meshes_fini() indexes arms by loadout_size.
            const int new_loadout_size = player->loadout_size;
            player->loadout_size = old_loadout_size;
            client_drop_player_mesh(client, player);
            player->loadout_size = new_loadout_size;
        }
    } else {
        client_drop_player_mesh(client, player); // respawn: fresh loadout, timers and meshes
        player->class_index = packet->class_index;
        player->secondary_index = packet->secondary_index;
        player->cosmetics = packet->cosmetics;
        player->cosmetics_v7 = packet->cosmetics_v7; // WP-F: SPAWN V4 (shorter: none)
        player->skins = skins;
        player->skin_paints = paints;
        player_spawn(player);
    }

    snprintf(player->name, sizeof(player->name), "%.*s", (int) sizeof(packet->name) - 1, packet->name);
    player->active = packet->active;
    player->team = packet->team;
    player->attach_index = packet->attach_index; // WP-C: SPAWN V3 attachIndex / headMlt (V2: 0 / 1)
    player->head_mlt = packet->head_mlt;
    player->health = packet->health;
    player->max_health = packet->max_health;
    player->position.x = packet->position[0];
    player->position.y = packet->position[1];
    player->position.z = packet->position[2];
    player->last_position = player->position;
    player->direction.x = packet->direction[0];
    player->direction.y = packet->direction[1];

    player->interpolate = 0; // players.js forcePos(): the first state after a spawn snaps
    player->force_pos = 1;
    // players.add: the player's init clears latestData (deob-10.0.3.js:190610) and the "0" handler hides every other
    // player until a "k" has it (:258188-258189). Only with a server that marks its syncs (NET_EXT_PLAYER_SYNC): without
    // the marker nothing would hide it again, so nothing hides it at all.
    player->sync_seen = 0;
    player->sync_hidden = (unsigned char) (client->net_player_sync && !packet->is_you);
    if (reused_mesh) {
        player_swap_weapon(player, player->loadout_index, 1, 1, 1);
        player_update_meshes(player, 0);
    }
    client_player_spawned(client, player, packet->is_you);
}

// players.js forcePos() (index.js resetGameSessionState on "start": our spawn, spectating):
// the server sends no player positions while we are dead or in the menu (net.c
// net_broadcast_states_tick), so every remote player snaps to its next STATE instead of
// gliding from where it was when we died.
void client_force_player_positions(Client *client) {
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (player && player != client->me) player->force_pos = 1;
    }
}

// players.hideAll() (deob-10.0.3.js:194883-194894), the first thing v10's "k" handler does (:258582): every active
// player gets forcePos unless the previous sync had it, loses latestData, and every other one is hidden; the sync's
// list shows its players again at once. A player the previous sync left out stays hidden and snaps when one has it.
// Deliberate: v10 handles one "k" whole, while our STATEs of one sync may reach two frames (UDP: a datagram a packet;
// the official link queues them one by one). Hiding everyone at the marker would blink every player for that frame,
// so the marker settles the sync before it instead: a player it never had is hidden now (one send interval later
// than v10) and snaps when it comes back; a STATE shows its player at once (client_apply_state). The first marker of
// a server only starts the count.
void client_players_hide_all(Client *client) {
    const int first = !client->net_player_sync;
    client->net_player_sync = 1;
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (!player || !player->active) continue;
        if (player != client->me && !first && !player->sync_seen) {
            player->force_pos = 1; // forcePos = !latestData
            player->sync_hidden = 1;
        }
        player->sync_seen = 0;
    }
}

// A player just (re)spawned in client->game (SPAWN above, or a bot of the client's own game):
// its meshes, and for us the in-game state.
void client_player_spawned(Client *client, Player *player, const int is_you) {
    if (is_you) {
        client->me = player;
        player->is_you = 1;
        client_recon_reset(client); // "start" -> CONTROLS.reset(): tmpInpts emptied, isn = 0
        // CONTROLS.reset(!detachedCam) + io_addPlayers (v7.1.4 index.js:17198 / 14680-14683, v10
        // v10.js:218714 / 220059): the camera looks along the spawn's yaw (xDire), pitch yDire = 0
        // (player.init), never the last life's look; the death chase target (CONTROLS.target) and
        // the third-person camera's distance start over too. Camera shake is not reset (rotateCam
        // re-applies RENDER.shakeX/Y every frame).
        client_look_reset();
        menu_view_reset();
        third_person_on_spawn();
        class_camera_on_spawn(); // player.camChase = null
        client_force_player_positions(client);
        // Our prediction copy has to slide like the server's player (v3.1.1 reads it back from
        // the spawn data, index.js serverSetting.slidCont); the offline sandbox server too.
        player->slid_cont = ui_controls_settings()->slid_cont ? 1 : 0;
        client_add_player_mesh(client, player, 1);

        // Our (re)spawn: in the game again, death card down (UI.toggleGameUI(true)).
        client->in_game = 1;
        client->spawn_requested = 0;
        client->net_death_time = 0.0;
        client->net_death_menu_pending = 0;
        hud_ui_hide_death(client);
        hud_popups_on_spawn(); // "start": medal queue cleared, overlay.reset()
        spectate_end(client); // playing again ("start" with spectating = false)
        client_event_objects_on_start(client, 0); // "start": the EVENT prefab's meshes for event 3 (event_objects.c)
        // startGame(): UI.toggleMenu(false) -- e.g. the next round respawning everyone who
        // played while INIT had brought the menu back.
        if (html_ui_available() && html_ui_is_menu_open()) client_set_menu_open(client, 0);
    } else {
        client_add_player_mesh(client, player, 0);
    }
    ks_client_player_spawned(client, player); // KrunkScript onPlayerSpawn (index.js:14700)
}

// LEAVE (Krunker "2"): the player disconnected; forget it entirely.
static void client_remove_player(Client *client, const int uid) {
    player_pose_forget(uid); // players.remove deletes pendingPoses[sid] first (deob-10.0.5.js:174098)
    for (size_t i = 0; i < client->game.player_count; i++) {
        Player *player = client->game.players[i];
        if (!player || player->uid != uid) continue;

        if (player == client->me) return; // never drop ourselves; INIT resets the session

        client_drop_player_mesh(client, player);
        free(player->loadout);
        free(player->ammo);
        free(player->reloads);
        free(player->input_queue);
        free(player);

        memmove(&client->game.players[i], &client->game.players[i + 1], (client->game.player_count - i - 1) * sizeof(Player *));
        client->game.player_count--;
        return;
    }
}

void client_apply_state(Client *client, const NetStatePacket *packet, const int version) {
    Player *player = client_find_player(client, packet->uid);
    if (!player) return;

    // Our own player is predicted; the server corrects it with RECON ("l", net/recon.c) only.
    if (player == client->me) return;

    // index.js updatePlayerPositions ("k"): with forcePos the state snaps, otherwise the packet is
    // the target (position, look, step value) that players.js update() reaches in
    // (1000 / sendRateA) * interpolation ms (net_player_apply_state).
    // This sync has it: drawn again, latestData (deob-10.0.3.js:258592-258599; hidden by client_players_hide_all)
    player->sync_seen = 1;
    player->sync_hidden = 0;
    player->send_rate = (float) game_network_data(&client->game)->send_hz; // WP-E: the round's networkData (sendRateA)
    net_player_apply_state(player, packet, version);
}

void client_send_cycle_packet(Client *client) {
    client_net_send(client, NET_PACKET_CYCLE, NULL, 0); // io_cycle (offline: the sandbox server's)
}

// Krunker Strike: a direct native server advertises its product flavor in INIT (shared.h); a client
// of a different flavor refuses the server with a clear message instead of silently mixing, the
// mirror of the server's HELLO refusal. Returns 1 (and disconnects) when refused. The official
// krunker.io bridge and offline play are never refused: their INIT carries our own flavor by
// construction (krunker_link emits base; offline is this same process).
static int client_refuse_wrong_flavor(Client *client, const NetInitPacket *init) {
    if (client->offline || client->replay || krunker_net_active()) return 0;
    const GameFlavor server_flavor = (GameFlavor) NET_WIRE_FLAVOR(init->ruleset);
    if (server_flavor == flavor_get()) return 0;
    char msg[sizeof(((NetErrorPacket *) 0)->message)];
    snprintf(msg, sizeof(msg), "This server runs %s, not %s", flavor_display_name(server_flavor),
             flavor_display_name(flavor_get()));
    printf("[client] refusing server: flavor mismatch (server %u, client %s)\n",
           (unsigned int) server_flavor, flavor_key(flavor_get()));
    fflush(stdout);
    client_net_disconnect(client, msg, NET_ERROR_CODE_FLAVOR);
    return 1;
}

// INIT: a new session or round on map init->map_index (already resolved to the
// client's own map list by client_map_prepare_init).
void client_apply_init(Client *client, const NetInitPacket *init) {
    // the custom game's id of the map this INIT names ("" for every map but an official custom game's)
    snprintf(client->custom_game_id, sizeof(client->custom_game_id), "%s", client_custom_game_id_of(client, init->map_index));
    client->net_ent_size = net_ent_size_for(init->major, init->minor, init->patch);
    client->net_server_minor = init->major == NET_PROTOCOL_MAJOR ? init->minor : 0; // WP-B packet gate
    client->net_client_id = init->client_id;
    client->net_server_patch = init->major == NET_PROTOCOL_MAJOR ? init->patch : 0; // WP-C (ENT V8)
    client->net_player_sync = 0; // the server's next player sync says again whether it marks them (NET_EXT_PLAYER_SYNC)
    social_reset_server(); // WP-E part 2b: v7 social packets after the server's NET_PACKET_SOCIAL_V7
    object_manager_ui_reset(); // KrunkNative Object Manager: this server's caps are asked again
    const int same_map = client->map_loaded && client->game.map && client->game.maps &&
                         init->map_index >= 0 && (size_t) init->map_index < client->game.map_count &&
                         client->game.map->raw_data == client->game.maps[init->map_index];
    if (client->map_loaded && !same_map) client_unload_map(client);
    else if (same_map) hud_gui_clear(); // map "gui" elements reset for the new round; rebuilt on next hud_gui_update
    entities_reset(); // its entities / runtime blocks went with the old map (entities.c)
    client_clear_players(client);
    client_game_events_reset(client); // next round: end screen down, fresh clock
    ranked_ui_on_init(client);        // a ranked match's first INIT: "joinedRank" (ranked_ui.c)

    game_config_on_init(&client->game); // WP-E: no GAME_CONFIG before this INIT (older server): the defaults
    lobby_vote_reset();                 // WP-E: the end screen's vote cards go
    // INIT carries the Krunker mode id (modes.js index), not a rotation index
    client->game.is_ranked = 0; // the server's NET_EXT_KN_RANKED_MATCH follows this INIT (game_events.c)
    client->game.event_index = 0; // its NET_EXT_INIT_EVENT too (a server without it plays no event)
    game_init(&client->game, init->map_index, game_mode_index_for(&client->game, init->mode_index), 0);
    if (client->game.ready && client->game.map) map_mark_built(client->game.map->raw_data); // didLoad (client_init_begin)
    mod_pack_map_loaded(client->game.map ? client->game.map->raw_data : NULL); // the map's modURL resource pack
    if (same_map && client->game.ready && client->game.map) {
        client_reload_same_map(client);
    } else if (same_map) {
        client_unload_map(client); // game_init failed (e.g. invalid mode): drop the kept map
    } else {
        client_load_map(client);
    }
    client->map_loaded = client->game.ready;
    // KrunkScript: the map's client script, reloaded every INIT, then start(); script packets
    // only exist on servers of protocol minor >= NET_PROTOCOL_MINOR_V7
    ks_client_round(client, init->major == NET_PROTOCOL_MAJOR ? init->minor : 0);
    hud_ui_on_init(client); // the HUD per the new round's state, the comp lobby's menu or the default one
}

// ---- INIT: the card first, then the load (deob-10.0.7.js:226141-226171)
// Krunker begins the loading card at the INIT, then builds the map at once only when that map was loaded before in the
// session (didLoad); otherwise it first fetches it (getMap(...).then), so the page paints the card, or the boot curtain
// on the session's first load, before the build. KN builds in the frame that receives the INIT, so the first load (an
// instant offline / direct-connect INIT at startup included) presented nothing until the whole load frame ended: the
// blank window. client_init_begin follows Krunker's rule: a map not built this session holds its INIT (and every
// map-bound packet after it: client_map_hold's queue, as for a streamed map) until one frame has been presented with
// the page up, then client_init_defer_tick applies it. KRUNKNATIVE_INIT_DEFER=0 applies every INIT at once (A/B).
#define INIT_DEFER_PAGE_WAIT 3.0 // seconds a held INIT waits for the page (an HTML-less build waits for one frame only)
#define INIT_BUILT_MAX 128       // maps remembered as built (the client's map list entries, by pointer)

static const cJSON *g_built_maps[INIT_BUILT_MAX];
static int g_built_map_count;
static int g_init_held;                   // client_init_begin holds an INIT in client->net_map_init
static unsigned long g_init_held_frame;   // g_frames_presented when it was held
static double g_init_held_at;
static unsigned g_init_held_session;      // client->net_session_seq when it was held

static int map_built_before(const cJSON *map) {
    for (int i = 0; i < g_built_map_count; i++) if (g_built_maps[i] == map) return 1;
    return 0;
}

static void map_mark_built(const cJSON *map) {
    if (!map || map_built_before(map)) return;
    if (g_built_map_count < INIT_BUILT_MAX) g_built_maps[g_built_map_count++] = map;
}

static int init_defer_enabled(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("KRUNKNATIVE_INIT_DEFER");
        v = !(e && !strcmp(e, "0"));
#ifdef __EMSCRIPTEN__
        if (v) {
            const int fast = EM_ASM_INT({
                try {
                    var q = new URLSearchParams(location.search);
                    var a = q.get('kn_autoplay');
                    var p = q.get('kn_pov');
                    var f = q.get('kn_fast_boot');
                    return (a && a !== '0' && a !== 'false') ||
                           (p && p !== '0' && p !== 'false') ||
                           (f && f !== '0' && f !== 'false') ? 1 : 0;
                } catch (e) { return 0; }
            });
            if (fast) v = 0;
        }
#endif
    }
    return v;
}

static void client_init_begin(Client *client, const NetInitPacket *init) {
    hud_ui_map_loading_begin_init(client, init->map_index, init->mode_index); // :226146-226165, before the load
    const int named = init->map_index >= 0 && (size_t) init->map_index < client->game.map_count && client->game.maps;
    if (!init_defer_enabled() || client->net_map_wait || (named && map_built_before(client->game.maps[init->map_index]))) {
        client_apply_init(client, init); // didLoad: the build follows in the same frame (:226166)
        return;
    }
    client->net_map_init = *init;
    client->net_map_wait = 1; // client_map_hold queues what follows
    client->net_map_wait_since = glfwGetTime();
    client->net_map_ready = 0;
    g_init_held = 1;
    g_init_held_frame = g_frames_presented;
    g_init_held_at = glfwGetTime();
    pthread_mutex_lock(&client->net_lock);
    g_init_held_session = client->net_session_seq;
    pthread_mutex_unlock(&client->net_lock);
}

// client_tick_net, before the frame's packets: a held INIT is applied once a frame has been presented since it came
// (and the page is up, or INIT_DEFER_PAGE_WAIT has passed), then what waited for it is replayed in order.
static void client_handle_net_packet(Client *client, const NetPacket *packet);
static void client_init_defer_tick(Client *client) {
    if (!g_init_held) return;
    if (!client->net_map_wait) { // the hold ended elsewhere (client_map_hold's timeout applied it)
        g_init_held = 0;
        return;
    }
    pthread_mutex_lock(&client->net_lock);
    const unsigned session = client->net_session_seq;
    pthread_mutex_unlock(&client->net_lock);
    if (session != g_init_held_session) { // another session connected meanwhile: its own INIT follows, this one is stale
        g_init_held = 0;
        client->net_map_wait = 0;
        free(client->net_map_held);
        client->net_map_held = NULL;
        client->net_map_held_count = 0;
        return;
    }
    if (g_frames_presented == g_init_held_frame) return;
    const int page_up = !html_ui_available() || html_ui_is_ready();
    if (!page_up && glfwGetTime() - g_init_held_at < INIT_DEFER_PAGE_WAIT) return;
    g_init_held = 0;
    client->net_map_wait = 0;
    client->net_map_ready = 1;
    NetInitPacket init;
    NetPacket *held = NULL;
    size_t held_count = 0;
    if (!client_map_take_ready(client, &init, &held, &held_count)) return;
    printf("[init] held %.0f ms (%lu frame(s) presented) before the map load, %zu packet(s) waited\n",
           (glfwGetTime() - g_init_held_at) * 1000.0, g_frames_presented - g_init_held_frame, held_count);
    client_apply_init(client, &init);
    for (size_t i = 0; i < held_count; i++) client_handle_net_packet(client, &held[i]);
    free(held);
    if (client->offline && !client->game.ready) { // offline_begin's check, for the INIT it left held
        fprintf(stderr, "offline: could not load a map\n");
        local_game_stop(client);
    }
}

// A frame drawn outside client_frame (client_bin --render-scenario's scenario_frame): a held INIT
// waits for one, so without this the scenario's INIT stays held until MAP_WAIT_TIMEOUT (20 s).
void client_frame_presented(void) {
    g_frames_presented++;
}

int client_init_pending(const Client *client) {
    return g_init_held && client->net_map_wait;
}

static void client_handle_net_packet(Client *client, const NetPacket *packet) {
    // While the server streams a map we do not have, everything after its INIT
    // waits (spawns, states, events all refer to that map).
    if (client_map_hold(client, packet)) return;

    switch (packet->type) {
        case NET_PACKET_INIT: {
            NetInitPacket init;
            if (!net_packet_read_init(&init, packet)) break;
            if (client_refuse_wrong_flavor(client, &init)) break; // Krunker Strike: a cross-flavor server
            // the first INIT of another session: the game before it was left (a switch whose status
            // the menu never saw: a quick reconnect overwrote it)
            static unsigned last_session_seq;
            pthread_mutex_lock(&client->net_lock);
            const unsigned session = client->net_session_seq;
            pthread_mutex_unlock(&client->net_lock);
            if (session != last_session_seq && !client->offline && !client->replay) client_leave_game(client);
            last_session_seq = session;
            menu_idle_reset(); // v7 io_init: CONTROLS.idleTimer = 0 (a map change restarts the menu idle kick)
            if (client_map_prepare_init(client, &init)) client_init_begin(client, &init);
            break;
        }
        case NET_PACKET_SPAWN: {
            NetSpawnPacket spawn;
            if (!client->game.ready || !net_packet_read_spawn(&spawn, packet)) break;
            client_apply_spawn(client, &spawn);
            spectate_on_player_spawn(client, spawn.uid); // WP-E: a focused player is followed again
            menu_rerender_if_open(23);                   // a new player's row in the Player List
            break;
        }
        case NET_PACKET_SKINS: { // V1 (16 bytes) or V2 (40, patch 6): both are read
            NetSkinsPacketV2 skins;
            if (!net_packet_read_skins(&skins, packet->payload, packet->length)) break;
            client_apply_skins(&skins);
            break;
        }
        case NET_PACKET_STATE: {
            NetStatePacket state; // V1 (57 bytes, servers before 1.4.5) or V2 (79): never dropped for its size
            const int version = net_packet_read_state(&state, packet->payload, packet->length);
            if (!version || !client->game.ready) break;
            client_apply_state(client, &state, version);
            break;
        }
        case NET_PACKET_STATE_DELTA: {
            if (!client->game.ready || packet->length < 2) break;
            const uint8_t flags = packet->payload[0];
            const uint8_t count = packet->payload[1];
            if (flags & NET_SD_FRAME_START) client_players_hide_all(client);
            size_t off = 2;
            for (uint8_t i = 0; i < count; i++) {
                int32_t uid = 0;
                uint16_t mask = 0;
                if (!net_state_delta_decode_header(packet->payload, packet->length, &off, &uid, &mask)) break;
                Player *player = client_find_player(client, uid);
                if (!player || player == client->me) {
                    if (!net_state_delta_decode_fields(packet->payload, packet->length, &off, mask, NULL)) break;
                    continue;
                }
                NetStatePacket state;
                net_packet_from_player(&state, player);
                if (!net_state_delta_decode_fields(packet->payload, packet->length, &off, mask, &state)) break;
                client_apply_state(client, &state, NET_STATE_V2);
            }
            break;
        }
        case NET_PACKET_RECON: {
            NetReconPacket recon; // V1 (1.3.0 servers, net-bridge) keeps our own v7 movement locks
            if (!client->game.ready || !net_packet_read_recon(&recon, packet, client->me)) break;
            client_recon_apply(client, &recon);
            break;
        }
        case NET_PACKET_LEAVE: {
            if (packet->length != sizeof(NetLeavePacket)) break;

            NetLeavePacket leave;
            memcpy(&leave, packet->payload, sizeof(leave));
            spectate_on_player_leave(leave.uid); // WP-E: the focused player left
            client_remove_player(client, leave.uid);
            menu_rerender_if_open(23);           // the Player List drops the row (KN: v10 has no leave refresh)
            break;
        }
        default:
            client_handle_game_packet(client, packet); // chat, kills, hits, score, round, ping, maps (net/game_events.c)
            break;
    }

    // A streamed map just completed: start its INIT, then replay what waited for it.
    NetInitPacket init;
    NetPacket *held = NULL;
    size_t held_count = 0;

    if (client_map_take_ready(client, &init, &held, &held_count)) {
        client_apply_init(client, &init);
        for (size_t i = 0; i < held_count; i++) client_handle_net_packet(client, &held[i]);
        free(held);
    }
}

void client_tick_net(Client *client) {
    client_init_defer_tick(client); // a held INIT first: the packets after it were queued behind it
    pthread_mutex_lock(&client->net_lock);

    const size_t packet_count = client->net_packet_count;
    NetPacket *packets = client->net_packets;
    const size_t packets_cap = client->net_packets_cap;

    if (packet_count > 0) {
        client->net_packets = g_net_drain_buf;
        client->net_packets_cap = g_net_drain_cap;
        client->net_packet_count = 0;
        g_net_drain_buf = packets;
        g_net_drain_cap = packets_cap;
    }

    pthread_mutex_unlock(&client->net_lock);

    for (size_t i = 0; i < packet_count; i++) {
        if (!client_recon_delay_inbound(client, &packets[i])) client_handle_net_packet(client, &packets[i]);
    }
    client_recon_drain_delayed(client, client_handle_net_packet); // KRUNKNATIVE_NET_DELAY_MS (off by default)
}

// The framebuffer size resize_viewport() last applied to the viewport, the HTML layout and the
// headless pbuffer (0x0: not yet). client_sync_window_size() compares it with the window's.
static int g_applied_fb_width, g_applied_fb_height;

void resize_viewport(GLFWwindow *window, const int width, const int height) {
    if (headless_current_window() != window) return;
    headless_resize(width, height); // headless: the pbuffer follows the null-platform window
    glViewport(0, 0, width, height);
    html_ui_resize(width, height);
    g_applied_fb_width = width;
    g_applied_fb_height = height;

    static int log = -1; // KRUNKNATIVE_RESIZE_LOG=1: what each resize applied (client/tests/resize_early_e2e.py)
    if (log < 0) {
        const char *env = getenv("KRUNKNATIVE_RESIZE_LOG");
        log = env && *env && strcmp(env, "0") != 0;
    }
    if (log) {
        GLint viewport[4] = {0};
        float page_width = 0.0f, page_height = 0.0f;
        glGetIntegerv(GL_VIEWPORT, viewport);
        html_dom_viewport(&page_width, &page_height, NULL);
        fprintf(stderr, "[resize] %dx%d viewport %dx%d page %.0fx%.0f\n", width, height, viewport[2], viewport[3], page_width, page_height);
    }
}

// Window size changes are applied idempotently, not only on GLFW's framebuffer-size event: every
// frame compares the framebuffer size with the size resize_viewport() last applied. An event that
// never came or came with a stale size (a synthetic ConfigureNotify) left the viewport, the HTML
// layout and the headless pbuffer at the old size until the next resize ("resizing the window
// before it loads the game"), and a resize while startup blocks the loop drew the first frame at
// the old size (events wait for its glfwPollEvents). The camera aspect comes from the viewport
// (scene.c); the scene / frame targets query the size every frame.
// The installed callback is called, so a hub/editor/viewer page (app_mode.c) hears it too.
static void client_sync_window_size(Client *client) {
    int width = 0, height = 0;
    glfwGetFramebufferSize(client->window, &width, &height);
    if (width <= 0 || height <= 0) return; // minimized: keep the last size
    if (width == g_applied_fb_width && height == g_applied_fb_height) return;

    const GLFWframebuffersizefun callback = glfwSetFramebufferSizeCallback(client->window, NULL);
    glfwSetFramebufferSizeCallback(client->window, callback);
    if (callback) callback(client->window, width, height);
    else resize_viewport(client->window, width, height);
}

// The HTML layer works in framebuffer pixels; GLFW reports cursor positions in
// window coordinates, which differ on HiDPI displays.
static void html_cursor_scale(GLFWwindow *window, double *x, double *y) {
    int window_width, window_height, fb_width, fb_height;
    glfwGetWindowSize(window, &window_width, &window_height);
    glfwGetFramebufferSize(window, &fb_width, &fb_height);

    if (window_width > 0 && window_height > 0) {
        *x *= (double) fb_width / window_width;
        *y *= (double) fb_height / window_height;
    }
}

// Framebuffer px -> the page's CSS px (html_dom_viewport's devicePixelRatio: the Krunker Strike
// page is laid out on a phone-sized viewport, strike_ui.c), what strike_touch.c's hit tests take.
static void html_css_point(double *x, double *y) {
    float vw, vh, dpr = 1.0f;
    html_dom_viewport(&vw, &vh, &dpr);
    if (dpr > 0.0f) {
        *x /= dpr;
        *y /= dpr;
    }
}

// Krunker Strike's Customize Controls drag (strike_touch.c) takes the page's CSS px: framebuffer px over
// the page's devicePixelRatio (1 unless the page is laid out on a smaller viewport).
static int strike_customize_mouse(const int phase, double x, double y) {
    float vw = 0.0f, vh = 0.0f, dpr = 1.0f;
    html_dom_viewport(&vw, &vh, &dpr);
    if (dpr > 0.0f) {
        x /= dpr;
        y /= dpr;
    }
    return strike_touch_customize_pointer(phase, (float) x, (float) y);
}

// The page takes pointer input while the menu is open, the developer console is on screen or the
// end-screen results are up. The console counts on its own: Click to Play closes the menu behind an
// open console (the pointer stays free for it, pointer_lock.h), and its clicks must still reach its modal.
static int html_pointer_input(void) {
    // Krunker Strike: a screen over the game takes the pointer; in game the page has none
    if (strike_ui_active()) return strike_ui_pointer_to_page();
    // ks_client_pointer_free: KrunkScript INPUTS.unlockMouse / freeMouse (clicks reach script DIVs)
    // krunker_captcha_needs_player: the security challenge's modal, also over a game with the menu closed
    return html_ui_is_menu_open() || ui_console_shown() || hud_ui_end_screen_interactive() || ks_client_pointer_free() ||
           krunker_captcha_needs_player();
}

// mouseFlick / flickClamp natively (v10.js:202374 CONTROLS: per mouse event, `if (!mouseSkipFix ||
// (dx < flickClamp && dx > -flickClamp)) lastDX = dx; sumX += lastDX`, the same for y): the frame's look
// is the cursor's travel, plus `fix`, the replaced events' (last accepted - own) deltas.
static struct {
    int primed;
    double prev_x, prev_y, last_dx, last_dy, fix_x, fix_y;
} g_flick;

static void mouse_flick_event(const double x, const double y) {
    const double dx = x - g_flick.prev_x, dy = y - g_flick.prev_y;
    const int primed = g_flick.primed;
    g_flick.prev_x = x, g_flick.prev_y = y, g_flick.primed = 1;
    if (!primed || html_pointer_input()) return; // the page has the mouse: no look to correct
    const UiInputSettings *in = ui_controls_settings();
    const double clamp = in->flick_clamp;
    if (!in->mouse_flick || (dx < clamp && dx > -clamp)) g_flick.last_dx = dx;
    else g_flick.fix_x += g_flick.last_dx - dx;
    if (!in->mouse_flick || (dy < clamp && dy > -clamp)) g_flick.last_dy = dy;
    else g_flick.fix_y += g_flick.last_dy - dy;
}

void client_mouse_settings_changed(void) {
    const UiInputSettings *in = ui_controls_settings();
#ifdef __EMSCRIPTEN__
    EM_ASM({ var m = Module.knMouse || (Module.knMouse = {}); m.flick = $0; m.clamp = $1; }, in->mouse_flick, in->flick_clamp);
#else
    (void) in;
#endif
    client_settings_apply_raw_mouse(); // m.raw on the web and GLFW raw motion natively: the controls' Raw Mouse Input
}

// The challenge drawn in the game UI (kn_webview.h) takes the widget's keys and clicks first: the GLFW keys
// it forwards (0 = none; Escape stays the menu's) and GTK's button numbers (1 left, 2 middle, 3 right).
static int captcha_inline_key(const int key) {
    switch (key) {
        case GLFW_KEY_TAB: return KN_WEBVIEW_KEY_TAB;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER: return KN_WEBVIEW_KEY_ENTER;
        case GLFW_KEY_SPACE: return KN_WEBVIEW_KEY_SPACE;
        case GLFW_KEY_BACKSPACE: return KN_WEBVIEW_KEY_BACKSPACE;
        case GLFW_KEY_DELETE: return KN_WEBVIEW_KEY_DELETE;
        case GLFW_KEY_LEFT: return KN_WEBVIEW_KEY_LEFT;
        case GLFW_KEY_RIGHT: return KN_WEBVIEW_KEY_RIGHT;
        case GLFW_KEY_UP: return KN_WEBVIEW_KEY_UP;
        case GLFW_KEY_DOWN: return KN_WEBVIEW_KEY_DOWN;
        case GLFW_KEY_HOME: return KN_WEBVIEW_KEY_HOME;
        case GLFW_KEY_END: return KN_WEBVIEW_KEY_END;
        default: return KN_WEBVIEW_KEY_NONE;
    }
}

static int captcha_inline_button(const int glfw_button) {
    return glfw_button == GLFW_MOUSE_BUTTON_LEFT ? 1 : glfw_button == GLFW_MOUSE_BUTTON_RIGHT ? 3 : glfw_button == GLFW_MOUSE_BUTTON_MIDDLE ? 2 : 0;
}

static void cursor_pos_callback(GLFWwindow *window, double x, double y) {
    if (!kn_sdk_client_get_input_focus()) return;
    ks_client_cursor(glfwGetWindowUserPointer(window), x, y); // KrunkScript INPUTS.mousePos / mouseMovement
    mouse_flick_event(x, y);
    // KRUNKNATIVE_MOBILE: a drag of the mouse touch (ui_mobile.c). Krunker Strike has its own
    // touch controls (strike_touch.c, below) and no #mobileUI, so the mouse stays theirs.
    if (ui_mobile_active() && !strike_ui_active()) {
        double mx = x, my = y;
        html_cursor_scale(window, &mx, &my);
        if (ui_mobile_mouse(UI_TOUCH_MOVE, (float) mx, (float) my)) return;
    }
    if (!html_pointer_input()) {
        if (strike_touch_layer()) { // Krunker Strike on a phone: a finger dragging over the touch controls
            html_cursor_scale(window, &x, &y);
            html_css_point(&x, &y);
            strike_touch_mouse_move(glfwGetWindowUserPointer(window), (float) x, (float) y);
        }
        return;
    }
    html_cursor_scale(window, &x, &y);
    if (strike_ui_active() && strike_customize_mouse(1, x, y)) return; // a Customize Controls drag
    if (ui_console_mouse(-1, x, y, 0)) return; // dev console titlebar drag / grip resize
    if (krunker_captcha_inline_pointer(KN_WEBVIEW_POINTER_MOVE, x, y, 0)) return; // the challenge in the game UI
    double cx = x, cy = y;
    html_css_point(&cx, &cy);
    if (viewer_embed_pointer(0, cx, cy)) return; // a drag in a showcase iframe (its orbit, the Skin Manager's tools)
    html_ui_mouse_move(x, y);
}

static void mouse_button_callback(GLFWwindow *window, const int button, const int action, const int mods) {
    if (!kn_sdk_client_get_input_focus()) return;
    Client *client = glfwGetWindowUserPointer(window);
    if (ks_client_mouse_button(client, button, action)) return; // KrunkScript onMouseClick / onMouseUp, re-lock after unlockMouse
    if (!html_pointer_input() && strike_touch_layer()) {
        // Krunker Strike on a phone: the left button is a finger on the touch controls (strike_touch.c),
        // never a desktop shot / aim
        double tx, ty;
        glfwGetCursorPos(window, &tx, &ty);
        html_cursor_scale(window, &tx, &ty);
        html_css_point(&tx, &ty);
        strike_touch_mouse_button(client, button, action, (float) tx, (float) ty);
        return;
    }
    if (!html_pointer_input() && strike_ui_active() && button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        // Krunker Strike on a desktop: the in-game HUD's own buttons (the kill card's Spectate, the spectate
        // panel) take the click; any other press is the game's shot / aim below
        double tx, ty;
        glfwGetCursorPos(window, &tx, &ty);
        html_cursor_scale(window, &tx, &ty);
        html_css_point(&tx, &ty);
        if (strike_hud_pointer((float) tx, (float) ty)) return;
    }
    if (ui_mobile_active() && !strike_ui_active() && button == GLFW_MOUSE_BUTTON_LEFT && action != GLFW_REPEAT) { // the touch controls' mouse touch
        double mx, my;
        glfwGetCursorPos(window, &mx, &my);
        html_cursor_scale(window, &mx, &my);
        if (ui_mobile_mouse(action == GLFW_PRESS ? UI_TOUCH_START : UI_TOUCH_END, (float) mx, (float) my)) return;
    }
    if (!html_pointer_input()) {
        // Krunker Strike on a desktop: a press is the tutorial's tap too (strike_ftue_controls.c), the game gets it
        if (action == GLFW_PRESS && strike_ui_active() && !strike_touch_layer()) strike_ftue_controls_desktop_press();
        // CONTROLS mousedown with the controls off (a free end title): toggle(true), no shot
        if (action == GLFW_PRESS && client_pointer_click(client)) return;
        // In game: Krunker's canvas mousedown/mouseup (left shoots, right aims, the
        // other buttons are bindable keys M2/M4/M5), sampled by client_tick_game.
        ui_controls_mouse_event(client, button, action, 1);
        return;
    }
    if (ui_controls_mouse_event(client, button, action, 0)) return; // "Press any Key" capture

    double x, y;
    glfwGetCursorPos(window, &x, &y);
    html_cursor_scale(window, &x, &y);
    // Customize Controls: the left button is a finger dragging a control (a5's touch handlers)
    if (strike_ui_active() && button == GLFW_MOUSE_BUTTON_LEFT && action != GLFW_REPEAT &&
        strike_customize_mouse(action == GLFW_PRESS ? 0 : 2, x, y)) return;
    if (button == GLFW_MOUSE_BUTTON_LEFT && ui_console_mouse(action, x, y, 0)) return; // dev console modal + mod bind rows
    if (action == GLFW_PRESS || action == GLFW_RELEASE) { // the challenge in the game UI (krunker_captcha.h)
        const int kind = action == GLFW_PRESS ? KN_WEBVIEW_POINTER_PRESS : KN_WEBVIEW_POINTER_RELEASE;
        if (krunker_captcha_inline_pointer(kind, x, y, captcha_inline_button(button))) return;
    }
    if (button == GLFW_MOUSE_BUTTON_LEFT && (action == GLFW_PRESS || action == GLFW_RELEASE)) { // a showcase iframe's own drag
        double cx = x, cy = y;
        html_css_point(&cx, &cy);
        if (viewer_embed_pointer(action == GLFW_PRESS ? 1 : 2, cx, cy)) return;
    }
    html_ui_mouse_move(x, y);
    html_ui_mouse_button(button, action, mods);
}

void scroll_callback(GLFWwindow *window, const double xoffset, const double yoffset) {
    if (!kn_sdk_client_get_input_focus()) return;
    Client *client = glfwGetWindowUserPointer(window);
    if (html_pointer_input()) {
        if (ui_controls_scroll_event(client, yoffset, 0)) return; // the wheel bound as SCROLL
        html_ui_scroll(xoffset, yoffset);
        return; // menu scrolling must not swap weapons
    }

    if (!client || !yoffset) return;
    ks_client_scroll(client, yoffset); // KrunkScript onMouseScroll
    if (ui_controls_scroll_event(client, yoffset, 1)) return; // a bind uses the wheel: no weapon swap

    if (g_skip_scroll) {
        g_skip_scroll = 0;
        return;
    }
    client->mouse_state.scroll_delta = yoffset > 0.0 ? 1 : -1;
}

// Alt-tab / focus loss in game. In v3.1.1 the browser drops the pointer lock, and the
// pointerlockchange handler (132.js) then runs toggleControlUI(false), which shows the menu,
// and resetKeys(). GLFW keeps GLFW_CURSOR_DISABLED across focus loss, so the native lock
// check (menu_ui.c client_pointer_locked) never sees it: do the same here. On the web the
// browser's own pointer-lock loss already does this (client_menu_tick).
void client_window_focus_lost(Client *client) {
    if (!client || app_mode() != APP_MODE_GAME || SCENARIO_ACTIVE()) return;
    if (!client->mouse_state.locked) return; // menu / end screen: the pointer is already free
    ui_controls_reset_keys();
    if (html_ui_available()) {
        // Over the end screen v7 shows no menu (hideUI: UI.active = false): the title goes on with
        // the pointer free, a click on the game view locks it again (pointer_lock.h).
        if (hud_ui_end_screen_up()) client_pointer_end_free(client);
        else if (!html_ui_is_menu_open()) client_set_menu_open(client, 1);
    } else {
        glfwSetInputMode(client->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL); // no HTML menu: just free the pointer
        client->mouse_state.locked = 0;
    }
}

// The native window's keyboard focus changed: the GLFW focus callback, and the input script's
// blur / focus (input_script.c), which drive the same path.
void client_window_focus_changed(Client *client, const int focused) {
    if (!focused) client_window_focus_lost(client);
#ifndef __EMSCRIPTEN__ // the browser drops its lock itself (pointer_lock.h: `focused` is always 1 there)
    if (client && html_ui_available()) client_pointer_focus(client, focused); // after the menu took the pointer
#endif
}

// Krunker Strike: a screen is up over the game (strike_ui_pointer_to_page) and a page text field
// has the focus: keys and characters go to the page (the menu closed does not route them there)
static int strike_page_typing(void) {
    return strike_ui_active() && !html_ui_is_menu_open() && strike_ui_pointer_to_page() && ui_text_input_focused();
}

static void window_focus_callback(GLFWwindow *window, const int focused) {
    client_window_focus_changed(glfwGetWindowUserPointer(window), focused);
    if (focused) kio_checkout_window_focused(); // back from the browser: a waiting payment reads the account again
}

static void key_callback(GLFWwindow *window, const int key, const int scancode, const int action, const int mods) {
    if (!kn_sdk_client_get_input_focus()) return;
    Client *client = glfwGetWindowUserPointer(window);

#ifndef __EMSCRIPTEN__ // the browser owns fullscreen on the web (and emscripten's GLFW has no monitors)
    // F11: windowed <-> fullscreen, as the browser's F11 in Krunker. An event (not a per-frame poll),
    // so a quick tap is never missed at a low frame rate, and in every state: menu, end screen,
    // death, console and chat included. Reserved: never reaches keybinds or the page.
    if (key == GLFW_KEY_F11) {
        if (action == GLFW_PRESS && client) client_render_toggle_fullscreen(client); // persisted as windowMode
        return;
    }
#endif

    ks_client_key(client, key, scancode, action, mods); // KrunkScript onKeyPress / onKeyUp / onKeyHeld (observes only)

    // the challenge drawn in the game UI takes its widget's keys (Escape is not forwarded: the menu's)
    const int captcha_key = captcha_inline_key(key);
    if (captcha_key && krunker_captcha_inline_key(captcha_key, action)) return;

    // Krunker Strike: a screen over the game with a focused text field (REPORT_PLAYER's comments)
    // takes the keys, as a menu would; the game's binds wait
    if (strike_page_typing()) {
        html_ui_key(key, scancode, action, mods);
        return;
    }

    // Keybinds first (ui_controls.c): the "Press any Key" capture, typing in #chatInput
    // and the bound game keys / hotkeys (chat key, leaderboard, toggles, ...).
    if (ui_controls_key_event(client, key, scancode, action, mods)) return;

#ifndef __EMSCRIPTEN__
    // ESC toggles the menu natively. On the web the page handles ESC itself while
    // the menu is open, and the browser drops pointer lock (detected in
    // client_menu_tick) while in game, so toggling here would double up.
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS && html_ui_available() && client) {
        quick_play_retry_cancel(); // Escape stops a Quick Play search (a retry waiting, or its seek out)
        // Escape does nothing while the game loads: Krunker Strike's loading screen covers the page
        // (its menu too), and a join waits for its INIT, before there is a round for the in-game menu
        // (menu_loading). The normal menu keeps its Escape. Only the game page loads a game.
        const int game_page = app_mode() == APP_MODE_GAME;
        // While the menu is open the page's Escape handling decides (ui_handlers.c:
        // a focused input blurs, an open window closes, otherwise the menu closes),
        // like Krunker's own menu script. main.c only opens the menu.
        if (html_ui_is_menu_open()) {
            if (game_page && strike_loading_up()) return;
            html_ui_key(key, scancode, action, mods);
            return;
        }
        if (game_page && (menu_loading() || !client->game.ready)) return;
        if (hud_ui_end_screen_up()) return; // the end screen keeps precedence (e.g. Escape blurring the chat)
        client_set_menu_open(client, !html_ui_is_menu_open());
        return;
    }
#else
    (void) client;
#endif

    // the security challenge's modal over a game takes the keys too (the challenge's widget, Cancel)
    if (html_ui_is_menu_open() || krunker_captcha_needs_player()) html_ui_key(key, scancode, action, mods);
}

static void char_callback(GLFWwindow *window, const unsigned int codepoint) {
    (void) window;
    if (!kn_sdk_client_get_input_focus()) return;
    if (krunker_captcha_inline_char(codepoint)) return; // the challenge drawn in the game UI: its widget's text
    // the developer console's input takes the typing too once Click to Play has closed the menu behind it
    if (html_ui_is_menu_open() || ui_console_shown() || ui_controls_chat_focused() || krunker_captcha_needs_player() || strike_page_typing()) html_ui_char(codepoint);
}

void client_animate_object_texture(Object *object, const float now) {
    if (!object->mesh || !object->tex_anim) return;

    const Mesh *mesh = object->mesh;
    const TextureAnimation *tex_anim = object->tex_anim;

    if (mesh->material->vtable != &basic_material_vtable) return;

    BasicMaterial *material = (BasicMaterial *) mesh->material;

    if (tex_anim->frames) {
        // v7 render.js loadTexture / frameMats: a sheet of numX = min(10, frames) columns and
        // numY = ceil(frames / 10) rows (0: one row), frame `cur` at offset (cur % numX / numX,
        // (numY - floor(cur / numX) - 1) / numY); frameT 0 keeps the first frame
        const int frames = tex_anim->frames;
        const int columns = frames < 10 ? frames : 10;
        const int rows = frames > 10 ? (frames + 9) / 10 : 0;
        const int frame = tex_anim->frame_time > 0.0f ? (int) (fmodf(now, (float) frames * tex_anim->frame_time) / tex_anim->frame_time) % frames : 0;

        material->texture_repeat.x = 1.0f / (float) columns;
        material->texture_offset.x = (float) (frame % columns);
        if (rows) {
            material->texture_repeat.y = 1.0f / (float) rows;
            material->texture_offset.y = (float) (rows - frame / columns - 1);
        }
    }

    if (tex_anim->move) {
        const float period = 1.0f / tex_anim->move;
        const float progress = fmodf(now, period) / period;

        if (tex_anim->move_direction) material->texture_offset.y = progress;
        else material->texture_offset.x = progress;
    }
}

void client_tick_textures(Client *client, const float now) {
    if (!client->game.map) return;

    for (size_t i = 0; i < client->game.map->object_count; i++) {
        Object *object = client->game.map->objects[i];
        client_animate_object_texture(object, now);
    }
}

void client_enter_game(Client *client) {
    if (!client->game.ready) return;

    // Release an unanswered ENT after 2.5 s so a silent server drop or lost packet
    // never leaves the client stuck unable to spawn or respawn.
    if (client->spawn_requested && glfwGetTime() - client->spawn_requested_at >= 2.5) {
        client->spawn_requested = 0;
        if (!client->me) client->in_game = 0;
    }

    // Spectating (window.Bf5): enterGame acts again only once the Spectate switch is off
    // (`Bf5 && !co`): one plain ENT, and the spectator view stays until our SPAWN.
    const int leave_spectate = spectate_active() && !spectate_requested();
    if (spectate_active() && (!leave_spectate || client->spawn_requested)) return;

    // Respawn after a death: one ENT at a time, not before config.deathDelay. During the
    // round's end phase too: v3.1.1's io_ent spawns the player and sends a late "end"
    // (events_end shows the end screen then); only the end screen itself never re-enters.
    const int respawn = client->in_game && client->me && !client->me->active;
    if (client->in_game && !respawn && !leave_spectate) return;
    if (respawn && (client->spawn_requested || client->net_end_result != INT32_MIN)) return;
    if (respawn && client->net_death_time > 0.0 && client_death_clock(client) < client->net_death_time + client->net_respawn_delay) return;

    client->in_game = 1;

    // The Change Loadout look (ui_loadout_look, the same one the menu's class preview wears; Random
    // resolved to owned items): setClass(classIndex, selectedSecondaryIndex), skin colour + cosmetic
    // items (echoed back in SPAWN), ent[2] / ent[9] weapon + melee skins (SKINS), ent[12] attachIndex
    // (forceAttach ? 0 : the pick) and WP-F ENT V9's ent[15] shoeIndex, [21] petIndex, [26] wristIndex,
    // [30] charms, [31] backIndex, [32] headIndex, [33] playerCardIndex, routed to their v7 slots.
    // NetEntPacket is #pragma pack(1) (shared.h): its PlayerSkins sits at an odd offset, so the
    // look is built in an aligned local and copied in; never hand out pointers to its members.
    // A KrunkNative-only class (the Nettspend) is not playable in an official krunker.io game (game_class_allowed):
    // that spawn is the Triggerman's, as player_spawn falls back on a KrunkNative server. So is a class whose
    // level req the account does not meet there (ui_loadout_class_open; the Triggerman has no minRec).
    const int class_index = game_class_allowed(&client->game, client->menu_class_index) && ui_loadout_class_open(client, client->menu_class_index)
                                ? client->menu_class_index
                                : 0;
    LoadoutLook look;
    ui_loadout_look(class_index, 1, &look);
    NetEntPacket packet = {.class_index = class_index, .secondary_index = look.secondary_index};
    // ent[6] = toggleSpect and ent[15] = slidCont ride after the cosmetics (NET_ENT_PACKET_V4_SIZE).
    packet.spectate = (uint8_t) spectate_requested();
    packet.slid_cont = (uint8_t) (ui_controls_settings()->slid_cont ? 1 : 0); // ent[15] settings.tmp.slidCont ("Requires respawn")
    packet.spray_index = ui_loadout_spray(); // ent[1] selectedSprayIndex
    packet.lag_comp = client_render_settings()->lag_comp; // ent[11] parseFloat(settings.tmp.lagCompensation)
    // WP-C ENT V8 (v7.1.4 io.send("en")): ent[12] attachIndex, ent[7] challengeModeEnabled,
    // ent[19] SETTINGS.tmp.anonMode; ent[22..25] showBadges (cosmetics.c)
    packet.attach_index = look.attach_index;
    packet.chall_mode = (uint8_t) (ui_controls_settings()->chall_mode ? 1 : 0);
    packet.anon_mode = (uint8_t) (client_render_settings()->anon_mode ? 1 : 0);
    packet.cosmetics = look.cosmetics;
    packet.skins = look.skins;
    packet.cosmetics_v7 = look.cosmetics_v7;
    packet.show_badges = client_show_badges();
    // A 1.0 server (INIT minor 0) drops anything longer than V4 without a spawn (no spray / skins),
    // a 1.1 server anything longer than V6 (no lagComp), a 1.3.0 server anything longer than V7
    // (no attachIndex / challMode / anonMode): net_ent_size_for.
    const uint16_t ent_size = client->net_ent_size ? client->net_ent_size : (uint16_t) NET_ENT_PACKET_V4_SIZE;

    pthread_mutex_lock(&client->net_lock);
    const int socket = client->net_socket;
    pthread_mutex_unlock(&client->net_lock);

    if (client->offline || socket >= 0) {
        client->spawn_requested = 1; // SPAWN clears it
        client->spawn_requested_at = glfwGetTime();
        combat_send_streak_slots(client); // WP-B: v7 ENT streakIndexes, ahead of the ENT (1.3+ servers)
        client_send_pc_stat(client);      // WP-E: v7 ENT pcStatIndex, ahead of the ENT (1.3+ servers)
        client_send_look(client);         // official lobbies: ENTER_GAME skinColIndex / hairCol / chatCol / titleIndex
        client_send_skin_copies(client, &look); // v10.0.7 "<copyId>#<index>" slots: the copies the ENT's slots name
        client_net_send(client, NET_PACKET_ENT, &packet, ent_size);
    } else {
        client->in_game = 0;
    }
}

static void client_tick_game(Client*, float, float);

void client_tick(Client *client, const float now, const float delta) {
#ifndef KN_SDK_EMBED
    html_ui_update(); // pumps the HTML engine and runs the bridge handlers (menu/play/...)
#endif
    ui_settings_sync_tick();
    rt_prewarm_tick(); // rtMode > 0: the ray tracing shaders compile on the driver's threads before the first match (rt.h)
#ifndef KN_SDK_EMBED
    backend_frame(client); // brain HTTP / social socket delivery, account header, matchmaker (backend_startup.c)
    if (app_mode_frame(client, now, delta)) return; // hub/editor/viewer page: the game is frozen behind it (app_mode.c)
#endif

    // renderer.setClearColor(map.sky): the clear colour is GL state that other passes
    // overwrite (the HTML engine leaves it at transparent black), so set it every frame
    // before this clear and render_target_begin()'s. Maps without a sky dome (Littletown,
    // Freight, Subzero, ...) show it as the whole sky.
    gpu_timer_frame_begin();
    glClearColor(g_render_lighting.sky_color.x, g_render_lighting.sky_color.y, g_render_lighting.sky_color.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gpu_timer_mark(GPU_PASS_CLEAR);
#ifdef UI_SCENARIO_SUPPORTED
    ui_scenario_draw_background(); // scenario mode: its background replaces the world
#endif

    client_offline_pump(client, delta); // offline: the sandbox server's step on this frame (net/offline.c)
    demo_play_pump(client, delta);      // a K.P.D replay: the demo's packets up to the playhead (net/demo_play.c)
    client_tick_net(client);
#ifdef KN_SDK_EMBED
    client->net_connected = (client->net_status == NET_STATUS_CONNECTED && client->net_session_connected) ? 1 : 0;
#endif
    client_game_events_tick(client); // death delay -> menu (net/game_events.c)

    if (client->game.ready) client_tick_game(client, now, delta);
    else input_script_idle_frame(client, delta); // a `boot` script before any map (input_script.h)
    // SOUND.rate = deltaMlt * endAnimationTimeLeft / endAnim (menu_view.c); 1 without a game
    audio_set_rate(client->game.ready ? menu_view_time_scale() : 1.0f);
    sound_events_tick(client, now, delta); // after the game tick: diffs player state into sounds
    voice_update(client);                  // voice chat: push-to-talk clips out, received clips played

#ifndef KN_SDK_EMBED
    client_menu_tick(client);
    hud_spectate_tick(client); // #spectateUI while spectating (after hud_ui.c's pass in client_menu_tick)
    hud_replay_tick(client);   // a K.P.D replay's #replayControls (client/src/ui/hud_replay.c)
    if (g_demo_link[0] && html_ui_available() && html_ui_is_ready()) { // --demo-link / ?demo=: openDemoLink once the page is up
        hud_replay_open_link(client, g_demo_link, g_demo_link_ct);
        g_demo_link[0] = 0;
    }
    if ((g_link_profile[0] || g_link_leaderboards[0]) && html_ui_available() && html_ui_is_ready()) {
        if (g_link_profile[0]) { // openPlayerProfile(name, {autoGift, assetName}): v10_social.c takes them as arguments
            const HtmlArg args[3] = {{HTML_ARG_STR, 0, g_link_profile}, {HTML_ARG_NUM, g_link_auto_gift, NULL}, {HTML_ARG_STR, 0, g_link_asset}};
            html_ui_dispatch("openPlayerProfile", NULL, args, 3);
        }
        if (g_link_leaderboards[0]) {
            const HtmlArg arg = {HTML_ARG_STR, 0, g_link_leaderboards};
            html_ui_dispatch("openLeaderboards", NULL, &arg, 1);
        }
        g_link_profile[0] = g_link_leaderboards[0] = 0;
    }
    hud_map_tick(client);      // WP-E part 2a: minimap + death markers (client/src/ui/hud_map.c)
    ui_mobile_tick(client);    // #mobileUI touch controls on phones (client/src/ui/ui_mobile.c)
    if (debug_capture_hide_ui()) {
        // KRUNKNATIVE_HIDE_UI (debug_capture.c): world only, no page/preview
    } else if (!SCENARIO_ACTIVE() || SCENARIO_PREVIEW()) {
        client_class_preview_render(client); // selected class model: the frame of the page's #classPreviewCanvas
    }
    if (!SCENARIO_ACTIVE()) client_render_settings_tick(client); // DOM pieces the display settings control (after the HUD pass)
    if (!debug_capture_hide_ui()) {
        spin_wheel_render(client);           // the prize wheel's canvas under its #spinButton (ui/spin_wheel.c)
        ks_client_ui_late(client);           // KrunkScript UI.hideDefault / hideCrosshair over the HUD's writes
        gpu_timer_mark(GPU_PASS_PREVIEW);
        html_ui_render_page(client->ui);     // composites the page over the scene and HUD
        viewer_embed_frame(client, delta);   // the item view's 3D showcase over its iframe box (viewer_embed.h)
        spin_wheel_render_confetti(client);  // canvas-confetti draws above the page
        html_ui_render_top(client->ui);      // last: the developer console (the top layer) over all of it
    }
#endif
    gpu_timer_mark(GPU_PASS_PAGE);
    input_script_frame_presented(client); // `frames`: every finished frame (input_script.c)
    debug_capture_frame_end(client); // KRUNKNATIVE_SCREENSHOT: reads the finished frame
    if (g_rt_selftest_path && app_mode() == APP_MODE_GAME && client->game.ready && client->map_loaded && ++g_rt_selftest_frames >= 3) {
        g_rt_selftest_code = rt_selftest(client->scene, g_rt_selftest_path); // the world scene as this frame drew it
        g_rt_selftest_path = NULL;
        fflush(stdout);
        glfwSetWindowShouldClose(client->window, GLFW_TRUE);
    }
    gpu_timer_frame_end();
}

// config.dltMx = Math.round(1000 / 30): the longest frame the game loop counts (gameTimeDiff, v10.js:221341)
#define INPUT_FRAME_MAX_MS 33.0f

// players.hideAll's objInstances.visible = false (client_players_hide_all): a player the server's last marked sync
// left out is not drawn. Its meshes leave the world scene for the draw (as spectate.c does) and come back after it;
// begin runs before spectate's and end after, so a mesh both took out is put back once.
#define SYNC_HIDDEN_MAX 128
static struct {
    int count;
    const Player *player[SYNC_HIDDEN_MAX];
    const PlayerMesh *mesh[SYNC_HIDDEN_MAX];
    size_t loadout_size[SYNC_HIDDEN_MAX];
} g_sync_hidden;

static int sync_hidden_in_scene(const Scene *scene, const PlayerMesh *player_mesh, const size_t loadout_size) {
    Scene parts = {0, NULL};
    scene_add_player_mesh(&parts, player_mesh, loadout_size);
    const Mesh *probe = parts.mesh_count ? parts.meshes[0] : NULL;
    free(parts.meshes);
    for (size_t i = 0; probe && i < scene->mesh_count; i++) {
        if (scene->meshes[i] == probe) return 1;
    }
    return 0;
}

static void sync_hidden_render_begin(Client *client) {
    g_sync_hidden.count = 0;
    if (!client->net_player_sync || !client->scene) return;
    for (size_t i = 0; i < client->game.player_count && g_sync_hidden.count < SYNC_HIDDEN_MAX; i++) {
        const Player *player = client->game.players[i];
        if (!player || player == client->me || !player->active || !player->sync_hidden || !player->mesh || player->render_you) continue;
        const size_t loadout_size = (size_t) player->loadout_size;
        if (!sync_hidden_in_scene(client->scene, player->mesh, loadout_size)) continue;
        scene_remove_player_mesh(client->scene, player->mesh, loadout_size);
        g_sync_hidden.player[g_sync_hidden.count] = player;
        g_sync_hidden.mesh[g_sync_hidden.count] = player->mesh;
        g_sync_hidden.loadout_size[g_sync_hidden.count++] = loadout_size;
    }
}

static void sync_hidden_render_end(Client *client) {
    const int count = g_sync_hidden.count;
    g_sync_hidden.count = 0;
    for (int k = 0; k < count && client->scene; k++) {
        for (size_t i = 0; i < client->game.player_count; i++) { // still that player with those meshes, not put back yet
            const Player *player = client->game.players[i];
            if (player != g_sync_hidden.player[k] || player->mesh != g_sync_hidden.mesh[k]) continue;
            if (!sync_hidden_in_scene(client->scene, g_sync_hidden.mesh[k], g_sync_hidden.loadout_size[k]))
                scene_add_player_mesh(client->scene, (PlayerMesh *) g_sync_hidden.mesh[k], g_sync_hidden.loadout_size[k]);
            break;
        }
    }
}

static void client_tick_game(Client *client, const float now, const float frame_delta) {
    // deltaMs *= endAnimationTimeLeft / config.endAnim: the round-end slow motion (menu_view.c)
    const float delta = menu_view_world_delta(client, frame_delta);
    input_script_tick(client); // KRUNKNATIVE_INPUT_SCRIPT: due scripted keys/mouse/pose (no-op otherwise)
#ifdef KN_SDK_EMBED
    const int html_menu = 0;
#else
    const int html_menu = html_ui_available();
#endif
    // Scenario mode draws no world and no legacy HUD/overlay (only the background
    // under the page); the first-person weapon only with state.preview.
    const int scenario = SCENARIO_ACTIVE();

    // The scroll reset and the HUD-or-overlay choice below use the pointer lock as it was
    // before this frame's input sampling (as when the render ran first in the frame).
    const int was_locked = client->mouse_state.locked;
    if (!was_locked) client->mouse_state.scroll_delta = g_skip_scroll = 0;
    // The pointer-lock owner (menu_ui.c): mouse_state.locked = CONTROLS.enabled from the UI state,
    // the cursor mode / canvas lock to match, before this frame samples the mouse.
    if (html_menu) client_pointer_update(client);


    // v3.1.1 keeps the whole game loop running behind the menu (index.js gameLoop): the
    // world, other players, effects and our own player (procInputs with the keys reset)
    // keep updating; only local input is cut off. Cameras per state: menu_view.c.
    // The end screen's results disable the controls too (endGame -> CONTROLS.disable()).
    const int sdk_ui_focus = !kn_sdk_client_get_input_focus();
    const int menu_open = sdk_ui_focus || (html_menu && (html_ui_is_menu_open() || hud_ui_end_screen_interactive() || krunker_captcha_needs_player()));
    if (menu_open) {
        // Menu owns the input: no hotkeys, no look/move sampling.
        if (sdk_ui_focus && client->mouse_state.locked) {
            glfwSetInputMode(client->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            client->mouse_state.locked = 0;
        }
        ui_controls_reset_keys(); // CONTROLS.resetKeys() when the pointer lock is lost
        double menu_x, menu_y;
        glfwGetCursorPos(client->window, &menu_x, &menu_y);
        client->mouse_state.last_pos.x = (float) menu_x;
        client->mouse_state.last_pos.y = (float) menu_y;
    }

    // F11 (fullscreen) is handled in key_callback. N is premiumKeys[0] in ui_controls.c. ` opens
    // the developer console (ui_console.c); the map cycle packet it used to send is the console
    // command `cycle_packet`.
    double x, y;
    glfwGetCursorPos(client->window, &x, &y);
    if (menu_open) {
        // client_set_menu_open freed the pointer; nothing to lock or enter here.
    } else if (html_menu) {
        // Menu closed: the game owns the mouse (client_pointer_update above), unless the end title
        // runs free or a KrunkScript INPUTS.unlockMouse freed it until lockMouse / a click.
    } else {
        const int prev_locked = client->mouse_state.locked;
        int glfw_locked = glfwGetInputMode(client->window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED;
        if (glfw_locked && !kn_sdk_client_get_pointer_lock()) {
            glfwSetInputMode(client->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            glfw_locked = 0;
        }
        const int sdk_locked = kn_sdk_client_get_input_focus() && kn_sdk_client_get_pointer_lock();
        client->mouse_state.locked = glfw_locked || sdk_locked;
        if (client->mouse_state.locked && !prev_locked) {
            client->mouse_state.last_pos.x = (float) x;
            client->mouse_state.last_pos.y = (float) y;
            g_flick.fix_x = g_flick.fix_y = 0.0; // no camera snap on lock transition
        }

        if (client->mouse_state.locked && glfwGetKey(client->window, GLFW_KEY_ESCAPE)) {
            glfwSetInputMode(client->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            client->mouse_state.locked = 0;
            kn_sdk_client_set_pointer_lock(0);
        } else if (!client->mouse_state.locked && kn_sdk_client_get_input_focus() && glfwGetMouseButton(client->window, GLFW_MOUSE_BUTTON_LEFT)) {
            glfwSetInputMode(client->window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);

            client->mouse_state.locked = 1;
            client->mouse_state.last_pos.x = (float) x;
            client->mouse_state.last_pos.y = (float) y;
            g_flick.fix_x = g_flick.fix_y = 0.0; // the travel before the lock never turns the camera
        }
    }
    kn_sdk_client_notify_pointer_lock(client->mouse_state.locked);

    // Dead: v3.1.1 only respawns from the menu cE() reopens after config.deathDelay
    // (enterGame runs on pointer lock, never per frame), so no ENT while that is pending;
    // otherwise the frame the delay runs out could respawn before the menu shows.
    // enterGame follows the game being in play (pointer_lock.h `play`), not the lock itself: the lock
    // needs the window's focus, so a player in play whose window is in the background (a round that
    // starts while it is out of focus) would sit in an empty game view until a click. The focus still
    // gates the controls and the pointer lock, so the player is in the game with the pointer free.
    const int in_play = html_menu ? client_pointer_play_wanted(client) : client->mouse_state.locked;
    if (!menu_open && in_play && (!client->me || !client->me->active) && !client->net_death_menu_pending) {
        client_enter_game(client);
    }


    // This frame's look movement: the cursor travel natively (mouseFlick's replaced events corrected),
    // the locked movement sums on the web.
    float look_x = (float) x - client->mouse_state.last_pos.x;
    float look_y = (float) y - client->mouse_state.last_pos.y;
    if (!menu_open) look_x += (float) g_flick.fix_x, look_y += (float) g_flick.fix_y;
    g_flick.fix_x = g_flick.fix_y = 0.0;
#ifdef __EMSCRIPTEN__
    double web_x, web_y;
    web_take_look(&web_x, &web_y);
    look_x = (float) web_x;
    look_y = (float) web_y;
#endif
    // Krunker Strike on a phone: no pointer lock, the cursor never turns the camera; the aim zone /
    // aim joystick drags do (strike_touch.c, FRVR fakeMouse(2, dx, dy, "mblInput")). On a desktop the
    // mouse turns the camera under the pointer lock, as in Krunker.
    if (strike_touch_layer()) {
        float touch_x = 0.0f, touch_y = 0.0f;
        look_x = look_y = 0.0f;
        if (strike_touch_take_look(&touch_x, &touch_y)) ui_mobile_add_look(client, touch_x, touch_y);
    }
    // v7 f2137: mouse movement only reaches the camera under the pointer lock. A free cursor (the
    // menu, the end screen, a free end title, the console, freeMouse) never turns it.
    if (!client_pointer_look_allowed(client)) look_x = look_y = 0.0f;
    if (strike_ui_active() && !strike_touch_layer()) strike_ftue_controls_desktop_frame(look_x != 0.0f || look_y != 0.0f);
#ifdef __EMSCRIPTEN__
    web_look_note(client, web_x, web_y, look_x != 0.0f || look_y != 0.0f);
#endif

    // WP-C v7.1.4 netRate: an input frame is sampled (predicted, sent) only once the frame time since
    // the last one reaches half a netRate period; it carries that summed delta (net/recon.c).
    int input_sampled = 0;
    g_look_unsampled = 0;
    third_person_frame(client); // KrunkNative third person: the local model's mode, the re-ask after INIT
    kn_sdk_client_tick_pending_spawn(client);
    if (client->me && client->me->active) {
        Input input = {0};
        vec2 mouse_delta = {0};

        mouse_delta.x = look_x;
        mouse_delta.y = look_y;

        // v10's gameLoop caps the frame time at config.dltMx = 33 ms before anything reads it (v10.js:221340-221341:
        // _69429 = min(frame, _7273)), so inputFrameDelta and the "q" window sum the capped time: a long frame
        // (a hitch, an asset load) is one 33 ms input frame, the server's procInputs clamps to the same 33 ms
        // (v10.js:169582). The cap follows the round-end slow motion like delta does (menu_view_camera's cap).
        const float input_cap = (INPUT_FRAME_MAX_MS / 1000.0f) * menu_view_time_scale();
        const float input_delta = client_recon_sample(client, MIN(delta, input_cap));
        input_sampled = input_delta >= 0.0f;
        input.move_dir = -1;
        input.delta = input_sampled ? input_delta : 0.0f;

        // Krunker's camera keeps the unrounded look (CONTROLS xDr/yDr) and only the input
        // frame is rounded to 0.001 rad, so slow mouse movement still adds up.
        // player_proc_input rounds, so build the input from a client-side copy. It resyncs
        // whenever me->direction stops matching the look of the last sampled frame (spawn,
        // reconciliation, teleport, pose); between samples the look keeps turning (netRate).
        const Player *me = client->me;
        // An unsampled frame's own look on me->direction (below) is in sync too.
        const float look_pitch = CLAMP(player_round3(g_look_sent.x), -(float) M_PI / 2.0f, (float) M_PI / 2.0f);
        const int look_sent = fabsf(look_pitch - me->direction.x) <= 1e-5f && fabsf(player_round3(g_look_sent.y) - me->direction.y) <= 1e-5f;
        const int look_shown = g_look_shown_valid && me->direction.x == g_look_shown.x && me->direction.y == g_look_shown.y;
        // A movement scheme that turns the body itself (Vehicle, MMORPG, a turn speed below 1) keeps
        // me->direction off the look by design: v10's camera stays CONTROLS (the mouse) and only the
        // spawn resets it (client_look_reset), so no resync there.
        const int look_resync = player_direction_is_look(me) && !look_sent && !look_shown;
        if (!g_look_valid || look_resync) {
            g_look.x = g_look_sent.x = me->direction.x;
            g_look.y = g_look_sent.y = me->direction.y;
            g_look_valid = 1;
            class_camera_look_reset(); // the class camera's controls take the new look too (camRot off)
        }
        g_look_shown_valid = 0;
        class_camera_controls_take(client, &g_look); // a KrunkScript turn of the controls reaches xDr / yDr (updateMouseInp)
        input.x_dir = g_look.x;
        input.y_dir = g_look.y;
        const float om_prev_pitch = input.x_dir, om_prev_yaw = input.y_dir; // the look before this frame's mouse (om_build.c)

        if (client->mouse_state.locked && !menu_open) {
            if (!input_sampled) {
                // CONTROLS.updateMouseInp runs every frame: only the look turns, keys wait for the sample
                ui_controls_fill_look(client, &input, mouse_delta.x, mouse_delta.y);
                input_script_adjust_input(client, &input); // scripted look (tests)
            } else {
                // Look (sensitivity/aim sensitivity/invertY), move binds, bound buttons and
                // the weapon keys (pressed this frame) from the keybind table (ui_controls.c).
                ui_controls_fill_input(client, &input, mouse_delta.x, mouse_delta.y);
                input_script_adjust_input(client, &input); // scripted look (tests)

                // input[10] = wDG6 * scrollDirM: wheel up (wDG6 -1) steps back a slot, down forward;
                // procInputs only scrolls when input[11] (a swap key) is 0. The wheel only reaches
                // here when no bind uses it (bMoQ7, ui_controls_scroll_event).
                const int scroll_delta = client->mouse_state.scroll_delta;
                input.scroll = (signed char) (scroll_delta ? (scroll_delta > 0 ? -1 : 1) * ui_controls_scroll_dir() : 0);
                g_skip_scroll = scroll_delta != 0; // skipScroll: false before b9, then bMoQ7 when wDG6 was set
                client->mouse_state.scroll_delta = 0;
                client->last_swap_key = 0; // weapon keys are press events now (CONTROLS.aba6)
            }
            // KrunkNative Object Manager: the Physics Gun / btools take fire, the wheel and the rotate key
            om_build_input(client, &input, om_prev_pitch, om_prev_yaw, input_sampled);
        } else if (input_sampled) {
            // a window over the game (the Object Manager's Tool Gun / Physics Gun tiles): the slot pick
            // still goes out, so the gun is in hand at once and not only when the window closes
            input.select_slot = (unsigned char) ui_controls_take_slot();
        }
        // Round over, v3.1.1 parity (index.js endGame / gameLoop): through the endAnim title the
        // controls stay enabled, so WASD/jump/shots/ADS still act locally in the shrinking slow
        // motion; nothing is sent (the "q" batch needs !endAnimationTimeLeft, recon.c). Once
        // endAnim ran out, CONTROLS.disable() (toggle(false) -> resetKeys, locked) frees the
        // pointer for the results (hud_ui_end_screen_interactive above resets the keys) and
        // the world stands still (deltaMs * 0). Without the HTML end screen this keeps the
        // frozen results input empty too. INIT resets the keys: nothing reaches the next round.
        if (client_round_ended(client) && menu_view_time_scale() <= 0.0f) {
            input = (Input) {.move_dir = -1, .delta = input.delta, .x_dir = input.x_dir, .y_dir = input.y_dir};
        }
        // v10.0.3 class camera without camRot ("Mouse Rotation") or with a detached KrunkScript camera:
        // updateMouseInp never turns the controls (deob-10.0.3.js:235469), so the mouse, the pad and the
        // scripted look leave the look alone
        const ClassCamera class_cam = class_camera_current(client);
        if (!class_cam.mouse_look) {
            input.x_dir = g_look.x;
            input.y_dir = g_look.y;
        }
        entities_ride_look(client, &input.y_dir); // v10.0.3: a ridden entity turns the look, lk locks it (entities.c)
        // controls.js: the pitch is clamped and xDr = rotation.y % Math.PI2 before the input
        // frame takes them, so the yaw sent (and predicted) never grows without bound.
        input.x_dir = player_clamp_pitch(input.x_dir);
        input.y_dir = player_wrap_yaw(input.y_dir);
        g_look.x = input.x_dir;
        g_look.y = input.y_dir;
        // v10.0.3 class camera with freeMouse (3rd Person / Platformer X / Z): the cursor's ray on the aim
        // plane is the input's look (iíÏìiìî and yDr, deob-10.0.3.js:260650-260685); the controls keep theirs
        vec2 class_aim;
        if (class_camera_input_aim(client, g_look, &class_aim)) {
            input.x_dir = player_clamp_pitch(class_aim.x);
            input.y_dir = player_wrap_yaw(class_aim.y);
        }
        // KrunkNative third person sends this look unchanged, as v10's thirdPerson does (the input
        // frame takes CONTROLS yDr/xDr, v10.js 221504): the camera only rides behind the shoulder.

        if (input_sampled) {
            g_look_sent.x = input.x_dir; // what me->direction takes (the resync test above)
            g_look_sent.y = input.y_dir;
            if (class_cam.lock_y_rot != 0.0f) g_look_sent.x = 0.0f; // lckCmYR: procInputs zeroes the pitch (player.c)
            input.seq = client->net_next_input_seq++;
            // input[1] = Math.round(inputFrameDelta * config.deltaMlt) (v10:221748): a time-scaled lobby
            // runs (and sends) every frame scaled; player_proc_input rounds it to whole ms
            if (client->game.config.delta_mlt > 0.0f && client->game.config.delta_mlt != 1.0f) input.delta *= client->game.config.delta_mlt;
            // KrunkScript: INPUTS.disableDefault (dontSendInputs) neither predicts nor sends,
            // DEFAULT.disablePrediction (noPred) sends without predicting (index.js:16840-16847)
            if (!ks_client_inputs_disabled() && !ks_client_no_prediction()) player_queue_input(client->me, &input); // prediction: procInputs(b9) this frame
            if (!ks_client_inputs_disabled()) client_recon_record(client, &input); // tmpInpts + the "q" window (online only, net/recon.c)
        } else {
            g_look_unsampled = 1; // the camera shows g_look (camera_feel_apply below poses me->direction)
            // v7.1.4 gameLoop, no input frame this frame: tmpPlayer.yDire = CONTROLS.yDr; xDire =
            // cameraYaw; updateMshClient. The player (so its first-person arms, posed in the world
            // tick below) turns with the camera between input frames. Without it the arms kept the
            // last sampled look while the camera turned on: in the round-end slow motion the
            // scaled delta samples ever fewer frames (none at all once it reaches 0, for the whole
            // results screen), so the viewmodel fell behind the camera and stayed off.
            if (player_look_follows_camera(client->me)) {
                client->me->direction.x = input.x_dir;
                client->me->direction.y = input.y_dir;
                g_look_shown.x = input.x_dir;
                g_look_shown.y = input.y_dir;
                g_look_shown_valid = 1;
            }
        }

        // The camera is posed after game_tick() below, once this input has moved the player.
    } else if (spectate_active()) {
        // window.Bf5: free cam / follow cams from the mouse and the move keys (spectate.c).
        // The branch runs every frame, so follow cams keep tracking behind the menu.
        const int look = client->mouse_state.locked && !menu_open;
        spectate_tick(client, delta, look ? look_x : 0.0f, look ? look_y : 0.0f);
    } else {
        // dead: CONTROLS.updateMouseInp turns the death rig with the mouse (menu_view.c), the chase
        // (menu_view_camera below) keeps pulling it toward the killer
        const int look = client->mouse_state.locked && !menu_open;
        menu_view_look(client, look ? look_x : 0.0f, look ? look_y : 0.0f);
    }
    // didPressed / aba6 / the wheel key last one input frame (v7: wSwap and scrollDelta are cleared
    // when a frame is sampled, so a press between samples reaches the next one)
    if (input_sampled || !client->me || !client->me->active) ui_controls_end_frame();

    client->mouse_state.last_pos.x = (float) x;
    client->mouse_state.last_pos.y = (float) y;

    // The world on the endAnim-scaled delta; the offline game's round/end clocks on real time.
    game_tick_world(&client->game, now, frame_delta, delta);
    client_recon_after_tick(client); // this input's shot knockback, kept for replays (input.velObj)
    // v10.0.3 class camera, after procInputs on an input frame: lockCamP's chase of the body's yaw, lckCmYR
    // and yCmLim set the controls' yaw / pitch (deob-10.0.3.js:260824-260845)
    if (input_sampled) class_camera_after_input(client, &g_look, delta * 1000.0f);
    // wallLean: CONTROLS.object.rotation.z, in the camera block before the script's update (deob-10.0.3.js:260862)
    if (client->me && client->me->active && !third_person_view(client)) camera_feel_wall_lean(client, frame_delta * 1000.0f);
    ks_client_frame(client, delta, frame_delta); // KrunkScript update(delta) + script scene objects (game.js:4960)

    // Krunker poses the camera right after procInputs (index.js gameLoop: rotateCam with
    // recoil/landing bob/shake, moveCam, ADS zoom) and renders in the same frame, so this
    // frame shows this frame's input.
    class_camera_frame_begin(client); // the perspective projection (the Orthographic camera goes on again below)
    if (client->me && client->me->active) {
        camera_feel_apply(client);
        if (third_person_view(client)) {
            third_person_apply_camera(client, g_look, delta); // over the shoulder (third_person.c)
        } else if (class_camera_apply(client, g_look)) {
            // v10.0.3's class camera (class_camera.h): the controls' look with the class's offset, 3rd Person /
            // Platformer / Orthographic views, the free-mouse lookAt, thirdPerson's (5, 2, 14)
        } else if (g_look_unsampled || !player_direction_is_look(client->me)) {
            // WP-C netRate: the look of this unsampled frame (rotateCam from CONTROLS). A movement scheme
            // whose body turns on its own (Vehicle, MMORPG, trnSp below 1) shows the mouse look every
            // frame: v10's camera is CONTROLS, the player's xDire / yDire only pose the model.
            client->camera.rotation.x += player_clamp_pitch(g_look.x) - client->me->direction.x;
            const float yaw = g_look.y - client->me->direction.y;
            client->camera.rotation.y += yaw - 2.0f * (float) M_PI * roundf(yaw / (2.0f * (float) M_PI));
        }
        const vec3 recon_off = client_recon_visual_offset(client, MIN(delta, game_constants.max_delta));
        client->camera.position.x += recon_off.x;
        client->camera.position.y += recon_off.y;
        client->camera.position.z += recon_off.z;
    }
    menu_view_camera(client, delta); // no active player: pre-spawn menu camera / death chase cam
    ks_client_camera(client); // KrunkScript GAME.CAMERA: a detached camera replaces the pose
    camera_feel_update(MIN(delta, game_constants.max_delta)); // RENDER.updateShake(deltaMs)
    hud_ui_nuke_flash_step(delta); // index.js gameLoop: the Nuke's #imgFlash fades by gameTimeDiff
    for (size_t i = 0; i < client->game.player_count; i++) player_mesh_debug_log(client->game.players[i], now); // KRUNKNATIVE_PLAYER_LOG
    static unsigned int weapon_skin_tick; // every 30 frames or immediately on SDK registry change
    static unsigned last_sdk_skin_gen;
    const unsigned cur_sdk_skin_gen = kn_sdk_registry_generation();
    if (!(++weapon_skin_tick % 30) || last_sdk_skin_gen != cur_sdk_skin_gen) {
        last_sdk_skin_gen = cur_sdk_skin_gen;
        client_refresh_weapon_skins(client);
    }

    // World + first-person scene, then the native HUD / overlay (client_tick composites the page after).
    // resolution/antiAlias/aspectRatio/saturationn/hue: world + first-person passes go
    // through the scaled scene target when one is needed (render_target.c).
    const int scene_target = !scenario && render_target_begin(client);
    int tp_own_model = 0; // KrunkNative third person: the local model drawn in the world pass

    if (!scenario) vfx_update(client, delta); // combat effects from this frame's game tick (vfx.c)
    // store-item material animations: frames, movT, pulsT, rgb, rAnim (skin_fx.c), with textureAnim
    skin_fx_tick(delta * 1000.0f, client_render_settings()->texture_anim, client_render_settings()->lighting == 0);
    if (!scenario) ai_render_tick(client, delta); // AI meshes / orbs (ai_render.c), drawn by the world scene
    nav_overlay_frame(client); // show_navmeshes: a finished build, map switches (nav_overlay.c)

    // DEFAULT.disable3D only sets the renderer's dontRender (deob-10.0.7.js:208555-208558); v10's envZones loop runs
    // in the game update either way (:228874-228882), so a 3D-off KrunkScript game still switches the soundscape
    if (!scenario && ks_client_3d_disabled()) map_environment_update(client->game.map, client->camera.position);
    if (!scenario && !ks_client_3d_disabled()) { // KrunkScript DEFAULT.disable3D: RENDER.disable()
        // textureAnim off: Krunker resets moving/framed textures to their first frame.
        client_tick_textures(client, client_render_settings()->texture_anim ? now : 0.0f);
        debug_capture_apply_camera(client); // KRUNKNATIVE_CAMERA pose (debug_capture.c)
        map_environment_update(client->game.map, client->camera.position); // v7 ENVIRONMENT_ZONE swaps (map_environment.c)
        entities_frame(client, delta); // v10 entity bodies' visual blend (entities.c)
        map_post_frame(client->scene, &client->game, &client->camera, delta * 1000.0f); // spin, sign distance, GLTF assets, builds, zone (map_post.c)
        om_interp_frame(client); // Object Manager: others' edits eased, our own carry where it is now (om_interp.c)
        zombies_render_frame(client, delta * 1000.0f); // WP-H: mystery box / krum weapons, beams, airdrops (zombies_render.c)
        prize_wheel_render_frame(client); // map prize wheels: a new updateSpinners paint (prize_wheel_render.c)
        wars_banners_frame(client);       // Turf Wars banners: (re)built after a warsClan, the clan logo (wars_banners.c)
        sdk_world_meshes_sync(client);    // SDK static world/scene GLB meshes (kn_sdk_client.h)
        shadow_player_casters(client); // shadowsDynamic: the players' head / body / legs cast (shadow.c)
        shadow_update(); // sun shadow map, re-rendered after a map load or every frame with shadowsDynamic (shadow.c)
        sdk_world_probe_capture_if_pending(client); // 1-shot GPU reflection probe for newly mounted SDK world meshes
        ocean_update(client->scene, &client->camera, delta * 1000.0f); // v7 ocean: time + mirror reflection pass (ocean.c)
        sky_tick(delta * 1000.0f);
        gpu_timer_mark(GPU_PASS_PRE);
        sky_physical_set_deferred(1);
        sky_render(&client->camera); // Krunker's backgroundScene pass: sky dome first (sky.c)
        gpu_timer_mark(GPU_PASS_SKY);
        shadow_begin_world();
        stalker_render_frame(client);  // v10 Stalker: a model whose Stalker look is stale is rebuilt (stalker_render.c), before the passes that take models out
        sync_hidden_render_begin(client); // players.hideAll: a player the last marked sync left out is not drawn (above)
        spectate_render_begin(client); // first-person spectating hides the followed player's model
        // KrunkNative third person: the local (third-person) model is drawn with the world
        // ... and so is a class camera's (class_camera.h: thirdPerson, a camera offset, a camType but FPS)
        Player *tp_me = third_person_draw_model(client) || class_camera_draws_own_model(client) ? client->me : NULL;
        tp_own_model = tp_me != NULL;
        if (tp_me) {
            scene_remove_player_mesh(client->fps_scene, tp_me->mesh, tp_me->loadout_size);
            scene_add_player_mesh(client->scene, tp_me->mesh, tp_me->loadout_size);
        }
        // Box Office ray tracing: BVH, prepass, trace, denoise (rt.h; nothing with rtMode 0). After the hides
        // and the third-person swap above, so it traces exactly the meshes scene_render is about to draw
        // (the own model in third person, not a sync-hidden or spectated player); it draws into its own
        // targets and restores the scene target, so the sky already drawn is untouched.
        // ... and the local player's own shadow in first person (rt_self.c): a caster-only puppet while the own
        // model is not in the world pass (not third person / class camera), the player is alive and not spectating
        rt_set_self_caster(client->me, client->me && client->me->active && !tp_me && !spectate_active());
        rt_frame(client->scene, &client->camera);
        gpu_timer_mark(GPU_PASS_RT);
        rt_begin_world(); // the world scene reads the ray-traced result (rt.h); the fps scene does not
        const int warming = scene_warm_frame(client->scene, glfwGetTime() * 1000.0); // warmScene: culling off this frame
        if (warming) scene_set_frustum_culling(0);
        scene_render(client->scene, &client->camera);
        sky_physical_set_deferred(0);
        if (warming) scene_set_frustum_culling(1);
        if (tp_me) {
            scene_remove_player_mesh(client->scene, tp_me->mesh, tp_me->loadout_size);
            scene_add_player_mesh(client->fps_scene, tp_me->mesh, tp_me->loadout_size);
        }
        spectate_render_end(client);
        sync_hidden_render_end(client);
        rt_end_world();
        shadow_end_world();
        gpu_timer_mark(GPU_PASS_WORLD);
        rt_shafts_composite(); // rtShafts: the traced sun shafts over the world, before its effects and the viewmodel (rt_pass.c)
        vfx_render_world(client);   // tracers, impacts, casings, explosions, map particles
        nav_overlay_render(client); // show_navmeshes: nav areas + connections, over the world (nav_overlay.c)
        ent_bbox_render(client);    // ent_bbox: the players' and map objects' movement boxes (ent_bbox.c)
        replay_hitbox_render(client); // a K.P.D replay's hitbox outlines (replay_hitbox.c)
        om_build_render(client);    // Object Manager: the Physics Gun's beam, the btools' box and handles (om_build.c)
        gpu_timer_mark(GPU_PASS_VFX);
    }

    if ((!scenario || SCENARIO_PREVIEW()) && !ks_client_3d_disabled()) {
        glClear(GL_DEPTH_BUFFER_BIT);
        // fpsFOV: the first-person camera has its own fov (Krunker fpsCamera, zoomed alike);
        // showWeapon/Sec/Mel hide the model of the weapon in hand.
        Camera fps_camera = client->camera;
        fps_camera.fov = ui_controls_fps_fov();
        // hideADS: no weapon model while fully aimed (render_settings.h)
        // KrunkNative third person (third_person.h): the local model went into the world pass (or is
        // hidden, camera pulled into the head); never a viewmodel. So is the class camera's third-person
        // model (thirdPerson, a camera offset, a camType but FPS: layer 0, generateMeshes deob-10.0.3.js:194102).
        const int sdk_hide_default_weapon = kn_sdk_client_hide_default_weapon() && !player_has_sdk_viewmodel(client->me);
        const int viewmodel = !sdk_hide_default_weapon && (ui_controls_weapon_visible(client) || kn_sdk_client_viewmodel_anim_visible()) && !client_render_hide_weapon_ads(client) && !third_person_view(client) &&
                              !class_camera_draws_own_model(client);
        third_person_note_frame(tp_own_model, viewmodel);
        if (viewmodel) {
            // Fog: v10.0.3 renders the viewmodel as layer 1 of the same scene from fpsCamera (render(scene,
            // fpsCamera), deob-10.0.3.js:231552-231554), so scene.fog applies at its view depth; neither the
            // weapon (loadMesh options, deob:194600-194660) nor the arms (genArms getMat, deob:232484) set
            // noFog. Only the map's weapon pickups do (genWeaponMeshData, map_post.c). fps_scene keeps fog on.
            if (!scenario) shadow_begin_world(); // v3.1.1 arms/weapon receive the sun shadow too
            // rtTaa (render_target.c): the viewmodel is drawn without the sub-pixel jitter. rt_taa.frag takes its
            // pixels as they are (no motion vectors: any history lagged behind the bob / sway), so a jittered weapon
            // would shimmer; unjittered it is stable. 0 without TAA (no change).
            float jitter_x, jitter_y;
            camera_get_jitter(&jitter_x, &jitter_y);
            camera_set_jitter(0.0f, 0.0f);
            // Box Office ray tracing (rt.h): the weapon / arms reflect the world and take its bounce
            if (!scenario) rt_viewmodel_frame(client->fps_scene, &fps_camera);
            if (!scenario) rt_begin_viewmodel();
            // Only mark viewmodel drawn when a first-person model can actually exist; menu/inactive frames skip
            // the TAA depth blit and select the KN_TAA_VM_DEPTH=0 resolve variant.
            if (!scenario && scene_target && !html_menu && ((client->me && client->me->active) || spectate_active() || kn_sdk_client_viewmodel_anim_visible()))
                render_target_note_viewmodel();
            scene_render(client->fps_scene, &fps_camera);
            if (!scenario) rt_end_viewmodel();
            if (!scenario) shadow_end_world();
            if (!scenario) vfx_render_fps(client, &fps_camera); // first-person muzzle flash
            camera_set_jitter(jitter_x, jitter_y);
        }
    }

    gpu_timer_mark(GPU_PASS_VIEWMODEL);
    if (scene_target) render_target_end(client); // upscale + filter onto the window; HUD/overlay/page stay native
    gpu_timer_mark(GPU_PASS_POST);

    ui_update(client->ui);

    if (!was_locked) {
        if (!html_menu && !scenario && !kn_sdk_client_hide_default_hud()) hud_render(client, now); // the HTML page is the menu otherwise
    } else if (!scenario) {
        overlay_render(client, delta);
    }

    if (!scenario) vfx_render_screen(client); // overlay-canvas muzzle flash + damage overlay
    if (scenario && SCENARIO_NAMETAGS()) { // no world pass set the camera's matrices: the tags project with them
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        camera_update_projection_matrix(&client->camera, viewport[3] > 0 ? (float) viewport[2] / (float) viewport[3] : 1.0f);
        camera_update_world_inverse_matrix(&client->camera);
    }
    if (!scenario || SCENARIO_NAMETAGS()) nametags_tick(client); // overlay-canvas nametags + mode markers (page elements)
    if (!scenario && !kn_sdk_client_hide_default_hud()) hud_objectives_render(client);     // v7 flag pings, Hardpoint / Domination markers (game-overlay canvas)
    if (!scenario || build_ui_scenario_active()) build_ui_render(client); // v7 charge bar (interactMProg) and build wheel (game-overlay canvas)
    if (!scenario) sprays_wheel_render(client, delta); // WP-E: v7 spray wheel (game-overlay canvas)
    if (!scenario) {
        prop_hunt_frame(client, delta);        // Prop Hunt: the wheel's hold, #propControlHolder
        prop_hunt_wheel_render(client, delta); // ... and its wheel (game-overlay canvas)
    }
    if (!scenario) ks_overlay_frame(frame_delta); // KrunkScript overlay canvas: script render(), below the HTML page
    gpu_timer_mark(GPU_PASS_HUD);
    input_script_frame_end(client, delta, frame_delta); // KRUNKNATIVE_INPUT_LOG row
}
