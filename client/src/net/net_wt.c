// Web UDP transports: knet (shared/src/knet.c) over a browser datagram API, relayed 1:1 to
// the game server's UDP port (doc/transport.md). Two backends share the knet session below:
//   webrtc        unordered, unreliable DataChannel to net-bridge/rtc (net_rtc.c)
//   webtransport  WebTransport datagrams to net-bridge/wt (this file)
// net_web.c tries them in that order and falls back to its WebSocket path when a backend is
// not configured / not supported, or its session or knet handshake does not come up. A backend
// that failed to open is skipped for a while (WT_BACKOFF_*, doubling per consecutive failure)
// and tried again on the next connect after that; a session that came up and dropped is
// re-opened over the same transport first. Every attempt, failure (with its reason) and
// fallback is a client_net_note (browser console + in-game console).
// ?transport=ws (or an explicit ?ws=) skips both; ?transport=rtc / ?transport=wt keeps only
// that one (also with ?ws=, whose ?target= is reused; without one the gateway's default target).
//
// Everything runs on the main thread: the browser's datagram reader and a 10 ms interval
// timer (acks, resends, keepalive) call into C between frames.
#ifdef __EMSCRIPTEN__
#include <client.h>
#include <knet.h>
#include <knwp2.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WT_FAKE_FD 1                 // client->net_socket while the session is up (like net_web.c)
#define WT_OPEN_TIMEOUT 14000.0      // ms guard for the browser session to open (net_rtc.c has its own phase budgets)
#define WT_HANDSHAKE_TIMEOUT 3000.0  // ms for the knet handshake once the session is open
#define WT_RETRY_MILLIS 2000
#define WT_BACKOFF_FIRST 20.0        // s before a backend that failed to open is tried again
#define WT_BACKOFF_MAX 300.0         // ... doubling per consecutive failure up to this
#define WT_STABLE_SECONDS 10.0       // a knet session that lasted this long is not a quick drop (retry budget)
#define WT_STALL_RECONNECT_S 3.0     // seconds without inbound datagram before probing live reconnect
#define WT_RECONNECT_WINDOW_S 18.0   // total budget to migrate/rejoin seamlessly across edge restarts
#define WT_OPEN_ATTEMPT_STALL_S 4.0  // max wait for a single reconnect transport open attempt
#define WT_MIGRATE_TIMEOUT_S 2.5     // max wait for KNET_MIGRATE_ACK before falling back to fresh handshake
#define WT_MIGRATE_RESEND_S 0.15     // resend KNET_MIGRATE every 150 ms while migrating
static int g_wt_quick_drops;         // consecutive knet sessions lost within WT_STABLE_SECONDS (NET_RETRY_BUDGET)

enum { WT_IDLE, WT_OPENING, WT_HANDSHAKE, WT_UP, WT_RECONNECTING, WT_MIGRATING };

// Pluggable host datagram transport (Module.knSdkTransport) for embedded WASM builds.
// When Module.knSdkTransport is provided, knet datagrams route directly through the host's
// open/send/close callbacks with zero dependency on play.krunk.io.
EM_JS(int, kn_sdk_dg_wanted, (void), {
    if (typeof Module === 'undefined' || !Module.knSdkTransport) return 0;
    const t = Module.knSdkTransport;
    return (typeof t.open === 'function' && typeof t.send === 'function') ? 1 : 0;
});

EM_JS(void, kn_sdk_dg_open, (const char *target_c, int gen), {
    if (typeof Module === 'undefined' || !Module.knSdkTransport) {
        _kn_dg_on_fail(gen, stringToNewUTF8('no Module.knSdkTransport configured'));
        return;
    }
    const t = Module.knSdkTransport;
    const target = UTF8ToString(target_c) || (Module.knSdkTarget || '');
    Module._knSdkActiveTransport = t;
    Module.knSdkTransportGen = gen;
    try {
        t.open(target, {
            onOpen: () => {
                if (Module.knSdkTransportGen === gen) _kn_dg_on_open(gen);
            },
            onDatagram: (data) => {
                if (Module.knSdkTransportGen !== gen || !data) return;
                const u8 = data instanceof Uint8Array ? data
                    : ArrayBuffer.isView(data) ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
                    : new Uint8Array(data);
                if (u8.byteLength <= 0) return;
                const RX_SCRATCH_CAP = 2048;
                let ptr = 0;
                let owned = false;
                if (u8.byteLength <= RX_SCRATCH_CAP) {
                    if (!Module.knSdkRxBuf) Module.knSdkRxBuf = _malloc(RX_SCRATCH_CAP);
                    ptr = Module.knSdkRxBuf;
                }
                if (!ptr) {
                    ptr = _malloc(u8.byteLength);
                    owned = true;
                }
                if (!ptr) return;
                HEAPU8.set(u8, ptr);
                _kn_dg_on_datagram(gen, ptr, u8.byteLength);
                if (owned) _free(ptr);
            },
            onClose: () => {
                if (Module.knSdkTransportGen === gen) _kn_dg_on_close(gen);
            },
            onFail: (reason) => {
                if (Module.knSdkTransportGen === gen) {
                    _kn_dg_on_fail(gen, stringToNewUTF8(String(reason || 'transport failed')));
                }
            }
        });
    } catch (e) {
        _kn_dg_on_fail(gen, stringToNewUTF8(String(e && e.message ? e.message : e)));
    }
});

EM_JS(void, kn_sdk_dg_send, (const uint8_t *data, int length), {
    if (typeof Module === 'undefined' || length <= 0) return;
    const t = Module._knSdkActiveTransport || Module.knSdkTransport;
    if (!t || typeof t.send !== 'function') return;
    try {
        const copy = new Uint8Array(HEAPU8.subarray(data, data + length));
        t.send(copy);
    } catch (e) {}
});

