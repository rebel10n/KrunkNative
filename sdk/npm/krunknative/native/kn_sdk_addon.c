#define NAPI_VERSION 8
#include <node_api.h>

#include <kn_sdk.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    KnSdkServer *server;
    napi_env env;
    napi_ref damage_filter_ref;
    int destroyed;
} KnAddonServer;

// ------------------------------------------------------------------ N-API helpers

static int throw_err(napi_env env, const char *msg) {
    napi_throw_error(env, NULL, msg ? msg : "KnSdkServer error");
    return 0;
}

static char *dup_napi_string(napi_env env, napi_value val, size_t *out_len) {
    size_t len = 0;
    if (napi_get_value_string_utf8(env, val, NULL, 0, &len) != napi_ok) return NULL;
    char *buf = malloc(len + 1);
    if (!buf) return NULL;
    if (napi_get_value_string_utf8(env, val, buf, len + 1, &len) != napi_ok) {
        free(buf);
        return NULL;
    }
    if (out_len) *out_len = len;
    return buf;
}

static int get_named_prop(napi_env env, napi_value obj, const char *key, napi_value *out) {
    bool has = false;
    if (napi_has_named_property(env, obj, key, &has) != napi_ok || !has) return 0;
    if (napi_get_named_property(env, obj, key, out) != napi_ok) return 0;
    napi_valuetype t = napi_undefined;
    if (napi_typeof(env, *out, &t) != napi_ok || t == napi_undefined || t == napi_null) return 0;
    return 1;
}

static int get_opt_int32(napi_env env, napi_value obj, const char *key, int32_t fallback) {
    napi_value v;
    if (!get_named_prop(env, obj, key, &v)) return fallback;
    int32_t out = fallback;
    napi_get_value_int32(env, v, &out);
    return out;
}

static double get_opt_double(napi_env env, napi_value obj, const char *key, double fallback) {
    napi_value v;
    if (!get_named_prop(env, obj, key, &v)) return fallback;
    double out = fallback;
    napi_get_value_double(env, v, &out);
    return out;
}

static int get_opt_bool(napi_env env, napi_value obj, const char *key, int fallback) {
    napi_value v;
    if (!get_named_prop(env, obj, key, &v)) return fallback;
    bool b = false;
    if (napi_coerce_to_bool(env, v, &v) == napi_ok && napi_get_value_bool(env, v, &b) == napi_ok) {
        return b ? 1 : 0;
    }
    return fallback;
}

static int get_bytes_view(napi_env env, napi_value val, const uint8_t **out_ptr, size_t *out_len) {
    bool is_buf = false;
    if (napi_is_buffer(env, val, &is_buf) == napi_ok && is_buf) {
        void *data = NULL;
        size_t len = 0;
        if (napi_get_buffer_info(env, val, &data, &len) == napi_ok) {
            *out_ptr = (const uint8_t *) data;
            *out_len = len;
            return 1;
        }
    }
    bool is_ta = false;
    if (napi_is_typedarray(env, val, &is_ta) == napi_ok && is_ta) {
        napi_typedarray_type type;
        size_t length = 0;
        void *data = NULL;
        napi_value ab;
        size_t byte_offset = 0;
        if (napi_get_typedarray_info(env, val, &type, &length, &data, &ab, &byte_offset) == napi_ok) {
            size_t elem = 1;
            if (type == napi_int16_array || type == napi_uint16_array) elem = 2;
            else if (type == napi_int32_array || type == napi_uint32_array || type == napi_float32_array) elem = 4;
            else if (type == napi_float64_array || type == napi_bigint64_array || type == napi_biguint64_array) elem = 8;
            *out_ptr = (const uint8_t *) data;
            *out_len = length * elem;
            return 1;
        }
    }
    bool is_ab = false;
    if (napi_is_arraybuffer(env, val, &is_ab) == napi_ok && is_ab) {
        void *data = NULL;
        size_t len = 0;
        if (napi_get_arraybuffer_info(env, val, &data, &len) == napi_ok) {
            *out_ptr = (const uint8_t *) data;
            *out_len = len;
            return 1;
        }
    }
    return 0;
}

static napi_value make_uint8_array(napi_env env, const uint8_t *data, size_t len) {
    void *ab_data = NULL;
    napi_value ab = NULL;
    if (napi_create_arraybuffer(env, len, &ab_data, &ab) != napi_ok) return NULL;
    if (len > 0 && data && ab_data) memcpy(ab_data, data, len);
    napi_value ta = NULL;
    if (napi_create_typedarray(env, napi_uint8_array, len, ab, 0, &ta) != napi_ok) return NULL;
    return ta;
}

