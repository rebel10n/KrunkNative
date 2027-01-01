// KN_KRUNKER_OFFICIAL transport + session (client/include/krunker_net.h): the matchmaker requests,
// the WebSocket (browser on the web, an RFC 6455 client on http_conn.c natively) and the glue
// between krunker_link (packet translation) and the client's network state.
//
// Threads: the HTTP callbacks and krunker_net_tick run on the main thread; natively the socket
// has its own thread, which decodes and translates frames there (client_net_queue_packet and the
// on_client_socket_* events are made for a transport thread). Every use of the link (its ahNum,
// the input compression state) holds K.lock, so frames leave in encode order from both threads.
#include <krunker_net.h>
#include "klog.h"
#include <krunker_link.h>
#include <krunker_build_fetch.h> // the live Krunker build (a published build.json, else krunker_build.h)
#include <krunker_build_live.h>
#include <krunker_altcha.h>
#include <krunker_captcha.h>
#include <altcha_modal.h> // v10.0.7's Security Challenge card for the game socket's "cpt" and bCpt
#include <recent_lobbies.h>
#include <seek_prefs.h>
#include <seek_filter.h> // SEEK_LOBBY_* (the lobby flags of seek_prefs_lobby_ok)
#include <krunker_lobbies.h> // krunker_seek_region: the region a seek looks in (the ping race)
#include <krunker_account.h>
#include <krunker_checkout.h> // the real-money purchase's frames (krunker_net_send_account_frame) and answers
#include <ranked_route.h> // a ranked match's socket URL and host (v10's joinAssignment, ranked_ui.c)
#include <krunker_map_source.h>
#include <backend.h>
#include <html_ui.h>
#include <html_dom.h> // html_storage_get / set: the socket's saved testCode and display mode (socket_extras)
#include <ui_logic.h>
#include <i18n.h> // i18n_trf
#include <join_errors.h> // a failed join's text and place (join_errors.c)
#include <quick_play_retry.h> // a Quick Play search's full official game is tried again (kio_retry)
#include <cJSON.h>
#include <krunker_probe.h> // the input-bank probe: out_flush holds the frames while it asks (krunker_probe.h)
#include "../viewer/viewer_store.h" // a custom game's studio skins (viewer_skin_define)
#include <GLFW/glfw3.h> // glfwGetTime: the sync trace's second
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/websocket.h>
#elif !defined(_WIN32)
#include <http_conn.h>
#include <http_proxy.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#define KRUNKER_NATIVE_WS 1
#else // Windows: the game socket over WinHTTP's WebSocket (backend_winhttp.c: the Windows certificate store, the client's proxy)
#include <http_proxy.h>
#include "backend_winhttp.h"
#define KRUNKER_NATIVE_WS 1
#endif

#if KRUNKER_BUILD_SCHEMA != 1
#error "krunker_build.h: unknown schema (tools/krunker/extract_build.py)"
#endif

// The per-build values (matchmaker, regions, buildVersion, AHKEY, ...) are the current KrunkerBuild's
// (krunker_build_live.h), fetched before each join (KS_BUILD, krunker_build_fetch.h).
#define KRUNKER_DEFAULT_REGION (krunker_build()->regions[0]) // the prod list's first ("de-fra")
#define KRUNKER_HTTP_TIMEOUT_MS 8000
#define KRUNKER_WS_MAX_MESSAGE (4u * 1024u * 1024u)
// client->net_socket while the official socket is open: never a real descriptor (net.c's
// shutdown() of it fails harmlessly), distinct from net_web.c's 1
#define KRUNKER_FAKE_FD 0x4b524e00
// Find New Game through the matchmaker (krunker_net_seek_new): krunker.io's seek-game takes ONE
// excludeGame, so an answer that is another recent game is excluded in turn, at most this many
// times more, before the best answer so far is taken (recent_lobbies.h)
#define KRUNKER_SEEK_NEW_RETRIES 2
// the full games of the last Find New Game list (on_game_list): an answer naming one is never joined
#define KRUNKER_FULL_MAX 64
#define KRUNKER_ACCESS_MAX 4100 // an access token (JWT) + NUL

typedef enum {
    KS_OFF = 0,    // not in an official game
    KS_REGION,     // no region chosen or cached: the ping race picks it (krunker_seek_region_resolve, v10 getRegion)
    KS_ACCOUNT,    // the krunker.io account's fresh access token (krunker_account.h; a refresh may run)
    KS_BUILD,      // the current Krunker build (krunker_build_fetch.h: the published one, cached, or compiled)
    KS_LIST,       // Find New Game: GET /game-list, to pick a game this client was not in lately
    KS_TOKEN,      // GET /generate-token (after a captcha: the retry's fresh validation token)
    KS_SEEK,       // GET /seek-game
    KS_CAPTCHA,    // seek-game said CaptchaRequired: the player is solving Turnstile (krunker_captcha.h)
    KS_CONNECTING, // WebSocket opening
    KS_OPEN,
    KS_CLOSED,     // dropped / refused: the error screen; reconnect seeks again
} KrunkerState;

typedef struct OutFrame {
    struct OutFrame *next;
    size_t len;
    uint8_t data[];
} OutFrame;

static struct {
    Client *client;
    KrunkerState state;
    unsigned generation; // bumped per join / leave: late callbacks of an older attempt are ignored
    char game_id[96], region[48], token[512], matchmaker[512];
    // the game socket's host (v10's _6640: isInOtherRankedMatch compares it) and, for a ranked match's join
    // (krunker_net_join_match), the assignment's connection "host[:port]" ("" for a seek)
    char host[256], match[256];
    // the socket query's extras (krunker_link_socket_query), set when a join starts (main thread): tc= the saved
    // testCode, dm= the display mode (socket_extras); a queue hand-off's bpt= and port (krunker_net_join_queue: the
    // socket opens at host:queue_port with gameId + bpt, no seek)
    char test_code[128], display_mode[32];
    char bypass[512], queue_host[256], queue_port[16];
    int mm_override;          // KRUNKNATIVE_KRUNKER_MATCHMAKER / ?krunkerMM names another matchmaker
    // the matchmaker refused a seek for its build (InvalidVersion / NoServersMatchQuery): the builds tried
    // this join (a forced refresh, then the compiled one), at most one retry each
    int version_retries;
    char refused_build[2][64];
    // Find New Game (krunker_net_seek_new): the seek's excludeGame, the answers re-sought so far, and
    // the best of them (the least recent, rank as recent_lobbies_rank) to fall back on
    int seek_new, seek_new_retries;
    QuickPlayRetryFn qp_fn; // Quick Play's retry of this join's full answer (quick_play_retry.h): Find New Game's seek, or the join a search armed
    void *qp_user;
    unsigned qp_gen;        // quick_play_retry_generation() when the join began: a stop since drops its answer
    char exclude[96], fallback[96];
    int fallback_rank;
    // krunker_net_join_map: v10's ?play=<map> seek (dataQuery.i = the map, regionId "any"); play_host once the
    // matchmaker had no game on it (NoServersMatchQuery) and the seek went on with no map: the caller hosts it
    char seek_map[96];
    int play_host;
    char full[KRUNKER_FULL_MAX][RECENT_LOBBY_ID_MAX]; // the list's games at players >= max
    int full_count;
    // a reload's join (krunker_net_reload_join): the game the player was in; gone or full -> one
    // seek without it (no excludeGame) and a notice
    int reload;
    RecentLobbies recent; // the official games joined lately, most recent first (main thread)
    char ws_url[1024 + KRUNKER_ACCESS_MAX];
    char ws_log[1024];   // ws_url without the account's `at=`: what the log shows
    // FRVR's access token for this join (krunker_account_frvr_token: the account's, else the anonymous
    // session's), "" = none; seek-game's accessToken and the socket's at=. Never logged; wiped on leave.
    char access[KRUNKER_ACCESS_MAX];
    volatile int account_event; // the socket thread saw "a" ACCOUNT_RESPONSE: krunker_net_tick tells krunker_account
    volatile int points_event;  // the socket thread saw "ua" UPDATE_ACCOUNT's rankedPoints (the same, for the balance)
    // the rpcs sent for the windows (krunker_net_send_account_frame) waiting for their "_0" / "_1" answer:
    // v10's rpcHandlers[id] (deob-10.0.3.js 111537). Main thread only (sent and answered there).
    struct { unsigned id; char name[32]; } rpc_pending[4];
    int rpc_pending_n;
    // the account-scoped frames (KrunkerLinkIO.account_frame), socket thread -> krunker_net_tick (K.lock)
    char *acct_q[32];
    int acct_n;
    int connected;       // on_client_socket_connect was reported for this socket
    KrunkerLink link;
    pthread_mutex_t lock;
    // the main thread's pending error popup (krunker_net_tick)
    char notice[256];
    int notice_pending, captcha_pending;
    KrunkerAltcha altcha; // the "cpt" / bCpt challenge the main thread answers (the card, or slices without a page)
    int altcha_pending;
    int pow_shown;           // the challenge was taken up by the main thread (the card shown, or the slices begun)
    int altcha_card;         // it is on the Security Challenge card (altcha_modal.c), which answers it
    unsigned card_generation; // K.generation the card was shown in
    volatile int captcha_accepted; // the socket thread saw the server's "cptR": the card goes (_hideCaptcha)
    volatile int pow_result; // 2: the socket thread refused a "cpt" it cannot take (KRUNKER_LINK_EV_CAPTCHA)
    // the matchmaker's Turnstile (game.deob.js seek, :147445-147467): prompts so far this join (the live
    // client gives up after 2), the player's token until the retry's seek-game takes it (then wiped),
    // and whether the last seek carried one (a CaptchaRequired after it = the token was refused)
    int captcha_attempts, captcha_sent;
    int captcha_unavailable_retry; // no challenge could be shown here: the one seek without a token was tried (captcha_done)
    char captcha[KRUNKER_CAPTCHA_TOKEN_MAX + 1];
    // the matchmaker refused a validation token this join (InvalidClientValidationToken / ExpiredClientValidationToken):
    // a fresh one and one more seek, once per join (on_seek); the second refusal is shown
    int token_retries;
    // the player's texts the socket thread needs, looked up on the main thread per join (i18n is the
    // main thread's): {0} placeholders filled with i18n_replace where they are used
    struct {
        char error[160], map[160], closed[160];
        char ws_failed[200], ws_denied[200], ws_unreachable[200];
    } tpl;
    volatile int leave_unsupported; // a map nothing can show (kmap_tick, or an init naming none): krunker_net_tick leaves
    volatile int leave_closed;      // the server told us to close ("00" without keepOpen): krunker_net_tick leaves the game
    // init's map (krunker_map_source.h): the socket thread hands each init over (map_next, link_map), the
    // main thread resolves it (kmap_tick) while everything the link emits after it waits in held, in order
    KrunkerLinkInit map_next;
    int map_next_set, map_gate;  // K.lock
    NetPacket *held;             // K.lock
    size_t held_count, held_cap;
    KrunkerMapRequest map_req;   // main thread
    NetInitPacket map_init;
    int map_req_active;
    char map_label[64], map_why[200]; // the map nothing could show, and why (krunker_net_tick's message)
    volatile int leave_error;       // the server's "error" / "dc" ended the session: krunker_net_tick leaves the game
    char leave_text[300];           // leave_error's reason for the error screen (K.lock)
    char failure[300];              // the last error screen an official game ended on ("" = none since a join)
#ifdef __EMSCRIPTEN__
    EMSCRIPTEN_WEBSOCKET_T ws;
#elif defined(KRUNKER_NATIVE_WS)
    pthread_t thread;
    int thread_running;
    volatile int quit;
    int wake[2];
    OutFrame *out_head, *out_tail;
#ifdef _WIN32
    pthread_t sender;            // the socket's send side (ws_send_thread): frames wait on out_cv
    pthread_cond_t out_cv;
    KnWinWs *win;                // the open socket (K.lock)
    int win_done;                // the receive side ended: the sender drains and exits
#endif
#endif
} K = {.lock = PTHREAD_MUTEX_INITIALIZER
#ifdef KRUNKER_NATIVE_WS
       , .wake = {-1, -1}
#endif
#ifdef _WIN32
       , .out_cv = PTHREAD_COND_INITIALIZER
#endif
};

static void wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}

// krunker_net_join_queue's hand-off, taken by the join it starts (join() copies it into K and wipes it)
static struct {
    int set;
    char bypass[sizeof(K.bypass)], host[sizeof(K.queue_host)], port[sizeof(K.queue_port)];
} g_queue_next;

// krunker_net_join_map's map, taken by the join it starts (join() copies it into K.seek_map and clears it)
static char g_play_next[sizeof(K.seek_map)];

// ---------------------------------------------------------------- switches

#ifdef __EMSCRIPTEN__
static char *query(const char *name) { // malloc'd ?name= value, NULL when absent
    return (char *) EM_ASM_PTR({
        var v = null;
        try { v = new URLSearchParams(location.search).get(UTF8ToString($0)); } catch (e) {}
        return v !== null ? stringToNewUTF8(v) : 0;
    }, name);
}
#endif

// The env variable (native) / query parameter (web) into out; 1 = set and non-empty.
static int option(const char *env, const char *param, char *out, const size_t n) {
    out[0] = 0;
#ifdef __EMSCRIPTEN__
    (void) env;
    char *v = query(param);
    if (v) snprintf(out, n, "%s", v);
    free(v);
#else
    (void) param;
    const char *v = getenv(env);
    if (v) snprintf(out, n, "%s", v);
#endif
    return out[0] != 0;
}

// In-client unless the opt-out (krunker_net.h): KRUNKNATIVE_KRUNKER_JOIN / ?krunkerJoin = browser
// ("0" / "off" too); "client", "1" or unset = in-client (every native build has the game socket).
int krunker_net_in_client(void) {
    char v[32];
    if (!option("KRUNKNATIVE_KRUNKER_JOIN", "krunkerJoin", v, sizeof(v))) return 1;
    return strcmp(v, "browser") != 0 && strcmp(v, "0") != 0 && strcmp(v, "off") != 0;
}

// KRUNKNATIVE_KRUNKER_TRACE / ?krunkerTrace (krunker_net.h): 0 off (unset, "0"), 1 every frame and the
// sync line ("1", anything else), 2 the sync line only ("sync")
static int trace_mode(void) {
    static int cached = -1;
    if (cached < 0) {
        char v[8];
        if (!option("KRUNKNATIVE_KRUNKER_TRACE", "krunkerTrace", v, sizeof(v)) || !strcmp(v, "0")) cached = 0;
        else cached = !strcmp(v, "sync") ? 2 : 1;
    }
    return cached;
}

static int trace_on(void) { return trace_mode() == 1; }

static void trace_frame(const char *dir, const uint8_t *data, const size_t len) {
    if (!trace_on()) return;
    KrunkerFrame f;
    if (krunker_proto_decode(data, len, 0, &f) != KRUNKER_PROTO_OK) {
        KN_LOG_VERBOSE2("[krunker] %s (%zu bytes, undecodable)\n", dir, len);
        return;
    }
    // (an outgoing rpc: its arguments may be the account's access token, rpc LOGIN)
    if ((!strcmp(dir, "=>") && !strcmp(f.name, krunker_c2s_wire(KRUNKER_C2S_RPC))) ||
        !strcmp(f.name, krunker_s2c_wire(KRUNKER_S2C_ACCOUNT_RESPONSE)) || !strcmp(f.name, krunker_s2c_wire(KRUNKER_S2C_NEW_TOKEN))) {
        // the account's answer / a new session token: tokens are never logged
        KN_LOG_DEBUG1("[krunker] %s %s ah=%d (account data, not logged)\n", dir, f.name, f.ah_echo);
        krunker_frame_free(&f);
        return;
    }
    KrunkerBuf json = {0};
    const KrunkerValue args = KRUNKER_V_ARRAY(f.args, f.argc);
    krunker_value_to_json(&args, &json);
    KN_LOG_VERBOSE2("[krunker] %s %s ah=%d %.*s\n", dir, f.name, f.ah_echo, json.len > 600 ? 600 : (int) json.len, json.data ? (const char *) json.data : "");
    krunker_buf_free(&json);
    krunker_frame_free(&f);
}

// KRUNKNATIVE_DUMP_RECPS=<path> (a capture of v10's recipe table for the Junkyard, not a player's
// feature): the game server's "recps" answer (CRAFT_DATA_RESPONSE: the rows and the junk balance) is
// written to <path> as its raw JSON args, once it is an array (logged out it is null: asked again).
// recps_probe_tick sends the Junkyard's CRAFT_DATA_REQUEST (no args) on the open game socket, up to 8
// times 3 s apart, until that answer has been written.
static const char *recps_dump_path(void) {
    const char *p = getenv("KRUNKNATIVE_DUMP_RECPS");
    return p && *p ? p : NULL;
}

static int g_recps_tries, g_recps_done, g_recps_armed;
static double g_recps_next;

static void recps_dump_frame(const uint8_t *data, const size_t len) {
    const char *path = recps_dump_path();
    const char *const wire = krunker_s2c_wire(KRUNKER_S2C_CRAFT_DATA_RESPONSE); // NULL in a build without it (OPTIONAL_S2C)
    if (!path || !wire || g_recps_done) return;
    KrunkerFrame f;
    if (krunker_proto_decode(data, len, 0, &f) != KRUNKER_PROTO_OK) return;
    if (strcmp(f.name, wire) == 0 && f.argc > 0 && f.args[0].type == KRUNKER_ARRAY) {
        KrunkerBuf json = {0};
        const KrunkerValue args = KRUNKER_V_ARRAY(f.args, f.argc);
        krunker_value_to_json(&args, &json);
        FILE *out = json.data ? fopen(path, "w") : NULL;
        if (out) {
            fwrite(json.data, 1, json.len, out);
            fputc('\n', out);
            fclose(out);
            g_recps_done = 1;
        }
        KN_LOG_VERBOSE2("[krunker] recps: %zu bytes of args %s %s\n", json.len, out ? "written to" : "NOT written to", path);
        krunker_buf_free(&json);
    } else if (strcmp(f.name, wire) == 0) {
        printf("[krunker] recps: no rows yet (logged out or no table), asked again\n");
    }
    krunker_frame_free(&f);
}

// Asked only once "en" is out (the player is in the game: the live server refuses recps before it with
// "Socket error" 000008), 2 s after it so the spawn is in.
static void recps_probe_tick(void) {
    if (!recps_dump_path() || K.state != KS_OPEN) return;
    const double now = glfwGetTime();
    pthread_mutex_lock(&K.lock);
    const int joined = K.link.joined;
    if (joined && !g_recps_armed) {
        g_recps_armed = 1;
        g_recps_next = now + 2.0;
    }
    if (joined && g_recps_armed && !g_recps_done && g_recps_tries < 8 && now >= g_recps_next) {
        g_recps_next = now + 3.0;
        g_recps_tries++;
        const int sent = krunker_link_send(&K.link, krunker_c2s_wire(KRUNKER_C2S_CRAFT_DATA_REQUEST), NULL, 0);
        KN_LOG_VERBOSE2("[krunker] recps: request %d %s\n", g_recps_tries, sent ? "sent" : "not sent");
    }
    pthread_mutex_unlock(&K.lock);
}