EM_JS(void, kn_sdk_dg_close, (void), {
    if (typeof Module === 'undefined') return;
    Module.knSdkTransportGen = 0;
    const t = Module._knSdkActiveTransport;
    Module._knSdkActiveTransport = null;
    if (!t) return;
    try {
        if (typeof t.close === 'function') t.close();
    } catch (e) {}
});

static const NetDgramBackend net_sdk_transport_backend = {
    .name = "sdk-transport",
    .wanted = kn_sdk_dg_wanted,
    .open = kn_sdk_dg_open,
    .send = kn_sdk_dg_send,
    .close = kn_sdk_dg_close,
    .abort = kn_sdk_dg_close,
    .describe = NULL,
};

#ifdef KN_SDK_EMBED
// Lean embed builds use only the host-provided transport (zero dependency on play.krunk.io).
static const NetDgramBackend *const g_backends[] = {&net_sdk_transport_backend};
#else
// Prefer host-injected SDK transport when present; otherwise use holyWisp 0-byte raw UDP (/knet/).
static const NetDgramBackend *const g_backends[] = {&net_sdk_transport_backend, &net_wisp_backend};
#endif
#define WT_BACKEND_COUNT ((int) (sizeof(g_backends) / sizeof(g_backends[0])))

static struct {
    int state;
    const NetDgramBackend *backend; // the session's (or the attempt's) transport
    int gen;                        // id of the current browser session (stale callbacks are ignored)
    struct {
        int failures;               // consecutive failed opens (0 once a session came up)
        double failed_at, retry_at; // wt_now() of the last failure / before which it is skipped
        char reason[192];           // why the last open failed
        int skip_noted;             // the "skipped" note was printed for this failure
    } health[WT_BACKEND_COUNT];
    char fail_reason[192];          // kn_dg_on_fail's reason for the wt_finish that follows
    double opened_at, up_at;
    Client *client;
    uint32_t salt;
    double handshake_started, handshake_sent;
    uint8_t handshake_out[64];
    size_t handshake_length;
    long interval;
    int reconnect_pending;
    int seamless_retry_pending;
    int closing;         // net_wt_close: the caller decides what comes next
    int had_live_game;
    int joined;
    int reconnect_attempts;
    uint64_t resume_key;
    uint64_t migrate_seq;
    double reconnect_started;
    double attempt_started_at;
    double migrate_started, migrate_sent;
    uint8_t migrate_out[KNET_MIGRATE_SIZE];
    char active_target[128];
    KnetConn conn;
    KnetSim sim;
    int knwp2_enabled;
    knwp2_pred_config_t knwp2_cfg;
    knwp2_s2c_state_t knwp2_s2c;
    knwp2_s2c_frame_t knwp2_frame;
} g_wt;

static double wt_now(void) { return emscripten_get_now() / 1000.0; }
static void wt_tick(void *user);

// ------------------------------------------------------------------ browser side
// The page's ?ws= parameter ("" when absent), malloc'd.
EM_JS(char *, kn_page_ws_param, (void), {
    let ws = "";
    try { ws = new URLSearchParams(location.search).get('ws') || ""; } catch (e) {}
    return stringToNewUTF8(ws);
});

// ------------------------------------------------------------------ knet glue
static void wt_emit(void *user, const uint8_t *data, const size_t length) {
    (void) user;
    if (g_wt.backend) g_wt.backend->send(data, (int) length);
}

int net_wt_knwp2_active(void) { return g_wt.knwp2_enabled; }

static const char *wt_name(void) { return g_wt.backend ? g_wt.backend->name : "datagram transport"; }

static const char *wt_label_of(const NetDgramBackend *backend) {
    if (backend == &net_sdk_transport_backend) return "SDK transport";
    return backend == &net_wisp_backend ? "holyWisp" : "datagram transport";
}

static void wt_backend_close(void) {
    if (g_wt.backend) g_wt.backend->close();
}

static void wt_backend_abort(void) {
    if (g_wt.backend && g_wt.backend->abort) g_wt.backend->abort();
    else wt_backend_close();
}

static void wt_start_fresh_handshake(void) {
    g_wt.state = WT_HANDSHAKE;
    g_wt.salt = (uint32_t) (emscripten_random() * 4294967295.0) | 1u;
    g_wt.handshake_length = knet_build_connect_request(g_wt.handshake_out, g_wt.salt);
    g_wt.handshake_started = wt_now();
    g_wt.handshake_sent = -1.0;
    wt_tick(NULL);
}

static int wt_backend_index(const NetDgramBackend *backend) {
    for (int i = 0; i < WT_BACKEND_COUNT; i++) {
        if (g_backends[i] == backend) return i;
    }
    return -1;
}