static void set_str(napi_env env, napi_value obj, const char *key, const char *val) {
    napi_value v;
    if (napi_create_string_utf8(env, val ? val : "", NAPI_AUTO_LENGTH, &v) == napi_ok) {
        napi_set_named_property(env, obj, key, v);
    }
}

static void set_int32(napi_env env, napi_value obj, const char *key, int32_t val) {
    napi_value v;
    if (napi_create_int32(env, val, &v) == napi_ok) {
        napi_set_named_property(env, obj, key, v);
    }
}

static void set_double(napi_env env, napi_value obj, const char *key, double val) {
    napi_value v;
    if (napi_create_double(env, val, &v) == napi_ok) {
        napi_set_named_property(env, obj, key, v);
    }
}

static void set_bool(napi_env env, napi_value obj, const char *key, int val) {
    napi_value v;
    if (napi_get_boolean(env, val != 0, &v) == napi_ok) {
        napi_set_named_property(env, obj, key, v);
    }
}

static KnAddonServer *unwrap_server(napi_env env, napi_value val, int allow_destroyed) {
    KnAddonServer *wrap = NULL;
    if (napi_get_value_external(env, val, (void **) &wrap) != napi_ok || !wrap) {
        throw_err(env, "Invalid server handle");
        return NULL;
    }
    if (!allow_destroyed && (wrap->destroyed || !wrap->server)) {
        throw_err(env, "Server handle has been destroyed");
        return NULL;
    }
    return wrap;
}

// ------------------------------------------------------------------ damage filter bridge

static int addon_damage_filter(void *user, int attacker_uid, int victim_uid, int weapon_id) {
    KnAddonServer *wrap = (KnAddonServer *) user;
    if (!wrap || wrap->destroyed || !wrap->damage_filter_ref || !wrap->env) return 1;

    napi_handle_scope scope = NULL;
    if (napi_open_handle_scope(wrap->env, &scope) != napi_ok) return 1;

    int allow = 1;
    napi_value fn = NULL;
    if (napi_get_reference_value(wrap->env, wrap->damage_filter_ref, &fn) == napi_ok && fn) {
        napi_value argv[3];
        napi_value global = NULL;
        napi_value res = NULL;
        if (napi_create_int32(wrap->env, attacker_uid, &argv[0]) == napi_ok &&
            napi_create_int32(wrap->env, victim_uid, &argv[1]) == napi_ok &&
            napi_create_int32(wrap->env, weapon_id, &argv[2]) == napi_ok &&
            napi_get_global(wrap->env, &global) == napi_ok &&
            napi_call_function(wrap->env, global, fn, 3, argv, &res) == napi_ok && res) {
            bool b = true;
            napi_value bv = NULL;
            if (napi_coerce_to_bool(wrap->env, res, &bv) == napi_ok &&
                napi_get_value_bool(wrap->env, bv, &b) == napi_ok) {
                allow = b ? 1 : 0;
            }
        } else {
            bool pending = false;
            if (napi_is_exception_pending(wrap->env, &pending) == napi_ok && pending) {
                napi_value ignored = NULL;
                napi_get_and_clear_last_exception(wrap->env, &ignored);
            }
            allow = 0;
        }
    }

    napi_close_handle_scope(wrap->env, scope);
    return allow;
}

static void addon_destroy_inner(KnAddonServer *wrap) {
    if (!wrap || wrap->destroyed) return;
    wrap->destroyed = 1;
    if (wrap->server) {
        kn_sdk_server_set_damage_filter(wrap->server, NULL, NULL);
        kn_sdk_server_destroy(wrap->server);
        wrap->server = NULL;
    }
    if (wrap->damage_filter_ref && wrap->env) {
        napi_delete_reference(wrap->env, wrap->damage_filter_ref);
        wrap->damage_filter_ref = NULL;
    }
}

static void addon_server_finalize(napi_env env, void *data, void *hint) {
    (void) env;
    (void) hint;
    KnAddonServer *wrap = (KnAddonServer *) data;
    if (!wrap) return;
    addon_destroy_inner(wrap);
    free(wrap);
}

// ------------------------------------------------------------------ N-API methods

