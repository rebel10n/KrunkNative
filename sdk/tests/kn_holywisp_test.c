#define _GNU_SOURCE

#include <cJSON.h>

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------
 * Minimal local copy of holyWisp ABI v1 structs for test harness
 * ------------------------------------------------------------------------- */

#define HW_APP_ABI_VERSION  1U
#define HW_APP_MAX_MOUNTS   16
#define HW_APP_MAX_HEADERS  32
#define HW_APP_MAX_HDR_LINE 1024
#define HW_APP_INLINE_BODY  512

typedef struct hw_app_header {
    const char *name;
    const char *value;
} hw_app_header;

typedef struct hw_app_http_req {
    const char *method;
    const char *path;
    const char *query;
    const char *host;
    const char *client_ip;
    const hw_app_header *headers;
    size_t header_count;
    const uint8_t *body;
    size_t body_len;
} hw_app_http_req;

typedef struct hw_app_http_resp {
    int status;
    char content_type[128];
    char extra_headers[HW_APP_MAX_HEADERS][HW_APP_MAX_HDR_LINE];
    size_t extra_header_count;
    uint8_t *body;
    size_t body_len;
    size_t body_cap;
    uint8_t inline_body[HW_APP_INLINE_BODY];
} hw_app_http_resp;

typedef struct hw_app_host_ctx {
    uint32_t abi_version;
    void *redis;
    void *pg;
    uint64_t (*now_ms)(void *clock_ud);
    int64_t (*wall_sec)(void *clock_ud);
    void *clock_ud;
    const char *arg;
} hw_app_host_ctx;

typedef struct hw_app_module {
    uint32_t abi_version;
    const char *name;
    const char *default_mounts[HW_APP_MAX_MOUNTS];
    size_t default_mount_count;
    void *(*init)(const hw_app_host_ctx *host, char *err, size_t err_cap);
    int (*on_http)(void *state, const hw_app_http_req *req, hw_app_http_resp *resp);
    int (*on_ws)(void *state, void *conn, const void *frame);
    int (*allow_domain)(void *state, const char *domain);
    int (*on_reload)(void *state, char *err, size_t err_cap);
    void (*destroy)(void *state);
} hw_app_module;

typedef const hw_app_module *(*hw_app_module_entry_fn)(void);

typedef int (*hw_krunk_host_fn)(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                                size_t *out_len, char *err, size_t err_cap, void *ud);

typedef struct hw_knet_bridge hw_knet_bridge;
typedef void (*hw_knet_local_udp_fn)(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                                     const uint8_t *data, size_t len, void *ud);

/* -------------------------------------------------------------------------
 * Mock holyWisp host symbols exported via -rdynamic / ENABLE_EXPORTS ON
 * ------------------------------------------------------------------------- */

typedef struct {
    char prefix[64];
    hw_krunk_host_fn fn;
    void *ud;
} MockRpcSlot;

static MockRpcSlot g_rpc_slots[32];
static size_t g_rpc_count = 0;

int hw_krunk_host_register(const char *op_prefix, hw_krunk_host_fn fn, void *ud) {
    if (!op_prefix || !*op_prefix || !fn || g_rpc_count >= 32) return -1;
    snprintf(g_rpc_slots[g_rpc_count].prefix, sizeof(g_rpc_slots[g_rpc_count].prefix), "%s", op_prefix);
    g_rpc_slots[g_rpc_count].fn = fn;
    g_rpc_slots[g_rpc_count].ud = ud;
    g_rpc_count++;
    return 0;
}

int hw_krunk_host_unregister(const char *op_prefix, hw_krunk_host_fn fn) {
    if (!op_prefix || !fn) return 0;
    for (size_t i = 0; i < g_rpc_count; i++) {
        if (g_rpc_slots[i].fn == fn && strcmp(g_rpc_slots[i].prefix, op_prefix) == 0) {
            g_rpc_slots[i] = g_rpc_slots[g_rpc_count - 1];
            g_rpc_count--;
            return 1;
        }
    }
    return 0;
}

struct hw_knet_bridge {
    pthread_mutex_t mu;
    struct {
        uint16_t lo;
        uint16_t hi;
        hw_knet_local_udp_fn fn;
        void *ud;
    } handlers[32];
    size_t handler_count;
};

static hw_knet_bridge g_mock_bridge = { .mu = PTHREAD_MUTEX_INITIALIZER, .handler_count = 0 };

