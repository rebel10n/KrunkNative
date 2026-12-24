/*
 * services/brain/public_routes.c - public matchmaker HTTP routes (v3.1.1
 * matchmaker/publicRoutes.ts, client libs/ClientManager 99.js). Shapes and
 * error names: doc/backend.md section 4. Every route is registered at
 * /mm/<x> and /<x>.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "brain_internal.h"
#include "game_info_fallback.h"
#include "releases.h"
#include "auth_state.h" /* AuthLimiter: the generate-token rate limit */
#include "hot.h"        /* hot_limit */
#include "acct_internal.h" /* store_spins_json: the wheels /data/spins packs (store.c) */
#include "v10_api.h"    /* v10_reply_data: the gapi envelope of the v10 root routes */
#include "mm_token.h"   /* seek-game validation tokens (doc/v10/matchmaker-token.md) */
#include "captcha.h"    /* the hosting captcha (doc/v10/captcha.md) */
#include "knsvc/crypto.h"
#include "knsvc/http.h"
#include "knsvc/json.h"
#include "knsvc/log.h"
#include "knsvc/loop.h"
#include "social_ws.h"  /* social_ws_online: the footer's on-Social count */
#include <flavor_rules.h> /* /mm/hot-seek: flavor_rotation_modes, the default mode list */
#include <map_catalog.h>  /* /mm/hot-seek: mapPath for the web hot loader's map preload */
#include <modes.h>        /* mode_config: a valid seek mode */
#include <shared.h>       /* g_rotation_maps: the default map list */
#include <krunker_maps.h> /* KRUNKER_OFFICIAL_MAP_COUNT: dsma room */

/* ---- helpers */

static void reply_error(kn_http_req *req, int status, const char *name) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "success", 0);
    cJSON_AddStringToObject(o, "error", name);
    brain_reply_json(req, status, o);
    cJSON_Delete(o);
}

static int error_status(const char *name) {
    if (!strcmp(name, "InvalidGameId")) return 404;
    if (!strcmp(name, "GameFull")) return 409;
    if (!strcmp(name, "BadRequest")) return 400;
    if (!strcmp(name, "AccountRequired")) return 403;
    if (!strcmp(name, "IncompatibleVersion")) return 409;
    if (!strcmp(name, "TooManyRequests")) return 429;
    /* the validation token refusals (mm_token.h): Krunker's names */
    if (!strncmp(name, "InvalidClient", 13) || !strcmp(name, "ExpiredClientValidationToken")) return 403;
    return 503;
}

static int query_bool(kn_http_req *req, const char *key, int def) {
    char v[16];
    if (kn_http_query_get(req, key, v, sizeof(v)) < 0 || !v[0]) return def;
    return !(strcasecmp(v, "false") == 0 || strcmp(v, "0") == 0 || strcasecmp(v, "no") == 0);
}

/* ?flavor= : the asking app's product flavor pool (shared/include/flavor.h key). Krunker Box Office
 * clients send none (= "base": they never see, seek, host on or join a Krunker Strike lobby); the
 * Krunker Strike app sends "strike" and gets Strike lobbies only; "all" = every flavor (dashboards).
 * Both apps share this coordinator and its accounts, never a lobby (doc/backend.md "Flavor pools"). */
static void query_flavor(kn_http_req *req, char *out, size_t cap) {
    if (kn_http_query_get(req, "flavor", out, cap) < 0) out[0] = 0;
}

/* FORCE_ENTER=1 cookie (publicRoutes.ts hasForceEnterCookie) */
static int has_force_enter(kn_http_req *req) {
    const char *c = kn_http_header_get(req, "Cookie");
    if (!c) return 0;
    const char *p = c;
    while ((p = strstr(p, "FORCE_ENTER")) != NULL) {
        int at_start = p == c || p[-1] == ' ' || p[-1] == ';';
        const char *q = p + strlen("FORCE_ENTER");
        while (*q == ' ') q++;
        if (at_start && *q == '=') {
            q++;
            while (*q == ' ') q++;
            if (q[0] == '1' && (q[1] == 0 || q[1] == ';' || q[1] == ' ')) return 1;
        }
        p = q;
    }
    return 0;
}

/* publicRoutes.ts switches on the path only: every method gets the same answer. */
static void route2(Brain *b, const char *method, const char *name, kn_http_handler h) {
    char path[96];
    snprintf(path, sizeof(path), "/mm/%s", name);
    kn_http_route(b->http, method, path, h, b);
    snprintf(path, sizeof(path), "/%s", name);
    kn_http_route(b->http, method, path, h, b);
}

static const cJSON *region_conf(const char *id) {
    const cJSON *regions = mm_settings()->regions, *r;
    cJSON_ArrayForEach(r, regions) {
        if (!strcmp(kn_json_str(r, "id", ""), id)) return r;
    }
    return NULL;
}

/* ---- /ping */

static void h_ping(kn_http_req *req, void *ud) {
    (void) ud;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "success", "true");
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

/* ---- /mm/ping-list : {v10 region id: "host[:port]"} (registry_ping_list; doc/v10/regions.md) */

static void h_ping_list(kn_http_req *req, void *ud) {
    Brain *b = ud;
    char flavor[16];
    query_flavor(req, flavor, sizeof(flavor)); /* the regions where the app's own servers run */
    char aliases[4] = "";
    kn_http_query_get(req, "aliases", aliases, sizeof(aliases)); /* the native client: ?aliases=0 */
    cJSON *o = registry_ping_list(b->registry, flavor, mm_settings()->regions, mm_settings()->public_url,
                                  strcmp(aliases, "0") != 0);
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

/* ---- /mm/regions (KrunkNative) */

static cJSON *region_entry(cJSON *arr, const char *id, const char *name) {
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (!strcmp(kn_json_str(it, "id", ""), id)) return it;
    }
    it = cJSON_CreateObject();
    cJSON_AddStringToObject(it, "id", id);
    cJSON_AddStringToObject(it, "name", name ? name : id);
    cJSON_AddNumberToObject(it, "players", 0);
    cJSON_AddNumberToObject(it, "games", 0);
    cJSON_AddNumberToObject(it, "nodes", 0);
    cJSON_AddItemToArray(arr, it);
    return it;
}