static void wt_deliver_knwp2_s2c(Client *client, const knwp2_s2c_frame_t *frame, const uint8_t flags) {
    if (flags & KNWP2_WIRE_FLAG_FRAME_START) {
        NetPacket marker = {0};
        marker.type = NET_PACKET_STATE_DELTA;
        marker.length = 2;
        marker.payload[0] = (uint8_t) NET_SD_FRAME_START;
        marker.payload[1] = 0;
        client_net_queue_packet(client, &marker);
    }
    for (uint16_t i = 0; i < frame->player_count; i++) {
        const knwp2_player_state_t *ps = &frame->players[i];
        NetStatePacket st = {0};
        st.uid = (int32_t) ps->sid;
        st.active = ps->active;
        st.position[0] = (float) ps->pos[0] / 1000.0f;
        st.position[1] = (float) ps->pos[1] / 1000.0f;
        st.position[2] = (float) ps->pos[2] / 1000.0f;
        st.velocity[0] = (float) ps->vel[0] / 1000.0f;
        st.velocity[1] = (float) ps->vel[1] / 1000.0f;
        st.velocity[2] = (float) ps->vel[2] / 1000.0f;
        st.direction[0] = (float) ps->pitch / 100000.0f;
        st.direction[1] = (float) ps->yaw / 100000.0f;
        st.health = (float) ps->hp_x10 / 10.0f;
        st.loadout_index = (int32_t) ps->weapon;
        st.aim_val = (float) ps->aim_x255 / 255.0f;
        st.crouch_val = (float) ps->crouch_x1000 / 1000.0f;
        st.step_val = (float) ps->step_val_x256 / 256.0f;
        st.on_ground = ps->on_ground;
        st.grapple_active = ps->grapple_active;
        if (ps->grapple_active) {
            st.grapple[0] = (float) ps->grapple[0] / 1000.0f;
            st.grapple[1] = (float) ps->grapple[1] / 1000.0f;
            st.grapple[2] = (float) ps->grapple[2] / 1000.0f;
        }
        st.ping = (float) ps->ping_ms;
        NetPacket p;
        p.type = NET_PACKET_STATE;
        p.length = (uint16_t) NET_STATE_PACKET_V2_SIZE;
        memcpy(p.payload, &st, NET_STATE_PACKET_V2_SIZE);
        client_net_queue_packet(client, &p);
    }
}

static void wt_deliver(void *user, const uint8_t type, const uint8_t *payload, const uint16_t length) {
    Client *client = user;
    if (length > NET_MAX_PAYLOAD) return;
    if (type == KNWP2_NET_PACKET_TYPE && knwp2_wire_is_magic(payload, length)) {
        uint8_t flags = 0;
        const uint8_t kind = knwp2_wire_sniff_kind(payload, length, &flags);
        (void) flags;
        if (kind == KNWP2_WIRE_CAP_ACK) {
            uint8_t rk = 0, rv = 0, rp = 0, rc = 0;
            if (knwp2_wire_cap_decode(payload, length, &rk, &rv, &rp, &rc) >= 0) {
                g_wt.knwp2_enabled = 1;
                knwp2_default_config(&g_wt.knwp2_cfg);
                knwp2_s2c_reset(&g_wt.knwp2_s2c);
            }
            return;
        }
        if (kind == KNWP2_WIRE_S2C) {
            uint8_t s2c_flags = 0;
            if (knwp2_wire_decode_s2c(&g_wt.knwp2_s2c, payload, length, &g_wt.knwp2_cfg, &g_wt.knwp2_frame, &s2c_flags) >= 0) {
                wt_deliver_knwp2_s2c(client, &g_wt.knwp2_frame, s2c_flags);
            }
            return;
        }
        return;
    }
    NetPacket packet;
    packet.type = type;
    packet.length = length;
    if (length) memcpy(packet.payload, payload, length);
    client_net_log_packet("<=", packet.type, packet.payload, packet.length);
    if (packet.type == NET_PACKET_INIT) g_wt.joined = 1;
    if (packet.type == NET_PACKET_PING && packet.length == sizeof(NetPingPacket)) { // "pi" -> "po" at once
        client_net_log_packet("=>", NET_PACKET_PONG, packet.payload, packet.length);
        knet_conn_send(&g_wt.conn, NET_PACKET_PONG, packet.payload, packet.length, KNET_SEND_REDUNDANT);
        knet_conn_flush(&g_wt.conn, wt_now(), wt_emit, NULL);
        return;
    }
    client_net_queue_packet(client, &packet);
}

static void wt_reconnect_later(void *user) {
    Client *client = user;
    g_wt.reconnect_pending = 0;
    if (client->net_should_quit || client->offline || client->net_hold_retry) return;
    net_web_connect(client);
}

static void wt_stop_timer(void) {
    if (g_wt.interval) emscripten_clear_interval(g_wt.interval);
    g_wt.interval = 0;
}

// The session (or the attempt) is over. Before UP: the next backend, else the WebSocket path.
EM_JS(int, kn_dg_online, (void), { return typeof navigator === 'undefined' || navigator.onLine !== false ? 1 : 0; });

// Why a live knet session ended, for the error screen (client_net_set_drop): the reasons below
// come from wt_tick / wt_receive / kn_dg_on_close and net_rtc.c's fail().
static void wt_explain(Client *client, const char *why) {
    const char *label = wt_label_of(g_wt.backend);
    // the WebRTC gateway's own reason (its kn-rtc-close notice, net_rtc.c fail): shown as it said it
    const char *said = strstr(why, "(the gateway said: ");
    if (!kn_dg_online()) client_net_set_drop(client, "offline", 0, "your network is offline (the browser reports no connection)");
    else if (said) {
        char reason[160];
        snprintf(reason, sizeof(reason), "%s", said + strlen("(the gateway said: "));
        const size_t n = strlen(reason);
        if (n && reason[n - 1] == ')') reason[n - 1] = 0;
        client_net_set_drop(client, "gateway", 0, "the connection gateway closed the connection: %s (%s)", reason, label);
    } else if (strstr(why, "no datagram")) client_net_set_drop(client, "timeout", 0, "no data from the server for %.0f s (%s)", KNET_TIMEOUT, label);
    else if (strstr(why, "no join answer"))
        client_net_set_drop(client, "join", 0, "Lost connection to the server (no answer to the join within %d s)", NET_JOIN_TIMEOUT_SECONDS);
    else if (strstr(why, "server closed")) client_net_set_drop(client, "closed", 0, "the server closed the connection");
    else if (strstr(why, "ICE") || strstr(why, "peer connection") || strstr(why, "DTLS"))
        client_net_set_drop(client, "ice", 0, "the network path to the connection gateway was lost (%s: %s)", label, why);
    else if (strstr(why, "gateway")) client_net_set_drop(client, "gateway", 0, "the connection gateway closed the connection (%s)", label);
    else if (strstr(why, "overflow")) client_net_set_drop(client, "overflow", 0, "the connection fell too far behind (transport overflow)");
    else client_net_set_drop(client, "closed", 0, "%s (%s)", why, label);
}