// The main thread shows the pending notice in krunker_net_tick: an error popup the player stays in
// the game past. A failure that ends the join is not a notice: present_failure shows it on the Lost
// Connection screen. A join that works shows nothing (no toast): the loading screen and the game do.
static void set_popup_notice(const int captcha, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void set_popup_notice(const int captcha, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(K.notice, sizeof(K.notice), fmt, ap);
    va_end(ap);
    K.notice_pending = 1;
    if (captcha) K.captcha_pending = 1;
}

// A failure that ends the join (or the session): the Lost Connection screen (on_client_socket_failed),
// or, when the player is in a game and stays in it, v10's error popup over that game (join_errors.h).
static void present_failure(const char *text) {
    Client *client = K.client;
    snprintf(K.failure, sizeof(K.failure), "%s", text ? text : "");
    if (join_error_place(client && client->net_connected) == JOIN_ERROR_POPUP) {
        set_popup_notice(0, "%s", text); // not reached: join_error_place is the error screen (v10)
    } else if (client) {
        // final, like servers_ui.c fatal_error: no transport retries it (menu_poll_connection would
        // keep the spinner up), the error screen's Retry seeks again (krunker_net_reconnect)
        client->net_hold_retry = 1;
        on_client_socket_failed(client, text);
    }
}

// ---------------------------------------------------------------- link I/O

#define KRUNKER_HELD_MAX 8192 // packets kept while init's map loads (states beyond this are dropped)

// K.lock held (every link call is)
static void held_push(const NetPacket *packet) {
    if (K.held_count >= KRUNKER_HELD_MAX && packet->type == NET_PACKET_STATE) return;
    if (K.held_count == K.held_cap) {
        const size_t cap = K.held_cap ? K.held_cap * 2 : 64;
        NetPacket *grown = realloc(K.held, cap * sizeof(*grown));
        if (!grown) return;
        K.held = grown;
        K.held_cap = cap;
    }
    K.held[K.held_count++] = *packet;
}

static void link_emit(void *user, const NetPacket *packet) {
    (void) user;
    if (!K.client) return;
    if (K.map_gate) { // init's map is still loading (kmap_tick): after it, in order
        held_push(packet);
        return;
    }
    NetPacket out = *packet;
    krunker_link_uids_in(&K.link, &out); // the official server's object uids -> the client's map objects (krunker_link_world.c)
    client_net_log_packet("<=", (NetPacketType) out.type, out.payload, out.length);
    client_net_queue_packet(K.client, &out);
}

static void link_send(void *user, const uint8_t *frame, const size_t len);

static void kmap_fail(int index, const char *custom_id, const char *why);

static void host_challenge_failed(void); // K.lock held (below, with the hosting state)

static void link_event(void *user, const KrunkerLinkEvent kind, const char *text) {
    (void) user;
    KN_LOG_VERBOSE2("[krunker] %s%s\n", kind == KRUNKER_LINK_EV_CAPTCHA ? "captcha required " : "", text ? text : "");
    char out[300];
    switch (kind) {
        case KRUNKER_LINK_EV_HOST_FAILED: // the guest host's bCpt was refused or not solved: custom.tryagain
            host_challenge_failed();
            break;
        case KRUNKER_LINK_EV_CAPTCHA: // a "cpt" krunker_altcha cannot answer (not SHA-256/384/512, too big): logged by the
            K.pow_result = 2;         // tick; the link's "CAPTCHA FAILED" error (EV_ERROR, next) ends the session
            break;
        case KRUNKER_LINK_EV_ERROR: // the session is over (v10: the error screen): krunker_net_tick leaves
            snprintf(K.leave_text, sizeof(K.leave_text), "%s", i18n_replace(out, sizeof(out), K.tpl.error, 1, I18N_ARGV(text ? text : "error")));
            K.leave_error = 1;
            break;
        case KRUNKER_LINK_EV_UNSUPPORTED: // an init naming no map: nothing to show, krunker_net_tick leaves
            kmap_fail(K.link.unsupported_map, NULL, text);
            break;
        case KRUNKER_LINK_EV_CLOSE: // "00" without keepOpen: the live client closes its socket; krunker_net_tick leaves
            K.leave_closed = 1;
            break;
        case KRUNKER_LINK_EV_JOINED: // no toast: the loading screen and then the game show the join
            break;
        case KRUNKER_LINK_EV_ACCOUNT: // "a": the account is signed in on this socket (krunker_net_tick tells krunker_account)
            K.account_event = 1;
            break;
        case KRUNKER_LINK_EV_ACCOUNT_POINTS: // "ua": the account's rankedPoints changed (krunker_net_tick)
            K.points_event = 1;
            break;
        case KRUNKER_LINK_EV_CAPTCHA_ACCEPTED: // "cptR": krunker_net_tick hides the Security Challenge card
            K.captcha_accepted = 1;
            break;
        default:
            break;
    }
}

// "cc" with K.lock released: natively the evaluation (QuickJS) may take ~250 ms, the main thread's
// sends must not wait for it (the link's state is not touched meanwhile; ccr is encoded after it)
static int link_cheat(void *user, const char *nonce, const char *ciphertext_b64, KrunkerCcr *out) {
    (void) user;
#ifdef KRUNKER_NATIVE_WS
    pthread_mutex_unlock(&K.lock);
    const int rc = krunker_cheat_answer(nonce, ciphertext_b64, out);
    pthread_mutex_lock(&K.lock);
    return rc;
#else
    return krunker_cheat_answer(nonce, ciphertext_b64, out);
#endif
}

// "cpt" and the guest host's bCpt (ALTCHA proof of work): handed to the main thread, which shows v10.0.7's Security
// Challenge card for it (showCaptcha, deob-10.0.7.js:98801-98806, :119737-119738; altcha_modal.c) and sends the
// player's answer. Without a page for the card krunker_net_tick solves it in slices itself, so the frame loop never
// stalls on it (natively the socket thread once solved it at once, with nothing shown).
#define KRUNKER_ALTCHA_SLICE 20000L // numbers per frame on the web (a few ms)
static int link_altcha(void *user, const char *alg, const char *challenge, const char *salt, const char *signature, const long max, char **payload) {
    (void) user;
    (void) payload;
    if (krunker_altcha_begin(&K.altcha, alg, challenge, salt, signature, max) != 0) return -1;
    K.altcha_pending = 1;
    K.pow_shown = 0; // a newer challenge is shown afresh
    return 1;
}

// init (socket thread, K.lock held): the map is resolved on the main thread (kmap_tick); until then the
// link's packets wait (link_emit). A newer init supersedes one not picked up yet, and what was held for
// the older round goes.
static void link_map(void *user, KrunkerLinkInit *info) {
    (void) user;
    if (K.map_next_set) cJSON_Delete(K.map_next.custom), cJSON_Delete(K.map_next.custom_skins);
    K.map_next = *info;
    info->custom = NULL;
    info->custom_skins = NULL;
    K.map_next_set = 1;
    K.map_gate = 1;
    K.held_count = 0;
}

// the map source's network (an index past krunker_maps.h's table): the client's HTTP, its proxy
static int kmap_fetch(const char *url, KrunkerMapFetchDone done, void *ctx) {
#ifdef __EMSCRIPTEN__
    return backend_http_request("GET", url, NULL, done, ctx); // gapi answers Access-Control-Allow-Origin: *
#else
    return backend_http_get_external(url, 20000, done, ctx);
#endif
}

// main thread: a new socket / leaving drops init's map state
static void kmap_reset(void) {
    if (K.map_req_active) krunker_map_request_cancel(&K.map_req);
    K.map_req_active = 0;
    pthread_mutex_lock(&K.lock);
    if (K.map_next_set) cJSON_Delete(K.map_next.custom), cJSON_Delete(K.map_next.custom_skins);
    K.map_next.custom = NULL;
    K.map_next.custom_skins = NULL;
    K.map_next_set = K.map_gate = 0;
    K.held_count = 0;
    pthread_mutex_unlock(&K.lock);
}

// K.lock held
static void kmap_fail(const int index, const char *custom_id, const char *why) {
    if (custom_id && custom_id[0]) snprintf(K.map_label, sizeof(K.map_label), "%s", custom_id);
    else snprintf(K.map_label, sizeof(K.map_label), "%d", index);
    snprintf(K.map_why, sizeof(K.map_why), "%s", why && why[0] ? why : "unknown map");
    // nothing the server sends after an init we cannot play reaches the game: the link's packets are held
    // until krunker_net_tick leaves (krunker_net_leave -> kmap_reset drops them)
    K.map_gate = 1;
    K.leave_unsupported = 1;
}

// main thread, every frame: resolve init's map; when it is ready, it joins the client's map list and
// INIT (with that slot) goes out, then what the link held meanwhile
static void kmap_tick(Client *client) {
    KrunkerLinkInit next;
    int have_next = 0;
    pthread_mutex_lock(&K.lock);
    if (K.map_next_set) {
        next = K.map_next;
        K.map_next.custom = NULL;
        K.map_next.custom_skins = NULL;
        K.map_next_set = 0;
        have_next = 1;
    }
    pthread_mutex_unlock(&K.lock);
    if (have_next) {
        // the custom game's studio skins join the store (setCustomSkins + skinManager.setSkin, deob-10.0.3.js:256798-256830):
        // ids from VIEWER_CUSTOM_SKIN_MIN, objects only
        int defined = 0;
        const cJSON *skin;
        cJSON_ArrayForEach(skin, next.custom_skins) {
            const double id = skin->string ? strtod(skin->string, NULL) : -1.0;
            if (id >= VIEWER_CUSTOM_SKIN_MIN && id <= 2147483647.0 && cJSON_IsObject(skin)) defined += viewer_skin_define((int) id, skin);
        }
        if (defined) KN_LOG_VERBOSE2("[krunker] %d custom skin%s\n", defined, defined == 1 ? "" : "s");
        cJSON_Delete(next.custom_skins);
        if (K.map_req_active) krunker_map_request_cancel(&K.map_req);
        krunker_map_request_begin(&K.map_req, next.map_index, next.custom, next.custom_id);
        K.map_init = next.init;
        K.map_req_active = 1;
    }
    if (!K.map_req_active || !client) return;
    const cJSON *json = NULL;
    char why[200];
    const KrunkerMapStatus status = krunker_map_request_poll(&K.map_req, &json, why, sizeof(why));
    if (status == KRUNKER_MAP_PENDING) return;
    K.map_req_active = 0;
    const int index = K.map_req.index;
    if (status == KRUNKER_MAP_READY) {
        const int slot = client_map_list_add(client, json);
        if (slot >= 0) {
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "name"));
            KN_LOG_VERBOSE2("[krunker] map %d%s%s: %s (map slot %d)\n", index, K.map_req.custom_id[0] ? ", custom " : "", K.map_req.custom_id,
                   name ? name : "?", slot);
            client_set_custom_game_id(client, json, K.map_req.custom_id); // GAME.COOKIES' key for this custom game
            pthread_mutex_lock(&K.lock);
            if (!K.map_next_set) { // (a newer init that came meanwhile keeps the gate: its own map is next)
                // the round's GameObject uids, before the INIT and what was held go out (krunker_link_world.c)
                MapGameUids uids;
                const int built = map_game_uids_build(&uids, json, K.link.host_id[0] != 0); // generate's isCustom = !!host
                krunker_link_set_uids(&K.link, built ? &uids : NULL);
                KN_LOG_VERBOSE2("[krunker] map %d: %s\n", index, built ? "object uids translated (v10 GameObject numbering)" : "object uids as sent");
                K.map_init.map_index = slot;
                NetPacket packet;
                memset(&packet, 0, sizeof(packet));
                packet.type = NET_PACKET_INIT;
                packet.length = sizeof(K.map_init);
                memcpy(packet.payload, &K.map_init, sizeof(K.map_init));
                K.map_gate = 0;
                link_emit(NULL, &packet);
                for (size_t i = 0; i < K.held_count; i++) link_emit(NULL, &K.held[i]);
                K.held_count = 0;
            }
            pthread_mutex_unlock(&K.lock);
            return;
        }
        snprintf(why, sizeof(why), "out of memory");
    }
    printf("[krunker] map %d%s%s cannot be shown: %s\n", index, K.map_req.custom_id[0] ? ", custom " : "", K.map_req.custom_id, why);
    pthread_mutex_lock(&K.lock);
    K.link.unsupported_map = index;
    K.held_count = 0;
    kmap_fail(index, K.map_req.custom_id, why);
    pthread_mutex_unlock(&K.lock);
}

// The account-scoped frames ("a", "ua", "uf", "bpdl", "bppd", "chg", "uchp", "cln", "ub", "chlR", "chgC") for the main thread
// (krunker_net_account_listen). Called under K.lock (the link runs under it).
static void link_account_frame(void *user, const char *json, const size_t len) {
    (void) user;
    if (K.acct_n >= (int) (sizeof(K.acct_q) / sizeof(K.acct_q[0]))) return; // (the main thread drains every frame)
    char *copy = malloc(len + 1);
    if (!copy) return;
    memcpy(copy, json, len);
    copy[len] = 0;
    K.acct_q[K.acct_n++] = copy;
}

static KrunkerNetAccountFn g_acct_fn, g_checkout_fn;
static KrunkerVoucherFn g_voucher_fn;
void krunker_net_account_listen(const KrunkerNetAccountFn fn) { g_acct_fn = fn; }
void krunker_net_checkout_listen(const KrunkerNetAccountFn fn) { g_checkout_fn = fn; }
void krunker_net_voucher_listen(const KrunkerVoucherFn fn) { g_voucher_fn = fn; }

// "vr" [funds | null, message] (iííìïíï, deob-10.0.4.js:221042): the funds are set and the message shown (the listener)
static void voucher_answer(const cJSON *frame) {
    if (!g_voucher_fn) return;
    const cJSON *funds = cJSON_GetArrayItem(frame, 1), *msg = cJSON_GetArrayItem(frame, 2);
    const char *text = cJSON_GetStringValue(msg);
    char num[64];
    if (!text && cJSON_IsNumber(msg)) { // `${msg}`
        snprintf(num, sizeof(num), "%g", msg->valuedouble);
        text = num;
    }
    g_voucher_fn(cJSON_IsNumber(funds), cJSON_IsNumber(funds) ? funds->valuedouble : 0, text ? text : "");
}

static void account_frames_drop(void) {
    pthread_mutex_lock(&K.lock);
    for (int i = 0; i < K.acct_n; i++) free(K.acct_q[i]);
    K.acct_n = 0;
    pthread_mutex_unlock(&K.lock);
}

// An rpc's answer ["_0" | "_1", rpcId, results...] (RPC_SUCCESS / RPC_ERROR, deob-10.0.3.js 111438-111452:
// rpcHandlers[rpcId] resolves / rejects with the results, an unknown id is dropped): the listener gets the
// rpc's name in the id's place (["_0", "dsl", results...]), so it needs no counter. 1 = pass it on.
static int rpc_answer(cJSON *frame, const char *label) {
    if (strcmp(label, "_0") && strcmp(label, "_1")) return 1;
    const cJSON *id = cJSON_GetArrayItem(frame, 1);
    if (!cJSON_IsNumber(id)) return 0;
    for (int i = 0; i < K.rpc_pending_n; i++) {
        if (K.rpc_pending[i].id != (unsigned) id->valuedouble) continue;
        cJSON_ReplaceItemInArray(frame, 1, cJSON_CreateString(K.rpc_pending[i].name));
        K.rpc_pending[i] = K.rpc_pending[--K.rpc_pending_n];
        return 1;
    }
    return 0; // the LOGIN rpc's (its "a" is the answer, on_login_token), or none waiting
}

static void account_frames_tick(void) {
    char *q[32];
    pthread_mutex_lock(&K.lock);
    const int n = K.acct_n;
    memcpy(q, K.acct_q, sizeof(char *) * (size_t) n);
    K.acct_n = 0;
    pthread_mutex_unlock(&K.lock);
    for (int i = 0; i < n; i++) {
        cJSON *frame = cJSON_Parse(q[i]);
        const char *label = cJSON_GetStringValue(cJSON_GetArrayItem(frame, 0));
        if (!label || K.state == KS_OFF) {
        } else if (!strcmp(label, "vr")) {
            voucher_answer(frame);
        } else if (krunker_checkout_label(label)) {
            if (g_checkout_fn) g_checkout_fn(label, frame);
        } else if (g_acct_fn && rpc_answer(frame, label)) {
            g_acct_fn(label, frame);
        }
        cJSON_Delete(frame);
        free(q[i]);
    }
}

// socket.rpc(name, ...args) (deob-10.0.3.js 111529-111540): send(RPC "_0", rpcCounter++, name, ...args) and
// remember the id for its "_0" / "_1" answer (rpc_answer). Main thread, K.lock held by the caller.
static int send_rpc(const char *name, const KrunkerValue *args, const size_t argc) {
    if (K.rpc_pending_n >= (int) (sizeof(K.rpc_pending) / sizeof(K.rpc_pending[0]))) return 0;
    const int id = krunker_link_rpc(&K.link, name, args, argc); // the link's rpcCounter (shared with its own bCpt)
    if (id < 0) return 0;
    K.rpc_pending[K.rpc_pending_n].id = (unsigned) id;
    snprintf(K.rpc_pending[K.rpc_pending_n].name, sizeof(K.rpc_pending[0].name), "%s", name);
    K.rpc_pending_n++;
    return 1;
}

// {key: number} and nothing else
static int one_number(const cJSON *o, const char *key) {
    return cJSON_IsObject(o) && o->child && !o->child->next && o->child->string && !strcmp(o->child->string, key) && cJSON_IsNumber(o->child);
}

// ["cln", action, ...] in one of the shapes v10.0.7's Clans window sends (deob-10.0.7.js 220405-220475, 223013):
// n the args after the name (the action included), a2 / a3 the two after the action
static int clan_frame_ok(const double action, const int n, const cJSON *a2, const cJSON *a3) {
    if (action == 1 || action == 2) // sendReq(1 | 2): create / join, the tag (or 1: an empty input)
        return n == 2 && (cJSON_IsString(a2) || (cJSON_IsNumber(a2) && a2->valuedouble == 1));
    if (action == 3) return n == 1 || (n == 2 && (cJSON_IsString(a2) || cJSON_IsNumber(a2))); // sendReq(3): the clan page
    if (action == 4) return n == 2 && cJSON_IsNumber(a2) && a2->valuedouble == 1; // delClanConfirmed: leave / delete
    if (action == 5) return n == 2 && cJSON_IsNumber(a2);                        // kick(id)
    if (action == 6) return n == 3 && cJSON_IsNumber(a2) && one_number(a3, "r");  // updRol(id): id, {r}
    if (action == 7)                                                               // chngFunds(wd): kr, {wd}
        return n == 3 && cJSON_IsNumber(a2) && one_number(a3, "wd") && (a3->child->valuedouble == 0 || a3->child->valuedouble == 1);
    if (action == 9) return n == 2 && cJSON_IsString(a2);                        // updateDis: the Discord link
    return 0;
}

