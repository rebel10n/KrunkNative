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
#include <sys/stat.h>
#include <unistd.h>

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

static const char *resp_find_header(const hw_app_http_resp *r, const char *name) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i < r->extra_header_count; i++) {
        const char *line = r->extra_headers[i];
        if (strncasecmp(line, name, nlen) == 0 && line[nlen] == ':') {
            const char *v = line + nlen + 1;
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
    }
    return NULL;
}

static int write_fixture(const char *path, const void *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;
    size_t nw = len > 0 ? fwrite(data, 1, len, fp) : 0;
    fclose(fp);
    return nw == len;
}

static int count_file_lines(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    int lines = 0;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) {
        if (buf[0] != '\n' && buf[0] != '\0') lines++;
    }
    fclose(fp);
    return lines;
}

static void cleanup_fixture_dir(const char *dir, const char *cc_raw_name) {
    char p[1024];
    if (cc_raw_name && *cc_raw_name) {
        snprintf(p, sizeof(p), "%s/cc/%s", dir, cc_raw_name);
        unlink(p);
    }
    snprintf(p, sizeof(p), "%s/cc", dir);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/cc_checksums.txt", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/loader/abc_123/manifest.json", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/loader/abc_123/keystream.bin", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/loader/abc_123/source.js", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/loader/abc_123", dir);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/loader/current.json", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/loader", dir);
    rmdir(p);
    snprintf(p, sizeof(p), "%s/sketch.user.js", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/game.min.js", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/game.debug.js", dir);
    unlink(p);
    snprintf(p, sizeof(p), "%s/game.deob.js", dir);
    unlink(p);
    rmdir(dir);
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
    CHECK(mod->default_mount_count == 0,
          "default_mount_count == 0 so root-level /game.min.js and /source.js reach kn_hw_on_http");
    CHECK(mod->on_reload != NULL, "module exports on_reload hook");

    /* Prepare temp krunkbox bin_dir fixture */
    char tmp_dir[] = "/tmp/kn_krunkbox_test_XXXXXX";
    CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp for krunkbox bin_dir succeeded");
    char fpath[1024];
    snprintf(fpath, sizeof(fpath), "%s/loader", tmp_dir);
    CHECK(mkdir(fpath, 0755) == 0, "mkdir loader");
    snprintf(fpath, sizeof(fpath), "%s/loader/abc_123", tmp_dir);
    CHECK(mkdir(fpath, 0755) == 0, "mkdir loader/abc_123");

    const char *sketch_v1 =
        "// ==UserScript==\n"
        "// @name Sketch\n"
        "// @version 2.4.1\n"
        "// ==/UserScript==\n"
        "console.log('sketch 2.4.1');\n";
    const char *game_min = "/* min */console.log('min');";
    const char *game_debug = "/* debug */console.log('debug');";
    const char *game_deob = "/* deob */console.log('deob');";
    const char *loader_cur = "{\"build\":\"abc_123\"}";
    const char *loader_man = "{\"files\":[\"keystream.bin\",\"source.js\"]}";
    const uint8_t loader_ks[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04 };
    const char *loader_src = "window.__loader=1;";

    snprintf(fpath, sizeof(fpath), "%s/sketch.user.js", tmp_dir);
    CHECK(write_fixture(fpath, sketch_v1, strlen(sketch_v1)), "write sketch.user.js");
    snprintf(fpath, sizeof(fpath), "%s/game.min.js", tmp_dir);
    CHECK(write_fixture(fpath, game_min, strlen(game_min)), "write game.min.js");
    snprintf(fpath, sizeof(fpath), "%s/game.debug.js", tmp_dir);
    CHECK(write_fixture(fpath, game_debug, strlen(game_debug)), "write game.debug.js");
    snprintf(fpath, sizeof(fpath), "%s/game.deob.js", tmp_dir);
    CHECK(write_fixture(fpath, game_deob, strlen(game_deob)), "write game.deob.js");
    snprintf(fpath, sizeof(fpath), "%s/loader/current.json", tmp_dir);
    CHECK(write_fixture(fpath, loader_cur, strlen(loader_cur)), "write loader/current.json");
    snprintf(fpath, sizeof(fpath), "%s/loader/abc_123/manifest.json", tmp_dir);
    CHECK(write_fixture(fpath, loader_man, strlen(loader_man)), "write loader/abc_123/manifest.json");
    snprintf(fpath, sizeof(fpath), "%s/loader/abc_123/keystream.bin", tmp_dir);
    CHECK(write_fixture(fpath, loader_ks, sizeof(loader_ks)), "write loader/abc_123/keystream.bin");
    snprintf(fpath, sizeof(fpath), "%s/loader/abc_123/source.js", tmp_dir);
    CHECK(write_fixture(fpath, loader_src, strlen(loader_src)), "write loader/abc_123/source.js");

    hw_app_host_ctx host;
    memset(&host, 0, sizeof(host));
    host.abi_version = HW_APP_ABI_VERSION;
    host.arg = tmp_dir;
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

    /* 8. Krunkbox HTTP routes (CORS, /auth, /sketchVersion, /sketch.user.js, /game*, /loader*, /cc, reload) */
    char cc_raw_name[64] = "";
    {
        /* 8a. OPTIONS /beta/auth -> 204 + CORS headers */
        hw_app_http_req kreq;
        hw_app_http_resp kresp;
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "OPTIONS";
        kreq.path = "/beta/auth";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 204, "OPTIONS /beta/auth -> 204");
        const char *acao = resp_find_header(&kresp, "Access-Control-Allow-Origin");
        const char *acapn = resp_find_header(&kresp, "Access-Control-Allow-Private-Network");
        CHECK(acao && strcmp(acao, "*") == 0, "OPTIONS /beta/auth sets Access-Control-Allow-Origin: *");
        CHECK(acapn && strcmp(acapn, "true") == 0, "OPTIONS /beta/auth sets Access-Control-Allow-Private-Network: true");
        resp_free(&kresp);

        /* 8b. GET /beta/auth and GET /auth -> 200 JSON */
        kreq.method = "GET";
        kreq.path = "/beta/auth";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "GET /beta/auth -> 200");
        CHECK(kresp.body && strstr((const char *) kresp.body, "\"ok\":true") != NULL &&
              strstr((const char *) kresp.body, "\"userID\":\"bruh\"") != NULL &&
              strstr((const char *) kresp.body, "\"spoofedIP\":\"73.250.99.3\"") != NULL,
              "GET /beta/auth returns expected JSON payload");
        resp_free(&kresp);

        kreq.path = "/auth";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "GET /auth (unprefixed) -> 200");
        resp_free(&kresp);

        /* 8c. POST /beta/sketchVersion (older, same, prerelease, invalid JSON) */
        const char *sv_old = "{\"currentVersion\":\"2.3.0\"}";
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "POST";
        kreq.path = "/beta/sketchVersion";
        kreq.body = (const uint8_t *) sv_old;
        kreq.body_len = strlen(sv_old);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "POST /beta/sketchVersion (2.3.0) -> 200");
        cJSON *sv_doc = cJSON_Parse((const char *) kresp.body);
        CHECK(sv_doc && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sv_doc, "outdated")) &&
              strcmp(cJSON_GetObjectItemCaseSensitive(sv_doc, "latestVersion")->valuestring, "2.4.1") == 0 &&
              cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sv_doc, "sketchUpdated")) &&
              strncmp(cJSON_GetObjectItemCaseSensitive(sv_doc, "updateURL")->valuestring, "sketch.user.js?", 15) == 0,
              "POST /beta/sketchVersion marks 2.3.0 as outdated vs 2.4.1");
        cJSON_Delete(sv_doc);
        resp_free(&kresp);

        const char *sv_same = "{\"currentVersion\":\"2.4.1\"}";
        kreq.body = (const uint8_t *) sv_same;
        kreq.body_len = strlen(sv_same);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "POST /beta/sketchVersion (2.4.1) -> 200");
        sv_doc = cJSON_Parse((const char *) kresp.body);
        CHECK(sv_doc && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(sv_doc, "outdated")),
              "POST /beta/sketchVersion marks 2.4.1 as up-to-date");
        cJSON_Delete(sv_doc);
        resp_free(&kresp);

        const char *sv_pre = "{\"currentVersion\":\"2.4.1-beta.1\"}";
        kreq.body = (const uint8_t *) sv_pre;
        kreq.body_len = strlen(sv_pre);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "POST /beta/sketchVersion (prerelease) -> 200");
        sv_doc = cJSON_Parse((const char *) kresp.body);
        CHECK(sv_doc && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sv_doc, "outdated")),
              "POST /beta/sketchVersion marks 2.4.1-beta.1 as older than 2.4.1");
        cJSON_Delete(sv_doc);
        resp_free(&kresp);

        const char *sv_bad = "{not-valid-json";
        kreq.body = (const uint8_t *) sv_bad;
        kreq.body_len = strlen(sv_bad);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 400,
              "POST /beta/sketchVersion rejects invalid JSON with 400");
        resp_free(&kresp);

        /* 8d. GET / HEAD /beta/sketch.user.js + ETag + If-None-Match 304 */
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "GET";
        kreq.path = "/beta/sketch.user.js";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "GET /beta/sketch.user.js -> 200");
        CHECK(kresp.body_len == strlen(sketch_v1) && memcmp(kresp.body, sketch_v1, kresp.body_len) == 0,
              "GET /beta/sketch.user.js returns exact script body");
        const char *sk_disp = resp_find_header(&kresp, "Content-Disposition");
        const char *sk_etag_ptr = resp_find_header(&kresp, "ETag");
        CHECK(sk_disp && strstr(sk_disp, "attachment; filename=\"sketch.user.js\"") != NULL,
              "GET /beta/sketch.user.js sets Content-Disposition");
        CHECK(sk_etag_ptr && strlen(sk_etag_ptr) == 130, "GET /beta/sketch.user.js sets quoted 128-hex SHA-512 ETag");
        char sk_etag[256] = "";
        if (sk_etag_ptr) snprintf(sk_etag, sizeof(sk_etag), "%s", sk_etag_ptr);
        resp_free(&kresp);

        hw_app_header inm_hdr = { "If-None-Match", sk_etag };
        kreq.headers = &inm_hdr;
        kreq.header_count = 1;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 304 && kresp.body_len == 0,
              "GET /beta/sketch.user.js with matching If-None-Match -> 304");
        resp_free(&kresp);

        kreq.method = "HEAD";
        kreq.headers = NULL;
        kreq.header_count = 0;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 && kresp.body_len == 0,
              "HEAD /beta/sketch.user.js -> 200 empty body");
        resp_free(&kresp);

        /* 8e. Game bundles: /beta/game.min.js?v=123, /beta/game.debug.js, /beta/game?type=deob, /source.js */
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "GET";
        kreq.path = "/beta/game.min.js";
        kreq.query = "v=123";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "GET /beta/game.min.js?v=123 -> 200");
        CHECK(kresp.body_len == strlen(game_min) && memcmp(kresp.body, game_min, kresp.body_len) == 0,
              "GET /beta/game.min.js?v=123 returns min bundle");
        const char *gm_cc = resp_find_header(&kresp, "Cache-Control");
        const char *gm_corp = resp_find_header(&kresp, "Cross-Origin-Resource-Policy");
        const char *gm_etag_ptr = resp_find_header(&kresp, "ETag");
        const char *gm_lm_ptr = resp_find_header(&kresp, "Last-Modified");
        CHECK(gm_cc && strstr(gm_cc, "immutable") != NULL, "GET /beta/game.min.js?v=123 sets immutable Cache-Control");
        CHECK(gm_corp && strcmp(gm_corp, "cross-origin") == 0, "GET /beta/game.min.js sets CORP: cross-origin");
        CHECK(gm_etag_ptr != NULL && gm_lm_ptr != NULL, "GET /beta/game.min.js sets ETag and Last-Modified");
        char gm_etag_weak[300] = "";
        char gm_lm[128] = "";
        if (gm_etag_ptr) snprintf(gm_etag_weak, sizeof(gm_etag_weak), "\"other\", W/%s", gm_etag_ptr);
        if (gm_lm_ptr) snprintf(gm_lm, sizeof(gm_lm), "%s", gm_lm_ptr);
        resp_free(&kresp);

        hw_app_header gm_inm = { "If-None-Match", gm_etag_weak };
        kreq.headers = &gm_inm;
        kreq.header_count = 1;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 304,
              "GET /beta/game.min.js with weak/comma If-None-Match -> 304");
        resp_free(&kresp);

        hw_app_header gm_ims = { "If-Modified-Since", gm_lm };
        kreq.headers = &gm_ims;
        kreq.header_count = 1;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 304,
              "GET /beta/game.min.js with If-Modified-Since -> 304");
        resp_free(&kresp);

        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "GET";
        kreq.path = "/beta/game.debug.js";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              kresp.body_len == strlen(game_debug) && memcmp(kresp.body, game_debug, kresp.body_len) == 0,
              "GET /beta/game.debug.js returns debug bundle");
        resp_free(&kresp);

        kreq.path = "/beta/game";
        kreq.query = "type=deob";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              kresp.body_len == strlen(game_deob) && memcmp(kresp.body, game_deob, kresp.body_len) == 0,
              "GET /beta/game?type=deob returns deob bundle");
        resp_free(&kresp);

        kreq.path = "/source.js";
        kreq.query = NULL;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              kresp.body_len == strlen(game_min) && memcmp(kresp.body, game_min, kresp.body_len) == 0,
              "GET /source.js returns min bundle");
        resp_free(&kresp);

        /* 8f. Loader routes + traversal rejection */
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "GET";
        kreq.path = "/beta/loader/current.json";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              strstr((const char *) kresp.body, "abc_123") != NULL,
              "GET /beta/loader/current.json returns manifest JSON");
        resp_free(&kresp);

        kreq.path = "/beta/loader/abc_123/keystream.bin";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              kresp.body_len == sizeof(loader_ks) && memcmp(kresp.body, loader_ks, sizeof(loader_ks)) == 0,
              "GET /beta/loader/abc_123/keystream.bin returns exact binary bytes");
        const char *ks_cc = resp_find_header(&kresp, "Cache-Control");
        const char *ks_etag_ptr = resp_find_header(&kresp, "ETag");
        CHECK(ks_cc && strstr(ks_cc, "immutable") != NULL, "loader build artifact sets immutable Cache-Control");
        CHECK(ks_etag_ptr && strlen(ks_etag_ptr) == 66, "loader build artifact sets quoted 64-hex SHA-256 ETag");
        char ks_etag[128] = "";
        if (ks_etag_ptr) snprintf(ks_etag, sizeof(ks_etag), "%s", ks_etag_ptr);
        resp_free(&kresp);

        hw_app_header ks_inm = { "If-None-Match", ks_etag };
        kreq.headers = &ks_inm;
        kreq.header_count = 1;
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 304,
              "GET /beta/loader/abc_123/keystream.bin with If-None-Match -> 304");
        resp_free(&kresp);

        kreq.headers = NULL;
        kreq.header_count = 0;
        kreq.path = "/beta/loader/../etc/passwd";
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 404,
              "GET /beta/loader/../etc/passwd rejected with 404");
        resp_free(&kresp);

        /* 8g. POST /beta/cc deduplication and disk persistence */
        const char *cc_payload = "function check(){return 42;}";
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "POST";
        kreq.path = "/beta/cc";
        kreq.body = (const uint8_t *) cc_payload;
        kreq.body_len = strlen(cc_payload);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200 &&
              kresp.body_len == strlen(cc_payload) && memcmp(kresp.body, cc_payload, kresp.body_len) == 0,
              "POST /beta/cc echoes request body");
        resp_free(&kresp);

        snprintf(fpath, sizeof(fpath), "%s/cc_checksums.txt", tmp_dir);
        CHECK(count_file_lines(fpath) == 1, "POST /beta/cc wrote 1 checksum to cc_checksums.txt");
        FILE *cfp = fopen(fpath, "r");
        char first_hex[160] = "";
        if (cfp) {
            if (fgets(first_hex, sizeof(first_hex), cfp)) {
                size_t hl = strlen(first_hex);
                while (hl > 0 && (first_hex[hl - 1] == '\n' || first_hex[hl - 1] == '\r')) first_hex[--hl] = '\0';
            }
            fclose(cfp);
        }
        CHECK(strlen(first_hex) == 128, "cc_checksums.txt contains 128-hex SHA-512");
        snprintf(cc_raw_name, sizeof(cc_raw_name), "cc_%.12s.raw.js", first_hex);
        snprintf(fpath, sizeof(fpath), "%s/cc/%s", tmp_dir, cc_raw_name);
        struct stat cc_st;
        CHECK(stat(fpath, &cc_st) == 0 && (size_t) cc_st.st_size == strlen(cc_payload),
              "POST /beta/cc wrote cc/cc_<12hex>.raw.js with exact payload size");

        /* Second identical POST /beta/cc is deduped */
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200, "second POST /beta/cc -> 200");
        resp_free(&kresp);
        snprintf(fpath, sizeof(fpath), "%s/cc_checksums.txt", tmp_dir);
        CHECK(count_file_lines(fpath) == 1, "second identical POST /beta/cc deduped (still 1 line)");

        /* 8h. on_reload() picks up updated sketch.user.js version */
        const char *sketch_v2 =
            "// ==UserScript==\n"
            "// @name Sketch\n"
            "// @version 2.5.0\n"
            "// ==/UserScript==\n"
            "console.log('sketch 2.5.0');\n";
        snprintf(fpath, sizeof(fpath), "%s/sketch.user.js", tmp_dir);
        CHECK(write_fixture(fpath, sketch_v2, strlen(sketch_v2)), "overwrite sketch.user.js with 2.5.0");
        CHECK(mod->on_reload(state, err, sizeof(err)) == 0, "mod->on_reload() succeeded");

        memset(&kreq, 0, sizeof(kreq));
        kreq.method = "POST";
        kreq.path = "/beta/sketchVersion";
        kreq.body = (const uint8_t *) sv_same; /* 2.4.1 */
        kreq.body_len = strlen(sv_same);
        resp_init(&kresp);
        CHECK(mod->on_http(state, &kreq, &kresp) == 1 && kresp.status == 200,
              "POST /beta/sketchVersion after on_reload -> 200");
        sv_doc = cJSON_Parse((const char *) kresp.body);
        CHECK(sv_doc && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sv_doc, "outdated")) &&
              strcmp(cJSON_GetObjectItemCaseSensitive(sv_doc, "latestVersion")->valuestring, "2.5.0") == 0,
              "on_reload() updated latestVersion to 2.5.0 and marked 2.4.1 outdated");
        cJSON_Delete(sv_doc);
        resp_free(&kresp);
    }

    /* 8i. Direct exported hw_krunk_host_call symbol for sibling RTLD_LOCAL modules (e.g. libhw_kewl.so) */
    {
        typedef int (*fn_direct_call)(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                                      size_t *out_len, char *err, size_t err_cap);
        fn_direct_call direct_call = NULL;
        *(void **) (&direct_call) = dlsym(handle, "hw_krunk_host_call");
        CHECK(direct_call != NULL, "dlsym hw_krunk_host_call succeeded");
        if (direct_call) {
            uint8_t d_out[4096];
            size_t d_out_len = 0;
            char d_err[256] = { 0 };
            const char *arg = "{}";
            int rc = direct_call("lobby.list", (const uint8_t *) arg, strlen(arg), d_out, sizeof(d_out) - 1, &d_out_len,
                                 d_err, sizeof(d_err));
            d_out[d_out_len] = '\0';
            CHECK(rc == 0 && strstr((const char *) d_out, "\"lobbies\"") != NULL,
                  "direct hw_krunk_host_call(lobby.list) succeeded");
        }
    }

    /* 8j. Deep health probe hw_app_health_v1 for holywisp libs / hw_libs_health */
    {
        typedef int (*fn_health)(void *state, char *detail, size_t detail_cap);
        fn_health health_fn = NULL;
        *(void **) (&health_fn) = dlsym(handle, "hw_app_health_v1");
        CHECK(health_fn != NULL, "dlsym hw_app_health_v1 succeeded");
        if (health_fn) {
            char detail[256] = { 0 };
            int hrc = health_fn(state, detail, sizeof(detail));
            CHECK(hrc == 0 && strstr(detail, "\"ok\":true") != NULL && strstr(detail, "\"krunkbox\":true") != NULL,
                  "hw_app_health_v1 reports healthy with lobbies and krunkbox");
        }
    }

    /* 9. Destroy lobby-b explicitly, then destroy module cleanly */
    CHECK(call_rpc("lobby.destroy", "{\"id\":\"lobby-b\"}", out, sizeof(out), err, sizeof(err)) == 0,
          "lobby.destroy lobby-b succeeded");
    CHECK(g_mock_bridge.handler_count == 1, "lobby-b port unregistered on lobby.destroy");

    mod->destroy(state);
    CHECK(g_rpc_count == 0, "destroy() unregistered all 4 RPC prefixes");
    CHECK(g_mock_bridge.handler_count == 0, "destroy() unregistered all remaining knet bridge ports");

    dlclose(handle);
    cleanup_fixture_dir(tmp_dir, cc_raw_name);

    printf("kn_holywisp_test: %d/%d checks passed\n", g_checks - g_fails, g_checks);
    return g_fails == 0 ? 0 : 1;
}