static void wt_finish(const char *why) {
    Client *client = g_wt.client;
    const int was_up = g_wt.state == WT_UP || g_wt.state == WT_RECONNECTING || g_wt.state == WT_MIGRATING || g_wt.had_live_game;
    const int was_attempt = g_wt.state != WT_IDLE && !was_up;
    if (g_wt.state == WT_IDLE) return;
    wt_stop_timer();
    if (client) client->net_reconnecting = 0;
    if (was_up && client && !g_wt.closing) wt_explain(client, why);
    if (was_up) {
        if (g_wt.conn.token) {
            uint8_t bye[8];
            const size_t bye_len = knet_build_disconnect(bye, g_wt.conn.token);
            for (int i = 0; i < 3; i++) wt_emit(NULL, bye, bye_len);
        }
        client_net_note(g_wt.closing ? NET_NOTE_INFO : NET_NOTE_WARN,
                        "%s session ended after %.0f s (%s; sent %llu / received %llu datagrams, %llu resent segments, rtt %d ms)", wt_name(),
                        wt_now() - g_wt.up_at, why, (unsigned long long) g_wt.conn.stats.datagrams_sent,
                        (unsigned long long) g_wt.conn.stats.datagrams_received, (unsigned long long) g_wt.conn.stats.segments_resent,
                        knet_conn_rtt_ms(&g_wt.conn));
        knet_conn_free(&g_wt.conn);
    }
    g_wt.state = WT_IDLE;
    g_wt.had_live_game = 0;
    g_wt.joined = 0;
    g_wt.resume_key = 0;
    if (g_wt.closing) wt_backend_close();
    else wt_backend_abort();
    if (!client || g_wt.closing) {
        if (was_up && client) {
            pthread_mutex_lock(&client->net_lock);
            client->net_socket = -1;
            pthread_mutex_unlock(&client->net_lock);
            on_client_socket_disconnect(client);
        }
        return;
    }

    if (was_up) {
        pthread_mutex_lock(&client->net_lock);
        client->net_socket = -1;
        pthread_mutex_unlock(&client->net_lock);
        on_client_socket_disconnect(client);
        // the retry budget: sessions that keep dropping right away (not one that lasted) give up
        g_wt_quick_drops = wt_now() - g_wt.up_at < WT_STABLE_SECONDS ? g_wt_quick_drops + 1 : 1;
        if (g_wt_quick_drops >= NET_RETRY_BUDGET && !client->net_should_quit && !client->offline && !client->net_hold_retry) {
            client_net_give_up(client, g_wt_quick_drops);
        } else if (!g_wt.reconnect_pending && !client->net_should_quit && !client->offline && !client->net_hold_retry) {
            g_wt.reconnect_pending = 1; // the same transport first (net_wt_connect: it is healthy)
            client_net_note(NET_NOTE_INFO, "reconnecting in %d s (%s first)", WT_RETRY_MILLIS / 1000, wt_label_of(g_wt.backend));
            emscripten_async_call(wt_reconnect_later, client, WT_RETRY_MILLIS);
        }
    } else if (was_attempt) {
        const int index = wt_backend_index(g_wt.backend);
        if (g_wt.backend == &net_wisp_backend) {
            int failures = 1;
            if (index >= 0) {
                failures = ++g_wt.health[index].failures;
                g_wt.health[index].failed_at = wt_now();
                g_wt.health[index].retry_at = 0.0; // /native is retired: never blacklist /knet/
                snprintf(g_wt.health[index].reason, sizeof(g_wt.health[index].reason), "%s", why);
            }
            if (failures >= NET_RETRY_BUDGET && !client->net_should_quit && !client->offline && !client->net_hold_retry) {
                client_net_give_up(client, failures);
            } else if (!g_wt.reconnect_pending && !client->net_should_quit && !client->offline && !client->net_hold_retry) {
                static const int initial_delays[] = {200, 400, 800, 1500, 2000};
                const int di = failures - 1 < 4 ? failures - 1 : 4;
                const int delay_ms = initial_delays[di < 0 ? 0 : di];
                g_wt.reconnect_pending = 1;
                client_net_note(NET_NOTE_WARN, "%s unavailable (%s); retrying %s in %d ms", wt_name(), why, wt_label_of(g_wt.backend),
                                delay_ms);
                emscripten_async_call(wt_reconnect_later, client, delay_ms);
            }
            return;
        }
        double wait = WT_BACKOFF_FIRST;
        if (index >= 0) {
            g_wt.health[index].failures++;
            for (int i = 1; i < g_wt.health[index].failures && wait < WT_BACKOFF_MAX; i++) wait *= 2.0;
            if (wait > WT_BACKOFF_MAX) wait = WT_BACKOFF_MAX;
            g_wt.health[index].failed_at = wt_now();
            g_wt.health[index].retry_at = wt_now() + wait;
            snprintf(g_wt.health[index].reason, sizeof(g_wt.health[index].reason), "%s", why);
            g_wt.health[index].skip_noted = 1; // this note says it already
        }
        // (wt-e2e.js counts "unavailable (...), trying the next transport")
        client_net_note(NET_NOTE_WARN, "%s unavailable (%s), trying the next transport; %s again in %.0f s", wt_name(), why, wt_label_of(g_wt.backend),
                        wait);
        if (!client->net_should_quit && !client->offline) net_web_connect(client); // next backend, else the WebSocket
    }
}