static napi_value fn_create_server(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "createServer(cfg) requires a config object");
        return NULL;
    }

    napi_value map_val;
    if (!get_named_prop(env, argv[0], "mapJson", &map_val) &&
        !get_named_prop(env, argv[0], "map_json", &map_val)) {
        throw_err(env, "createServer(cfg) requires cfg.mapJson");
        return NULL;
    }
    size_t map_len = 0;
    char *map_json = dup_napi_string(env, map_val, &map_len);
    if (!map_json) {
        throw_err(env, "Failed to read cfg.mapJson string");
        return NULL;
    }

    KnSdkServerConfig cfg = {
        .map_json = map_json,
        .map_json_len = map_len,
        .mode_id = get_opt_int32(env, argv[0], "modeId", get_opt_int32(env, argv[0], "mode_id", 0)),
        .max_players = get_opt_int32(env, argv[0], "maxPlayers", get_opt_int32(env, argv[0], "max_players", 16)),
        .tick_rate = get_opt_int32(env, argv[0], "tickRate", get_opt_int32(env, argv[0], "tick_rate", 60)),
        .enable_bots = get_opt_bool(env, argv[0], "enableBots", get_opt_bool(env, argv[0], "enable_bots", 0)),
    };

    KnSdkServer *server = kn_sdk_server_create(&cfg);
    free(map_json);
    if (!server) {
        throw_err(env, "kn_sdk_server_create failed (invalid mapJson or server already active)");
        return NULL;
    }

    KnAddonServer *wrap = calloc(1, sizeof(*wrap));
    if (!wrap) {
        kn_sdk_server_destroy(server);
        throw_err(env, "Out of memory");
        return NULL;
    }
    wrap->server = server;
    wrap->env = env;

    napi_value ext = NULL;
    if (napi_create_external(env, wrap, addon_server_finalize, NULL, &ext) != napi_ok) {
        addon_destroy_inner(wrap);
        free(wrap);
        throw_err(env, "Failed to create external server handle");
        return NULL;
    }
    return ext;
}

static napi_value fn_destroy(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) return NULL;
    KnAddonServer *wrap = unwrap_server(env, argv[0], 1);
    if (!wrap) return NULL;
    addon_destroy_inner(wrap);
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_step(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "step(handle, dtSeconds) requires 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    double dt = 0.0;
    if (napi_get_value_double(env, argv[1], &dt) != napi_ok) {
        throw_err(env, "dtSeconds must be a number");
        return NULL;
    }
    kn_sdk_server_step(wrap->server, dt);
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_connect_client(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "connectClient(handle, ip?) requires a server handle");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    char *ip = NULL;
    if (argc >= 2) {
        napi_valuetype t = napi_undefined;
        if (napi_typeof(env, argv[1], &t) == napi_ok && t == napi_string) {
            ip = dup_napi_string(env, argv[1], NULL);
        }
    }
    const int fd = kn_sdk_server_client_connect(wrap->server, ip ? ip : "127.0.0.1");
    free(ip);
    napi_value out = NULL;
    napi_create_int32(env, fd, &out);
    return out;
}

