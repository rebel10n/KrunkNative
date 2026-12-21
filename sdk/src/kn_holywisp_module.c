#define _GNU_SOURCE

#include <kn_sdk.h>
#include <kn_krunkbox.h>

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
 * Local holyWisp ABI v1 definitions (byte-for-byte match with:
 *   - holyWisp/include/holywisp/app.h
 *   - holyWisp/include/holywisp/js_runtime.h
 *   - holyWisp/src/server/knet_bridge.h
 * Defined locally so KrunkNative builds without holyWisp on the include path.
 * ------------------------------------------------------------------------- */

#define HW_APP_ABI_VERSION  1U
#define HW_APP_MAX_MODULES  32
#define HW_APP_MAX_MOUNTS   16
#define HW_APP_MAX_HEADERS  32
#define HW_APP_MAX_HDR_LINE 1024
#define HW_APP_INLINE_BODY  512

typedef void (*hw_app_redis_pubsub_cb)(const char *channel, const char *msg, size_t msg_len, void *ud);

typedef struct hw_app_redis_ops {
    int (*hmget)(void *impl, const char *key, const char *const *fields, size_t field_count, char **vals_out,
                 size_t *lens_out);
    int (*get)(void *impl, const char *key, char **val_out, size_t *len_out);
    int (*set)(void *impl, const char *key, const void *val, size_t len, uint64_t ttl_ms);
    int (*del)(void *impl, const char *key);
    int (*publish)(void *impl, const char *channel, const void *msg, size_t len);
    int (*subscribe)(void *impl, const char *channel, hw_app_redis_pubsub_cb cb, void *ud, void **sub_out);
    void (*unsubscribe)(void *impl, void *sub);
    void (*destroy)(void *impl);
} hw_app_redis_ops;

typedef struct hw_app_redis {
    void *impl;
    const hw_app_redis_ops *ops;
    int owns_impl;
} hw_app_redis;

typedef struct hw_app_pg_row {
    char **cols;
    size_t col_count;
} hw_app_pg_row;

typedef struct hw_app_pg_result {
    hw_app_pg_row *rows;
    size_t row_count;
    size_t col_count;
    char err[256];
} hw_app_pg_result;

typedef struct hw_app_pg_ops {
    int (*exec_params)(void *impl, const char *sql, int nparams, const char *const *params, hw_app_pg_result *out);
    void (*stats)(void *impl, size_t *active_out, size_t *idle_out, size_t *max_out);
    void (*destroy)(void *impl);
} hw_app_pg_ops;

typedef struct hw_app_pg_pool {
    void *impl;
    const hw_app_pg_ops *ops;
    int owns_impl;
} hw_app_pg_pool;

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

enum hw_app_ws_opcode {
    HW_APP_WS_OPEN = 0,
    HW_APP_WS_TEXT = 1,
    HW_APP_WS_BINARY = 2,
    HW_APP_WS_CLOSE = 8,
    HW_APP_WS_PING = 9,
    HW_APP_WS_PONG = 10
};

typedef struct hw_app_ws_frame {
    enum hw_app_ws_opcode opcode;
    const uint8_t *data;
    size_t len;
} hw_app_ws_frame;

typedef struct hw_app_ws_conn hw_app_ws_conn;

typedef int (*hw_app_ws_send_fn)(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len);
typedef void (*hw_app_ws_close_fn)(hw_app_ws_conn *conn, uint16_t code, const char *reason);

struct hw_app_ws_conn {
    uint64_t conn_id;
    const char *path;
    const char *query;
    const char *client_ip;
    const char *bearer_token;
    const char *license_hdr;
    hw_app_ws_send_fn send;
    hw_app_ws_close_fn close;
    void *transport_ud;
    void *app_ud;
};

typedef struct hw_app_host_ctx {
    uint32_t abi_version;
    hw_app_redis *redis;
    hw_app_pg_pool *pg;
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
    int (*on_ws)(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame);
    int (*allow_domain)(void *state, const char *domain);
    int (*on_reload)(void *state, char *err, size_t err_cap);
    void (*destroy)(void *state);
} hw_app_module;

typedef int (*hw_krunk_host_fn)(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                                size_t *out_len, char *err, size_t err_cap, void *ud);

typedef struct hw_knet_bridge hw_knet_bridge;

typedef void (*hw_knet_local_udp_fn)(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                                     const uint8_t *data, size_t len, void *ud);

/* Host symbols resolved dynamically via dlsym(RTLD_DEFAULT, ...). */
typedef int (*fn_hw_krunk_host_register)(const char *op_prefix, hw_krunk_host_fn fn, void *ud);
typedef int (*fn_hw_krunk_host_unregister)(const char *op_prefix, hw_krunk_host_fn fn);
typedef hw_knet_bridge *(*fn_hw_knet_bridge_global)(void);
typedef int (*fn_hw_knet_bridge_register)(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn,
                                          void *ud);
typedef int (*fn_hw_knet_bridge_unregister)(hw_knet_bridge *b, uint16_t lo, uint16_t hi, hw_knet_local_udp_fn fn);
typedef int (*fn_hw_knet_bridge_send_to_conn)(uint64_t conn_id, uint32_t stream_id, const uint8_t *data, size_t len);

/* -------------------------------------------------------------------------
 * Constants & internal data structures
 * ------------------------------------------------------------------------- */

#define KN_HW_MAX_LOBBIES    64
#define KN_HW_ID_MAX         64
#define KN_HW_KNET_PORT_MIN  21015
#define KN_HW_KNET_PORT_MAX  21064
#define KN_HW_MAX_KNET_CONNS KN_SDK_MAX_CLIENTS

static const char *const k_rpc_prefixes[] = {
    "lobby.",
    "player.",
    "knet.",
    "ks.",
};
#define KN_HW_RPC_PREFIX_COUNT (sizeof(k_rpc_prefixes) / sizeof(k_rpc_prefixes[0]))

typedef enum {
    KN_CMD_STOP = 0,
    KN_CMD_SNAPSHOT,
    KN_CMD_STEP,
    KN_CMD_DRAIN_EVENTS,
    KN_CMD_REGISTER_WEAPON,
    KN_CMD_KS_EVAL,
    KN_CMD_KS_LOAD_BYTECODE,
    KN_CMD_KS_CALL,
    KN_CMD_TELEPORT,
    KN_CMD_SET_FLAGS,
    KN_CMD_EMIT_EVENT,
    KN_CMD_KNET_CONNECT,
    KN_CMD_KNET_DISCONNECT,
    KN_CMD_KNET_PUSH_RX,
    KN_CMD_KNET_POP_TX,
    KN_CMD_KNET_BRIDGE_RX,
} KnHwCmdKind;

typedef struct KnHwCmd {
    KnHwCmdKind kind;
    const cJSON *req_json;

    /* For KN_CMD_KNET_BRIDGE_RX */
    uint64_t conn_id;
    uint32_t stream_id;
    const char *client_ip;
    const uint8_t *rx_data;
    size_t rx_len;

    /* Output */
    int status; /* 0 on success, -1 on error */
    char *resp_json;
    char err[256];

    /* Synchronization */
    pthread_mutex_t done_mu;
    pthread_cond_t done_cv;
    int done;

    struct KnHwCmd *next;
} KnHwCmd;

typedef struct {
    int used;
    uint64_t conn_id;
    uint32_t stream_id;
    int fd;
} KnHwKnetConn;

typedef struct KnHwState KnHwState;

typedef struct KnHwLobby {
    char id[KN_HW_ID_MAX];
    uint16_t port;
    KnHwState *state;

    /* Creation config copied for the worker thread */
    char *map_json;
    size_t map_json_len;
    int mode_id;
    int max_players;
    int tick_rate;
    int enable_bots;

    /* Thread startup handshake */
    pthread_mutex_t start_mu;
    pthread_cond_t start_cv;
    int start_done;
    int start_ok;
    char start_err[256];

    /* Command queue */
    pthread_mutex_t q_mu;
    pthread_cond_t q_cv;
    KnHwCmd *q_head;
    KnHwCmd *q_tail;
    int stopping;

    /* Cached counts updated by the lobby thread, read under q_mu */
    int cached_players;
    int cached_clients;

    /* Active knet bridge connections owned by the lobby thread */
    KnHwKnetConn knet_conns[KN_HW_MAX_KNET_CONNS];

    /* Reference count (protected by state->mu) */
    int refcount;

    pthread_t thread;
    int thread_started;
} KnHwLobby;

struct KnHwState {
    pthread_mutex_t mu;
    KnHwLobby *lobbies[KN_HW_MAX_LOBBIES];

    fn_hw_krunk_host_register host_register;
    fn_hw_krunk_host_unregister host_unregister;
    fn_hw_knet_bridge_global bridge_global;
    fn_hw_knet_bridge_register bridge_register;
    fn_hw_knet_bridge_unregister bridge_unregister;
    fn_hw_knet_bridge_send_to_conn bridge_send_to_conn;

    int rpc_registered;

    KnKrunkbox *krunkbox;
    uint64_t (*now_ms)(void *clock_ud);
    void *clock_ud;
};

/* -------------------------------------------------------------------------
 * Helpers: HTTP response, Base64, JSON
 * ------------------------------------------------------------------------- */

static int kn_hw_resp_set_body(hw_app_http_resp *resp, const void *data, size_t len) {
    if (!resp || (!data && len > 0)) return -1;
    if (len < HW_APP_INLINE_BODY && (!resp->body || resp->body == resp->inline_body)) {
        resp->body = resp->inline_body;
        resp->body_cap = HW_APP_INLINE_BODY - 1;
        if (len > 0) memcpy(resp->body, data, len);
        resp->body[len] = '\0';
        resp->body_len = len;
        return 0;
    }
    if (len > resp->body_cap || resp->body == resp->inline_body) {
        uint8_t *old_heap = (resp->body && resp->body != resp->inline_body) ? resp->body : NULL;
        uint8_t *nb = realloc(old_heap, len + 1);
        if (!nb) return -1;
        resp->body = nb;
        resp->body_cap = len;
    }
    if (len > 0) memcpy(resp->body, data, len);
    if (resp->body) resp->body[len] = '\0';
    resp->body_len = len;
    return 0;
}

static int kn_hw_resp_set_body_cb(void *ud, const void *data, size_t len) {
    return kn_hw_resp_set_body((hw_app_http_resp *) ud, data, len);
}

static int kn_hw_resp_add_header_cb(void *ud, const char *line) {
    hw_app_http_resp *resp = (hw_app_http_resp *) ud;
    if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return -1;
    snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
    return 0;
}

static const char *kn_hw_req_get_header_cb(void *ud, const char *name) {
    const hw_app_http_req *req = (const hw_app_http_req *) ud;
    if (!req || !name || !req->headers) return NULL;
    for (size_t i = 0; i < req->header_count; i++) {
        if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
            return req->headers[i].value;
        }
    }
    return NULL;
}