static void wt_seamless_retry_later(void *user) {
    Client *client = user;
    g_wt.seamless_retry_pending = 0;
    if (g_wt.state != WT_RECONNECTING || g_wt.closing || !client || client != g_wt.client || client->net_should_quit || client->offline ||
        client->net_hold_retry) {
        return;
    }
    if (!g_wt.backend) {
        wt_finish("no datagram backend available");
        return;
    }
    g_wt.gen++;
    g_wt.attempt_started_at = wt_now();
    g_wt.backend->open(g_wt.active_target, g_wt.gen);
}

static void wt_begin_reconnect(const char *why) {
    Client *client = g_wt.client;
    if (!client || g_wt.closing || client->net_should_quit || client->offline || client->net_hold_retry) {
        wt_finish(why);
        return;
    }
    const double now = wt_now();
    if (g_wt.state == WT_UP) {
        g_wt.reconnect_started = now;
        g_wt.reconnect_attempts = 0;
        client->net_reconnecting = 1;
        client_net_note(NET_NOTE_INFO, "%s connection interrupted (%s); preserving game state and reconnecting", wt_name(), why);
    } else if (now - g_wt.reconnect_started >= WT_RECONNECT_WINDOW_S) {
        wt_finish("could not reconnect after edge restart");
        return;
    }
    wt_backend_abort();
    g_wt.state = WT_RECONNECTING;
    g_wt.attempt_started_at = 0.0;
    g_wt.migrate_seq++;
    if (!g_wt.seamless_retry_pending) {
        static const int delays_ms[] = {50, 150, 300, 500, 1000};
        const int idx = g_wt.reconnect_attempts < 4 ? g_wt.reconnect_attempts : 4;
        const int delay_ms = delays_ms[idx < 0 ? 0 : idx];
        g_wt.reconnect_attempts++;
        g_wt.seamless_retry_pending = 1;
        emscripten_async_call(wt_seamless_retry_later, client, delay_ms);
    }
}

static void wt_tick(void *user) {
    (void) user;
    const double now = wt_now();
    if (g_wt.state == WT_OPENING) {
        if ((now - g_wt.opened_at) * 1000.0 > WT_OPEN_TIMEOUT) wt_finish("the browser session did not open in time");
        return;
    }
    if (g_wt.state == WT_HANDSHAKE) {
        if ((now - g_wt.handshake_started) * 1000.0 > WT_HANDSHAKE_TIMEOUT) {
            if (g_wt.reconnect_started > 0.0) {
                wt_begin_reconnect("knet handshake timed out during edge restart");
                return;
            }
            wt_finish("no knet handshake answer from the game server through the gateway");
            return;
        }
        if (now - g_wt.handshake_sent >= KNET_HANDSHAKE_RESEND) {
            wt_emit(NULL, g_wt.handshake_out, g_wt.handshake_length);
            g_wt.handshake_sent = now;
        }
        return;
    }
    if (g_wt.state == WT_RECONNECTING) {
        if (now - g_wt.reconnect_started >= WT_RECONNECT_WINDOW_S) {
            wt_finish("could not reconnect after edge restart");
            return;
        }
        if (g_wt.attempt_started_at > 0.0 && !g_wt.seamless_retry_pending && now - g_wt.attempt_started_at >= WT_OPEN_ATTEMPT_STALL_S) {
            wt_begin_reconnect("reconnect open attempt stalled");
        }
        return;
    }
    if (g_wt.state == WT_MIGRATING) {
        if (now - g_wt.reconnect_started >= WT_RECONNECT_WINDOW_S) {
            wt_finish("could not migrate session after edge restart");
            return;
        }
        if (now - g_wt.migrate_started >= WT_MIGRATE_TIMEOUT_S) {
            Client *client = g_wt.client;
            client_net_note(NET_NOTE_WARN, "%s peer migration timed out; starting fresh handshake on open link", wt_name());
            if (client && client->in_game && client->me) client->net_auto_play_on_connect = 1;
            knet_conn_free(&g_wt.conn);
            g_wt.resume_key = 0;
            g_wt.had_live_game = 0;
            wt_start_fresh_handshake();
            return;
        }
        if (now - g_wt.migrate_sent >= WT_MIGRATE_RESEND_S) {
            wt_emit(NULL, g_wt.migrate_out, KNET_MIGRATE_SIZE);
            g_wt.migrate_sent = now;
        }
        return;
    }
    if (g_wt.state != WT_UP) return;
    if (!g_wt.joined && now - g_wt.up_at >= (double) NET_JOIN_TIMEOUT_SECONDS) {
        wt_finish("no join answer");
        return;
    }
    if (now - g_wt.conn.last_received_at >= WT_STALL_RECONNECT_S) {
        wt_begin_reconnect("no datagram from the server for 3 s");
        return;
    }
    if (g_wt.conn.failed) {
        wt_finish("transport overflow");
        return;
    }
    knet_conn_flush(&g_wt.conn, now, wt_emit, NULL);
}

static void wt_tick_interval(void *user) { wt_tick(user); }

// The browser session is open (DataChannel open / WebTransport ready): start the knet handshake.
EMSCRIPTEN_KEEPALIVE void kn_dg_on_open(const int gen) {
    if (gen != g_wt.gen) return;
    if (g_wt.state == WT_OPENING) {
        wt_start_fresh_handshake();
        return;
    }
    if (g_wt.state == WT_RECONNECTING) {
        if (g_wt.resume_key && g_wt.had_live_game && g_wt.conn.token) {
            g_wt.state = WT_MIGRATING;
            g_wt.migrate_seq++;
            knet_build_migrate(g_wt.migrate_out, g_wt.conn.token, g_wt.migrate_seq, g_wt.resume_key);
            g_wt.migrate_started = wt_now();
            g_wt.migrate_sent = g_wt.migrate_started;
            wt_emit(NULL, g_wt.migrate_out, KNET_MIGRATE_SIZE);
        } else {
            Client *client = g_wt.client;
            if (client && client->in_game && client->me) client->net_auto_play_on_connect = 1;
            if (g_wt.had_live_game) knet_conn_free(&g_wt.conn);
            g_wt.resume_key = 0;
            g_wt.had_live_game = 0;
            wt_start_fresh_handshake();
        }
    }
}

