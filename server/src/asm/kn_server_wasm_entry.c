/*
 * Real KrunkNative authoritative server core WebAssembly entry points.
 *
 * Backed directly by server_sandbox.h (server_core.c, net.c, accounts.c,
 * config.c, ks_server_host.c, and shared/ physics, map, movement, combat,
 * modes, rules). Zero stubs, mocks, or synthetic state.
 */
#include <cJSON.h>
#include <kn_k2b2.h>
#include <knet.h>
#include <modes.h>
#include <server.h>
#include <server_sandbox.h>
#include <shared.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define KN_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define KN_EXPORT
#endif

static cJSON *g_map_json = NULL;
static const cJSON *g_wasm_maps[1];
static int g_client_fds[4] = {-1, -1, -1, -1};
static int g_client_count = 0;
static NetPacketBuffer g_rx_bufs[4];

static int g_ticks = 0;
static int g_packets_rx = 0;
static int g_spawn_seen = 0;
static int g_recon_seen = 0;
static int g_state_seen = 0;
static int g_last_ack_seq = -1;
static int32_t g_input_seq = 0;
static float g_last_now = 0.0f;

static void drain_client(int slot) {
    if (slot < 0 || slot >= 4 || g_client_fds[slot] < 0) return;
    int fd = g_client_fds[slot];
    uint8_t bytes[4096];
    int n;
    while ((n = sandbox_receive(fd, bytes, sizeof(bytes))) > 0) {
        if (!net_buffer_push(&g_rx_bufs[slot], bytes, (size_t)n)) break;
        NetPacket pkt;
        while (net_buffer_next(&g_rx_bufs[slot], &pkt) > 0) {
            g_packets_rx++;
            if (pkt.type == NET_PACKET_PING && pkt.length == sizeof(NetPingPacket)) {
                net_send_packet(fd, NET_PACKET_PONG, pkt.payload, pkt.length);
            } else if (pkt.type == NET_PACKET_SPAWN) {
                g_spawn_seen++;
            } else if (pkt.type == NET_PACKET_STATE || pkt.type == NET_PACKET_STATE_DELTA) {
                g_state_seen++;
            } else if (pkt.type == NET_PACKET_RECON && pkt.length >= NET_RECON_PACKET_V1_SIZE) {
                NetReconPacket recon;
                memset(&recon, 0, sizeof(recon));
                size_t cp = pkt.length < sizeof(recon) ? pkt.length : sizeof(recon);
                memcpy(&recon, pkt.payload, cp);
                g_recon_seen++;
                if (slot == 0) g_last_ack_seq = recon.ack_seq;
            }
        }
    }
}

static void drain_all(void) {
    for (int i = 0; i < 4; i++) {
        if (g_client_fds[i] >= 0) drain_client(i);
    }
    if (g_server && g_server->now > g_last_now + 1e-6f) {
        g_last_now = g_server->now;
        g_ticks++;
    }
}

KN_EXPORT
int kn_srv_init(const char *map_json, int mode_id, int tick_rate) {
    if (sandbox_running()) sandbox_stop();
    if (g_map_json) {
        cJSON_Delete(g_map_json);
        g_map_json = NULL;
    }
    memset(g_rx_bufs, 0, sizeof(g_rx_bufs));
    for (int i = 0; i < 4; i++) g_client_fds[i] = -1;
    g_client_count = 0;
    g_ticks = 0;
    g_packets_rx = 0;
    g_spawn_seen = 0;
    g_recon_seen = 0;
    g_state_seen = 0;
    g_last_ack_seq = -1;
    g_input_seq = 0;
    g_last_now = 0.0f;

    if (!map_json || !map_json[0]) return 0;
    g_map_json = cJSON_Parse(map_json);
    if (!g_map_json) return 0;

    g_wasm_maps[0] = g_map_json;
    SandboxConfig cfg = {
        .maps = g_wasm_maps,
        .map_count = 1,
        .map_index = 0,
        .mode_id = mode_id >= 0 ? mode_id : MODE_ID_FFA,
        .tick_rate = (unsigned short)(tick_rate > 0 ? tick_rate : 30),
    };
    if (!sandbox_start(&cfg)) {
        cJSON_Delete(g_map_json);
        g_map_json = NULL;
        return 0;
    }
    return (g_server && g_server->game.ready) ? 1 : 0;
}

KN_EXPORT
int kn_srv_spawn(int class_index, const char *name) {
    if (!sandbox_running() || !g_server || !g_server->game.ready) return -1;
    int slot = -1;
    for (int i = 0; i < 4; i++) {
        if (g_client_fds[i] < 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -1;

    int fd = sandbox_connect();
    if (fd < NET_LOOPBACK_FD_BASE) return -1;
    g_client_fds[slot] = fd;
    memset(&g_rx_bufs[slot], 0, sizeof(g_rx_bufs[slot]));
    g_client_count++;

    const NetHelloPacket hello = {1, 0, 0};
    net_send_packet(fd, NET_PACKET_HELLO, &hello, sizeof(hello));

    NetJoinPacket join_pkt;
    memset(&join_pkt, 0, sizeof(join_pkt));
    snprintf(join_pkt.name, sizeof(join_pkt.name), "%s", (name && name[0]) ? name : "WasmPlayer");
    net_send_packet(fd, NET_PACKET_JOIN, &join_pkt, (uint16_t)NET_JOIN_PACKET_V2_SIZE);

    NetEntPacket ent = {
        .class_index = class_index >= 0 ? class_index : 0,
        .secondary_index = -1,
        .cosmetics = PLAYER_COSMETICS_NONE,
        .slid_cont = 1,
        .lag_comp = 1.0f,
    };
    net_send_packet(fd, NET_PACKET_ENT, &ent, (uint16_t)NET_ENT_PACKET_V7_SIZE);

    double step = 1.0 / (double)(g_server->config.tick_rate ? g_server->config.tick_rate : 30);
    for (int i = 0; i < 4; i++) {
        sandbox_step(step);
        drain_all();
    }

    if (g_server->game.player_count == 0) return -1;
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].player && g_server->clients[i].player->active) {
            return g_server->clients[i].player->uid;
        }
    }
    return g_server->game.players[0]->uid;
}