static void bump(cJSON *o, const char *key, int by) {
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (v) cJSON_SetNumberValue(v, v->valuedouble + by);
}

static void h_regions(kn_http_req *req, void *ud) {
    Brain *b = ud;
    cJSON *arr = cJSON_CreateArray();
    const cJSON *rc;
    cJSON_ArrayForEach(rc, mm_settings()->regions) {
        region_entry(arr, kn_json_str(rc, "id", "?"), kn_json_str(rc, "name", NULL));
    }
    Registry *r = b->registry;
    char flavor[16];
    query_flavor(req, flavor, sizeof(flavor));
    for (size_t i = 0; i < r->node_count; i++) {
        const MmNode *n = r->nodes[i];
        if (!registry_flavor_match(registry_node_flavor(n), flavor)) continue;
        cJSON *e = region_entry(arr, n->region, kn_json_str(region_conf(n->region), "name", NULL));
        bump(e, "nodes", 1);
        bump(e, "games", (int) n->lobby_count);
        for (size_t j = 0; j < n->lobby_count; j++) bump(e, "players", n->lobbies[j].players);
    }
    brain_reply_json(req, 200, arr);
    cJSON_Delete(arr);
}

/* ---- /mm/game-list */

static void h_game_list(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (b->draining) {
        reply_error(req, 503, "updating");
        return;
    }
    int total = 0;
    char flavor[16];
    query_flavor(req, flavor, sizeof(flavor));
    cJSON *games = registry_game_list_pool(b->registry, kn_wall_ms(), flavor, &total);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "success", 1);
    cJSON_AddNumberToObject(o, "totalPlayerCount", total);
    cJSON_AddItemToObject(o, "games", games);
    /* meta.outdated / meta.incompatible + latest, download_url, downloads (releases.h) */
    char proto[16] = "";
    kn_http_query_get(req, "proto", proto, sizeof(proto));
    releases_annotate_tuples(o, games, releases_client_major(proto));
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

/* ---- /mm/game-info?game=ID
 * publicRoutes.ts: the requested lobby whatever its state, else pickBestLobby()
 * without the requested id: the most populated public lobby with room, else the
 * least populated public lobby (any lobby when there is no public one); 503 when
 * there is no lobby at all. Reported players only (it is informational: the
 * client shows FULL / n/max), every region. */
static MmLobby *game_info_pick(Registry *r, const char *flavor) {
    MmLobby *best = NULL, *least = NULL, *least_any = NULL;
    for (size_t i = 0; i < r->node_count; i++) {
        MmNode *n = r->nodes[i];
        for (size_t j = 0; j < n->lobby_count; j++) {
            MmLobby *l = &n->lobbies[j];
            if (!registry_lobby_in_pool(n, l, flavor)) continue;
            if (!least_any || l->players < least_any->players) least_any = l;
            if (l->custom) continue;
            if (!least || l->players < least->players) least = l;
            if (l->players < l->max_players && (!best || l->players > best->players)) best = l;
        }
    }
    return best ? best : least ? least : least_any;
}

static void h_game_info(kn_http_req *req, void *ud) {
    Brain *b = ud;
    char game[MM_GAME_ID_MAX] = "", flavor[16];
    kn_http_query_get(req, "game", game, sizeof(game));
    query_flavor(req, flavor, sizeof(flavor));
    MmLobby *l = game[0] ? registry_lobby_find_pool(b->registry, game, flavor, NULL) : NULL; /* either id form */
    if (!l && game[0]) {
        const char *kr_addr = brain_kr_server_addr();
        char kr_buf[8192];
        if (kr_addr && brain_kr_server_is_room_id(game) &&
            brain_kr_server_fetch_game_info(kr_addr, game, kr_buf, sizeof(kr_buf)) == 0) {
            cJSON *kr_json = kn_json_parse(kr_buf, strlen(kr_buf));
            if (kr_json) {
                brain_reply_json(req, 200, kr_json);
                cJSON_Delete(kr_json);
                return;
            }
        }
        /* Do not substitute an unrelated lobby when the caller asked for a specific room id. */
        reply_error(req, 404, "InvalidGameId");
        return;
    }
    if (!l) l = game_info_pick(b->registry, flavor);
    if (!l) {
        reply_error(req, 503, "NoAvailableServers");
        return;
    }
    cJSON *t = registry_lobby_tuple(b->registry, l, kn_wall_ms());
    brain_reply_json(req, 200, t);
    cJSON_Delete(t);
}

/* ---- session token -> account (svc-accounts "token" op), shared by seek/host */

/* acc_type: v10's UTILS.getAccountType of the account (deob-10.0.7.js:24544-24546): 3 featured, 2 premium, 1 any
 * other account, 0 a guest (no token, or one that did not resolve) */
typedef void (*AccountCb)(kn_http_req *req, Brain *b, int64_t account_id, const char *name, int acc_type, void *ctx);

typedef struct AccountLookup {
    kn_http_req *req;
    Brain *b;
    AccountCb cb;
    void *ctx;
} AccountLookup;

static void on_account(void *ud, const char *err, const cJSON *data) {
    AccountLookup *a = ud;
    int64_t id = 0;
    const char *name = NULL;
    int acc_type = 0;
    if (!err && data) {
        id = kn_json_int(data, "id", 0);
        name = kn_json_str(data, "username", kn_json_str(data, "name", NULL));
        acc_type = id <= 0 ? 0 : kn_json_int(data, "featured", 0) > 0 ? 3 : kn_json_int(data, "premium", 0) > 0 ? 2 : 1;
    }
    if (err) KN_DEBUG("routes", "session lookup failed: %s (joining as guest)", err);
    a->cb(a->req, a->b, id, name, acc_type, a->ctx);
    free(a);
}