static pthread_mutex_t g_tx_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_tx_calls = 0;
static size_t g_tx_bytes = 0;
static uint64_t g_tx_last_conn = 0;
static uint32_t g_tx_last_stream = 0;

hw_knet_bridge *hw_knet_bridge_global(void) {
    return &g_mock_bridge;
}

int hw_knet_bridge_register(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn, void *ud) {
    if (!b || !fn || lo == 0 || lo > hi) return -1;
    pthread_mutex_lock(&b->mu);
    if (b->handler_count >= 32) {
        pthread_mutex_unlock(&b->mu);
        return -1;
    }
    b->handlers[b->handler_count].lo = lo;
    b->handlers[b->handler_count].hi = hi;
    b->handlers[b->handler_count].fn = fn;
    b->handlers[b->handler_count].ud = ud;
    b->handler_count++;
    pthread_mutex_unlock(&b->mu);
    return 0;
}

int hw_knet_bridge_unregister(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn) {
    if (!b || !fn) return 0;
    pthread_mutex_lock(&b->mu);
    for (size_t i = 0; i < b->handler_count; i++) {
        if (b->handlers[i].lo == lo && b->handlers[i].hi == hi && b->handlers[i].fn == fn) {
            b->handlers[i] = b->handlers[b->handler_count - 1];
            b->handler_count--;
            pthread_mutex_unlock(&b->mu);
            return 1;
        }
    }
    pthread_mutex_unlock(&b->mu);
    return 0;
}

int hw_knet_bridge_send_to_conn(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len) {
    (void) data;
    pthread_mutex_lock(&g_tx_mu);
    g_tx_calls++;
    g_tx_bytes += len;
    g_tx_last_conn = conn_id;
    g_tx_last_stream = stream_id;
    pthread_mutex_unlock(&g_tx_mu);
    return 0;
}

static int mock_bridge_dispatch(uint64_t conn_id, uint32_t stream_id, uint16_t port, const char *ip,
                                const uint8_t *data, size_t len) {
    hw_knet_local_udp_fn fn = NULL;
    void *ud = NULL;
    pthread_mutex_lock(&g_mock_bridge.mu);
    for (size_t i = 0; i < g_mock_bridge.handler_count; i++) {
        if (port >= g_mock_bridge.handlers[i].lo && port <= g_mock_bridge.handlers[i].hi) {
            fn = g_mock_bridge.handlers[i].fn;
            ud = g_mock_bridge.handlers[i].ud;
            break;
        }
    }
    pthread_mutex_unlock(&g_mock_bridge.mu);
    if (!fn) return 0;
    fn(conn_id, stream_id, port, ip, data, len, ud);
    return 1;
}

/* -------------------------------------------------------------------------
 * Test helpers
 * ------------------------------------------------------------------------- */

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static int call_rpc(const char *op, const char *json_arg, char *out, size_t out_cap, char *err, size_t err_cap) {
    hw_krunk_host_fn fn = NULL;
    void *ud = NULL;
    size_t best_len = 0;
    for (size_t i = 0; i < g_rpc_count; i++) {
        size_t plen = strlen(g_rpc_slots[i].prefix);
        if (strncmp(op, g_rpc_slots[i].prefix, plen) == 0 && plen >= best_len) {
            fn = g_rpc_slots[i].fn;
            ud = g_rpc_slots[i].ud;
            best_len = plen;
        }
    }
    if (!fn) {
        if (err && err_cap) snprintf(err, err_cap, "no handler for %s", op);
        return -1;
    }
    size_t out_len = 0;
    const uint8_t *arg_ptr = json_arg ? (const uint8_t *) json_arg : NULL;
    size_t arg_len = json_arg ? strlen(json_arg) : 0;
    int rc = fn(op, arg_ptr, arg_len, (uint8_t *) out, out_cap, &out_len, err, err_cap, ud);
    if (rc == 0 && out_len < out_cap) out[out_len] = '\0';
    return rc;
}

static void resp_init(hw_app_http_resp *r) {
    memset(r, 0, sizeof(*r));
    r->status = 200;
    r->body = r->inline_body;
    r->body_cap = HW_APP_INLINE_BODY - 1;
}

static void resp_free(hw_app_http_resp *r) {
    if (r->body && r->body != r->inline_body) free(r->body);
    r->body = NULL;
}