static void wt_handshake_datagram(const uint8_t *data, const size_t length) {
    uint8_t out[64];
    const size_t answer = knet_client_answer_challenge(data, length, g_wt.salt, out);
    if (answer) {
        memcpy(g_wt.handshake_out, out, answer);
        g_wt.handshake_length = answer;
        wt_emit(NULL, out, answer);
        g_wt.handshake_sent = wt_now();
        return;
    }
    uint32_t token = 0;
    uint64_t resume_key = 0;
    char reason[128] = "";
    const int accepted = knet_client_read_accept_ex(data, length, g_wt.salt, &token, &resume_key, reason, sizeof(reason));
    if (accepted < 0) {
        char message[160];
        snprintf(message, sizeof(message), "Server refused the connection: %s", reason[0] ? reason : "denied");
        on_client_socket_failed(g_wt.client, message);
        g_wt.state = WT_IDLE; // a refusal is final for this attempt: no WebSocket retry
        wt_stop_timer();
        wt_backend_close();
        return;
    }
    if (accepted == 0) return;

    Client *client = g_wt.client;
    knet_conn_init(&g_wt.conn, token, wt_now());
    knet_sim_from_env(&g_wt.sim, ((uint64_t) token << 32) | g_wt.salt);
    g_wt.state = WT_UP;
    g_wt.up_at = wt_now();
    g_wt.joined = 0;
    g_wt.resume_key = resume_key;
    g_wt.had_live_game = 1;
    g_wt.reconnect_attempts = 0;
    g_wt.reconnect_started = 0.0;
    client->net_reconnecting = 0;
    const int index = wt_backend_index(g_wt.backend);
    if (index >= 0) g_wt.health[index].failures = 0;
    pthread_mutex_lock(&client->net_lock);
    client->net_socket = WT_FAKE_FD;
    pthread_mutex_unlock(&client->net_lock);
    // (tests grep "<name> session established")
    client_net_note(NET_NOTE_INFO, "%s session established (token %08x) in %.0f ms: game transport %s", wt_name(), token,
                    (g_wt.up_at - g_wt.opened_at) * 1000.0, wt_label_of(g_wt.backend));
    on_client_socket_connect(client);
    const NetHelloPacket hello = net_hello_make(); // the minor gates the v7 packets (KrunkScript 200-203), the patch WP-C sizes, the mask the rulesets
    client_net_send_packet(WT_FAKE_FD, NET_PACKET_HELLO, &hello, sizeof(hello));
    {
        g_wt.knwp2_enabled = 0;
        knwp2_default_config(&g_wt.knwp2_cfg);
        knwp2_s2c_reset(&g_wt.knwp2_s2c);
        uint8_t cap[KNWP2_WIRE_CAP_SIZE];
        const int cap_len = knwp2_wire_cap_encode((uint8_t) KNWP2_PROFILE_WEBTRANSPORT, (uint8_t) KNWP2_CAP_ALL, cap, sizeof(cap));
        if (cap_len > 0) client_net_send_packet(WT_FAKE_FD, KNWP2_NET_PACKET_TYPE, cap, (uint16_t) cap_len);
    }
    client_net_send_join(client, WT_FAKE_FD); // brain ticket / session / guest name (net_join.c)
}

static void wt_receive(void *user, const uint8_t *data, const size_t length) {
    (void) user;
    int closed = 0;
    knet_conn_receive(&g_wt.conn, data, length, wt_now(), wt_deliver, g_wt.client, &closed);
    if (closed) {
        g_wt.had_live_game = 0; // explicit server/knet disconnect ends the session cleanly
        wt_finish("server closed the session");
    }
}

EMSCRIPTEN_KEEPALIVE void kn_dg_on_datagram(const int gen, const uint8_t *data, const int length) {
    if (gen != g_wt.gen || length <= 0) return;
    if (g_wt.state == WT_HANDSHAKE) {
        wt_handshake_datagram(data, (size_t) length);
        return;
    }
    if (g_wt.state == WT_MIGRATING) {
        if (knet_read_migrate_ack(data, (size_t) length, g_wt.conn.token, g_wt.migrate_seq)) {
            g_wt.conn.last_received_at = wt_now();
            g_wt.state = WT_UP;
            g_wt.reconnect_attempts = 0;
            g_wt.reconnect_started = 0.0;
            if (g_wt.client) g_wt.client->net_reconnecting = 0;
            knet_conn_flush(&g_wt.conn, wt_now(), wt_emit, NULL);
            client_net_note(NET_NOTE_INFO, "%s session seamlessly migrated (token %08x, state preserved)", wt_name(), g_wt.conn.token);
            return;
        }
        if (knet_read_reset(data, (size_t) length, g_wt.conn.token)) {
            Client *client = g_wt.client;
            client_net_note(NET_NOTE_WARN, "%s server peer reset (token %08x); rejoining cleanly", wt_name(), g_wt.conn.token);
            if (client && client->in_game && client->me) client->net_auto_play_on_connect = 1;
            if (client) client->net_reconnecting = 0;
            knet_conn_free(&g_wt.conn);
            g_wt.resume_key = 0;
            g_wt.had_live_game = 0;
            g_wt.reconnect_started = 0.0;
            wt_start_fresh_handshake();
            return;
        }
        if (data[0] == KNET_DATA && knet_datagram_token(data, (size_t) length) == g_wt.conn.token) {
            // MIGRATE_ACK was lost but server already updated peer->addr and is streaming KNET_DATA.
            g_wt.state = WT_UP;
            g_wt.reconnect_attempts = 0;
            g_wt.reconnect_started = 0.0;
            if (g_wt.client) g_wt.client->net_reconnecting = 0;
            client_net_note(NET_NOTE_INFO, "%s session seamlessly resumed on server data (token %08x)", wt_name(), g_wt.conn.token);
        } else {
            return;
        }
    }
    if (g_wt.state != WT_UP) return;
    knet_sim_filter(&g_wt.sim, data, (size_t) length, wt_receive, NULL);
    if (g_wt.state == WT_UP) knet_conn_flush(&g_wt.conn, wt_now(), wt_emit, NULL); // acks ride on whatever is due
}