static void with_account(kn_http_req *req, Brain *b, AccountCb cb, void *ctx) {
    char token[512] = "";
    if (kn_http_query_get(req, "token", token, sizeof(token)) <= 0) {
        const char *bearer = kn_http_bearer(req);
        if (bearer) snprintf(token, sizeof(token), "%s", bearer);
    }
    if (!token[0]) {
        cb(req, b, 0, NULL, 0, ctx);
        return;
    }
    AccountLookup *a = calloc(1, sizeof(*a));
    if (!a) {
        cb(req, b, 0, NULL, 0, ctx);
        return;
    }
    a->req = req;
    a->b = b;
    a->cb = cb;
    a->ctx = ctx;
    cJSON *args = cJSON_CreateObject();
    cJSON_AddStringToObject(args, "token", token);
    accounts_internal_call(b, "token", args, on_account, a);
    cJSON_Delete(args);
}

/* ---- /mm/seek-game */

/* Room for every official map and mode. At 32 the rotation's last two maps (Barnyard 45, Candy Heist 46 of
 * g_rotation_maps' 34) fell off the default dsma and /mm/hot-seek's list, so a Quick Match never found a lobby
 * playing either (v10_menu_e2e: NoOtherLobby whenever the other lobby rolled Barnyard). */
#define MM_SEEK_PREFS_MAX 64
_Static_assert(MM_SEEK_PREFS_MAX >= KRUNKER_OFFICIAL_MAP_COUNT, "dsma: every official map index");
_Static_assert(MM_SEEK_PREFS_MAX >= (int) (sizeof(g_rotation_maps) / sizeof(g_rotation_maps[0])), "the default map list");
_Static_assert(MM_SEEK_PREFS_MAX >= MODE_COUNT, "dsmo: every mode");

/* dataQuery dsmo / dsma: v10 sends the saved list as numbers ([1,3]); a "1,3" string or numeric
 * strings are accepted too. Returns the count (<= cap). */
static int int_list(const cJSON *v, int *out, int cap) {
    int n = 0;
    if (cJSON_IsArray(v)) {
        const cJSON *e;
        cJSON_ArrayForEach(e, v) {
            if (n >= cap) break;
            if (cJSON_IsNumber(e)) out[n++] = (int) e->valuedouble;
            else if (cJSON_IsString(e) && e->valuestring[0] >= '0' && e->valuestring[0] <= '9') out[n++] = atoi(e->valuestring);
        }
    } else if (cJSON_IsString(v)) {
        for (const char *p = v->valuestring; *p && n < cap;) {
            if (*p >= '0' && *p <= '9') {
                out[n++] = atoi(p);
                while (*p >= '0' && *p <= '9') p++;
            } else {
                p++;
            }
        }
    } else if (cJSON_IsNumber(v)) {
        out[n++] = (int) v->valuedouble;
    }
    return n;
}

/* /mm/hot-seek's preferences, resolved server-side (h_hot_seek): the lists the seek filters by, instead of a
 * client-built dataQuery */
typedef struct HotPrefs {
    int modes[MM_SEEK_PREFS_MAX], maps[MM_SEEK_PREFS_MAX];
    int mode_count, map_count;
} HotPrefs;