static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_enc_small(const uint8_t *in, size_t len, char *out) {
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t) in[i] << 16;
        if (i + 1 < len) v |= (uint32_t) in[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t) in[i + 2];
        out[j++] = k_b64[(v >> 18) & 63];
        out[j++] = k_b64[(v >> 12) & 63];
        out[j++] = (i + 1 < len) ? k_b64[(v >> 6) & 63] : '=';
        out[j++] = (i + 2 < len) ? k_b64[v & 63] : '=';
    }
    out[j] = '\0';
}

static const char *k_test_map =
    "{"
    "\"name\":\"hw_arena\","
    "\"spawns\":[[0,10,0],[20,10,0]],"
    "\"objects\":[{\"p\":[0,0,0],\"s\":[400,10,400]}]"
    "}";

int main(void) {
    const char *so_path =
#ifdef KN_HW_SO_PATH
        KN_HW_SO_PATH;
#else
        "./libkrunknative_hw.so";
#endif

    void *handle = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", so_path, dlerror());
        return 1;
    }
    CHECK(handle != NULL, "dlopen libkrunknative_hw.so succeeded");

    hw_app_module_entry_fn entry = NULL;
    *(void **) (&entry) = dlsym(handle, "hw_app_module_v1");
    CHECK(entry != NULL, "dlsym hw_app_module_v1 succeeded");
    if (!entry) return 1;

    const hw_app_module *mod = entry();
    CHECK(mod != NULL, "hw_app_module_v1 returned non-NULL");
    CHECK(mod->abi_version == HW_APP_ABI_VERSION, "module abi_version == 1");
    CHECK(mod->name && strcmp(mod->name, "krunknative") == 0, "module name == krunknative");
    CHECK(mod->default_mount_count == 1 && mod->default_mounts[0] && strcmp(mod->default_mounts[0], "/_kn/") == 0,
          "default mount is /_kn/");

    hw_app_host_ctx host;
    memset(&host, 0, sizeof(host));
    host.abi_version = HW_APP_ABI_VERSION;
    char err[256] = "";
    void *state = mod->init(&host, err, sizeof(err));
    CHECK(state != NULL, "module init() succeeded");
    CHECK(g_rpc_count == 4, "init() registered 4 RPC prefixes");

    /* 1. HTTP /_kn/health and passthrough */
    hw_app_http_req hreq;
    memset(&hreq, 0, sizeof(hreq));
    hreq.method = "GET";
    hreq.path = "/_kn/health";
    hw_app_http_resp hresp;
    resp_init(&hresp);
    int hrc = mod->on_http(state, &hreq, &hresp);
    CHECK(hrc == 1 && hresp.status == 200, "GET /_kn/health handled with 200");
    CHECK(hresp.body && strstr((const char *) hresp.body, "\"ok\":true") != NULL &&
          strstr((const char *) hresp.body, "\"lobbies\":0") != NULL,
          "GET /_kn/health reports ok:true and lobbies:0");
    resp_free(&hresp);

    hreq.path = "/not-krunk";
    resp_init(&hresp);
    CHECK(mod->on_http(state, &hreq, &hresp) == 0, "GET /not-krunk passes through");
    resp_free(&hresp);

    /* 2. Create TWO concurrent lobbies with ports 21015 and 21016 */
    char out[65536];
    cJSON *create_a = cJSON_CreateObject();
    cJSON_AddStringToObject(create_a, "id", "lobby-a");
    cJSON_AddStringToObject(create_a, "mapJson", k_test_map);
    cJSON_AddNumberToObject(create_a, "maxPlayers", 8);
    cJSON_AddNumberToObject(create_a, "tickRate", 60);
    cJSON_AddBoolToObject(create_a, "enableBots", 0);
    cJSON_AddNumberToObject(create_a, "port", 21015);
    char *req_a = cJSON_PrintUnformatted(create_a);
    cJSON_Delete(create_a);
    CHECK(call_rpc("lobby.create", req_a, out, sizeof(out), err, sizeof(err)) == 0, "lobby.create lobby-a succeeded");
    free(req_a);

    cJSON *create_b = cJSON_CreateObject();
    cJSON_AddStringToObject(create_b, "id", "lobby-b");
    cJSON_AddStringToObject(create_b, "mapJson", k_test_map);
    cJSON_AddNumberToObject(create_b, "maxPlayers", 8);
    cJSON_AddNumberToObject(create_b, "tickRate", 60);
    cJSON_AddBoolToObject(create_b, "enableBots", 0);
    cJSON_AddNumberToObject(create_b, "port", 21016);
    char *req_b = cJSON_PrintUnformatted(create_b);
    cJSON_Delete(create_b);
    CHECK(call_rpc("lobby.create", req_b, out, sizeof(out), err, sizeof(err)) == 0, "lobby.create lobby-b succeeded");
    free(req_b);

    CHECK(g_mock_bridge.handler_count == 2, "both lobby ports registered on hw_knet_bridge");

    /* Verify /_kn/health and lobby.list show 2 lobbies */
    hreq.path = "/_kn/health";
    resp_init(&hresp);
    CHECK(mod->on_http(state, &hreq, &hresp) == 1 && strstr((const char *) hresp.body, "\"lobbies\":2") != NULL,
          "GET /_kn/health reports lobbies:2");
    resp_free(&hresp);

    hreq.path = "/_kn/lobbies";
    resp_init(&hresp);
    CHECK(mod->on_http(state, &hreq, &hresp) == 1 &&
          strstr((const char *) hresp.body, "\"lobby-a\"") != NULL &&
          strstr((const char *) hresp.body, "\"lobby-b\"") != NULL,
          "GET /_kn/lobbies lists both lobbies");
    resp_free(&hresp);

    CHECK(call_rpc("lobby.list", "{}", out, sizeof(out), err, sizeof(err)) == 0, "lobby.list succeeded");
    cJSON *list_doc = cJSON_Parse(out);
    cJSON *lobbies_arr = list_doc ? cJSON_GetObjectItemCaseSensitive(list_doc, "lobbies") : NULL;
    CHECK(lobbies_arr && cJSON_GetArraySize(lobbies_arr) == 2, "lobby.list returns 2 lobbies");
    cJSON_Delete(list_doc);

    /* 3. Connect virtual client to lobby-a, send NET_PACKET_ENT, step, snapshot, teleport, setFlags */
    CHECK(call_rpc("knet.connect", "{\"id\":\"lobby-a\",\"remoteIp\":\"198.51.100.1\"}", out, sizeof(out), err,
                   sizeof(err)) == 0,
          "knet.connect on lobby-a succeeded");
    cJSON *conn_doc = cJSON_Parse(out);
    int fd_a = conn_doc ? cJSON_GetObjectItemCaseSensitive(conn_doc, "fd")->valueint : -1;
    cJSON_Delete(conn_doc);
    CHECK(fd_a >= 0, "knet.connect returned valid fd");

    /* Framed NET_PACKET_ENT (type=3, len=4, class_index=1) */
    uint8_t ent_frame[7] = { 3, 0, 4, 1, 0, 0, 0 };
    char ent_b64[32];
    b64_enc_small(ent_frame, sizeof(ent_frame), ent_b64);
    char push_req[256];
    snprintf(push_req, sizeof(push_req), "{\"id\":\"lobby-a\",\"fd\":%d,\"dataBase64\":\"%s\"}", fd_a, ent_b64);
    CHECK(call_rpc("knet.pushRx", push_req, out, sizeof(out), err, sizeof(err)) == 0, "knet.pushRx succeeded");

    for (int i = 0; i < 10; i++) {
        CHECK(call_rpc("lobby.step", "{\"id\":\"lobby-a\",\"dt\":0.0166667}", out, sizeof(out), err, sizeof(err)) == 0,
              "lobby.step lobby-a succeeded");
    }

    char pop_req[128];
    snprintf(pop_req, sizeof(pop_req), "{\"id\":\"lobby-a\",\"fd\":%d,\"maxBytes\":4096}", fd_a);
    CHECK(call_rpc("knet.popTx", pop_req, out, sizeof(out), err, sizeof(err)) == 0, "knet.popTx succeeded");
    cJSON *pop_doc = cJSON_Parse(out);
    int tx_len = pop_doc ? cJSON_GetObjectItemCaseSensitive(pop_doc, "len")->valueint : -1;
    cJSON_Delete(pop_doc);
    CHECK(tx_len > 0, "knet.popTx drained outbound server bytes");

    CHECK(call_rpc("lobby.snapshot", "{\"id\":\"lobby-a\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.snapshot lobby-a succeeded");
    cJSON *snap = cJSON_Parse(out);
    cJSON *players = snap ? cJSON_GetObjectItemCaseSensitive(snap, "players") : NULL;
    CHECK(players && cJSON_GetArraySize(players) == 1, "lobby-a snapshot has 1 player");
    int uid_a = (players && cJSON_GetArraySize(players) == 1)
                    ? cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(players, 0), "uid")->valueint
                    : -1;
    cJSON_Delete(snap);
    CHECK(uid_a >= 0, "player uid extracted from snapshot");

    char tp_req[256];
    snprintf(tp_req, sizeof(tp_req),
             "{\"id\":\"lobby-a\",\"uid\":%d,\"x\":42.5,\"y\":15.0,\"z\":-12.5,\"yaw\":1.25,\"pitch\":0.1}", uid_a);
    CHECK(call_rpc("player.teleport", tp_req, out, sizeof(out), err, sizeof(err)) == 0, "player.teleport succeeded");

    CHECK(call_rpc("lobby.snapshot", "{\"id\":\"lobby-a\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.snapshot after teleport succeeded");
    snap = cJSON_Parse(out);
    players = snap ? cJSON_GetObjectItemCaseSensitive(snap, "players") : NULL;
    cJSON *pos = (players && cJSON_GetArraySize(players) == 1)
                     ? cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(players, 0), "pos")
                     : NULL;
    CHECK(pos && fabs(cJSON_GetArrayItem(pos, 0)->valuedouble - 42.5) < 0.01 &&
          fabs(cJSON_GetArrayItem(pos, 2)->valuedouble - (-12.5)) < 0.01,
          "snapshot reflects teleported position");
    cJSON_Delete(snap);

    char fl_req[256];
    snprintf(fl_req, sizeof(fl_req),
             "{\"id\":\"lobby-a\",\"uid\":%d,\"noclip\":true,\"frozen\":true,\"lockShooting\":true}", uid_a);
    CHECK(call_rpc("player.setFlags", fl_req, out, sizeof(out), err, sizeof(err)) == 0, "player.setFlags succeeded");

    CHECK(call_rpc("lobby.registerWeapon",
                   "{\"id\":\"lobby-a\",\"weapon\":{\"id\":40,\"name\":\"TestFist\",\"kind\":\"melee\",\"damage\":35}}",
                   out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.registerWeapon succeeded");

    /* 4. Concurrent TLS isolation: ksEval different scripts on lobby-a and lobby-b */
    CHECK(call_rpc("lobby.ksEval",
                   "{\"id\":\"lobby-a\",\"source\":\"public action start() { GAME.HOST.emit(\\\"iso\\\", \\\"fromA\\\"); }\"}",
                   out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.ksEval on lobby-a succeeded");
    CHECK(call_rpc("lobby.ksEval",
                   "{\"id\":\"lobby-b\",\"source\":\"public action start() { GAME.HOST.emit(\\\"iso\\\", \\\"fromB\\\"); }\"}",
                   out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.ksEval on lobby-b succeeded");

    CHECK(call_rpc("lobby.drainEvents", "{\"id\":\"lobby-a\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.drainEvents on lobby-a succeeded");
    CHECK(strstr(out, "\"fromA\"") != NULL && strstr(out, "\"fromB\"") == NULL,
          "lobby-a events contain only fromA (TLS isolated)");

    CHECK(call_rpc("lobby.drainEvents", "{\"id\":\"lobby-b\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.drainEvents on lobby-b succeeded");
    CHECK(strstr(out, "\"fromB\"") != NULL && strstr(out, "\"fromA\"") == NULL,
          "lobby-b events contain only fromB (TLS isolated)");

    /* 5. Disconnect client on lobby-a */
    char disc_req[128];
    snprintf(disc_req, sizeof(disc_req), "{\"id\":\"lobby-a\",\"fd\":%d}", fd_a);
    CHECK(call_rpc("knet.disconnect", disc_req, out, sizeof(out), err, sizeof(err)) == 0,
          "knet.disconnect succeeded");
    CHECK(call_rpc("lobby.step", "{\"id\":\"lobby-a\",\"dt\":0.0166667}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.step after disconnect succeeded");

    /* 6. ks.compileBytecode + ks.verifyBytecode + lobby.ksLoadBytecode */
    const char *compile_req =
        "{\"source\":\"public action start() { GAME.HOST.emit(\\\"bc\\\", \\\"signed_ok\\\"); }\","
        "\"side\":1,\"hmacKey\":\"supersecret\",\"scrambleSeed\":1337}";
    CHECK(call_rpc("ks.compileBytecode", compile_req, out, sizeof(out), err, sizeof(err)) == 0,
          "ks.compileBytecode succeeded");
    cJSON *bc_doc = cJSON_Parse(out);
    const char *bc_b64 = bc_doc ? cJSON_GetObjectItemCaseSensitive(bc_doc, "bytecodeBase64")->valuestring : NULL;
    int bc_len = bc_doc ? cJSON_GetObjectItemCaseSensitive(bc_doc, "len")->valueint : 0;
    CHECK(bc_b64 != NULL && bc_len > 0, "ks.compileBytecode returned non-empty base64 bytecode");

    if (bc_b64) {
        cJSON *ver_ok = cJSON_CreateObject();
        cJSON_AddStringToObject(ver_ok, "bytecodeBase64", bc_b64);
        cJSON_AddStringToObject(ver_ok, "hmacKey", "supersecret");
        char *ver_ok_str = cJSON_PrintUnformatted(ver_ok);
        cJSON_Delete(ver_ok);
        CHECK(call_rpc("ks.verifyBytecode", ver_ok_str, out, sizeof(out), err, sizeof(err)) == 0 &&
              strstr(out, "\"ok\":true") != NULL,
              "ks.verifyBytecode accepts valid HMAC");
        free(ver_ok_str);

        cJSON *ver_bad = cJSON_CreateObject();
        cJSON_AddStringToObject(ver_bad, "bytecodeBase64", bc_b64);
        cJSON_AddStringToObject(ver_bad, "hmacKey", "wrongkey");
        char *ver_bad_str = cJSON_PrintUnformatted(ver_bad);
        cJSON_Delete(ver_bad);
        CHECK(call_rpc("ks.verifyBytecode", ver_bad_str, out, sizeof(out), err, sizeof(err)) == 0 &&
              strstr(out, "\"ok\":false") != NULL,
              "ks.verifyBytecode rejects wrong HMAC");
        free(ver_bad_str);

        cJSON *load_req = cJSON_CreateObject();
        cJSON_AddStringToObject(load_req, "id", "lobby-b");
        cJSON_AddStringToObject(load_req, "bytecodeBase64", bc_b64);
        cJSON_AddStringToObject(load_req, "hmacKey", "supersecret");
        char *load_str = cJSON_PrintUnformatted(load_req);
        cJSON_Delete(load_req);
        CHECK(call_rpc("lobby.ksLoadBytecode", load_str, out, sizeof(out), err, sizeof(err)) == 0,
              "lobby.ksLoadBytecode succeeded on lobby-b");
        free(load_str);

        CHECK(call_rpc("lobby.drainEvents", "{\"id\":\"lobby-b\"}", out, sizeof(out), err, sizeof(err)) == 0 &&
              strstr(out, "\"signed_ok\"") != NULL,
              "lobby.ksLoadBytecode executed start() and emitted signed_ok");
    }
    cJSON_Delete(bc_doc);

    /* 7. Zero-copy hw_knet_bridge datagram dispatch + send_to_conn flush */
    CHECK(mock_bridge_dispatch(4242, 7, 21015, "203.0.113.9", ent_frame, sizeof(ent_frame)) == 1,
          "hw_knet_bridge dispatched datagram to lobby-a port 21015");
    for (int i = 0; i < 5; i++) {
        CHECK(call_rpc("lobby.step", "{\"id\":\"lobby-a\",\"dt\":0.0166667}", out, sizeof(out), err, sizeof(err)) == 0,
              "lobby.step flushed bridge TX");
    }
    pthread_mutex_lock(&g_tx_mu);
    int tx_calls = g_tx_calls;
    size_t tx_bytes = g_tx_bytes;
    uint64_t tx_conn = g_tx_last_conn;
    uint32_t tx_stream = g_tx_last_stream;
    pthread_mutex_unlock(&g_tx_mu);
    CHECK(tx_calls > 0 && tx_bytes > 0 && tx_conn == 4242 && tx_stream == 7,
          "hw_knet_bridge_send_to_conn received server->client packets for conn 4242 stream 7");

    /* 8. Destroy lobby-b explicitly, then destroy module cleanly */
    CHECK(call_rpc("lobby.destroy", "{\"id\":\"lobby-b\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.destroy lobby-b succeeded");
    CHECK(g_mock_bridge.handler_count == 1, "lobby-b port unregistered on lobby.destroy");

    mod->destroy(state);
    CHECK(g_rpc_count == 0, "destroy() unregistered all 4 RPC prefixes");
    CHECK(g_mock_bridge.handler_count == 0, "destroy() unregistered all remaining knet bridge ports");

    dlclose(handle);

    printf("kn_holywisp_test: %d/%d checks passed\n", g_checks - g_fails, g_checks);
    return g_fails == 0 ? 0 : 1;
}