KN_EXPORT
int kn_srv_tick(float dt_sec) {
    if (!sandbox_running()) return -1;
    sandbox_step((double)(dt_sec > 0.0f ? dt_sec : (1.0f / 30.0f)));
    drain_all();
    return g_ticks;
}

KN_EXPORT
int kn_srv_jump_flag(void) {
    return NET_INPUT_JUMP;
}

KN_EXPORT
int kn_srv_step_input(int move_dir, float yaw, float pitch, float dt_sec, int flags) {
    if (!sandbox_running() || g_client_fds[0] < 0) return -1;
    if (dt_sec <= 0.0f) dt_sec = 1.0f / 60.0f;

    NetInputPacket input;
    memset(&input, 0, sizeof(input));
    input.seq = g_input_seq++;
    input.move_dir = move_dir;
    input.delta = dt_sec;
    input.x_dir = pitch;
    input.y_dir = yaw;
    input.flags = (uint8_t)(flags & 0xff);
    input.slowdown = 0;

    net_send_packet(g_client_fds[0], NET_PACKET_INPUT, &input, sizeof(input));
    sandbox_step((double)dt_sec);
    drain_all();
    return g_last_ack_seq;
}

KN_EXPORT
int kn_srv_player_count(void) {
    if (!g_server) return 0;
    return (int)g_server->game.player_count;
}

KN_EXPORT
int kn_srv_player_pos(int player_index, float out_xyz[3]) {
    if (!g_server || !out_xyz) return 0;
    if (player_index < 0 || (size_t)player_index >= g_server->game.player_count) return 0;
    Player *p = g_server->game.players[player_index];
    if (!p) return 0;
    out_xyz[0] = p->position.x;
    out_xyz[1] = p->position.y;
    out_xyz[2] = p->position.z;
    return 1;
}

KN_EXPORT
int kn_srv_player_vel(int player_index, float out_xyz[3]) {
    if (!g_server || !out_xyz) return 0;
    if (player_index < 0 || (size_t)player_index >= g_server->game.player_count) return 0;
    Player *p = g_server->game.players[player_index];
    if (!p) return 0;
    out_xyz[0] = p->velocity.x;
    out_xyz[1] = p->velocity.y;
    out_xyz[2] = p->velocity.z;
    return 1;
}

KN_EXPORT
int kn_srv_player_info(int player_index, float out8[8]) {
    if (!g_server || !out8) return 0;
    if (player_index < 0 || (size_t)player_index >= g_server->game.player_count) return 0;
    Player *p = g_server->game.players[player_index];
    if (!p) return 0;
    out8[0] = p->position.x;
    out8[1] = p->position.y;
    out8[2] = p->position.z;
    out8[3] = p->velocity.x;
    out8[4] = p->velocity.y;
    out8[5] = p->velocity.z;
    out8[6] = p->health;
    out8[7] = p->direction.y;
    return p->uid;
}

KN_EXPORT
int kn_srv_get_stats(int out8[8]) {
    if (!out8) return 0;
    out8[0] = g_ticks;
    out8[1] = g_server ? (int)g_server->game.player_count : 0;
    out8[2] = g_packets_rx;
    out8[3] = g_recon_seen;
    out8[4] = g_state_seen;
    out8[5] = g_last_ack_seq;
    out8[6] = g_server ? g_server->game.current_map_index : -1;
    out8[7] = g_server ? game_mode_id(&g_server->game) : -1;
    return 1;
}

KN_EXPORT
int kn_srv_map_object_count(void) {
    if (!g_server || !g_server->game.map) return 0;
    return (int)g_server->game.map->object_count;
}

KN_EXPORT
int kn_srv_map_spawn_count(void) {
    if (!g_server || !g_server->game.map) return 0;
    return (int)g_server->game.map->spawn_count;
}

KN_EXPORT
float kn_srv_now(void) {
    return g_server ? g_server->now : 0.0f;
}

KN_EXPORT
int kn_srv_is_running(void) {
    return sandbox_running();
}

KN_EXPORT
void kn_srv_shutdown(void) {
    for (int i = 0; i < 4; i++) {
        if (g_client_fds[i] >= 0) {
            sandbox_disconnect(g_client_fds[i]);
            g_client_fds[i] = -1;
        }
    }
    g_client_count = 0;
    if (sandbox_running()) sandbox_stop();
    if (g_map_json) {
        cJSON_Delete(g_map_json);
        g_map_json = NULL;
    }
}

KN_EXPORT
const char *kn_srv_k2b2_backend(void) {
    return kn_k2b2_backend_name();
}

KN_EXPORT
int kn_srv_k2b2_compress(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    return kn_k2b2_compress(in, in_len, out, out_cap, out_len);
}

KN_EXPORT
int kn_srv_k2b2_decompress(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    return kn_k2b2_decompress(in, in_len, out, out_cap, out_len);
}

KN_EXPORT
uint32_t kn_srv_k2b2_crc32(uint32_t init, const uint8_t *data, size_t len) {
    return kn_k2b2_crc32(init, data, len);
}

KN_EXPORT
size_t kn_srv_k2b2_match_len(const uint8_t *a, const uint8_t *b, size_t max_len) {
    return kn_k2b2_match_len(a, b, max_len);
}