static void seek_core(kn_http_req *req, Brain *b, int64_t account_id, const char *name, const HotPrefs *hp) {
    if (!kn_http_req_alive(req)) {
        kn_http_respond_error(req, 499, "gone");
        return;
    }
    char region[64] = "", game[MM_GAME_ID_MAX] = "", dq[512] = "", version[32] = "", proto[16] = "", ruleset[8] = "",
         exclude[MM_GAME_ID_MAX] = "", recent[MM_GAME_ID_MAX * 4] = "", flavor[16] = "", pings_q[1024] = "";
    kn_http_query_get(req, "region", region, sizeof(region));
    /* KrunkNative ?pings= ({v10 id: ms} the client measured to the listed regions' ping hosts): a region we have
     * no node in is routed to the lowest-ping hosted one (registry_route_region; doc/v10/regions.md "Routing") */
    cJSON *pings = kn_http_query_get(req, "pings", pings_q, sizeof(pings_q)) > 0 ? kn_json_parse(pings_q, strlen(pings_q)) : NULL;
    query_flavor(req, flavor, sizeof(flavor)); /* the app's flavor pool: "" = Box Office, "strike" */
    kn_http_query_get(req, "ruleset", ruleset, sizeof(ruleset)); /* the client's Krunker version (ruleset.h), "" = v10 */
    kn_http_query_get(req, "proto", proto, sizeof(proto)); /* the client's protocol "M.m" */
    kn_http_query_get(req, "game", game, sizeof(game));
    kn_http_query_get(req, "excludeGame", exclude, sizeof(exclude)); /* v10 Quick Match: the lobby it leaves */
    kn_http_query_get(req, "excludeRecent", recent, sizeof(recent)); /* the ones before it (recent_lobbies.h) */
    /* v10 dataQuery: {v} (require_version) and the saved seek_modes / seek_maps as dsmo / dsma */
    int modes[MM_SEEK_PREFS_MAX], maps[MM_SEEK_PREFS_MAX], mode_count = 0, map_count = 0;
    if (kn_http_query_get(req, "dataQuery", dq, sizeof(dq)) > 0) {
        cJSON *jq = kn_json_parse(dq, strlen(dq));
        if (mm_settings()->policy.require_version) snprintf(version, sizeof(version), "%s", kn_json_str(jq, "v", ""));
        mode_count = int_list(cJSON_GetObjectItemCaseSensitive(jq, "dsmo"), modes, MM_SEEK_PREFS_MAX);
        map_count = int_list(cJSON_GetObjectItemCaseSensitive(jq, "dsma"), maps, MM_SEEK_PREFS_MAX);
        cJSON_Delete(jq);
    }
    if (hp) { /* /mm/hot-seek: the preferences it resolved (no dataQuery) */
        memcpy(modes, hp->modes, sizeof(modes));
        memcpy(maps, hp->maps, sizeof(maps));
        mode_count = hp->mode_count;
        map_count = hp->map_count;
    }
    MmPickQuery q = {
        .region = region,
        .pings = pings,
        .game_id = game[0] ? game : NULL,
        .auto_change = query_bool(req, "autoChangeGame", 1),
        .force = has_force_enter(req) || query_bool(req, "force", 0),
        .version = version[0] ? version : NULL,
        .authed = account_id > 0, /* a valid session: also legacy onlineMode lobbies (registry.h) */
        .now_ms = kn_wall_ms(),
        /* never a lobby of another protocol major; up-to-date lobbies first (releases.h).
         * Clients from before ?proto= are 1.x like every server so far. */
        .proto_major = proto[0] ? releases_client_major(proto) : 1,
        .ruleset = ruleset,
        .outdated = releases_lobby_outdated,
        .exclude_game = exclude,
        .exclude_recent = recent,
        .modes = modes,
        .mode_count = mode_count,
        .maps = maps,
        .map_count = map_count,
        .flavor = flavor,
    };
    MmPick pick;
    MmPickError e = registry_pick(b->registry, &mm_settings()->policy, &q, &pick);
    cJSON_Delete(pings);
    if (e != MM_PICK_OK) {
        static const char *names[] = {"", "InvalidGameId", "GameFull", "NoServersMatchQuery", "NoAvailableServers",
                                      "AccountRequired", "IncompatibleVersion", "NoMatchingServers", "NoOtherLobby"};
        reply_error(req, error_status(names[e]), names[e]);
        return;
    }
    cJSON *reply = brain_seek_reply(b, pick.node, pick.lobby->game_id, account_id, name, pick.changed);
    if (!reply) {
        reply_error(req, 500, "internal");
        return;
    }
    /* the lobby's seats (the count the pick used): a client never joins a lobby the answer says is full */
    cJSON_AddNumberToObject(reply, "players", pick.lobby->players);
    cJSON_AddNumberToObject(reply, "maxPlayers", registry_lobby_cap(pick.lobby, &mm_settings()->policy));
    /* the reply's "region" is the node's (brain_seek_reply): the client shows where it landed. A routed seek
     * also says what it asked for */
    if (pick.routed) cJSON_AddStringToObject(reply, "requestedRegion", region);
    KN_DEBUG("routes", "seek region=%s%s%s game=%s flavor=%s %s -> %s (%s:%d%s)", region, pick.routed ? " routed to " : "",
             pick.routed ? pick.region : "", game, flavor[0] ? flavor : "base", account_id > 0 ? "account" : "guest",
             pick.lobby->game_id, pick.node->public_host, pick.node->public_port,
             registry_lobby_needs_account(pick.node, pick.lobby) ? ", online_mode" : "");
    if (hp) {
        cJSON_AddTrueToObject(reply, "hot"); /* the page's hot loader asked (doc/web-hot-loader.md) */
        if (pick.lobby->map_index >= 0) {
            const int ci = map_catalog_official_index(pick.lobby->map_index);
            const MapCatalogEntry *me = ci >= 0 ? map_catalog_at((size_t) ci) : NULL;
            if (me && me->path && me->path[0]) cJSON_AddStringToObject(reply, "mapPath", me->path);
        }
    }
    brain_reply_json(req, 200, reply);
    cJSON_Delete(reply);
}

static void seek_with_account(kn_http_req *req, Brain *b, int64_t account_id, const char *name, int acc_type, void *ctx) {
    (void) ctx;
    (void) acc_type;
    seek_core(req, b, account_id, name, NULL);
}

static void hot_seek_with_account(kn_http_req *req, Brain *b, int64_t account_id, const char *name, int acc_type, void *ctx) {
    (void) acc_type;
    seek_core(req, b, account_id, name, ctx);
    free(ctx);
}

/* A CORS preflight (the reference answers it like a GET) must not issue a ticket
 * nor reserve a seat: 204 with the cors.conf headers. */
static int preflight(kn_http_req *req) {
    if (strcmp(req->method, "OPTIONS") != 0) return 0;
    brain_cors_headers(req);
    kn_http_respond(req, 204, NULL, NULL, 0);
    return 1;
}

static void h_seek_game(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (preflight(req)) return;
    if (b->draining) {
        reply_error(req, 503, "updating");
        return;
    }
    /* the seek's captcha: v10.0.3 asks Turnstile when /seek-game answers CaptchaRequired and seeks again with
     * captchaToken (and a fresh validationToken), at most twice (deob-10.0.3.js:164680-164699, 164897). Box Office's is
     * an ALTCHA for=seek (captcha.h), asked only with captcha.enforce on, before the validation token is spent. Every
     * refusal is CaptchaRequired, as Krunker's matchmaker answers a refused token (doc/v10/official-captcha.md). */
    {
        char cap[CAPTCHA_PAYLOAD_MAX + 1] = "";
        if (kn_http_query_get(req, "captchaToken", cap, sizeof(cap)) < 0) cap[0] = 0;
        CaptchaResult cr;
        if ((cap[0] || captcha_enforced()) && !captcha_gate(cap[0] ? cap : NULL, "seek", req->remote_addr, &cr)) {
            reply_error(req, 400, "CaptchaRequired");
            return;
        }
    }
    /* Krunker's ?validationToken= (GET /generate-token): checked and spent before a seat is
     * handed out. Clients from before it send none: accepted until
     * brain.matchmaking.require_validation_token is on (doc/v10/matchmaker-token.md "Rollout"). */
    char token[1024] = "";
    kn_http_query_get(req, "validationToken", token, sizeof(token));
    const MmTokenResult tr = mm_token_check(token, req->remote_addr, 0);
    const char *refusal = mm_token_error_name(tr);
    if (refusal) {
        KN_INFO("routes", "seek-game refused for %s: %s", req->remote_addr ? req->remote_addr : "?", refusal);
        reply_error(req, error_status(refusal), refusal);
        return;
    }
    if (tr == MM_TOKEN_MISSING) KN_DEBUG("routes", "seek-game without a validation token from %s (optional)", req->remote_addr ? req->remote_addr : "?");
    with_account(req, b, seek_with_account, NULL);
}