// The windows' requests over the game socket while the krunker.io account is the active one (v10
// sends them there: _33978.send(...)). The reads, the claims v10 makes from the menu (the Daily Spin's: it grants
// the account its ticket, doc/v10/daily-spin.md), the voucher redeem (it grants KR) and the real-money purchases'
// Xsolla requests (kio_checkout.c; the shapes: krunker_checkout_frame_ok). KR purchases and spins go through the
// krunker.io API (kio_store_write).
//   ["xst" | "xpurchase" | "xstb" | "xstp" | "xstbp" | "xstbpl", ...]  a purchase's PayStation token, answered
//                     "xst" [token, sandbox]; ["xsin", invoice] a payment done (krunker_checkout.h)
//   ["bpdl"]          DATA_LOADED: the battle pass's data (answered "bpdl" / "bppd"; v10:209854, 212301)
//   ["vcln"]          OPEN_CLAN_TAB (v10:213455)
//   ["cln", action, ...] the Clans window's io.send(CLAN, ...) as v10.0.7 encodes it (deob-10.0.7.js
//                     220405-220509, 223013), answered "cln" [msg, data, ok, action] (CLAN_RESPONSE) or, for a
//                     leave / delete, "clnL" (CLAN_LEAVE_RESPONSE): sendReq(a, v) = [a, v || input || 1] for
//                     1 create (tag) / 2 join (tag) / 3 the player's clan page; delClanConfirmed [4, 1]; kick
//                     [5, id]; updRol [6, id, {r}]; chngFunds [7, kr, {wd}]; updateDis [9, link] (clan_frame_ok)
//   ["clnR", id, ok]  updReq: a join request accepted (1) or declined (0) (CLAN_REQUEST, :220424)
//   ["clnRA"]         decAll: every request declined (:220475)
//   ["clan-transfer-initiate", name] / ["clan-transfer-cancel"] / ["clan-transfer-respond", accept]
//                     the ownership transfer's rpcs (rpc(name, ...args), :220556, :220631, :220638); answered
//                     ["_0" | "_1", name, results...] (rpc_answer) as the Daily Spin's
//   ["recps"], ["crft", SID]  the Junkyard's recipes and a craft (answered "recps" / "crftr"), once in the game
//   ["uploadP", dataURL]  UPLOAD_PROFILE_PICTURE: a premium account's profile picture, the PNG as the FileReader's data
//                     URL (deob-10.0.7.js:223508-223524); answered "upPR" (done) or "upR" [message, 1] (account_ui.c)
//   ["fo", name, 1 | 0]  FOLLOW_PLAYER: window 5's Remove Friend (0) and the Inbox's Follow Back (1), deob-10.0.7.js:227034-227047
//   ["fvM", kind, id, flag]  FAVORITE_MAPMOD: a map (0) or mod (1) starred (true) or not (deob-10.0.7.js:228236), no answer
//   ["vo", code]      REDEEM_VOUCHER (v10 sends it straight, deob-10.0.4.js:221047): grants KR, answered "vr"
//                     [funds | null, message] (kio_store_voucher_answer)
//   ["dsl"]           the Daily Spin claim, sent as v10's rpc(DAILY_SPIN_CLAIM) = ["_0", rpcId, "dsl"]
//                     (deob-10.0.3.js 164136, rpc 111529-111540); answered ["_0", "dsl"] / ["_1", "dsl", err]
//                     (rpc_answer) and, on success, the push ["dslr", {ticketId}] (111361, 261748-261756)
int krunker_net_send_account_frame(const cJSON *frame) {
    const char *name = cJSON_GetStringValue(cJSON_GetArrayItem(frame, 0));
    const int n = cJSON_GetArraySize(frame) - 1;
    if (!name || K.state != KS_OPEN) return 0;
    if (!strcmp(name, "dsl") && n == 0) {
        pthread_mutex_lock(&K.lock);
        const int sent = send_rpc("dsl", NULL, 0);
        pthread_mutex_unlock(&K.lock);
        return sent;
    }
    const cJSON *a1 = cJSON_GetArrayItem(frame, 1), *a2 = cJSON_GetArrayItem(frame, 2);
    if (!strncmp(name, "clan-transfer-", 14)) { // the ownership transfer's rpcs, in v10.0.7's shapes
        KrunkerValue rarg[1];
        size_t rn = 0;
        char who[128];
        if (!strcmp(name, "clan-transfer-initiate") && n == 1 && cJSON_IsString(a1)) {
            snprintf(who, sizeof(who), "%s", a1->valuestring);
            rarg[rn++] = KRUNKER_V_STR(who);
        } else if (!strcmp(name, "clan-transfer-respond") && n == 1 && cJSON_IsBool(a1)) {
            rarg[rn++] = KRUNKER_V_BOOL(cJSON_IsTrue(a1));
        } else if (strcmp(name, "clan-transfer-cancel") || n != 0) {
            return 0;
        }
        pthread_mutex_lock(&K.lock);
        const int sent = send_rpc(name, rn ? rarg : NULL, rn);
        pthread_mutex_unlock(&K.lock);
        return sent;
    }
    int ok = 0;
    if ((!strcmp(name, "bpdl") || !strcmp(name, "vcln")) && n == 0) ok = 1;
    // the ad-gated claims, sent after KrunkNative's placeholder ad (kn_ad.h, doc/v10/ads.md): the Free KR wheel's
    // AD_STARTED / AD_LOADED / AD_FAILED / AD_FINISHED (sfkr / lfkr / fkrf / fkr, answered "spinKR", deob-10.0.5.js:222644),
    // the end screen's 2x XP (rqdxp, answered "rrqdxp", :227961-227963), a battle pass card (bpclm [id], answered "bpclmr",
    // :217588-217593) and a video ad's CUSTOM_VIDEO_AD state (vad [1 | 2 | 3 | -1], :227964-227981)
    if ((!strcmp(name, "sfkr") || !strcmp(name, "lfkr") || !strcmp(name, "fkrf") || !strcmp(name, "fkr") || !strcmp(name, "rqdxp") ||
         !strcmp(name, "bpclmAll")) && n == 0)
        ok = 1;
    if (!strcmp(name, "bpclm") && n == 1 && cJSON_IsNumber(cJSON_GetArrayItem(frame, 1))) ok = 1;
    if (!strcmp(name, "vad") && n == 1 && cJSON_IsNumber(cJSON_GetArrayItem(frame, 1))) {
        const int s = cJSON_GetArrayItem(frame, 1)->valueint;
        ok = s == 1 || s == 2 || s == 3 || s == -1;
    }
    if (!strcmp(name, "cln") && cJSON_IsNumber(a1)) ok = clan_frame_ok(a1->valuedouble, n, a2, cJSON_GetArrayItem(frame, 3));
    if (!strcmp(name, "clnR") && n == 2 && cJSON_IsNumber(a1) && cJSON_IsNumber(a2) && (a2->valuedouble == 0 || a2->valuedouble == 1)) ok = 1;
    if (!strcmp(name, "clnRA") && n == 0) ok = 1;
    if (!strcmp(name, "vo") && n == 1 && cJSON_IsString(cJSON_GetArrayItem(frame, 1))) ok = 1;
    // the Junkyard (v10_junkyard.c): CRAFT_DATA_REQUEST ["recps"] and CRAFT_REQUEST ["crft", SID] (deob-10.0.7.js:137938,
    // :220777), answered "recps" / "crftr". Only once the player is in the game: before it the live server refuses
    // recps with "Socket error" 000008 (the KRUNKNATIVE_DUMP_RECPS probe above)
    if (((!strcmp(name, "recps") && n == 0) || (!strcmp(name, "crft") && n == 1 && cJSON_IsNumber(cJSON_GetArrayItem(frame, 1))))) {
        pthread_mutex_lock(&K.lock);
        ok = K.link.joined;
        pthread_mutex_unlock(&K.lock);
    }
    if (!strcmp(name, "uploadP") && n == 1 && cJSON_IsString(cJSON_GetArrayItem(frame, 1)) &&
        !strncmp(cJSON_GetArrayItem(frame, 1)->valuestring, "data:", 5))
        ok = 1;
    // FAVORITE_MAPMOD ["fvM", kind 0 map | 1 mod, id, flag]: the Games / Mods windows' star (favoriteM, deob-10.0.7.js:228236)
    if (!strcmp(name, "fvM") && n == 3 && cJSON_IsNumber(a1) && (a1->valuedouble == 0 || a1->valuedouble == 1) &&
        cJSON_IsNumber(a2) && a2->valuedouble >= 1 && cJSON_IsBool(cJSON_GetArrayItem(frame, 3)))
        ok = 1;
    // FOLLOW_PLAYER ["fo", name, 1 | 0]: window 5's Remove Friend and the Inbox's Follow Back (followPlayer / deleteFollower,
    // deob-10.0.7.js:227034-227047), no answer
    if (!strcmp(name, "fo") && n == 2 && cJSON_IsString(a1) && a1->valuestring[0] && strlen(a1->valuestring) <= 64 && cJSON_IsNumber(a2) &&
        (a2->valuedouble == 0 || a2->valuedouble == 1))
        ok = 1;
    if (krunker_checkout_frame_ok(frame)) ok = 1; // the real-money purchase's requests, in v10's shapes (krunker_checkout.h)
    if (!ok || n > 10) return 0;
    KrunkerValue args[10], kv[10][2];
    char key[10][8];
    for (int i = 0; i < n; i++) {
        const cJSON *v = cJSON_GetArrayItem(frame, i + 1);
        if (cJSON_IsNumber(v)) args[i] = KRUNKER_V_NUM(v->valuedouble);
        else if (cJSON_IsString(v)) args[i] = KRUNKER_V_STR(v->valuestring); // the frame outlives the send (a data URL is long)
        else if (cJSON_IsBool(v)) args[i] = KRUNKER_V_BOOL(cJSON_IsTrue(v));
        else if (cJSON_IsObject(v) && v->child && !v->child->next && v->child->string && cJSON_IsNumber(v->child) &&
                 strlen(v->child->string) < sizeof(key[i])) { // a one-number object: the clan frames' {r} / {wd} (clan_frame_ok)
            snprintf(key[i], sizeof(key[i]), "%s", v->child->string);
            kv[i][0] = KRUNKER_V_STR(key[i]);
            kv[i][1] = KRUNKER_V_NUM(v->child->valuedouble);
            args[i] = KRUNKER_V_MAP(kv[i], 1);
        } else args[i] = KRUNKER_V_NIL;
    }
    pthread_mutex_lock(&K.lock);
    const int sent = krunker_link_send(&K.link, name, n ? args : NULL, (size_t) n);
    pthread_mutex_unlock(&K.lock);
    return sent;
}

// The "q" syncTimes' clock (krunker_link.h now_ms): the same one for the "k" arrivals and the frames
static double link_now_ms(void *user) {
    (void) user;
    return glfwGetTime() * 1000.0;
}

// krunker_net_host_custom's one request. The socket thread records the answer (link_custom, under K.lock);
// the main thread delivers it (host_custom_tick) once, with the timeout. `active` is written by the main
// thread only, so the tick reads it unlocked.
#define KRUNKER_CUSTOM_TRYAGAIN "Please try again." // v10's custom.tryagain
static struct {
    int active;                // a request waits for its answer or for its timeout
    int replied;               // the answer came (link_custom)
    double deadline;           // glfwGetTime() at which the wait ends unanswered (the HTTP timeout)
    KrunkerHostDoneFn done;
    void *user;
    char game_id[sizeof(K.game_id)], error[256]; // the answer (K.lock)
    // the request's config as the codec's values (krunker_link_host_custom keeps a pointer to `value` until its
    // "custom" goes: a guest's waits for the bCpt challenge): the cJSON its strings point into and the slot block
    cJSON *config;
    KrunkerValue *pool, value;
} hosting;

static void hosting_free_config(void) { // K.lock held, or the socket thread gone
    cJSON_Delete(hosting.config);
    free(hosting.pool);
    hosting.config = NULL;
    hosting.pool = NULL;
}

// KRUNKER_LINK_EV_HOST_FAILED (the socket thread, or the web's slices; K.lock held): the request's answer is v10.0.3's
// custom.tryagain (deob-10.0.3.js:229994), delivered by host_custom_tick
static void host_challenge_failed(void) {
    if (hosting.active && !hosting.replied) {
        hosting.replied = 1;
        hosting.game_id[0] = 0;
        snprintf(hosting.error, sizeof(hosting.error), "%s", KRUNKER_CUSTOM_TRYAGAIN);
    }
    hosting_free_config();
}

// a game id as krunker.io writes it ("NY:bbbbb"): [A-Za-z0-9:_-] (krunker_lobbies.c id_ok, krunker_net_invite_link)
static int game_id_ok(const char *id) {
    if (!id[0] || strlen(id) >= sizeof(K.game_id)) return 0;
    for (const char *p = id; *p; p++) {
        if (!(isalnum((unsigned char) *p) || *p == ':' || *p == '_' || *p == '-')) return 0;
    }
    return 1;
}

// the socket thread, K.lock held (krunker_link_on_frame): an answer while a request waits is its answer; a late
// one (after the timeout) or none is dropped
static void link_custom(void *user, const char *message, const char *game_id, const int teams) {
    (void) user;
    (void) teams;
    if (!hosting.active || hosting.replied) {
        printf("[krunker] custom game: an answer with no request waiting is dropped\n");
        return;
    }
    hosting.replied = 1;
    hosting.game_id[0] = hosting.error[0] = 0;
    if (game_id[0]) {
        if (game_id_ok(game_id)) snprintf(hosting.game_id, sizeof(hosting.game_id), "%s", game_id);
        else snprintf(hosting.error, sizeof(hosting.error), "%s", KRUNKER_CUSTOM_TRYAGAIN);
    } else {
        snprintf(hosting.error, sizeof(hosting.error), "%s", message); // the server's refusal, as its host window shows it
    }
}

static void link_setup(void) {
    const KrunkerLinkIO io = {.emit = link_emit, .send = link_send, .event = link_event, .cheat = link_cheat, .altcha = link_altcha,
                              .map = link_map, .account_frame = link_account_frame, .now_ms = link_now_ms, .custom = link_custom,
                              .user = NULL};
    krunker_map_source_set_fetch(kmap_fetch);
    krunker_link_init(&K.link, &io, krunker_build()->ahkey);
}

// ---------------------------------------------------------------- socket state -> client

static void socket_opened(void) {
    Client *client = K.client;
    pthread_mutex_lock(&client->net_lock);
    client->net_socket = KRUNKER_FAKE_FD;
    pthread_mutex_unlock(&client->net_lock);
    K.connected = 1;
    quick_play_retry_end(); // the game took the player: a Quick Play search is over
    printf("[krunker] connected to %s\n", K.ws_log);
    on_client_socket_connect(client);
}

// "none" or the text in quotes (the disconnect line's tail)
static void tail_text(char *out, const size_t n, const char *text) {
    if (text && text[0]) snprintf(out, n, "\"%s\"", text);
    else snprintf(out, n, "none");
}

// The disconnect line's tail: the age of the last "q" window sent, the last frame type sent and received, the
// server's error text and its Close reason (names and server text only: no ids, no tokens). K.lock.
static void socket_tail(char *out, const size_t n, const char *server_reason) {
    char sent[sizeof(K.link.last_sent)], recv[sizeof(K.link.last_recv)], error[sizeof(K.link.error_text)];
    int error_seen, you_gone, locked, round_ended, own_player;
    double input_ms;
    pthread_mutex_lock(&K.lock);
    snprintf(sent, sizeof(sent), "%s", K.link.last_sent);
    snprintf(recv, sizeof(recv), "%s", K.link.last_recv);
    snprintf(error, sizeof(error), "%s", K.link.error_text);
    error_seen = K.link.error_seen;
    input_ms = K.link.last_input_ms;
    // the gates that silence our "q" windows (krunker_link_inputs_paused, recon.c client_recon_sending): our
    // player is gone since the last init / switch (you_gone), the lock (locked), the round is over (round_ended),
    // and whether we have an own player at all (my_sid: our "0" arrived)
    you_gone = K.link.you_gone;
    locked = K.link.locked;
    round_ended = K.link.round_ended;
    own_player = K.link.my_sid >= 0;
    pthread_mutex_unlock(&K.lock);
    char input[48], sent_q[24], recv_q[24], error_q[160], close_q[160];
    if (input_ms < 0) snprintf(input, sizeof(input), "last input never");
    else snprintf(input, sizeof(input), "last input %.1f s ago", (link_now_ms(NULL) - input_ms) / 1000.0);
    tail_text(sent_q, sizeof(sent_q), sent);
    tail_text(recv_q, sizeof(recv_q), recv);
    if (error_seen) snprintf(error_q, sizeof(error_q), "\"%s\"", error);
    else snprintf(error_q, sizeof(error_q), "none");
    tail_text(close_q, sizeof(close_q), server_reason);
    snprintf(out, n, ", %s, last sent %s, last received %s, server error %s, close reason %s, gate you_gone=%d locked=%d round_ended=%d own_player=%d",
             input, sent_q, recv_q, error_q, close_q, you_gone, locked, round_ended, own_player);
}

// The last frames of the link (KrunkerLinkRecent, krunker_link.h), oldest first, one line each after the close line: the
// age (s) before the close and the time since the frame before (dt, ms), then the frame's direction, wire name and
// arguments. Copied under K.lock. Console logs only.
static void socket_recent(void) {
    KrunkerLinkRecent frames[KRUNKER_LINK_RECENT];
    unsigned total, first;
    pthread_mutex_lock(&K.lock);
    total = K.link.recent_total;
    first = total > KRUNKER_LINK_RECENT ? total - KRUNKER_LINK_RECENT : 0;
    for (unsigned k = first; k < total; k++) frames[k - first] = K.link.recent[k % KRUNKER_LINK_RECENT];
    pthread_mutex_unlock(&K.lock);
    const double now = link_now_ms(NULL);
    KN_LOG_VERBOSE2("[krunker] last %u frames before the close (oldest first; age: s before the close; dt: ms since the frame before):\n",
           total - first);
    for (unsigned k = first; k < total; k++) {
        const KrunkerLinkRecent *r = &frames[k - first];
        if (k == first) KN_LOG_VERBOSE2("[krunker]   %c %-8s age %7.3f s  dt      -  args %s\n", r->dir, r->type, (now - r->t_ms) / 1000.0, r->args);
        else KN_LOG_VERBOSE2("[krunker]   %c %-8s age %7.3f s  dt %6.1f ms  args %s\n", r->dir, r->type, (now - r->t_ms) / 1000.0,
                    r->t_ms - frames[k - first - 1].t_ms, r->args);
    }
}

// The socket ended (any thread). reason: the close reason (logs, the drop text); message: the
// player's sentence for a connect that never opened (NULL: K.tpl's, from reason). server_reason: the Close
// frame's reason text as the server sent it (NULL or "": none).
static void socket_closed(const int code, const char *reason, const char *failed, const char *server_reason) {
    Client *client = K.client;
    pthread_mutex_lock(&client->net_lock);
    if (client->net_socket == KRUNKER_FAKE_FD) client->net_socket = -1; // (another transport may own it by now)
    pthread_mutex_unlock(&client->net_lock);
    char tail[512];
    socket_tail(tail, sizeof(tail), server_reason);
    printf("[krunker] socket closed (code %d%s%s): %u frames in, %u out, %u cheat checks answered, %u unanswered%s\n", code,
           reason && reason[0] ? ": " : "", reason ? reason : "", K.link.frames_in, K.link.frames_out, K.link.cc_answered, K.link.cc_failed, tail);
    socket_recent();
    if (K.connected) {
        K.connected = 0;
        client_net_set_drop(client, "closed", code, "krunker.io closed the connection (code %d%s%s)", code, reason && reason[0] ? ": " : "",
                            reason ? reason : "");
        on_client_socket_disconnect(client);
    } else {
        char message[300];
        if (failed && failed[0]) snprintf(message, sizeof(message), "%s", failed);
        else if (reason && reason[0]) i18n_replace(message, sizeof(message), K.tpl.ws_failed, 1, I18N_ARGV(reason));
        else snprintf(message, sizeof(message), "%s", K.tpl.ws_unreachable);
        present_failure(message);
    }
}