static int kn_hw_resp_set_json(hw_app_http_resp *resp, int status, const char *json) {
    if (!resp || !json) return -1;
    resp->status = status;
    snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
    return kn_hw_resp_set_body(resp, json, strlen(json));
}

static const char k_b64_enc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *b64_encode(const uint8_t *in, size_t len) {
    size_t out_len = 4u * ((len + 2u) / 3u);
    char *out = malloc(out_len + 1u);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3u) {
        uint32_t v = (uint32_t) in[i] << 16;
        if (i + 1u < len) v |= (uint32_t) in[i + 1u] << 8;
        if (i + 2u < len) v |= (uint32_t) in[i + 2u];
        out[j++] = k_b64_enc[(v >> 18) & 0x3Fu];
        out[j++] = k_b64_enc[(v >> 12) & 0x3Fu];
        out[j++] = (i + 1u < len) ? k_b64_enc[(v >> 6) & 0x3Fu] : '=';
        out[j++] = (i + 2u < len) ? k_b64_enc[v & 0x3Fu] : '=';
    }
    out[j] = '\0';
    return out;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int) (c - 'A');
    if (c >= 'a' && c <= 'z') return (int) (c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int) (c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static uint8_t *b64_decode(const char *in, size_t *out_len) {
    if (!in || !out_len) return NULL;
    size_t slen = strlen(in);
    if (slen == 0) {
        uint8_t *empty = malloc(1);
        if (!empty) return NULL;
        empty[0] = 0;
        *out_len = 0;
        return empty;
    }
    if ((slen % 4u) != 0) return NULL;
    size_t max_out = (slen / 4u) * 3u;
    uint8_t *out = malloc(max_out + 1u);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < slen; i += 4u) {
        int a = b64_val((unsigned char) in[i]);
        int b = b64_val((unsigned char) in[i + 1u]);
        int c = (in[i + 2u] == '=') ? -2 : b64_val((unsigned char) in[i + 2u]);
        int d = (in[i + 3u] == '=') ? -2 : b64_val((unsigned char) in[i + 3u]);
        if (a < 0 || b < 0 || c == -1 || d == -1) {
            free(out);
            return NULL;
        }
        if (c == -2 && d != -2) {
            free(out);
            return NULL;
        }
        if ((c == -2 || d == -2) && i + 4u != slen) {
            free(out);
            return NULL;
        }
        uint32_t v = ((uint32_t) a << 18) | ((uint32_t) b << 12) |
                     ((uint32_t) (c >= 0 ? c : 0) << 6) | (uint32_t) (d >= 0 ? d : 0);
        out[j++] = (uint8_t) ((v >> 16) & 0xFFu);
        if (c >= 0) out[j++] = (uint8_t) ((v >> 8) & 0xFFu);
        if (d >= 0) out[j++] = (uint8_t) (v & 0xFFu);
    }
    out[j] = 0;
    *out_len = j;
    return out;
}

static int json_get_int(const cJSON *obj, const char *key, int fallback) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!it) return fallback;
    if (cJSON_IsNumber(it)) return it->valueint;
    if (cJSON_IsBool(it)) return cJSON_IsTrue(it) ? 1 : 0;
    return fallback;
}

static double json_get_double(const cJSON *obj, const char *key, double fallback) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!it || !cJSON_IsNumber(it)) return fallback;
    return it->valuedouble;
}

static int json_get_bool(const cJSON *obj, const char *key, int fallback) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!it) return fallback;
    if (cJSON_IsBool(it)) return cJSON_IsTrue(it) ? 1 : 0;
    if (cJSON_IsNumber(it)) return it->valuedouble != 0.0 ? 1 : 0;
    return fallback;
}

static const char *json_get_str(const cJSON *obj, const char *key) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!it || !cJSON_IsString(it) || !it->valuestring) return NULL;
    return it->valuestring;
}

static int write_rpc_out(const char *str, uint8_t *out, size_t out_cap, size_t *out_len, char *err, size_t err_cap) {
    if (!str) {
        if (err && err_cap) snprintf(err, err_cap, "internal allocation failure");
        return -1;
    }
    size_t n = strlen(str);
    if (out_len) *out_len = n;
    if (!out || n > out_cap) {
        if (err && err_cap) snprintf(err, err_cap, "output buffer too small (%zu > %zu)", n, out_cap);
        return -1;
    }
    memcpy(out, str, n);
    if (n < out_cap) out[n] = '\0';
    return 0;
}

/* -------------------------------------------------------------------------
 * Lobby lifecycle & worker thread
 * ------------------------------------------------------------------------- */

static void lobby_flush_knet_tx(KnHwLobby *lobby, KnSdkServer *s) {
    if (!lobby || !s || !lobby->state || !lobby->state->bridge_send_to_conn) return;
    uint8_t tx_buf[4096];
    for (int i = 0; i < KN_HW_MAX_KNET_CONNS; i++) {
        KnHwKnetConn *kc = &lobby->knet_conns[i];
        if (!kc->used) continue;
        for (;;) {
            int n = kn_sdk_server_client_pop_tx(s, kc->fd, tx_buf, sizeof(tx_buf));
            if (n > 0) {
                lobby->state->bridge_send_to_conn(kc->conn_id, kc->stream_id, tx_buf, (size_t) n);
            } else if (n < 0) {
                kc->used = 0;
                break;
            } else {
                break;
            }
        }
    }
}