/* ---- /mm/hot-seek (KrunkNative, doc/web-hot-loader.md)
 *
 * The web page's hot loader (platform/web/hot-loader.js, the first script in <head>) seeks with this
 * one GET before the client has even downloaded, then opens the game connection to the answer's
 * host:port, which the client adopts once it runs. The whole find happens here: what the client's
 * startup seek does over /mm/ping-list, the region race, /mm/generate-token and /mm/seek-game.
 *   region       the saved Default Region, else the region an earlier ping race cached; "" = the
 *                matchmaker routes it (registry_pick: the only / nearest hosted region)
 *   seek_modes   the saved Settings > Quickplay switches (localStorage knSettings), as v10 saves them:
 *   seek_maps    comma lists of indices (v10 getSavedVal, deob-10.0.7.js:229233-229237: the seek's dataQuery dsmo /
 *                dsma). None switched on = the public rotation, as seek_prefs.c's current_filter.
 *   game, proto, ruleset, flavor, token   as /mm/seek-game
 * The validation token is issued and spent here (the round trip it would cost is the point), under
 * /mm/generate-token's per-address limit. A seek that needs a captcha answers CaptchaRequired: the page
 * then leaves the seek to the client. The answer is /mm/seek-game's, plus "hot": true. */

/* v10's saved seek list ("1,3", seek_filter_parse): the valid entries, at most cap */
static int hot_saved_list(const char *s, int *out, int cap, int (*valid)(int)) {
    int n = 0;
    for (const char *p = s; p && *p && n < cap;) {
        char *end = NULL;
        const long v = strtol(p, &end, 10);
        if (end != p && (*end == ',' || !*end) && valid((int) v)) {
            int dup = 0;
            for (int i = 0; i < n; i++) dup |= out[i] == (int) v;
            if (!dup) out[n++] = (int) v;
        }
        p = strchr(p, ',');
        if (p) p++;
    }
    return n;
}

static int hot_mode_valid(int id) {
    const GameModeConfig *m = id >= 0 ? mode_config(id) : NULL;
    return m && m->name && m->alias && flavor_mode_allowed(id);
}
static int hot_map_valid(int index) { return index >= 0 && index < 256; } /* the registry matches the lobby's map index */

static void hot_effective(int *list, int *count, const int *defaults, size_t default_count) {
    if (*count > 0) return; /* switched on by the player */
    for (size_t i = 0; i < default_count && *count < MM_SEEK_PREFS_MAX; i++) list[(*count)++] = defaults[i];
}

static void h_hot_seek(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (preflight(req)) return;
    if (b->draining) {
        reply_error(req, 503, "updating");
        return;
    }
    const char *ip = req->remote_addr ? req->remote_addr : "";
    static AuthLimiter *limit; /* shared budget with /mm/generate-token: one token per seek */
    if (!limit) limit = auth_limiter_new(120, 60000);
    if (!hot_limit("mm_token", ip, 120, 60, auth_limiter_hit(limit, ip, kn_now_ms()))) {
        reply_error(req, 429, "TooManyRequests");
        return;
    }
    if (captcha_enforced()) { /* the seek's captcha is the client's (kn_captcha.h): it seeks itself */
        reply_error(req, 400, "CaptchaRequired");
        return;
    }
    char *token = mm_token_issue(ip); /* NULL: no key, which /mm/seek-game accepts as a missing token */
    const MmTokenResult tr = mm_token_check(token, ip, 0);
    free(token);
    const char *refusal = mm_token_error_name(tr);
    if (refusal) {
        reply_error(req, error_status(refusal), refusal);
        return;
    }
    HotPrefs *hp = calloc(1, sizeof(*hp));
    if (!hp) {
        reply_error(req, 500, "internal");
        return;
    }
    char flavor[16] = "", list[512] = "";
    query_flavor(req, flavor, sizeof(flavor));
    if (kn_http_query_get(req, "seek_modes", list, sizeof(list)) > 0)
        hp->mode_count = hot_saved_list(list, hp->modes, MM_SEEK_PREFS_MAX, hot_mode_valid);
    list[0] = 0;
    if (kn_http_query_get(req, "seek_maps", list, sizeof(list)) > 0)
        hp->map_count = hot_saved_list(list, hp->maps, MM_SEEK_PREFS_MAX, hot_map_valid);
    const int *rot = NULL;
    const size_t rot_count = flavor_rotation_modes(flavor_from_key(flavor[0] ? flavor : "base", flavor_get()), &rot);
    hot_effective(hp->modes, &hp->mode_count, rot, rot ? rot_count : 0);
    hot_effective(hp->maps, &hp->map_count, g_rotation_maps, sizeof(g_rotation_maps) / sizeof(g_rotation_maps[0]));
    with_account(req, b, hot_seek_with_account, hp);
}

/* ---- /mm/generate-token (Krunker: GET matchmaker.krunker.io/generate-token, plain text) */

