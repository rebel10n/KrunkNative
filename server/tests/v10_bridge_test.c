// The v10 bridge over real sockets (server/bridge/v10_bridge.c): the port of main() in
// net-bridge/v10Proxy.test.ts. One kn_loop runs a fake KrunkerBox server (TCP, knet frames), the bridge
// (knsvc HTTP + WebSocket on loopback) and a fake v10 client (knsvc's WebSocket client, msgpack through
// the official codec with the 0x2a ahNum trailer). The steps and their assertions are the TS test's, in
// its order; the checks name the TS assertion they port. Prints "v10_bridge_test: N checks, M failed".
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ai.h"
#include "live_trade.h"
#include "net_ext.h" /* NET_PACKET_EXT */
#include "knsvc/buf.h"
#include "knsvc/loop.h"
#include "knsvc/ws.h"
#include "krunker_proto.h"
#include "shared.h"
#include "social_v7.h"
#include "v10_bridge.h"
#include "v10_translate.h"

static int g_checks, g_failures;
#define CHECK(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } \
} while (0)

static kn_loop *g_loop;
#define T_EN_LEN 35 // the v10 "en" array

// ---- a value equality for the decoded frames (exact doubles, the TS deepStrictEqual)
static int32_t rd_i32_test(const uint8_t *b, size_t at) {
    return (int32_t)((uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24);
}

static int vequal(const KrunkerValue *a, const KrunkerValue *b) {
    if (!a || !b) return a == b;
    if (a->type != b->type) return 0;
    switch ((KrunkerValueType)a->type) {
    case KRUNKER_NIL: return 1;
    case KRUNKER_BOOL: return (a->u.boolean != 0) == (b->u.boolean != 0);
    case KRUNKER_NUM: return a->u.num == b->u.num;
    case KRUNKER_STR: return a->len == b->len && memcmp(a->u.str, b->u.str, a->len) == 0;
    case KRUNKER_ARRAY:
        if (a->len != b->len) return 0;
        for (uint32_t i = 0; i < a->len; i++)
            if (!vequal(&a->u.items[i], &b->u.items[i])) return 0;
        return 1;
    case KRUNKER_MAP:
        if (a->len != b->len) return 0;
        for (uint32_t i = 0; i < 2 * a->len; i++)
            if (!vequal(&a->u.items[i], &b->u.items[i])) return 0;
        return 1;
    default: return 0;
    }
}
// the value of a string key of a map (NULL when absent)
static const KrunkerValue *map_get(const KrunkerValue *m, const char *key) {
    if (!m || m->type != KRUNKER_MAP) return NULL;
    for (uint32_t i = 0; i < m->len; i++) {
        const KrunkerValue *k = &m->u.items[2 * i];
        if (k->type == KRUNKER_STR && k->len == strlen(key) && !memcmp(k->u.str, key, k->len)) return &m->u.items[2 * i + 1];
    }
    return NULL;
}
static int is_str(const KrunkerValue *v, const char *s) {
    return v && v->type == KRUNKER_STR && v->len == strlen(s) && !memcmp(v->u.str, s, v->len);
}

// ---- the fake KrunkerBox server (the bridge's TCP peer): every frame it gets, and the frames it sends
typedef struct {
    uint8_t type;
    uint8_t *payload;
    size_t len;
    int conn;    /* 0: the first bridge session's connection, 1: the second's */
} NFrame;
typedef struct {
    int lfd;
    int cfd, cfd2;      /* the connections: the first and the second bridge session (-1 when none) */
    int accepted;       /* connections accepted so far (at most two) */
    int closed1, closed2;
    kn_buf in, in2;     /* the bytes not yet framed, per connection */
    NFrame *frames;
    size_t n, cap;
    int port;
} Native;
static Native g_native;

static void native_store(Native *nt, int conn, uint8_t type, const uint8_t *p, size_t len) {
    if (nt->n == nt->cap) {
        nt->cap = nt->cap ? nt->cap * 2 : 32;
        nt->frames = realloc(nt->frames, nt->cap * sizeof *nt->frames);
    }
    NFrame *f = &nt->frames[nt->n++];
    f->type = type;
    f->len = len;
    f->conn = conn;
    f->payload = malloc(len ? len : 1);
    if (len) memcpy(f->payload, p, len);
}

static void native_on_conn(kn_loop *loop, int fd, unsigned events, void *ud) {
    (void)loop;
    (void)events;
    Native *nt = ud;
    const int conn = fd == nt->cfd2 ? 1 : 0;
    kn_buf *in = conn ? &nt->in2 : &nt->in;
    uint8_t buf[65536];
    const ssize_t r = recv(fd, buf, sizeof buf, 0);
    if (r <= 0) {
        if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
        kn_loop_del_fd(g_loop, fd);
        close(fd);
        if (conn) {
            nt->cfd2 = -1;
            nt->closed2 = 1;
        } else {
            nt->cfd = -1;
            nt->closed1 = 1;
        }
        return;
    }
    kn_buf_append(in, buf, (size_t)r);
    while (in->len >= 3) {
        const size_t size = ((uint8_t)in->data[1] << 8) | (uint8_t)in->data[2];
        if (in->len < 3 + size) break;
        native_store(nt, conn, (uint8_t)in->data[0], (const uint8_t *)in->data + 3, size);
        kn_buf_consume(in, 3 + size);
    }
}

static void native_on_listen(kn_loop *loop, int fd, unsigned events, void *ud) {
    (void)events;
    Native *nt = ud;
    const int c = accept(fd, NULL, NULL);
    if (c < 0) return;
    if (nt->accepted == 0) nt->cfd = c; /* blocking writes: the test sends small frames only */
    else if (nt->accepted == 1) nt->cfd2 = c;
    else {
        close(c); /* the test opens two sessions at most */
        return;
    }
    nt->accepted++;
    kn_loop_add_fd(loop, c, KN_EV_READ, native_on_conn, nt);
}

static int native_start(Native *nt) {
    nt->lfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    int one = 1;
    setsockopt(nt->lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(nt->lfd, (struct sockaddr *)&a, sizeof a) != 0 || listen(nt->lfd, 4) != 0) return -1;
    socklen_t al = sizeof a;
    getsockname(nt->lfd, (struct sockaddr *)&a, &al);
    nt->port = ntohs(a.sin_port);
    nt->cfd = -1;
    nt->cfd2 = -1;
    kn_set_nonblock(nt->lfd);
    return kn_loop_add_fd(g_loop, nt->lfd, KN_EV_READ, native_on_listen, nt);
}

// a frame to the bridge session on this connection (0: the first session, 1: the second)
static void native_send_conn(Native *nt, int conn, uint8_t type, const uint8_t *p, size_t len) {
    const int fd = conn ? nt->cfd2 : nt->cfd;
    uint8_t head[3] = {type, (uint8_t)(len >> 8), (uint8_t)len};
    size_t sent = 0;
    uint8_t *all = malloc(3 + len);
    memcpy(all, head, 3);
    if (len) memcpy(all + 3, p, len);
    while (sent < 3 + len) {
        const ssize_t w = send(fd, all + sent, 3 + len - sent, MSG_NOSIGNAL);
        if (w > 0) sent += (size_t)w;
        else if (w < 0 && errno == EINTR) continue;
        else break;
    }
    free(all);
}
static void native_send(Native *nt, uint8_t type, const uint8_t *p, size_t len) { native_send_conn(nt, 0, type, p, len); }

static uint16_t pack_ext(uint8_t *out, uint16_t sub, const void *body, uint16_t len) {
    out[0] = (uint8_t)(sub & 0xFF);
    out[1] = (uint8_t)(sub >> 8);
    if (len) memcpy(out + 2, body, len);
    return (uint16_t)(2 + len);
}

// One v10.0.3 entity record as the server sends it: EXT subtype, NetExtJsonChunk {0, 1}, the JSON (ks_entities.c)
static void send_entity_ext(const uint16_t subtype, const char *json) {
    uint8_t buf[2 + sizeof(NetExtJsonChunk) + 512];
    const size_t n = strlen(json);
    buf[0] = (uint8_t) (subtype & 0xff);
    buf[1] = (uint8_t) (subtype >> 8);
    buf[2] = 0;
    buf[3] = 1;
    memcpy(buf + 4, json, n);
    native_send(&g_native, NET_PACKET_EXT, buf, 4 + n);
}

static int native_count(uint8_t type) {
    int c = 0;
    for (size_t i = 0; i < g_native.n; i++) c += g_native.frames[i].type == type;
    return c;
}
static NFrame *native_nth(uint8_t type, int nth) {
    int k = 0;
    for (size_t i = 0; i < g_native.n; i++)
        if (g_native.frames[i].type == type && k++ == nth) return &g_native.frames[i];
    return NULL;
}
// the frames of one connection only (the two sessions' frames share one list)
static int native_count_conn(int conn, uint8_t type) {
    int c = 0;
    for (size_t i = 0; i < g_native.n; i++) c += g_native.frames[i].type == type && g_native.frames[i].conn == conn;
    return c;
}

// ---- the fake v10 client (knsvc ws client): every message the bridge sent, as bytes
typedef struct {
    uint8_t *data;
    size_t len;
} Blob;
static Blob g_blobs[256];
static size_t g_nblobs;
static kn_ws *g_client;
static int g_client_open, g_client_closed, g_client_close_code;

static void client_on_open(kn_ws *ws, void *ud) {
    (void)ws;
    (void)ud;
    g_client_open = 1;
}
static void blob_store(Blob *blobs, size_t *n, const void *data, size_t len) {
    if (*n < 256) {
        blobs[*n].data = malloc(len ? len : 1);
        memcpy(blobs[*n].data, data, len);
        blobs[*n].len = len;
        (*n)++;
    }
}
static void client_on_message(kn_ws *ws, const void *data, size_t len, int is_binary, void *ud) {
    (void)ws;
    (void)is_binary;
    (void)ud;
    blob_store(g_blobs, &g_nblobs, data, len);
}
static void client_on_close(kn_ws *ws, int code, const char *reason, void *ud) {
    (void)ws;
    (void)reason;
    (void)ud;
    g_client = NULL;
    g_client_closed = 1;
    g_client_close_code = code;
}
static const kn_ws_callbacks CLIENT_CB = {.on_open = client_on_open, .on_message = client_on_message, .on_close = client_on_close};

// the nth message with this label in a client's messages, decoded (the frame owns its memory: krunker_frame_free)
static int store_get(const Blob *blobs, size_t nb, const char *label, int nth, KrunkerFrame *out) {
    int k = 0;
    memset(out, 0, sizeof *out);
    for (size_t i = 0; i < nb; i++) {
        KrunkerFrame fr;
        memset(&fr, 0, sizeof fr);
        if (krunker_proto_decode(blobs[i].data, blobs[i].len, 0, &fr) != KRUNKER_PROTO_OK) continue;
        if (!strcmp(fr.name, label) && k++ == nth) {
            *out = fr;
            return 1;
        }
        krunker_frame_free(&fr);
    }
    return 0;
}
static int store_count(const Blob *blobs, size_t nb, const char *label) {
    int c = 0;
    for (size_t i = 0; i < nb; i++) {
        KrunkerFrame fr;
        memset(&fr, 0, sizeof fr);
        if (krunker_proto_decode(blobs[i].data, blobs[i].len, 0, &fr) == KRUNKER_PROTO_OK && !strcmp(fr.name, label)) c++;
        krunker_frame_free(&fr);
    }
    return c;
}
// the index of the first message with this label in a client's messages (-1 when there is none)
static int store_first_index(const Blob *blobs, size_t nb, const char *label) {
    for (size_t i = 0; i < nb; i++) {
        KrunkerFrame fr;
        memset(&fr, 0, sizeof fr);
        const int hit = krunker_proto_decode(blobs[i].data, blobs[i].len, 0, &fr) == KRUNKER_PROTO_OK && !strcmp(fr.name, label);
        krunker_frame_free(&fr);
        if (hit) return (int)i;
    }
    return -1;
}
static int client_get(const char *label, int nth, KrunkerFrame *out) { return store_get(g_blobs, g_nblobs, label, nth, out); }
static int client_count(const char *label) { return store_count(g_blobs, g_nblobs, label); }
static void send_on(kn_ws *ws, const char *label, const KrunkerValue *args, uint32_t argc) {
    KrunkerBuf buf = {0};
    if (krunker_proto_encode_ah(0x2a, label, args, argc, &buf) == KRUNKER_PROTO_OK && ws) kn_ws_send_binary(ws, buf.data, buf.len);
    krunker_buf_free(&buf);
}
static void client_send(const char *label, const KrunkerValue *args, uint32_t argc) { send_on(g_client, label, args, argc); }

// ---- the second player's client (a second bridge session, the two-session test at the end of main)
static Blob g_blobs2[256];
static size_t g_nblobs2;
static kn_ws *g_client2;
static int g_client2_open, g_client2_closed;
static void client2_on_open(kn_ws *ws, void *ud) {
    (void)ws;
    (void)ud;
    g_client2_open = 1;
}
static void client2_on_message(kn_ws *ws, const void *data, size_t len, int is_binary, void *ud) {
    (void)ws;
    (void)is_binary;
    (void)ud;
    blob_store(g_blobs2, &g_nblobs2, data, len);
}
static void client2_on_close(kn_ws *ws, int code, const char *reason, void *ud) {
    (void)ws;
    (void)code;
    (void)reason;
    (void)ud;
    g_client2 = NULL;
    g_client2_closed = 1;
}
static const kn_ws_callbacks CLIENT2_CB = {.on_open = client2_on_open, .on_message = client2_on_message, .on_close = client2_on_close};
static int client2_get(const char *label, int nth, KrunkerFrame *out) { return store_get(g_blobs2, g_nblobs2, label, nth, out); }
static int client2_count(const char *label) { return store_count(g_blobs2, g_nblobs2, label); }
static void client2_send(const char *label, const KrunkerValue *args, uint32_t argc) { send_on(g_client2, label, args, argc); }

// the second player's messages as seen by the first session (its blobs): an add record for uid, a position of uid, a tracer
// from uid as the shooter, a leave of uid. Each reads its frames and frees them.
static int has_add(int32_t uid) {
    for (size_t i = 0; i < g_nblobs; i++) {
        KrunkerFrame f;
        memset(&f, 0, sizeof f);
        int hit = krunker_proto_decode(g_blobs[i].data, g_blobs[i].len, 0, &f) == KRUNKER_PROTO_OK && !strcmp(f.name, "0") && f.argc == 2 &&
                  f.args[0].type == KRUNKER_ARRAY && f.args[0].len == 53 && vequal(&f.args[0].u.items[1], &KRUNKER_V_NUM(uid));
        krunker_frame_free(&f);
        if (hit) return 1;
    }
    return 0;
}
static int has_position(int32_t uid, double x) {
    for (size_t i = 0; i < g_nblobs; i++) {
        KrunkerFrame f;
        memset(&f, 0, sizeof f);
        int hit = 0;
        if (krunker_proto_decode(g_blobs[i].data, g_blobs[i].len, 0, &f) == KRUNKER_PROTO_OK && !strcmp(f.name, "k") && f.argc >= 1 &&
            f.args[0].type == KRUNKER_ARRAY)
            for (uint32_t r = 0; !hit && r + 13 <= f.args[0].len; r += 13) {
                const KrunkerValue *items = f.args[0].u.items;
                hit = vequal(&items[r], &KRUNKER_V_NUM(uid)) && vequal(&items[r + 1], &KRUNKER_V_NUM(x));
            }
        krunker_frame_free(&f);
        if (hit) return 1;
    }
    return 0;
}
static int has_tracer(int32_t shooter, double origin_x) {
    for (size_t i = 0; i < g_nblobs; i++) {
        KrunkerFrame f;
        memset(&f, 0, sizeof f);
        int hit = krunker_proto_decode(g_blobs[i].data, g_blobs[i].len, 0, &f) == KRUNKER_PROTO_OK && !strcmp(f.name, "9") && f.argc == 1 &&
                  f.args[0].type == KRUNKER_ARRAY && f.args[0].len == 13 && vequal(&f.args[0].u.items[0], &KRUNKER_V_NUM(shooter)) &&
                  vequal(&f.args[0].u.items[7], &KRUNKER_V_NUM(origin_x));
        krunker_frame_free(&f);
        if (hit) return 1;
    }
    return 0;
}
static int has_leave(int32_t uid) {
    for (size_t i = 0; i < g_nblobs; i++) {
        KrunkerFrame f;
        memset(&f, 0, sizeof f);
        int hit = krunker_proto_decode(g_blobs[i].data, g_blobs[i].len, 0, &f) == KRUNKER_PROTO_OK && !strcmp(f.name, "2") && f.argc == 1 &&
                  vequal(&f.args[0], &KRUNKER_V_NUM(uid));
        krunker_frame_free(&f);
        if (hit) return 1;
    }
    return 0;
}

// run the loop until cond holds (or 5 s): the TS waitFor
#define WAIT_FOR(cond) do { \
    const uint64_t t0_ = kn_now_ms(); \
    while (!(cond) && kn_now_ms() - t0_ < 5000) kn_loop_run_once(g_loop, 5); \
    CHECK(cond, "timed out waiting for %s", #cond); \
} while (0)
static void pump(int ms) {
    const uint64_t t0 = kn_now_ms();
    while (kn_now_ms() - t0 < (uint64_t)ms) kn_loop_run_once(g_loop, 5);
}

// the TS test's fixtures for the native side
static uint8_t *mk(size_t n) { return calloc(1, n ? n : 1); }
static void w_i32(uint8_t *b, size_t at, int32_t v) { uint32_t u = (uint32_t)v; for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(u >> (8 * i)); }
static void w_u16(uint8_t *b, size_t at, uint16_t v) { b[at] = (uint8_t)v; b[at + 1] = (uint8_t)(v >> 8); }
static void w_f32(uint8_t *b, size_t at, float f) { uint32_t u; memcpy(&u, &f, 4); w_i32(b, at, (int32_t)u); }
static void w_f64(uint8_t *b, size_t at, double d) { uint64_t u; memcpy(&u, &d, 8); w_i32(b, at, (int32_t)(uint32_t)u); w_i32(b, at + 4, (int32_t)(uint32_t)(u >> 32)); }
static void w_str(uint8_t *b, size_t at, const char *s) { memcpy(b + at, s, strlen(s)); }

static void mode_state_buf(uint8_t *b, int32_t s0, int32_t s1, int32_t lives, int locked, const char *msg, int32_t objective, int32_t move_lock) {
    memset(b, 0, 387);
    w_i32(b, 0, 0);
    w_i32(b, 4, s0);
    w_i32(b, 8, s1);
    w_str(b, 12, "AT BASE");
    w_str(b, 44, "AT BASE");
    w_i32(b, 76, objective);
    w_i32(b, 80, -1);
    b[84] = (uint8_t)move_lock;
    b[85] = (uint8_t)locked;
    w_i32(b, 86, lives);
    b[90] = 0;
    w_str(b, 291, msg);
}
static void object_state_buf(uint8_t *b, int32_t uid, uint8_t kind, int32_t value) { w_i32(b, 0, uid); b[4] = kind; w_i32(b, 5, value); }

static void spawn_buf(uint8_t *b, int32_t uid, int is_you, int active, int32_t class_index, int32_t team, float health,
                      float px, float py, float pz, float dir0, float dir1, const char *name) {
    memset(b, 0, 150);
    w_i32(b, 0, uid);
    b[4] = (uint8_t)is_you;
    b[5] = (uint8_t)active;
    w_i32(b, 6, class_index);
    w_i32(b, 10, team);
    w_f32(b, 14, health);
    w_i32(b, 18, 100);
    w_f32(b, 22, px); w_f32(b, 26, py); w_f32(b, 30, pz);
    w_f32(b, 34, dir0); w_f32(b, 38, dir1);
    w_str(b, 42, name);
    w_i32(b, 74, -1);
    w_i32(b, 78, -1); w_i32(b, 82, -1); w_i32(b, 86, -1); w_i32(b, 90, -1); w_i32(b, 94, -1); w_i32(b, 98, -1); w_i32(b, 102, -1);
    w_i32(b, 106, -1);
    w_f32(b, 110, 1);
    for (int i = 114; i <= 146; i += 4) w_i32(b, (size_t)i, -1);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_loop = kn_loop_new();
    CHECK(g_loop != NULL, "a loop");
    CHECK(native_start(&g_native) == 0, "the fake native server listens");

    // the bridge in v10 mode, on loopback (the TS: v10Proxy.attach on an http server)
    V10BridgeConfig cfg = {.bind_host = "127.0.0.1", .listen_port = 0, .native_host = "127.0.0.1", .native_port = g_native.port, .lobby_id = NULL};
    V10Bridge *bridge = v10_bridge_new(g_loop, &cfg);
    CHECK(bridge != NULL && v10_bridge_listen(bridge) == 0, "the bridge listens");
    const int bport = v10_bridge_port(bridge);

    // the fake v10 client connects
    char url[128];
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws?gameId=test", bport);
    kn_ws_options copts;
    memset(&copts, 0, sizeof copts);
    g_client = kn_ws_connect(g_loop, url, &CLIENT_CB, &copts, NULL);
    CHECK(g_client != NULL, "the client starts connecting");
    WAIT_FOR(g_client_open);

    // 1. the connect packets the v10 client needs (io-init, load, inst-id), each with a trailer
    WAIT_FOR(client_count("io-init") == 1);
    KrunkerFrame io, ld, inst;
    CHECK(client_get("io-init", 0, &io) && io.argc == 1 && io.args[0].type == KRUNKER_STR && io.args[0].len == 12, "io-init carries a 12-char socket id");
    char socket_id[13] = "";
    if (io.argc) memcpy(socket_id, io.args[0].u.str, io.args[0].len);
    WAIT_FOR(client_count("load") == 1);
    CHECK(client_get("load", 0, &ld) && ld.argc == 2 && vequal(&ld.args[0], &KRUNKER_V_NUM(20000)) && is_str(&ld.args[1], socket_id),
          "load is [20000, socket id]");
    WAIT_FOR(client_count("inst-id") == 1);
    CHECK(client_get("inst-id", 0, &inst) && inst.argc == 1 && is_str(&inst.args[0], "KN:local"), "inst-id is KN:local");
    krunker_frame_free(&io);
    krunker_frame_free(&ld);
    krunker_frame_free(&inst);
    CHECK(g_client && g_client_open, "the client is open");

    // 2. the bridge opens the native socket and writes the forwarded address first
    WAIT_FOR(g_native.cfd >= 0 && native_count(NET_PACKET_FORWARDED) == 1);
    NFrame *fwd = native_nth(NET_PACKET_FORWARDED, 0);
    CHECK(fwd != NULL && fwd->len == 9 && !memcmp(fwd->payload, "127.0.0.1", 9), "the forwarded frame is the loopback peer (9 bytes)");
    CHECK(g_native.n == 1, "nothing else until the client speaks");

    // 3. LOAD -> HELLO: protocol 1.4.2 (the TS HELLO), the Krunker v10 ruleset bit
    client_send("load", NULL, 0);
    WAIT_FOR(native_count(NET_PACKET_HELLO) == 1);
    NFrame *hello = native_nth(NET_PACKET_HELLO, 0);
    CHECK(hello && hello->len == 4 && hello->payload[0] == 1 && hello->payload[1] == 4 && hello->payload[2] == NET_PROTOCOL_PATCH_SOUND_V2 && hello->payload[3] == 4,
          "HELLO is [1, 4, NET_PROTOCOL_PATCH_SOUND_V2, 4] (patch 7: sound v2, without patch 8 STATE_DELTA)");
    client_send("load", NULL, 0); /* a second LOAD sends no second HELLO */
    pump(100);
    CHECK(native_count(NET_PACKET_HELLO) == 1, "a second LOAD sends no second HELLO");

    // 4. the map, the config and the network data come before the INIT: MAP_REQUEST, the held INIT, one init
    char pad[701];
    memset(pad, 'm', 700);
    pad[700] = 0;
    char map_json_buf[900];
    snprintf(map_json_buf, sizeof map_json_buf, "{\"name\":\"Test Map\",\"objects\":[],\"padding\":\"%s\"}", pad);
    const char *map_json_text = map_json_buf;
    const size_t map_len = strlen(map_json_text);
    CHECK(map_len > 496, "the map JSON spans two MAP_DATA chunks");
    const uint32_t map_hash = 0xc0ffee;
    uint8_t *map_info = mk(44);
    w_i32(map_info, 0, 3);
    w_i32(map_info, 4, (int32_t)map_hash);
    w_i32(map_info, 8, (int32_t)map_len);
    w_str(map_info, 12, "Test Map");
    const char config_text[] = "{\"host\":1,\"settings\":{\"hitBoxPad\":1,\"timeLimit\":5}}";
    const size_t config_len = strlen(config_text);
    const size_t cut = 20;
    uint8_t *network = mk(10);
    w_u16(network, 0, 10); w_u16(network, 2, 30); w_u16(network, 4, 1);
    uint8_t init[18];
    memset(init, 0, sizeof init);
    init[0] = 1; init[1] = 4; init[2] = 2;
    w_i32(init, 3, 3); w_i32(init, 7, 0); w_u16(init, 11, 30); w_i32(init, 13, 1); init[17] = 3;

    native_send(&g_native, NET_PACKET_MAP_INFO, map_info, 44);
    native_send(&g_native, NET_PACKET_INIT, init, sizeof init);
    uint8_t *chunk1 = mk(8 + cut);
    w_i32(chunk1, 0, (int32_t)config_len); w_i32(chunk1, 4, 0); memcpy(chunk1 + 8, config_text, cut);
    native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk1, 8 + cut);
    uint8_t *chunk2 = mk(8 + config_len - cut);
    w_i32(chunk2, 0, (int32_t)config_len); w_i32(chunk2, 4, (int32_t)cut); memcpy(chunk2 + 8, config_text + cut, config_len - cut);
    native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk2, 8 + config_len - cut);
    native_send(&g_native, NET_PACKET_NETWORK_DATA, network, 10);
    // v10.0.3: the entities' seed, sent ahead of the ranked flag (net.c), goes into the init's syncData.entSeed
    send_entity_ext(NET_EXT_ENTITY_SEED, "[-12345]");
    const uint8_t ranked_off[3] = {0x50, 0x80, 0};
    native_send(&g_native, NET_PACKET_EXT, ranked_off, 3);
    WAIT_FOR(native_count(NET_PACKET_MAP_REQUEST) == 1);
    NFrame *req = native_nth(NET_PACKET_MAP_REQUEST, 0);
    CHECK(req && req->len == 4 && req->payload[0] == 0xee && req->payload[1] == 0xff && req->payload[2] == 0xc0 && req->payload[3] == 0,
          "MAP_REQUEST carries the map hash");
    pump(100);
    CHECK(client_count("init") == 0, "the init is held until the map is whole");

    // the map JSON in two chunks (MAP_DATA: hash, offset, length, bytes)
    const size_t half = 496;
    uint8_t *mc1 = mk(10 + half);
    w_i32(mc1, 0, (int32_t)map_hash); w_i32(mc1, 4, 0); w_u16(mc1, 8, (uint16_t)half); memcpy(mc1 + 10, map_json_text, half);
    native_send(&g_native, NET_PACKET_MAP_DATA, mc1, 10 + half);
    const size_t rest = map_len - half;
    uint8_t *mc2 = mk(10 + rest);
    w_i32(mc2, 0, (int32_t)map_hash); w_i32(mc2, 4, (int32_t)half); w_u16(mc2, 8, (uint16_t)rest); memcpy(mc2 + 10, map_json_text + half, rest);
    native_send(&g_native, NET_PACKET_MAP_DATA, mc2, 10 + rest);
    WAIT_FOR(client_count("init") == 1);
    CHECK(client_count("init") == 1, "one init");
    KrunkerFrame ini;
    CHECK(client_get("init", 0, &ini), "the init frame");
    if (ini.argc == 20) {
        const KrunkerValue *a = ini.args;
        CHECK(vequal(&a[0], &KRUNKER_V_NUM(3)), "init arg 0 is the map index");
        CHECK(vequal(&a[1], &KRUNKER_V_NUM(0)), "init arg 1 is the mode");
        // the TS: args[6] deepStrictEqual settings, the GAME_CONFIG's settings object itself
        CHECK(a[6].type == KRUNKER_MAP && a[6].len == 2 && vequal(map_get(&a[6], "hitBoxPad"), &KRUNKER_V_NUM(1)) &&
              vequal(map_get(&a[6], "timeLimit"), &KRUNKER_V_NUM(5)), "init arg 6: the config's settings {hitBoxPad 1, timeLimit 5}");
        CHECK(a[9].type == KRUNKER_MAP && is_str(map_get(&a[9], "data"), map_json_text), "init arg 9: the map JSON text");
        CHECK(vequal(map_get(&a[11], "entSeed"), &KRUNKER_V_NUM(-12345)) && vequal(map_get(&a[11], "gor"), &KRUNKER_V_NUM(1)),
              "init arg 11: syncData {gor: 1, entSeed} (deob-10.0.3.js:220292)");
        CHECK(vequal(map_get(&a[12], "snf"), &KRUNKER_V_NUM(10)) && vequal(map_get(&a[12], "tf"), &KRUNKER_V_NUM(30)) &&
              vequal(map_get(&a[12], "sf"), &KRUNKER_V_NUM(1)), "init arg 12: networkData {snf 10, tf 30, sf 1}");
        CHECK(vequal(&a[13], &KRUNKER_V_BOOL(1)), "init arg 13 is true");
        CHECK(vequal(&a[16], &KRUNKER_V_BOOL(0)), "init arg 16 is isRanked");
        CHECK(a[11].type == KRUNKER_MAP && a[11].len == 2 && vequal(map_get(&a[11], "gor"), &KRUNKER_V_NUM(1)),
              "init arg 11 is the sync data {gor: 1, entSeed}");
    } else {
        CHECK(0, "the init has 20 arguments");
    }
    krunker_frame_free(&ini);

    // a reset-only global value before any gv clears nothing the client holds: no message, no stop
    uint8_t reset[80];
    memset(reset, 0, sizeof reset);
    reset[0] = 0x01;
    native_send(&g_native, NET_PACKET_GLOBAL_VALUE, reset, 80);
    // a global value after the INIT is a gv to the client (flags 0, the key, a double)
    uint8_t gvb[80];
    memset(gvb, 0, sizeof gvb);
    memcpy(gvb + 1, "score_limit", 11);
    w_f64(gvb, 72, 2.5);
    native_send(&g_native, NET_PACKET_GLOBAL_VALUE, gvb, 80);
    WAIT_FOR(client_count("gv") == 1);
    KrunkerFrame gv;
    CHECK(client_get("gv", 0, &gv) && gv.argc == 2 && is_str(&gv.args[0], "score_limit") && vequal(&gv.args[1], &KRUNKER_V_NUM(2.5)),
          "gv is [score_limit, 2.5]");
    krunker_frame_free(&gv);
    // a reset-only global value after values were sent logs and drops without stopping the session
    native_send(&g_native, NET_PACKET_GLOBAL_VALUE, reset, 80);
    // a malformed global value and malformed SPAWN log and drop without stopping the session
    uint8_t bad_gv[4] = {0};
    native_send(&g_native, NET_PACKET_GLOBAL_VALUE, bad_gv, sizeof bad_gv);
    uint8_t bad_sp[10] = {0};
    native_send(&g_native, NET_PACKET_SPAWN, bad_sp, sizeof bad_sp);
    CHECK(v10_bridge_untranslated("GLOBAL_VALUE") == 0 && v10_bridge_untranslated("SPAWN") == 0,
          "reset/malformed GLOBAL_VALUE and malformed SPAWN drop without stopping");
    // a string value (EXT NET_EXT_VALUE_TEXT: type u8, flags u8, key[71], text[301]) is the v10 gv / cv with the string
    // as it is (v10 stores either, deob-10.0.3.js:257834, :258558)
    uint8_t vt[2 + 374];
    memset(vt, 0, sizeof vt);
    vt[0] = (uint8_t) (NET_EXT_VALUE_TEXT & 0xff);
    vt[1] = (uint8_t) (NET_EXT_VALUE_TEXT >> 8);
    vt[2] = NET_PACKET_GLOBAL_VALUE;
    memcpy(vt + 4, "phase", 5);
    memcpy(vt + 4 + 71, "Ready", 5);
    native_send(&g_native, NET_PACKET_EXT, vt, sizeof vt);
    WAIT_FOR(client_count("gv") == 2);
    CHECK(client_get("gv", 1, &gv) && gv.argc == 2 && is_str(&gv.args[0], "phase") && is_str(&gv.args[1], "Ready"), "a string gv is [phase, Ready]");
    krunker_frame_free(&gv);
    vt[2] = NET_PACKET_CUSTOM_VALUE;
    memcpy(vt + 4, "rank\0\0", 6);
    memcpy(vt + 4 + 71, "Gold\0", 6);
    native_send(&g_native, NET_PACKET_EXT, vt, sizeof vt);
    WAIT_FOR(client_count("cv") == 1);
    CHECK(client_get("cv", 0, &gv) && gv.argc == 2 && is_str(&gv.args[0], "rank") && is_str(&gv.args[1], "Gold"), "a string cv is [rank, Gold]");
    krunker_frame_free(&gv);

    // a player sound (add) after the INIT is an asnd: uid, name, {loop, vol, rate}
    uint8_t snd[39];
    memset(snd, 0, sizeof snd);
    w_i32(snd, 0, 2); snd[4] = 1; snd[6] = 1; w_f32(snd, 7, 0.5f); w_f32(snd, 11, 1.25f); w_str(snd, 15, "footstep");
    native_send(&g_native, NET_PACKET_PLAYER_SOUND, snd, 39);
    WAIT_FOR(client_count("asnd") == 1);
    KrunkerFrame asnd;
    CHECK(client_get("asnd", 0, &asnd) && asnd.argc == 3 && vequal(&asnd.args[0], &KRUNKER_V_NUM(2)) && is_str(&asnd.args[1], "footstep") &&
          vequal(map_get(&asnd.args[2], "loop"), &KRUNKER_V_BOOL(1)) && vequal(map_get(&asnd.args[2], "vol"), &KRUNKER_V_NUM(0.5)) &&
          vequal(map_get(&asnd.args[2], "rate"), &KRUNKER_V_NUM(1.25)), "asnd is [2, footstep, {loop, vol, rate}]");
    krunker_frame_free(&asnd);

    // a player sound (remove) is an rsnd: uid, name, force
    snd[4] = 0;
    native_send(&g_native, NET_PACKET_PLAYER_SOUND, snd, 39);
    WAIT_FOR(client_count("rsnd") == 1);
    KrunkerFrame rsnd;
    CHECK(client_get("rsnd", 0, &rsnd) && rsnd.argc == 3 && vequal(&rsnd.args[0], &KRUNKER_V_NUM(2)) && is_str(&rsnd.args[1], "footstep") &&
          vequal(&rsnd.args[2], &KRUNKER_V_BOOL(0)), "rsnd is [2, footstep, false]");
    krunker_frame_free(&rsnd);

    // patch 7, which the bridge's HELLO announces: the 64-byte sound names. SOUND is game.playSound's "s" with the
    // config.networkSounds id (267 inspect_monte_carlo_spin, the name a 24-byte field could not carry), STOP_SOUND an
    // "sso", PLAYER_SOUND (79 bytes) an asnd
    uint8_t so[88];
    memset(so, 0, sizeof so);
    w_str(so, 0, "inspect_monte_carlo_spin"); w_i32(so, 64, 2); w_f32(so, 80, 0.5f); w_f32(so, 84, 1.0f);
    native_send(&g_native, NET_PACKET_SOUND, so, 88);
    WAIT_FOR(client_count("s") == 1);
    KrunkerFrame sf;
    CHECK(client_get("s", 0, &sf) && sf.argc == 11 && vequal(&sf.args[0], &KRUNKER_V_NUM(267)) && vequal(&sf.args[1], &KRUNKER_V_NUM(2)) &&
          vequal(&sf.args[5], &KRUNKER_V_NUM(0.5)) && vequal(&sf.args[9], &KRUNKER_V_BOOL(0)) && vequal(&sf.args[10], &KRUNKER_V_BOOL(0)),
          "s is [267, 2, x, y, z, 0.5, 1, nil, nil, false, false]");
    krunker_frame_free(&sf);
    uint8_t stop65[65];
    memset(stop65, 0, sizeof stop65);
    w_str(stop65, 0, "spray");
    native_send(&g_native, NET_PACKET_STOP_SOUND, stop65, 65);
    WAIT_FOR(client_count("sso") == 1);
    KrunkerFrame ssf;
    CHECK(client_get("sso", 0, &ssf) && ssf.argc == 2 && vequal(&ssf.args[0], &KRUNKER_V_NUM(0)) && vequal(&ssf.args[1], &KRUNKER_V_BOOL(0)),
          "sso is [0 (spray), false]");
    krunker_frame_free(&ssf);
    uint8_t snd2[79];
    memset(snd2, 0, sizeof snd2);
    w_i32(snd2, 0, 2); snd2[4] = 1; w_f32(snd2, 7, 1.0f); w_f32(snd2, 11, 1.0f); w_str(snd2, 15, "inspect_monte_carlo_spin");
    native_send(&g_native, NET_PACKET_PLAYER_SOUND, snd2, 79);
    WAIT_FOR(client_count("asnd") == 2);
    CHECK(client_get("asnd", 1, &asnd) && asnd.argc == 3 && is_str(&asnd.args[1], "inspect_monte_carlo_spin"), "a 79-byte PLAYER_SOUND is an asnd");
    krunker_frame_free(&asnd);

    // 1b. server sent initial browser WS ping ("pi") on connect
    WAIT_FOR(client_count("pi") >= 1);

    // the round timer is a t ["MM:SS", end, ms]
    uint8_t timer[5];
    w_i32(timer, 0, 300);
    timer[4] = 0;
    native_send(&g_native, NET_PACKET_TIMER, timer, 5);
    WAIT_FOR(client_count("t") == 1);
    KrunkerFrame t;
    CHECK(client_get("t", 0, &t) && t.argc == 3 && is_str(&t.args[0], "05:00") && vequal(&t.args[1], &KRUNKER_V_NUM(0)) &&
          vequal(&t.args[2], &KRUNKER_V_NUM(300000.0)), "t is [\"05:00\", 0, 300000]");
    krunker_frame_free(&t);

    // the joiner's mode snapshot: team scores, lives and the lock, then the object list
    uint8_t *ms = mk(387);
    mode_state_buf(ms, 5, 7, 3, 0, "", -1, 0);
    native_send(&g_native, NET_PACKET_MODE_STATE, ms, 387);
    WAIT_FOR(client_count("ts") >= 2);
    KrunkerFrame lv;
    WAIT_FOR(client_count("lv") == 1);
    CHECK(client_get("lv", 0, &lv) && lv.argc == 1 && vequal(&lv.args[0], &KRUNKER_V_NUM(3)), "lv is [3]");
    krunker_frame_free(&lv);
    KrunkerFrame ts0, ts1;
    CHECK(client_get("ts", 0, &ts0) && client_get("ts", 1, &ts1) && vequal(&ts0.args[0], &KRUNKER_V_NUM(1)) && vequal(&ts0.args[1], &KRUNKER_V_NUM(5)) &&
          vequal(&ts1.args[0], &KRUNKER_V_NUM(2)) && vequal(&ts1.args[1], &KRUNKER_V_NUM(7)), "ts are [1, 5] and [2, 7]");
    krunker_frame_free(&ts0);
    krunker_frame_free(&ts1);
    free(ms);
    uint8_t ob[9];
    object_state_buf(ob, 4, 0, 0);
    native_send(&g_native, NET_PACKET_OBJECT_STATE, ob, 9); /* do 4 */
    object_state_buf(ob, 9, 2, 1);
    native_send(&g_native, NET_PACKET_OBJECT_STATE, ob, 9); /* gte 9 open */
    WAIT_FOR(client_count("gte") == 1);
    KrunkerFrame dof, gte;
    CHECK(client_get("do", 0, &dof) && dof.argc == 1 && vequal(&dof.args[0], &KRUNKER_V_NUM(4)), "do [4]");
    CHECK(client_get("gte", 0, &gte) && gte.argc == 2 && vequal(&gte.args[0], &KRUNKER_V_NUM(9)) && vequal(&gte.args[1], &KRUNKER_V_BOOL(1)), "gte [9, true]");
    krunker_frame_free(&dof);
    krunker_frame_free(&gte);

    // the ping result answers the bridge's PONG: v10's socket-ping result handler is empty, so it is consumed
    const uint8_t pir[4] = {0x40, 0, 0, 0};
    native_send(&g_native, NET_PACKET_PING_RESULT, pir, 4);
    pump(50);
    CHECK(v10_bridge_untranslated("PING_RESULT") == 0, "PING_RESULT is consumed");

    // the v7 capability notice (249): the bridge sends chat as CHAT_SEND, so it needs nothing
    const uint8_t social[1] = {1};
    native_send(&g_native, NET_PACKET_SOCIAL_V7, social, 1);
    pump(50);
    CHECK(v10_bridge_untranslated("SOCIAL_V7") == 0, "SOCIAL_V7 is consumed");

    // the server repeats the config and the networking after the init: the same values are no change
    native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk1, 8 + cut);
    native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk2, 8 + config_len - cut);
    native_send(&g_native, NET_PACKET_NETWORK_DATA, network, 10);
    pump(50);
    CHECK(v10_bridge_untranslated("GAME_CONFIG") == 0, "a repeated config is no change");

    // the match phase after the init: gsc [3] (KN GameState 3 IN_PROGRESS)
    const uint8_t gsc[3] = {0x01, 0x09, 0x03};
    native_send(&g_native, NET_PACKET_EXT, gsc, 3);
    WAIT_FOR(client_count("gsc") == 1);
    KrunkerFrame gs;
    CHECK(client_get("gsc", 0, &gs) && gs.argc == 1 && vequal(&gs.args[0], &KRUNKER_V_NUM(3)), "gsc is [3]");
    krunker_frame_free(&gs);

    // the game announcement card (EXT 0x0302): gameAnnouncement {message, actions}
    uint8_t *card = mk(2 + 321);
    card[0] = 0x02; card[1] = 0x03;
    w_str(card, 2, "Welcome to the test");
    native_send(&g_native, NET_PACKET_EXT, card, 2 + 321);
    WAIT_FOR(client_count("gameAnnouncement") == 1);
    KrunkerFrame ann;
    CHECK(client_get("gameAnnouncement", 0, &ann) && ann.argc == 1 && is_str(map_get(&ann.args[0], "message"), "Welcome to the test") &&
          map_get(&ann.args[0], "actions") && map_get(&ann.args[0], "actions")->len == 0, "gameAnnouncement {message, actions: []}");
    krunker_frame_free(&ann);
    free(card);

    // v10.0.3 entities (shared/include/ks_entities.h): an entity's spawn before our START is held (its body goes in the
    // game's scene, which is not up before it) and goes out after it as "e+"
    send_entity_ext(NET_EXT_ENTITY_SPAWN, "[7,1,0,{\"x\":4,\"y\":0,\"z\":4},\"\",\"sim\",50]");
    pump(50);
    CHECK(client_count("e+") == 0 && v10_bridge_untranslated("EXT 0x0100") == 0, "an entity spawn is held until our start");

    // SKINS, then the SPAWN of another player and of ours: the add record (ADD_PLAYERS "0") and our start
    uint8_t skins[16];
    w_i32(skins, 0, 2); w_i32(skins, 4, 7); w_i32(skins, 8, 8); w_i32(skins, 12, 9);
    native_send(&g_native, NET_PACKET_SKINS, skins, 16);
    uint8_t sp[150];
    spawn_buf(sp, 2, 0, 1, 3, 1, 90, 1, 2, 3, 0, 0, "other");
    native_send(&g_native, NET_PACKET_SPAWN, sp, 150);
    // another player's add waits for our start: the client's init (it fetches the map) runs before it, and a player in its
    // list before that breaks the init (the join's TypeErrors). It goes out after our START, below.
    pump(100);
    CHECK(client_count("0") == 0, "another player's add is held until our start");
    uint8_t sp_me[150];
    spawn_buf(sp_me, 1, 1, 1, 4, 0, 100, 1, 2, 3, 0, 0, "me");
    native_send(&g_native, NET_PACKET_SPAWN, sp_me, 150);
    WAIT_FOR(client_count("start") == 1);
    KrunkerFrame addm, st;
    int found_mine = 0;
    for (int k = 0; k < client_count("0") && !found_mine; k++) {
        KrunkerFrame f;
        if (client_get("0", k, &f) && f.argc == 2 && f.args[0].type == KRUNKER_ARRAY && vequal(&f.args[0].u.items[1], &KRUNKER_V_NUM(1))) {
            addm = f;
            found_mine = 1;
        } else {
            krunker_frame_free(&f);
        }
    }
    CHECK(found_mine && is_str(&addm.args[0].u.items[0], socket_id), "our add record's id is the io-init socket id");
    if (found_mine) krunker_frame_free(&addm);
    CHECK(client_get("start", 0, &st) && st.argc == 8 && is_str(&st.args[0], "05:00") && vequal(&st.args[7], &KRUNKER_V_NUM(4)) &&
          st.args[6].type == KRUNKER_NIL && vequal(&st.args[5], &KRUNKER_V_NUM(1)), "start is [\"05:00\", 0, 0, 0, 0, 1, null, 4]");
    krunker_frame_free(&st);
    // the held add goes out after our start: the record of uid 2 with its SKINS (field 12), ADD_PLAYERS takes 1
    WAIT_FOR(client_count("0") >= 2);
    KrunkerFrame addo;
    int found_other = 0;
    for (int k = 0; k < client_count("0") && !found_other; k++) {
        KrunkerFrame f;
        if (client_get("0", k, &f) && f.argc == 2 && f.args[0].type == KRUNKER_ARRAY && f.args[0].len == 53 && vequal(&f.args[0].u.items[1], &KRUNKER_V_NUM(2))) {
            addo = f;
            found_other = 1;
        } else {
            krunker_frame_free(&f);
        }
    }
    CHECK(found_other, "ADD_PLAYERS for the other player, after our start");
    if (found_other) {
        const KrunkerValue *rec = &addo.args[0];
        CHECK(rec->len == 53 && rec->u.items[12].type == KRUNKER_ARRAY && vequal(&rec->u.items[12].u.items[0], &KRUNKER_V_NUM(7)) &&
              vequal(&rec->u.items[12].u.items[1], &KRUNKER_V_NUM(8)), "the add record has the SKINS of uid 2 at field 12");
        CHECK(addo.args[1].type == KRUNKER_NUM && addo.args[1].u.num == 1, "ADD_PLAYERS takes 1");
        krunker_frame_free(&addo);
    }

    // a player whose worn copies carry data: SKINS V2, then NET_EXT_KN_SKIN_COPIES, SKIN_META and SKIN_STYLES (net.c
    // net_send_skins / net_send_spawn), then its SPAWN. The add record carries each slot as v10.0.7's owned copy {i, m}
    // (getPlayerAddData, deob-10.0.7.js:176753; read at :24322-24352): paint, wear, serial, name, style, seed and the
    // counter skin's m[stat] (V-CORE 01, 7937, counts kills, :173031)
    {
        uint8_t sk3[40];
        const int32_t sk3v[10] = {3, 7937, 8, 9, 0x112233, -1, -1, -1, -1, -1};
        for (int i = 0; i < 10; i++) w_i32(sk3, (size_t)i * 4, sk3v[i]);
        native_send(&g_native, NET_PACKET_SKINS, sk3, sizeof sk3);
        NetSkinCopiesPacketV2 cp;
        memset(&cp, 0, sizeof cp);
        cp.v1.uid = 3;
        cp.v1.base[0] = 120, cp.v1.base[1] = -1, cp.v1.base[2] = -1;
        cp.v1.seed[0] = 4242;
        cp.wear[0] = 0.05f, cp.wear[1] = -1.0f, cp.wear[2] = -1.0f;
        uint8_t cpb[2 + sizeof cp];
        w_u16(cpb, 0, NET_EXT_KN_SKIN_COPIES);
        memcpy(cpb + 2, &cp, sizeof cp);
        native_send(&g_native, NET_PACKET_EXT, cpb, sizeof cpb);
        NetSkinMetaPacket meta;
        memset(&meta, 0, sizeof meta);
        meta.uid = 3;
        meta.count = 2;
        meta.e[0].skin = 9, meta.e[0].wear = -1.0f, meta.e[0].serial = 3;
        snprintf(meta.e[0].name, sizeof meta.e[0].name, "Bob");
        meta.e[1].skin = 7794, meta.e[1].wear = 0.9f, meta.e[1].serial = 5;
        uint8_t mb[2 + sizeof meta];
        w_u16(mb, 0, NET_EXT_KN_SKIN_META);
        memcpy(mb + 2, &meta, sizeof meta);
        native_send(&g_native, NET_PACKET_EXT, mb, sizeof mb);
        NetSkinStylesPacketV2 sty;
        memset(&sty, 0, sizeof sty);
        sty.v1.uid = 3;
        sty.v1.count = 1;
        sty.v1.skin[0] = 7794, sty.v1.style[0] = 2;
        for (int i = 0; i < NET_SKIN_STYLES_MAX; i++) sty.wear[i] = -1.0f;
        sty.wear[0] = 0.9f;
        uint8_t sb[2 + sizeof sty];
        w_u16(sb, 0, NET_EXT_KN_SKIN_STYLES);
        memcpy(sb + 2, &sty, sizeof sty);
        native_send(&g_native, NET_PACKET_EXT, sb, sizeof sb);
        uint8_t sp3[150];
        spawn_buf(sp3, 3, 0, 1, 3, 1, 90, 4, 2, 3, 0, 0, "copies");
        w_i32(sp3, 86, 7794); /* the hat */
        const int adds_before = client_count("0");
        native_send(&g_native, NET_PACKET_SPAWN, sp3, sizeof sp3);
        WAIT_FOR(client_count("0") > adds_before);
        CHECK(v10_bridge_untranslated("EXT 0x8160") == 0 && v10_bridge_untranslated("EXT 0x81d1") == 0 &&
                  v10_bridge_untranslated("EXT 0x8190") == 0,
              "SKIN_COPIES, SKIN_META and SKIN_STYLES are consumed, the session goes on");
        KrunkerFrame a3;
        int found3 = 0;
        for (int k = adds_before; k < client_count("0") && !found3; k++) {
            if (client_get("0", k, &a3) && a3.argc == 2 && a3.args[0].type == KRUNKER_ARRAY && a3.args[0].len == 53 &&
                vequal(&a3.args[0].u.items[1], &KRUNKER_V_NUM(3)))
                found3 = 1;
            else
                krunker_frame_free(&a3);
        }
        CHECK(found3, "the add record of uid 3");
        if (found3) {
            const KrunkerValue *rec = &a3.args[0];
            const KrunkerValue *pair = &rec->u.items[12];
            const KrunkerValue *prim = pair->type == KRUNKER_ARRAY && pair->len == 2 ? &pair->u.items[0] : NULL;
            const KrunkerValue *pm = prim ? map_get(prim, "m") : NULL;
            CHECK(prim && vequal(map_get(prim, "i"), &KRUNKER_V_NUM(7937)) && pm && is_str(map_get(pm, "paint"), "#112233") &&
                      vequal(map_get(pm, "wear"), &KRUNKER_V_NUM(0.05)) && vequal(map_get(pm, "seed"), &KRUNKER_V_NUM(4242)) &&
                      vequal(map_get(pm, "kills"), &KRUNKER_V_NUM(120)) && pm->len == 4,
                  "the primary is {i: 7937, m: {paint, wear: 0.05, seed: 4242, kills: 120}}");
            CHECK(pair->len == 2 && vequal(&pair->u.items[1], &KRUNKER_V_NUM(8)), "the secondary with no copy data stays the index 8");
            const KrunkerValue *mel = &rec->u.items[19];
            const KrunkerValue *mm = map_get(mel, "m");
            CHECK(vequal(map_get(mel, "i"), &KRUNKER_V_NUM(9)) && mm && vequal(map_get(mm, "serial"), &KRUNKER_V_NUM(3)) &&
                      is_str(map_get(mm, "name"), "Bob") && mm->len == 2,
                  "the melee is {i: 9, m: {serial: 3, name: \"Bob\"}}");
            const KrunkerValue *hat = &rec->u.items[13];
            const KrunkerValue *hm = map_get(hat, "m");
            CHECK(vequal(map_get(hat, "i"), &KRUNKER_V_NUM(7794)) && hm && vequal(map_get(hm, "wear"), &KRUNKER_V_NUM(0.9)) &&
                      vequal(map_get(hm, "serial"), &KRUNKER_V_NUM(5)) && vequal(map_get(hm, "style"), &KRUNKER_V_NUM(2)) && hm->len == 3,
                  "the hat is {i: 7794, m: {wear: 0.9, serial: 5, style: 2}}");
            CHECK(vequal(&rec->u.items[14], &KRUNKER_V_NUM(-1)), "an empty cosmetic slot stays -1");
            krunker_frame_free(&a3);
        }
    }

    // the held entity spawn after our start, then a baseline, an attachment and a live object (deob-10.0.3.js:261720-261742)
    WAIT_FOR(client_count("e+") == 1);
    KrunkerFrame ent;
    CHECK(client_get("e+", 0, &ent) && ent.argc == 1 && ent.args[0].type == KRUNKER_ARRAY && ent.args[0].len == 7 &&
              vequal(&ent.args[0].u.items[0], &KRUNKER_V_NUM(7)) && vequal(map_get(&ent.args[0].u.items[3], "x"), &KRUNKER_V_NUM(4)),
          "e+ is [[7, 1, 0, {x, y, z}, \"\", sim, 50]]");
    krunker_frame_free(&ent);
    send_entity_ext(NET_EXT_ENTITY_STATE, "[7,12,{\"x\":5}]");
    send_entity_ext(NET_EXT_ENTITY_ATTACH, "[1,7,{\"o\":[0,1,0],\"lk\":1,\"ctl\":0,\"soft\":0,\"nd\":0}]");
    send_entity_ext(NET_EXT_KN_OFFICIAL_LIVE_OBJECT, "[0,{\"type\":\"asset\",\"aid\":\"46802\",\"x\":1,\"y\":2,\"z\":3,\"s\":1,\"ry\":0}]");
    WAIT_FOR(client_count("lo") == 1);
    CHECK(client_get("es", 0, &ent) && ent.argc == 1 && ent.args[0].len == 1 && ent.args[0].u.items[0].len == 3 &&
              vequal(&ent.args[0].u.items[0].u.items[1], &KRUNKER_V_NUM(12)), "es is [[[7, 12, {x}]]]");
    krunker_frame_free(&ent);
    CHECK(client_get("ea+", 0, &ent) && ent.argc == 3 && vequal(&ent.args[0], &KRUNKER_V_NUM(1)) && vequal(map_get(&ent.args[2], "lk"), &KRUNKER_V_NUM(1)),
          "ea+ is [1, 7, {o, lk, ctl, soft, nd}]");
    krunker_frame_free(&ent);
    CHECK(client_get("lo", 0, &ent) && ent.argc == 1 && ent.args[0].len == 1 && is_str(map_get(&ent.args[0].u.items[0].u.items[1], "type"), "asset"),
          "lo is [[[0, {type: asset, ...}]]]");
    krunker_frame_free(&ent);

    // the leaderboard (14, free for all) and its LEADER_STATS repeat (consumed)
    uint8_t board[257];
    memset(board, 0, sizeof board);
    board[0] = 1;
    w_i32(board, 1, 1); w_i32(board, 5, 12); w_i32(board, 9, 2); w_i32(board, 13, 3);
    native_send(&g_native, NET_PACKET_LEADERBOARD, board, 257);
    WAIT_FOR(client_count("7") == 1);
    KrunkerFrame rows;
    CHECK(client_get("7", 0, &rows) && rows.argc == 1 && rows.args[0].type == KRUNKER_ARRAY && rows.args[0].len == 4 &&
          vequal(&rows.args[0].u.items[1], &KRUNKER_V_NUM(12)), "the leaderboard rows [1, 12, 2, 3]");
    krunker_frame_free(&rows);
    uint8_t stats[322];
    memset(stats, 0, sizeof stats);
    stats[0] = 1; stats[1] = 3;
    w_i32(stats, 2, 1);
    w_i32(stats, 66, 12); w_i32(stats, 70, 2); w_i32(stats, 74, 3);
    native_send(&g_native, NET_PACKET_LEADER_STATS, stats, 322);
    pump(50);
    CHECK(v10_bridge_untranslated("LEADER_STATS") == 0, "the LEADER_STATS repeat is consumed");

    // the bot (AI_ADD 90) is consumed; the sync (91) with no entries too
    uint8_t bot3[101];
    memset(bot3, 0, sizeof bot3);
    w_i32(bot3, 0, 5);
    w_str(bot3, 8, "Bot");
    native_send(&g_native, NET_PACKET_AI_ADD, bot3, 101);
    pump(50);
    CHECK(client_count("aai") == 0 && v10_bridge_untranslated("AI_ADD") == 0, "the v3 bot add is consumed");
    const uint8_t ai_empty[2] = {1, 0};
    native_send(&g_native, NET_PACKET_AI_SYNC, ai_empty, 2);
    pump(50);
    CHECK(client_count("ai") == 0, "the v3 sync is consumed");

    // the joiner's mode sync (149): the scored teams as ts, no rounds, the lockout and the objective
    uint8_t msync[65];
    memset(msync, 0, sizeof msync);
    w_i32(msync, 4, 5); w_i32(msync, 8, 7);
    w_i32(msync, 57, -1);
    native_send(&g_native, NET_PACKET_MODE_SYNC_V7, msync, 65);
    WAIT_FOR(client_count("ts") >= 4);
    KrunkerFrame ts2, ts3;
    CHECK(client_get("ts", 2, &ts2) && client_get("ts", 3, &ts3) && vequal(&ts2.args[0], &KRUNKER_V_NUM(1)) && vequal(&ts2.args[1], &KRUNKER_V_NUM(5)) &&
          vequal(&ts3.args[0], &KRUNKER_V_NUM(2)) && vequal(&ts3.args[1], &KRUNKER_V_NUM(7)), "the mode sync's ts [1, 5] and [2, 7]");
    krunker_frame_free(&ts2);
    krunker_frame_free(&ts3);

    // a bot (162) reaches the client as aai [sid, index, name, x, y, z, dat] with no data: dat 0
    uint8_t bot7[237];
    memset(bot7, 0, sizeof bot7);
    w_i32(bot7, 0, 5); w_i32(bot7, 4, 0); w_str(bot7, 8, "Bot");
    bot7[60] = 0;
    native_send(&g_native, NET_PACKET_AI_ADD_V7, bot7, 237);
    WAIT_FOR(client_count("aai") == 1);
    KrunkerFrame aai;
    CHECK(client_get("aai", 0, &aai) && aai.argc == 1 && aai.args[0].type == KRUNKER_ARRAY && aai.args[0].len == 7 &&
          vequal(&aai.args[0].u.items[0], &KRUNKER_V_NUM(5)) && is_str(&aai.args[0].u.items[2], "Bot") &&
          vequal(&aai.args[0].u.items[6], &KRUNKER_V_NUM(0)), "aai [[5, 0, Bot, 0, 0, 0, 0]] (one record argument)");
    krunker_frame_free(&aai);

    // the domination zones (142): one uct list; the zone's map object id is its uid
    uint8_t dom[497];
    memset(dom, 0, sizeof dom);
    dom[0] = 1;
    w_i32((uint8_t *)dom, 1, 0);
    w_i32(dom, 5, 1);
    w_f32(dom, 9, 0);
    w_i32(dom, 13, 0);
    w_f32(dom, 24, 1);
    w_i32(dom, 28, 42);
    native_send(&g_native, NET_PACKET_DOM_UPDATE, dom, 497);
    WAIT_FOR(client_count("uct") == 1);
    KrunkerFrame uct;
    CHECK(client_get("uct", 0, &uct) && uct.argc == 1 && uct.args[0].type == KRUNKER_ARRAY && uct.args[0].len == 6 &&
          vequal(&uct.args[0].u.items[0], &KRUNKER_V_NUM(42)) && vequal(&uct.args[0].u.items[1], &KRUNKER_V_NUM(1)) &&
          uct.args[0].u.items[3].type == KRUNKER_NIL && uct.args[0].u.items[4].len == 0 && vequal(&uct.args[0].u.items[5], &KRUNKER_V_NUM(1)),
          "uct [[42, 1, 0, null, [], 1]]");
    krunker_frame_free(&uct);

    // the bot positions (161): one short chunk is one ai list with the bot in it
    uint8_t aisync[2 + 31];
    memset(aisync, 0, sizeof aisync);
    aisync[0] = 1; aisync[1] = 1;
    w_i32(aisync, 2, 5);
    w_f32(aisync, 6, 1); w_f32(aisync, 10, 2); w_f32(aisync, 14, 3);
    w_i32(aisync, 26, 88);
    native_send(&g_native, NET_PACKET_AI_SYNC_V7, aisync, sizeof aisync);
    WAIT_FOR(client_count("ai") == 1);
    KrunkerFrame ai;
    CHECK(client_get("ai", 0, &ai) && ai.argc == 1 && ai.args[0].type == KRUNKER_ARRAY && ai.args[0].len == 9 &&
          vequal(&ai.args[0].u.items[0], &KRUNKER_V_NUM(5)) && vequal(&ai.args[0].u.items[6], &KRUNKER_V_NUM(88)) &&
          vequal(&ai.args[0].u.items[7], &KRUNKER_V_BOOL(0)), "ai [[5, 1, 2, 3, 0, 0, 88, false, 0]]");
    krunker_frame_free(&ai);

    // a chat line for a v7 peer (245): ch (channel, name, text, kind, _, _, account, _), the text escaped
    uint8_t chat[330];
    memset(chat, 0, sizeof chat);
    chat[0] = 0; w_i32(chat, 1, 7); w_i32(chat, 5, 3); chat[9] = 0;
    w_str(chat, 10, "Ada");
    w_str(chat, 42, "hi <b>");
    native_send(&g_native, NET_PACKET_CHAT_V7, chat, 330);
    WAIT_FOR(client_count("ch") == 1);
    KrunkerFrame chf;
    CHECK(client_get("ch", 0, &chf) && chf.argc == 8 && vequal(&chf.args[0], &KRUNKER_V_NUM(0)) && is_str(&chf.args[1], "Ada") &&
          is_str(&chf.args[2], "hi &lt;b&gt;") && vequal(&chf.args[3], &KRUNKER_V_NUM(0)) && chf.args[4].type == KRUNKER_NIL &&
          chf.args[5].type == KRUNKER_NIL && vequal(&chf.args[6], &KRUNKER_V_NUM(7)) && chf.args[7].type == KRUNKER_NIL, "ch [0, Ada, escaped, 0, null, null, 7, null]");
    krunker_frame_free(&chf);

    // the per-tick states: ours is not sent back; another player's is a k with its 13-field record
    uint8_t st1[79], st9[79];
    memset(st1, 0, 79); w_i32(st1, 0, 1); w_f32(st1, 13, 9); w_f32(st1, 17, 2); w_f32(st1, 21, 3); w_f32(st1, 37, 0.5f); w_f32(st1, 41, 1);
    w_f32(st1, 57, 0.25f); st1[61] = 1; w_f32(st1, 53, 0.6f); w_i32(st1, 9, 2); w_f32(st1, 49, 1); st1[62] = 0; w_f32(st1, 75, 42.4f);
    memset(st9, 0, 79); w_i32(st9, 0, 9); w_f32(st9, 13, 1.256f); w_f32(st9, 17, 2); w_f32(st9, 21, 3); w_f32(st9, 37, 0.5f); w_f32(st9, 41, 1);
    w_f32(st9, 57, 0.25f); st9[61] = 1; w_f32(st9, 53, 0.6f); w_i32(st9, 9, 2); w_f32(st9, 49, 1); st9[62] = 0; w_f32(st9, 75, 42.4f);
    native_send(&g_native, NET_PACKET_STATE, st1, 79);
    native_send(&g_native, NET_PACKET_STATE, st9, 79);
    WAIT_FOR(client_count("k") >= 1);
    KrunkerFrame kf;
    CHECK(client_get("k", 0, &kf) && kf.argc == 3 && kf.args[0].type == KRUNKER_ARRAY && kf.args[0].len == 13, "k with one flat 13-field record");
    if (kf.argc == 3 && kf.args[0].len == 13) {
        const KrunkerValue want_rec[13] = {KRUNKER_V_NUM(9), KRUNKER_V_NUM(1.26), KRUNKER_V_NUM(2), KRUNKER_V_NUM(3), KRUNKER_V_NUM(57),
                                           KRUNKER_V_NUM(29), KRUNKER_V_NUM(0.25), KRUNKER_V_NUM(1), KRUNKER_V_NUM(1), KRUNKER_V_NUM(2),
                                           KRUNKER_V_NUM(1), KRUNKER_V_NUM(0), KRUNKER_V_NUM(42)};
        int same = 1;
        for (uint32_t i = 0; same && i < 13; i++) same = vequal(&kf.args[0].u.items[i], &want_rec[i]);
        CHECK(same, "the k record is the flat 13-field record");
        CHECK(vequal(&kf.args[1], &KRUNKER_V_NUM(10)), "k sendRate 10");
    }
    krunker_frame_free(&kf);
    // a marked sync with nobody else in it (NET_EXT_PLAYER_SYNC alone): an empty k, v10's hideAll trigger (updateState
    // sends the empty list, deob-10.0.3.js:222350)
    {
        // init's eventIndex (NET_EXT_INIT_EVENT) is consumed, no stop
        const uint8_t event[6] = {(uint8_t) (NET_EXT_INIT_EVENT & 0xff), (uint8_t) (NET_EXT_INIT_EVENT >> 8), 7, 0, 0, 0};
        native_send(&g_native, NET_PACKET_EXT, event, sizeof event);
        const uint8_t marker[2] = {(uint8_t) (NET_EXT_PLAYER_SYNC & 0xff), (uint8_t) (NET_EXT_PLAYER_SYNC >> 8)};
        native_send(&g_native, NET_PACKET_EXT, marker, 2);
        WAIT_FOR(client_count("k") >= 2);
        KrunkerFrame ke;
        CHECK(client_get("k", 1, &ke) && ke.argc == 3 && ke.args[0].type == KRUNKER_ARRAY && ke.args[0].len == 0, "a marked sync of nobody: k []");
        CHECK(!v10_bridge_untranslated("EXT 0x0903"), "INIT_EVENT consumed, no stop");
        krunker_frame_free(&ke);
    }

    // NET 9 (the v3 chat, game and server lines): a server line (kind 2) and a player line (kind 0), channel -1 (all)
    uint8_t c9[325];
    memset(c9, 0, sizeof c9);
    c9[4] = 2;
    w_str(c9, 37, "Round 2 starts");
    native_send(&g_native, NET_PACKET_CHAT, c9, 325);
    WAIT_FOR(client_count("ch") == 2);
    KrunkerFrame ch9;
    CHECK(client_get("ch", 1, &ch9) && ch9.argc == 8 && vequal(&ch9.args[0], &KRUNKER_V_NUM(-1)) && ch9.args[1].type == KRUNKER_NIL &&
          is_str(&ch9.args[2], "Round 2 starts") && vequal(&ch9.args[3], &KRUNKER_V_NUM(2)) && ch9.args[6].type == KRUNKER_NIL,
          "NET 9 server line: ch [-1, null, text, 2, null, null, null, null]");
    krunker_frame_free(&ch9);
    memset(c9, 0, sizeof c9);
    w_i32(c9, 0, 3);
    c9[4] = 0;
    w_str(c9, 5, "Ada");
    w_str(c9, 37, "hi <b>");
    native_send(&g_native, NET_PACKET_CHAT, c9, 325);
    WAIT_FOR(client_count("ch") == 3);
    KrunkerFrame ch9p;
    CHECK(client_get("ch", 2, &ch9p) && ch9p.argc == 8 && vequal(&ch9p.args[0], &KRUNKER_V_NUM(-1)) && is_str(&ch9p.args[1], "Ada") &&
          is_str(&ch9p.args[2], "hi &lt;b&gt;") && ch9p.args[6].type == KRUNKER_NIL, "NET 9 player line: ch [-1, Ada, escaped, 0, ..., null]");
    krunker_frame_free(&ch9p);

    // MATCH_VOTE_STATE (181): the cards' votes as mv [vo, mts]; ours under our socket id (io-init)
    uint8_t mvb[170];
    memset(mvb, 0, sizeof mvb);
    mvb[0] = 1; mvb[1] = 0;
    w_i32(mvb, 2, 0); w_i32(mvb, 6, 5); w_u16(mvb, 10, 1);
    native_send(&g_native, NET_PACKET_MATCH_VOTE_STATE, mvb, 170);
    WAIT_FOR(client_count("mv") == 1);
    KrunkerFrame mvf;
    const int got_mv = client_get("mv", 0, &mvf);
    const KrunkerValue *mine = got_mv ? map_get(&mvf.args[0], socket_id) : NULL;
    CHECK(got_mv && mvf.argc == 2 && mine && mine->type == KRUNKER_ARRAY && mine->len == 2 && is_str(&mine->u.items[0], "0,5") &&
          vequal(&mine->u.items[1], &KRUNKER_V_NUM(1)) && mvf.args[1].type == KRUNKER_ARRAY && mvf.args[1].len == 1,
          "mv [{socket id: [\"0,5\", 1]}, [\"0,5\"]] (ours under the socket id, weight 1)");
    krunker_frame_free(&mvf);

    // EXT 0x8001 (KN's account rights): no v10 message, consumed with no stop
    const uint8_t rights[6] = {0x01, 0x80, 0, 0, 0, 0};
    native_send(&g_native, NET_PACKET_EXT, rights, 6);
    pump(50);
    CHECK(v10_bridge_untranslated("EXT 0x8001") == 0 && client_count("mv") == 1, "account rights are consumed");

    // PLAYER_INFO (34): KN's account record after SPAWN, no v10 message: consumed with no stop
    uint8_t pinfo[21] = {0};
    native_send(&g_native, NET_PACKET_PLAYER_INFO, pinfo, 21);
    pump(50);
    CHECK(v10_bridge_untranslated("native 34") == 0, "player info is consumed");

    // END_MEDALS (243, 169 bytes): the player's medals for its END, kept for it; no v10 message of its own, no stop
    uint8_t medals[169] = {0};
    native_send(&g_native, NET_PACKET_END_MEDALS, medals, 169);
    pump(50);
    CHECK(v10_bridge_untranslated("native 243") == 0, "end medals are kept, no stop");

    // PICKUP (128): one pickup's state is the pickup half of "inat" (the v10 client's updatePickup): uid, weapon,
    // true, active, pos when moved; an empty pickup (weapon -1) has a null weapon and a null position
    uint8_t pk[26];
    memset(pk, 0, sizeof pk);
    w_i32(pk, 0, 7); w_i32(pk, 4, 3); pk[8] = 1; pk[9] = 1;
    w_f32(pk, 10, 1.5f); w_f32(pk, 14, 2); w_f32(pk, 18, -3); w_i32(pk, 22, 12);
    native_send(&g_native, NET_PACKET_PICKUP, pk, 26);
    WAIT_FOR(client_count("inat") == 1);
    KrunkerFrame inat1;
    CHECK(client_get("inat", 0, &inat1) && inat1.argc == 8 && vequal(&inat1.args[0], &KRUNKER_V_NUM(-1)) && inat1.args[1].type == KRUNKER_NIL &&
          inat1.args[2].type == KRUNKER_NIL && vequal(&inat1.args[3], &KRUNKER_V_NUM(7)) && vequal(&inat1.args[4], &KRUNKER_V_NUM(3)) &&
          vequal(&inat1.args[5], &KRUNKER_V_BOOL(1)) && vequal(&inat1.args[6], &KRUNKER_V_BOOL(1)) && inat1.args[7].type == KRUNKER_ARRAY &&
          inat1.args[7].len == 3 && vequal(&inat1.args[7].u.items[0], &KRUNKER_V_NUM(1.5)) && vequal(&inat1.args[7].u.items[2], &KRUNKER_V_NUM(-3)),
          "inat [-1, null, null, 7, 3, true, true, [1.5, 2, -3]]");
    krunker_frame_free(&inat1);
    pk[4] = 0xff; pk[5] = 0xff; pk[6] = 0xff; pk[7] = 0xff; /* weapon -1 */
    pk[8] = 0; pk[9] = 0;
    native_send(&g_native, NET_PACKET_PICKUP, pk, 26);
    WAIT_FOR(client_count("inat") == 2);
    KrunkerFrame inat2;
    CHECK(client_get("inat", 1, &inat2) && inat2.argc == 8 && inat2.args[4].type == KRUNKER_NIL && vequal(&inat2.args[6], &KRUNKER_V_BOOL(0)) &&
          inat2.args[7].type == KRUNKER_NIL, "an empty pickup: null weapon (173166), inactive, null position (mapPickup)");
    krunker_frame_free(&inat2);

    // RECON (110): the owner's state after an input goes to the v10 client as one "l" (the 26-slot array)
    {
        uint8_t rc[89];
        memset(rc, 0, sizeof rc);
        w_i32(rc, 0, 4);
        w_f32(rc, 4, 7);
        native_send(&g_native, NET_PACKET_RECON, rc, 89);
        WAIT_FOR(client_count("l") == 1);
        KrunkerFrame lf;
        CHECK(client_get("l", 0, &lf) && lf.argc == 1 && lf.args[0].type == KRUNKER_ARRAY && lf.args[0].len == 26 &&
              vequal(&lf.args[0].u.items[0], &KRUNKER_V_NUM(4)) &&
              vequal(&lf.args[0].u.items[1], &KRUNKER_V_NUM(0x40)), "l carries inputSN at slot 0 and PING_RESULT (64) at slot 1");
        CHECK(v10_bridge_untranslated("RECON") == 0, "RECON is translated");
        krunker_frame_free(&lf);

        // browser WebSocket ping ("pi" -> "po" -> "pir") measures RTT >= 1 and is not overwritten by loopback PING_RESULT=0
        pump(15);
        client_send("po", NULL, 0);
        WAIT_FOR(client_count("pir") == 1);
        KrunkerFrame pirf;
        CHECK(client_get("pir", 0, &pirf) && pirf.argc == 1 && pirf.args[0].type == KRUNKER_NUM && pirf.args[0].u.num >= 1.0,
              "pi -> po -> pir returns RTT >= 1");
        const double measured_rtt = pirf.args[0].u.num;
        krunker_frame_free(&pirf);
        const uint8_t pir0[4] = {0, 0, 0, 0};
        native_send(&g_native, NET_PACKET_PING_RESULT, pir0, 4);
        w_i32(rc, 0, 4);
        native_send(&g_native, NET_PACKET_RECON, rc, 89);
        WAIT_FOR(client_count("l") == 2);
        CHECK(client_get("l", 1, &lf) && lf.argc == 1 && lf.args[0].type == KRUNKER_ARRAY && lf.args[0].len == 26 &&
              vequal(&lf.args[0].u.items[1], &KRUNKER_V_NUM(measured_rtt)),
              "l slot 1 keeps browser WS RTT after loopback PING_RESULT=0");
        krunker_frame_free(&lf);
        // v10.0.3: the movement scheme's sendVals of the same ack (NET_EXT_PLAYER_MOVE_VALS) and the controlled entity before
        // the RECON: "l" carries them after the 26 slots (deob-10.0.3.js:222397-222405), SRM's tmpVel as one {x, y, z}
        uint8_t mv[2 + sizeof(NetPlayerMoveValsPacket)];
        NetPlayerMoveValsPacket vals = {.ack_seq = 5, .scheme = MOVEMENT_SCHEME_SRM, .count = 8, .vals = {1, 2, 0, 30, 0, 0.5f, 0.25f, -1}};
        mv[0] = (uint8_t) (NET_EXT_PLAYER_MOVE_VALS & 0xff);
        mv[1] = (uint8_t) (NET_EXT_PLAYER_MOVE_VALS >> 8);
        memcpy(mv + 2, &vals, sizeof(vals));
        native_send(&g_native, NET_PACKET_EXT, mv, sizeof(mv));
        send_entity_ext(NET_EXT_ENTITY_CONTROLLED, "[7,40,{\"x\":6}]");
        w_i32(rc, 0, 5);
        native_send(&g_native, NET_PACKET_RECON, rc, 89);
        WAIT_FOR(client_count("l") == 3);
        CHECK(client_get("l", 2, &lf) && lf.args[0].type == KRUNKER_ARRAY && lf.args[0].len == 33 && vequal(&lf.args[0].u.items[26], &KRUNKER_V_NUM(1)) &&
                  vequal(&lf.args[0].u.items[29], &KRUNKER_V_NUM(30)) && vequal(map_get(&lf.args[0].u.items[31], "z"), &KRUNKER_V_NUM(-1)) &&
                  lf.args[0].u.items[32].type == KRUNKER_ARRAY && vequal(&lf.args[0].u.items[32].u.items[1], &KRUNKER_V_NUM(40)),
              "l: SRM's six sendVals at 26.. (tmpVel {x, y, z}), then the controlled entity (%u slots)", lf.args[0].len);
        krunker_frame_free(&lf);
        CHECK(v10_bridge_untranslated("EXT 0x0210") == 0, "NET_EXT_PLAYER_MOVE_VALS is consumed");
    }

    // SHOT (21): player 9 fires one ray: the tracer "9" for the observer, its origin is 9's state (1.26, 2, 3, height 9.2);
    // the session stays up (no stop), so the chat below still goes through
    {
        uint8_t ray[31];
        memset(ray, 0, sizeof ray);
        w_i32(ray, 0, 9);
        w_f32(ray, 8, 4); w_f32(ray, 12, 5); w_f32(ray, 16, 6);
        ray[29] = 1;
        native_send(&g_native, NET_PACKET_SHOT, ray, 31);
        WAIT_FOR(client_count("9") == 1);
        KrunkerFrame tr;
        CHECK(client_get("9", 0, &tr) && tr.argc == 1 && tr.args[0].type == KRUNKER_ARRAY && tr.args[0].len == 13 &&
              vequal(&tr.args[0].u.items[0], &KRUNKER_V_NUM(9)) && vequal(&tr.args[0].u.items[7], &KRUNKER_V_NUM(1.3)) &&
              vequal(&tr.args[0].u.items[9], &KRUNKER_V_NUM(9.2)) && tr.args[0].u.items[4].type == KRUNKER_NIL,
              "tracer 9: sid 9, the hit 4, 5, 6, the origin 1.3, 2, 9.2, 3");
        krunker_frame_free(&tr);
        CHECK(v10_bridge_untranslated("SHOT") == 0, "a shot does not stop the observer's session");
    }

    // our own SPAWN while we wait to join (not active): the add for us, then v10's death for us, KILL_PLAYER "3",
    // which starts the respawn countdown on the client
    {
        uint8_t sp_wait[150];
        const int adds_before_dead = client_count("0");
        spawn_buf(sp_wait, 1, 1, 0, 4, 0, 100, 1, 2, 3, 0, 0, "me");
        native_send(&g_native, NET_PACKET_SPAWN, sp_wait, 150);
        WAIT_FOR(client_count("3") == 1);
        KrunkerFrame dc;
        CHECK(client_get("3", 0, &dc) && dc.argc == 6 && vequal(&dc.args[0], &KRUNKER_V_NUM(1)) && dc.args[4].type == KRUNKER_NIL,
              "3 [1, 0, 0, [], nil, false]: the death for the countdown");
        krunker_frame_free(&dc);
        /* then "frs" (ENTER_GAME): the client calls enterGame(true), which sends "en" (checked at ENTER_GAME -> ENT below) */
        WAIT_FOR(client_count("frs") == 1);
        KrunkerFrame frs;
        CHECK(client_get("frs", 0, &frs) && frs.argc == 1 && frs.args[0].type == KRUNKER_BOOL && frs.args[0].u.boolean == 1,
              "frs [true] right after the countdown");
        krunker_frame_free(&frs);
        // our dead SPAWN adds no player: the client's init (which fetches the map) must not see one before it has run
        // player before it has run, or init breaks (the join's TypeErrors)
        CHECK(client_count("0") == adds_before_dead, "our dead SPAWN adds no player (the add is for players in play)");
        CHECK(v10_bridge_untranslated("SPAWN") == 0, "a waiting joiner's spawn does not stop the observer's session");
    }

    // LEAVE (20): player 9 disconnects: the observer's "2" [9]; the session stays up (the next state still comes through)
    {
        uint8_t lv[4];
        w_i32(lv, 0, 9);
        native_send(&g_native, NET_PACKET_LEAVE, lv, 4);
        WAIT_FOR(client_count("2") == 1);
        KrunkerFrame gone;
        CHECK(client_get("2", 0, &gone) && gone.argc == 1 && vequal(&gone.args[0], &KRUNKER_V_NUM(9)), "2 [9]: the player left");
        krunker_frame_free(&gone);
        CHECK(v10_bridge_untranslated("LEAVE") == 0, "a leave does not stop the observer's session");
        uint8_t st11[79];
        memset(st11, 0, sizeof st11);
        w_i32(st11, 0, 11);
        w_f32(st11, 13, 2.5f); w_f32(st11, 17, 2); w_f32(st11, 21, 3);
        w_f32(st11, 41, 1); w_f32(st11, 57, 0.25f); st11[61] = 1; w_f32(st11, 53, 0.6f); w_i32(st11, 9, 2); w_f32(st11, 49, 1);
        native_send(&g_native, NET_PACKET_STATE, st11, 79);
        WAIT_FOR(client_count("k") >= 2);
    }

    // the round's end (free-for-all): END (16) then MODE_END (51), which the client reads as one "end" with the table (endData.ed)
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;   /* a victory */
        endp[9] = 1;   /* one board row: uid 1 (our spawn's name "me") */
        w_i32(endp, 10, 1); w_i32(endp, 14, 9); w_i32(endp, 18, 2); w_i32(endp, 22, 3);
        w_i32(endp, 266, 4);
        native_send(&g_native, NET_PACKET_END, endp, sizeof endp);
        NetModeEndPacket mend;
        memset(&mend, 0, sizeof mend);
        mend.mode_id = 0; /* Free for All */
        mend.winner_team = -1;
        native_send(&g_native, NET_PACKET_MODE_END, (const uint8_t *)&mend, sizeof mend);
        WAIT_FOR(client_count("end") == 1);
        KrunkerFrame ef;
        CHECK(client_get("end", 0, &ef) && ef.argc == 7 && ef.args[2].type == KRUNKER_MAP, "one end [0, true, endData, ...] after END and MODE_END");
        const KrunkerValue *ed = ef.argc == 7 ? map_get(&ef.args[2], "ed") : NULL;
        /* flat, stride endStats.length (deob-10.0.7.js:195246-195264, read at :226741-226790) */
        CHECK(ed && ed->type == KRUNKER_ARRAY && ed->len == 6 && vequal(&ed->u.items[0], &KRUNKER_V_NUM(1)) &&
                  ed->u.items[1].type == KRUNKER_ARRAY && ed->u.items[1].len == 2 && is_str(&ed->u.items[1].u.items[0], "me") &&
                  vequal(&ed->u.items[2], &KRUNKER_V_NUM(9)) && vequal(&ed->u.items[3], &KRUNKER_V_NUM(2)) &&
                  vequal(&ed->u.items[4], &KRUNKER_V_NUM(3)) && is_str(&ed->u.items[5], "<span style='color:#F8C55C'>+4</span> KR"),
              "endData.ed: flat uid, [name, name], score, kills, deaths, formatted reward, with our name from the spawn");
        if (ef.argc) krunker_frame_free(&ef);
        CHECK(v10_bridge_untranslated("END") == 0 && v10_bridge_untranslated("MODE_END") == 0, "END and MODE_END are translated, the session goes on");
    }

    // a team mode's end (Hardpoint): END, NET_EXT_KN_END_STATS, then MODE_END. The EXT sits between the held END and its
    // MODE_END, so the bridge must keep holding the END. endData.tms lists every team key giveTeamScore made, with its flag
    // (deob-10.0.7.js:193971-193985), and END arg 3 is the winning team in a team mode (:195273).
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        endp[9] = 1;
        w_i32(endp, 10, 1); w_i32(endp, 14, 9); w_i32(endp, 18, 2); w_i32(endp, 22, 3);
        w_i32(endp, 266, 4);
        native_send(&g_native, NET_PACKET_END, endp, sizeof endp);
        NetEndStatsPacket es;
        memset(&es, 0, sizeof es);
        es.team_scores[1] = 0;   /* team 1 scored, then lost its points: the key stays */
        es.team_scores[2] = 150;
        es.team_score_keys = (1u << 1) | (1u << 2);
        es.count = 1;
        es.entries[0] = (NetEndStatsEntry){1, 777};
        uint8_t ext[2 + sizeof es];
        w_u16(ext, 0, NET_EXT_KN_END_STATS);
        memcpy(ext + 2, &es, sizeof es);
        native_send(&g_native, NET_PACKET_EXT, ext, sizeof ext);
        NetModeEndPacket mend;
        memset(&mend, 0, sizeof mend);
        mend.mode_id = 2; /* Hardpoint */
        mend.winner_team = 2;
        mend.count = 1;
        mend.entries[0].uid = 1;
        mend.entries[0].stats[NET_MODE_STAT_OBJECTIVE] = 31;
        native_send(&g_native, NET_PACKET_MODE_END, (const uint8_t *)&mend, sizeof mend);
        WAIT_FOR(client_count("end") == 2);
        KrunkerFrame ef;
        CHECK(client_get("end", 1, &ef) && ef.argc == 7 && ef.args[2].type == KRUNKER_MAP, "a team end: one end after END, END_STATS and MODE_END");
        if (ef.argc == 7) {
            CHECK(vequal(&ef.args[3], &KRUNKER_V_NUM(2)), "a team end: arg 3 is the winning team (deob-10.0.7.js:195273)");
            const KrunkerValue *ed = map_get(&ef.args[2], "ed");
            /* Hardpoint's endStats: sid, name, score, kills, deaths, obj, dmg, reward (:104771) */
            CHECK(ed && ed->type == KRUNKER_ARRAY && ed->len == 8 && vequal(&ed->u.items[5], &KRUNKER_V_NUM(31)) &&
                      vequal(&ed->u.items[6], &KRUNKER_V_NUM(777)),
                  "a team end: endData.ed has Hardpoint's 8 columns, obj from MODE_END and dmg from END_STATS");
            const KrunkerValue *tms = map_get(&ef.args[2], "tms");
            CHECK(tms && tms->type == KRUNKER_ARRAY && tms->len == 2 && tms->u.items[0].type == KRUNKER_ARRAY &&
                      tms->u.items[0].len == 3 && vequal(&tms->u.items[0].u.items[0], &KRUNKER_V_NUM(1)) &&
                      vequal(&tms->u.items[0].u.items[1], &KRUNKER_V_NUM(0)) && tms->u.items[0].u.items[2].type == KRUNKER_NIL &&
                      tms->u.items[1].type == KRUNKER_ARRAY && tms->u.items[1].len == 3 &&
                      vequal(&tms->u.items[1].u.items[0], &KRUNKER_V_NUM(2)) && vequal(&tms->u.items[1].u.items[1], &KRUNKER_V_NUM(150)),
                  "a team end: endData.tms is [[1, 0, null], [2, 150, null]] from the team keys");
        }
        if (ef.argc) krunker_frame_free(&ef);
        CHECK(v10_bridge_untranslated("END") == 0 && v10_bridge_untranslated("MODE_END") == 0 && v10_bridge_untranslated("EXT 0x81e0") == 0,
              "a team end is translated, the session goes on");
    }

    // a 40-player end (a hosted lobby's maxPS): the END's board has the first 16 rows, NET_EXT_KN_END_ROW one packet per row
    // after them, between END_STATS and MODE_END. endData.ed has all 40 (deob-10.0.7.js:195244-195264, no cap), and END arg 4
    // is endIndex, null for a clock end (:195089).
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        endp[9] = 16;
        for (int i = 0; i < 16; i++) {
            w_i32(endp, 10 + 16 * i, i == 0 ? 1 : 300 + i);
            w_i32(endp, 14 + 16 * i, 1000 - i);
        }
        native_send(&g_native, NET_PACKET_END, endp, sizeof endp);
        NetEndStatsPacket es;
        memset(&es, 0, sizeof es);
        uint8_t ext[2 + sizeof es];
        w_u16(ext, 0, NET_EXT_KN_END_STATS);
        memcpy(ext + 2, &es, sizeof es);
        native_send(&g_native, NET_PACKET_EXT, ext, sizeof ext);
        for (int i = 0; i < 24; i++) {
            NetEndRowPacket row;
            memset(&row, 0, sizeof row);
            row.index = 16 + i;
            row.uid = 400 + i;
            row.score = 500 - i;
            row.reward = i == 23 ? 3 : 0;
            uint8_t rext[2 + sizeof row];
            w_u16(rext, 0, NET_EXT_KN_END_ROW);
            memcpy(rext + 2, &row, sizeof row);
            native_send(&g_native, NET_PACKET_EXT, rext, sizeof rext);
        }
        NetModeEndPacket mend;
        memset(&mend, 0, sizeof mend);
        mend.mode_id = 0;
        mend.winner_team = -1;
        mend.count = 16;
        for (int i = 0; i < 16; i++) mend.entries[i].uid = i == 0 ? 1 : 300 + i;
        native_send(&g_native, NET_PACKET_MODE_END, (const uint8_t *)&mend, sizeof mend);
        WAIT_FOR(client_count("end") == 3);
        KrunkerFrame ef;
        CHECK(client_get("end", 2, &ef) && ef.argc == 7 && ef.args[2].type == KRUNKER_MAP, "a 40-player end: one end after 24 END_ROWs");
        if (ef.argc == 7) {
            const KrunkerValue *ed = map_get(&ef.args[2], "ed");
            CHECK(ed && ed->type == KRUNKER_ARRAY && ed->len == 40 * 6 && vequal(&ed->u.items[16 * 6], &KRUNKER_V_NUM(400)) &&
                      vequal(&ed->u.items[39 * 6], &KRUNKER_V_NUM(423)) && vequal(&ed->u.items[39 * 6 + 2], &KRUNKER_V_NUM(477)) &&
                      is_str(&ed->u.items[39 * 6 + 5], "<span style='color:#F8C55C'>+3</span> KR"),
                  "a 40-player end: endData.ed has 40 rows, 16..39 from NET_EXT_KN_END_ROW (%u cells)", ed ? ed->len : 0);
            CHECK(ef.args[4].type == KRUNKER_NIL, "END arg 4, endIndex: null for a clock end (deob-10.0.7.js:195089)");
        }
        if (ef.argc) krunker_frame_free(&ef);
        CHECK(v10_bridge_untranslated("EXT 0x81e1") == 0 && v10_bridge_untranslated("MODE_END") == 0, "the END_ROWs are translated, the session goes on");
    }

    // ENTER_GAME -> ENT: the client's "en" array becomes the KN join packet (the bytes of encodeEnter)
    KrunkerValue en_items[T_EN_LEN];
    for (int i = 0; i < T_EN_LEN; i++) en_items[i] = KRUNKER_V_NUM(-1);
    en_items[0] = KRUNKER_V_NUM(4);
    en_items[5] = KRUNKER_V_NUM(-1);
    en_items[1] = KRUNKER_V_NUM(-1);
    KrunkerValue skins_pair[2] = {KRUNKER_V_NUM(-1), KRUNKER_V_NUM(-1)};
    KrunkerValue charms_pair[2] = {KRUNKER_V_NUM(-1), KRUNKER_V_NUM(-1)};
    en_items[2] = KRUNKER_V_ARRAY(skins_pair, 2);
    en_items[9] = KRUNKER_V_NUM(-1);
    en_items[11] = KRUNKER_V_NUM(1);
    en_items[12] = KRUNKER_V_NUM(-1);
    en_items[6] = KRUNKER_V_NUM(0);
    en_items[7] = KRUNKER_V_NUM(0);
    en_items[19] = KRUNKER_V_NUM(0);
    en_items[29] = KRUNKER_V_ARRAY(charms_pair, 2);
    KrunkerValue join_args[10] = {
        KRUNKER_V_ARRAY(en_items, T_EN_LEN), KRUNKER_V_NUM(16), KRUNKER_V_NUM(18), KRUNKER_V_BOOL(0), KRUNKER_V_BOOL(0),
        KRUNKER_V_BOOL(0), KRUNKER_V_BOOL(0), KRUNKER_V_BOOL(0), KRUNKER_V_STR(""), KRUNKER_V_BOOL(0),
    };
    // the next round: the round change is the game state ENDED (gsc 5), then the next map's MAP_INFO (its MAP_REQUEST), the
    // config, the networking, INIT for that map (the same v10 "init" again: the client runs its init for the new round),
    // RANKED after it (net_send_init), and the map's MAP_DATA. Our respawn then starts the round (START again).
    {
        const uint8_t gsc_end[3] = {0x01, 0x09, 0x05};
        native_send(&g_native, NET_PACKET_EXT, gsc_end, 3);
        WAIT_FOR(client_count("gsc") == 2);
        KrunkerFrame ge;
        CHECK(client_get("gsc", 1, &ge) && ge.argc == 1 && vequal(&ge.args[0], &KRUNKER_V_NUM(5)), "gsc [5]: the round ended");
        krunker_frame_free(&ge);

        const char map2_text[] = "{\"name\":\"Second Map\",\"objects\":[]}";
        const size_t map2_len = strlen(map2_text);
        const uint32_t map2_hash = 0xbeef01;
        uint8_t *mi2 = mk(44);
        w_i32(mi2, 0, 4);
        w_i32(mi2, 4, (int32_t)map2_hash);
        w_i32(mi2, 8, (int32_t)map2_len);
        w_str(mi2, 12, "Second Map");
        native_send(&g_native, NET_PACKET_MAP_INFO, mi2, 44);
        WAIT_FOR(native_count(NET_PACKET_MAP_REQUEST) == 2);
        NFrame *req2 = native_nth(NET_PACKET_MAP_REQUEST, 1);
        CHECK(req2 && req2->len == 4 && rd_i32_test(req2->payload, 0) == (int32_t)map2_hash, "MAP_REQUEST for the next round's map hash");

        native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk1, 8 + cut);
        native_send(&g_native, NET_PACKET_GAME_CONFIG, chunk2, 8 + config_len - cut);
        native_send(&g_native, NET_PACKET_NETWORK_DATA, network, 10);
        uint8_t init2[18];
        memcpy(init2, init, sizeof init2);
        w_i32(init2, 3, 4); /* the next map's index */
        native_send(&g_native, NET_PACKET_INIT, init2, sizeof init2);
        native_send(&g_native, NET_PACKET_EXT, ranked_off, 3);
        uint8_t *mc2n = mk(10 + map2_len);
        w_i32(mc2n, 0, (int32_t)map2_hash); w_i32(mc2n, 4, 0); w_u16(mc2n, 8, (uint16_t)map2_len); memcpy(mc2n + 10, map2_text, map2_len);
        native_send(&g_native, NET_PACKET_MAP_DATA, mc2n, 10 + map2_len);
        free(mc2n);
        WAIT_FOR(client_count("init") == 2);
        KrunkerFrame ini2;
        CHECK(client_get("init", 1, &ini2) && ini2.argc == 20, "the next round's init has 20 arguments");
        if (ini2.argc == 20) {
            const KrunkerValue *a = ini2.args;
            CHECK(vequal(&a[0], &KRUNKER_V_NUM(4)), "the next round's init arg 0 is its map index");
            CHECK(a[9].type == KRUNKER_MAP && is_str(map_get(&a[9], "data"), map2_text), "the next round's init arg 9: its map JSON");
        }
        krunker_frame_free(&ini2);
        CHECK(v10_bridge_untranslated("MAP_INFO") == 0, "the round change is translated, no stop at MAP_INFO");

        // our respawn in the next round: the START again (the bridge held the others' adds for it)
        uint8_t sp_next[150];
        spawn_buf(sp_next, 1, 1, 1, 4, 0, 100, 1, 2, 3, 0, 0, "me");
        native_send(&g_native, NET_PACKET_SPAWN, sp_next, 150);
        WAIT_FOR(client_count("start") == 2);
        KrunkerFrame st2;
        CHECK(client_get("start", 1, &st2) && st2.argc == 8, "start again in the next round");
        krunker_frame_free(&st2);

        // the enter while we are alive (the next round's spawn is active): the client's enterGame sets loading and waits for a
        // START, which the native server does not send again for a living player, so the bridge answers the ENT with our spawn's
        // add and START (the official server answers every ENT with the spawn and START)
        const int starts_before_ent = client_count("start");
        const int adds_before_ent = client_count("0");
        // the primary skin slot is an owned copy, v10.0.7's "<copyId>#<index>" (deob-10.0.7.js:215052, :24381-24383)
        skins_pair[0] = KRUNKER_V_STR("321#11");
        client_send("en", join_args, 10);
        WAIT_FOR(native_count(NET_PACKET_ENT) == 1);
        NFrame *ent = native_nth(NET_PACKET_ENT, 0);
        CHECK(ent != NULL && ent->len == V10_ENT_SIZE && (int32_t)(ent->payload[0] | ent->payload[1] << 8 | ent->payload[2] << 16 | ent->payload[3] << 24) == 4,
              "ENT: 101 bytes, class 4");
        CHECK(ent != NULL && rd_i32_test(ent->payload, 42) == 11, "ENT: the copy slot's index (11) as the primary skin");
        const NFrame *copies = ent != NULL && ent > g_native.frames ? ent - 1 : NULL;
        CHECK(copies && copies->type == NET_PACKET_EXT && copies->conn == ent->conn && copies->len == V10_SKIN_COPY_IDS_SIZE &&
                  copies->payload[0] == 0xC0 && copies->payload[1] == 0x81 &&
                  rd_i32_test(copies->payload, 2 + 4 * SKIN_COPY_SLOT_PRIMARY) == 11 &&
                  rd_i32_test(copies->payload, 2 + 64 + 4 * SKIN_COPY_SLOT_PRIMARY) == 321 &&
                  rd_i32_test(copies->payload, 2 + 64 + 4 * SKIN_COPY_SLOT_SECONDARY) == 0,
              "right before the ENT: NET_EXT_KN_SKIN_COPY_IDS with copy 321 of 11 in the primary slot");
        skins_pair[0] = KRUNKER_V_NUM(-1);
        WAIT_FOR(client_count("start") == starts_before_ent + 1);
        CHECK(client_count("start") == starts_before_ent + 1, "an ENT while alive: START again for our spawn");
        CHECK(client_count("0") == adds_before_ent + 1, "an ENT while alive: our add again (the round's init may have cleared it)");
    }

    // two sessions in one game: a second player joins through its own bridge session (its own WebSocket, its own TCP connection
    // to the native server: conn 1). The native server tells the first session about the second player on conn 0, as it sends
    // another player's SPAWN, STATE, SHOT and LEAVE to every client of the game. Then the second player leaves.
    {
        const int32_t uid2 = 12;
        char url2[128];
        snprintf(url2, sizeof url2, "ws://127.0.0.1:%d/ws?gameId=test", bport);
        g_client2 = kn_ws_connect(g_loop, url2, &CLIENT2_CB, &copts, NULL);
        CHECK(g_client2 != NULL, "the second client starts connecting");
        WAIT_FOR(g_client2_open);
        WAIT_FOR(client2_count("io-init") == 1);
        KrunkerFrame io2;
        char socket2[13] = "";
        CHECK(client2_get("io-init", 0, &io2) && io2.argc == 1 && io2.args[0].type == KRUNKER_STR && io2.args[0].len == 12,
              "the second session's io-init carries a 12-char socket id");
        if (io2.argc) memcpy(socket2, io2.args[0].u.str, io2.args[0].len);
        krunker_frame_free(&io2);
        CHECK(strlen(socket2) == 12 && strcmp(socket2, socket_id) != 0, "the second session has a socket id of its own");

        // its own TCP connection, opened with its own forwarded-address frame
        WAIT_FOR(native_count_conn(1, NET_PACKET_FORWARDED) == 1);
        CHECK(g_native.cfd >= 0 && g_native.cfd2 >= 0 && g_native.accepted == 2, "two native connections, one per session");

        // LOAD -> HELLO, the map, the config and the networking, then the INIT: the second session's own join
        client2_send("load", NULL, 0);
        WAIT_FOR(native_count_conn(1, NET_PACKET_HELLO) == 1);
        native_send_conn(&g_native, 1, NET_PACKET_MAP_INFO, map_info, 44);
        WAIT_FOR(native_count_conn(1, NET_PACKET_MAP_REQUEST) == 1);
        native_send_conn(&g_native, 1, NET_PACKET_GAME_CONFIG, chunk1, 8 + cut);
        native_send_conn(&g_native, 1, NET_PACKET_GAME_CONFIG, chunk2, 8 + config_len - cut);
        native_send_conn(&g_native, 1, NET_PACKET_NETWORK_DATA, network, 10);
        native_send_conn(&g_native, 1, NET_PACKET_EXT, ranked_off, 3);
        native_send_conn(&g_native, 1, NET_PACKET_MAP_DATA, mc1, 10 + half);
        native_send_conn(&g_native, 1, NET_PACKET_MAP_DATA, mc2, 10 + rest);
        native_send_conn(&g_native, 1, NET_PACKET_INIT, init, sizeof init);
        WAIT_FOR(client2_count("init") == 1);
        CHECK(client2_count("init") == 1, "the second session gets its own init");

        // a bot (162) reaches the joiner before its own SPAWN, as the native server sends the bots on connect (AI.sync): its aai
        // (the client's AI.cSpawn, which builds the bot in the game's scene) waits for our START, as another player's add does.
        // Before START the client's scene is not up for it: the aai threw "reading 'add'" for each bot (13 per join in the
        // playable check), and the bots of a join sent before its enter arrived in that window.
        uint8_t bot_join[237];
        memset(bot_join, 0, sizeof bot_join);
        w_i32(bot_join, 0, 6); w_i32(bot_join, 4, 0); w_str(bot_join, 8, "Bot");
        native_send_conn(&g_native, 1, NET_PACKET_AI_ADD_V7, bot_join, 237);
        pump(100);
        CHECK(client2_count("aai") == 0, "a bot's add before the joiner's START waits for it (no aai before START)");

        // its own SPAWN (active, it is the player): its add record carries its socket id and uid, and its START
        uint8_t sp2_self[150];
        spawn_buf(sp2_self, uid2, 1, 1, 4, 0, 100, 1, 2, 3, 0, 0, "peer");
        native_send_conn(&g_native, 1, NET_PACKET_SPAWN, sp2_self, 150);
        WAIT_FOR(client2_count("start") == 1);
        WAIT_FOR(client2_count("aai") == 1);
        CHECK(store_first_index(g_blobs2, g_nblobs2, "start") >= 0 &&
              store_first_index(g_blobs2, g_nblobs2, "start") < store_first_index(g_blobs2, g_nblobs2, "aai"),
              "the held bot's aai goes out after our START");
        int own2 = 0;
        for (int k = 0; k < client2_count("0") && !own2; k++) {
            KrunkerFrame f;
            if (client2_get("0", k, &f) && f.argc == 2 && f.args[0].type == KRUNKER_ARRAY && f.args[0].len == 53 &&
                is_str(&f.args[0].u.items[0], socket2) && vequal(&f.args[0].u.items[1], &KRUNKER_V_NUM(uid2)))
                own2 = 1;
            krunker_frame_free(&f);
        }
        CHECK(own2, "the second session's own add: its socket id and uid 12");

        // the second player's add reaches the first session: the native server's SPAWN of another player (not ours) on conn 0.
        // Its sid is its uid as a string ("12"), as the add record of any other player carries it.
        uint8_t sp2[150];
        spawn_buf(sp2, uid2, 0, 1, 4, 0, 100, 10, 20, 3, 0, 0, "peer");
        native_send(&g_native, NET_PACKET_SPAWN, sp2, 150);
        WAIT_FOR(has_add(uid2));
        CHECK(has_add(uid2), "the second player's add reaches the first session (ADD_PLAYERS \"0\", uid 12)");
        CHECK(v10_bridge_untranslated("SPAWN") == 0, "the second player's add does not stop the first session");

        // the second player's positions reach the first session as "k" records keyed by its uid (two states, moved)
        uint8_t stp[79];
        memset(stp, 0, sizeof stp);
        w_i32(stp, 0, uid2); w_f32(stp, 13, 10); w_f32(stp, 17, 2); w_f32(stp, 21, 20); w_f32(stp, 41, 1); w_f32(stp, 57, 0.25f);
        stp[61] = 1; w_f32(stp, 53, 0.6f); w_i32(stp, 9, 2); w_f32(stp, 49, 1); stp[62] = 0; w_f32(stp, 75, 42.4f);
        native_send(&g_native, NET_PACKET_STATE, stp, 79);
        WAIT_FOR(has_position(uid2, 10));
        CHECK(has_position(uid2, 10), "the first session gets the second player's position (k, uid 12, x 10)");
        w_f32(stp, 13, 11.5f);
        native_send(&g_native, NET_PACKET_STATE, stp, 79);
        WAIT_FOR(has_position(uid2, 11.5));
        CHECK(has_position(uid2, 11.5), "the second player's moved position (k, x 11.5) reaches the first session");

        // the second player shoots: the first session gets the tracer "9" with the shooter's uid, from its state (origin x 11.5)
        uint8_t ray2[31];
        memset(ray2, 0, sizeof ray2);
        w_i32(ray2, 0, uid2);
        w_f32(ray2, 8, 4); w_f32(ray2, 12, 5); w_f32(ray2, 16, 6);
        ray2[29] = 1;
        native_send(&g_native, NET_PACKET_SHOT, ray2, 31);
        WAIT_FOR(has_tracer(uid2, 11.5));
        CHECK(has_tracer(uid2, 11.5), "the second player's shot reaches the first session as tracer 9 with shooter 12");

        // the second player leaves: its WebSocket closes, the bridge closes its TCP connection (conn 1) and the first session
        // is untouched; the native server's LEAVE for uid 12 (conn 0) reaches the first session as "2" [12]
        if (g_client2) kn_ws_close(g_client2, 1000, "second player left");
        WAIT_FOR(g_client2_closed);
        WAIT_FOR(g_native.closed2);
        CHECK(g_native.closed2 && !g_native.closed1, "the bridge closed the second session's connection and only that one");
        uint8_t lv2[4];
        w_i32(lv2, 0, uid2);
        native_send(&g_native, NET_PACKET_LEAVE, lv2, 4);
        WAIT_FOR(has_leave(uid2));
        CHECK(has_leave(uid2), "the second player's leave reaches the first session as \"2\" [12]");
        CHECK(g_client && g_client_open && !g_client_closed, "the first session stays up after the second player left");
        CHECK(v10_bridge_untranslated("LEAVE") == 0, "a leave does not stop the first session");
        // the first session still translates the game's states after the leave
        const int k_before = client_count("k");
        uint8_t st11[79];
        memset(st11, 0, sizeof st11);
        w_i32(st11, 0, 11);
        w_f32(st11, 13, 3); w_f32(st11, 17, 2); w_f32(st11, 21, 3); w_f32(st11, 41, 1); w_f32(st11, 57, 0.25f); st11[61] = 1;
        w_f32(st11, 53, 0.6f); w_i32(st11, 9, 2); w_f32(st11, 49, 1); st11[62] = 0; w_f32(st11, 75, 42.4f);
        native_send(&g_native, NET_PACKET_STATE, st11, 79);
        WAIT_FOR(client_count("k") > k_before);
        CHECK(client_count("k") > k_before, "the first session keeps translating the game's states after the second left");
    }

    // HEALTH (12): after the init, updates self (sid=null, with source) and another player (sid=uid, noHitMarker=true) without stopping
    {
        const int h_before = client_count("h");
        NetHealthPacket h_self = {.uid = 1, .health = 65.0f, .has_source = 1, .source_x = 12.5f, .source_z = -3.0f};
        native_send(&g_native, NET_PACKET_HEALTH, (const uint8_t *)&h_self, sizeof h_self);
        NetHealthPacket h_other = {.uid = 2, .health = 40.0f, .has_source = 0, .source_x = 0.0f, .source_z = 0.0f};
        native_send(&g_native, NET_PACKET_HEALTH, (const uint8_t *)&h_other, sizeof h_other);
        WAIT_FOR(client_count("h") == h_before + 2);
        KrunkerFrame hf0, hf1;
        CHECK(client_get("h", h_before, &hf0) && hf0.argc == 6 &&
              vequal(&hf0.args[0], &KRUNKER_V_NUM(65)) && hf0.args[1].type == KRUNKER_NIL &&
              vequal(&hf0.args[2], &KRUNKER_V_NUM(12.5)) && vequal(&hf0.args[3], &KRUNKER_V_NUM(-3)) &&
              vequal(&hf0.args[4], &KRUNKER_V_BOOL(0)) && vequal(&hf0.args[5], &KRUNKER_V_BOOL(0)),
              "HEALTH self -> h [65, nil, 12.5, -3, false, false]");
        CHECK(client_get("h", h_before + 1, &hf1) && hf1.argc == 6 &&
              vequal(&hf1.args[0], &KRUNKER_V_NUM(40)) && vequal(&hf1.args[1], &KRUNKER_V_NUM(2)) &&
              hf1.args[2].type == KRUNKER_NIL && hf1.args[3].type == KRUNKER_NIL &&
              vequal(&hf1.args[4], &KRUNKER_V_BOOL(1)) && vequal(&hf1.args[5], &KRUNKER_V_BOOL(0)),
              "HEALTH other -> h [40, 2, nil, nil, true, false]");
        krunker_frame_free(&hf0);
        krunker_frame_free(&hf1);
        CHECK(v10_bridge_untranslated("HEALTH") == 0, "HEALTH does not stop the bridge");
    }

    // KILL (10): after the init, normal kill (with flags) and suicide (killer_uid = -1 -> 0) without stopping
    {
        const int k_before = client_count("3");
        NetKillPacket k_hit = {
            .victim_uid = 2,
            .killer_uid = 1,
            .weapon_index = 4,
            .headshot = 1,
            .wallbang = 0,
            .fists = NET_KILL_FISTS | NET_KILL_HIDE_FEED | (1u << NET_KILL_STREAK_SHIFT),
            .victim_deaths = 3,
            .killer_kills = 5,
            .killer_class = 2,
            .score = 100,
            .respawn_delay = 2.0f,
        };
        native_send(&g_native, NET_PACKET_KILL, (const uint8_t *)&k_hit, sizeof k_hit);
        NetKillPacket k_self = {
            .victim_uid = 1,
            .killer_uid = -1,
            .weapon_index = -1,
            .headshot = 0,
            .wallbang = 0,
            .fists = 0,
            .victim_deaths = 1,
        };
        native_send(&g_native, NET_PACKET_KILL, (const uint8_t *)&k_self, sizeof k_self);
        WAIT_FOR(client_count("3") == k_before + 2);
        KrunkerFrame kf0, kf1;
        CHECK(client_get("3", k_before, &kf0) && kf0.argc == 6 &&
              vequal(&kf0.args[0], &KRUNKER_V_NUM(2)) && vequal(&kf0.args[1], &KRUNKER_V_NUM(3)) &&
              vequal(&kf0.args[2], &KRUNKER_V_NUM(1)) && kf0.args[3].type == KRUNKER_ARRAY && kf0.args[3].len == 0 &&
              kf0.args[4].type == KRUNKER_MAP &&
              vequal(map_get(&kf0.args[4], "wId"), &KRUNKER_V_NUM(4)) &&
              vequal(map_get(&kf0.args[4], "fs"), &KRUNKER_V_BOOL(1)) &&
              vequal(map_get(&kf0.args[4], "hs"), &KRUNKER_V_BOOL(1)) &&
              vequal(map_get(&kf0.args[4], "wb"), &KRUNKER_V_BOOL(0)) &&
              vequal(map_get(&kf0.args[4], "pj"), &KRUNKER_V_BOOL(0)) &&
              vequal(map_get(&kf0.args[4], "stk"), &KRUNKER_V_NUM(0)) &&
              vequal(&kf0.args[5], &KRUNKER_V_BOOL(1)),
              "KILL normal -> 3 [2, 3, 1, [], {wId:4, fs:true, hs:true, wb:false, pj:false, stk:0}, true]");
        CHECK(client_get("3", k_before + 1, &kf1) && kf1.argc == 6 &&
              vequal(&kf1.args[0], &KRUNKER_V_NUM(1)) && vequal(&kf1.args[1], &KRUNKER_V_NUM(1)) &&
              vequal(&kf1.args[2], &KRUNKER_V_NUM(0)) &&
              kf1.args[4].type == KRUNKER_MAP &&
              map_get(&kf1.args[4], "wId") && map_get(&kf1.args[4], "wId")->type == KRUNKER_NIL &&
              map_get(&kf1.args[4], "stk") && map_get(&kf1.args[4], "stk")->type == KRUNKER_NIL &&
              vequal(&kf1.args[5], &KRUNKER_V_BOOL(0)),
              "KILL suicide -> 3 [1, 1, 0, [], {wId:nil, ..., stk:nil}, false]");
        krunker_frame_free(&kf0);
        krunker_frame_free(&kf1);
        CHECK(v10_bridge_untranslated("KILL") == 0, "KILL does not stop the bridge");
    }

    // PROJECTILE (22): weapon projectile, thrown knife (stored 0), and bomb (stored 2) without stopping
    {
        const int pr_before = client_count("pr");
        NetProjectilePacket pr_wep = {
            .id = 7, .owner_uid = 2, .weapon_index = 10,
            .position = {1.0f, 2.0f, 3.0f}, .velocity = {0.0f, 0.0f, -0.5f},
            .gravity = 0.0f, .range = 1000.0f, .ai_kind = 0, .bomb = 0,
        };
        NetProjectilePacket pr_knife = {
            .id = 8, .owner_uid = 1, .weapon_index = 12,
            .position = {4.0f, 5.0f, 6.0f}, .velocity = {0.0f, 0.0f, 0.38f},
            .gravity = 0.0002f, .range = 1500.0f, .ai_kind = 0, .bomb = 0,
        };
        NetProjectilePacket pr_bomb = {
            .id = 9, .owner_uid = -1, .weapon_index = -1,
            .position = {7.0f, 80.0f, 9.0f}, .velocity = {0.0f, -0.4f, 0.0f},
            .gravity = 0.0f, .range = 1500.0f, .ai_kind = 0, .bomb = 1,
        };
        native_send(&g_native, NET_PACKET_PROJECTILE, (const uint8_t *)&pr_wep, sizeof pr_wep);
        native_send(&g_native, NET_PACKET_PROJECTILE, (const uint8_t *)&pr_knife, sizeof pr_knife);
        native_send(&g_native, NET_PACKET_PROJECTILE, (const uint8_t *)&pr_bomb, sizeof pr_bomb);
        WAIT_FOR(client_count("pr") == pr_before + 3);
        KrunkerFrame pf0, pf1, pf2;
        CHECK(client_get("pr", pr_before, &pf0) && pf0.argc == 10 &&
              vequal(&pf0.args[0], &KRUNKER_V_NUM(1)) && vequal(&pf0.args[1], &KRUNKER_V_NUM(2)) &&
              vequal(&pf0.args[2], &KRUNKER_V_NUM(3)) &&
              vequal(&pf0.args[5], &KRUNKER_V_NUM(10)) && vequal(&pf0.args[6], &KRUNKER_V_NUM(7)) &&
              vequal(&pf0.args[7], &KRUNKER_V_BOOL(0)) && pf0.args[8].type == KRUNKER_NIL &&
              vequal(&pf0.args[9], &KRUNKER_V_NUM(2)),
              "PROJECTILE weapon -> pr [1, 2, 3, yaw, pitch, 10, 7, false, nil, 2]");
        CHECK(client_get("pr", pr_before + 1, &pf1) && pf1.argc == 10 &&
              vequal(&pf1.args[5], &KRUNKER_V_NUM(0)) && vequal(&pf1.args[6], &KRUNKER_V_NUM(8)) &&
              vequal(&pf1.args[7], &KRUNKER_V_BOOL(1)) && vequal(&pf1.args[9], &KRUNKER_V_NUM(1)),
              "PROJECTILE knife -> pr stored 0, sid 8, isStored true, owner 1");
        CHECK(client_get("pr", pr_before + 2, &pf2) && pf2.argc == 10 &&
              vequal(&pf2.args[5], &KRUNKER_V_NUM(2)) && vequal(&pf2.args[6], &KRUNKER_V_NUM(9)) &&
              vequal(&pf2.args[7], &KRUNKER_V_BOOL(1)) && pf2.args[9].type == KRUNKER_NIL,
              "PROJECTILE bomb -> pr stored 2, sid 9, isStored true, owner nil");
        krunker_frame_free(&pf0);
        krunker_frame_free(&pf1);
        krunker_frame_free(&pf2);
        CHECK(v10_bridge_untranslated("PROJECTILE") == 0, "PROJECTILE does not stop the bridge");
    }

    // PROJECTILE_END (23): server projectile and own predicted projectile (id <= NET_PROJECTILE_END_OWN) without stopping
    {
        const int pre_before = client_count("pre");
        NetProjectileEndPacket pe_srv = {.id = 7, .position = {10.0f, 11.0f, 12.0f}, .impact = 1};
        NetProjectileEndPacket pe_own = {.id = NET_PROJECTILE_END_OWN - 5, .position = {1.0f, 2.0f, 3.0f}, .impact = 0};
        native_send(&g_native, NET_PACKET_PROJECTILE_END, (const uint8_t *)&pe_srv, sizeof pe_srv);
        native_send(&g_native, NET_PACKET_PROJECTILE_END, (const uint8_t *)&pe_own, sizeof pe_own);
        WAIT_FOR(client_count("pre") == pre_before + 2);
        KrunkerFrame ef0, ef1;
        CHECK(client_get("pre", pre_before, &ef0) && ef0.argc == 6 &&
              vequal(&ef0.args[0], &KRUNKER_V_NUM(7)) && vequal(&ef0.args[1], &KRUNKER_V_BOOL(0)) &&
              vequal(&ef0.args[2], &KRUNKER_V_NUM(10)) && vequal(&ef0.args[3], &KRUNKER_V_NUM(11)) &&
              vequal(&ef0.args[4], &KRUNKER_V_NUM(12)) && vequal(&ef0.args[5], &KRUNKER_V_BOOL(1)),
              "PROJECTILE_END server -> pre [7, false, 10, 11, 12, true]");
        CHECK(client_get("pre", pre_before + 1, &ef1) && ef1.argc == 6 &&
              vequal(&ef1.args[0], &KRUNKER_V_NUM(5)) && vequal(&ef1.args[1], &KRUNKER_V_BOOL(1)) &&
              vequal(&ef1.args[2], &KRUNKER_V_NUM(1)) && vequal(&ef1.args[3], &KRUNKER_V_NUM(2)) &&
              vequal(&ef1.args[4], &KRUNKER_V_NUM(3)) && vequal(&ef1.args[5], &KRUNKER_V_BOOL(0)),
              "PROJECTILE_END own -> pre [5, true, 1, 2, 3, false]");
        krunker_frame_free(&ef0);
        krunker_frame_free(&ef1);
        CHECK(v10_bridge_untranslated("PROJECTILE_END") == 0, "PROJECTILE_END does not stop the bridge");
    }

    // Full native packet sweep: verify every newly translated packet emits the expected v10 frame with zero stops
    {
        // GAME_MESSAGE (41) -> "gmsg" [text]
        const int gmsg_before = client_count("gmsg");
        NetGameMessagePacket gm = {0};
        snprintf(gm.text, sizeof gm.text, "Waiting for players");
        native_send(&g_native, NET_PACKET_GAME_MESSAGE, (const uint8_t *)&gm, sizeof gm);
        WAIT_FOR(client_count("gmsg") == gmsg_before + 1);
        KrunkerFrame gf;
        CHECK(client_get("gmsg", gmsg_before, &gf) && gf.argc == 1 &&
              gf.args[0].type == KRUNKER_STR && !strcmp(gf.args[0].u.str, "Waiting for players"),
              "GAME_MESSAGE -> gmsg [\"Waiting for players\"]");
        krunker_frame_free(&gf);
        CHECK(v10_bridge_untranslated("GAME_MESSAGE") == 0, "GAME_MESSAGE does not stop the bridge");

        // SCRIPT_MSG (200) -> "sd" [id, data] (ks_serialize body: id_len=4, "ping", tag=3 true)
        const int sd_before = client_count("sd");
        const uint8_t sm_pkt[] = {
            0x01, 0x00, /* msg_seq = 1 */
            0x00,       /* chunk = 0 */
            0x01,       /* chunk_count = 1 */
            0x04, 'p', 'i', 'n', 'g', /* id_len=4, id="ping" */
            0x03,       /* ks_serialize bool true */
        };
        native_send(&g_native, NET_PACKET_SCRIPT_MSG, sm_pkt, sizeof sm_pkt);
        WAIT_FOR(client_count("sd") == sd_before + 1);
        KrunkerFrame sf;
        CHECK(client_get("sd", sd_before, &sf) && sf.argc == 2 &&
              sf.args[0].type == KRUNKER_STR && !strcmp(sf.args[0].u.str, "ping") &&
              vequal(&sf.args[1], &KRUNKER_V_BOOL(1)),
              "SCRIPT_MSG -> sd [\"ping\", true]");
        krunker_frame_free(&sf);
        CHECK(v10_bridge_untranslated("SCRIPT_MSG") == 0, "SCRIPT_MSG does not stop the bridge");

        // HIT (11) -> "4"
        const int hit_before = client_count("4");
        NetHitPacket hit = {.target_uid = 3, .damage = 42, .crit = 1, .kill = 0, .ai = 0};
        native_send(&g_native, NET_PACKET_HIT, (const uint8_t *)&hit, sizeof hit);
        WAIT_FOR(client_count("4") == hit_before + 1);
        KrunkerFrame hf;
        CHECK(client_get("4", hit_before, &hf) && hf.argc == 5 &&
              vequal(&hf.args[0], &KRUNKER_V_NUM(3)) && vequal(&hf.args[1], &KRUNKER_V_NUM(42)) &&
              vequal(&hf.args[2], &KRUNKER_V_BOOL(1)),
              "HIT -> 4 [3, 42, true, false, false]");
        krunker_frame_free(&hf);
        CHECK(v10_bridge_untranslated("HIT") == 0, "HIT does not stop the bridge");

        // SCORE (13) -> "5"
        const int sc_before = client_count("5");
        NetScorePacket sc = {.delta = 100, .score = 500};
        native_send(&g_native, NET_PACKET_SCORE, (const uint8_t *)&sc, sizeof sc);
        WAIT_FOR(client_count("5") == sc_before + 1);
        CHECK(v10_bridge_untranslated("SCORE") == 0, "SCORE does not stop the bridge");

        // EXPLOSION (24) -> "ex"
        const int ex_before = client_count("ex");
        NetExplosionPacket ex = {.position = {1.0f, 2.0f, 3.0f}, .radius = 15.0f};
        native_send(&g_native, NET_PACKET_EXPLOSION, (const uint8_t *)&ex, sizeof ex);
        WAIT_FOR(client_count("ex") == ex_before + 1);
        CHECK(v10_bridge_untranslated("EXPLOSION") == 0, "EXPLOSION does not stop the bridge");

        // TEAM (42) -> "tm"
        const int tm_before = client_count("tm");
        NetTeamPacket tm = {.uid = 2, .team = 1, .health = 100.0f, .max_health = 100};
        native_send(&g_native, NET_PACKET_TEAM, (const uint8_t *)&tm, sizeof tm);
        WAIT_FOR(client_count("tm") == tm_before + 1);
        CHECK(v10_bridge_untranslated("TEAM") == 0, "TEAM does not stop the bridge");

        // TEAM_SCORE (43) -> "ts"
        const int ts_before = client_count("ts");
        NetTeamScorePacket ts = {.team = 1, .score = 7};
        native_send(&g_native, NET_PACKET_TEAM_SCORE, (const uint8_t *)&ts, sizeof ts);
        WAIT_FOR(client_count("ts") == ts_before + 1);
        CHECK(v10_bridge_untranslated("TEAM_SCORE") == 0, "TEAM_SCORE does not stop the bridge");

        // LIVES (46) -> "lv"
        const int lv_before = client_count("lv");
        NetLivesPacket lv = {.lives = 3};
        native_send(&g_native, NET_PACKET_LIVES, (const uint8_t *)&lv, sizeof lv);
        WAIT_FOR(client_count("lv") == lv_before + 1);
        CHECK(v10_bridge_untranslated("LIVES") == 0, "LIVES does not stop the bridge");

        // LOCK (49) -> "lock" / "lm" / "ulm"
        const int lock_before = client_count("lock");
        const int lm_before = client_count("lm");
        const int ulm_before = client_count("ulm");
        NetLockPacket lk0 = {.kind = NET_LOCK_PLAYER, .locked = 1};
        NetLockPacket lk1 = {.kind = NET_LOCK_MOVE, .locked = 1};
        NetLockPacket lk2 = {.kind = NET_LOCK_MOVE, .locked = 0};
        native_send(&g_native, NET_PACKET_LOCK, (const uint8_t *)&lk0, sizeof lk0);
        native_send(&g_native, NET_PACKET_LOCK, (const uint8_t *)&lk1, sizeof lk1);
        native_send(&g_native, NET_PACKET_LOCK, (const uint8_t *)&lk2, sizeof lk2);
        WAIT_FOR(client_count("lock") == lock_before + 1 && client_count("lm") == lm_before + 1 && client_count("ulm") == ulm_before + 1);
        CHECK(v10_bridge_untranslated("LOCK") == 0, "LOCK does not stop the bridge");

        // REFILL (53) -> "rfl" & ASSIST (55) -> "10"
        const int rfl_before = client_count("rfl");
        const int asst_before = client_count("10");
        native_send(&g_native, NET_PACKET_REFILL, NULL, 0);
        native_send(&g_native, NET_PACKET_ASSIST, NULL, 0);
        WAIT_FOR(client_count("rfl") == rfl_before + 1 && client_count("10") == asst_before + 1);
        CHECK(v10_bridge_untranslated("REFILL") == 0 && v10_bridge_untranslated("ASSIST") == 0,
              "REFILL and ASSIST do not stop the bridge");

        // KILL_STREAK (56) -> "kst"
        const int kst_before = client_count("kst");
        NetKillStreakPacket kst = {.uid = 2, .streak = 5};
        native_send(&g_native, NET_PACKET_KILL_STREAK, (const uint8_t *)&kst, sizeof kst);
        WAIT_FOR(client_count("kst") == kst_before + 1);
        CHECK(v10_bridge_untranslated("KILL_STREAK") == 0, "KILL_STREAK does not stop the bridge");

        // CHECKPOINT (101) -> "chp"
        const int chp_before = client_count("chp");
        native_send(&g_native, NET_PACKET_CHECKPOINT, NULL, 0);
        WAIT_FOR(client_count("chp") == chp_before + 1);
        CHECK(v10_bridge_untranslated("CHECKPOINT") == 0, "CHECKPOINT does not stop the bridge");

        // TEXT_POPUP (146) -> "tx"
        const int tx_before = client_count("tx");
        NetTextPopupPacket tx = {0};
        snprintf(tx.title, sizeof tx.title, "Overtime");
        snprintf(tx.text, sizeof tx.text, "+60 Seconds");
        native_send(&g_native, NET_PACKET_TEXT_POPUP, (const uint8_t *)&tx, sizeof tx);
        WAIT_FOR(client_count("tx") == tx_before + 1);
        CHECK(v10_bridge_untranslated("TEXT_POPUP") == 0, "TEXT_POPUP does not stop the bridge");

        // SCRIPT_LOG (201) -> "ksL"
        const int ksl_before = client_count("ksL");
        const uint8_t ksl[] = {0x00, 'h', 'i'};
        native_send(&g_native, NET_PACKET_SCRIPT_LOG, ksl, sizeof ksl);
        WAIT_FOR(client_count("ksL") == ksl_before + 1);
        CHECK(v10_bridge_untranslated("SCRIPT_LOG") == 0, "SCRIPT_LOG does not stop the bridge");

        // LOADOUT (48) for self (uid 1): "inat" [uid, weapons, loadoutIndex, nil, nil, false, false] + "uamo" [ammos, nil]
        {
            const int inat_before = client_count("inat");
            const int uamo_before = client_count("uamo");
            NetLoadoutPacket lp = {0};
            lp.uid = 1;
            lp.count = 3;
            lp.weapons[0] = 2; lp.weapons[1] = 11; lp.weapons[2] = 12;
            lp.ammo[0] = 17; lp.ammo[1] = 8; lp.ammo[2] = 0;
            lp.loadout_index = 0;
            native_send(&g_native, NET_PACKET_LOADOUT, (const uint8_t *)&lp, sizeof lp);
            WAIT_FOR(client_count("inat") == inat_before + 1 && client_count("uamo") == uamo_before + 1);
            KrunkerFrame inat = {0}, uamo = {0};
            CHECK(client_get("inat", inat_before, &inat) && inat.argc == 7 &&
                  vequal(&inat.args[0], &KRUNKER_V_NUM(1)) &&
                  inat.args[1].type == KRUNKER_ARRAY && inat.args[1].len == 3 &&
                  vequal(&inat.args[1].u.items[0], &KRUNKER_V_NUM(2)) &&
                  vequal(&inat.args[1].u.items[1], &KRUNKER_V_NUM(11)) &&
                  vequal(&inat.args[1].u.items[2], &KRUNKER_V_NUM(12)) &&
                  vequal(&inat.args[2], &KRUNKER_V_NUM(0)) &&
                  inat.args[3].type == KRUNKER_NIL && inat.args[4].type == KRUNKER_NIL &&
                  vequal(&inat.args[5], &KRUNKER_V_BOOL(0)) && vequal(&inat.args[6], &KRUNKER_V_BOOL(0)),
                  "LOADOUT emits inat [uid, weapons, loadoutIndex, nil, nil, false, false]");
            CHECK(client_get("uamo", uamo_before, &uamo) && uamo.argc == 2 &&
                  uamo.args[0].type == KRUNKER_ARRAY && uamo.args[0].len == 3 &&
                  vequal(&uamo.args[0].u.items[0], &KRUNKER_V_NUM(17)) &&
                  vequal(&uamo.args[0].u.items[1], &KRUNKER_V_NUM(8)) &&
                  vequal(&uamo.args[0].u.items[2], &KRUNKER_V_NUM(0)) &&
                  uamo.args[1].type == KRUNKER_NIL,
                  "LOADOUT for self emits uamo [ammos, nil]");
            CHECK(v10_bridge_untranslated("LOADOUT") == 0, "LOADOUT does not stop the bridge");
        }
        // LOADOUT (48) for another player (uid 7): "inat" only, no "uamo"
        {
            const int inat_before = client_count("inat");
            const int uamo_before = client_count("uamo");
            NetLoadoutPacket lp = {0};
            lp.uid = 7;
            lp.count = 1;
            lp.weapons[0] = 4;
            lp.ammo[0] = 30;
            native_send(&g_native, NET_PACKET_LOADOUT, (const uint8_t *)&lp, sizeof lp);
            WAIT_FOR(client_count("inat") == inat_before + 1);
            CHECK(client_count("uamo") == uamo_before, "LOADOUT for other player does not emit uamo");
        }
        // RESERVE_AMMO (154): "uamo" [cached self_ammo, reserve]
        {
            const int uamo_before = client_count("uamo");
            NetReserveAmmoPacket ra = {0};
            ra.count = 2;
            ra.weapons[0] = 2; ra.weapons[1] = 11;
            ra.ammo[0] = 90; ra.ammo[1] = 32;
            native_send(&g_native, NET_PACKET_RESERVE_AMMO, (const uint8_t *)&ra, sizeof ra);
            WAIT_FOR(client_count("uamo") == uamo_before + 1);
            KrunkerFrame uamo = {0};
            CHECK(client_get("uamo", uamo_before, &uamo) && uamo.argc == 2 &&
                  uamo.args[0].type == KRUNKER_ARRAY && uamo.args[0].len == 3 &&
                  vequal(&uamo.args[0].u.items[0], &KRUNKER_V_NUM(17)) &&
                  uamo.args[1].type == KRUNKER_ARRAY && uamo.args[1].len == 2 &&
                  vequal(&uamo.args[1].u.items[0], &KRUNKER_V_NUM(90)) &&
                  vequal(&uamo.args[1].u.items[1], &KRUNKER_V_NUM(32)),
                  "RESERVE_AMMO emits uamo [cur_ammo, reserve]");
            CHECK(v10_bridge_untranslated("RESERVE_AMMO") == 0, "RESERVE_AMMO does not stop the bridge");
        }
        // EXT 0x8030 OFFICIAL_AMMO: "uamo" [ammos, reserves] with -1 mapped to nil
        {
            const int uamo_before = client_count("uamo");
            NetOfficialAmmoPacket oa = {0};
            oa.count = 3;
            oa.reserve_count = 2;
            oa.ammo[0] = 25; oa.ammo[1] = 6; oa.ammo[2] = -1;
            oa.reserve[0] = 60; oa.reserve[1] = 18;
            uint8_t buf[2 + sizeof oa];
            const size_t blen = pack_ext(buf, NET_EXT_KN_OFFICIAL_AMMO, (const uint8_t *)&oa, sizeof oa);
            native_send(&g_native, NET_PACKET_EXT, buf, blen);
            WAIT_FOR(client_count("uamo") == uamo_before + 1);
            KrunkerFrame uamo = {0};
            CHECK(client_get("uamo", uamo_before, &uamo) && uamo.argc == 2 &&
                  uamo.args[0].type == KRUNKER_ARRAY && uamo.args[0].len == 3 &&
                  vequal(&uamo.args[0].u.items[0], &KRUNKER_V_NUM(25)) &&
                  vequal(&uamo.args[0].u.items[1], &KRUNKER_V_NUM(6)) &&
                  uamo.args[0].u.items[2].type == KRUNKER_NIL &&
                  uamo.args[1].type == KRUNKER_ARRAY && uamo.args[1].len == 2 &&
                  vequal(&uamo.args[1].u.items[0], &KRUNKER_V_NUM(60)) &&
                  vequal(&uamo.args[1].u.items[1], &KRUNKER_V_NUM(18)),
                  "EXT 0x8030 OFFICIAL_AMMO emits uamo with -1 mapped to nil");
            CHECK(v10_bridge_untranslated("EXT 0x8030") == 0, "EXT 0x8030 does not stop the bridge");
        }
        // Spawn order: "start" precedes "0" so player.reset()->updatePlayerAmmo clears reloadMsg set by toggleGameUI(true)
        CHECK(store_first_index(g_blobs, g_nblobs, "start") >= 0 &&
              store_first_index(g_blobs, g_nblobs, "0") >= 0 &&
              store_first_index(g_blobs, g_nblobs, "start") < store_first_index(g_blobs, g_nblobs, "0"),
              "own active SPAWN emits start before 0 so reloadMsg clears");

        // Consumed S->C packets: none of them stop the bridge
        const uint8_t dummy[16] = {0};
        native_send(&g_native, NET_PACKET_DEATH_INFO, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_FLAG, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_PERKS, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_GRAPPLE, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_SCRIPT_SYNC, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_AI_SHOT, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_BILLBOARD, dummy, sizeof dummy);
        native_send(&g_native, NET_PACKET_BILLBOARD_IMAGE, dummy, sizeof dummy);
        CHECK(v10_bridge_untranslated("DEATH_INFO") == 0 && v10_bridge_untranslated("SCRIPT_SYNC") == 0 &&
              v10_bridge_untranslated("AI_SHOT") == 0 && v10_bridge_untranslated("GRAPPLE") == 0 &&
              v10_bridge_untranslated("BILLBOARD") == 0 && v10_bridge_untranslated("BILLBOARD_IMAGE") == 0,
              "consumed S->C packets do not stop the bridge");

        // EXT 0x0200 PLAYER_POSE -> "pz" [sid, pose | 0]
        {
            const int pz_before = client_count("pz");
            NetPlayerPosePacket pose = {0};
            pose.uid = 7;
            pose.has = PLAYER_POSE_LEGS | PLAYER_POSE_HOLD | PLAYER_POSE_BODY_Y | PLAYER_POSE_ARM_L;
            pose.legs = 2;
            pose.hold = 1;
            pose.body_y = -1.5f;
            pose.arm_l[0] = -0.25f;
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof pose];
            const uint16_t len = pack_ext(buf, NET_EXT_PLAYER_POSE, &pose, sizeof pose);
            native_send(&g_native, NET_PACKET_EXT, buf, len);
            // clear pose (has == 0 -> ["pz", uid, 0])
            NetPlayerPosePacket clear = {.uid = 7, .has = 0};
            const uint16_t clen = pack_ext(buf, NET_EXT_PLAYER_POSE, &clear, sizeof clear);
            native_send(&g_native, NET_PACKET_EXT, buf, clen);
            WAIT_FOR(client_count("pz") == pz_before + 2);
            KrunkerFrame pf, cf;
            CHECK(client_get("pz", pz_before, &pf) && pf.argc == 2 && pf.args[0].type == KRUNKER_NUM && pf.args[0].u.num == 7 &&
                  pf.args[1].type == KRUNKER_MAP && map_get(&pf.args[1], "legs") && map_get(&pf.args[1], "legs")->u.num == 2 &&
                  map_get(&pf.args[1], "hold") && map_get(&pf.args[1], "hold")->type == KRUNKER_BOOL && map_get(&pf.args[1], "hold")->u.boolean &&
                  map_get(&pf.args[1], "bodyY") && map_get(&pf.args[1], "bodyY")->u.num == -1.5 &&
                  map_get(&pf.args[1], "armL") && map_get(&pf.args[1], "armL")->type == KRUNKER_ARRAY && map_get(&pf.args[1], "armL")->len == 3,
                  "EXT 0x0200 PLAYER_POSE translates pose object");
            CHECK(client_get("pz", pz_before + 1, &cf) && cf.argc == 2 && cf.args[0].u.num == 7 &&
                  cf.args[1].type == KRUNKER_NUM && cf.args[1].u.num == 0,
                  "EXT 0x0200 PLAYER_POSE clear emits [uid, 0]");
            krunker_frame_free(&pf);
            krunker_frame_free(&cf);
            CHECK(v10_bridge_untranslated("EXT 0x0200") == 0, "EXT 0x0200 does not stop the bridge");
        }
        // EXT 0x0201 PLAYER_LOCKS -> "plk" [disableShooting, disableMelee]
        {
            const int before = client_count("plk");
            NetPlayerLocksPacket lk = {.disable_shooting = 1, .disable_melee = 0};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof lk];
            const uint16_t len = pack_ext(buf, NET_EXT_PLAYER_LOCKS, &lk, sizeof lk);
            native_send(&g_native, NET_PACKET_EXT, buf, len);
            WAIT_FOR(client_count("plk") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("plk", before, &f) && f.argc == 2 && vequal(&f.args[0], &KRUNKER_V_BOOL(1)) && vequal(&f.args[1], &KRUNKER_V_BOOL(0)),
                  "EXT 0x0201 PLAYER_LOCKS translates to plk");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0201") == 0, "EXT 0x0201 does not stop the bridge");
        }
        // EXT 0x0202 PLAYER_SPEED_BOOST -> "spb" [boost, silent]
        {
            const int before = client_count("spb");
            NetSpeedBoostPacket sb = {.boost = 2.5f, .silent = 1};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof sb];
            const uint16_t len = pack_ext(buf, NET_EXT_PLAYER_SPEED_BOOST, &sb, sizeof sb);
            native_send(&g_native, NET_PACKET_EXT, buf, len);
            WAIT_FOR(client_count("spb") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("spb", before, &f) && f.argc == 2 && f.args[0].u.num == 2.5 && vequal(&f.args[1], &KRUNKER_V_BOOL(1)),
                  "EXT 0x0202 PLAYER_SPEED_BOOST translates to spb");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0202") == 0, "EXT 0x0202 does not stop the bridge");
        }
        // EXT 0x0204 PLAYER_ANIM -> "c" [sid, clip, reps]
        {
            const int before = client_count("c");
            NetPlayerAnimPacket an = {.sid = 3, .clip = NET_PLAYER_CLIP_JUMP, .reps = 2.0f};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof an];
            const uint16_t len = pack_ext(buf, NET_EXT_PLAYER_ANIM, &an, sizeof an);
            native_send(&g_native, NET_PACKET_EXT, buf, len);
            WAIT_FOR(client_count("c") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("c", before, &f) && f.argc == 3 && f.args[0].u.num == 3 &&
                  f.args[1].u.num == NET_PLAYER_CLIP_JUMP && f.args[2].u.num == 2.0,
                  "EXT 0x0204 PLAYER_ANIM translates to c");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0204") == 0, "EXT 0x0204 does not stop the bridge");
        }
        // EXT 0x0205 PLAYER_ASSET_ID -> "uai" [sid, asset]
        {
            const int before = client_count("uai");
            NetPlayerAssetIdPacket ai = {.sid = 5};
            snprintf(ai.asset, sizeof ai.asset, "12345");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof ai];
            const uint16_t len = pack_ext(buf, NET_EXT_PLAYER_ASSET_ID, &ai, sizeof ai);
            native_send(&g_native, NET_PACKET_EXT, buf, len);
            WAIT_FOR(client_count("uai") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("uai", before, &f) && f.argc == 2 && f.args[0].u.num == 5 && is_str(&f.args[1], "12345"),
                  "EXT 0x0205 PLAYER_ASSET_ID translates to uai");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0205") == 0, "EXT 0x0205 does not stop the bridge");
        }
        // EXT 0x0208 PLAYER_INTER_PROG -> "p" / "mp" [prog]
        {
            const int p_before = client_count("p");
            const int mp_before = client_count("mp");
            NetInterProgPacket ip0 = {.bar = NET_INTER_BAR_INTERACT, .prog = 0.5f};
            NetInterProgPacket ip1 = {.bar = NET_INTER_BAR_CHARGE, .prog = 0.75f};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof ip0];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PLAYER_INTER_PROG, &ip0, sizeof ip0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PLAYER_INTER_PROG, &ip1, sizeof ip1));
            WAIT_FOR(client_count("p") == p_before + 1 && client_count("mp") == mp_before + 1);
            CHECK(v10_bridge_untranslated("EXT 0x0208") == 0, "EXT 0x0208 does not stop the bridge");
        }
        // EXT 0x0203 PLAYER_NAME -> "00" [[id, name, name], true] (keepOpen MUST be true)
        {
            const int before = client_count("00");
            NetPlayerNamePacket pn = {.uid = 5};
            snprintf(pn.name, sizeof pn.name, "Renamed");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof pn];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PLAYER_NAME, &pn, sizeof pn));
            WAIT_FOR(client_count("00") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("00", before, &f) && f.argc == 2 && f.args[0].type == KRUNKER_ARRAY && f.args[0].len == 3 &&
                  is_str(&f.args[0].u.items[0], "5") && is_str(&f.args[0].u.items[1], "Renamed") &&
                  is_str(&f.args[0].u.items[2], "Renamed") && f.args[1].type == KRUNKER_BOOL && f.args[1].u.boolean == 1,
                  "EXT 0x0203 PLAYER_NAME translates to 00 with keepOpen=true");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0203") == 0, "EXT 0x0203 does not stop the bridge");
        }
        // EXT 0x0304 UNBOX_MESSAGE -> "unb" [name, item, kr] and "unbS" [uid, item]
        {
            const int u_before = client_count("unb");
            const int us_before = client_count("unbS");
            NetUnboxMessagePacket u1 = {.uid = -1, .item = 42, .kr = 500, .kind = NET_UNBOX_NAMED};
            snprintf(u1.name, sizeof u1.name, "Alice");
            NetUnboxMessagePacket u2 = {.uid = 7, .item = 99, .kr = 0, .kind = NET_UNBOX_PLAYER};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof u1];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_UNBOX_MESSAGE, &u1, sizeof u1));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_UNBOX_MESSAGE, &u2, sizeof u2));
            WAIT_FOR(client_count("unb") == u_before + 1 && client_count("unbS") == us_before + 1);
            KrunkerFrame f;
            CHECK(client_get("unb", u_before, &f) && f.argc == 3 && is_str(&f.args[0], "Alice") &&
                  f.args[1].u.num == 42 && f.args[2].u.num == 500, "EXT 0x0304 named translates to unb");
            krunker_frame_free(&f);
            CHECK(client_get("unbS", us_before, &f) && f.argc == 2 && f.args[0].u.num == 7 && f.args[1].u.num == 99,
                  "EXT 0x0304 player translates to unbS");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0304") == 0, "EXT 0x0304 does not stop the bridge");
        }
        // EXT 0x0305 LOTTERY_PRIZE_WON -> "lotWin" [0, 0, {type, ref, quantity}, uid]
        {
            const int before = client_count("lotWin");
            NetLotteryPrizePacket lp = {.quantity = 1, .uid = 3, .type = NET_PRIZE_SKIN};
            snprintf(lp.ref, sizeof lp.ref, "812");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof lp];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_LOTTERY_PRIZE_WON, &lp, sizeof lp));
            WAIT_FOR(client_count("lotWin") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("lotWin", before, &f) && f.argc == 4 && f.args[2].type == KRUNKER_MAP && f.args[3].u.num == 3,
                  "EXT 0x0305 LOTTERY_PRIZE_WON translates to lotWin");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0305") == 0, "EXT 0x0305 does not stop the bridge");
        }
        // EXT 0x0306 SPIN_WHEEL_RESPONSE -> "spinW" [socketId, uid, null, rand, skin, funds]
        {
            const int before = client_count("spinW");
            NetSpinWheelPacket sw = {.funds = 1234.0, .uid = 2, .rand = 50.0f, .skin = 77, .mine = 0};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof sw];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_SPIN_WHEEL_RESPONSE, &sw, sizeof sw));
            WAIT_FOR(client_count("spinW") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("spinW", before, &f) && f.argc == 6 && f.args[1].u.num == 2 &&
                  f.args[2].type == KRUNKER_NIL && f.args[4].u.num == 77 && f.args[5].u.num == 1234.0,
                  "EXT 0x0306 SPIN_WHEEL_RESPONSE translates to spinW");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0306") == 0, "EXT 0x0306 does not stop the bridge");
        }
        // EXT 0x0500 CHARGE_CONSENT_REQUEST -> "chreq" [id, amount, modal]
        {
            const int before = client_count("chreq");
            NetChargeConsentRequestPacket cr = {.amount = 250.0, .id = 9, .modal = 1};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof cr];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_CHARGE_CONSENT_REQUEST, &cr, sizeof cr));
            WAIT_FOR(client_count("chreq") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("chreq", before, &f) && f.argc == 3 && f.args[0].u.num == 9 &&
                  f.args[1].u.num == 250.0 && f.args[2].type == KRUNKER_BOOL && f.args[2].u.boolean == 1,
                  "EXT 0x0500 CHARGE_CONSENT_REQUEST translates to chreq");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0500") == 0, "EXT 0x0500 does not stop the bridge");
        }
        // EXT 0x0601 LATEST_RANKED_MMR_CHANGE -> "lrmr" [mmr_change, latest_rank]
        {
            const int before = client_count("lrmr");
            NetLatestRankedMmrPacket mmr = {.mmr_change = 25, .latest_rank = 4, .rp_change = 10};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof mmr];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_LATEST_RANKED_MMR_CHANGE, &mmr, sizeof mmr));
            WAIT_FOR(client_count("lrmr") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("lrmr", before, &f) && f.argc == 2 && f.args[0].u.num == 25 && f.args[1].u.num == 4,
                  "EXT 0x0601 LATEST_RANKED_MMR_CHANGE translates to lrmr");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0601") == 0, "EXT 0x0601 does not stop the bridge");
        }
        // EXT 0x0602 WARS_CLAN -> "warsClan" [null] or [clan_id, clan_name, clan_logo, banner_color]
        {
            const int before = client_count("warsClan");
            NetWarsClanPacket wc0 = {0};
            NetWarsClanPacket wc1 = {.clan_id = 12, .has = 1};
            snprintf(wc1.clan_name, sizeof wc1.clan_name, "WASP");
            snprintf(wc1.clan_logo, sizeof wc1.clan_logo, "logo.png");
            snprintf(wc1.banner_color, sizeof wc1.banner_color, "#ff00ff");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof wc1];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_WARS_CLAN, &wc0, sizeof wc0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_WARS_CLAN, &wc1, sizeof wc1));
            WAIT_FOR(client_count("warsClan") == before + 2);
            KrunkerFrame f;
            CHECK(client_get("warsClan", before, &f) && f.argc == 1 && f.args[0].type == KRUNKER_NIL,
                  "EXT 0x0602 WARS_CLAN empty translates to warsClan [null]");
            krunker_frame_free(&f);
            CHECK(client_get("warsClan", before + 1, &f) && f.argc == 4 && f.args[0].u.num == 12 &&
                  is_str(&f.args[1], "WASP") && is_str(&f.args[2], "logo.png") && is_str(&f.args[3], "#ff00ff"),
                  "EXT 0x0602 WARS_CLAN populated translates to warsClan");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0602") == 0, "EXT 0x0602 does not stop the bridge");
        }
        // EXT 0x0801 VOTE_KICK_STATE -> "vk" [target, votes, needed, opened, voter] / [null]
        {
            const int before = client_count("vk");
            NetVoteKickStatePacket vk = {.active = 1, .opened = 1, .votes = 1, .needed = 4};
            snprintf(vk.target, sizeof vk.target, "BadGuy");
            snprintf(vk.voter, sizeof vk.voter, "GoodGuy");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof vk];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_VOTE_KICK_STATE, &vk, sizeof vk));
            WAIT_FOR(client_count("vk") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("vk", before, &f) && f.argc == 5 && is_str(&f.args[0], "BadGuy") &&
                  f.args[1].u.num == 1 && f.args[2].u.num == 4 && f.args[3].u.boolean == 1 && is_str(&f.args[4], "GoodGuy"),
                  "EXT 0x0801 VOTE_KICK_STATE translates to vk");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0801") == 0, "EXT 0x0801 does not stop the bridge");
        }
        // EXT 0x0803 KPD_RESPONSE -> "kpd" [code, message, data]
        {
            const int before = client_count("kpd");
            NetKpdResponsePacket kr = {.code = 0, .status = NET_KPD_REPORTED};
            snprintf(kr.message, sizeof kr.message, "Reported");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof kr];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_KPD_RESPONSE, &kr, sizeof kr));
            WAIT_FOR(client_count("kpd") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("kpd", before, &f) && f.argc == 3 && f.args[0].u.num == 0 && is_str(&f.args[1], "Reported"),
                  "EXT 0x0803 KPD_RESPONSE translates to kpd");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0803") == 0, "EXT 0x0803 does not stop the bridge");
        }
        // EXT 0x0804 KPD_RESET -> "kpdf" []
        {
            const int before = client_count("kpdf");
            uint8_t buf[NET_EXT_HEADER_SIZE];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_KPD_RESET, NULL, 0));
            WAIT_FOR(client_count("kpdf") == before + 1);
            CHECK(v10_bridge_untranslated("EXT 0x0804") == 0, "EXT 0x0804 does not stop the bridge");
        }
        // EXT 0x0900 MARK_POSITION -> "mpos" [key, {x, y, z}]
        {
            const int before = client_count("mpos");
            NetMarkPositionPacket mp = {.x = 1.0f, .y = 2.0f, .z = 3.0f};
            snprintf(mp.key, sizeof mp.key, "p1");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof mp];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_MARK_POSITION, &mp, sizeof mp));
            WAIT_FOR(client_count("mpos") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("mpos", before, &f) && f.argc == 2 && is_str(&f.args[0], "p1") && f.args[1].type == KRUNKER_MAP,
                  "EXT 0x0900 MARK_POSITION translates to mpos");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0900") == 0, "EXT 0x0900 does not stop the bridge");
        }
        // EXT 0x0902 VOTE_FORFEIT -> "vf" [initiator, votes, needed, opened, initiator, updateOnly]
        {
            const int before = client_count("vf");
            NetVoteForfeitPacket vf = {.active = 1, .opened = 1, .team = 1, .votes = 1, .needed = 3};
            snprintf(vf.initiator, sizeof vf.initiator, "Lead");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof vf];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_VOTE_FORFEIT, &vf, sizeof vf));
            WAIT_FOR(client_count("vf") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("vf", before, &f) && f.argc == 6 && is_str(&f.args[0], "Lead") && f.args[1].u.num == 1 &&
                  f.args[2].u.num == 3 && f.args[3].u.boolean == 1 && f.args[5].u.boolean == 0,
                  "EXT 0x0902 VOTE_FORFEIT translates to vf");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0902") == 0, "EXT 0x0902 does not stop the bridge");
        }
        // EXT 0x0a00 PROP_UPDATE -> "up" [uid, prop_id, skip, switches]
        {
            const int before = client_count("up");
            NetPropUpdatePacket pu = {.uid = 4, .prop_id = 15, .skip = 0, .switches = 3};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof pu];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PROP_UPDATE, &pu, sizeof pu));
            WAIT_FOR(client_count("up") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("up", before, &f) && f.argc == 4 && f.args[0].u.num == 4 && f.args[1].u.num == 15 &&
                  f.args[3].u.num == 3, "EXT 0x0a00 PROP_UPDATE translates to up");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0a00") == 0, "EXT 0x0a00 does not stop the bridge");
        }
        // EXT 0x0a01 PROP_ROTATION -> "prpR" [uid, rot, saved, reset]
        {
            const int before = client_count("prpR");
            NetPropRotationPacket pr = {.uid = 4, .rot = 1, .saved_set = 1, .reset = 0, .saved = 1.5f};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof pr];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PROP_ROTATION, &pr, sizeof pr));
            WAIT_FOR(client_count("prpR") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("prpR", before, &f) && f.argc == 4 && f.args[0].u.num == 4 && f.args[1].u.boolean == 1 &&
                  f.args[2].u.num == 1.5, "EXT 0x0a01 PROP_ROTATION translates to prpR");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0a01") == 0, "EXT 0x0a01 does not stop the bridge");
        }
        // EXT 0x0a11 STALKER_PICKED -> "stlkpd" []
        {
            const int before = client_count("stlkpd");
            uint8_t buf[NET_EXT_HEADER_SIZE];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_STALKER_PICKED, NULL, 0));
            WAIT_FOR(client_count("stlkpd") == before + 1);
            CHECK(v10_bridge_untranslated("EXT 0x0a11") == 0, "EXT 0x0a11 does not stop the bridge");
        }
        // EXT 0x0b10 TRADE_RESPONSE -> "trd" [msg, uid, type]
        {
            const int before = client_count("trd");
            NetTradeResponsePacket tr = {.type = LIVE_TRADE_RES_CANCELED, .uid = 8};
            snprintf(tr.msg, sizeof tr.msg, "Canceled");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof tr];
            const uint16_t blen = (uint16_t)(offsetof(NetTradeResponsePacket, msg) + strlen(tr.msg) + 1);
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_RESPONSE, &tr, blen));
            WAIT_FOR(client_count("trd") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("trd", before, &f) && f.argc == 3 && is_str(&f.args[0], "Canceled") &&
                  f.args[1].u.num == 8 && f.args[2].u.num == LIVE_TRADE_RES_CANCELED,
                  "EXT 0x0b10 TRADE_RESPONSE translates to trd");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0b10") == 0, "EXT 0x0b10 does not stop the bridge");
        }
        // EXT 0x0b12 TRADE_ITEM -> "utrd" [owner_uid, add, skin, copy]
        {
            const int before = client_count("utrd");
            NetTradeItemPacket ti = {.owner_uid = 8, .add = 1, .skin = 55, .copy = 123};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof ti];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_ITEM, &ti, sizeof ti));
            WAIT_FOR(client_count("utrd") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("utrd", before, &f) && f.argc == 4 && f.args[0].u.num == 8 &&
                  f.args[1].u.boolean == 1 && f.args[2].u.num == 55 && f.args[3].u.num == 123,
                  "EXT 0x0b12 TRADE_ITEM translates to utrd");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0b12") == 0, "EXT 0x0b12 does not stop the bridge");
        }
        // EXT 0x0b13 TRADE_CURRENCY_STATE -> "utrdc" [owner_uid, action, currency, amount]
        {
            const int before = client_count("utrdc");
            NetTradeCurrencyStatePacket tc = {.owner_uid = 8, .action = LIVE_TRADE_CUR_ADD, .currency = LIVE_TRADE_CURRENCY_KR, .amount = 100};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof tc];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_CURRENCY_STATE, &tc, sizeof tc));
            WAIT_FOR(client_count("utrdc") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("utrdc", before, &f) && f.argc == 4 && f.args[0].u.num == 8 &&
                  f.args[1].u.num == LIVE_TRADE_CUR_ADD && f.args[3].u.num == 100,
                  "EXT 0x0b13 TRADE_CURRENCY_STATE translates to utrdc");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0b13") == 0, "EXT 0x0b13 does not stop the bridge");
        }
        // EXT 0x0b15 TRADE_CHAT_LINE -> "tch" [name, msg, type, color]
        {
            const int before = client_count("tch");
            NetTradeChatLinePacket tc = {.type = 2};
            snprintf(tc.name, sizeof tc.name, "Bob");
            snprintf(tc.msg, sizeof tc.msg, "hi");
            snprintf(tc.color, sizeof tc.color, "#00ff00");
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof tc];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_CHAT_LINE, &tc, sizeof tc));
            WAIT_FOR(client_count("tch") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("tch", before, &f) && f.argc == 4 && is_str(&f.args[0], "Bob") &&
                  is_str(&f.args[1], "hi") && f.args[2].u.num == 2 && is_str(&f.args[3], "#00ff00"),
                  "EXT 0x0b15 TRADE_CHAT_LINE translates to tch");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0b15") == 0, "EXT 0x0b15 does not stop the bridge");
        }
        // EXT 0x0c00 CAPTCHA -> "cpt" [challenge]
        {
            const int before = client_count("cpt");
            const char *json = "{\"algorithm\":\"SHA-256\",\"challenge\":\"abc\"}";
            uint8_t buf[NET_EXT_HEADER_SIZE + 64];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_CAPTCHA, json, (uint16_t)(strlen(json) + 1)));
            WAIT_FOR(client_count("cpt") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("cpt", before, &f) && f.argc == 1 && f.args[0].type == KRUNKER_MAP,
                  "EXT 0x0c00 CAPTCHA translates to cpt");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x0c00") == 0, "EXT 0x0c00 does not stop the bridge");
        }
        // EXT 0x0c01 CAPTCHA_ANSWER -> "cptR" []
        {
            const int before = client_count("cptR");
            uint8_t buf[NET_EXT_HEADER_SIZE];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_CAPTCHA_ANSWER, NULL, 0));
            WAIT_FOR(client_count("cptR") == before + 1);
            CHECK(v10_bridge_untranslated("EXT 0x0c01") == 0, "EXT 0x0c01 does not stop the bridge");
        }
        // EXT 0x8038 KN_OFFICIAL_COUNTDOWN -> "gmsg" [null, null, n]
        {
            const int before = client_count("gmsg");
            NetOfficialCountdownPacket cd = {.n = 3};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof cd];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_KN_OFFICIAL_COUNTDOWN, &cd, sizeof cd));
            WAIT_FOR(client_count("gmsg") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("gmsg", before, &f) && f.argc == 3 && f.args[0].type == KRUNKER_NIL &&
                  f.args[1].type == KRUNKER_NIL && f.args[2].u.num == 3,
                  "EXT 0x8038 KN_OFFICIAL_COUNTDOWN translates to gmsg");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x8038") == 0, "EXT 0x8038 does not stop the bridge");
        }
        // EXT 0x8082 KN_OFFICIAL_OBJECT_MOVED -> "objmv" [uid, x, y, z]
        {
            const int before = client_count("objmv");
            NetObjectMovedPacket om = {.uid = 11, .x = 10.0f, .y = 20.0f, .z = 30.0f};
            uint8_t buf[NET_EXT_HEADER_SIZE + sizeof om];
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_KN_OFFICIAL_OBJECT_MOVED, &om, sizeof om));
            WAIT_FOR(client_count("objmv") == before + 1);
            KrunkerFrame f;
            CHECK(client_get("objmv", before, &f) && f.argc == 4 && f.args[0].u.num == 11 &&
                  f.args[1].u.num == 10.0 && f.args[2].u.num == 20.0 && f.args[3].u.num == 30.0,
                  "EXT 0x8082 KN_OFFICIAL_OBJECT_MOVED translates to objmv");
            krunker_frame_free(&f);
            CHECK(v10_bridge_untranslated("EXT 0x8082") == 0, "EXT 0x8082 does not stop the bridge");
        }
        // Consumed S->C EXT ids must not stop the bridge
        {
            uint8_t buf[NET_EXT_HEADER_SIZE + 16];
            NetPlayerSoundFalloffPacket sf = {.uid = 1, .distance = 20.0f, .rolloff = 1.1f};
            NetKpdDataPacket kd = {.sus = 2, .caller = 3};
            NetBotConfigPacket bc = {.flags = 1};
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_PLAYER_SOUND_FALLOFF, &sf, sizeof sf));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_KPD_DATA, &kd, sizeof kd));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_BOT_CONFIG, &bc, sizeof bc));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_OPEN, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_TRADE_RESULT, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_SKIN_DEFINITION_CHANGED, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_SPIN_WHEELS_UPDATED, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_SPEECH_BUBBLE, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_DISCORD_LINK_RESULT, NULL, 0));
            native_send(&g_native, NET_PACKET_EXT, buf, pack_ext(buf, NET_EXT_VOTE_FORFEIT_STATE, NULL, 0));
            pump(30);
            CHECK(v10_bridge_untranslated("EXT 0x0a12") == 0 && v10_bridge_untranslated("EXT 0x0805") == 0 &&
                  v10_bridge_untranslated("EXT 0x080b") == 0 && v10_bridge_untranslated("EXT 0x0b11") == 0 &&
                  v10_bridge_untranslated("EXT 0x0b14") == 0 && v10_bridge_untranslated("EXT 0x0300") == 0 &&
                  v10_bridge_untranslated("EXT 0x0301") == 0 && v10_bridge_untranslated("EXT 0x0303") == 0 &&
                  v10_bridge_untranslated("EXT 0x0401") == 0 && v10_bridge_untranslated("EXT 0x0809") == 0,
                  "consumed S->C EXT ids do not stop the bridge");
        }
    }

    // CHEAT (60): one chat command's flag, and on / off, is the v10 label's one argument (noc, unl, fh, frz)
    static const struct { uint8_t flag, on; const char *label; } cheats[] = {
        {0, 1, "noc"}, {1, 1, "unl"}, {2, 1, "fh"}, {7, 1, "frz"}, {1, 0, "unl"},
    };
    for (size_t c = 0; c < sizeof cheats / sizeof cheats[0]; c++) {
        const int before = client_count(cheats[c].label);
        const uint8_t body[2] = {cheats[c].flag, cheats[c].on};
        native_send(&g_native, NET_PACKET_CHEAT, body, 2);
        WAIT_FOR(client_count(cheats[c].label) > before);
        KrunkerFrame cf;
        CHECK(client_get(cheats[c].label, before, &cf) && cf.argc == 1 && vequal(&cf.args[0], &KRUNKER_V_BOOL(cheats[c].on == 1)),
              "CHEAT %u -> %s %u", (unsigned)cheats[c].flag, cheats[c].label, (unsigned)cheats[c].on);
        krunker_frame_free(&cf);
    }
    // borders (3) has no v10 label: it still stops the translation, named CHEAT
    const uint8_t borders[2] = {3, 1};
    native_send(&g_native, NET_PACKET_CHEAT, borders, 2);
    WAIT_FOR(v10_bridge_untranslated("CHEAT") == 1);

    // q (INPUT): the official client's window (seq 5 and 6, shoot) reaches the native input batch (111)
    {
        KrunkerValue ch_vals[11] = {KRUNKER_V_NUM(3), KRUNKER_V_NUM(1), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0),
                                    KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0)};
        static const char *const ch_keys[11] = {"0-4", "0-5", "0-6", "0-7", "0-8", "0-9", "0-10", "0-11", "0-12", "0-13", "0-14"};
        KrunkerValue *map_kv = malloc(sizeof(KrunkerValue) * 22);
        for (int i = 0; i < 11; i++) { map_kv[2 * i] = KRUNKER_V_STR(ch_keys[i]); map_kv[2 * i + 1] = ch_vals[i]; }
        KrunkerValue *angle_items = malloc(sizeof(KrunkerValue) * 4);
        angle_items[0] = KRUNKER_V_NUM(100); angle_items[1] = KRUNKER_V_NUM(-200);
        angle_items[2] = KRUNKER_V_NUM(5); angle_items[3] = KRUNKER_V_NUM(2);
        KrunkerValue q_args[6] = {KRUNKER_V_NUM(0), KRUNKER_V_NUM(5), KRUNKER_V_STR("1616"), KRUNKER_V_NUM(2),
                                  KRUNKER_V_ARRAY(angle_items, 4), KRUNKER_V_MAP(map_kv, 11)};
        client_send("q", q_args, 6);
        WAIT_FOR(native_count(NET_PACKET_INPUT_BATCH) == 1);
        NFrame *in_batch = native_nth(NET_PACKET_INPUT_BATCH, 0);
        CHECK(in_batch && in_batch->len == 1 + 24 * 2 && in_batch->payload[0] == 2, "q -> INPUT_BATCH with two frames");
        CHECK(in_batch && rd_i32_test(in_batch->payload, 1) == 5 && rd_i32_test(in_batch->payload, 25) == 6, "the frames' seq 5 and 6");
        CHECK(in_batch && in_batch->payload[1 + 20] == NET_INPUT_SHOOT, "frame 0 fires");
    }

    // chat -> CHAT_SEND
    KrunkerValue hi = KRUNKER_V_STR("hello there");
    client_send("ct", &hi, 1);
    WAIT_FOR(native_count(NET_PACKET_CHAT_SEND) == 1);
    NFrame *chat_out = native_nth(NET_PACKET_CHAT_SEND, 0);
    CHECK(chat_out && chat_out->len == 12 && !memcmp(chat_out->payload, "hello there\0", 12), "CHAT_SEND is the text, NUL-terminated");

    // the official CHAT_MESSAGE is ["ct", channel, text] (game.deob 10.0.2: iíîíiìî sends CHAT_MESSAGE, channel, text):
    // a / command typed in the official client must reach the server's chat_commands.c as CHAT_SEND text,
    // and channel 1 is the team chat (NET_PACKET_CHAT_V7: channel byte, then the text)
    KrunkerValue cmd_args[2] = {KRUNKER_V_NUM(0), KRUNKER_V_STR("/kick Bob")};
    client_send("ct", cmd_args, 2);
    WAIT_FOR(native_count(NET_PACKET_CHAT_SEND) == 2);
    NFrame *cmd_out = native_nth(NET_PACKET_CHAT_SEND, 1);
    CHECK(cmd_out && cmd_out->len == 10 && !memcmp(cmd_out->payload, "/kick Bob\0", 10), "ct [0, \"/kick Bob\"]: the / command is CHAT_SEND text");
    KrunkerValue team_args[2] = {KRUNKER_V_NUM(1), KRUNKER_V_STR("hi team")};
    client_send("ct", team_args, 2);
    WAIT_FOR(native_count(NET_PACKET_CHAT_V7) == 1);
    NFrame *team_out = native_nth(NET_PACKET_CHAT_V7, 0);
    CHECK(team_out && team_out->len == 1 + 8 && team_out->payload[0] == 1 && !memcmp(team_out->payload + 1, "hi team\0", 8),
          "ct [1, \"hi team\"]: team chat, NET_PACKET_CHAT_V7 channel 1");

    // native PING -> PONG, echoed
    const uint8_t ping[4] = {0x78, 0x56, 0x34, 0x12};
    native_send(&g_native, NET_PACKET_PING, ping, 4);
    WAIT_FOR(native_count(NET_PACKET_PONG) == 1);
    NFrame *pong = native_nth(NET_PACKET_PONG, 0);
    CHECK(pong && pong->len == 4 && !memcmp(pong->payload, ping, 4), "PONG echoes the PING");

    // the stop is final: one init, one stop, the two gv (a number, a string)
    CHECK(v10_bridge_untranslated("CHEAT") == 1, "one stop at CHEAT borders");
    CHECK(client_count("init") == 2, "two inits: the round's and the next round's");
    CHECK(client_count("gv") == 2, "two gv");

    // gameId routing: :<1..N> (1-based instance) and -m<0..N-1> (0-based official map index)
    CHECK(v10_game_id_port_offset("VA:1", 9) == 0, "VA:1 -> offset 0");
    CHECK(v10_game_id_port_offset("VA:9", 9) == 8, "VA:9 -> offset 8");
    CHECK(v10_game_id_port_offset("VA:10", 9) == -1, "VA:10 out of range for 9");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m0", 47) == 0, "SSS:fyz64-m0 -> offset 0");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m3", 47) == 3, "SSS:fyz64-m3 -> offset 3");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m46", 47) == 46, "SSS:fyz64-m46 -> offset 46");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m46", 9) == -1, "SSS:fyz64-m46 out of range for 9");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m3", 1) == -1, "single native instance ignores gameId");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m", 47) == -1, "incomplete -m suffix rejected");
    CHECK(v10_game_id_port_offset("SSS:fyz64-m3x", 47) == -1, "trailing garbage after -m suffix rejected");
    CHECK(v10_game_id_port_offset("ASHBURN30:uj76y", 47) == 29, "ASHBURN30:uj76y -> offset 29");
    CHECK(v10_game_id_port_offset("ASHBURN1:abc", 47) == 0, "ASHBURN1:abc -> offset 0");
    CHECK(v10_game_id_port_offset("ASHBURN47:xyz", 47) == 46, "ASHBURN47:xyz -> offset 46");
    CHECK(v10_game_id_port_offset("ASHBURN48:xyz", 47) == -1, "ASHBURN48:xyz out of range for 47");
    CHECK(v10_game_id_port_offset("ASHBURN0:xyz", 47) == -1, "ASHBURN0:xyz out of range");
    CHECK(v10_game_id_port_offset("VA:fyz64", 47) == -1, "VA:fyz64 falls back to native_port offset");

    // Multi-instance bridge with default lobby_id "VA:1" must echo ?gameId=VA:fyz64 in inst-id
    // instead of "VA:1" so v10 calls /game-info?game=VA%3Afyz64 instead of 404ing on VA:1.
    {
        V10BridgeConfig mcfg = {
            .bind_host = "127.0.0.1",
            .listen_port = 0,
            .native_host = "127.0.0.1",
            .native_port = g_native.port,
            .native_count = 47,
            .lobby_id = "VA:1",
        };
        V10Bridge *mbridge = v10_bridge_new(g_loop, &mcfg);
        CHECK(mbridge != NULL && v10_bridge_listen(mbridge) == 0, "multi-instance bridge listens");
        const int mport = v10_bridge_port(mbridge);
        char murl[128];
        snprintf(murl, sizeof murl, "ws://127.0.0.1:%d/ws?gameId=VA:fyz64", mport);
        const int prev_inst_count = client_count("inst-id");
        g_client_open = 0;
        g_client_closed = 0;
        if (g_client) {
            kn_ws_close(g_client, 1000, "switch to multi");
            WAIT_FOR(g_client_closed);
            pump(20);
        }
        g_client_open = 0;
        g_client_closed = 0;
        g_client = kn_ws_connect(g_loop, murl, &CLIENT_CB, &copts, NULL);
        CHECK(g_client != NULL, "multi-instance client connects");
        WAIT_FOR(g_client_open);
        WAIT_FOR(client_count("inst-id") == prev_inst_count + 1);
        KrunkerFrame minst;
        CHECK(client_get("inst-id", prev_inst_count, &minst) && minst.argc == 1 && is_str(&minst.args[0], "VA:fyz64"),
              "multi-instance bridge echoes VA:fyz64 in inst-id (not VA:1)");
        krunker_frame_free(&minst);
        if (g_client) kn_ws_close(g_client, 1000, "multi done");
        WAIT_FOR(g_client_closed);
        pump(20);

        // Sandbox (?sandbox) session: ?gameId=SBX:abc12 + C2S "sbxh" triggers HELLO and echoes SBX:abc12.
        {
            Native sbx_native;
            memset(&sbx_native, 0, sizeof sbx_native);
            CHECK(native_start(&sbx_native) == 0, "sandbox native stub listens");
            V10BridgeConfig scfg = {
                .bind_host = "127.0.0.1",
                .listen_port = 0,
                .native_host = "127.0.0.1",
                .native_port = sbx_native.port,
                .native_count = 47,
                .lobby_id = "VA:1",
            };
            V10Bridge *sbridge = v10_bridge_new(g_loop, &scfg);
            CHECK(sbridge != NULL && v10_bridge_listen(sbridge) == 0, "sandbox bridge listens");
            const int sport = v10_bridge_port(sbridge);
            snprintf(murl, sizeof murl, "ws://127.0.0.1:%d/ws?gameId=SBX:abc12", sport);
            const int sbx_inst_prev = client_count("inst-id");
            g_client_open = 0;
            g_client_closed = 0;
            g_client = kn_ws_connect(g_loop, murl, &CLIENT_CB, &copts, NULL);
            CHECK(g_client != NULL, "sandbox client connects");
            WAIT_FOR(g_client_open && sbx_native.accepted == 1);
            WAIT_FOR(client_count("inst-id") == sbx_inst_prev + 1);
            KrunkerFrame sinst;
            CHECK(client_get("inst-id", sbx_inst_prev, &sinst) && sinst.argc == 1 && is_str(&sinst.args[0], "SBX:abc12"),
                  "sandbox bridge echoes SBX:abc12 in inst-id");
            krunker_frame_free(&sinst);
            client_send("sbxh", NULL, 0);
            WAIT_FOR(sbx_native.n >= 2); /* forwarded addr + HELLO */
            int saw_hello = 0;
            for (size_t i = 0; i < sbx_native.n; i++) {
                if (sbx_native.frames[i].type == NET_PACKET_HELLO) saw_hello = 1;
            }
            CHECK(saw_hello, "C2S sbxh triggers native HELLO");
            if (g_client) kn_ws_close(g_client, 1000, "sandbox done");
            WAIT_FOR(g_client_closed);
            pump(20);
            v10_bridge_free(sbridge);
            if (sbx_native.cfd >= 0) close(sbx_native.cfd);
            kn_loop_del_fd(g_loop, sbx_native.lfd);
            close(sbx_native.lfd);
            for (size_t i = 0; i < sbx_native.n; i++) free(sbx_native.frames[i].payload);
            free(sbx_native.frames);
            kn_buf_free(&sbx_native.in);
            kn_buf_free(&sbx_native.in2);
        }
        v10_bridge_free(mbridge);
    }

    // close: the client closes and the bridge drops the session
    if (g_client && !g_client_closed) kn_ws_close(g_client, 1000, "test done");
    WAIT_FOR(g_client_closed);
    pump(50);
    v10_bridge_free(bridge);
    if (g_native.cfd >= 0) close(g_native.cfd);
    if (g_native.cfd2 >= 0) close(g_native.cfd2);
    close(g_native.lfd);
    kn_loop_free(g_loop);
    printf("v10_bridge_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
