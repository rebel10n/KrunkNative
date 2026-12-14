// Native on-demand game content fetch: the client's side (client/include/asset_fetch.h). Starts
// the fetch for assets_path(), answers ensure_asset_file() / asset_prefetch() through the shared
// hook, and once per frame hands the files that arrived to what loaded them while they were
// missing: load_texture's placeholder is filled (texture_cache_reload: same GL texture), or, when the
// fetch gives the file up, becomes the missing-texture checker (texture_placeholders_check); an OBJ
// placeholder is rebuilt in place (geometry_cache_reload: every mesh holding it draws the model),
// GLTF models and sounds are read again on their next use, the HTML engine probes its missing
// page images again (asset_arrival_bump). The same hooks as a map resource pack (mod_pack.c).
#include "klog.h"
#ifndef __EMSCRIPTEN__
#include <asset_fetch.h>
#include <audio.h>
#include <client.h>
#include <gltf.h>
#include <kn_fs.h>
#include <user_asset.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int env_flag(const char *name, const int fallback) {
    const char *v = getenv(name);
    if (!v || !*v) return fallback;
    return strcmp(v, "0") != 0 && strcmp(v, "off") != 0 && strcmp(v, "false") != 0;
}

static int fetch_hook(const char *path, const int enqueue) {
    return asset_fetch_request(path, enqueue);
}

void asset_fetch_client_init(void) {
    const char *mode = getenv("KRUNKNATIVE_ASSET_FETCH");
    if (mode && (!strcmp(mode, "0") || !strcmp(mode, "off"))) return;
    const char *dir = assets_path();
    if (!dir || !*dir) return;
    const AssetFetchConfig cfg = {
        .assets_dir = dir,
        .origins = getenv("KRUNKNATIVE_ASSET_ORIGINS"),
        .allow_checkout = env_flag("KRUNKNATIVE_ASSET_FETCH_CHECKOUT", 0),
        // only a launcher-managed content dir (its content manifest) unless forced
        .require_manifest = !env_flag("KRUNKNATIVE_ASSET_FETCH", 0),
        // community maps' user assets (textures, models, sounds, resource packs Krunker hosts):
        // always, even in a dev tree, unless KRUNKNATIVE_USER_ASSETS=0
        .user_assets = env_flag("KRUNKNATIVE_USER_ASSETS", 1),
        .user_asset_origins = getenv("KRUNKNATIVE_USER_ASSET_ORIGINS"),
    };
    char why[4096 + 128] = "";
    if (!asset_fetch_start(&cfg, why, sizeof(why))) {
        // a dev tree or a test fixture: quiet unless the fetch was asked for
        if (mode || cfg.origins) fprintf(stderr, "[assets] on-demand fetch off: %s\n", why);
        return;
    }
    AssetFetchStats st;
    asset_fetch_stats(&st);
    if (st.user_assets_only) {
        if (mode || cfg.origins) fprintf(stderr, "[assets] on-demand fetch off: %s (user assets only)\n", why);
        KN_LOG_VERBOSE2("[assets] user assets fetched on demand into %suser-assets/\n", dir);
    } else {
        KN_LOG_VERBOSE2("[assets] on-demand fetch for %s (%s)\n", dir, st.has_manifest ? "content manifest" : "no manifest: any missing file");
    }
    asset_set_fetch_hook(fetch_hook);
}

// sound/<name>.mp3 -> <name>; user-assets/<id>/sound.mp3 -> asset:<id>; user-assets/<id>/sound_<x>.mp3 (a custom skin's
// sound_swap / sound_inspect) -> asset:<id>/sound_<x> (audio.c clip names)
static int sound_name(const char *rel, char *out, const size_t n) {
    const size_t len = strlen(rel);
    if (!strncmp(rel, "sound/", 6) && len > 10 && !strcmp(rel + len - 4, ".mp3")) {
        snprintf(out, n, "%.*s", (int) (len - 10), rel + 6);
        return 1;
    }
    if (!strncmp(rel, "user-assets/", 12) && len > 22 && !strcmp(rel + len - 10, "/sound.mp3")) {
        snprintf(out, n, "asset:%.*s", (int) (len - 22), rel + 12);
        return 1;
    }
    const char *last = strrchr(rel, '/');
    if (!strncmp(rel, "user-assets/", 12) && last && !strncmp(last + 1, "sound_", 6) && len > 16 && !strcmp(rel + len - 4, ".mp3")) {
        snprintf(out, n, "asset:%.*s", (int) (len - 16), rel + 12);
        return 1;
    }
    return 0;
}