static int lobby_find_or_connect_knet(KnHwLobby *lobby, KnSdkServer *s, uint64_t conn_id, uint32_t stream_id,
                                      const char *client_ip) {
    int free_slot = -1;
    for (int i = 0; i < KN_HW_MAX_KNET_CONNS; i++) {
        if (lobby->knet_conns[i].used) {
            if (lobby->knet_conns[i].conn_id == conn_id && lobby->knet_conns[i].stream_id == stream_id) {
                return lobby->knet_conns[i].fd;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) return -1;
    const char *ip = (client_ip && *client_ip) ? client_ip : "127.0.0.1";
    int fd = kn_sdk_server_client_connect(s, ip);
    if (fd < 0) return -1;
    lobby->knet_conns[free_slot].used = 1;
    lobby->knet_conns[free_slot].conn_id = conn_id;
    lobby->knet_conns[free_slot].stream_id = stream_id;
    lobby->knet_conns[free_slot].fd = fd;
    return fd;
}

static char *serialize_events_json(KnSdkServer *s) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON *arr = cJSON_AddArrayToObject(root, "events");
    if (!arr) {
        cJSON_Delete(root);
        return NULL;
    }

    KnSdkEvent evs[64];
    for (int round = 0; round < 16; round++) {
        int n = kn_sdk_server_drain_events(s, evs, 64);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            const KnSdkEvent *e = &evs[i];
            cJSON *o = cJSON_CreateObject();
            if (!o) continue;
            switch (e->type) {
                case KN_EV_PLAYER_JOIN:
                    cJSON_AddStringToObject(o, "type", "playerJoin");
                    cJSON_AddNumberToObject(o, "uid", e->data.player.uid);
                    cJSON_AddNumberToObject(o, "clientFd", e->data.player.client_fd);
                    cJSON_AddStringToObject(o, "name", e->data.player.name);
                    break;
                case KN_EV_PLAYER_LEAVE:
                    cJSON_AddStringToObject(o, "type", "playerLeave");
                    cJSON_AddNumberToObject(o, "uid", e->data.player.uid);
                    cJSON_AddNumberToObject(o, "clientFd", e->data.player.client_fd);
                    cJSON_AddStringToObject(o, "name", e->data.player.name);
                    break;
                case KN_EV_PLAYER_DAMAGE:
                    cJSON_AddStringToObject(o, "type", "playerDamage");
                    cJSON_AddNumberToObject(o, "attackerUid", e->data.damage.attacker_uid);
                    cJSON_AddNumberToObject(o, "victimUid", e->data.damage.victim_uid);
                    cJSON_AddNumberToObject(o, "weaponId", e->data.damage.weapon_id);
                    cJSON_AddNumberToObject(o, "damage", e->data.damage.damage);
                    cJSON_AddBoolToObject(o, "headshot", e->data.damage.headshot != 0);
                    cJSON_AddNumberToObject(o, "remainingHp", e->data.damage.remaining_hp);
                    break;
                case KN_EV_PLAYER_KILL:
                    cJSON_AddStringToObject(o, "type", "playerKill");
                    cJSON_AddNumberToObject(o, "killerUid", e->data.kill.killer_uid);
                    cJSON_AddNumberToObject(o, "victimUid", e->data.kill.victim_uid);
                    cJSON_AddNumberToObject(o, "weaponId", e->data.kill.weapon_id);
                    cJSON_AddBoolToObject(o, "headshot", e->data.kill.headshot != 0);
                    break;
                case KN_EV_TRIGGER_ENTER:
                case KN_EV_TRIGGER_EXIT:
                case KN_EV_INTERACT:
                    cJSON_AddStringToObject(o, "type",
                                            e->type == KN_EV_TRIGGER_ENTER ? "triggerEnter"
                                            : e->type == KN_EV_TRIGGER_EXIT ? "triggerExit"
                                                                            : "interact");
                    cJSON_AddNumberToObject(o, "uid", e->data.trigger.uid);
                    cJSON_AddNumberToObject(o, "objectIndex", e->data.trigger.object_index);
                    cJSON_AddNumberToObject(o, "triggerId", e->data.trigger.trigger_id);
                    cJSON_AddStringToObject(o, "tag", e->data.trigger.tag);
                    break;
                case KN_EV_ROUND_END:
                    cJSON_AddStringToObject(o, "type", "roundEnd");
                    cJSON_AddNumberToObject(o, "winnerUid", e->data.round_end.winner_uid);
                    cJSON_AddNumberToObject(o, "winningTeam", e->data.round_end.winning_team);
                    cJSON_AddNumberToObject(o, "modeId", e->data.round_end.mode_id);
                    break;
                case KN_EV_KS_HOST_EVENT: {
                    cJSON_AddStringToObject(o, "type", "ksHostEvent");
                    cJSON_AddNumberToObject(o, "uid", e->data.ks_event.uid);
                    cJSON_AddStringToObject(o, "channel", e->data.ks_event.channel);
                    size_t plen = e->data.ks_event.payload_len;
                    if (plen > KN_SDK_EVENT_PAYLOAD_MAX) plen = KN_SDK_EVENT_PAYLOAD_MAX;
                    char pbuf[KN_SDK_EVENT_PAYLOAD_MAX + 1u];
                    if (plen > 0 && e->data.ks_event.payload) {
                        memcpy(pbuf, e->data.ks_event.payload, plen);
                    }
                    pbuf[plen] = '\0';
                    cJSON_AddStringToObject(o, "payload", pbuf);
                    break;
                }
                default:
                    cJSON_AddStringToObject(o, "type", "unknown");
                    break;
            }
            cJSON_AddItemToArray(arr, o);
        }
    }

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static void lobby_exec_cmd(KnHwLobby *lobby, KnSdkServer *s, KnHwCmd *cmd) {
    const cJSON *req = cmd->req_json;
    cmd->status = -1;
    cmd->resp_json = NULL;
    cmd->err[0] = '\0';

    switch (cmd->kind) {
        case KN_CMD_SNAPSHOT: {
            size_t cap = 65536;
            char *buf = malloc(cap);
            if (!buf) {
                snprintf(cmd->err, sizeof(cmd->err), "out of memory");
                break;
            }
            size_t n = kn_sdk_server_snapshot_json(s, buf, cap);
            if (n == 0) {
                free(buf);
                snprintf(cmd->err, sizeof(cmd->err), "snapshot failed");
                break;
            }
            cmd->resp_json = buf;
            cmd->status = 0;
            break;
        }
        case KN_CMD_STEP: {
            double dt = json_get_double(req, "dt", 1.0 / 60.0);
            if (!isfinite(dt) || dt <= 0.0) dt = 1.0 / 60.0;
            kn_sdk_server_step(s, dt);
            lobby_flush_knet_tx(lobby, s);
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_DRAIN_EVENTS: {
            cmd->resp_json = serialize_events_json(s);
            if (cmd->resp_json) {
                cmd->status = 0;
            } else {
                snprintf(cmd->err, sizeof(cmd->err), "failed to serialize events");
            }
            break;
        }
        case KN_CMD_REGISTER_WEAPON: {
            const cJSON *w = cJSON_GetObjectItemCaseSensitive(req, "weapon");
            if (!w || !cJSON_IsObject(w)) {
                snprintf(cmd->err, sizeof(cmd->err), "missing weapon object");
                break;
            }
            KnSdkWeaponDef def;
            memset(&def, 0, sizeof(def));
            def.id = json_get_int(w, "id", -1);
            def.name = json_get_str(w, "name");
            const cJSON *kind_it = cJSON_GetObjectItemCaseSensitive(w, "kind");
            if (kind_it && cJSON_IsString(kind_it) && kind_it->valuestring) {
                if (strcmp(kind_it->valuestring, "melee") == 0) def.kind = KN_WEP_MELEE;
                else if (strcmp(kind_it->valuestring, "projectile") == 0) def.kind = KN_WEP_PROJECTILE;
                else def.kind = KN_WEP_HITSCAN;
            } else {
                int k = json_get_int(w, "kind", 0);
                def.kind = (k == 1) ? KN_WEP_MELEE : (k == 2) ? KN_WEP_PROJECTILE : KN_WEP_HITSCAN;
            }
            def.damage = (float) json_get_double(w, "damage", 25.0);
            def.head_multiplier = (float) json_get_double(w, "headMultiplier", 1.5);
            def.pellets = json_get_int(w, "pellets", 1);
            def.spread_rad = (float) json_get_double(w, "spreadRad", 0.0);
            def.magazine_rounds = json_get_int(w, "magazineRounds", 0);
            def.reload_ms = (float) json_get_double(w, "reloadMs", 1000.0);
            def.cooldown_ms = (float) json_get_double(w, "cooldownMs", 150.0);
            def.range = (float) json_get_double(w, "range", 500.0);
            def.damage_drop = (float) json_get_double(w, "damageDrop", 0.0);
            def.cone_rad = (float) json_get_double(w, "coneRad", 0.0);

            if (!kn_sdk_register_weapon(s, &def)) {
                snprintf(cmd->err, sizeof(cmd->err), "kn_sdk_register_weapon failed");
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KS_EVAL: {
            const char *source = json_get_str(req, "source");
            if (!source) {
                snprintf(cmd->err, sizeof(cmd->err), "missing source");
                break;
            }
            if (!kn_sdk_ks_eval(s, source, cmd->err, sizeof(cmd->err))) {
                if (!cmd->err[0]) snprintf(cmd->err, sizeof(cmd->err), "kn_sdk_ks_eval failed");
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KS_LOAD_BYTECODE: {
            const char *b64 = json_get_str(req, "bytecodeBase64");
            if (!b64) {
                snprintf(cmd->err, sizeof(cmd->err), "missing bytecodeBase64");
                break;
            }
            size_t raw_len = 0;
            uint8_t *raw = b64_decode(b64, &raw_len);
            if (!raw || raw_len == 0) {
                free(raw);
                snprintf(cmd->err, sizeof(cmd->err), "invalid bytecodeBase64");
                break;
            }
            const char *hmac_key = json_get_str(req, "hmacKey");
            size_t key_len = hmac_key ? strlen(hmac_key) : 0;
            int ok = kn_sdk_ks_load_bytecode(s, raw, raw_len, (const uint8_t *) hmac_key, key_len, cmd->err,
                                             sizeof(cmd->err));
            free(raw);
            if (!ok) {
                if (!cmd->err[0]) snprintf(cmd->err, sizeof(cmd->err), "kn_sdk_ks_load_bytecode failed");
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KS_CALL: {
            const char *fn = json_get_str(req, "fn");
            if (!fn || !*fn) {
                snprintf(cmd->err, sizeof(cmd->err), "missing fn");
                break;
            }
            const cJSON *payload_it = cJSON_GetObjectItemCaseSensitive(req, "payload");
            char *allocated_payload = NULL;
            const char *payload_str = NULL;
            if (payload_it && !cJSON_IsNull(payload_it)) {
                if (cJSON_IsString(payload_it)) {
                    payload_str = payload_it->valuestring;
                } else {
                    allocated_payload = cJSON_PrintUnformatted(payload_it);
                    payload_str = allocated_payload;
                }
            }
            int ok = kn_sdk_ks_call(s, fn, payload_str);
            free(allocated_payload);
            if (!ok) {
                snprintf(cmd->err, sizeof(cmd->err), "kn_sdk_ks_call failed for '%s'", fn);
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_TELEPORT: {
            int uid = json_get_int(req, "uid", -1);
            float x = (float) json_get_double(req, "x", 0.0);
            float y = (float) json_get_double(req, "y", 0.0);
            float z = (float) json_get_double(req, "z", 0.0);
            float yaw = (float) json_get_double(req, "yaw", 0.0);
            float pitch = (float) json_get_double(req, "pitch", 0.0);
            if (!kn_sdk_teleport_player(s, uid, x, y, z, yaw, pitch)) {
                snprintf(cmd->err, sizeof(cmd->err), "player %d not found or invalid coords", uid);
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_SET_FLAGS: {
            int uid = json_get_int(req, "uid", -1);
            uint32_t flags = (uint32_t) json_get_int(req, "flags", 0);
            if (json_get_bool(req, "noclip", 0)) flags |= KN_PFLAG_NOCLIP;
            if (json_get_bool(req, "frozen", 0)) flags |= KN_PFLAG_FROZEN;
            if (json_get_bool(req, "lockShooting", 0)) flags |= KN_PFLAG_LOCK_SHOOTING;
            if (json_get_bool(req, "lockMelee", 0)) flags |= KN_PFLAG_LOCK_MELEE;
            if (!kn_sdk_set_player_flags(s, uid, flags)) {
                snprintf(cmd->err, sizeof(cmd->err), "player %d not found", uid);
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_EMIT_EVENT: {
            int uid = json_get_int(req, "uid", -1);
            const char *channel = json_get_str(req, "channel");
            if (!channel || !*channel) {
                snprintf(cmd->err, sizeof(cmd->err), "missing channel");
                break;
            }
            const cJSON *payload_it = cJSON_GetObjectItemCaseSensitive(req, "payload");
            char *allocated_payload = NULL;
            const char *payload_str = NULL;
            if (payload_it && !cJSON_IsNull(payload_it)) {
                if (cJSON_IsString(payload_it)) {
                    payload_str = payload_it->valuestring;
                } else {
                    allocated_payload = cJSON_PrintUnformatted(payload_it);
                    payload_str = allocated_payload;
                }
            }
            size_t plen = payload_str ? strlen(payload_str) : 0;
            kn_sdk_emit_host_event(s, uid, channel, (const uint8_t *) payload_str, plen);
            free(allocated_payload);
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KNET_CONNECT: {
            const char *ip = json_get_str(req, "remoteIp");
            if (!ip || !*ip) ip = "127.0.0.1";
            int is_staff = json_get_bool(req, "isStaff", 0);
            int fd = kn_sdk_server_client_connect(s, ip);
            if (fd < 0) {
                snprintf(cmd->err, sizeof(cmd->err), "lobby client table full");
                break;
            }
            if (is_staff) {
                (void)kn_sdk_server_client_set_staff(s, fd, 1);
            }
            int uid = kn_sdk_server_client_uid(s, fd);
            char buf[96];
            snprintf(buf, sizeof(buf), "{\"fd\":%d,\"uid\":%d}", fd, uid);
            cmd->resp_json = strdup(buf);
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KNET_DISCONNECT: {
            int fd = json_get_int(req, "fd", -1);
            if (fd < 0) {
                snprintf(cmd->err, sizeof(cmd->err), "invalid fd");
                break;
            }
            kn_sdk_server_client_disconnect(s, fd);
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KNET_PUSH_RX: {
            int fd = json_get_int(req, "fd", -1);
            const char *b64 = json_get_str(req, "dataBase64");
            if (fd < 0 || !b64) {
                snprintf(cmd->err, sizeof(cmd->err), "missing fd or dataBase64");
                break;
            }
            size_t raw_len = 0;
            uint8_t *raw = b64_decode(b64, &raw_len);
            if (!raw) {
                snprintf(cmd->err, sizeof(cmd->err), "invalid dataBase64");
                break;
            }
            int ok = kn_sdk_server_client_push_rx(s, fd, raw, raw_len);
            free(raw);
            if (!ok) {
                snprintf(cmd->err, sizeof(cmd->err), "kn_sdk_server_client_push_rx failed");
                break;
            }
            cmd->resp_json = strdup("{\"ok\":true}");
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KNET_POP_TX: {
            int fd = json_get_int(req, "fd", -1);
            int max_bytes = json_get_int(req, "maxBytes", 65536);
            if (fd < 0) {
                snprintf(cmd->err, sizeof(cmd->err), "invalid fd");
                break;
            }
            if (max_bytes < 1) max_bytes = 1;
            if (max_bytes > 262144) max_bytes = 262144;
            uint8_t *buf = malloc((size_t) max_bytes);
            if (!buf) {
                snprintf(cmd->err, sizeof(cmd->err), "out of memory");
                break;
            }
            int n = kn_sdk_server_client_pop_tx(s, fd, buf, (size_t) max_bytes);
            if (n < 0) {
                free(buf);
                snprintf(cmd->err, sizeof(cmd->err), "client fd %d closed", fd);
                break;
            }
            char *b64 = b64_encode(buf, (size_t) n);
            free(buf);
            if (!b64) {
                snprintf(cmd->err, sizeof(cmd->err), "out of memory");
                break;
            }
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "dataBase64", b64);
            cJSON_AddNumberToObject(o, "len", n);
            free(b64);
            cmd->resp_json = cJSON_PrintUnformatted(o);
            cJSON_Delete(o);
            cmd->status = cmd->resp_json ? 0 : -1;
            break;
        }
        case KN_CMD_KNET_BRIDGE_RX: {
            int fd = lobby_find_or_connect_knet(lobby, s, cmd->conn_id, cmd->stream_id, cmd->client_ip);
            if (fd < 0) {
                snprintf(cmd->err, sizeof(cmd->err), "knet client table full");
                break;
            }
            if (cmd->rx_data && cmd->rx_len > 0) {
                kn_sdk_server_client_push_rx(s, fd, cmd->rx_data, cmd->rx_len);
            }
            lobby_flush_knet_tx(lobby, s);
            cmd->status = 0;
            break;
        }
        default:
            snprintf(cmd->err, sizeof(cmd->err), "unknown command");
            break;
    }

    pthread_mutex_lock(&lobby->q_mu);
    lobby->cached_players = kn_sdk_server_player_count(s);
    lobby->cached_clients = kn_sdk_server_client_count(s);
    pthread_mutex_unlock(&lobby->q_mu);
}

static void *lobby_thread_main(void *arg) {
    KnHwLobby *lobby = (KnHwLobby *) arg;
    KnSdkServerConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.map_json = lobby->map_json;
    cfg.map_json_len = lobby->map_json_len;
    cfg.mode_id = lobby->mode_id;
    cfg.max_players = lobby->max_players;
    cfg.tick_rate = lobby->tick_rate;
    cfg.enable_bots = lobby->enable_bots;

    KnSdkServer *s = kn_sdk_server_create(&cfg);
    free(lobby->map_json);
    lobby->map_json = NULL;
    lobby->map_json_len = 0;

    pthread_mutex_lock(&lobby->start_mu);
    lobby->start_done = 1;
    if (s) {
        lobby->start_ok = 1;
        pthread_mutex_lock(&lobby->q_mu);
        lobby->cached_players = kn_sdk_server_player_count(s);
        lobby->cached_clients = kn_sdk_server_client_count(s);
        pthread_mutex_unlock(&lobby->q_mu);
    } else {
        lobby->start_ok = 0;
        snprintf(lobby->start_err, sizeof(lobby->start_err), "kn_sdk_server_create failed");
    }
    pthread_cond_signal(&lobby->start_cv);
    pthread_mutex_unlock(&lobby->start_mu);

    if (!s) return NULL;

    for (;;) {
        pthread_mutex_lock(&lobby->q_mu);
        while (!lobby->q_head && !lobby->stopping) {
            pthread_cond_wait(&lobby->q_cv, &lobby->q_mu);
        }
        KnHwCmd *cmd = lobby->q_head;
        if (cmd) {
            lobby->q_head = cmd->next;
            if (!lobby->q_head) lobby->q_tail = NULL;
        }
        int should_stop = (!cmd && lobby->stopping);
        pthread_mutex_unlock(&lobby->q_mu);

        if (should_stop) break;
        if (!cmd) continue;

        if (cmd->kind == KN_CMD_STOP) {
            pthread_mutex_lock(&lobby->q_mu);
            lobby->stopping = 1;
            pthread_mutex_unlock(&lobby->q_mu);
            cmd->status = 0;
            pthread_mutex_lock(&cmd->done_mu);
            cmd->done = 1;
            pthread_cond_signal(&cmd->done_cv);
            pthread_mutex_unlock(&cmd->done_mu);
            break;
        }

        lobby_exec_cmd(lobby, s, cmd);

        pthread_mutex_lock(&cmd->done_mu);
        cmd->done = 1;
        pthread_cond_signal(&cmd->done_cv);
        pthread_mutex_unlock(&cmd->done_mu);
    }

    kn_sdk_server_destroy(s);

    /* Fail any remaining commands queued concurrently with shutdown. */
    pthread_mutex_lock(&lobby->q_mu);
    KnHwCmd *rem = lobby->q_head;
    lobby->q_head = NULL;
    lobby->q_tail = NULL;
    pthread_mutex_unlock(&lobby->q_mu);
    while (rem) {
        KnHwCmd *next = rem->next;
        rem->status = -1;
        snprintf(rem->err, sizeof(rem->err), "lobby destroyed");
        pthread_mutex_lock(&rem->done_mu);
        rem->done = 1;
        pthread_cond_signal(&rem->done_cv);
        pthread_mutex_unlock(&rem->done_mu);
        rem = next;
    }

    return NULL;
}

static int lobby_run_cmd(KnHwLobby *lobby, KnHwCmd *cmd) {
    pthread_mutex_init(&cmd->done_mu, NULL);
    pthread_cond_init(&cmd->done_cv, NULL);
    cmd->done = 0;
    cmd->next = NULL;

    pthread_mutex_lock(&lobby->q_mu);
    if (lobby->stopping && cmd->kind != KN_CMD_STOP) {
        pthread_mutex_unlock(&lobby->q_mu);
        snprintf(cmd->err, sizeof(cmd->err), "lobby shutting down");
        pthread_cond_destroy(&cmd->done_cv);
        pthread_mutex_destroy(&cmd->done_mu);
        return -1;
    }
    if (lobby->q_tail) {
        lobby->q_tail->next = cmd;
    } else {
        lobby->q_head = cmd;
    }
    lobby->q_tail = cmd;
    pthread_cond_signal(&lobby->q_cv);
    pthread_mutex_unlock(&lobby->q_mu);

    pthread_mutex_lock(&cmd->done_mu);
    while (!cmd->done) {
        pthread_cond_wait(&cmd->done_cv, &cmd->done_mu);
    }
    pthread_mutex_unlock(&cmd->done_mu);

    pthread_cond_destroy(&cmd->done_cv);
    pthread_mutex_destroy(&cmd->done_mu);
    return cmd->status;
}

static KnHwLobby *lobby_acquire_by_id(KnHwState *st, const char *id) {
    if (!st || !id || !*id) return NULL;
    pthread_mutex_lock(&st->mu);
    KnHwLobby *found = NULL;
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i] && strcmp(st->lobbies[i]->id, id) == 0) {
            found = st->lobbies[i];
            found->refcount++;
            break;
        }
    }
    pthread_mutex_unlock(&st->mu);
    return found;
}

static KnHwLobby *lobby_acquire_by_port(KnHwState *st, uint16_t port) {
    if (!st || port == 0) return NULL;
    pthread_mutex_lock(&st->mu);
    KnHwLobby *found = NULL;
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i] && st->lobbies[i]->port == port) {
            found = st->lobbies[i];
            found->refcount++;
            break;
        }
    }
    pthread_mutex_unlock(&st->mu);
    return found;
}

static void lobby_release(KnHwState *st, KnHwLobby *lobby) {
    if (!st || !lobby) return;
    int destroy_now = 0;
    pthread_mutex_lock(&st->mu);
    lobby->refcount--;
    if (lobby->refcount <= 0) destroy_now = 1;
    pthread_mutex_unlock(&st->mu);
    if (destroy_now) {
        free(lobby->map_json);
        pthread_cond_destroy(&lobby->start_cv);
        pthread_mutex_destroy(&lobby->start_mu);
        pthread_cond_destroy(&lobby->q_cv);
        pthread_mutex_destroy(&lobby->q_mu);
        free(lobby);
    }
}

/* -------------------------------------------------------------------------
 * Same-address-space knet UDP bridge callback
 * ------------------------------------------------------------------------- */

static void on_knet_udp(uint64_t conn_id, uint32_t stream_id, uint16_t target_port, const char *client_ip,
                        const uint8_t *data, size_t len, void *ud) {
    KnHwState *st = (KnHwState *) ud;
    KnHwLobby *lobby = lobby_acquire_by_port(st, target_port);
    if (!lobby) return;

    KnHwCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = KN_CMD_KNET_BRIDGE_RX;
    cmd.conn_id = conn_id;
    cmd.stream_id = stream_id;
    cmd.client_ip = client_ip;
    cmd.rx_data = data;
    cmd.rx_len = len;
    lobby_run_cmd(lobby, &cmd);
    free(cmd.resp_json);

    lobby_release(st, lobby);
}

static void lobby_shutdown_and_release(KnHwState *st, KnHwLobby *lobby) {
    if (!st || !lobby) return;
    if (lobby->port != 0 && st->bridge_global && st->bridge_unregister) {
        hw_knet_bridge *b = st->bridge_global();
        if (b) st->bridge_unregister(b, lobby->port, lobby->port, on_knet_udp);
    }
    if (lobby->thread_started) {
        KnHwCmd stop_cmd;
        memset(&stop_cmd, 0, sizeof(stop_cmd));
        stop_cmd.kind = KN_CMD_STOP;
        lobby_run_cmd(lobby, &stop_cmd);
        pthread_join(lobby->thread, NULL);
        lobby->thread_started = 0;
    }
    lobby_release(st, lobby);
}

/* -------------------------------------------------------------------------
 * Lobby list JSON (shared by lobby.list RPC and GET /_kn/lobbies)
 * ------------------------------------------------------------------------- */

static char *build_lobbies_list_json(KnHwState *st, int *count_out) {
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON *arr = cJSON_AddArrayToObject(root, "lobbies");
    if (!arr) {
        cJSON_Delete(root);
        return NULL;
    }
    int count = 0;
    pthread_mutex_lock(&st->mu);
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        KnHwLobby *l = st->lobbies[i];
        if (!l) continue;
        pthread_mutex_lock(&l->q_mu);
        int players = l->cached_players;
        int clients = l->cached_clients;
        pthread_mutex_unlock(&l->q_mu);
        cJSON *o = cJSON_CreateObject();
        if (!o) continue;
        cJSON_AddStringToObject(o, "id", l->id);
        cJSON_AddNumberToObject(o, "players", players);
        cJSON_AddNumberToObject(o, "clients", clients);
        cJSON_AddNumberToObject(o, "port", l->port);
        cJSON_AddItemToArray(arr, o);
        count++;
    }
    pthread_mutex_unlock(&st->mu);

    if (count_out) *count_out = count;
    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return printed;
}

/* -------------------------------------------------------------------------
 * RPC handlers (lobby.*, player.*, knet.*, ks.*)
 * ------------------------------------------------------------------------- */

static int rpc_lobby_create(KnHwState *st, const cJSON *req, uint8_t *out, size_t out_cap, size_t *out_len, char *err,
                            size_t err_cap) {
    const char *id = json_get_str(req, "id");
    if (!id || !*id || strlen(id) >= KN_HW_ID_MAX) {
        if (err && err_cap) snprintf(err, err_cap, "invalid or missing lobby id");
        return -1;
    }

    const cJSON *map_it = cJSON_GetObjectItemCaseSensitive(req, "mapJson");
    char *map_copy = NULL;
    if (map_it && cJSON_IsString(map_it) && map_it->valuestring) {
        map_copy = strdup(map_it->valuestring);
    } else if (map_it && cJSON_IsObject(map_it)) {
        map_copy = cJSON_PrintUnformatted(map_it);
    }
    if (!map_copy || !*map_copy) {
        free(map_copy);
        if (err && err_cap) snprintf(err, err_cap, "missing mapJson");
        return -1;
    }

    int port_int = json_get_int(req, "port", 0);
    if (port_int != 0 && (port_int < KN_HW_KNET_PORT_MIN || port_int > KN_HW_KNET_PORT_MAX)) {
        free(map_copy);
        if (err && err_cap) {
            snprintf(err, err_cap, "port %d out of range (%d-%d)", port_int, KN_HW_KNET_PORT_MIN, KN_HW_KNET_PORT_MAX);
        }
        return -1;
    }
    uint16_t port = (uint16_t) port_int;

    KnHwLobby *lobby = calloc(1, sizeof(*lobby));
    if (!lobby) {
        free(map_copy);
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    snprintf(lobby->id, sizeof(lobby->id), "%s", id);
    lobby->port = port;
    lobby->state = st;
    lobby->map_json = map_copy;
    lobby->map_json_len = strlen(map_copy);
    lobby->mode_id = json_get_int(req, "modeId", 0);
    lobby->max_players = json_get_int(req, "maxPlayers", 16);
    lobby->tick_rate = json_get_int(req, "tickRate", 60);
    lobby->enable_bots = json_get_bool(req, "enableBots", 0);
    lobby->refcount = 1;
    pthread_mutex_init(&lobby->start_mu, NULL);
    pthread_cond_init(&lobby->start_cv, NULL);
    pthread_mutex_init(&lobby->q_mu, NULL);
    pthread_cond_init(&lobby->q_cv, NULL);

    /* Reserve slot in lobby table before spawning thread. */
    int slot = -1;
    pthread_mutex_lock(&st->mu);
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i]) {
            if (strcmp(st->lobbies[i]->id, id) == 0) {
                pthread_mutex_unlock(&st->mu);
                lobby_release(st, lobby);
                if (err && err_cap) snprintf(err, err_cap, "lobby '%s' already exists", id);
                return -1;
            }
            if (port != 0 && st->lobbies[i]->port == port) {
                pthread_mutex_unlock(&st->mu);
                lobby_release(st, lobby);
                if (err && err_cap) snprintf(err, err_cap, "port %u already bound", (unsigned) port);
                return -1;
            }
        } else if (slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&st->mu);
        lobby_release(st, lobby);
        if (err && err_cap) snprintf(err, err_cap, "maximum lobbies (%d) reached", KN_HW_MAX_LOBBIES);
        return -1;
    }
    st->lobbies[slot] = lobby;
    pthread_mutex_unlock(&st->mu);

    if (pthread_create(&lobby->thread, NULL, lobby_thread_main, lobby) != 0) {
        pthread_mutex_lock(&st->mu);
        st->lobbies[slot] = NULL;
        pthread_mutex_unlock(&st->mu);
        lobby_release(st, lobby);
        if (err && err_cap) snprintf(err, err_cap, "pthread_create failed");
        return -1;
    }
    lobby->thread_started = 1;

    pthread_mutex_lock(&lobby->start_mu);
    while (!lobby->start_done) {
        pthread_cond_wait(&lobby->start_cv, &lobby->start_mu);
    }
    int ok = lobby->start_ok;
    char start_err[256];
    snprintf(start_err, sizeof(start_err), "%s", lobby->start_err);
    pthread_mutex_unlock(&lobby->start_mu);

    if (!ok) {
        pthread_mutex_lock(&st->mu);
        st->lobbies[slot] = NULL;
        pthread_mutex_unlock(&st->mu);
        pthread_join(lobby->thread, NULL);
        lobby->thread_started = 0;
        lobby_release(st, lobby);
        if (err && err_cap) snprintf(err, err_cap, "%s", start_err[0] ? start_err : "lobby creation failed");
        return -1;
    }

    if (port != 0 && st->bridge_global && st->bridge_register) {
        hw_knet_bridge *b = st->bridge_global();
        if (b && st->bridge_register(b, port, port, on_knet_udp, st) != 0) {
            pthread_mutex_lock(&st->mu);
            st->lobbies[slot] = NULL;
            pthread_mutex_unlock(&st->mu);
            lobby->port = 0; /* not registered */
            lobby_shutdown_and_release(st, lobby);
            if (err && err_cap) snprintf(err, err_cap, "hw_knet_bridge_register failed for port %u", (unsigned) port);
            return -1;
        }
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", 1);
    cJSON_AddStringToObject(resp, "id", id);
    char *printed = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    int rc = write_rpc_out(printed, out, out_cap, out_len, err, err_cap);
    free(printed);
    return rc;
}

static int rpc_lobby_destroy(KnHwState *st, const cJSON *req, uint8_t *out, size_t out_cap, size_t *out_len, char *err,
                             size_t err_cap) {
    const char *id = json_get_str(req, "id");
    if (!id || !*id) {
        if (err && err_cap) snprintf(err, err_cap, "missing lobby id");
        return -1;
    }

    KnHwLobby *lobby = NULL;
    pthread_mutex_lock(&st->mu);
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i] && strcmp(st->lobbies[i]->id, id) == 0) {
            lobby = st->lobbies[i];
            st->lobbies[i] = NULL;
            break;
        }
    }
    pthread_mutex_unlock(&st->mu);

    if (!lobby) {
        if (err && err_cap) snprintf(err, err_cap, "lobby '%s' not found", id);
        return -1;
    }

    lobby_shutdown_and_release(st, lobby);
    return write_rpc_out("{\"ok\":true}", out, out_cap, out_len, err, err_cap);
}

static int rpc_ks_compile_bytecode(const cJSON *req, uint8_t *out, size_t out_cap, size_t *out_len, char *err,
                                   size_t err_cap) {
    const char *source = json_get_str(req, "source");
    if (!source) {
        if (err && err_cap) snprintf(err, err_cap, "missing source");
        return -1;
    }
    int side = 1;
    const cJSON *side_it = cJSON_GetObjectItemCaseSensitive(req, "side");
    if (side_it && cJSON_IsString(side_it) && side_it->valuestring) {
        if (strcmp(side_it->valuestring, "client") == 0) side = 0;
        else if (strcmp(side_it->valuestring, "shared") == 0) side = 2;
        else side = 1;
    } else if (side_it && cJSON_IsNumber(side_it)) {
        side = side_it->valueint;
    }
    const char *hmac_key = json_get_str(req, "hmacKey");
    size_t key_len = hmac_key ? strlen(hmac_key) : 0;
    uint32_t seed = (uint32_t) json_get_double(req, "scrambleSeed", 0.0);

    char kerr[256] = "";
    size_t need = kn_sdk_ks_compile_bytecode(source, side, (const uint8_t *) hmac_key, key_len, seed, NULL, 0, kerr,
                                             sizeof(kerr));
    if (need == 0) {
        if (err && err_cap) snprintf(err, err_cap, "%s", kerr[0] ? kerr : "compileBytecode failed");
        return -1;
    }
    uint8_t *buf = malloc(need);
    if (!buf) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    size_t written = kn_sdk_ks_compile_bytecode(source, side, (const uint8_t *) hmac_key, key_len, seed, buf, need,
                                                kerr, sizeof(kerr));
    if (written == 0) {
        free(buf);
        if (err && err_cap) snprintf(err, err_cap, "%s", kerr[0] ? kerr : "compileBytecode failed");
        return -1;
    }
    char *b64 = b64_encode(buf, written);
    free(buf);
    if (!b64) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "bytecodeBase64", b64);
    cJSON_AddNumberToObject(resp, "len", (double) written);
    free(b64);
    char *printed = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    int rc = write_rpc_out(printed, out, out_cap, out_len, err, err_cap);
    free(printed);
    return rc;
}

static int rpc_ks_verify_bytecode(const cJSON *req, uint8_t *out, size_t out_cap, size_t *out_len, char *err,
                                  size_t err_cap) {
    const char *b64 = json_get_str(req, "bytecodeBase64");
    if (!b64) {
        if (err && err_cap) snprintf(err, err_cap, "missing bytecodeBase64");
        return -1;
    }
    size_t raw_len = 0;
    uint8_t *raw = b64_decode(b64, &raw_len);
    if (!raw || raw_len == 0) {
        free(raw);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", 0);
        cJSON_AddStringToObject(resp, "error", "invalid bytecodeBase64");
        char *printed = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        int rc = write_rpc_out(printed, out, out_cap, out_len, err, err_cap);
        free(printed);
        return rc;
    }
    const char *hmac_key = json_get_str(req, "hmacKey");
    size_t key_len = hmac_key ? strlen(hmac_key) : 0;
    char verr[256] = "";
    int ok = kn_sdk_ks_verify_bytecode(raw, raw_len, (const uint8_t *) hmac_key, key_len, verr, sizeof(verr));
    free(raw);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", ok != 0);
    if (!ok) {
        cJSON_AddStringToObject(resp, "error", verr[0] ? verr : "bytecode verification failed");
    }
    char *printed = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    int rc = write_rpc_out(printed, out, out_cap, out_len, err, err_cap);
    free(printed);
    return rc;
}

static int dispatch_lobby_cmd(KnHwState *st, const cJSON *req, KnHwCmdKind kind, uint8_t *out, size_t out_cap,
                              size_t *out_len, char *err, size_t err_cap) {
    const char *id = json_get_str(req, "id");
    if (!id || !*id) {
        if (err && err_cap) snprintf(err, err_cap, "missing lobby id");
        return -1;
    }
    KnHwLobby *lobby = lobby_acquire_by_id(st, id);
    if (!lobby) {
        if (err && err_cap) snprintf(err, err_cap, "lobby '%s' not found", id);
        return -1;
    }

    KnHwCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = kind;
    cmd.req_json = req;
    int status = lobby_run_cmd(lobby, &cmd);
    lobby_release(st, lobby);

    if (status != 0) {
        free(cmd.resp_json);
        if (err && err_cap) snprintf(err, err_cap, "%s", cmd.err[0] ? cmd.err : "command failed");
        return -1;
    }
    int rc = write_rpc_out(cmd.resp_json, out, out_cap, out_len, err, err_cap);
    free(cmd.resp_json);
    return rc;
}

static int kn_hw_rpc_dispatch(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                              size_t *out_len, char *err, size_t err_cap, void *ud) {
    KnHwState *st = (KnHwState *) ud;
    if (!st || !op || !*op) {
        if (err && err_cap) snprintf(err, err_cap, "invalid rpc arguments");
        return -1;
    }

    cJSON *req = NULL;
    if (arg && arg_len > 0) {
        req = cJSON_ParseWithLength((const char *) arg, arg_len);
        if (!req || !cJSON_IsObject(req)) {
            cJSON_Delete(req);
            if (err && err_cap) snprintf(err, err_cap, "request body must be a JSON object");
            return -1;
        }
    } else {
        req = cJSON_CreateObject();
        if (!req) {
            if (err && err_cap) snprintf(err, err_cap, "out of memory");
            return -1;
        }
    }

    int rc = -1;
    if (strcmp(op, "lobby.create") == 0) {
        rc = rpc_lobby_create(st, req, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.destroy") == 0) {
        rc = rpc_lobby_destroy(st, req, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.list") == 0) {
        char *printed = build_lobbies_list_json(st, NULL);
        rc = write_rpc_out(printed, out, out_cap, out_len, err, err_cap);
        free(printed);
    } else if (strcmp(op, "lobby.snapshot") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_SNAPSHOT, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.step") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_STEP, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.drainEvents") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_DRAIN_EVENTS, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.registerWeapon") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_REGISTER_WEAPON, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.ksEval") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KS_EVAL, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.ksLoadBytecode") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KS_LOAD_BYTECODE, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "lobby.ksCall") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KS_CALL, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "player.teleport") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_TELEPORT, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "player.setFlags") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_SET_FLAGS, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "player.emitEvent") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_EMIT_EVENT, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "knet.connect") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KNET_CONNECT, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "knet.disconnect") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KNET_DISCONNECT, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "knet.pushRx") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KNET_PUSH_RX, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "knet.popTx") == 0) {
        rc = dispatch_lobby_cmd(st, req, KN_CMD_KNET_POP_TX, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "ks.compileBytecode") == 0) {
        rc = rpc_ks_compile_bytecode(req, out, out_cap, out_len, err, err_cap);
    } else if (strcmp(op, "ks.verifyBytecode") == 0) {
        rc = rpc_ks_verify_bytecode(req, out, out_cap, out_len, err, err_cap);
    } else {
        if (err && err_cap) snprintf(err, err_cap, "unknown krunknative op '%s'", op);
        rc = -1;
    }

    cJSON_Delete(req);
    return rc;
}

/* -------------------------------------------------------------------------
 * holyWisp App Module callbacks
 * ------------------------------------------------------------------------- */

static pthread_mutex_t g_kn_hw_states_mu = PTHREAD_MUTEX_INITIALIZER;
static KnHwState *g_kn_hw_states[32];
static size_t g_kn_hw_state_count = 0;

static void kn_hw_state_register(KnHwState *st) {
    pthread_mutex_lock(&g_kn_hw_states_mu);
    if (g_kn_hw_state_count < sizeof(g_kn_hw_states) / sizeof(g_kn_hw_states[0])) {
        g_kn_hw_states[g_kn_hw_state_count++] = st;
    }
    pthread_mutex_unlock(&g_kn_hw_states_mu);
}

static void kn_hw_state_unregister(KnHwState *st) {
    pthread_mutex_lock(&g_kn_hw_states_mu);
    for (size_t i = 0; i < g_kn_hw_state_count; i++) {
        if (g_kn_hw_states[i] == st) {
            g_kn_hw_states[i] = g_kn_hw_states[g_kn_hw_state_count - 1];
            g_kn_hw_state_count--;
            break;
        }
    }
    pthread_mutex_unlock(&g_kn_hw_states_mu);
}

static void *resolve_sym(const char *name) {
    return dlsym(RTLD_DEFAULT, name);
}

static void *kn_hw_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
    if (host && host->abi_version != HW_APP_ABI_VERSION) {
        if (err && err_cap) {
            snprintf(err, err_cap, "ABI version mismatch (expected %u, got %u)", HW_APP_ABI_VERSION, host->abi_version);
        }
        return NULL;
    }

    KnHwState *st = calloc(1, sizeof(*st));
    if (!st) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return NULL;
    }
    pthread_mutex_init(&st->mu, NULL);

    *(void **) (&st->host_register) = resolve_sym("hw_krunk_host_register");
    *(void **) (&st->host_unregister) = resolve_sym("hw_krunk_host_unregister");
    *(void **) (&st->bridge_global) = resolve_sym("hw_knet_bridge_global");
    *(void **) (&st->bridge_register) = resolve_sym("hw_knet_bridge_register");
    *(void **) (&st->bridge_unregister) = resolve_sym("hw_knet_bridge_unregister");
    *(void **) (&st->bridge_send_to_conn) = resolve_sym("hw_knet_bridge_send_to_conn");

    if (st->host_register) {
        for (size_t i = 0; i < KN_HW_RPC_PREFIX_COUNT; i++) {
            if (st->host_register(k_rpc_prefixes[i], kn_hw_rpc_dispatch, st) != 0) {
                if (st->host_unregister) {
                    for (size_t j = 0; j < i; j++) {
                        st->host_unregister(k_rpc_prefixes[j], kn_hw_rpc_dispatch);
                    }
                }
                pthread_mutex_destroy(&st->mu);
                free(st);
                if (err && err_cap) {
                    snprintf(err, err_cap, "hw_krunk_host_register failed for '%s'", k_rpc_prefixes[i]);
                }
                return NULL;
            }
        }
        st->rpc_registered = 1;
    }

    st->now_ms = host ? host->now_ms : NULL;
    st->clock_ud = host ? host->clock_ud : NULL;
    st->krunkbox = kn_krunkbox_init(host ? host->arg : NULL, err, err_cap);
    if (!st->krunkbox) {
        if (st->rpc_registered && st->host_unregister) {
            for (size_t i = 0; i < KN_HW_RPC_PREFIX_COUNT; i++) {
                st->host_unregister(k_rpc_prefixes[i], kn_hw_rpc_dispatch);
            }
        }
        pthread_mutex_destroy(&st->mu);
        free(st);
        return NULL;
    }

    kn_hw_state_register(st);
    return st;
}

static int kn_hw_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
    KnHwState *st = (KnHwState *) state;
    if (!st || !req || !resp || !req->path) return 0;

    if (!req->method || strcmp(req->method, "GET") == 0) {
        if (strcmp(req->path, "/_kn/health") == 0) {
            int count = 0;
            pthread_mutex_lock(&st->mu);
            for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
                if (st->lobbies[i]) count++;
            }
            pthread_mutex_unlock(&st->mu);
            char json[128];
            snprintf(json, sizeof(json), "{\"ok\":true,\"lobbies\":%d}", count);
            return kn_hw_resp_set_json(resp, 200, json) == 0 ? 1 : -1;
        }

        if (strcmp(req->path, "/_kn/lobbies") == 0) {
            char *printed = build_lobbies_list_json(st, NULL);
            if (!printed) return -1;
            int rc = kn_hw_resp_set_json(resp, 200, printed);
            free(printed);
            return rc == 0 ? 1 : -1;
        }
    }

    if (st->krunkbox) {
        KnKrunkboxHttpReq kreq;
        memset(&kreq, 0, sizeof(kreq));
        kreq.method = req->method;
        kreq.path = req->path;
        kreq.query = req->query;
        kreq.get_header = kn_hw_req_get_header_cb;
        kreq.header_ud = (void *) req;
        kreq.body = req->body;
        kreq.body_len = req->body_len;
        kreq.now_ms = st->now_ms ? st->now_ms(st->clock_ud) : 0;

        KnKrunkboxHttpResp kresp;
        memset(&kresp, 0, sizeof(kresp));
        kresp.status = resp->status;
        kresp.content_type = resp->content_type;
        kresp.content_type_cap = sizeof(resp->content_type);
        kresp.add_header = kn_hw_resp_add_header_cb;
        kresp.set_body = kn_hw_resp_set_body_cb;
        kresp.ud = resp;

        int krc = kn_krunkbox_handle_http(st->krunkbox, &kreq, &kresp);
        if (krc != 0) {
            resp->status = kresp.status;
            return krc;
        }
    }

    return 0;
}

static int kn_hw_on_reload(void *state, char *err, size_t err_cap) {
    KnHwState *st = (KnHwState *) state;
    if (!st || !st->krunkbox) return 0;
    return kn_krunkbox_reload(st->krunkbox, err, err_cap);
}

static void kn_hw_destroy(void *state) {
    KnHwState *st = (KnHwState *) state;
    if (!st) return;

    kn_hw_state_unregister(st);

    if (st->rpc_registered && st->host_unregister) {
        for (size_t i = 0; i < KN_HW_RPC_PREFIX_COUNT; i++) {
            st->host_unregister(k_rpc_prefixes[i], kn_hw_rpc_dispatch);
        }
        st->rpc_registered = 0;
    }

    KnHwLobby *to_stop[KN_HW_MAX_LOBBIES];
    int n = 0;
    pthread_mutex_lock(&st->mu);
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i]) {
            to_stop[n++] = st->lobbies[i];
            st->lobbies[i] = NULL;
        }
    }
    pthread_mutex_unlock(&st->mu);

    for (int i = 0; i < n; i++) {
        lobby_shutdown_and_release(st, to_stop[i]);
    }

    kn_krunkbox_free(st->krunkbox);
    st->krunkbox = NULL;

    pthread_mutex_destroy(&st->mu);
    free(st);
}