static napi_value fn_disconnect_client(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "disconnectClient(handle, fd) requires 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t fd = -1;
    napi_get_value_int32(env, argv[1], &fd);
    kn_sdk_server_client_disconnect(wrap->server, fd);
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_push_rx(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 3) {
        throw_err(env, "pushRx(handle, fd, buf) requires 3 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t fd = -1;
    napi_get_value_int32(env, argv[1], &fd);
    const uint8_t *data = NULL;
    size_t len = 0;
    if (!get_bytes_view(env, argv[2], &data, &len)) {
        throw_err(env, "pushRx buf must be a Uint8Array, Buffer, or ArrayBuffer");
        return NULL;
    }
    const int ok = kn_sdk_server_client_push_rx(wrap->server, fd, data, len);
    napi_value out = NULL;
    napi_get_boolean(env, ok != 0, &out);
    return out;
}

static napi_value fn_pop_tx(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "popTx(handle, fd, maxBytes?) requires at least 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t fd = -1;
    napi_get_value_int32(env, argv[1], &fd);
    int32_t max_bytes = 65536;
    if (argc >= 3) {
        napi_valuetype t = napi_undefined;
        if (napi_typeof(env, argv[2], &t) == napi_ok && t == napi_number) {
            napi_get_value_int32(env, argv[2], &max_bytes);
        }
    }
    if (max_bytes <= 0) max_bytes = 65536;
    if (max_bytes > 4 * 1024 * 1024) max_bytes = 4 * 1024 * 1024;

    uint8_t *tmp = malloc((size_t) max_bytes);
    if (!tmp) {
        throw_err(env, "Out of memory");
        return NULL;
    }
    const int n = kn_sdk_server_client_pop_tx(wrap->server, fd, tmp, (size_t) max_bytes);
    if (n <= 0) {
        free(tmp);
        napi_value null_val = NULL;
        napi_get_null(env, &null_val);
        return null_val;
    }
    napi_value out = make_uint8_array(env, tmp, (size_t) n);
    free(tmp);
    return out;
}

static napi_value convert_event(napi_env env, const KnSdkEvent *ev) {
    napi_value obj = NULL;
    if (napi_create_object(env, &obj) != napi_ok) return NULL;

    switch (ev->type) {
        case KN_EV_PLAYER_JOIN:
            set_str(env, obj, "type", "player_join");
            set_int32(env, obj, "uid", ev->data.player.uid);
            set_int32(env, obj, "clientFd", ev->data.player.client_fd);
            set_str(env, obj, "name", ev->data.player.name);
            break;
        case KN_EV_PLAYER_LEAVE:
            set_str(env, obj, "type", "player_leave");
            set_int32(env, obj, "uid", ev->data.player.uid);
            set_int32(env, obj, "clientFd", ev->data.player.client_fd);
            set_str(env, obj, "name", ev->data.player.name);
            break;
        case KN_EV_PLAYER_DAMAGE:
            set_str(env, obj, "type", "player_damage");
            set_int32(env, obj, "attackerUid", ev->data.damage.attacker_uid);
            set_int32(env, obj, "victimUid", ev->data.damage.victim_uid);
            set_int32(env, obj, "weaponId", ev->data.damage.weapon_id);
            set_double(env, obj, "damage", ev->data.damage.damage);
            set_bool(env, obj, "headshot", ev->data.damage.headshot);
            set_double(env, obj, "remainingHp", ev->data.damage.remaining_hp);
            break;
        case KN_EV_PLAYER_KILL:
            set_str(env, obj, "type", "player_kill");
            set_int32(env, obj, "killerUid", ev->data.kill.killer_uid);
            set_int32(env, obj, "victimUid", ev->data.kill.victim_uid);
            set_int32(env, obj, "weaponId", ev->data.kill.weapon_id);
            set_bool(env, obj, "headshot", ev->data.kill.headshot);
            break;
        case KN_EV_TRIGGER_ENTER:
        case KN_EV_TRIGGER_EXIT:
        case KN_EV_INTERACT:
            set_str(env, obj, "type",
                    ev->type == KN_EV_TRIGGER_ENTER ? "trigger_enter" :
                    ev->type == KN_EV_TRIGGER_EXIT ? "trigger_exit" : "interact");
            set_int32(env, obj, "uid", ev->data.trigger.uid);
            set_int32(env, obj, "objectIndex", ev->data.trigger.object_index);
            set_int32(env, obj, "triggerId", ev->data.trigger.trigger_id);
            set_str(env, obj, "tag", ev->data.trigger.tag);
            break;
        case KN_EV_ROUND_END:
            set_str(env, obj, "type", "round_end");
            set_int32(env, obj, "winnerUid", ev->data.round_end.winner_uid);
            set_int32(env, obj, "winningTeam", ev->data.round_end.winning_team);
            set_int32(env, obj, "modeId", ev->data.round_end.mode_id);
            break;
        case KN_EV_KS_HOST_EVENT: {
            set_str(env, obj, "type", "ks_host_event");
            set_int32(env, obj, "uid", ev->data.ks_event.uid);
            set_str(env, obj, "channel", ev->data.ks_event.channel);
            napi_value payload = make_uint8_array(env, ev->data.ks_event.payload, ev->data.ks_event.payload_len);
            if (payload) napi_set_named_property(env, obj, "payload", payload);
            break;
        }
        default:
            set_str(env, obj, "type", "unknown");
            break;
    }
    return obj;
}

static napi_value fn_drain_events(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "drainEvents(handle) requires a server handle");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;

    napi_value arr = NULL;
    if (napi_create_array(env, &arr) != napi_ok) return NULL;

    KnSdkEvent batch[64];
    uint32_t out_idx = 0;
    for (;;) {
        const int n = kn_sdk_server_drain_events(wrap->server, batch, 64);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            napi_value item = convert_event(env, &batch[i]);
            if (item) napi_set_element(env, arr, out_idx++, item);
        }
    }
    return arr;
}