static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void fail(const char *fmt, ...) {
    char message[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    fprintf(stderr, "[krunker] %s\n", message);
    quick_play_retry_end(); // the error is shown for good: a Quick Play search ends with it
    K.state = KS_CLOSED;
    present_failure(message);
}

// ---------------------------------------------------------------- web socket

#ifdef __EMSCRIPTEN__
static void link_send(void *user, const uint8_t *frame, const size_t len) {
    (void) user;
    trace_frame("=>", frame, len);
    if (K.ws > 0) emscripten_websocket_send_binary(K.ws, (void *) frame, (uint32_t) len);
}

static bool ws_on_open(int type, const EmscriptenWebSocketOpenEvent *e, void *user) {
    (void) type;
    if ((unsigned) (uintptr_t) user != K.generation || e->socket != K.ws) return true;
    K.state = KS_OPEN;
    socket_opened();
    return true;
}

static bool ws_on_message(int type, const EmscriptenWebSocketMessageEvent *e, void *user) {
    (void) type;
    if ((unsigned) (uintptr_t) user != K.generation || e->socket != K.ws || e->isText) return true;
    trace_frame("<=", e->data, e->numBytes);
    pthread_mutex_lock(&K.lock);
    krunker_link_on_frame(&K.link, e->data, e->numBytes);
    pthread_mutex_unlock(&K.lock);
    return true;
}

static bool ws_on_error(int type, const EmscriptenWebSocketErrorEvent *e, void *user) {
    (void) type;
    (void) e;
    (void) user;
    fprintf(stderr, "[krunker] websocket error (%s)\n", K.ws_log);
    return true;
}

static bool ws_on_close(int type, const EmscriptenWebSocketCloseEvent *e, void *user) {
    (void) type;
    emscripten_websocket_delete(e->socket);
    if (e->socket != K.ws) return true; // an older socket
    K.ws = 0;
    if ((unsigned) (uintptr_t) user == K.generation && K.state != KS_OFF) K.state = KS_CLOSED;
    socket_closed(e->code, e->reason, NULL, e->reason);
    return true;
}

static void ws_open(void) {
    EmscriptenWebSocketCreateAttributes attr;
    emscripten_websocket_init_create_attributes(&attr);
    attr.url = K.ws_url;
    attr.createOnMainThread = true;
    K.ws = emscripten_websocket_new(&attr);
    if (K.ws <= 0) {
        K.ws = 0;
        fail("Could not open a WebSocket to %s", K.ws_log);
        return;
    }
    void *gen = (void *) (uintptr_t) K.generation;
    emscripten_websocket_set_onopen_callback(K.ws, gen, ws_on_open);
    emscripten_websocket_set_onmessage_callback(K.ws, gen, ws_on_message);
    emscripten_websocket_set_onerror_callback(K.ws, gen, ws_on_error);
    emscripten_websocket_set_onclose_callback(K.ws, gen, ws_on_close);
}

// The leave is reported at once (the close callback of the old socket only frees it): another
// session may be up before that callback lands.
static void ws_close(void) {
    if (K.ws <= 0) return;
    const EMSCRIPTEN_WEBSOCKET_T old = K.ws;
    K.ws = 0;
    emscripten_websocket_close(old, 1000, "leave");
    if (K.connected) socket_closed(1000, "left", NULL, NULL);
}

// ---------------------------------------------------------------- native socket

#elif defined(KRUNKER_NATIVE_WS)
static void link_send(void *user, const uint8_t *frame, const size_t len) {
    (void) user;
    trace_frame("=>", frame, len);
    OutFrame *f = malloc(sizeof(OutFrame) + len);
    if (!f) return;
    f->next = NULL;
    f->len = len;
    memcpy(f->data, frame, len);
    // (K.lock is held by every caller: the link is only used under it)
    if (K.out_tail) K.out_tail->next = f;
    else K.out_head = f;
    K.out_tail = f;
#ifdef _WIN32
    pthread_cond_signal(&K.out_cv);
#else
    if (K.wake[1] >= 0) {
        const char b = 1;
        if (write(K.wake[1], &b, 1) < 0) { /* the pipe is full: the thread wakes anyway */ }
    }
#endif
}

#ifndef _WIN32 // the Linux socket (http_conn.c: its own TLS)
static int ws_send_frame(HttpConn *c, const int opcode, const uint8_t *data, const size_t len) {
    uint8_t head[14];
    size_t n = 0;
    head[n++] = (uint8_t) (0x80 | opcode);
    if (len < 126) {
        head[n++] = (uint8_t) (0x80 | len);
    } else if (len < 65536) {
        head[n++] = 0x80 | 126;
        head[n++] = (uint8_t) (len >> 8);
        head[n++] = (uint8_t) len;
    } else {
        head[n++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) head[n++] = (uint8_t) ((uint64_t) len >> (i * 8));
    }
    uint8_t mask[4];
    for (int i = 0; i < 4; i++) mask[i] = (uint8_t) (rand() & 0xff);
    memcpy(head + n, mask, 4);
    n += 4;
    uint8_t *masked = malloc(len ? len : 1);
    if (!masked) return 0;
    for (size_t i = 0; i < len; i++) masked[i] = data[i] ^ mask[i & 3];
    const int ok = http_conn_send(c, head, n) && (!len || http_conn_send(c, masked, len));
    free(masked);
    return ok;
}

static int recv_exact(HttpConn *c, void *out, size_t len) {
    uint8_t *p = out;
    while (len) {
        if (K.quit) return 0;
        const ssize_t r = http_conn_recv(c, p, len);
        if (r < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (r <= 0) return 0;
        p += r;
        len -= (size_t) r;
    }
    return 1;
}

// ws(s)://host[:port]/path?query -> the connection address and the request target
static int ws_url_split(const char *url, HttpAddr *a, char *target, const size_t n) {
    memset(a, 0, sizeof(*a));
    const char *p;
    if (!strncmp(url, "wss://", 6)) {
        a->tls = 1;
        p = url + 6;
    } else if (!strncmp(url, "ws://", 5)) {
        p = url + 5;
    } else {
        return 0;
    }
    size_t h = strcspn(p, ":/?");
    if (!h || h >= sizeof(a->host)) return 0;
    memcpy(a->host, p, h);
    a->host[h] = 0;
    p += h;
    snprintf(a->port, sizeof(a->port), "%s", a->tls ? "443" : "80");
    if (*p == ':') {
        const size_t pl = strcspn(p + 1, "/?");
        if (!pl || pl >= sizeof(a->port)) return 0;
        memcpy(a->port, p + 1, pl);
        a->port[pl] = 0;
        p += 1 + pl;
    }
    snprintf(target, n, "%s%s", *p == '/' ? "" : "/", p);
    return 1;
}

// 1 = upgraded; 0 = failed, *status = the HTTP status of a refused upgrade (0: no answer)
static int ws_handshake(HttpConn *c, const HttpAddr *a, const char *target, int *status_out) {
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t raw[16];
    char key[25];
    for (int i = 0; i < 16; i++) raw[i] = (uint8_t) (rand() & 0xff);
    int k = 0;
    for (int i = 0; i < 16; i += 3) {
        const unsigned v = (unsigned) raw[i] << 16 | (i + 1 < 16 ? (unsigned) raw[i + 1] << 8 : 0) | (i + 2 < 16 ? raw[i + 2] : 0);
        key[k++] = b64[(v >> 18) & 63];
        key[k++] = b64[(v >> 12) & 63];
        key[k++] = i + 1 < 16 ? b64[(v >> 6) & 63] : '=';
        key[k++] = i + 2 < 16 ? b64[v & 63] : '=';
    }
    key[24] = 0;
    const int default_port = !strcmp(a->port, a->tls ? "443" : "80");
    char req[2048 + KRUNKER_ACCESS_MAX]; // (the target carries the account's at=)
    // Origin: the page Krunker's game servers serve (a browser sends its page origin)
    const int len = snprintf(req, sizeof(req),
                             "GET %s HTTP/1.1\r\nHost: %s%s%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                             "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nOrigin: https://krunker.io\r\n"
                             "User-Agent: KrunkNative\r\n\r\n",
                             target, a->host, default_port ? "" : ":", default_port ? "" : a->port, key);
    *status_out = 0;
    const int sent = len > 0 && (size_t) len < sizeof(req) && http_conn_send(c, req, (size_t) len);
    wipe(req, sizeof(req));
    if (!sent) return 0;
    char resp[4096];
    size_t n = 0;
    while (n + 1 < sizeof(resp)) {
        if (!recv_exact(c, resp + n, 1)) return 0;
        n++;
        if (n >= 4 && !memcmp(resp + n - 4, "\r\n\r\n", 4)) break;
    }
    resp[n] = 0;
    int status = 0;
    if (sscanf(resp, "HTTP/%*s %d", &status) != 1 || status != 101) {
        fprintf(stderr, "[krunker] websocket upgrade refused: %.*s\n", (int) strcspn(resp, "\r\n"), resp);
        *status_out = status;
        return 0;
    }
    return 1;
}

static void out_flush(HttpConn *c, int *ok) {
    // KRUNKNATIVE_INPUT_BANK_PROBE (krunker_probe.h): while a held walk runs every frame stays queued, as behind
    // a lag switch; the first flush after it sends them in one burst and logs how many went
    static int held = 0;
    if (krunker_probe_hold()) {
        held = 1;
        return;
    }
    pthread_mutex_lock(&K.lock);
    OutFrame *f = K.out_head;
    K.out_head = K.out_tail = NULL;
    pthread_mutex_unlock(&K.lock);
    int sent = 0;
    while (f) {
        OutFrame *next = f->next;
        if (*ok) *ok = ws_send_frame(c, 2, f->data, f->len);
        sent++;
        free(f);
        f = next;
    }
    if (held) {
        krunker_probe_released(sent);
        held = 0;
    }
}

static void *ws_thread(void *arg) {
    const unsigned generation = (unsigned) (uintptr_t) arg;
    HttpAddr a;
    char target[sizeof(K.ws_url)];
    HttpConn c = {.fd = -1};
    int code = 1006, status = 0;
    const char *why = "";
    char failed[300] = ""; // the player's sentence (K.tpl: looked up on the main thread)
    char server_reason[128] = ""; // the Close frame's reason text (the server's; logs only)
    if (!ws_url_split(K.ws_url, &a, target, sizeof(target))) {
        why = "bad WebSocket URL";
        i18n_replace(failed, sizeof(failed), K.tpl.ws_failed, 1, I18N_ARGV(why));
    } else if (!http_conn_open(&c, &a, KRUNKER_HTTP_TIMEOUT_MS)) {
        why = "cannot reach the game server";
        snprintf(failed, sizeof(failed), "%s", K.tpl.ws_unreachable);
    } else if (!ws_handshake(&c, &a, target, &status)) {
        why = "the WebSocket upgrade failed";
        if (status == 403) { // krunker.io's block of this network, as on the lobby list (krunker_lobbies.c)
            snprintf(failed, sizeof(failed), "%s", K.tpl.ws_denied);
        } else {
            char detail[64];
            if (status) snprintf(detail, sizeof(detail), "HTTP %d", status);
            else snprintf(detail, sizeof(detail), "no answer to the WebSocket upgrade");
            i18n_replace(failed, sizeof(failed), K.tpl.ws_failed, 1, I18N_ARGV(detail));
        }
    } else if (!K.quit && generation == K.generation) {
        K.state = KS_OPEN;
        socket_opened();
        uint8_t *message = NULL;
        size_t message_len = 0;
        int ok = 1;
        while (ok && !K.quit) {
            out_flush(&c, &ok);
            if (!ok) break;
            struct pollfd pfd[2] = {{c.fd, POLLIN, 0}, {K.wake[0], POLLIN, 0}};
            // 10 ms while the input-bank probe runs, so a held walk's burst leaves close to its end
            const int ready = http_conn_pending(&c) ? 1 : poll(pfd, 2, krunker_probe_active() ? 10 : 100);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0) break;
            if (pfd[1].revents & POLLIN) {
                char drain[64];
                while (read(K.wake[0], drain, sizeof(drain)) > 0) {}
            }
            if (!http_conn_pending(&c) && !(pfd[0].revents & (POLLIN | POLLERR | POLLHUP))) continue;
            uint8_t head[2];
            if (!recv_exact(&c, head, 2)) break;
            const int fin = head[0] & 0x80, opcode = head[0] & 0x0f;
            uint64_t len = head[1] & 0x7f;
            if (len == 126) {
                uint8_t ext[2];
                if (!recv_exact(&c, ext, 2)) break;
                len = (uint64_t) ext[0] << 8 | ext[1];
            } else if (len == 127) {
                uint8_t ext[8];
                if (!recv_exact(&c, ext, 8)) break;
                len = 0;
                for (int i = 0; i < 8; i++) len = len << 8 | ext[i];
            }
            uint8_t mask[4] = {0};
            if ((head[1] & 0x80) && !recv_exact(&c, mask, 4)) break;
            if (len > KRUNKER_WS_MAX_MESSAGE || message_len + len > KRUNKER_WS_MAX_MESSAGE) break;
            uint8_t *payload = malloc((size_t) len + 1);
            if (!payload || (len && !recv_exact(&c, payload, (size_t) len))) {
                free(payload);
                break;
            }
            if (head[1] & 0x80) for (uint64_t i = 0; i < len; i++) payload[i] ^= mask[i & 3];
            if (opcode == 8) { // close: status code + reason
                code = len >= 2 ? payload[0] << 8 | payload[1] : 1005;
                krunker_link_log_text(server_reason, sizeof(server_reason), len > 2 ? (const char *) payload + 2 : "", len > 2 ? (size_t) (len - 2) : 0);
                free(payload);
                why = "closed by the server";
                break;
            }
            if (opcode == 9) {
                ok = ws_send_frame(&c, 10, payload, (size_t) len);
                free(payload);
                continue;
            }
            if (opcode == 10) {
                free(payload);
                continue;
            }
            if (opcode == 1 || opcode == 2) message_len = 0; // a new message (text ones are not Krunker's)
            uint8_t *grown = realloc(message, message_len + (size_t) len + 1);
            if (!grown) {
                free(payload);
                break;
            }
            message = grown;
            memcpy(message + message_len, payload, (size_t) len);
            message_len += (size_t) len;
            free(payload);
            if (fin && message_len) {
                trace_frame("<=", message, message_len);
                pthread_mutex_lock(&K.lock);
                recps_dump_frame(message, message_len); // (under K.lock: recps_probe_tick reads its state there)
                if (generation == K.generation) krunker_link_on_frame(&K.link, message, message_len);
                pthread_mutex_unlock(&K.lock);
                message_len = 0;
            }
        }
        if (K.quit) {
            const uint8_t bye[2] = {1000 >> 8, 1000 & 0xff};
            ws_send_frame(&c, 8, bye, 2);
            code = 1000;
            why = "left";
        }
        free(message);
    }
    if (c.fd >= 0) http_conn_close(&c);
    if (generation == K.generation && K.state != KS_OFF) K.state = KS_CLOSED;
    if (K.quit && !K.connected) return NULL; // left while connecting: nothing to report
    socket_closed(code, why, failed, server_reason);
    return NULL;
}

static void ws_open(void) {
    if (K.wake[0] < 0 && pipe(K.wake) == 0) {
        fcntl(K.wake[0], F_SETFL, O_NONBLOCK);
        fcntl(K.wake[1], F_SETFL, O_NONBLOCK);
    }
    K.quit = 0;
    if (pthread_create(&K.thread, NULL, ws_thread, (void *) (uintptr_t) K.generation) != 0) {
        fail("Failed to start the krunker.io network thread");
        return;
    }
    K.thread_running = 1;
}

static void ws_close(void) {
    if (!K.thread_running) return;
    K.quit = 1;
    if (K.wake[1] >= 0) {
        const char b = 1;
        if (write(K.wake[1], &b, 1) < 0) { /* full: it wakes anyway */ }
    }
    pthread_join(K.thread, NULL);
    K.thread_running = 0;
    pthread_mutex_lock(&K.lock);
    while (K.out_head) {
        OutFrame *next = K.out_head->next;
        free(K.out_head);
        K.out_head = next;
    }
    K.out_tail = NULL;
    pthread_mutex_unlock(&K.lock);
}

#else // Windows: WinHTTP's WebSocket (backend_winhttp.c). ws_thread reads the messages, ws_send_thread writes the
// queued frames, so a send never waits for a read and K.lock is never held across a socket call.
static void *ws_send_thread(void *arg) {
    KnWinWs *ws = arg;
    pthread_mutex_lock(&K.lock);
    for (;;) {
        while (!K.out_head && !K.win_done) pthread_cond_wait(&K.out_cv, &K.lock);
        OutFrame *f = K.out_head;
        K.out_head = K.out_tail = NULL;
        const int done = K.win_done;
        pthread_mutex_unlock(&K.lock);
        int ok = 1;
        while (f) {
            OutFrame *next = f->next;
            if (ok) ok = kn_winws_send_binary(ws, f->data, f->len);
            free(f);
            f = next;
        }
        pthread_mutex_lock(&K.lock);
        if (done && !K.out_head) break;
    }
    pthread_mutex_unlock(&K.lock);
    return NULL;
}

// The Origin is the page Krunker's game servers serve (a browser sends its page origin), as on the Linux socket.
static void *ws_thread(void *arg) {
    const unsigned generation = (unsigned) (uintptr_t) arg;
    int code = 1006, status = 0;
    const char *why = "";
    char failed[300] = ""; // the player's sentence (K.tpl: looked up on the main thread)
    char server_reason[128] = "";
    char err[256] = "";
    int sender_up = 0; // ws_send_thread started (K.sender is joined only then)
    KnWinWs *ws = kn_winws_open_as(K.ws_url, "User-Agent: KrunkNative\r\nOrigin: https://krunker.io\r\n", KRUNKER_HTTP_TIMEOUT_MS,
                                   &status, err, sizeof(err));
    if (!ws) {
        if (err[0]) fprintf(stderr, "[krunker] websocket: %s\n", err);
        if (status == 403) { // krunker.io's block of this network, as on the lobby list (krunker_lobbies.c)
            why = "the WebSocket upgrade failed";
            snprintf(failed, sizeof(failed), "%s", K.tpl.ws_denied);
        } else if (status) {
            why = "the WebSocket upgrade failed";
            char detail[64];
            snprintf(detail, sizeof(detail), "HTTP %d", status);
            i18n_replace(failed, sizeof(failed), K.tpl.ws_failed, 1, I18N_ARGV(detail));
        } else {
            why = "cannot reach the game server";
            snprintf(failed, sizeof(failed), "%s", K.tpl.ws_unreachable);
        }
    } else if (K.quit || generation != K.generation) {
        kn_winws_free(ws); // left while connecting: nothing to report
        ws = NULL;
    } else {
        pthread_mutex_lock(&K.lock);
        K.win = ws;
        K.win_done = 0;
        pthread_mutex_unlock(&K.lock);
        K.state = KS_OPEN;
        socket_opened();
        if (pthread_create(&K.sender, NULL, ws_send_thread, ws) != 0) {
            why = "cannot start the send side";
            snprintf(failed, sizeof(failed), "%s", K.tpl.ws_unreachable);
        } else {
            sender_up = 1;
            char *msg = NULL;
            size_t len = 0;
            int is_text = 0;
            while (!K.quit && kn_winws_recv(ws, &msg, &len, &is_text)) {
                if (!is_text) { // Krunker's frames are binary (text ones are not Krunker's)
                    trace_frame("<=", (const uint8_t *) msg, len);
                    pthread_mutex_lock(&K.lock);
                    recps_dump_frame((uint8_t *) msg, len); // (under K.lock: recps_probe_tick reads its state there)
                    if (generation == K.generation) krunker_link_on_frame(&K.link, (const uint8_t *) msg, len);
                    pthread_mutex_unlock(&K.lock);
                }
                free(msg);
                msg = NULL;
            }
            if (K.quit) {
                code = 1000;
                why = "left";
            } else {
                why = "closed by the server";
            }
        }
        pthread_mutex_lock(&K.lock);
        K.win = NULL;
        K.win_done = 1;
        pthread_cond_broadcast(&K.out_cv);
        pthread_mutex_unlock(&K.lock);
        if (sender_up) pthread_join(K.sender, NULL);
        kn_winws_free(ws);
    }
    if (generation == K.generation && K.state != KS_OFF) K.state = KS_CLOSED;
    if (K.quit && !K.connected) return NULL; // left while connecting: nothing to report
    socket_closed(code, why, failed, server_reason);
    return NULL;
}

static void ws_open(void) {
    K.quit = 0;
    if (pthread_create(&K.thread, NULL, ws_thread, (void *) (uintptr_t) K.generation) != 0) {
        fail("Failed to start the krunker.io network thread");
        return;
    }
    K.thread_running = 1;
}

static void ws_close(void) {
    if (!K.thread_running) return;
    pthread_mutex_lock(&K.lock);
    K.quit = 1;
    if (K.win) kn_winws_abort(K.win); // unblocks the receive side (the close handshake is short)
    pthread_cond_broadcast(&K.out_cv);
    pthread_mutex_unlock(&K.lock);
    pthread_join(K.thread, NULL);
    K.thread_running = 0;
    pthread_mutex_lock(&K.lock);
    while (K.out_head) {
        OutFrame *next = K.out_head->next;
        free(K.out_head);
        K.out_head = next;
    }
    K.out_tail = NULL;
    pthread_mutex_unlock(&K.lock);
}
#endif // _WIN32
#endif

// ---------------------------------------------------------------- matchmaker

// The override, else the current build's matchmaker (krunker.io's own: the build's extras, else
// KRUNKER_MATCHMAKER_URL).
static const char *matchmaker(void) {
    char v[512];
    K.mm_override = option("KRUNKNATIVE_KRUNKER_MATCHMAKER", "krunkerMM", v, sizeof(v)) && strcmp(v, "off") != 0 && strcmp(v, "0") != 0;
    snprintf(K.matchmaker, sizeof(K.matchmaker), "%s", K.mm_override ? v : krunker_build()->matchmaker_url);
    size_t n = strlen(K.matchmaker);
    while (n && K.matchmaker[n - 1] == '/') K.matchmaker[--n] = 0;
    return K.matchmaker;
}

static int is_production(void) {
    return !K.mm_override || !strcmp(K.matchmaker, krunker_build()->matchmaker_url) || !strcmp(K.matchmaker, KRUNKER_MATCHMAKER_URL);
}

// The proxy (Settings > Client, http_proxy.h) a connection to url's host goes through: its label in
// label, 1 = proxied. The web has none (the browser is the network stack).
static int proxy_for_url(const char *url, char *label, const size_t n) {
    label[0] = 0;
#ifdef KRUNKER_NATIVE_WS
    const char *p = strstr(url, "://");
    const int tls = !strncmp(url, "https:", 6) || !strncmp(url, "wss:", 4);
    p = p ? p + 3 : url;
    char host[128];
    size_t len = 0;
    while (p[len] && p[len] != ':' && p[len] != '/' && p[len] != '?' && len + 1 < sizeof(host)) {
        host[len] = p[len];
        len++;
    }
    host[len] = 0;
    HttpProxy px;
    if (!http_proxy_for(host, tls, &px)) return 0;
    http_proxy_label(&px, label, n);
    return 1;
#else
    (void) url;
    (void) n;
    return 0;
#endif
}

// krunker.io's block page: "ACCESS DENIED" HTML (a 403) instead of JSON (as krunker_lobbies.c sees it)
static int access_denied(const int status, const char *body) {
    static const char WORD[] = "access denied";
    for (const char *p = body; p && *p; p++) {
        size_t i = 0;
        while (i < sizeof(WORD) - 1 && p[i] && (p[i] | 0x20) == WORD[i]) i++;
        if (i == sizeof(WORD) - 1) return 1;
    }
    return status == 403;
}

// krunker.io refused this network (ACCESS DENIED): the proxy setting is the way round it (natively)
static void denied_text(char *out, const size_t n, const char *url) {
    char proxy[160];
#ifdef __EMSCRIPTEN__
    (void) url;
    (void) proxy;
    snprintf(out, n, "%s", I18N("kn.kio.deniedWeb", "krunker.io refused this network (ACCESS DENIED). Try another network, or the desktop client with a proxy."));
#else
    if (proxy_for_url(url, proxy, sizeof(proxy)))
        i18n_replace(out, n, I18N("kn.kio.deniedProxy", "krunker.io refused this network (ACCESS DENIED), also through the proxy {0}. Try another proxy in Settings > Client."), 1, I18N_ARGV(proxy));
    else
        snprintf(out, n, "%s", I18N("kn.kio.denied", "krunker.io refused this network (ACCESS DENIED). Set a proxy in Settings > Client."));
#endif
}

// what (the matchmaker / the game server) did not answer at url
static void unreachable_text(char *out, const size_t n, const char *url, const int game_server) {
    char proxy[160];
    if (proxy_for_url(url, proxy, sizeof(proxy))) {
        if (game_server)
            i18n_replace(out, n, I18N("kn.kio.gsProxyUnreachable", "Could not reach the krunker.io game server through the proxy {0}. Check it in Settings > Client."), 1, I18N_ARGV(proxy));
        else
            i18n_replace(out, n, I18N("kn.kio.mmProxyUnreachable", "Could not reach krunker.io's matchmaker through the proxy {0}. Check it in Settings > Client."), 1, I18N_ARGV(proxy));
        return;
    }
#ifdef __EMSCRIPTEN__
    snprintf(out, n, "%s", game_server ? I18N("kn.kio.gsUnreachableWeb", "Could not reach the krunker.io game server. Check your connection.")
                                       : I18N("kn.kio.mmUnreachableWeb", "Could not reach krunker.io's matchmaker. Check your connection."));
#else
    snprintf(out, n, "%s", game_server ? I18N("kn.kio.gsUnreachable", "Could not reach the krunker.io game server. Check your connection, or set a proxy in Settings > Client.")
                                       : I18N("kn.kio.mmUnreachable", "Could not reach krunker.io's matchmaker. Check your connection, or set a proxy in Settings > Client."));
#endif
}

static void fail_unreachable(void) {
    char text[300];
    unreachable_text(text, sizeof(text), K.matchmaker, 0);
    fail("%s", text);
}

// The texts the socket thread uses (K.tpl), in the page's language at join time (main thread).
static void load_texts(void) {
    snprintf(K.tpl.error, sizeof(K.tpl.error), "%s", I18N("kn.kio.serverError", "krunker.io: {0}"));
    snprintf(K.tpl.map, sizeof(K.tpl.map), "%s", I18N("kn.kio.mapMissing", "Map {0} of this official game could not be loaded ({1}): pick another lobby."));
    snprintf(K.tpl.closed, sizeof(K.tpl.closed), "%s", I18N("kn.kio.sessionClosed", "The krunker.io game server ended this session."));
    snprintf(K.tpl.ws_failed, sizeof(K.tpl.ws_failed), "%s", I18N("kn.kio.gsFailed", "Could not connect to the krunker.io game server: {0}"));
}

// per seek answer: the game server's denied / unreachable sentences for its URL (K.ws_url)
static void load_ws_texts(void) {
    denied_text(K.tpl.ws_denied, sizeof(K.tpl.ws_denied), K.ws_url);
    unreachable_text(K.tpl.ws_unreachable, sizeof(K.tpl.ws_unreachable), K.ws_url, 1);
}

// URLSearchParams.toString(): application/x-www-form-urlencoded (space '+', * - . _ kept)
static void form_encode(char *out, const size_t n, const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *) s; *p && o + 4 < n; p++) {
        const unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '*' || c == '-' || c == '.' || c == '_') {
            out[o++] = (char) c;
        } else if (c == ' ') {
            out[o++] = '+';
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = 0;
}