#define MM_TOKEN_PER_MIN 120 /* per address: one per seek, a rejoin loop seeks every 3 s */

static void h_generate_token(kn_http_req *req, void *ud) {
    (void) ud;
    if (preflight(req)) return;
    static AuthLimiter *limit;
    if (!limit) limit = auth_limiter_new(MM_TOKEN_PER_MIN, 60000);
    const char *ip = req->remote_addr ? req->remote_addr : "";
    if (!hot_limit("mm_token", ip, MM_TOKEN_PER_MIN, 60, auth_limiter_hit(limit, ip, kn_now_ms()))) {
        reply_error(req, 429, "TooManyRequests");
        return;
    }
    char *token = mm_token_issue(ip);
    if (!token) {
        reply_error(req, 503, "NoValidationKey");
        return;
    }
    brain_cors_headers(req);
    kn_http_set_header(req, "Cache-Control", "no-cache, no-store, must-revalidate");
    kn_http_set_header(req, "Pragma", "no-cache");
    kn_http_set_header(req, "Expires", "0");
    kn_http_respond(req, 200, "text/plain; charset=utf-8", token, strlen(token));
    free(token);
}

/* ---- /mm/host-game */

typedef struct HostReq {
    kn_http_req *req;
    char region[64];
    char flavor[16]; /* ?flavor= / body flavor: the node's product flavor pool */
    char guest[33];  /* ?guest=: a guest host's device id (32 lowercase hex); no token */
    char *captcha;   /* ?captcha= / the body's captcha: checked for a guest host only (host_with_account) */
    cJSON *config;
} HostReq;

static void host_req_free(HostReq *h) {
    cJSON_Delete(h->config);
    free(h->captcha);
    free(h);
}

static void on_hosted(void *ud, const char *err, const cJSON *reply) {
    HostReq *h = ud;
    if (err) reply_error(h->req, error_status(err), err);
    else brain_reply_json(h->req, 200, reply);
    host_req_free(h);
}

/* config.hostAccType: the host's account type (getAccountType), set here only (a client's own value is replaced), so
 * the game server clamps the request's numbers as v10's applyConfig(config, accType) does (deob-10.0.7.js:191282:
 * 3 maxF, 2 maxP, 0 maxG, else max; game_config_host_clamp) */