static napi_value fn_set_damage_filter(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "setDamageFilter(handle, fn) requires 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;

    napi_valuetype t = napi_undefined;
    if (napi_typeof(env, argv[1], &t) != napi_ok ||
        (t != napi_function && t != napi_null && t != napi_undefined)) {
        throw_err(env, "damage filter must be a function or null");
        return NULL;
    }

    napi_ref next_ref = NULL;
    if (t == napi_function) {
        if (napi_create_reference(env, argv[1], 1, &next_ref) != napi_ok) {
            throw_err(env, "Failed to reference damage filter callback");
            return NULL;
        }
    }

    if (wrap->damage_filter_ref) {
        napi_delete_reference(env, wrap->damage_filter_ref);
        wrap->damage_filter_ref = NULL;
    }

    if (next_ref) {
        wrap->damage_filter_ref = next_ref;
        kn_sdk_server_set_damage_filter(wrap->server, addon_damage_filter, wrap);
    } else {
        kn_sdk_server_set_damage_filter(wrap->server, NULL, NULL);
    }

    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_teleport_player(napi_env env, napi_callback_info info) {
    size_t argc = 7;
    napi_value argv[7];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 7) {
        throw_err(env, "teleportPlayer(handle, uid, x, y, z, yaw, pitch) requires 7 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t uid = 0;
    double x = 0, y = 0, z = 0, yaw = 0, pitch = 0;
    napi_get_value_int32(env, argv[1], &uid);
    napi_get_value_double(env, argv[2], &x);
    napi_get_value_double(env, argv[3], &y);
    napi_get_value_double(env, argv[4], &z);
    napi_get_value_double(env, argv[5], &yaw);
    napi_get_value_double(env, argv[6], &pitch);
    const int ok = kn_sdk_teleport_player(wrap->server, uid, (float) x, (float) y, (float) z, (float) yaw, (float) pitch);
    napi_value out = NULL;
    napi_get_boolean(env, ok != 0, &out);
    return out;
}

static napi_value fn_set_player_flags(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 3) {
        throw_err(env, "setPlayerFlags(handle, uid, flags) requires 3 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t uid = 0;
    napi_get_value_int32(env, argv[1], &uid);

    uint32_t flags = 0;
    napi_valuetype t = napi_undefined;
    napi_typeof(env, argv[2], &t);
    if (t == napi_number) {
        napi_get_value_uint32(env, argv[2], &flags);
    } else if (t == napi_object) {
        if (get_opt_bool(env, argv[2], "noclip", 0)) flags |= KN_PFLAG_NOCLIP;
        if (get_opt_bool(env, argv[2], "frozen", 0)) flags |= KN_PFLAG_FROZEN;
        if (get_opt_bool(env, argv[2], "lockShooting", get_opt_bool(env, argv[2], "lock_shooting", 0))) {
            flags |= KN_PFLAG_LOCK_SHOOTING;
        }
        if (get_opt_bool(env, argv[2], "lockMelee", get_opt_bool(env, argv[2], "lock_melee", 0))) {
            flags |= KN_PFLAG_LOCK_MELEE;
        }
    } else {
        throw_err(env, "flags must be a number or object");
        return NULL;
    }

    const int ok = kn_sdk_set_player_flags(wrap->server, uid, flags);
    napi_value out = NULL;
    napi_get_boolean(env, ok != 0, &out);
    return out;
}

static napi_value fn_register_weapon(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "registerWeapon(handle, def) requires 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;

    char *name = NULL;
    napi_value name_val;
    if (get_named_prop(env, argv[1], "name", &name_val)) {
        name = dup_napi_string(env, name_val, NULL);
    }

    KnSdkWeaponKind kind = KN_WEP_HITSCAN;
    napi_value kind_val;
    if (get_named_prop(env, argv[1], "kind", &kind_val)) {
        napi_valuetype kt = napi_undefined;
        napi_typeof(env, kind_val, &kt);
        if (kt == napi_string) {
            char *kstr = dup_napi_string(env, kind_val, NULL);
            if (kstr) {
                if (strcmp(kstr, "melee") == 0) kind = KN_WEP_MELEE;
                else if (strcmp(kstr, "projectile") == 0) kind = KN_WEP_PROJECTILE;
                free(kstr);
            }
        } else if (kt == napi_number) {
            int32_t knum = 0;
            napi_get_value_int32(env, kind_val, &knum);
            if (knum == 1) kind = KN_WEP_MELEE;
            else if (knum == 2) kind = KN_WEP_PROJECTILE;
        }
    }

    KnSdkWeaponDef def = {
        .id = get_opt_int32(env, argv[1], "id", -1),
        .name = name ? name : "Custom",
        .kind = kind,
        .damage = (float) get_opt_double(env, argv[1], "damage", 25.0),
        .head_multiplier = (float) get_opt_double(env, argv[1], "headMultiplier",
                                                  get_opt_double(env, argv[1], "head_multiplier", 1.5)),
        .pellets = get_opt_int32(env, argv[1], "pellets", 1),
        .spread_rad = (float) get_opt_double(env, argv[1], "spreadRad",
                                             get_opt_double(env, argv[1], "spread_rad", 0.0)),
        .magazine_rounds = get_opt_int32(env, argv[1], "magazineRounds",
                                         get_opt_int32(env, argv[1], "magazine_rounds", 0)),
        .reload_ms = (float) get_opt_double(env, argv[1], "reloadMs",
                                            get_opt_double(env, argv[1], "reload_ms", 1000.0)),
        .cooldown_ms = (float) get_opt_double(env, argv[1], "cooldownMs",
                                              get_opt_double(env, argv[1], "cooldown_ms", 150.0)),
        .range = (float) get_opt_double(env, argv[1], "range", 500.0),
        .damage_drop = (float) get_opt_double(env, argv[1], "damageDrop",
                                              get_opt_double(env, argv[1], "damage_drop", 0.0)),
        .cone_rad = (float) get_opt_double(env, argv[1], "coneRad",
                                           get_opt_double(env, argv[1], "cone_rad", 0.0)),
    };

    const int ok = kn_sdk_register_weapon(wrap->server, &def);
    free(name);
    napi_value out = NULL;
    napi_get_boolean(env, ok != 0, &out);
    return out;
}

static napi_value fn_ks_eval(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "ksEval(handle, source) requires 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    char *src = dup_napi_string(env, argv[1], NULL);
    if (!src) {
        throw_err(env, "ksEval source must be a string");
        return NULL;
    }
    char err[512] = "";
    const int ok = kn_sdk_ks_eval(wrap->server, src, err, sizeof(err));
    free(src);
    if (!ok) {
        throw_err(env, err[0] ? err : "ksEval failed");
        return NULL;
    }
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_ks_load_bytecode(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "ksLoadBytecode(handle, buf, hmacKey?) requires at least 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    const uint8_t *buf = NULL;
    size_t len = 0;
    if (!get_bytes_view(env, argv[1], &buf, &len)) {
        throw_err(env, "ksLoadBytecode buf must be a Uint8Array, Buffer, or ArrayBuffer");
        return NULL;
    }
    const uint8_t *key = NULL;
    size_t key_len = 0;
    if (argc >= 3) {
        napi_valuetype kt = napi_undefined;
        if (napi_typeof(env, argv[2], &kt) == napi_ok && kt != napi_undefined && kt != napi_null) {
            if (!get_bytes_view(env, argv[2], &key, &key_len)) {
                throw_err(env, "ksLoadBytecode hmacKey must be a Uint8Array, Buffer, or ArrayBuffer");
                return NULL;
            }
        }
    }
    char err[512] = "";
    const int ok = kn_sdk_ks_load_bytecode(wrap->server, buf, len, key, key_len, err, sizeof(err));
    if (!ok) {
        throw_err(env, err[0] ? err : "ksLoadBytecode failed");
        return NULL;
    }
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_ks_call(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
        throw_err(env, "ksCall(handle, fnName, payloadJson?) requires at least 2 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    char *fn_name = dup_napi_string(env, argv[1], NULL);
    if (!fn_name) {
        throw_err(env, "ksCall fnName must be a string");
        return NULL;
    }
    char *payload = NULL;
    if (argc >= 3) {
        napi_valuetype pt = napi_undefined;
        if (napi_typeof(env, argv[2], &pt) == napi_ok && pt == napi_string) {
            payload = dup_napi_string(env, argv[2], NULL);
        }
    }
    const int ok = kn_sdk_ks_call(wrap->server, fn_name, payload);
    free(fn_name);
    free(payload);
    napi_value out = NULL;
    napi_get_boolean(env, ok != 0, &out);
    return out;
}

static napi_value fn_snapshot_json(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "snapshotJson(handle) requires a server handle");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;

    size_t cap = 16384;
    char *buf = NULL;
    size_t written = 0;
    while (cap <= 1024 * 1024) {
        buf = malloc(cap);
        if (!buf) {
            throw_err(env, "Out of memory");
            return NULL;
        }
        written = kn_sdk_server_snapshot_json(wrap->server, buf, cap);
        if (written > 0) break;
        free(buf);
        buf = NULL;
        cap *= 2;
    }
    if (!buf || written == 0) {
        free(buf);
        throw_err(env, "Failed to serialize server snapshot");
        return NULL;
    }
    napi_value out = NULL;
    napi_create_string_utf8(env, buf, written, &out);
    free(buf);
    return out;
}

static napi_value fn_emit_host_event(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value argv[4];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 3) {
        throw_err(env, "emitHostEvent(handle, uid, channel, payload?) requires at least 3 arguments");
        return NULL;
    }
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    int32_t uid = -1;
    napi_get_value_int32(env, argv[1], &uid);
    char *channel = dup_napi_string(env, argv[2], NULL);
    if (!channel) {
        throw_err(env, "channel must be a string");
        return NULL;
    }
    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    char *str_payload = NULL;
    if (argc >= 4) {
        napi_valuetype pt = napi_undefined;
        napi_typeof(env, argv[3], &pt);
        if (pt == napi_string) {
            str_payload = dup_napi_string(env, argv[3], &payload_len);
            payload = (const uint8_t *) str_payload;
        } else if (pt != napi_undefined && pt != napi_null) {
            get_bytes_view(env, argv[3], &payload, &payload_len);
        }
    }
    kn_sdk_emit_host_event(wrap->server, uid, channel, payload, payload_len);
    free(channel);
    free(str_payload);
    napi_value undef = NULL;
    napi_get_undefined(env, &undef);
    return undef;
}

static napi_value fn_ks_compile_bytecode(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "ksCompileBytecode(source, opts?) requires at least 1 argument");
        return NULL;
    }
    char *src = dup_napi_string(env, argv[0], NULL);
    if (!src) {
        throw_err(env, "ksCompileBytecode source must be a string");
        return NULL;
    }

    int side = 1; // server default
    uint32_t scramble_seed = 0;
    const uint8_t *hmac_key = NULL;
    size_t hmac_key_len = 0;

    if (argc >= 2) {
        napi_valuetype ot = napi_undefined;
        if (napi_typeof(env, argv[1], &ot) == napi_ok && ot == napi_object) {
            napi_value v = NULL;
            if (get_named_prop(env, argv[1], "side", &v)) {
                napi_valuetype st = napi_undefined;
                napi_typeof(env, v, &st);
                if (st == napi_string) {
                    char *sstr = dup_napi_string(env, v, NULL);
                    if (sstr) {
                        if (strcmp(sstr, "client") == 0) side = 0;
                        else if (strcmp(sstr, "shared") == 0) side = 2;
                        else side = 1;
                        free(sstr);
                    }
                } else if (st == napi_number) {
                    int32_t snum = 1;
                    napi_get_value_int32(env, v, &snum);
                    side = snum;
                }
            }
            if (get_named_prop(env, argv[1], "scrambleSeed", &v)) {
                napi_get_value_uint32(env, v, &scramble_seed);
            }
            if (get_named_prop(env, argv[1], "hmacKey", &v)) {
                napi_valuetype kt = napi_undefined;
                if (napi_typeof(env, v, &kt) == napi_ok && kt != napi_undefined && kt != napi_null) {
                    if (!get_bytes_view(env, v, &hmac_key, &hmac_key_len)) {
                        free(src);
                        throw_err(env, "hmacKey must be a Uint8Array, Buffer, or ArrayBuffer");
                        return NULL;
                    }
                }
            }
        }
    }

    char err[512] = "";
    const size_t needed = kn_sdk_ks_compile_bytecode(src, side, hmac_key, hmac_key_len,
                                                     scramble_seed, NULL, 0, err, sizeof(err));
    if (needed == 0) {
        free(src);
        throw_err(env, err[0] ? err : "ksCompileBytecode failed");
        return NULL;
    }

    void *buf_data = NULL;
    napi_value out = NULL;
    if (napi_create_buffer(env, needed, &buf_data, &out) != napi_ok || !buf_data) {
        free(src);
        throw_err(env, "Failed to allocate bytecode buffer");
        return NULL;
    }

    const size_t written = kn_sdk_ks_compile_bytecode(src, side, hmac_key, hmac_key_len,
                                                      scramble_seed, (uint8_t *) buf_data, needed,
                                                      err, sizeof(err));
    free(src);
    if (written == 0) {
        throw_err(env, err[0] ? err : "ksCompileBytecode write failed");
        return NULL;
    }
    return out;
}

static napi_value fn_ks_verify_bytecode(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) {
        throw_err(env, "ksVerifyBytecode(buf, hmacKey?) requires at least 1 argument");
        return NULL;
    }
    const uint8_t *buf = NULL;
    size_t len = 0;
    if (!get_bytes_view(env, argv[0], &buf, &len)) {
        throw_err(env, "ksVerifyBytecode buf must be a Uint8Array, Buffer, or ArrayBuffer");
        return NULL;
    }
    const uint8_t *key = NULL;
    size_t key_len = 0;
    if (argc >= 2) {
        napi_valuetype kt = napi_undefined;
        if (napi_typeof(env, argv[1], &kt) == napi_ok && kt != napi_undefined && kt != napi_null) {
            if (!get_bytes_view(env, argv[1], &key, &key_len)) {
                throw_err(env, "ksVerifyBytecode hmacKey must be a Uint8Array, Buffer, or ArrayBuffer");
                return NULL;
            }
        }
    }
    char err[512] = "";
    const int ok = kn_sdk_ks_verify_bytecode(buf, len, key, key_len, err, sizeof(err));
    napi_value obj = NULL;
    napi_create_object(env, &obj);
    napi_value ok_val = NULL;
    napi_get_boolean(env, ok != 0, &ok_val);
    napi_set_named_property(env, obj, "ok", ok_val);
    if (!ok && err[0]) {
        napi_value err_val = NULL;
        napi_create_string_utf8(env, err, NAPI_AUTO_LENGTH, &err_val);
        napi_set_named_property(env, obj, "error", err_val);
    }
    return obj;
}

static napi_value fn_player_count(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) return NULL;
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    napi_value out = NULL;
    napi_create_int32(env, kn_sdk_server_player_count(wrap->server), &out);
    return out;
}