static void append_param(char *url, const size_t n, const char *key, const char *value) {
    static char enc[(KRUNKER_CAPTCHA_TOKEN_MAX > KRUNKER_ACCESS_MAX ? KRUNKER_CAPTCHA_TOKEN_MAX : KRUNKER_ACCESS_MAX) * 3 + 1];
    form_encode(enc, sizeof(enc), value);
    const size_t len = strlen(url);
    snprintf(url + len, n - len, "%s%s=%s", strchr(url, '?') ? "&" : "?", key, enc);
    wipe(enc, sizeof(enc));
}

static int http_get(const char *url, BackendHttpFn fn) {
    void *gen = (void *) (uintptr_t) K.generation;
#ifdef __EMSCRIPTEN__
    return backend_http_request("GET", url, NULL, fn, gen);
#else
    return backend_http_get_external(url, KRUNKER_HTTP_TIMEOUT_MS, fn, gen);
#endif
}

static int stale(void *user) { return (unsigned) (uintptr_t) user != K.generation || K.state == KS_OFF; }

// The game socket's URL at host[:port] (port NULL: none, wss) into K.ws_url, K.ws_log the same without the account's
// token, K.host = host. The query is v10's (krunker_link_socket_query): clientUID is the key CON_UID gave the session
// K.link still holds; the link reset that follows forgets it (v10's deleteVal("conUID_") after one use).
static void socket_url(const char *host, const char *port, const char *game, const char *client_key, const char *bypass) {
    char con_uid[sizeof(K.link.con_uid)];
    pthread_mutex_lock(&K.lock);
    snprintf(con_uid, sizeof(con_uid), "%s", K.link.con_uid);
    pthread_mutex_unlock(&K.lock);
    const KrunkerSocketQuery q = {game, client_key, con_uid, bypass, K.test_code, K.access, K.display_mode};
    char query[sizeof(K.ws_url)], log[sizeof(K.ws_log)];
    if (!krunker_link_socket_query(&q, query, sizeof(query), log, sizeof(log))) { // (a test code too long: left out)
        const KrunkerSocketQuery min = {game, client_key, con_uid, bypass, NULL, K.access, K.display_mode};
        krunker_link_socket_query(&min, query, sizeof(query), log, sizeof(log));
    }
    const char *scheme = port && strncmp(K.matchmaker, "https:", 6) ? "ws" : "wss";
    snprintf(K.ws_url, sizeof(K.ws_url), "%s://%s%s%s/ws?%s", scheme, host, port ? ":" : "", port ? port : "", query);
    snprintf(K.ws_log, sizeof(K.ws_log), "%s://%s%s%s/ws?%s", scheme, host, port ? ":" : "", port ? port : "", log);
    snprintf(K.host, sizeof(K.host), "%s", host);
    wipe(query, sizeof(query)); // (it carried at=)
}

// tc= and dm= of the next socket (main thread, at a join): v10 reads the page's ?tc= and keeps it (saveVal("testCode"),
// deob-10.0.3.js:262657-262660; :241468 reads it back on every load), and its display mode is the page's ?displayMode=
// when it is a known one, else the saved krunker-display-mode (:133524-133553). Natively the page is the environment
// (KRUNKNATIVE_KRUNKER_TEST_CODE / KRUNKNATIVE_KRUNKER_DISPLAY_MODE); "none" sends no dm.
static void socket_extras(void) {
    char v[sizeof(K.test_code)];
    if (option("KRUNKNATIVE_KRUNKER_TEST_CODE", "tc", v, sizeof(v))) {
        html_storage_set("testCode", v);
        snprintf(K.test_code, sizeof(K.test_code), "%s", v);
    } else if (html_storage_get("testCode", K.test_code, sizeof(K.test_code)) < 0) {
        K.test_code[0] = 0;
    }
    char mode[sizeof(K.display_mode)] = "";
    if (!option("KRUNKNATIVE_KRUNKER_DISPLAY_MODE", "displayMode", mode, sizeof(mode)) || (strcmp(mode, "none") && strcmp(mode, "gdc-kid"))) {
        if (html_storage_get("krunker-display-mode", mode, sizeof(mode)) < 0 || (strcmp(mode, "none") && strcmp(mode, "gdc-kid"))) mode[0] = 0;
    }
    snprintf(K.display_mode, sizeof(K.display_mode), "%s", strcmp(mode, "none") ? mode : "");
}

static void on_seek(void *user, int status, const char *body, size_t length);
static void seek(void);
static int retry_version(const char *error);
static int build_http(const char *url, KrunkerBuildHttpDone done, void *ctx);

static void seek(void) {
    // matchmakerSeek (game.deob.js:147610-147631): hostname, region, autoChangeGame,
    // validationToken, then game / excludeGame / dataQuery / captchaToken / accessToken when set
    // (null ones are dropped, matchmakerRequest :147647). The first seek has no validationToken
    // (iïîìîíì passes undefined for a guest); only the captcha retry fetches one (:147466). A token is
    // single use: the seek that carries it spends it (wiped below), so a later seek of this join
    // (Find New Game, the build's retry, a reload's fallback) sends none unless it fetched a fresh one.
    static char url[32768];
    snprintf(url, sizeof(url), "%s/seek-game", K.matchmaker);
    append_param(url, sizeof(url), "hostname", "krunker.io");
    const int play = K.seek_map[0] && !K.game_id[0] && !K.seek_new; // ?play=<map>: regionId "any" (:229222)
    append_param(url, sizeof(url), "region", play ? "any" : K.region);
    append_param(url, sizeof(url), "autoChangeGame", "false");
    // the log shows where the validation token goes, never its value (like the captcha / access tokens)
    size_t token_at = 0, token_end = 0;
    if (K.token[0]) {
        token_at = strlen(url) + sizeof("&validationToken=") - 1;
        append_param(url, sizeof(url), "validationToken", K.token);
        token_end = strlen(url);
        wipe(K.token, sizeof(K.token)); // spent by this seek: never sent with another
    }
    if (K.game_id[0]) append_param(url, sizeof(url), "game", K.game_id);
    else if (K.exclude[0]) append_param(url, sizeof(url), "excludeGame", K.exclude); // backToOrigin's ?exclude= (:141624, :222302)
    if (K.seek_new && !K.game_id[0]) {
        // iïîìîíì: {v: buildVersion} plus the seek_maps / seek_modes switches as dsma / dsmo (:222271-222275);
        // the switches' lists, the public rotation while none is switched on (seek_prefs.h), never empty
        char dq[1200], fields[1024];
        seek_prefs_dq_fields(fields, sizeof(fields));
        snprintf(dq, sizeof(dq), "{\"v\":\"%s\"%s}", KRUNKER_BUILD_VERSION, fields);
        append_param(url, sizeof(url), "dataQuery", dq);
    } else if (play) {
        // ?play=<map>: {v: buildVersion, i: the map} (deob-10.0.7.js:229216-229221)
        cJSON *q = cJSON_CreateObject();
        cJSON_AddStringToObject(q, "v", krunker_build()->build_version);
        cJSON_AddStringToObject(q, "i", K.seek_map);
        char *dq = cJSON_PrintUnformatted(q);
        if (dq) append_param(url, sizeof(url), "dataQuery", dq);
        cJSON_free(dq);
        cJSON_Delete(q);
    } else {
        char dq[96];
        snprintf(dq, sizeof(dq), "{\"v\":\"%s\"}", krunker_build()->build_version); // iïîìîíì: {v: buildVersion}
        append_param(url, sizeof(url), "dataQuery", dq);
    }
    const size_t logged = strlen(url); // the log stops before the captcha and access tokens: never logged
    K.captcha_sent = K.captcha[0] != 0;
    if (K.captcha_sent) append_param(url, sizeof(url), "captchaToken", K.captcha);
    // the krunker.io account (krunker_account.h): matchmakerSeek's last parameter (:147630)
    if (K.access[0]) append_param(url, sizeof(url), "accessToken", K.access);
    K.state = KS_SEEK;
    if (token_end) KN_LOG_VERBOSE2("[krunker] seek-game: %.*s(redacted)%.*s", (int) token_at, url, (int) (logged - token_end), url + token_end);
    else KN_LOG_VERBOSE2("[krunker] seek-game: %.*s", (int) logged, url);
    printf("%s%s\n", K.captcha_sent ? "&captchaToken=(the player's Turnstile token)" : "", K.access[0] ? "&accessToken=(the krunker.io account's)" : "");
    const int queued = http_get(url, on_seek); // (the request keeps its own copy)
    wipe(K.captcha, sizeof(K.captcha));          // single-use: never sent twice
    wipe(url, sizeof(url));
    if (!queued) fail_unreachable();
}

// the game list of this join named the game full (players >= max; on_game_list)
static int listed_full(const char *game_id) {
    for (int i = 0; i < K.full_count; i++) {
        if (!strcmp(K.full[i], game_id)) return 1;
    }
    return 0;
}

// Find New Game's lobby list (fetchGameList, game.deob.js :147591-147599): the busiest public game
// with room in the region, for the seek preferences, that this client was not in lately. None (or
// no list): the matchmaker picks, excluding the game the player leaves (seek(): excludeGame).
static void on_game_list(void *user, const int status, const char *body, const size_t length) {
    (void) length;
    if (stale(user) || K.state != KS_LIST) return;
    K.full_count = 0;
    cJSON *res = status == 200 && body ? cJSON_Parse(body) : NULL;
    const cJSON *g, *best = NULL;
    double best_players = -1;
    int listed = 0;
    cJSON_ArrayForEach(g, cJSON_GetObjectItemCaseSensitive(res, "games")) {
        // [id, region, players, max, data{i map, g mode, c custom, pw password}, timeLeft]
        const char *id = cJSON_GetStringValue(cJSON_GetArrayItem(g, 0));
        const char *region = cJSON_GetStringValue(cJSON_GetArrayItem(g, 1));
        const cJSON *players = cJSON_GetArrayItem(g, 2), *max = cJSON_GetArrayItem(g, 3), *data = cJSON_GetArrayItem(g, 4);
        if (!id || !id[0] || strlen(id) >= sizeof(K.game_id) || !cJSON_IsNumber(players) || !cJSON_IsNumber(max)) continue;
        listed++;
        if (players->valuedouble >= max->valuedouble && K.full_count < KRUNKER_FULL_MAX && strlen(id) < RECENT_LOBBY_ID_MAX)
            snprintf(K.full[K.full_count++], RECENT_LOBBY_ID_MAX, "%s", id);
        if (players->valuedouble >= max->valuedouble || !region || strcmp(region, K.region)) continue;
        // krunker.io's flags are 1 (or true): never a custom or password game; the lobby's mode and map must be
        // switched on in Settings > Quickplay, the public rotation by default (seek_prefs_lobby_ok)
        const unsigned flags = (seek_prefs_flag(cJSON_GetObjectItemCaseSensitive(data, "c")) ? SEEK_LOBBY_CUSTOM : 0u) |
                               (seek_prefs_flag(cJSON_GetObjectItemCaseSensitive(data, "pw")) ? SEEK_LOBBY_PASSWORD : 0u) |
                               (seek_prefs_flag(cJSON_GetObjectItemCaseSensitive(data, "oc")) || seek_prefs_flag(cJSON_GetObjectItemCaseSensitive(data, "ds"))
                                    ? SEEK_LOBBY_HOSTED : 0u);
        const cJSON *mode = cJSON_GetObjectItemCaseSensitive(data, "g");
        if (!seek_prefs_lobby_ok(cJSON_IsNumber(mode) ? mode->valueint : -1, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data, "i")), flags))
            continue;
        if (recent_lobbies_rank(&K.recent, id) || players->valuedouble <= best_players) continue;
        best = g;
        best_players = players->valuedouble;
    }
    if (best) {
        snprintf(K.game_id, sizeof(K.game_id), "%s", cJSON_GetStringValue(cJSON_GetArrayItem(best, 0)));
        KN_LOG_DEBUG1("[krunker] game-list: %s (%.0f players), not one of the recent games\n", K.game_id, best_players);
    } else {
        KN_LOG_DEBUG1("[krunker] game-list: %s: the matchmaker picks (excludeGame %s)\n",
               res ? (listed ? "no other game with room in the region" : "no games") : "unavailable", K.exclude[0] ? K.exclude : "none");
    }
    cJSON_Delete(res);
    seek();
}

// The player solved (or gave up on) the matchmaker's Turnstile: a fresh validation token, then the
// same seek with captchaToken (game.deob.js:147459-147466).
static void on_token(void *user, int status, const char *body, size_t length);