static void host_with_account(kn_http_req *req, Brain *b, int64_t account_id, const char *name, int acc_type, void *ctx) {
    HostReq *h = ctx;
    /* the hosting captcha: v10.0.7 asks it of a guest only (createPrivateRoom: an account sends CUSTOM_SERVER at once,
     * a guest after requestCaptcha("hosting"), deob-10.0.7.js:204803), whose argument after the config is the solved
     * ALTCHA. Here ?captcha= (or the body's captcha): the payload of GET /mm/captcha?for=hosting (captcha.h). Refused
     * only with captcha.enforce on: CaptchaRequired / RecaptchaFailed, v10's matchmaker error names
     * (deob-10.0.3.js:164975-164976) */
    if (account_id <= 0) {
        CaptchaResult cr;
        if (!captcha_gate(h->captcha && h->captcha[0] ? h->captcha : NULL, "hosting", req->remote_addr, &cr)) {
            reply_error(req, 400, captcha_refusal_error(cr));
            host_req_free(h);
            return;
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(h->config, "hostAccType");
    cJSON_AddNumberToObject(h->config, "hostAccType", account_id > 0 ? acc_type : 0);
    brain_host_game(b, h->region, h->config, account_id, name, account_id > 0 ? NULL : h->guest, h->flavor, on_hosted, h);
}

static void h_host_game(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (preflight(req)) return;
    if (b->draining) {
        reply_error(req, 503, "updating");
        return;
    }
    HostReq *h = calloc(1, sizeof(*h));
    if (!h) {
        reply_error(req, 500, "internal");
        return;
    }
    h->req = req;
    cJSON *body = req->body_len ? kn_http_body_json(req) : NULL;
    if (body) {
        snprintf(h->region, sizeof(h->region), "%s", kn_json_str(body, "region", ""));
        snprintf(h->flavor, sizeof(h->flavor), "%s", kn_json_str(body, "flavor", ""));
        const char *bc = kn_json_str(body, "captcha", NULL);
        if (bc && *bc) h->captcha = strdup(bc);
        cJSON *cfg = cJSON_DetachItemFromObjectCaseSensitive(body, "config");
        h->config = cfg;
        cJSON_Delete(body);
    }
    if (!h->region[0]) kn_http_query_get(req, "region", h->region, sizeof(h->region));
    if (!h->flavor[0]) query_flavor(req, h->flavor, sizeof(h->flavor));
    kn_http_query_get(req, "guest", h->guest, sizeof(h->guest));
    if (strlen(h->guest) != 32) h->guest[0] = 0;
    if (!h->config) {
        size_t cap = strlen(req->query) + 1; /* a decoded value is never longer than the raw query */
        char *cfg = malloc(cap);
        if (cfg && kn_http_query_get(req, "config", cfg, cap) > 0) h->config = kn_json_parse(cfg, strlen(cfg));
        free(cfg);
    }
    if (!h->config) h->config = cJSON_CreateObject();
    if (!cJSON_IsObject(h->config)) {
        host_req_free(h);
        reply_error(req, 400, "BadRequest");
        return;
    }
    if (!h->captcha) { /* the query's captcha, checked once the host is known (host_with_account) */
        const size_t cap_n = strlen(req->query) + 1;
        h->captcha = malloc(cap_n);
        if (h->captcha && kn_http_query_get(req, "captcha", h->captcha, cap_n) <= 0) h->captcha[0] = 0;
    }
    with_account(req, b, host_with_account, h);
}

/* ---- player counts, status, brains */

/* v10's Servers footer reads social.krunker.io and editor.krunker.io /player-count
 * (deob-10.0.3.js:246276-246297). Box Office has one brain: /api/player-count keeps playerCount (players in
 * lobbies) and adds socialPlayerCount (signed-in social sockets here) and editorPlayerCount (editor windows
 * heartbeating below). Per brain, in memory; a multi-brain deployment would move this to the hot tier. */
#define EDITOR_PRESENCE_TTL_MS 60000
#define EDITOR_PRESENCE_MAX 4096
static struct { char session[64]; int64_t seen_ms; } g_editor_presence[EDITOR_PRESENCE_MAX];
static size_t g_editor_presence_n;

static void h_editor_presence(kn_http_req *req, void *ud) {
    (void) ud;
    cJSON *body = req->body_len ? kn_http_body_json(req) : NULL;
    const char *session = kn_json_str(body, "session", "");
    if (!session[0] || strlen(session) > 48) {
        cJSON_Delete(body);
        reply_error(req, 400, "InvalidSession");
        return;
    }
    const int64_t now = kn_wall_ms();
    size_t slot = g_editor_presence_n, oldest = 0;
    for (size_t i = 0; i < g_editor_presence_n; i++) {
        if (now - g_editor_presence[i].seen_ms > EDITOR_PRESENCE_TTL_MS) { // expired: reuse
            slot = i;
            break;
        }
        if (!strcmp(g_editor_presence[i].session, session)) {
            slot = i;
            break;
        }
        if (g_editor_presence[i].seen_ms < g_editor_presence[oldest].seen_ms) oldest = i;
    }
    if (slot == g_editor_presence_n) {
        if (g_editor_presence_n >= EDITOR_PRESENCE_MAX) slot = oldest;
        else g_editor_presence_n++;
    }
    snprintf(g_editor_presence[slot].session, sizeof(g_editor_presence[slot].session), "%s", session);
    g_editor_presence[slot].seen_ms = now;
    cJSON_Delete(body);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "success", 1);
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

static int editor_presence_count(void) {
    const int64_t now = kn_wall_ms();
    int n = 0;
    for (size_t i = 0; i < g_editor_presence_n; i++)
        if (now - g_editor_presence[i].seen_ms <= EDITOR_PRESENCE_TTL_MS) n++;
    return n;
}

static void h_player_count(kn_http_req *req, void *ud) {
    Brain *b = ud;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "playerCount", registry_player_count(b));
    cJSON_AddNumberToObject(o, "socialPlayerCount", social_ws_online());
    cJSON_AddNumberToObject(o, "editorPlayerCount", editor_presence_count());
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

static void h_status(kn_http_req *req, void *ud) {
    Brain *b = ud;
    Registry *r = b->registry;
    int lobbies = 0, local = 0, online = 0;
    for (size_t i = 0; i < r->node_count; i++) {
        const MmNode *n = r->nodes[i];
        lobbies += (int) n->lobby_count;
        local += n->local;
        int om = n->online_mode;
        for (size_t j = 0; j < n->lobby_count && !om; j++) om = n->lobbies[j].online_mode;
        online += om;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "brain", b->id);
    cJSON_AddStringToObject(o, "region", b->region);
    cJSON_AddStringToObject(o, "version", b->version);
    cJSON_AddBoolToObject(o, "federation", federation_active());
    cJSON_AddNumberToObject(o, "nodes", (double) r->node_count);
    cJSON_AddNumberToObject(o, "localNodes", local);
    cJSON_AddNumberToObject(o, "onlineModeNodes", online);
    cJSON_AddNumberToObject(o, "lobbies", lobbies);
    cJSON_AddNumberToObject(o, "players", registry_player_count(b));
    cJSON_AddNumberToObject(o, "uptimeMs", (double) (kn_wall_ms() - b->started_ms));
    cJSON_AddBoolToObject(o, "draining", b->draining);
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

static void h_brains(kn_http_req *req, void *ud) {
    Brain *b = ud;
    Registry *r = b->registry;
    cJSON *arr = cJSON_CreateArray();
    int self_listed = 0;
    for (size_t k = 0; k < r->brain_count; k++) {
        const MmBrainInfo *bi = &r->brains[k];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", bi->brain_id);
        cJSON_AddStringToObject(o, "region", bi->region);
        cJSON_AddStringToObject(o, "publicUrl", bi->public_url);
        int nodes = 0;
        for (size_t i = 0; i < r->node_count; i++) nodes += !strcmp(r->nodes[i]->brain_id, bi->brain_id);
        cJSON_AddNumberToObject(o, "nodes", nodes);
        cJSON_AddNumberToObject(o, "lastSeen", (double) bi->heartbeat_ms);
        cJSON_AddBoolToObject(o, "self", !strcmp(bi->brain_id, b->id));
        self_listed |= !strcmp(bi->brain_id, b->id);
        cJSON_AddItemToArray(arr, o);
    }
    if (!self_listed) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", b->id);
        cJSON_AddStringToObject(o, "region", b->region);
        cJSON_AddStringToObject(o, "publicUrl", mm_settings()->public_url);
        cJSON_AddNumberToObject(o, "nodes", internal_ws_node_count());
        cJSON_AddNumberToObject(o, "lastSeen", (double) kn_wall_ms());
        cJSON_AddBoolToObject(o, "self", 1);
        cJSON_AddItemToArray(arr, o);
    }
    brain_reply_json(req, 200, arr);
    cJSON_Delete(arr);
}

/* ---- admin: POST /mm/admin/drain?node=ID (Bearer brain.internal_secret) */

static void h_admin_drain(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (!mm_internal_authorized(req, "admin drain")) return; /* rate limit, secret, dev default (brain_util.c) */
    char node[MM_ID_MAX] = "", reason[128] = "admin";
    kn_http_query_get(req, "node", node, sizeof(node));
    kn_http_query_get(req, "reason", reason, sizeof(reason));
    MmNode *n = registry_node(b->registry, node);
    if (!n || !n->local) {
        reply_error(req, 404, "NodeNotLocal");
        return;
    }
    cJSON *f = cJSON_CreateObject();
    cJSON_AddStringToObject(f, "type", "drain");
    cJSON_AddStringToObject(f, "reason", reason);
    internal_ws_send(b, node, f);
    cJSON_Delete(f);
    n->draining = 1;
    federation_node_changed(b, n);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "success", 1);
    cJSON_AddStringToObject(o, "node", node);
    brain_reply_json(req, 200, o);
    cJSON_Delete(o);
}

/* coord-auth: admin rcon relay. POST /mm/admin/rcon?node=<id> {command} (Bearer
 * brain.internal_secret) -> internal WS {"type":"rcon","rid","command"} to that game server
 * -> {"type":"rcon-reply","rid","ok","output"} -> {success, node, output}. Local nodes only
 * (a node connected to another brain: ask that brain). */
typedef struct RconReq {
    kn_http_req *req;
    char node[MM_ID_MAX];
} RconReq;

static void on_rcon_reply(void *ud, const cJSON *reply, const char *err) {
    RconReq *r = ud;
    if (!reply) {
        reply_error(r->req, 504, err ? err : "timeout");
    } else {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "success", kn_json_bool(reply, "ok", 0));
        cJSON_AddStringToObject(o, "node", r->node);
        cJSON_AddStringToObject(o, "output", kn_json_str(reply, "output", ""));
        brain_reply_json(r->req, 200, o);
        cJSON_Delete(o);
    }
    free(r);
}