EMSCRIPTEN_KEEPALIVE void kn_dg_on_close(const int gen) {
    if (gen != g_wt.gen) return;
    if (g_wt.state == WT_UP || g_wt.state == WT_RECONNECTING || g_wt.state == WT_MIGRATING) {
        wt_begin_reconnect("the gateway closed the session");
        return;
    }
    if (g_wt.state == WT_HANDSHAKE && g_wt.reconnect_started > 0.0) {
        wt_begin_reconnect("gateway closed during rejoin handshake");
        return;
    }
    wt_finish(g_wt.state == WT_OPENING ? "could not open a session" : "the gateway closed the session");
}

// The page is going away (net_rtc.c's pagehide): the knet goodbye goes out before the browser
// drops the connection without a word, so the game server frees the player at once instead of
// keeping it for KNET_TIMEOUT.
EMSCRIPTEN_KEEPALIVE void kn_dg_bye(void) {
    if (g_wt.state != WT_UP && g_wt.state != WT_MIGRATING) return;
    if (!g_wt.conn.token) return;
    uint8_t bye[8];
    const size_t bye_len = knet_build_disconnect(bye, g_wt.conn.token);
    for (int i = 0; i < 3; i++) wt_emit(NULL, bye, bye_len);
}

// The backend's own verdict (net_rtc.c: signaling refused, UDP blocked, ICE lost, ...), as a
// malloc'd string; the browser console already has the full diagnostics.
EMSCRIPTEN_KEEPALIVE void kn_dg_on_fail(const int gen, char *reason) {
    snprintf(g_wt.fail_reason, sizeof(g_wt.fail_reason), "%s", reason ? reason : "failed");
    free(reason);
    if (gen != g_wt.gen) return;
    if (g_wt.state == WT_UP || g_wt.state == WT_RECONNECTING || g_wt.state == WT_MIGRATING) {
        wt_begin_reconnect(g_wt.fail_reason);
        return;
    }
    wt_finish(g_wt.fail_reason);
}

// A progress line from the backend (malloc'd), for the in-game console.
EMSCRIPTEN_KEEPALIVE void kn_dg_note(const int gen, const int level, char *text) {
    if (gen == g_wt.gen && text) client_net_note(level, "%s", text);
    free(text);
}

// ------------------------------------------------------------------ net_web.c hooks
// The brain's /native?target=host:port pick, reused as the relay's target.
static void wt_target_from(const char *ws_url, char *out, const size_t size) {
    out[0] = 0;
    const char *t = ws_url ? strstr(ws_url, "target=") : NULL;
    if (!t) return;
    t += 7;
    size_t n = strcspn(t, "&#");
    if (n >= size) n = size - 1;
    memcpy(out, t, n);
    out[n] = 0;
    for (char *p = out; *p; p++) { // %3A -> ':' (the only escape a host:port needs)
        if (p[0] == '%' && p[1] == '3' && (p[2] == 'A' || p[2] == 'a')) {
            *p = ':';
            memmove(p + 1, p + 3, strlen(p + 3) + 1);
        }
    }
}

// 1 = a datagram session (WebRTC, else WebTransport) is being opened or is up; 0 = use the
// WebSocket.
int net_wt_connect(Client *client) {
    if (client) g_wt.client = client;
    if (g_wt.state != WT_IDLE) return 1;
    const NetDgramBackend *backend = NULL;
    const double now = wt_now();
    for (int i = 0; i < WT_BACKEND_COUNT && !backend; i++) {
        if (!g_backends[i]->wanted()) continue;
        if (now < g_wt.health[i].retry_at) {
            if (!g_wt.health[i].skip_noted)
                client_net_note(NET_NOTE_INFO, "%s skipped: it failed %.0f s ago (%s); next try in %.0f s", g_backends[i]->name,
                                now - g_wt.health[i].failed_at, g_wt.health[i].reason, g_wt.health[i].retry_at - now);
            g_wt.health[i].skip_noted = 1;
            continue;
        }
        backend = g_backends[i];
    }
    if (!backend) return 0;
    g_wt.client = client;
    g_wt.backend = backend;
    g_wt.gen++;
    g_wt.state = WT_OPENING;
    g_wt.opened_at = wt_now();
    g_wt.resume_key = 0;
    g_wt.had_live_game = 0;
    g_wt.migrate_seq = 0;
    g_wt.reconnect_started = 0.0;
    g_wt.reconnect_attempts = 0;
    g_wt.attempt_started_at = 0.0;
    client->net_reconnecting = 0;
    if (!g_wt.interval) g_wt.interval = emscripten_set_interval(wt_tick_interval, 10, NULL); // open timeout, then knet
    char target[128];
    wt_target_from(client->net_ws_url, target, sizeof(target));
    if (!target[0]) { // a pinned ?ws=...?target=host:port (no matchmaker URL): the same server
        char *page_ws = kn_page_ws_param();
        wt_target_from(page_ws, target, sizeof(target));
        free(page_ws);
    }
    snprintf(g_wt.active_target, sizeof(g_wt.active_target), "%s", target);
    client_net_note(NET_NOTE_INFO, "trying the %s transport%s%s", backend->name, target[0] ? " to " : "", target);
    backend->open(g_wt.active_target, g_wt.gen);
    return 1;
}