// GET <matchmaker>/generate-token: a fresh validation token for the next seek (fetchValidationToken,
// game.deob.js:147576). on_token seeks with it. Asked for after the player's captcha (captcha_done) and
// after a refused token (on_seek), each time: a token is never sent twice.
static void fetch_token(void) {
    K.state = KS_TOKEN;
    char url[600];
    snprintf(url, sizeof(url), "%s/generate-token", K.matchmaker);
    if (!http_get(url, on_token)) {
        wipe(K.captcha, sizeof(K.captcha));
        fail_unreachable();
    }
}

static void captcha_done(void *user, const char *token, const int unavailable) {
    if (stale(user) || K.state != KS_CAPTCHA) return;
    if (!token) {
        // no challenge could be completed here (no webview, or it failed to start, load or pass): the seek goes
        // again without a captcha token, which the matchmaker often lets through; a refusal then ends the join
        (void) unavailable; // (every challenge that gave no token is the same here)
        if (!K.captcha_unavailable_retry) {
            K.captcha_unavailable_retry = 1;
            printf("[krunker] captcha: no challenge could be completed here: seeking again without one\n");
            seek();
            return;
        }
        char text[300];
        join_error_text("Failed", text, sizeof(text)); // the generic join failure (no wording of the check)
        fail("%s", text);
        return;
    }
    snprintf(K.captcha, sizeof(K.captcha), "%s", token);
    fetch_token();
}

static void on_token(void *user, const int status, const char *body, const size_t length) {
    if (stale(user) || K.state != KS_TOKEN) return;
    K.token[0] = 0;
    if (status == 200 && body && length && length < sizeof(K.token)) {
        size_t n = 0;
        for (size_t i = 0; i < length && n + 1 < sizeof(K.token); i++) {
            if ((unsigned char) body[i] > ' ' && body[i] != '"') K.token[n++] = body[i];
        }
        K.token[n] = 0;
    }
    if (K.token[0]) KN_LOG_VERBOSE2("[krunker] generate-token: %zu chars\n", strlen(K.token));
    else fprintf(stderr, "[krunker] generate-token failed (HTTP %d): seeking without a validation token\n", status);
    seek();
}

// The matchmaker's refusals of a validation token that a fresh one can cure: spent, expired (the words of v10's
// ERRORS table, v10.js:147689-147692), and "Socket Error": the word the live krunker.io matchmaker (build 10.0.3)
// answers a seek that carries no validation token with, which the join_errors text shows as "Socket Error". The
// first seek of a join has none (krunker_net.c seek), so without this retry that refusal ended the join.
// The brain path (servers_ui.c token_refusal) retries the first two too, and two more.
static int token_refusal(const char *error) {
    return error && (!strcmp(error, "InvalidClientValidationToken") || !strcmp(error, "ExpiredClientValidationToken") ||
                     !strcmp(error, "Socket Error"));
}

// {host, port, gameId, clientId, data} -> the WebSocket URL (game.deob.js:222360-222371)
// Quick Play's retry of this join (quick_play_retry.h): a full answer is tried again after the backoff,
// never the error. kio_retry: 1 = scheduled (the caller must not fail), 0 = this join is no Quick Play join.
static void kio_seek_again(void *user) {
    (void) user;
    if (K.client) krunker_net_seek_new(K.client, NULL, 1); // Find New Game again: the list, excluding nothing
}

static int kio_retry(void) {
    if (!K.qp_fn) return 0;
    K.state = KS_CLOSED; // no seek is out: the search waits (the spinner and "Searching..." stay up)
    return quick_play_retry_schedule(K.qp_fn, K.qp_user);
}

static void on_seek(void *user, const int status, const char *body, const size_t length) {
    (void) length;
    if (stale(user) || K.state != KS_SEEK) return;
    quick_play_retry_answered();
    if (K.qp_fn && quick_play_retry_stale(K.qp_gen)) {
        // Quick Play was stopped (F4 / Quick Match again, Escape, leaving the menu) while this seek was out:
        // the answer is dropped and the join ends quietly, the menu as the stop left it
        KN_LOG_VERBOSE2("[krunker] quick play: a late answer is ignored (the search was stopped)\n");
        krunker_net_leave(K.client, NULL);
        menu_connect_stopped();
        return;
    }
    cJSON *res = body ? cJSON_Parse(body) : NULL;
    const char *error = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(res, "error"));
    const char *host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(res, "host"));
    const char *game = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(res, "gameId"));
    const char *client_id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(res, "clientId"));
    const cJSON *port = cJSON_GetObjectItemCaseSensitive(res, "port");
    char port_s[16] = "";
    if (cJSON_IsNumber(port)) snprintf(port_s, sizeof(port_s), "%d", port->valueint);
    else if (cJSON_IsString(port)) snprintf(port_s, sizeof(port_s), "%s", port->valuestring);
    if (error && !strcmp(error, "CaptchaRequired")) {
        // the live client asks getCaptchaToken at most twice per seek, then gives up (:147454)
        const int refused = K.captcha_sent;
        K.captcha_sent = 0;
        if (K.captcha_attempts >= 2) {
            // (every prompt after the first follows a refused token: a cancel ends the join at once)
            // v10 gives up after the second refused token with the same CaptchaRequired (v10.js:147444-147450)
            char text[300];
            printf("[krunker] the security challenge's token was refused %d times\n", K.captcha_attempts);
            join_error_text("CaptchaRequired", text, sizeof(text));
            fail("%s", text);
        } else {
            K.captcha_attempts++;
            K.state = KS_CAPTCHA;
            KN_LOG_VERBOSE2("[krunker] seek-game: CaptchaRequired%s: the player solves Turnstile\n", refused ? " again (the token was refused)" : "");
            krunker_captcha_ask(K.captcha_attempts, refused, captcha_done, user);
        }
    } else if (status == 0) { // no answer at all (DNS, refused, timeout, the proxy)
        fail_unreachable();
    } else if (status != 200 && !error && access_denied(status, body)) {
        char text[300];
        denied_text(text, sizeof(text), K.matchmaker);
        fail("%s", text);
    } else if (K.reload && K.game_id[0] && error && (!strcmp(error, "InvalidGameId") || !strcmp(error, "GameFull"))) {
        // a reload's game is gone or full: the matchmaker picks one in the region (Find New Game's
        // seek, with nothing to exclude: the player left no game). The loading state stays up through
        // it (join), no toast; the log says why.
        const int full = !strcmp(error, "GameFull");
        KN_LOG_DEBUG1("[krunker] reload: official game %s is %s: seeking another game\n", K.game_id, full ? "full" : "gone");
        K.reload = 0;
        K.game_id[0] = 0;
        K.exclude[0] = 0;
        K.seek_new = 1;
        K.seek_new_retries = 0;
        cJSON_Delete(res);
        seek();
        return;
    } else if (error && !strcmp(error, "NoServersMatchQuery") && K.seek_map[0] && !K.game_id[0] && !K.seek_new) {
        // ?play=<map> with no game on it: v10 keeps the map for autoHostMap and seeks again with no map
        // (iïîíîií = play, play = false, the seek again: deob-10.0.7.js:229267); the caller hosts once it is open
        KN_LOG_DEBUG1("[krunker] play %s: no game on the map, seeking any game to host it from\n", K.seek_map);
        K.seek_map[0] = 0;
        K.play_host = 1;
        cJSON_Delete(res);
        seek();
        return;
    } else if (error && (!strcmp(error, "InvalidVersion") || !strcmp(error, "NoServersMatchQuery")) && retry_version(error)) {
        // (retry_version runs the refresh; on_build_retry seeks again or fails)
    } else if (token_refusal(error) && K.token_retries < 1) {
        // the matchmaker refused the validation token (the one this seek carried, spent by it): a fresh token and
        // one more seek (on_token). That seek has no captcha (the refused one spent it), so the matchmaker asks for
        // the player's Turnstile again, as the live client does. A second refusal is shown below (the generic error).
        K.token_retries++;
        printf("[krunker] validation token refused (%s): seeking again with a fresh one\n", error);
        cJSON_Delete(res);
        fetch_token();
        return;
    } else if (error && !strcmp(error, "GameFull") && kio_retry()) {
        // a Quick Play join's game is full (the list was stale, or Find New Game's answer): tried again after the backoff
        KN_LOG_VERBOSE2("[krunker] seek-game: %s is full: Quick Play tries again\n", K.game_id[0] ? K.game_id : "(any)");
        cJSON_Delete(res);
        return;
    } else if (status != 200 || error || !host || !game || !client_id) {
        char detail[200], text[300];
        // the matchmaker's own error word, else the start of its body on one line (the log)
        snprintf(detail, sizeof(detail), "%.120s", error ? error : body && body[0] ? body : "(no reason given)");
        for (char *c = detail; *c; c++) if (*c == '\r' || *c == '\n' || *c == '\t') *c = ' ';
        printf("[krunker] seek-game refused (HTTP %d): %s\n", status, detail);
        join_error_text(error ? error : "GameIssue", text, sizeof(text));
        fail("%s", text);
    } else if (K.seek_new && game && listed_full(game)) {
        // Find New Game: the answer names a game the list fetched for this join has full (players >= max). The
        // answer carries no counts; v10's own browser refuses such a game the same way (fetchGameInfo, players >=
        // max). Seek again excluding it, at most KRUNKER_SEEK_NEW_RETRIES times, then no game with room was found.
        if (K.seek_new_retries < KRUNKER_SEEK_NEW_RETRIES) {
            K.seek_new_retries++;
            K.game_id[0] = 0;
            snprintf(K.exclude, sizeof(K.exclude), "%s", game);
            KN_LOG_VERBOSE2("[krunker] seek-game: %s is full (the game list): seeking again without it\n", game);
            cJSON_Delete(res);
            seek();
            return;
        }
        printf("[krunker] seek-game: %s is full too: no game with room\n", game);
        if (kio_retry()) { // Quick Play: no game with room yet, the search tries again after the backoff
            cJSON_Delete(res);
            return;
        }
        char text[300];
        join_error_text("GameFull", text, sizeof(text));
        cJSON_Delete(res);
        fail("%s", text);
    } else if (K.seek_new && !K.game_id[0] && recent_lobbies_rank(&K.recent, game) &&
               (K.seek_new_retries < KRUNKER_SEEK_NEW_RETRIES || (K.fallback[0] && strcmp(K.fallback, game) &&
                                                                  recent_lobbies_rank(&K.recent, K.fallback) > recent_lobbies_rank(&K.recent, game)))) {
        // Find New Game: the matchmaker answered a game this client was in lately (excludeGame keeps
        // only one out). Keep the least recent answer, and seek again excluding this one; out of
        // retries, that kept one (seek-game ?game=, its own fresh clientId)
        const int rank = recent_lobbies_rank(&K.recent, game);
        if (!K.fallback[0] || rank >= K.fallback_rank) {
            snprintf(K.fallback, sizeof(K.fallback), "%s", game);
            K.fallback_rank = rank;
        }
        if (K.seek_new_retries < KRUNKER_SEEK_NEW_RETRIES) {
            K.seek_new_retries++;
            snprintf(K.exclude, sizeof(K.exclude), "%s", game);
            KN_LOG_VERBOSE2("[krunker] seek-game: %s is a recent game: seeking again without it\n", game);
        } else {
            snprintf(K.game_id, sizeof(K.game_id), "%s", K.fallback);
            KN_LOG_VERBOSE2("[krunker] seek-game: only recent games have room: %s\n", K.fallback);
        }
        cJSON_Delete(res);
        seek();
        return;
    } else {
        K.reload = 0;
        snprintf(K.game_id, sizeof(K.game_id), "%s", game);
        recent_lobbies_push(&K.recent, game);
        // v10's connect (deob-10.0.3.js:261655-261677): gameId, clientKey, clientUID, tc, at (the account's fresh access
        // token as it is), dm; a seek's answer carries no bypassToken (krunker_link_socket_query)
        socket_url(host, is_production() || !port_s[0] ? NULL : port_s, game, client_id, NULL);
        KN_LOG_DEBUG1("[krunker] seek-game: game %s on %s:%s, opening %s\n", game, host, port_s, K.ws_log);
        load_ws_texts();
        K.state = KS_CONNECTING;
        kmap_reset();
        pthread_mutex_lock(&K.lock);
        krunker_session_init(&K.link.codec, krunker_build()->ahkey); // this join's build (krunker_link_reset keeps it)
        krunker_link_reset(&K.link); // (its rpcCounter starts over)
        K.rpc_pending_n = 0; // (a new socket: the old rpcs' answers can no longer come)
        K.link.account = K.access[0] != 0 && krunker_account_signed_in(); // "en" then carries the player's own loadout
        pthread_mutex_unlock(&K.lock);
        ws_open();
    }
    cJSON_Delete(res);
}

// ---------------------------------------------------------------- API

void krunker_net_attach(Client *client) {
    K.client = client;
    krunker_build_fetch_set_http(build_http);
    link_setup();
}

int krunker_net_active(void) { return K.state != KS_OFF; }

int krunker_net_game_uid(const int index) {
    pthread_mutex_lock(&K.lock);
    const int uid = K.state != KS_OFF ? map_game_uid_of_index(&K.link.uids, index) : index;
    pthread_mutex_unlock(&K.lock);
    return uid;
}

int krunker_net_account(KrunkerNetAccount *out) {
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&K.lock);
    const int signed_in = K.state != KS_OFF && K.link.account_name[0];
    if (signed_in) {
        snprintf(out->name, sizeof(out->name), "%s", K.link.account_name);
        out->level = K.link.account_level;
        out->role = K.link.account_role;
        out->dev = K.link.account_dev;
        out->admin = K.link.account_admin;
        out->job_rating = K.link.account_job_rating;
        out->job_rating_pos = K.link.account_job_rating_pos;
    }
    pthread_mutex_unlock(&K.lock);
    return signed_in;
}
int krunker_net_open(void) { return K.state == KS_OPEN; }

static void stop_socket(void) {
    K.generation++;
    ws_close();
}

// Find New Game's lobby list (seek_new 2), or seek-game at once.
static void start_seek(void) {
    if (K.seek_new == 2) {
        K.state = KS_LIST;
        char url[600];
        snprintf(url, sizeof(url), "%s/game-list?hostname=krunker.io", K.matchmaker);
        if (http_get(url, on_game_list)) return;
    }
    seek();
}

// the HTTP GET of the build fetch (krunker_build_fetch.h): the client's own, like the matchmaker's
static int build_http(const char *url, const KrunkerBuildHttpDone done, void *ctx) {
#ifdef __EMSCRIPTEN__
    return backend_http_request("GET", url, NULL, done, ctx); // dl.krunk.io answers Access-Control-Allow-Origin: *
#else
    return backend_http_get_external(url, KRUNKER_HTTP_TIMEOUT_MS, done, ctx);
#endif
}

static const char *build_url(void) {
    char v[1024];
    option("KRUNKNATIVE_KRUNKER_BUILD_URL", "krunkerBuild", v, sizeof(v));
    return krunker_build_fetch_url(!K.mm_override, v);
}

// The published Krunker build refused (krunker_build_fetch.h): the join fails saying which build and why
// (the error box holds 159 bytes: the action comes before the reason, which may be cut).
static void fail_build_refused(const char *client_version, const char *why) {
    const char *args[] = {client_version && client_version[0] ? client_version : "a new version", why && why[0] ? why : "?"};
    char text[300];
    i18n_trf(text, sizeof(text), "kn.kio.buildUnsupported",
             "krunker.io updated to Krunker {0}: this client needs an update to join its games ({1}).",
             2, args);
    fail("%s", text);
}

// The current Krunker build is settled (KS_BUILD): the matchmaker it names, then the seek.
static void on_build(void *user, const KrunkerBuildSource src, const char *client_version, const char *why) {
    if (stale(user) || K.state != KS_BUILD) return;
    if (src == KRUNKER_BUILD_SRC_REFUSED) {
        fail_build_refused(client_version, why);
        return;
    }
    matchmaker(); // (the build may name another one; an override stays)
    start_seek();
}

// The game socket of a ranked match (v10's _33929 with the assignment's connection, v10:97583, 222104-222135):
// the URL from ranked_match_url (at= the fresh token, no gameId / clientKey), then the same socket as a seek's.
// Production (the krunker.io API is the default) is wss:// with no port; a mirror (KRUNKNATIVE_KRUNKER_API)
// takes its scheme from that API and the port the assignment gives. No seek and no build fetch: v10 joins
// with the build the page loaded (its ahkey).
static void open_match(void) {
    char api[256];
    krunker_host_url(KRUNKER_HOST_API, "", api, sizeof(api));
    const int production = !strcmp(api, KRUNKER_ACCOUNT_DEFAULT_DATA_API);
    if (!ranked_match_host(K.match, K.host, sizeof(K.host)) ||
        !ranked_match_url(K.match, production, !strncmp(api, "https:", 6), K.access, K.ws_url, sizeof(K.ws_url), K.ws_log, sizeof(K.ws_log))) {
        char text[300];
        join_error_text("GameIssue", text, sizeof(text));
        fail("%s", text);
        return;
    }
    KN_LOG_DEBUG1("[krunker] ranked match: opening %s%s\n", K.ws_log, K.access[0] ? "at=(the krunker.io account's token)" : "");
    load_ws_texts();
    K.state = KS_CONNECTING;
    kmap_reset();
    pthread_mutex_lock(&K.lock);
    krunker_session_init(&K.link.codec, krunker_build()->ahkey); // this join's build (krunker_link_reset keeps it)
    krunker_link_reset(&K.link);
    K.link.account = K.access[0] != 0 && krunker_account_signed_in(); // (not FRVR's anonymous session: a guest)
    pthread_mutex_unlock(&K.lock);
    ws_open();
}

// A queue hand-off's socket (krunker_net_join_queue): queue_host[:queue_port]/ws?gameId=&bpt=... with no seek, as v10's
// load does with the saved queueHost / queuePort / bpt / gId (deob-10.0.3.js:261510-261526); the same build as a ranked
// match's (the page's).
static void open_queue(void) {
    socket_url(K.queue_host, is_production() || !K.queue_port[0] ? NULL : K.queue_port, K.game_id, NULL, K.bypass);
    KN_LOG_DEBUG1("[krunker] queue hand-off: opening %s\n", K.ws_log);
    load_ws_texts();
    K.state = KS_CONNECTING;
    kmap_reset();
    pthread_mutex_lock(&K.lock);
    krunker_session_init(&K.link.codec, krunker_build()->ahkey); // this join's build (krunker_link_reset keeps it)
    krunker_link_reset(&K.link);
    K.link.account = K.access[0] != 0 && krunker_account_signed_in(); // (not FRVR's anonymous session: a guest)
    pthread_mutex_unlock(&K.lock);
    ws_open();
}

// FRVR's token for this join (krunker_account_frvr_token): the account's, else the anonymous session's (v10's
// seek and game socket send getFreshAccessToken's, whichever platform, deob-10.0.7.js:149727, 229296); NULL = none.
// Then the current Krunker build (on_build), then the seek.
static void on_access(void *user, const char *token) {
    if (stale(user) || K.state != KS_ACCOUNT) return;
    snprintf(K.access, sizeof(K.access), "%s", token && strlen(token) < sizeof(K.access) ? token : "");
    if (K.access[0] && krunker_account_signed_in()) KN_LOG_DEBUG1("[krunker] joining with the krunker.io account %s\n", krunker_account_name());
    else if (K.access[0]) KN_LOG_DEBUG1("[krunker] joining as a guest with FRVR's anonymous session\n");
    else if (krunker_account_signed_in()) printf("[krunker] the krunker.io account has no usable token: joining as a guest\n");
    if (K.match[0]) return open_match();
    if (K.bypass[0]) return open_queue();
    K.state = KS_BUILD;
    krunker_build_refresh(build_url(), 0, on_build, user);
}