static napi_value fn_client_count(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 1) return NULL;
    KnAddonServer *wrap = unwrap_server(env, argv[0], 0);
    if (!wrap) return NULL;
    napi_value out = NULL;
    napi_create_int32(env, kn_sdk_server_client_count(wrap->server), &out);
    return out;
}

// ------------------------------------------------------------------ module init

static napi_value init_addon(napi_env env, napi_value exports) {
    const napi_property_descriptor props[] = {
        {"createServer", NULL, fn_create_server, NULL, NULL, NULL, napi_default, NULL},
        {"destroy", NULL, fn_destroy, NULL, NULL, NULL, napi_default, NULL},
        {"step", NULL, fn_step, NULL, NULL, NULL, napi_default, NULL},
        {"connectClient", NULL, fn_connect_client, NULL, NULL, NULL, napi_default, NULL},
        {"disconnectClient", NULL, fn_disconnect_client, NULL, NULL, NULL, napi_default, NULL},
        {"pushRx", NULL, fn_push_rx, NULL, NULL, NULL, napi_default, NULL},
        {"popTx", NULL, fn_pop_tx, NULL, NULL, NULL, napi_default, NULL},
        {"drainEvents", NULL, fn_drain_events, NULL, NULL, NULL, napi_default, NULL},
        {"setDamageFilter", NULL, fn_set_damage_filter, NULL, NULL, NULL, napi_default, NULL},
        {"teleportPlayer", NULL, fn_teleport_player, NULL, NULL, NULL, napi_default, NULL},
        {"setPlayerFlags", NULL, fn_set_player_flags, NULL, NULL, NULL, napi_default, NULL},
        {"registerWeapon", NULL, fn_register_weapon, NULL, NULL, NULL, napi_default, NULL},
        {"ksEval", NULL, fn_ks_eval, NULL, NULL, NULL, napi_default, NULL},
        {"ksCompileBytecode", NULL, fn_ks_compile_bytecode, NULL, NULL, NULL, napi_default, NULL},
        {"ksVerifyBytecode", NULL, fn_ks_verify_bytecode, NULL, NULL, NULL, napi_default, NULL},
        {"ksLoadBytecode", NULL, fn_ks_load_bytecode, NULL, NULL, NULL, napi_default, NULL},
        {"ksCall", NULL, fn_ks_call, NULL, NULL, NULL, napi_default, NULL},
        {"snapshotJson", NULL, fn_snapshot_json, NULL, NULL, NULL, napi_default, NULL},
        {"emitHostEvent", NULL, fn_emit_host_event, NULL, NULL, NULL, napi_default, NULL},
        {"playerCount", NULL, fn_player_count, NULL, NULL, NULL, napi_default, NULL},
        {"clientCount", NULL, fn_client_count, NULL, NULL, NULL, napi_default, NULL},
    };
    napi_define_properties(env, exports, sizeof(props) / sizeof(props[0]), props);
    return exports;
}

NAPI_MODULE(NODE_GYP_MODULE_NAME, init_addon)