static void arrived(void *user, const char *path) {
    (void) user;
    texture_cache_reload(path);  // a placeholder (or an earlier copy) gets the file's pixels
    geometry_cache_reload(path); // a placeholder model is rebuilt in place
    gltf_model_forget(path);     // parsed again on its next use
    user_asset_arrived(path);    // a map object waiting for its model gets it
    const char *base = assets_path();
    const size_t blen = base ? strlen(base) : 0;
    char name[256];
    if (base && !strncmp(path, base, blen) && sound_name(path + blen, name, sizeof(name))) audio_reload(name);
}

void asset_fetch_client_frame(void) {
    if (asset_fetch_running() && asset_fetch_poll(arrived, NULL) > 0) asset_arrival_bump();
    texture_placeholders_check(); // a placeholder whose file the fetch gave up shows the checker (loaders.c)
}

int asset_fetch_client_put(const char *rel, const void *data, const size_t n) {
    const char *base = assets_path();
    if (!base || !*base || !rel || !*rel || strstr(rel, "..")) return 0;
    char path[4096];
    const size_t blen = strlen(base);
    snprintf(path, sizeof path, "%s%suser-assets/%s", base, blen && base[blen - 1] == '/' ? "" : "/", rel);
    if (data) {
        if (!kn_fs_mkdirs_parent(path) || !kn_fs_write_atomic(path, data, n)) return 0;
    } else if (remove(path) != 0 && kn_fs_size(path) >= 0) return 0;
    asset_fetch_forget(path);
    if (data) arrived(NULL, path); // the loaders take the new file (a removed one: nothing loads it any more)
    return 1;
}

void asset_fetch_client_shutdown(void) {
    if (!asset_fetch_running()) return;
    asset_set_fetch_hook(NULL);
    asset_fetch_stop();
}
#else
#include <asset_fetch.h>
#include <audio.h>
#include <client.h>
#include <emscripten.h>
#include <gltf.h>
#include <user_asset.h>
#include <stdio.h>
#include <string.h>

static int web_sound_name(const char *rel, char *out, const size_t n) {
    const size_t len = strlen(rel);
    if (!strncmp(rel, "sound/", 6) && len > 10 && !strcmp(rel + len - 4, ".mp3")) {
        snprintf(out, n, "%.*s", (int) (len - 10), rel + 6);
        return 1;
    }
    if (!strncmp(rel, "user-assets/", 12) && len > 22 && !strcmp(rel + len - 10, "/sound.mp3")) {
        snprintf(out, n, "asset:%.*s", (int) (len - 22), rel + 12);
        return 1;
    }
    const char *last = strrchr(rel, '/');
    if (!strncmp(rel, "user-assets/", 12) && last && !strncmp(last + 1, "sound_", 6) && len > 16 && !strcmp(rel + len - 4, ".mp3")) {
        snprintf(out, n, "asset:%.*s", (int) (len - 16), rel + 12);
        return 1;
    }
    return 0;
}

// Time-sliced per-frame drain of background-fetched web assets (Module.knArrivals):
// at most 4 uploads and 4.0 ms per frame (always at least 1) so bursts of large textures/models
// do not blow past the 16.6 ms frame budget.
void asset_fetch_client_frame(void) {
    char path[1024];
    int popped = 0;
    const double start_ms = emscripten_get_now();
    const char *base = assets_path();
    const size_t blen = base ? strlen(base) : 0;
    while (popped < 4 && (popped == 0 || emscripten_get_now() - start_ms < 4.0) && web_asset_poll_arrived(path, sizeof(path))) {
        texture_cache_reload(path);
        geometry_cache_reload(path);
        gltf_model_forget(path);
        user_asset_arrived(path);
        char name[256];
        if (base && !strncmp(path, base, blen) && web_sound_name(path + blen, name, sizeof(name))) audio_reload(name);
        popped++;
    }
    if (popped > 0) asset_arrival_bump();
    texture_placeholders_check();
}

int asset_fetch_client_put(const char *rel, const void *data, const size_t n) {
    (void) rel;
    (void) data;
    (void) n;
    return 0;
}
#endif