// A seek refused for its build (seek-game InvalidVersion / NoServersMatchQuery: no server runs the
// buildVersion of dataQuery.v). Krunker shipped a build this client has not seen yet, or the cached one
// is stale: a forced refresh of the published build, then the compiled one, each only when it is a
// buildVersion not refused yet. 1 = a retry runs.
static void on_build_retry(void *user, KrunkerBuildSource src, const char *client_version, const char *why);
static int retry_version(const char *error) {
    if (K.version_retries >= 2 || (!build_url() && !krunker_build()->live)) return 0; // (nowhere else to get a build)
    snprintf(K.refused_build[K.version_retries], sizeof(K.refused_build[0]), "%s", krunker_build()->build_version);
    K.version_retries++;
    KN_LOG_DEBUG1("[krunker] seek-game: %s for buildVersion %s: checking for a newer Krunker build\n", error, krunker_build()->build_version);
    K.state = KS_BUILD;
    krunker_build_refresh(build_url(), 1, on_build_retry, (void *) (uintptr_t) K.generation);
    return 1;
}

static int build_refused(const char *build_version) {
    for (int i = 0; i < K.version_retries; i++) {
        if (!strcmp(K.refused_build[i], build_version)) return 1;
    }
    return 0;
}

static void on_build_retry(void *user, const KrunkerBuildSource src, const char *client_version, const char *why) {
    if (stale(user) || K.state != KS_BUILD) return;
    if (src == KRUNKER_BUILD_SRC_REFUSED) {
        fail_build_refused(client_version, why);
        return;
    }
    if (build_refused(krunker_build()->build_version) && !build_refused(krunker_build_compiled()->build_version)) {
        printf("[krunker] the published build is the refused one: trying the compiled build (%s)\n", krunker_build_compiled()->client_version);
        krunker_build_use(NULL);
    }
    if (build_refused(krunker_build()->build_version)) {
        char text[300];
        printf("[krunker] no Krunker build this client knows is served now\n");
        join_error_text("NoServersMatchQuery", text, sizeof(text)); // v10's GAME UPDATING
        fail("%s", text);
        return;
    }
    KN_LOG_VERBOSE2("[krunker] seeking again with Krunker %s (buildVersion %s)\n", krunker_build()->client_version, krunker_build()->build_version);
    matchmaker();
    K.captcha_attempts = K.captcha_sent = 0;
    K.captcha_unavailable_retry = 0;
    start_seek();
}

// The region is known: the account's token, then the list or the seek.
static void join_seek(void) {
    if (K.exclude[0]) KN_LOG_DEBUG1("[krunker] finding a new official game (region %s, not %s) through %s\n", K.region, K.exclude, K.matchmaker);
    else KN_LOG_DEBUG1("[krunker] joining official game %s (region %s) through %s\n", K.game_id[0] ? K.game_id : "(any)", K.region, K.matchmaker);
    // the live client's order (seek, :147412): the account's fresh access token first (a refresh when it
    // is about to expire), then on_access starts Find New Game's list or seek-game, no validation token;
    // generate-token only before a captcha retry (captcha_done) or after a refused token (on_seek)
    K.state = KS_ACCOUNT;
    krunker_account_frvr_token(on_access, (void *) (uintptr_t) K.generation);
}

static void on_region(void *user, const char *region) {
    if (stale(user) || K.state != KS_REGION) return;
    snprintf(K.region, sizeof(K.region), "%s", region && region[0] ? region : KRUNKER_DEFAULT_REGION);
    join_seek();
}

// krunker_net_join, or (seek_new) Find New Game: no game asked for, excludeGame = exclude; seek_new 2:
// the lobby list first (on_game_list).
static int join(Client *client, const char *game_id, const char *region, const int seek_new, const char *exclude, const int reload,
                const char *connection) {
    if (!client) return 0;
    if (!K.client) krunker_net_attach(client);
    client_leave_game(client); // the game being left (ours, the offline one or another official one) goes now
    if (K.state != KS_OFF) krunker_net_leave(client, NULL); // another official game: an intended switch
    // our own transports and the offline game make way (an intended switch, not a drop)
    client_net_release(client);
    if (client->game.player_count) client_clear_players(client);
    client->in_game = 0;
    client->menu_play_pending = 0;
    // v10's loading state for the whole join (matchmaker, captcha, socket, map): the spinner until
    // the game's INIT, never a toast (menu_poll_connection lifts it on the connect, present_failure
    // replaces it with the Lost Connection screen)
    if (!menu_connecting()) menu_show_connecting_map(NULL);
    client->game.is_official = 1; // krunker.io's own lobby: the KrunkNative-only classes are out (game_class_allowed)

    K.generation++;
    snprintf(K.game_id, sizeof(K.game_id), "%s", game_id ? game_id : "");
    snprintf(K.match, sizeof(K.match), "%s", connection ? connection : "");
    K.seek_new = seek_new;
    K.seek_new_retries = 0;
    // Quick Play's retry (quick_play_retry.h): a Find New Game join tries again after a full answer, and so does a
    // join a Quick Play search armed (krunker_lobbies, Quick Join). Any other join keeps its answer.
    K.qp_fn = NULL;
    K.qp_user = NULL;
    if (seek_new) K.qp_fn = kio_seek_again;
    else quick_play_retry_take(&K.qp_fn, &K.qp_user);
    K.qp_gen = quick_play_retry_generation();
    K.reload = reload && K.game_id[0];
    K.fallback[0] = 0;
    K.fallback_rank = 0;
    K.full_count = 0;
    snprintf(K.exclude, sizeof(K.exclude), "%s", exclude ? exclude : "");
    char r[48];
    if (region && region[0]) snprintf(K.region, sizeof(K.region), "%s", region);
    else if (option("KRUNKNATIVE_KRUNKER_REGION", "krunkerRegion", r, sizeof(r))) snprintf(K.region, sizeof(K.region), "%s", r);
    else if (seek_prefs_krunker_region()[0]) snprintf(K.region, sizeof(K.region), "%s", seek_prefs_krunker_region()); // Settings > Quickplay
    else snprintf(K.region, sizeof(K.region), "%s", krunker_seek_region()); // the ping race's ("" = it runs first)
    wipe(K.token, sizeof(K.token)); // a token of an earlier join is never carried into this one
    K.connected = 0;
    K.altcha_pending = 0;
    K.captcha_attempts = K.captcha_sent = 0;
    K.captcha_unavailable_retry = 0;
    K.token_retries = 0;
    K.version_retries = 0;
    K.pow_shown = 0;
    K.leave_unsupported = 0;
    K.leave_closed = 0;
    kmap_reset();
    K.leave_error = 0;
    K.failure[0] = 0;
    wipe(K.captcha, sizeof(K.captcha));
    load_texts();
    matchmaker();
    wipe(K.access, sizeof(K.access));
    socket_extras(); // tc= / dm= of this join's socket
    // a queue hand-off's bypass token and socket (krunker_net_join_queue), for this join only
    wipe(K.bypass, sizeof(K.bypass));
    K.queue_host[0] = K.queue_port[0] = 0;
    if (g_queue_next.set) {
        snprintf(K.bypass, sizeof(K.bypass), "%s", g_queue_next.bypass);
        snprintf(K.queue_host, sizeof(K.queue_host), "%s", g_queue_next.host);
        snprintf(K.queue_port, sizeof(K.queue_port), "%s", g_queue_next.port);
        wipe(&g_queue_next, sizeof(g_queue_next));
    }
    snprintf(K.seek_map, sizeof(K.seek_map), "%s", g_play_next); // krunker_net_join_map's, for this join only
    g_play_next[0] = 0;
    K.play_host = 0;
    // Zero-RTT Bot POV fast-path: skip ping race, account, build.json, token, and seek-game.
    if (krunker_pov_mirror_enabled() && K.game_id[0]) {
#ifdef __EMSCRIPTEN__
        char *origin_ws = (char *) EM_ASM_PTR({
            try {
                var scheme = location.protocol === 'https:' ? 'wss://' : 'ws://';
                return stringToNewUTF8(scheme + location.host);
            } catch (e) { return 0; }
        });
        const char *base = (origin_ws && origin_ws[0]) ? origin_ws : "wss://krunkbots.int.eli.gift";
        snprintf(K.ws_url, sizeof(K.ws_url), "%s/ws?gameId=%s&clientKey=pov_%s", base, K.game_id, K.game_id);
        free(origin_ws);
#else
        snprintf(K.ws_url, sizeof(K.ws_url), "ws://127.0.0.1:18911/ws?gameId=%s&clientKey=pov_%s", K.game_id, K.game_id);
#endif
        snprintf(K.ws_log, sizeof(K.ws_log), "%s", K.ws_url);
        load_ws_texts();
        K.state = KS_CONNECTING;
        kmap_reset();
        pthread_mutex_lock(&K.lock);
        krunker_session_init(&K.link.codec, krunker_build()->ahkey);
        krunker_link_reset(&K.link);
        krunker_link_pov_reset();
        K.rpc_pending_n = 0;
        K.link.account = 0;
        pthread_mutex_unlock(&K.lock);
        ws_open();
        return K.state != KS_CLOSED;
    }
    if (K.match[0] || K.bypass[0]) { // a ranked match's socket (v10's _33929) or a queue hand-off: no region, no seek; the token first
        if (K.match[0]) KN_LOG_DEBUG1("[krunker] joining the ranked match at %s (game %s)\n", K.match, K.game_id[0] ? K.game_id : "(any)");
        else KN_LOG_DEBUG1("[krunker] joining game %s at %s through its queue hand-off\n", K.game_id, K.queue_host);
        K.state = KS_ACCOUNT;
        krunker_account_frvr_token(on_access, (void *) (uintptr_t) K.generation);
        return K.state != KS_CLOSED;
    }
    if (!K.region[0]) {
        // v10's seek: __REGION__ || regionId || await getRegion() (v10.js:147397): no region given,
        // chosen or cached, so the ping race picks it first (on_region)
        K.state = KS_REGION;
        krunker_seek_region_resolve(on_region, (void *) (uintptr_t) K.generation);
        return K.state != KS_CLOSED;
    }
    join_seek();
    return K.state != KS_CLOSED;
}

int krunker_net_join(Client *client, const char *game_id, const char *region) {
    return join(client, game_id, region, 0, NULL, 0, NULL);
}

int krunker_net_join_map(Client *client, const char *map_name) {
    if (!map_name || !map_name[0] || strlen(map_name) >= sizeof(g_play_next)) return 0;
    snprintf(g_play_next, sizeof(g_play_next), "%s", map_name);
    const int started = join(client, NULL, NULL, 0, NULL, 0, NULL);
    g_play_next[0] = 0; // (a join refused before it took it)
    return started;
}

int krunker_net_play_host(void) { return K.state != KS_OFF && K.play_host; }

// K.P.D's policeJoin(gameId, bypassToken, host, port) (deob-10.0.3.js:252877-252884): v10 saves queueHost / queuePort /
// bpt / gId and reloads; the load connects to queueHost:queuePort with {gameId, bypassToken} and no seek
// (:261510-261526): bpt= is the socket's bypass token (krunker_link_socket_query). The port only off production, as a
// seek's (v10 drops it for production hosts, :261678-261680).
int krunker_net_join_queue(Client *client, const char *game_id, const char *bypass, const char *host, const char *port) {
    if (!client || !game_id || !game_id[0] || !bypass || !bypass[0] || !host || !host[0]) return 0;
    char game[sizeof(K.game_id)];
    snprintf(game, sizeof(game), "%s", game_id);
    snprintf(g_queue_next.bypass, sizeof(g_queue_next.bypass), "%s", bypass);
    snprintf(g_queue_next.host, sizeof(g_queue_next.host), "%s", host);
    snprintf(g_queue_next.port, sizeof(g_queue_next.port), "%s", port ? port : "");
    g_queue_next.set = 1;
    return join(client, game, NULL, 0, NULL, 0, NULL);
}

// v10's joinAssignment (v10:98678) and quickJoinRankedMatch (v10:98729): JOINED_RANK on the open game socket
// (only when one is open: v10's `connected` check), then the match's socket at connection (open_match). The
// current socket is left as an intended switch, like a join's. 1 = started; 0 = no client to join with.
int krunker_net_join_match(const char *connection, const char *game_id) {
    if (!K.client || !connection || !connection[0]) return 0;
    if (K.state == KS_OPEN) {
        pthread_mutex_lock(&K.lock);
        krunker_link_send(&K.link, krunker_c2s_wire(KRUNKER_C2S_JOINED_RANK), NULL, 0);
        pthread_mutex_unlock(&K.lock);
    }
    return join(K.client, game_id, NULL, 0, NULL, 0, connection);
}

// v10's isInOtherRankedMatch (v10:98528): the open game socket is a ranked game (its init's isRanked) on a
// host other than connection's. A MATCHED for it is ignored, as v10 does.
int krunker_net_ranked_elsewhere(const char *connection) {
    char host[256];
    if (K.state != KS_OPEN || !ranked_match_host(connection, host, sizeof(host))) return 0;
    pthread_mutex_lock(&K.lock);
    const int ranked = K.link.is_ranked;
    pthread_mutex_unlock(&K.lock);
    return ranked && K.host[0] && strcmp(host, K.host) != 0;
}

// Reload (game_reload.c): the official game the player was in, by its id (the copies: K.game_id may be
// the argument itself, and join() leaves the current session first)
int krunker_net_reload_join(Client *client, const char *game_id, const char *region) {
    char game[sizeof(K.game_id)], r[sizeof(K.region)];
    snprintf(game, sizeof(game), "%s", game_id ? game_id : "");
    snprintf(r, sizeof(r), "%s", region ? region : "");
    KN_LOG_DEBUG1("[krunker] reload: rejoining official game %s\n", game[0] ? game : "(any)");
    return join(client, game, r[0] ? r : NULL, 0, NULL, 1, NULL);
}

// krunker.io's Find New Game (F4 / backToOrigin(false, {exclude: game}), game.deob.js :141618-141626,
// :222300-222308): a seek in the same region with excludeGame = the game the player is in (or was in
// last); recent ones the matchmaker still answers are re-sought (on_seek).
int krunker_net_seek_new(Client *client, const char *region, const int use_list) {
    char r[sizeof(K.region)] = "";
    if (region && region[0]) snprintf(r, sizeof(r), "%s", region);
    else if (K.region[0]) snprintf(r, sizeof(r), "%s", K.region); // the region the player is playing in
    return join(client, NULL, r[0] ? r : NULL, use_list ? 2 : 1, K.recent.count ? K.recent.ids[0] : NULL, 0, NULL);
}

int krunker_net_recent_rank(const char *game_id) { return recent_lobbies_rank(&K.recent, game_id); }

const char *krunker_net_game(void) { return K.state == KS_OPEN || K.state == KS_CONNECTING ? K.game_id : ""; }

// K.game_id outlives the session (KS_OFF keeps it): the session accessors check the state
const char *krunker_net_session_game(void) { return K.state != KS_OFF ? K.game_id : ""; }
const char *krunker_net_region(void) { return K.region; }

// krunker_lobbies.c opens the same link for the browser opt-out (KRUNKER_DEFAULT_SITE); ids are
// [A-Za-z0-9:_-] (krunker_lobbies.c id_ok), so they need no escaping
int krunker_net_invite_link(char *out, const size_t n) {
    const char *game = krunker_net_session_game();
    if (!out || !n || !game[0]) return 0;
    const char *site = getenv("KRUNKNATIVE_KRUNKER_URL");
    snprintf(out, n, "%s/?game=%s", site && site[0] ? site : "https://krunker.io", game);
    return 1;
}

void krunker_net_leave(Client *client, const char *reason) {
    if (K.state == KS_OFF) return;
    if (client && K.connected) {
        pthread_mutex_lock(&client->net_lock);
        if (!reason) {
            client->net_close_intended = 1;
        } else if (!client->net_disconnect_reason[0]) { // (the server's own "error" text and code stay: client_net_queue_packet)
            snprintf(client->net_disconnect_reason, sizeof(client->net_disconnect_reason), "%s", reason);
            snprintf(client->net_disconnect_code, sizeof(client->net_disconnect_code), "000000");
        }
        pthread_mutex_unlock(&client->net_lock);
    }
    KN_LOG_DEBUG1("[krunker] leaving the official game%s%s\n", reason ? ": " : "", reason ? reason : "");
    if (reason) snprintf(K.failure, sizeof(K.failure), "%s", reason); // the error screen it ends on
    K.state = KS_OFF;
    Client *owner = client ? client : K.client;
    if (owner) owner->game.is_official = 0; // back in KrunkNative's lobbies (the KN-only classes are playable again)
    K.altcha_pending = K.pow_shown = 0;
    if (K.altcha_card) altcha_modal_hide(); // the socket's reset removes the Security Challenge card (deob-10.0.7.js:98984)
    K.altcha_card = 0;
    kmap_reset();
    wipe(K.access, sizeof(K.access));
    if (!krunker_account_owns_captcha()) krunker_captcha_close(); // a pending Turnstile request ends with the session (not a sign-in's)
    wipe(K.captcha, sizeof(K.captcha));
    wipe(K.token, sizeof(K.token));
    stop_socket(); // native: joins the thread, which reports the disconnect; web: the close callback does
    wipe(K.ws_url, sizeof(K.ws_url)); // (it carried the account's at=)
    wipe(K.bypass, sizeof(K.bypass)); // a queue hand-off's token is this join's only
    account_frames_drop();
    K.rpc_pending_n = 0; // (the session is over: no rpc answer can come)
}

void krunker_net_clear_failure(void) { K.failure[0] = 0; }

int krunker_net_failure_shown(const char *error) {
    return K.failure[0] && error && error[0] && (strstr(error, K.failure) || strstr(K.failure, error));
}

void krunker_net_reconnect(Client *client) {
    if (K.state == KS_OFF) return;
    char game[sizeof(K.game_id)], region[sizeof(K.region)];
    snprintf(game, sizeof(game), "%s", K.game_id);
    snprintf(region, sizeof(region), "%s", K.region);
    krunker_net_join(client, game, region);
}

int krunker_net_send_packet(const NetPacketType type, const void *payload, const uint16_t length) {
    if (K.state != KS_OPEN) return 0;
    if (krunker_pov_mirror_enabled()) return 0; /* Read-only Bot POV mirror never sends C2S inputs. */
    client_net_log_packet("=>", type, payload, length);
    pthread_mutex_lock(&K.lock);
    const int sent = krunker_link_send_ours(&K.link, type, payload, length);
    pthread_mutex_unlock(&K.lock);
    return sent;
}

void krunker_net_mark_input_sync(const int index) {
    if (K.state != KS_OPEN) return;
    pthread_mutex_lock(&K.lock);
    krunker_link_mark_sync(&K.link, index);
    pthread_mutex_unlock(&K.lock);
}

int krunker_net_inputs_paused(void) {
    if (K.state != KS_OPEN) return 0;
    pthread_mutex_lock(&K.lock);
    const int paused = krunker_link_inputs_paused(&K.link) || K.map_gate;
    pthread_mutex_unlock(&K.lock);
    return paused;
}

int krunker_net_is_host(void) {
    if (K.state != KS_OPEN) return 0;
    pthread_mutex_lock(&K.lock);
    const int host = krunker_link_is_host(&K.link);
    pthread_mutex_unlock(&K.lock);
    return host;
}

// v10's request object (createPrivateRoom's _67377) as the codec's values: a KrunkerValue tree whose strings
// and keys point into the cJSON tree (alive for the call); the arrays and maps take their item slots from
// one block of config_slots() values, which the caller frees after the send.
static size_t config_slots(const cJSON *j) {
    size_t n = 0;
    if (cJSON_IsArray(j)) n = (size_t) cJSON_GetArraySize(j);
    else if (cJSON_IsObject(j)) n = 2 * (size_t) cJSON_GetArraySize(j); // key and value
    const cJSON *c = NULL;
    if (cJSON_IsArray(j) || cJSON_IsObject(j)) {
        cJSON_ArrayForEach(c, j) n += config_slots(c);
    }
    return n;
}