// Debug / tests (tools/kref/wt-e2e.js, rtc-e2e.sh): the session's knet counters as JSON.
EMSCRIPTEN_KEEPALIVE const char *kn_wt_stats(void) {
    static char json[320];
    const KnetStats *st = &g_wt.conn.stats;
    snprintf(json, sizeof(json),
             "{\"transport\":\"%s\",\"up\":%d,\"rtt\":%d,\"sent\":%llu,\"received\":%llu,\"resent\":%llu,\"dups\":%llu,\"stale\":%llu}",
             g_wt.state == WT_UP ? wt_name() : "", g_wt.state == WT_UP, g_wt.state == WT_UP ? knet_conn_rtt_ms(&g_wt.conn) : -1,
             (unsigned long long) st->datagrams_sent,
             (unsigned long long) st->datagrams_received, (unsigned long long) st->segments_resent,
             (unsigned long long) st->duplicates_received, (unsigned long long) st->unreliable_dropped);
    return json;
}

int net_wt_active(void) { return g_wt.state == WT_UP || g_wt.state == WT_RECONNECTING || g_wt.state == WT_MIGRATING; }
int net_wt_busy(void) { return g_wt.state != WT_IDLE; }

int net_wt_send(const NetPacketType type, const void *payload, const uint16_t length) {
    if (!net_wt_active() || length > NET_MAX_PAYLOAD) return 0;
    const int channel = net_packet_channel_for((uint8_t) type, payload, length);
    if (g_wt.state != WT_UP && channel != KNET_SEND_RELIABLE) return 1; // drop stale unreliable inputs while migrating
    client_net_log_packet("=>", type, payload, length);
    const int ok = knet_conn_send(&g_wt.conn, (uint8_t) type, payload, length, channel);
    if (ok && g_wt.state == WT_UP) knet_conn_flush(&g_wt.conn, wt_now(), wt_emit, NULL);
    return ok;
}

// Close for good (quit) or to switch servers (reconnect = 1: open the next one at once).
void net_wt_close(const int reconnect) {
    if (g_wt.state == WT_IDLE) return;
    Client *client = g_wt.client;
    if (client && (g_wt.state == WT_UP || g_wt.had_live_game)) client->net_close_intended = 1; // a switch / quit, not a drop (events.c)
    g_wt.closing = 1; // no WebSocket fallback / delayed retry from wt_finish
    g_wt.had_live_game = 0;
    g_wt.resume_key = 0;
    if (client) client->net_reconnecting = 0;
    wt_finish("closed by the client");
    g_wt.closing = 0;
    if (reconnect && client) net_web_connect(client); // (a backend in its backoff stays skipped)
}

const char *net_wt_transport_label(void) { return g_wt.state == WT_UP ? wt_label_of(g_wt.backend) : NULL; }

void net_wt_info(char *out, const size_t size) {
    size_t n = 0;
    const double now = wt_now();
    out[0] = 0;
    if (g_wt.state == WT_UP) {
        const KnetStats *st = &g_wt.conn.stats;
        n += (size_t) snprintf(out + n, size - n, "knet over %s: up %.0f s, rtt %d ms, sent %llu / received %llu datagrams, %llu resent segments\n",
                               wt_label_of(g_wt.backend), now - g_wt.up_at, knet_conn_rtt_ms(&g_wt.conn),
                               (unsigned long long) st->datagrams_sent, (unsigned long long) st->datagrams_received,
                               (unsigned long long) st->segments_resent);
    } else if (g_wt.state != WT_IDLE) {
        n += (size_t) snprintf(out + n, size - n, "%s: opening for %.0f ms\n", wt_name(), (now - g_wt.opened_at) * 1000.0);
    }
    if (g_wt.state != WT_IDLE && g_wt.backend && g_wt.backend->describe && n < size) {
        g_wt.backend->describe(out + n, size - n);
        n += strlen(out + n);
    }
    for (int i = 0; i < WT_BACKEND_COUNT && n < size; i++) {
        if (!g_backends[i]->wanted()) n += (size_t) snprintf(out + n, size - n, "%s: not configured or not supported here\n", g_backends[i]->name);
        else if (g_wt.health[i].failures)
            n += (size_t) snprintf(out + n, size - n, "%s: %d failed open(s), last %.0f s ago (%s)%s\n", g_backends[i]->name,
                                   g_wt.health[i].failures, now - g_wt.health[i].failed_at, g_wt.health[i].reason,
                                   now < g_wt.health[i].retry_at ? ", skipped for now" : ", tried on the next connect");
        else n += (size_t) snprintf(out + n, size - n, "%s: ok\n", g_backends[i]->name);
    }
}

EMSCRIPTEN_KEEPALIVE void kn_sdk_transport_connect(void) {
    memset(g_wt.health, 0, sizeof(g_wt.health));
    g_wt_quick_drops = 0;
    if (g_wt.client) {
        client_net_switch_server(g_wt.client);
    } else if (g_wt.state != WT_IDLE) {
        net_wt_close(1);
    }
}

EMSCRIPTEN_KEEPALIVE void kn_sdk_transport_disconnect(void) {
    if (g_wt.client) {
        client_net_stop(g_wt.client, "Disconnected");
    } else if (g_wt.state != WT_IDLE) {
        net_wt_close(0);
    }
}
#endif