static const hw_app_module g_kn_hw_module = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "krunknative",
    /* Leave default_mount_count = 0 so holyWisp forwards all paths to kn_hw_on_http,
     * which checks exact/prefix krunkbox routes (including /game.min.js, /game.deob.js,
     * /source.js, /beta/*, /_kn/*) and returns 0 immediately for unrelated paths. */
    .default_mounts = { NULL },
    .default_mount_count = 0,
    .init = kn_hw_init,
    .on_http = kn_hw_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = kn_hw_on_reload,
    .destroy = kn_hw_destroy,
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
int hw_krunk_host_call(const char *op, const uint8_t *arg, size_t arg_len, uint8_t *out, size_t out_cap,
                       size_t *out_len, char *err, size_t err_cap) {
    KnHwState *st = NULL;
    pthread_mutex_lock(&g_kn_hw_states_mu);
    if (g_kn_hw_state_count > 0) {
        st = g_kn_hw_states[g_kn_hw_state_count - 1];
    }
    pthread_mutex_unlock(&g_kn_hw_states_mu);
    if (!st) {
        if (err && err_cap) snprintf(err, err_cap, "krunknative module not initialized");
        return -1;
    }
    return kn_hw_rpc_dispatch(op, arg, arg_len, out, out_cap, out_len, err, err_cap, st);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
int hw_app_health_v1(void *state, char *detail, size_t detail_cap) {
    KnHwState *st = (KnHwState *) state;
    if (!st) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "{\"ok\":false,\"error\":\"null state\"}");
        return -1;
    }
    int lobbies = 0;
    pthread_mutex_lock(&st->mu);
    for (int i = 0; i < KN_HW_MAX_LOBBIES; i++) {
        if (st->lobbies[i]) lobbies++;
    }
    pthread_mutex_unlock(&st->mu);
    const int has_kb = st->krunkbox != NULL;
    if (detail && detail_cap) {
        snprintf(detail, detail_cap, "{\"ok\":%s,\"lobbies\":%d,\"krunkbox\":%s,\"rpc\":%s}",
                 has_kb ? "true" : "false", lobbies, has_kb ? "true" : "false",
                 st->rpc_registered ? "true" : "false");
    }
    return has_kb ? 0 : 1;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
const hw_app_module *hw_app_module_v1(void) {
    return &g_kn_hw_module;
}