static void h_admin_rcon(kn_http_req *req, void *ud) {
    Brain *b = ud;
    if (!mm_internal_authorized(req, "admin rcon")) return; /* rate limit, secret, dev default (brain_util.c) */
    char node[MM_ID_MAX] = "", command[512] = "";
    kn_http_query_get(req, "node", node, sizeof(node));
    cJSON *body = kn_http_body_json(req);
    snprintf(command, sizeof(command), "%s", kn_json_str(body, "command", ""));
    if (!node[0]) snprintf(node, sizeof(node), "%s", kn_json_str(body, "node", ""));
    cJSON_Delete(body);
    if (!command[0]) kn_http_query_get(req, "command", command, sizeof(command));
    if (!node[0] || !command[0]) {
        reply_error(req, 400, "BadRequest");
        return;
    }
    RconReq *r = calloc(1, sizeof(*r));
    if (!r) {
        reply_error(req, 503, "NoMemory");
        return;
    }
    r->req = req;
    snprintf(r->node, sizeof(r->node), "%s", node);
    cJSON *f = cJSON_CreateObject();
    cJSON_AddStringToObject(f, "type", "rcon");
    cJSON_AddStringToObject(f, "command", command);
    KN_INFO("routes", "admin rcon -> %s: %s", node, command);
    if (internal_ws_request(b, node, f, 10000, on_rcon_reply, r) != 0) {
        free(r);
        reply_error(req, 404, "NodeNotLocal");
    }
}

/* index.ts: anything no route matched (the brain has no static site here):
 * 404 {"error":"not_found","path":req.url}, bare JSON content type. */
static void h_not_found(kn_http_req *req, void *ud) {
    (void) ud;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", "not_found");
    cJSON_AddStringToObject(o, "path", req->target);
    brain_cors_headers(req);
    brain_reply_json_raw(req, 404, o);
    cJSON_Delete(o);
}

/* GET /spins/wheels (v10.js 27294): the wheels this brain spins, the same {season, wheels, itemPools} as
 * /api/data/spins (store.c) in v10's gapi envelope */
static void h_spins_wheels(kn_http_req *req, void *ud) {
    (void) ud;
    const char *s = store_spins_json();
    cJSON *wheels = s ? kn_json_parse(s, strlen(s)) : NULL;
    if (!wheels) return v10_reply_error(req, 500, "internal", "no wheels");
    v10_reply_data(req, 200, wheels);
}

int public_routes_init(Brain *b) {
    /* method NULL: publicRoutes.ts answers every method alike (doc/backend.md 4.1) */
    kn_http_route(b->http, NULL, "/ping", h_ping, b);
    kn_http_route(b->http, NULL, "/mm/ping", h_ping, b);
    route2(b, NULL, "ping-list", h_ping_list);
    route2(b, NULL, "regions", h_regions);
    route2(b, NULL, "game-list", h_game_list);
    route2(b, NULL, "game-info", h_game_info);
    route2(b, NULL, "seek-game", h_seek_game);
    route2(b, NULL, "generate-token", h_generate_token); /* mm-token: seek-game ?validationToken= */
    route2(b, NULL, "hot-seek", h_hot_seek); /* the web hot loader's one-trip seek (doc/web-hot-loader.md) */
    route2(b, NULL, "host-game", h_host_game); /* GET ?config= or POST {region, config} */
    route2(b, NULL, "status", h_status);
    route2(b, NULL, "brains", h_brains);
    kn_http_route(b->http, "POST", "/mm/admin/drain", h_admin_drain, b);
    kn_http_route(b->http, "POST", "/mm/admin/rcon", h_admin_rcon, b);
    kn_http_route(b->http, NULL, "/api/player-count", h_player_count, b);
    kn_http_route(b->http, "POST", "/api/editor/presence", h_editor_presence, b);
    kn_http_route(b->http, NULL, "/social/player-count", h_player_count, b);
    kn_http_route(b->http, NULL, "/mm/player-count", h_player_count, b);
    kn_http_route(b->http, NULL, "/player-count", h_player_count, b); /* v10's social host (v10.js 211170) */
    kn_http_route(b->http, "GET", "/spins/wheels", h_spins_wheels, b);
    kn_http_set_fallback(b->http, h_not_found, b);
    return 0;
}