static KrunkerValue config_value(const cJSON *j, KrunkerValue **pool) {
    if (cJSON_IsBool(j)) return KRUNKER_V_BOOL(cJSON_IsTrue(j));
    if (cJSON_IsNumber(j)) return KRUNKER_V_NUM(j->valuedouble);
    if (cJSON_IsString(j) && j->valuestring) return KRUNKER_V_STR(j->valuestring);
    if (cJSON_IsArray(j)) {
        const int n = cJSON_GetArraySize(j);
        KrunkerValue *items = *pool;
        *pool += n;
        int i = 0;
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, j) items[i++] = config_value(c, pool);
        return KRUNKER_V_ARRAY(items, n);
    }
    if (cJSON_IsObject(j)) {
        const int n = cJSON_GetArraySize(j);
        KrunkerValue *items = *pool;
        *pool += 2 * n;
        int i = 0;
        const cJSON *c = NULL;
        cJSON_ArrayForEach(c, j) {
            items[2 * i] = KRUNKER_V_STR(c->string);
            items[2 * i + 1] = config_value(c, pool);
            i++;
        }
        return KRUNKER_V_MAP(items, n);
    }
    return KRUNKER_V_NIL; // null, or a value JSON does not have
}

KrunkerHostBlock krunker_net_host_block(void) {
    if (K.state != KS_OPEN) return KRUNKER_HOST_NOT_CONNECTED;
    if (hosting.active) return KRUNKER_HOST_BUSY;
    return KRUNKER_HOST_READY;
}

int krunker_net_host_custom(const cJSON *config, const KrunkerHostDoneFn done, void *user) {
    return krunker_net_host_custom_ex(config, 0, done, user);
}

int krunker_net_host_custom_ex(const cJSON *config, const int rehost, const KrunkerHostDoneFn done, void *user) {
    if (!done || !cJSON_IsObject(config)) return 0;
    switch (krunker_net_host_block()) {
    case KRUNKER_HOST_NOT_CONNECTED:
        printf("[krunker] custom game: no official connection (join an official game first)\n");
        return 0;
    case KRUNKER_HOST_BUSY:
        KN_LOG_VERBOSE2("[krunker] custom game: a request is already waiting for krunker.io's answer\n");
        return 0;
    case KRUNKER_HOST_READY:
        break;
    }
    const size_t slots = config_slots(config);
    cJSON *copy = cJSON_Duplicate(config, 1);
    KrunkerValue *pool = calloc(slots ? slots : 1, sizeof(*pool));
    if (!pool || !copy) {
        free(pool);
        cJSON_Delete(copy);
        return 0;
    }
    KrunkerValue *next = pool;
    // v10's send(CUSTOM_SERVER, config, rid, rehost) (deob-10.0.3.js:229989-229998): rid undefined for a signed-in
    // account (nil); a guest's is the answer to the bCpt security challenge, asked first (krunker_link_host_custom)
    const int guest = !krunker_account_signed_in();
    int sent = 0;
    pthread_mutex_lock(&K.lock);
    hosting_free_config();
    hosting.config = copy;
    hosting.pool = pool;
    hosting.value = config_value(copy, &next);
    if (K.state == KS_OPEN) sent = krunker_link_host_custom(&K.link, &hosting.value, rehost ? 1 : 0, guest);
    if (!sent || !guest) hosting_free_config(); // sent at once (an account) or not at all: the values are done
    if (sent) {
        hosting.active = 1;
        hosting.replied = 0;
        hosting.deadline = glfwGetTime() + KRUNKER_HTTP_TIMEOUT_MS / 1000.0;
        hosting.done = done;
        hosting.user = user;
        hosting.game_id[0] = hosting.error[0] = 0;
    }
    pthread_mutex_unlock(&K.lock);
    if (!sent) {
        printf("[krunker] custom game: the request was not sent\n");
        return 0;
    }
    KN_LOG_VERBOSE2("[krunker] custom game: request sent to krunker.io (%zu config values%s)\n", slots,
                    guest ? ", a guest: after the bCpt security challenge" : "");
    return 1;
}

// main thread, once per frame: the answer (or the timeout) is delivered to done, once
static void host_custom_tick(const double now) {
    if (!hosting.active) return;
    char game[sizeof(K.game_id)] = "", error[sizeof(hosting.error)] = "", region[sizeof(K.region)] = "";
    pthread_mutex_lock(&K.lock);
    const int replied = hosting.replied;
    if (!replied && now < hosting.deadline) {
        pthread_mutex_unlock(&K.lock);
        return;
    }
    snprintf(game, sizeof(game), "%s", hosting.game_id);
    snprintf(error, sizeof(error), "%s", hosting.error);
    snprintf(region, sizeof(region), "%s", K.region);
    const KrunkerHostDoneFn done = hosting.done;
    void *user = hosting.user;
    hosting.active = 0;
    hosting.done = NULL;
    krunker_link_host_cancel(&K.link); // a guest's request still waiting for its challenge ends with it
    hosting_free_config();
    pthread_mutex_unlock(&K.lock);
    if (!replied) printf("[krunker] custom game: no answer from krunker.io\n");
    if (!done) return;
    if (game[0]) {
        KN_LOG_DEBUG1("[krunker] custom game: created %s\n", game);
        done(user, game, region, NULL);
        return;
    }
    done(user, NULL, region, error[0] ? error : KRUNKER_CUSTOM_TRYAGAIN);
}

// KRUNKNATIVE_KRUNKER_TRACE=sync: one line a second while we have a player in the official game, the
// numbers that tell "the server does not take my inputs" from "it takes them and disagrees": "q"
// windows and input frames sent in that second (v10: ~tf windows a second, netRate frames), the last
// isn sent and the server's last ack ("l" inputSN; "behind" = isn - ack, a few windows at most when it
// keeps up, growing when it does not), "l" / "f" received, the corrections reconciliation made (above
// NET_RECON_CORRECTION_EPS) and the largest (units), the pending inputs, where the last "l" put us and
// where we are now, the locks (lm, lock, paused) and the CHEAT_CHECKs answered / failed so far.
static void trace_sync_tick(Client *client) {
    static double last_at;
    static unsigned q0, frames0, syncs0, failed0, recons0, corr0;
    static int primed;
    if (!trace_mode() || K.state != KS_OPEN || !client) return;
    const double now = glfwGetTime();
    if (primed && now - last_at < 1.0) return;
    pthread_mutex_lock(&K.lock);
    const unsigned q = K.link.q_sent, frames = K.link.q_frames, syncs = K.link.syncs, failed = K.link.sync_failed;
    const int isn = K.link.last_isn_sent, ack = K.link.last_ack, move_lock = K.link.move_lock, locked = K.link.locked;
    const int paused = krunker_link_inputs_paused(&K.link) || K.map_gate;
    const unsigned cc_ok = K.link.cc_answered, cc_bad = K.link.cc_failed;
    const float sx = K.link.sync_pos[0], sy = K.link.sync_pos[1], sz = K.link.sync_pos[2];
    pthread_mutex_unlock(&K.lock);
    const unsigned recons = client->net_recon_count, corr = client->net_recon_corrections;
    if (primed && client->me && client->me->active) {
        const double dt = now - last_at;
        const Player *me = client->me;
#define SINCE(v, v0) ((v) >= (v0) ? (v) - (v0) : (v)) // a new socket restarts the link's counters

        KN_LOG_VERBOSE2("[krunker] sync %.1fs: q %u (%u inputs) isn %d ack %d (%d behind) l %u f %u corr %u/%u max %.2f pending %zu "
               "srv %.2f %.2f %.2f me %.2f %.2f %.2f lm %d lock %d paused %d cc %u/%u\n",
               dt, SINCE(q, q0), SINCE(frames, frames0), isn, ack, isn >= 0 && ack >= 0 ? isn - ack : -1, SINCE(syncs, syncs0),
               SINCE(failed, failed0), SINCE(corr, corr0), SINCE(recons, recons0), (double) client->net_recon_error_peak, client->net_pending_count, (double) sx, (double) sy, (double) sz,
               (double) me->position.x, (double) me->position.y, (double) me->position.z, move_lock, locked, paused, cc_ok, cc_bad);
#undef SINCE
        fflush(stdout);
    }
    client->net_recon_error_peak = 0.0f;
    q0 = q, frames0 = frames, syncs0 = syncs, failed0 = failed, recons0 = recons, corr0 = corr;
    last_at = now;
    primed = 1;
}

// v10 _39013 (v10:222894): a sign-in while the game socket is open signs that socket in too,
// _33978.rpc(LOGIN, accessToken) = ["rpc", rpcCounter++, "login", token] (when the server has not
// named an account on it yet); its "a" then names the account as on a join with at=.
static void on_login_token(void *user, const char *token) {
    if ((unsigned) (uintptr_t) user != K.generation || !token || !token[0] || K.state != KS_OPEN || strlen(token) >= sizeof(K.access)) return;
    pthread_mutex_lock(&K.lock);
    int sent = 0;
    if (!K.link.account_name[0]) {
        const KrunkerValue args[] = {KRUNKER_V_STR(token)};
        sent = krunker_link_rpc(&K.link, krunker_c2s_wire(KRUNKER_C2S_LOGIN), args, 1) >= 0;
        if (sent) snprintf(K.access, sizeof(K.access), "%s", token); // the "a" it answers names this account
    }
    pthread_mutex_unlock(&K.lock);
    if (sent) KN_LOG_DEBUG1("[krunker] signed in during the game: the socket logs in with the krunker.io account\n");
}

void krunker_net_account_signed_in(void) {
    if (K.state != KS_OPEN) return;
    krunker_account_fresh_token(on_login_token, (void *) (uintptr_t) K.generation);
}

// ---------------------------------------------------------------- the game socket's ALTCHA ("cpt", bCpt)

static KrunkerAltcha g_altcha; // the main thread's copy of the challenge it answers (K.altcha is the socket thread's)

// The answer goes: the guest host's "custom" (bCpt), else "cptR" [value] (deob-10.0.7.js:98805). payload NULL: the
// pageless search found none, v10.0.3's failure branch (CAPTCHA FAILED, the socket closed).
static void altcha_answer(const char *payload) {
    pthread_mutex_lock(&K.lock);
    const int for_host = krunker_link_host_solving(&K.link); // the guest host's bCpt, not a "cpt"
    if (for_host) {
        krunker_link_host_answer(&K.link, payload); // the "custom" goes (or EV_HOST_FAILED)
    } else if (payload) {
        const KrunkerValue args[] = {KRUNKER_V_STR(payload)};
        if (krunker_link_send(&K.link, krunker_c2s_wire(KRUNKER_C2S_cptR), args, 1)) K.link.captchas_solved++;
    } else if (K.state == KS_OPEN) {
        krunker_link_captcha_failed(&K.link); // (deob-10.0.3.js:111428-111431)
    }
    pthread_mutex_unlock(&K.lock);
    if (payload && !for_host) KN_LOG_VERBOSE2("[krunker] security challenge answered (%s proof of work)\n", g_altcha.algorithm);
}

// the card's session: this socket, still open
static int altcha_card_alive(void *user) {
    (void) user;
    return K.state == KS_OPEN && K.generation == K.card_generation;
}

// the card's callback: the player's verified value (cb(value, null))
static void altcha_card_done(void *user, const char *payload) {
    (void) user;
    K.altcha_pending = K.pow_shown = 0;
    if (!altcha_card_alive(NULL)) return;
    altcha_answer(payload);
}

// {algorithm, challenge, salt, signature, maxnumber}: the widget's challengejson
static char *altcha_json(const KrunkerAltcha *a) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "algorithm", a->algorithm);
    cJSON_AddStringToObject(o, "challenge", a->challenge);
    cJSON_AddStringToObject(o, "salt", a->salt);
    cJSON_AddStringToObject(o, "signature", a->signature);
    cJSON_AddNumberToObject(o, "maxnumber", (double) a->max);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

// Main thread, each frame: the server's "cptR" hides the card; a challenge the socket thread handed over is put on
// the Security Challenge card (hidden once answered for the guest host's bCpt, :119738), or solved here in slices
// when the page cannot show it.
static void altcha_tick(void) {
    if (K.captcha_accepted) {
        K.captcha_accepted = 0;
        altcha_modal_hide(); // _hideCaptcha (:98809-98810)
    }
    if (K.altcha_card && !altcha_modal_open()) K.altcha_card = 0; // gone with its session
    pthread_mutex_lock(&K.lock);
    const int take = K.altcha_pending && !K.pow_shown;
    if (take) {
        K.pow_shown = 1;
        g_altcha = K.altcha;
    }
    const int for_host = take && krunker_link_host_solving(&K.link);
    pthread_mutex_unlock(&K.lock);
    if (take) {
        char *json = altcha_json(&g_altcha);
        const int card = json && altcha_modal_show(json, for_host, altcha_card_done, altcha_card_alive, NULL);
        free(json);
        if (card) {
            K.altcha_card = 1;
            K.card_generation = K.generation;
            return;
        }
        K.altcha_card = 0;
        krunker_captcha_pow_begin(); // no page: the slices start (nothing is shown unless it fails)
    }
    if (!K.altcha_pending || !K.pow_shown || K.altcha_card) return;
    char *payload = NULL;
    const int rc = K.state == KS_OPEN ? krunker_altcha_step(&g_altcha, KRUNKER_ALTCHA_SLICE, &payload) : -1;
    if (rc != 0) {
        K.altcha_pending = K.pow_shown = 0;
        krunker_captcha_pow_end(rc == 1);
        altcha_answer(rc == 1 ? payload : NULL);
    }
    free(payload);
}

void krunker_net_tick(Client *client) {
    krunker_captcha_tick(); // the matchmaker's Turnstile widget (the challenge webview natively)
    host_custom_tick(glfwGetTime()); // a custom game's answer or its timeout (krunker_net_host_custom)
    account_frames_tick();
    if (K.account_event || K.points_event) { // the game server's "a" (name, level) and "ua" (rankedPoints): the account
        const int signed_in = K.account_event;
        K.account_event = 0;
        K.points_event = 0;
        char name[sizeof(K.link.account_name)];
        int level = 0, rp_known = 0;
        double points = 0;
        pthread_mutex_lock(&K.lock);
        snprintf(name, sizeof(name), "%s", K.link.account_name);
        level = K.link.account_level;
        rp_known = K.link.account_rp_known;
        points = K.link.account_ranked_points;
        pthread_mutex_unlock(&K.lock);
        if (signed_in) {
            KN_LOG_DEBUG1("[krunker] the game server signed in the krunker.io account %s (level %d)\n", name, level);
            if (K.access[0]) krunker_account_note_game(name, level);
        }
        if (K.access[0] && rp_known) krunker_account_note_points(points);
    }
    if (K.state != KS_OFF) kmap_tick(client ? client : K.client);
    if (K.state == KS_OPEN && krunker_pov_mirror_enabled()) {
        Client *pc = client ? client : K.client;
        Player *me = pc ? pc->me : NULL;
        KrunkerPovPose pose;
        static uint32_t s_last_seq;
        static double s_pose_t;
        if (me && pc->game.ready && krunker_link_pov_peek(&pose)) {
            const double now = glfwGetTime();
            if (pose.seq != s_last_seq) {
                s_last_seq = pose.seq;
                s_pose_t = now;
            }
            double dt = now - s_pose_t;
            if (dt < 0.0) dt = 0.0;
            else if (dt > 0.08) dt = 0.08; /* Bound dead-reckon extrapolation to 80 ms. */
            me->position.x = pose.x + pose.vx * (float) dt;
            me->position.y = pose.y + pose.vy * (float) dt;
            me->position.z = pose.z + pose.vz * (float) dt;
            me->velocity.x = pose.vx;
            me->velocity.y = pose.vy;
            me->velocity.z = pose.vz;
            me->direction.y = pose.yaw;
            me->direction.x = pose.pitch;
            me->on_ground = (pose.flags & 1u) ? 1 : 0;
            me->crouch_val = (pose.flags & 2u) ? 1.0f : 0.0f;
            me->aim_val = (pose.flags & 4u) ? 1.0f : 0.0f;
            me->did_shoot = (pose.flags & 8u) ? 1 : 0;
            me->active = (pose.flags & 16u) ? 1 : 0;
            if (pose.health >= 0) me->health = (float) pose.health;
            pc->camera.rotation.x = pose.pitch;
            pc->camera.rotation.y = pose.yaw;
        }
    }
    trace_sync_tick(client ? client : K.client);
    recps_probe_tick();
    if (K.leave_unsupported && K.state != KS_OFF) {
        // init's map cannot be shown (not in krunker_maps.h's table, the cache or the API; or no map at all):
        // the session ends on the error screen saying which map and why, instead of a loading screen forever
        char label[sizeof(K.map_label)], why[sizeof(K.map_why)], text[sizeof(K.tpl.map) + sizeof(label) + sizeof(why)];
        pthread_mutex_lock(&K.lock);
        K.leave_unsupported = 0;
        snprintf(label, sizeof(label), "%s", K.map_label);
        snprintf(why, sizeof(why), "%s", K.map_why);
        pthread_mutex_unlock(&K.lock);
        i18n_replace(text, sizeof(text), K.tpl.map, 2, I18N_ARGV(label, why));
        KN_LOG_DEBUG1("[krunker] leaving: %s\n", text);
        Client *leaving = client ? client : K.client;
        krunker_net_leave(leaving, text);
        if (leaving) on_client_socket_failed(leaving, text); // the session ended: the Lost Connection screen says why
        return;
    }
    if (K.leave_error && K.state != KS_OFF) {
        // the server's "error" (an idle kick, ...) or "dc": the session is over. The live client closes
        // its socket and shows the error screen (v10's gW); ours closes it now instead of waiting for
        // the server's close, which stops the game, and the Lost Connection screen says why (the
        // "error" packet's own text and code, client_net_queue_packet; else leave_text)
        K.leave_error = 0;
        char text[sizeof(K.leave_text)];
        pthread_mutex_lock(&K.lock);
        snprintf(text, sizeof(text), "%s", K.leave_text);
        pthread_mutex_unlock(&K.lock);
        printf("[krunker] the server ended the session (%s): closing the socket\n", text);
        krunker_net_leave(client ? client : K.client, text);
        return;
    }
    if (K.leave_closed && K.state != KS_OFF) {
        // "00" UPDATE_NAMES without keepOpen (game.deob.js:220322): the live client closes the socket
        // itself; ours leaves the game the same way, with the session's end as the reason
        K.leave_closed = 0;
        printf("[krunker] the server ended the session (UPDATE_NAMES): closing the socket\n");
        krunker_net_leave(client ? client : K.client, K.tpl.closed);
        return;
    }
    if (K.pow_result) { // native: the socket thread answered a "cpt"
        const int solved = K.pow_result == 1;
        K.pow_result = 0;
        krunker_captcha_pow_end(solved);
    }
    altcha_tick();
    if (!K.notice_pending) return;
    pthread_mutex_lock(&K.lock);
    char text[sizeof(K.notice)];
    snprintf(text, sizeof(text), "%s", K.notice);
    const int captcha = K.captcha_pending;
    K.notice_pending = K.captcha_pending = 0;
    pthread_mutex_unlock(&K.lock);
    if (captcha) {
        // a "cpt" this client cannot answer (not SHA-256 / -384 / -512, or too big): the Security Challenge
        // modal's passive card shows it failed, the popup says what (the session goes on until the server decides)
        krunker_captcha_pow_end(0);
    }
    ui_error_popup(text); // an error the player stays in the game past: v10's error popup (it escapes the text)
}
