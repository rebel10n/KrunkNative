/*
 * v10_bridge.c - the v10 client's WebSocket <-> the native TCP server (see v10_bridge.h).
 *
 * The order of the work is net-bridge/v10Proxy.ts: each handler below is the TS function of the same
 * name, with the same stops. Connect sequence (v10.js _73891 joinServer, 222104): the bridge sends
 * io-init, load (INIT_LOAD) and inst-id, opens TCP to the native server and writes the forwarded-address
 * frame first. The client's LOAD -> HELLO; MAP_INFO -> MAP_REQUEST and MAP_DATA chunks; GAME_CONFIG and
 * NETWORK_DATA; the INIT is held until the map JSON, the config, the networking and the ranked flag are
 * all in, and the packets behind it wait in a queue. After the init, each native packet is a v10 message
 * or consumed; the first one with no translation stops the session (nothing more goes to the client).
 *
 * Single-threaded: every socket and the WebSocket run on one kn_loop. A session is freed only when the
 * WebSocket has closed and no callback of it is on the stack (busy), so a send that closes it
 * synchronously is safe.
 */
#include "v10_bridge.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cJSON.h"
#include "knsvc/buf.h"
#include "knsvc/crypto.h"
#include "knsvc/http.h"
#include "knsvc/loop.h"
#include "knsvc/ws.h"
#include "krunker_proto.h"
#include "net_ext.h"
#include "ai.h"        /* NET_PACKET_AI_SYNC_V7, NET_PACKET_AI_ADD_V7 */
#include "auth_join.h" /* AUTH_JOIN_GUEST_KEY */
#include "mode_columns.h" /* a mode's teams: endData.tms and the winner team of its END */
#include "shared.h"
#include "object_manager.h" /* NET_PACKET_SPAWN_RESULT, NET_PACKET_LOADOUT_EXTRA, NET_PACKET_SPAWNED_OBJ */
#include "social_v7.h" /* NET_PACKET_CHAT_V7, NET_PACKET_SOCIAL_V7, NET_PACKET_SPRAY_V7 */
#include "ks_net.h"    /* KsNetChunkHeader, KS_NET_MAX_BODY */
#include "v10_translate.h"

#define V10_WS_PATH "/ws"
#define V10_STATE_SEND_HZ 10       /* NET_STATE_SEND_HZ: the "k" sendRate */
#define V10_INIT_LOAD_ARG 20000    /* the first INIT_LOAD argument, as proxy.ts sends it */
#define V10_NET_HEADER 3
#define V10_NATIVE_MAX_PAYLOAD 512 /* writeNative: a larger payload is a protocol error */
#define V10_READ_CHUNK 65536
#define V10_MAX_MAP_BYTES ((uint32_t)128 * 1024 * 1024)
#define V10_SOCKET_ID_LEN 12
#define V10_FORWARDED_MAX 48
#define V10_DEFAULT_NATIVE_PORT 21015
#define V10_DEFAULT_LOBBY "KN:local"
#define V10_WS_PING_INTERVAL_MS 5000u
#define V10_WS_PING_TICK_MS 1000u
#define V10_MAX_SEND_BUFFER ((size_t)64 * 1024 * 1024)
#define V10_MAX_MESSAGE ((size_t)100 * 1024 * 1024) /* the ws library's default maxPayload (the TS bridge) */

/* EXT subtypes (net_ext.h): the game state, the announcement and the ranked-match flag */
#define V10_EXT_RANKED NET_EXT_KN_RANKED_MATCH

typedef struct V10Queued {
    uint8_t type;
    uint8_t *payload;
    size_t len;
} V10Queued;

typedef struct V10SkinsEntry {
    V10Skins skins;
} V10SkinsEntry;

typedef struct V10Session {
    V10Bridge *bridge;
    struct V10Session *prev, *next;
    kn_ws *ws;
    int busy;        /* callbacks of this session on the stack */
    int dead;        /* the WebSocket has closed: free when not busy */
    int closed;      /* the session is closing: nothing more goes to the client */
    int fd;          /* the TCP connection to the native server, -1 none */
    int connected;
    int target_port; /* native server TCP port for this session */
    char lobby_id[64]; /* inst-id sent to this client */
    int is_sandbox;  /* ?sandbox session (SBX:* gameId or C2S "sbxh" host request) */
    char forwarded_addr[V10_FORWARDED_MAX + 1];
    char socket_id[V10_SOCKET_ID_LEN + 1];
    int64_t started_ms;
    kn_buf out;      /* native frames waiting for the socket (the forwarded address is the first) */
    size_t out_off;
    kn_buf in;       /* native bytes not yet framed */

    int hello_sent;
    V10Shooter *shooters; /* each player's last position and height: the origin of its shots */
    size_t shooter_n, shooter_cap;
    V10Input input;      /* the input window's deltas, kept across q packets */
    V10MapInfo map_info;
    int have_map_info;
    V10Chunks map_assembly;
    int have_map_assembly;
    uint8_t *map_text;   /* the map JSON, whole */
    size_t map_len;
    int have_map_text;
    V10Chunks config_assembly;
    int have_config_assembly;
    cJSON *config_root;  /* init argument 6: the parsed GAME_CONFIG */
    uint8_t *config_text;   /* the GAME_CONFIG text the init carries: a repeat of it is no change */
    size_t config_len;
    int have_config_text;
    int network_received;
    V10Network network;
    int32_t mode_index;
    V10StateRec *kbatch;     /* the player records of the states in this chunk: one "k" per chunk */
    size_t kn, kcap;
    int k_marked;            /* the chunk holds a NET_EXT_PLAYER_SYNC: its "k" goes out even with no player (hideAll) */
    int32_t client_id;
    int objective_weapon;
    V10BotEntry *ai_sync;    /* the bot positions of the sync being assembled (AI_SYNC_V7 chunks) */
    size_t ai_n, ai_cap;
    int ai_active;
    int32_t leader_rows[64]; /* the rows of the last LEADERBOARD, for the LEADER_STATS that repeats them */
    size_t leader_count;
    int leader_have;
    V10SkinsEntry *skins;    /* SKINS by uid, kept for the SPAWN that follows */
    size_t skins_n, skins_cap;
    int32_t game_timer;
    int32_t chall_mode;
    int32_t self_ammo[NET_LOADOUT_MAX]; /* last server-authoritative ammo per slot from LOADOUT */
    int32_t self_ammo_count;
    int32_t last_ping_ms;    /* measured browser WS RTT ("pi" -> "po") or fallback NET_PACKET_PING_RESULT, emitted in "l" slot 1 */
    uint64_t ws_ping_sent_ms;
    uint64_t ws_next_ping_ms;
    int ws_ping_inflight;
    int ws_ping_measured;
    int ranked_received;
    int ranked;
    V10Init pending_init;
    int have_pending_init;
    V10Queued *queue;
    size_t queue_n, queue_cap;
    V10Queued *held;             /* the vote state and END, held until START: the client picks its next map from the vote list */
    NetEndMedalsPacket end_medals; /* END_MEDALS (243): the player's medals, endData.mdls of the next END */
    int has_end_medals;
    V10PlayerName names[64];     /* the SPAWN names of the uids seen: the end table's name cells */
    size_t names_n;
    uint8_t *pending_end;        /* END (16), held for its MODE_END, which carries the end table (ed) */
    size_t pending_end_n;
    /* the end's other data, kept for its MODE_END: NET_EXT_KN_END_STATS and NET_EXT_KN_END_ROW (between the ENDs and
     * MODE_END), ZOMBIE_STATS and NET_EXT_KN_END_REWARD (before the ENDs) */
    NetEndStatsPacket end_stats;
    int has_end_stats;
    NetEndRowPacket end_rows[NET_END_ROWS_MAX - NET_MODE_END_MAX]; /* rows 16 .. of the end order */
    size_t end_row_n;
    NetZombieStatsPacket zombie_stats;
    int has_zombie_stats;
    V10EndSkin end_skins[NET_END_ROWS_MAX]; /* a skin can drop for any row of the table */
    size_t end_skin_n;
    size_t held_n, held_cap;
    int started;                 /* START went out: our spawn is in */
    uint8_t *own_spawn;          /* our last active SPAWN (150 B): answered again when the client enters while we are alive */
    size_t own_spawn_n, own_spawn_cap;
    int own_alive;               /* our last SPAWN was active */
    int init_sent;
    int global_values_sent;
    int stopped;
    int bad_client_frames;       /* consecutive krunker_proto_decode failures */
    /* v10.0.3 entities (shared/include/ks_entities.h): the match seed for the init's syncData.entSeed, the controlled
     * entity for the next "l", the NetExtJsonChunk record being assembled */
    int has_ent_seed;
    double ent_seed;
    cJSON *controlled;
    NetPlayerMoveValsPacket move_vals; /* the movement scheme's sendVals for the next RECON of its ack */
    int has_move_vals;
    char *ent_chunk;
    size_t ent_chunk_len;
    int ent_chunk_next, ent_chunk_parts;
    uint16_t ent_chunk_subtype;
    /* NET_PACKET_SCRIPT_MSG (200) reassembly */
    uint8_t *ks_buf;
    size_t ks_len, ks_cap;
    uint16_t ks_seq;
    uint8_t ks_next, ks_count;
    /* Opt-in v2 human trajectory trace (enabled only when KR_HUMAN_TRACE_DIR is set) */
    FILE *trace_fp;
    char trace_path[640];
    uint64_t trace_tick;
    uint64_t trace_rows;
    uint64_t trace_bytes;
    uint64_t trace_dropped;
    uint64_t trace_dedup_skipped;
    int trace_cap_logged;
    int trace_failed;
    int trace_origin_verified;
    char trace_title[32];
    char trace_host[128];
    char trace_origin[128];
    int trace_have_seq;
    int trace_last_seq;
    uint64_t trace_last_t_ms;
    char trace_nonce[33];
    uint8_t trace_hmac_key[64];
    size_t trace_hmac_key_len;
    int trace_hmac_loaded;
    int trace_round;
    int trace_have_recon;
    double trace_pos[3];
    double trace_vel[3];
    double trace_yaw;
    double trace_aim;
    double trace_crouch;
    double trace_slide;
    int trace_on_ground;
    int trace_did_jump;
    int trace_can_slide;
    int trace_weapon;
    int trace_have_hp;
    int trace_hp;
    int trace_class_index;
    int trace_team;
    int trace_have_pending_hit_dmg;
    int32_t trace_pending_hit_target;
    uint8_t trace_pending_hit_ai;
    double trace_pending_hit_dmg;
    int trace_have_fov_target;
    int32_t trace_fov_target_id;
    int trace_fov_target_is_ai;
    uint64_t trace_fov_since_ms;
    struct {
        int active;
        int is_ai;
        int32_t id;
        int32_t team;
        int32_t hp;
        double x, y, z;
        double vx, vy, vz;
        double height;
        uint64_t last_ms;
        int have_prev;
        double prev_x, prev_y, prev_z;
        uint64_t prev_ms;
    } trace_entities[64];
    struct {
        int is_hit; /* 1 = dealt hit (NET_PACKET_HIT), 0 = taken damage (NET_PACKET_HEALTH) */
        int32_t source_id;
        int32_t target_id;
        double damage;
        int crit;
        int kill;
        int is_ai;
        int weapon_id;
        uint64_t t_ms;
    } trace_dmg_q[32];
    size_t trace_dmg_n;
    struct {
        int32_t killer_id;
        int32_t victim_id;
        int headshot;
        int wallbang;
        int weapon_id;
        uint64_t t_ms;
    } trace_ev_q[32];
    size_t trace_ev_n;
    int trace_prev_ground;
    int trace_prev_did_jump;
    int trace_have_land;
    uint64_t trace_last_land_ms;
    uint64_t trace_last_slide_ms;
} V10Session;

struct V10Bridge {
    kn_loop *loop;
    kn_http_server *http;
    kn_timer_id ping_timer;
    char bind_host[64];
    int listen_port;
    char native_host[256];
    int native_port;
    int native_count;
    char lobby_id[64];
    char native_source_host[64]; /* the source address of the native TCP connection, "" = the default */
    uint64_t trace_total_bytes;
    int trace;          /* KRUNK_NATIVE_V10_TRACE=1: every label each way (the TS trace, the same lines) */
    V10Session *head;
};

/* ---- native packet readers and the stop table */

static int32_t rd_i32(const uint8_t *p, size_t at) {
    return (int32_t)((uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24);
}
static uint16_t rd_u16(const uint8_t *p, size_t at) { return (uint16_t)(p[at] | p[at + 1] << 8); }

#define STOP_SLOTS 48
static struct {
    char name[48];
    int count;
} g_stops[STOP_SLOTS];

static void count_stop(const char *name) {
    int free_slot = -1;
    for (int i = 0; i < STOP_SLOTS; i++) {
        if (g_stops[i].count && !strcmp(g_stops[i].name, name)) {
            g_stops[i].count++;
            return;
        }
        if (!g_stops[i].count && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return;
    snprintf(g_stops[free_slot].name, sizeof g_stops[free_slot].name, "%s", name);
    g_stops[free_slot].count = 1;
}

int v10_bridge_untranslated(const char *name) {
    for (int i = 0; i < STOP_SLOTS; i++)
        if (g_stops[i].count && !strcmp(g_stops[i].name, name)) return g_stops[i].count;
    return 0;
}

/* nativeName (v10Proxy.ts): the packet's name for the log and the stop count. */
static const char *native_name(uint8_t type, const uint8_t *p, size_t n) {
    static char other[32];
    if (type == NET_PACKET_EXT && n >= 2) {
        const uint16_t sub = rd_u16(p, 0);
        if (sub == NET_EXT_GAME_STATE) return "EXT 0x0901 GAME_STATE";
        snprintf(other, sizeof other, "EXT 0x%04x", (unsigned)sub);
        return other;
    }
    switch (type) {
    case NET_PACKET_HELLO: return "HELLO";
    case NET_PACKET_INIT: return "INIT";
    case NET_PACKET_ENT: return "ENT";
    case NET_PACKET_MAP_INFO: return "MAP_INFO";
    case NET_PACKET_MAP_REQUEST: return "MAP_REQUEST";
    case NET_PACKET_MAP_DATA: return "MAP_DATA";
    case NET_PACKET_NETWORK_DATA: return "NETWORK_DATA";
    case NET_PACKET_GAME_CONFIG: return "GAME_CONFIG";
    case NET_PACKET_GLOBAL_VALUE: return "GLOBAL_VALUE";
    case NET_PACKET_PLAYER_SOUND: return "PLAYER_SOUND";
    case NET_PACKET_SOUND: return "SOUND";
    case NET_PACKET_STOP_SOUND: return "STOP_SOUND";
    case NET_PACKET_TIMER: return "TIMER";
    case NET_PACKET_CHEAT: return "CHEAT";
    case NET_PACKET_PICKUP: return "PICKUP";
    case NET_PACKET_INPUT_BATCH: return "INPUT_BATCH";
    case NET_PACKET_RECON: return "RECON";
    case NET_PACKET_SHOT: return "SHOT";
    case NET_PACKET_PROJECTILE: return "PROJECTILE";
    case NET_PACKET_PROJECTILE_END: return "PROJECTILE_END";
    case NET_PACKET_EXPLOSION: return "EXPLOSION";
    case NET_PACKET_HIT: return "HIT";
    case NET_PACKET_SCORE: return "SCORE";
    case NET_PACKET_SPECTATE: return "SPECTATE";
    case NET_PACKET_ERROR: return "ERROR";
    case NET_PACKET_VOICE: return "VOICE";
    case NET_PACKET_STATE_DELTA: return "STATE_DELTA";
    case NET_PACKET_GAME_MESSAGE: return "GAME_MESSAGE";
    case NET_PACKET_TEAM: return "TEAM";
    case NET_PACKET_TEAM_SCORE: return "TEAM_SCORE";
    case NET_PACKET_FLAG: return "FLAG";
    case NET_PACKET_OBJECTIVE: return "OBJECTIVE";
    case NET_PACKET_LIVES: return "LIVES";
    case NET_PACKET_ACTION: return "ACTION";
    case NET_PACKET_LOADOUT: return "LOADOUT";
    case NET_PACKET_LOCK: return "LOCK";
    case NET_PACKET_SPAWNABLE: return "SPAWNABLE";
    case NET_PACKET_MEDAL: return "MEDAL";
    case NET_PACKET_REFILL: return "REFILL";
    case NET_PACKET_KILL_MEDALS: return "KILL_MEDALS";
    case NET_PACKET_ASSIST: return "ASSIST";
    case NET_PACKET_KILL_STREAK: return "KILL_STREAK";
    case NET_PACKET_SPRAY: return "SPRAY";
    case NET_PACKET_SOCIAL_REPLY: return "SOCIAL_REPLY";
    case NET_PACKET_REDIRECT: return "REDIRECT";
    case NET_PACKET_TELEPORT_ACK: return "TELEPORT_ACK";
    case NET_PACKET_NOTIFY: return "NOTIFY";
    case NET_PACKET_CHECKPOINT: return "CHECKPOINT";
    case NET_PACKET_JUMP_SCARE: return "JUMP_SCARE";
    case NET_PACKET_POSITION: return "POSITION";
    case NET_PACKET_POPUP: return "POPUP";
    case NET_PACKET_GUI_TOGGLE: return "GUI_TOGGLE";
    case NET_PACKET_AMBIENT_CHANGE: return "AMBIENT_CHANGE";
    case NET_PACKET_CONFIRM_INTERACT: return "CONFIRM_INTERACT";
    case NET_PACKET_CHANGE_POSITION: return "CHANGE_POSITION";
    case NET_PACKET_ZONE: return "ZONE";
    case NET_PACKET_BUILD: return "BUILD";
    case NET_PACKET_LOG_TIME: return "LOG_TIME";
    case NET_PACKET_OBJECT_ANIM: return "OBJECT_ANIM";
    case NET_PACKET_OBJECTIVE_V7: return "OBJECTIVE_V7";
    case NET_PACKET_OBJECTIVE_OCCUPANCY: return "OBJECTIVE_OCCUPANCY";
    case NET_PACKET_DOM_CAPTURE: return "DOM_CAPTURE";
    case NET_PACKET_ROUNDS: return "ROUNDS";
    case NET_PACKET_LOCKOUT: return "LOCKOUT";
    case NET_PACKET_TEXT_POPUP: return "TEXT_POPUP";
    case NET_PACKET_MODE_COUNTER: return "MODE_COUNTER";
    case NET_PACKET_SPAWNABLE_V7: return "SPAWNABLE_V7";
    case NET_PACKET_ZOMBIE_MACHINE: return "ZOMBIE_MACHINE";
    case NET_PACKET_MYSTERY_BOX_SWITCH: return "MYSTERY_BOX_SWITCH";
    case NET_PACKET_POWERUP: return "POWERUP";
    case NET_PACKET_ZOMBIE_WAVE: return "ZOMBIE_WAVE";
    case NET_PACKET_RESERVE_AMMO: return "RESERVE_AMMO";
    case NET_PACKET_SHARING: return "SHARING";
    case NET_PACKET_ZOMBIE_STATS: return "ZOMBIE_STATS";
    case NET_PACKET_AI_REMOVE: return "AI_REMOVE";
    case NET_PACKET_AI_ANIM: return "AI_ANIM";
    case NET_PACKET_AI_SHOT: return "AI_SHOT";
    case NET_PACKET_EFFECT: return "EFFECT";
    case NET_PACKET_STREAK: return "STREAK";
    case NET_PACKET_NUKE: return "NUKE";
    case NET_PACKET_JUGGERNAUT: return "JUGGERNAUT";
    case NET_PACKET_AIRDROP: return "AIRDROP";
    case NET_PACKET_AIRDROP_REMOVE: return "AIRDROP_REMOVE";
    case NET_PACKET_AIRDROP_CLAIM: return "AIRDROP_CLAIM";
    case NET_PACKET_COMP_LOBBY: return "COMP_LOBBY";
    case NET_PACKET_PERKS: return "PERKS";
    case NET_PACKET_UPGRADES: return "UPGRADES";
    case NET_PACKET_WEAPON_STREAK: return "WEAPON_STREAK";
    case NET_PACKET_GRAPPLE: return "GRAPPLE";
    case NET_PACKET_SCRIPT_MSG: return "SCRIPT_MSG";
    case NET_PACKET_SCRIPT_LOG: return "SCRIPT_LOG";
    case NET_PACKET_SCRIPT_SYNC: return "SCRIPT_SYNC";
    case NET_PACKET_SCRIPT_CHAT: return "SCRIPT_CHAT";
    case NET_PACKET_DEATH_INFO: return "DEATH_INFO";
    case NET_PACKET_SKIN_FOUND: return "SKIN_FOUND";
    case NET_PACKET_VOICE_V7: return "VOICE_V7";
    case NET_PACKET_SPRAY_V7: return "SPRAY_V7";
    case NET_PACKET_SPAWN_RESULT: return "SPAWN_RESULT";
    case NET_PACKET_LOADOUT_EXTRA: return "LOADOUT_EXTRA";
    case NET_PACKET_SPAWNED_OBJ: return "SPAWNED_OBJ";
    case NET_PACKET_BILLBOARD: return "BILLBOARD";
    case NET_PACKET_BILLBOARD_IMAGE: return "BILLBOARD_IMAGE";
    case NET_PACKET_LEAVE: return "LEAVE";
    case NET_PACKET_KILL: return "KILL";
    case NET_PACKET_HEALTH: return "HEALTH";
    case NET_PACKET_CHAT: return "CHAT";
    case NET_PACKET_MATCH_VOTE_STATE: return "MATCH_VOTE_STATE";
    case NET_PACKET_MODE_STATE: return "MODE_STATE";
    case NET_PACKET_OBJECT_STATE: return "OBJECT_STATE";
    case NET_PACKET_MODE_SYNC_V7: return "MODE_SYNC_V7";
    case NET_PACKET_LEADERBOARD: return "LEADERBOARD";
    case NET_PACKET_LEADER_STATS: return "LEADER_STATS";
    case NET_PACKET_AI_ADD_V7: return "AI_ADD_V7";
    case NET_PACKET_DOM_UPDATE: return "DOM_UPDATE";
    case NET_PACKET_CHAT_V7: return "CHAT_V7";
    case NET_PACKET_STATE: return "STATE";
    case NET_PACKET_AI_SYNC_V7: return "AI_SYNC_V7";
    case NET_PACKET_END_MEDALS: return "END_MEDALS";
    default: break;
    }
    snprintf(other, sizeof other, "native %d", (int)type);
    return other;
}

static void stop_at(V10Session *s, const char *name, const char *reason) {
    if (s->stopped) return;
    s->stopped = 1;
    for (size_t i = 0; i < s->queue_n; i++) free(s->queue[i].payload);
    s->queue_n = 0;
    count_stop(name);
    fprintf(stderr, "[v10-bridge] stop: native %s has no v10 translation yet (%s)\n", name, reason);
}

/* ---- session lifetime */

static void session_link(V10Session *s) {
    V10Bridge *b = s->bridge;
    s->next = b->head;
    s->prev = NULL;
    if (b->head) b->head->prev = s;
    b->head = s;
}

static void session_unlink(V10Session *s) {
    V10Bridge *b = s->bridge;
    if (s->prev) s->prev->next = s->next;
    else if (b->head == s) b->head = s->next;
    if (s->next) s->next->prev = s->prev;
    s->prev = s->next = NULL;
}

/* The shooter table: a player's last state or spawn. */
static const V10Shooter *shooter_find(const V10Session *s, int32_t uid) {
    for (size_t i = 0; i < s->shooter_n; i++)
        if (s->shooters[i].uid == uid) return &s->shooters[i];
    return NULL;
}

static void shooter_set(V10Session *s, int32_t uid, double x, double y, double z, double height) {
    V10Shooter v = {.uid = uid, .x = x, .y = y, .z = z, .height = height};
    for (size_t i = 0; i < s->shooter_n; i++) {
        if (s->shooters[i].uid == uid) {
            s->shooters[i] = v;
            return;
        }
    }
    if (s->shooter_n == s->shooter_cap) {
        const size_t cap = s->shooter_cap ? s->shooter_cap * 2 : 16;
        V10Shooter *grown = realloc(s->shooters, cap * sizeof *grown);
        if (!grown) return;
        s->shooters = grown;
        s->shooter_cap = cap;
    }
    s->shooters[s->shooter_n++] = v;
}

static void shooter_remove(V10Session *s, int32_t uid) {
    for (size_t i = 0; i < s->shooter_n; i++) {
        if (s->shooters[i].uid == uid) {
            s->shooters[i] = s->shooters[--s->shooter_n];
            return;
        }
    }
}

static void tcp_close(V10Session *s) {
    if (s->fd >= 0) {
        kn_loop_del_fd(s->bridge->loop, s->fd);
        close(s->fd);
        s->fd = -1;
    }
    s->connected = 0;
}

static void trace_close_session(V10Session *s);

static void session_free(V10Session *s) {
    trace_close_session(s);
    session_unlink(s);
    tcp_close(s);
    kn_buf_free(&s->out);
    kn_buf_free(&s->in);
    v10_chunks_free(&s->map_assembly);
    v10_chunks_free(&s->config_assembly);
    free(s->map_text);
    free(s->config_text);
    cJSON_Delete(s->config_root);
    free(s->kbatch);
    free(s->shooters);
    free(s->ai_sync);
    free(s->skins);
    v10_input_free(&s->input);
    for (size_t i = 0; i < s->queue_n; i++) free(s->queue[i].payload);
    free(s->queue);
    for (size_t i = 0; i < s->held_n; i++) free(s->held[i].payload);
    free(s->held);
    free(s->pending_end);
    free(s->own_spawn);
    cJSON_Delete(s->controlled);
    free(s->ent_chunk);
    free(s->ks_buf);
    free(s);
}

static void hold(V10Session *s) { s->busy++; }
static void release(V10Session *s) {
    if (--s->busy == 0 && s->dead) session_free(s);
}

/* Ends the session: the native socket now, the WebSocket by its close handshake (or at once, force).
 * force: the WebSocket's on_close runs before this returns, so the caller must not touch s after it. */
static void close_session(V10Session *s, int code, const char *reason, int force) {
    if (s->closed) return;
    s->closed = 1;
    tcp_close(s);
    if (!s->ws) return;
    if (force) kn_ws_abort(s->ws);
    else kn_ws_close(s->ws, code, reason);
}

/* ---- the WebSocket side */

#define TRACE(s, ...) do { if ((s)->bridge->trace) { fprintf(stderr, "[v10-proxy] "); fprintf(stderr, __VA_ARGS__); } } while (0)

static void send_ws(V10Session *s, const char *label, const KrunkerValue *args, uint32_t argc) {
    if (s->closed || !s->ws) return;
    TRACE(s, "%.5s -> %s\n", s->socket_id, label);
    KrunkerBuf buf = {0};
    if (krunker_proto_encode_ah(0, label, args, argc, &buf) == KRUNKER_PROTO_OK) kn_ws_send_binary(s->ws, buf.data, buf.len);
    krunker_buf_free(&buf);
}

static void send_out(V10Session *s, V10Out *o) {
    for (size_t i = 0; i < o->count; i++) send_ws(s, o->msgs[i].label, o->msgs[i].args, o->msgs[i].argc);
}

/* A mapping's messages go out, or the packet stops the session when the mapping stopped. */
static void finish_out(V10Session *s, V10Out *o, const char *name) {
    if (o->stop || o->oom) stop_at(s, name, o->stop ? o->stop : "out of memory");
    else send_out(s, o);
    v10_out_free(o);
}

/* ---- the native side */

static void flush_out(V10Session *s) {
    if (!s->connected || s->fd < 0) return;
    while (s->out_off < s->out.len) {
        const ssize_t w = send(s->fd, s->out.data + s->out_off, s->out.len - s->out_off, MSG_NOSIGNAL);
        if (w > 0) {
            s->out_off += (size_t)w;
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            kn_loop_mod_fd(s->bridge->loop, s->fd, KN_EV_READ | KN_EV_WRITE);
            return;
        }
        close_session(s, 1011, "native server unavailable", 0);
        return;
    }
    s->out.len = 0;
    s->out_off = 0;
    if (s->fd >= 0) kn_loop_mod_fd(s->bridge->loop, s->fd, KN_EV_READ);
}

/* writeNative: a frame to the native server (queued until the connection is up). */
static void write_native(V10Session *s, uint8_t type, const uint8_t *p, size_t n) {
    if (s->closed) return;
    if (n > V10_NATIVE_MAX_PAYLOAD) {
        close_session(s, 1011, "Native server protocol error", 0);
        return;
    }
    const uint8_t head[V10_NET_HEADER] = {type, (uint8_t)(n >> 8), (uint8_t)n};
    if (kn_buf_append(&s->out, head, sizeof head) || (n && kn_buf_append(&s->out, p, n))) {
        close_session(s, 1011, "out of memory", 0);
        return;
    }
    flush_out(s);
}

static void queue_push(V10Session *s, uint8_t type, const uint8_t *p, size_t n) {
    if (s->queue_n == s->queue_cap) {
        const size_t cap = s->queue_cap ? s->queue_cap * 2 : 8;
        V10Queued *q = realloc(s->queue, cap * sizeof *q);
        if (!q) {
            close_session(s, 1011, "out of memory", 0);
            return;
        }
        s->queue = q;
        s->queue_cap = cap;
    }
    uint8_t *copy = malloc(n ? n : 1);
    if (!copy) {
        close_session(s, 1011, "out of memory", 0);
        return;
    }
    if (n) memcpy(copy, p, n);
    s->queue[s->queue_n++] = (V10Queued){.type = type, .payload = copy, .len = n};
}

static void tcp_on_io(kn_loop *loop, int fd, unsigned events, void *ud);

static void tcp_read(V10Session *s) {
    for (;;) {
        if (kn_buf_reserve(&s->in, V10_READ_CHUNK) != 0) {
            close_session(s, 1011, "out of memory", 0);
            return;
        }
        const ssize_t r = recv(s->fd, s->in.data + s->in.len, V10_READ_CHUNK, 0);
        if (r > 0) {
            s->in.len += (size_t)r;
            s->in.data[s->in.len] = 0;
            continue;
        }
        if (r == 0) {
            TRACE(s, "%.5s native socket closed\n", s->socket_id);
            close_session(s, 1011, "native server closed", 0);
            return;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        close_session(s, 1011, "native server unavailable", 0);
        return;
    }
}

static void handle_native(V10Session *s, uint8_t type, const uint8_t *p, size_t n);

/* handleNativeData: every whole frame of the bytes read, then the player states of the chunk as one "k". */
static void flush_player_states(V10Session *s);

static void handle_native_data(V10Session *s) {
    size_t pos = 0;
    while (!s->closed && s->in.len - pos >= V10_NET_HEADER) {
        /* the native frame length is big endian (the TS readUInt16BE; shared.h NET_PACKET_HEADER) */
        const uint8_t *hdr = (const uint8_t *)s->in.data + pos;
        const size_t size = (size_t)hdr[1] << 8 | hdr[2];
        if (s->in.len - pos < V10_NET_HEADER + size) break;
        const uint8_t type = hdr[0];
        pos += V10_NET_HEADER + size;
        handle_native(s, type, hdr + V10_NET_HEADER, size);
    }
    if (pos) kn_buf_consume(&s->in, pos);
    if (!s->closed) flush_player_states(s);
}

static void tcp_on_io(kn_loop *loop, int fd, unsigned events, void *ud) {
    (void)loop;
    V10Session *s = ud;
    hold(s);
    if (s->closed || s->fd != fd) {
        release(s);
        return;
    }
    if (!s->connected) {
        int err = 0;
        socklen_t el = sizeof err;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0) err = errno;
        if (err || (events & KN_EV_ERROR) || ((events & KN_EV_HUP) && !(events & KN_EV_WRITE))) {
            close_session(s, 1011, "native server unavailable", 0);
            release(s);
            return;
        }
        s->connected = 1;
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        kn_loop_mod_fd(s->bridge->loop, fd, KN_EV_READ);
        flush_out(s); /* the forwarded address and whatever was queued before the connection */
    }
    if (!s->closed && (events & (KN_EV_READ | KN_EV_HUP | KN_EV_ERROR))) {
        tcp_read(s);
        if (!s->closed) handle_native_data(s);
    }
    if (!s->closed && (events & KN_EV_WRITE) && s->connected) flush_out(s);
    release(s);
}

/* connectNative: the TCP connection to the native server, non-blocking. */
static int connect_native(V10Session *s) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char port[12];
    snprintf(port, sizeof port, "%d", s->target_port > 0 ? s->target_port : s->bridge->native_port);
    if (getaddrinfo(s->bridge->native_host, port, &hints, &res) != 0 || !res) return -1;
    const int fd = kn_socket_nb(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }
    /* The source address decides whether the native server trusts the forwarded
     * address we send first: net_handle_forwarded accepts it only from a peer
     * whose source is loopback (client->local, set at accept from the 127.x
     * source). The native server here listens on a routable address (the
     * box's own 172.16.5.10), so a connect from that address would arrive as a
     * non-loopback peer and every forwarded address would be refused
     * ("[gameserver] ignored FORWARDED"). Binding the source to loopback
     * makes the native server see a 127.x peer, exactly like the loopback
     * bridge of the TypeScript original. */
    if (s->bridge->native_source_host[0]) {
        struct sockaddr_in sin;
        memset(&sin, 0, sizeof sin);
        sin.sin_family = AF_INET;
        sin.sin_port = 0;
        if (inet_pton(AF_INET, s->bridge->native_source_host, &sin.sin_addr) == 1) {
            if (bind(fd, (struct sockaddr *)&sin, sizeof sin) != 0) {
                close(fd);
                freeaddrinfo(res);
                return -1;
            }
        }
    }
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0 && errno != EINPROGRESS) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    if (kn_loop_add_fd(s->bridge->loop, fd, KN_EV_WRITE, tcp_on_io, s) != 0) {
        close(fd);
        return -1;
    }
    s->fd = fd;
    return 0;
}

/* ---- the connect sequence */

static int is_loopback(const char *a) { return !strcmp(a, "::1") || !strncmp(a, "127.", 4) || !strncmp(a, "::ffff:127.", 11); }

static const char *trim_span(const char *s, size_t *len) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    *len = n;
    return s;
}

/* UTILS.peerAddress: the socket's peer; behind our own loopback proxy, the forwarded client (the
 * rightmost X-Forwarded-For, else X-Real-IP); IPv4-mapped prefix dropped; 48 bytes at most. */
static void peer_address(kn_ws *ws, char out[V10_FORWARDED_MAX + 1]) {
    char addr[80];
    const char *raw = kn_ws_remote_addr(ws);
    snprintf(addr, sizeof addr, "%s", raw ? raw : "");
    if (is_loopback(addr)) {
        const char *xff = kn_ws_header(ws, "X-Forwarded-For");
        char last[80] = "";
        size_t ll = 0;
        if (xff) {
            const char *comma = strrchr(xff, ',');
            const char *seg = comma ? comma + 1 : xff;
            size_t sl = 0;
            const char *t = trim_span(seg, &sl);
            if (sl && sl < sizeof last) {
                memcpy(last, t, sl);
                last[sl] = 0;
                ll = sl;
            }
        }
        if (ll) {
            snprintf(addr, sizeof addr, "%s", last);
        } else {
            const char *xri = kn_ws_header(ws, "X-Real-IP");
            size_t xl = 0;
            if (xri) {
                const char *t = trim_span(xri, &xl);
                if (xl && xl < sizeof addr) {
                    memcpy(addr, t, xl);
                    addr[xl] = 0;
                }
            }
        }
    }
    const char *a = addr;
    if (!strncmp(a, "::ffff:", 7)) a += 7;
    size_t n = strlen(a);
    if (n > V10_FORWARDED_MAX) n = V10_FORWARDED_MAX;
    if (n == 0) {
        memcpy(out, "?", 2);
        return;
    }
    memcpy(out, a, n);
    out[n] = 0;
}

static void make_socket_id(char out[V10_SOCKET_ID_LEN + 1], int *ok) {
    static const char alpha[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    uint8_t r[V10_SOCKET_ID_LEN];
    *ok = kn_random_bytes(r, sizeof r) == 0;
    for (int i = 0; i < V10_SOCKET_ID_LEN; i++) out[i] = alpha[r[i] % (sizeof alpha - 1)];
    out[V10_SOCKET_ID_LEN] = 0;
}

/* ---- client packets (handleClientPacket) */

#define TRACE_MAX_SESSION_BYTES (16u * 1024u * 1024u)
#define TRACE_MAX_TOTAL_BYTES   (256u * 1024u * 1024u)
#define TRACE_MAX_ENTITIES      64
#define TRACE_MAX_PENDING_DMG   32
#define TRACE_MAX_PENDING_EV    32
#define TRACE_MAX_POS_ABS       100000.0
#define TRACE_MAX_VEL_ABS       10000.0
#define TRACE_MAX_ANGLE_ABS     100.0
#define TRACE_MAX_PITCH_ABS     3.1415927
#define TRACE_MAX_DT_MS         1000.0
#define TRACE_MAX_HP            10000
#define TRACE_MAX_DAMAGE        10000.0
#define TRACE_FOV_HALF_RAD      1.0471975512
#define TRACE_PI                3.14159265358979323846

static uint64_t trace_now_ms(void);
static const char *trace_dir_env(void);

static int trace_finite_bounded(double v, double abs_max) {
    return isfinite(v) && fabs(v) <= abs_max;
}

static double trace_wrap_pi(double a) {
    if (!isfinite(a)) return 0.0;
    return atan2(sin(a), cos(a));
}

static void trace_entity_upsert(V10Session *s, int32_t id, int is_ai, int32_t team, int32_t hp,
                                double x, double y, double z, double height, uint64_t t_ms) {
    if (!trace_dir_env()) return;
    if (!trace_finite_bounded(x, TRACE_MAX_POS_ABS) ||
        !trace_finite_bounded(y, TRACE_MAX_POS_ABS) ||
        !trace_finite_bounded(z, TRACE_MAX_POS_ABS)) {
        return;
    }
    if (!trace_finite_bounded(height, 100.0) || height < 0.0) height = 11.0;
    if (hp < 0) hp = 0;
    if (hp > TRACE_MAX_HP) hp = TRACE_MAX_HP;

    int slot = -1;
    int free_slot = -1;
    int oldest_slot = 0;
    uint64_t oldest_ms = UINT64_MAX;
    for (int i = 0; i < TRACE_MAX_ENTITIES; i++) {
        if (s->trace_entities[i].active &&
            s->trace_entities[i].id == id &&
            s->trace_entities[i].is_ai == is_ai) {
            slot = i;
            break;
        }
        if (!s->trace_entities[i].active && free_slot < 0) free_slot = i;
        if (s->trace_entities[i].last_ms < oldest_ms) {
            oldest_ms = s->trace_entities[i].last_ms;
            oldest_slot = i;
        }
    }
    if (slot < 0) slot = (free_slot >= 0) ? free_slot : oldest_slot;
    int was_same = (s->trace_entities[slot].active &&
                    s->trace_entities[slot].id == id &&
                    s->trace_entities[slot].is_ai == is_ai);
    double vx = 0.0, vy = 0.0, vz = 0.0;
    if (was_same && s->trace_entities[slot].have_prev && t_ms > s->trace_entities[slot].prev_ms) {
        uint64_t dt_ms = t_ms - s->trace_entities[slot].prev_ms;
        if (dt_ms >= 1 && dt_ms <= 2000) {
            double dt_s = (double)dt_ms / 1000.0;
            double nvx = (x - s->trace_entities[slot].prev_x) / dt_s;
            double nvy = (y - s->trace_entities[slot].prev_y) / dt_s;
            double nvz = (z - s->trace_entities[slot].prev_z) / dt_s;
            if (trace_finite_bounded(nvx, TRACE_MAX_VEL_ABS) &&
                trace_finite_bounded(nvy, TRACE_MAX_VEL_ABS) &&
                trace_finite_bounded(nvz, TRACE_MAX_VEL_ABS)) {
                vx = nvx;
                vy = nvy;
                vz = nvz;
            }
        }
    }
    s->trace_entities[slot].active = 1;
    s->trace_entities[slot].is_ai = is_ai;
    s->trace_entities[slot].id = id;
    if (team >= 0 || !was_same) s->trace_entities[slot].team = team;
    if (hp >= 0) s->trace_entities[slot].hp = hp;
    s->trace_entities[slot].x = x;
    s->trace_entities[slot].y = y;
    s->trace_entities[slot].z = z;
    s->trace_entities[slot].vx = vx;
    s->trace_entities[slot].vy = vy;
    s->trace_entities[slot].vz = vz;
    s->trace_entities[slot].height = height;
    s->trace_entities[slot].last_ms = t_ms;
    s->trace_entities[slot].have_prev = 1;
    s->trace_entities[slot].prev_x = x;
    s->trace_entities[slot].prev_y = y;
    s->trace_entities[slot].prev_z = z;
    s->trace_entities[slot].prev_ms = t_ms;
}

static void trace_entity_deactivate(V10Session *s, int32_t id, int is_ai) {
    for (int i = 0; i < TRACE_MAX_ENTITIES; i++) {
        if (s->trace_entities[i].active &&
            s->trace_entities[i].id == id &&
            s->trace_entities[i].is_ai == is_ai) {
            s->trace_entities[i].active = 0;
            if (s->trace_have_fov_target &&
                s->trace_fov_target_id == id &&
                s->trace_fov_target_is_ai == is_ai) {
                s->trace_have_fov_target = 0;
            }
            return;
        }
    }
}

static void trace_on_spawn(V10Session *s, const V10Spawn *spawn) {
    if (!trace_dir_env() || !spawn) return;
    if (spawn->is_you) {
        int hp = (int)spawn->health;
        if (hp < 0) hp = 0;
        if (hp > TRACE_MAX_HP) hp = TRACE_MAX_HP;
        s->trace_hp = hp;
        s->trace_have_hp = 1;
        s->trace_class_index = spawn->class_index;
        s->trace_team = spawn->team;
        return;
    }
    if (!spawn->active) {
        trace_entity_deactivate(s, spawn->uid, 0);
        return;
    }
    trace_entity_upsert(s, spawn->uid, 0, spawn->team, (int32_t)spawn->health,
                        spawn->position[0], spawn->position[1], spawn->position[2],
                        11.0, trace_now_ms());
}

static void trace_on_state(V10Session *s, const V10StateRec *rec) {
    if (!trace_dir_env() || !rec) return;
    if (rec->uid == s->client_id) return;
    trace_entity_upsert(s, rec->uid, 0, -1, 100, rec->x, rec->y, rec->z, rec->height, trace_now_ms());
}

static void trace_on_ai_sync(V10Session *s, const V10BotEntry *entries, size_t count) {
    if (!trace_dir_env() || !entries) return;
    uint64_t t_ms = trace_now_ms();
    for (size_t i = 0; i < count; i++) {
        const V10BotEntry *b = &entries[i];
        if (b->health <= 0) {
            trace_entity_deactivate(s, b->sid, 1);
            continue;
        }
        trace_entity_upsert(s, b->sid, 1, b->team, b->health, b->x, b->y, b->z, 11.0, t_ms);
    }
}

static void trace_on_ai_remove(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env() || n != sizeof(NetAIRemovePacket)) return;
    NetAIRemovePacket ar;
    memcpy(&ar, p, sizeof ar);
    trace_entity_deactivate(s, ar.sid, 1);
}

static void trace_on_hit_damage_ext(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env() || n != sizeof(NetHitDamagePacket)) return;
    NetHitDamagePacket hd;
    memcpy(&hd, p, sizeof hd);
    double dmg = (double)hd.damage_tenths / 10.0;
    if (!trace_finite_bounded(dmg, TRACE_MAX_DAMAGE) || dmg < 0.0) return;
    s->trace_have_pending_hit_dmg = 1;
    s->trace_pending_hit_target = hd.target_uid;
    s->trace_pending_hit_ai = hd.ai;
    s->trace_pending_hit_dmg = dmg;
}

static void trace_on_hit(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env() || n != sizeof(NetHitPacket)) return;
    NetHitPacket h;
    memcpy(&h, p, sizeof h);
    double dmg = (double)h.damage;
    if (s->trace_have_pending_hit_dmg &&
        s->trace_pending_hit_target == h.target_uid &&
        s->trace_pending_hit_ai == h.ai) {
        dmg = s->trace_pending_hit_dmg;
        s->trace_have_pending_hit_dmg = 0;
    }
    if (!trace_finite_bounded(dmg, TRACE_MAX_DAMAGE) || dmg < 0.0) return;
    if (s->trace_dmg_n >= TRACE_MAX_PENDING_DMG) {
        s->trace_dropped++;
        return;
    }
    int pid = s->client_id > 0 ? s->client_id : 1;
    s->trace_dmg_q[s->trace_dmg_n].is_hit = 1;
    s->trace_dmg_q[s->trace_dmg_n].source_id = pid;
    s->trace_dmg_q[s->trace_dmg_n].target_id = h.target_uid;
    s->trace_dmg_q[s->trace_dmg_n].damage = dmg;
    s->trace_dmg_q[s->trace_dmg_n].crit = h.crit ? 1 : 0;
    s->trace_dmg_q[s->trace_dmg_n].kill = h.kill ? 1 : 0;
    s->trace_dmg_q[s->trace_dmg_n].is_ai = h.ai ? 1 : 0;
    s->trace_dmg_q[s->trace_dmg_n].weapon_id = s->trace_weapon;
    s->trace_dmg_q[s->trace_dmg_n].t_ms = trace_now_ms();
    s->trace_dmg_n++;
    if (h.kill) {
        trace_entity_deactivate(s, h.target_uid, h.ai ? 1 : 0);
    }
}

static void trace_on_health(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env() || n != sizeof(NetHealthPacket)) return;
    NetHealthPacket h;
    memcpy(&h, p, sizeof h);
    if (!trace_finite_bounded((double)h.health, (double)TRACE_MAX_HP)) return;
    int new_hp = (int)h.health;
    if (new_hp < 0) new_hp = 0;
    if (new_hp > TRACE_MAX_HP) new_hp = TRACE_MAX_HP;
    if (h.uid == s->client_id) {
        int prev_hp = s->trace_have_hp ? s->trace_hp : 100;
        s->trace_hp = new_hp;
        s->trace_have_hp = 1;
        if (h.has_source && new_hp < prev_hp) {
            if (s->trace_dmg_n < TRACE_MAX_PENDING_DMG) {
                int pid = s->client_id > 0 ? s->client_id : 1;
                s->trace_dmg_q[s->trace_dmg_n].is_hit = 0;
                s->trace_dmg_q[s->trace_dmg_n].source_id = 0;
                s->trace_dmg_q[s->trace_dmg_n].target_id = pid;
                s->trace_dmg_q[s->trace_dmg_n].damage = (double)(prev_hp - new_hp);
                s->trace_dmg_q[s->trace_dmg_n].crit = 0;
                s->trace_dmg_q[s->trace_dmg_n].kill = (new_hp <= 0) ? 1 : 0;
                s->trace_dmg_q[s->trace_dmg_n].is_ai = 0;
                s->trace_dmg_q[s->trace_dmg_n].weapon_id = -1;
                s->trace_dmg_q[s->trace_dmg_n].t_ms = trace_now_ms();
                s->trace_dmg_n++;
            } else {
                s->trace_dropped++;
            }
        }
        return;
    }
    /* Update hp of tracked enemy player if present */
    for (int i = 0; i < TRACE_MAX_ENTITIES; i++) {
        if (s->trace_entities[i].active && !s->trace_entities[i].is_ai &&
            s->trace_entities[i].id == h.uid) {
            s->trace_entities[i].hp = new_hp;
            if (new_hp <= 0) trace_entity_deactivate(s, h.uid, 0);
            break;
        }
    }
}

static void trace_on_kill(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env() || n != sizeof(NetKillPacket)) return;
    NetKillPacket k;
    memcpy(&k, p, sizeof k);
    trace_entity_deactivate(s, k.victim_uid, 0);
    if (s->trace_ev_n >= TRACE_MAX_PENDING_EV) {
        s->trace_dropped++;
        return;
    }
    s->trace_ev_q[s->trace_ev_n].killer_id = k.killer_uid > 0 ? k.killer_uid : 0;
    s->trace_ev_q[s->trace_ev_n].victim_id = k.victim_uid;
    s->trace_ev_q[s->trace_ev_n].headshot = k.headshot ? 1 : 0;
    s->trace_ev_q[s->trace_ev_n].wallbang = k.wallbang ? 1 : 0;
    s->trace_ev_q[s->trace_ev_n].weapon_id = k.weapon_index;
    s->trace_ev_q[s->trace_ev_n].t_ms = trace_now_ms();
    s->trace_ev_n++;
}

static int trace_find_nearest_enemy(V10Session *s, double yaw, double pitch, uint64_t t_ms,
                                    int *out_idx, double *out_dist,
                                    double *out_yaw_err, double *out_pitch_err,
                                    int *out_in_fov, uint64_t *out_vis_ms) {
    int best = -1;
    double best_d2 = 1e30;
    for (int i = 0; i < TRACE_MAX_ENTITIES; i++) {
        if (!s->trace_entities[i].active) continue;
        if (s->trace_entities[i].hp <= 0) continue;
        if (!s->trace_entities[i].is_ai && s->trace_entities[i].id == s->client_id) continue;
        if (s->trace_team > 0 && s->trace_entities[i].team == s->trace_team) continue;
        /* Expire stale entities older than 5 s without update. */
        if (t_ms > s->trace_entities[i].last_ms && (t_ms - s->trace_entities[i].last_ms) > 5000) {
            s->trace_entities[i].active = 0;
            continue;
        }
        double dx = s->trace_entities[i].x - s->trace_pos[0];
        double dy = s->trace_entities[i].y - s->trace_pos[1];
        double dz = s->trace_entities[i].z - s->trace_pos[2];
        double d2 = dx * dx + dy * dy + dz * dz;
        if (isfinite(d2) && d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    if (best < 0) {
        s->trace_have_fov_target = 0;
        return 0;
    }
    double p = s->trace_pos[0] - s->trace_entities[best].x;
    double q = s->trace_pos[1] - s->trace_entities[best].y;
    double u = s->trace_pos[2] - s->trace_entities[best].z;
    double horiz = hypot(p, u);
    double dist = sqrt(best_d2);
    if (!isfinite(dist) || !isfinite(horiz) || (horiz < 1e-6 && fabs(q) < 1e-6)) {
        return 0;
    }
    double target_pitch = -atan2(q, horiz);
    double target_yaw = -atan2(-p, u);
    double dyaw = trace_wrap_pi(target_yaw - yaw);
    double dpitch = trace_wrap_pi(target_pitch - pitch);
    int in_fov = (hypot(dyaw, dpitch) <= TRACE_FOV_HALF_RAD) ? 1 : 0;
    if (in_fov) {
        if (!s->trace_have_fov_target ||
            s->trace_fov_target_id != s->trace_entities[best].id ||
            s->trace_fov_target_is_ai != s->trace_entities[best].is_ai) {
            s->trace_have_fov_target = 1;
            s->trace_fov_target_id = s->trace_entities[best].id;
            s->trace_fov_target_is_ai = s->trace_entities[best].is_ai;
            s->trace_fov_since_ms = t_ms;
        }
        *out_vis_ms = s->trace_fov_since_ms;
    } else {
        if (s->trace_have_fov_target &&
            s->trace_fov_target_id == s->trace_entities[best].id &&
            s->trace_fov_target_is_ai == s->trace_entities[best].is_ai) {
            s->trace_have_fov_target = 0;
        }
        *out_vis_ms = 0;
    }
    *out_idx = best;
    *out_dist = dist;
    *out_yaw_err = dyaw;
    *out_pitch_err = dpitch;
    *out_in_fov = in_fov;
    return 1;
}

static void trace_ensure_nonce(V10Session *s) {
    if (s->trace_nonce[0] != '\0') return;
    static const char hex[] = "0123456789abcdef";
    uint8_t r[16];
    if (kn_random_bytes(r, sizeof r) != 0) {
        s->trace_failed = 1;
        return;
    }
    for (int i = 0; i < 16; i++) {
        s->trace_nonce[i * 2] = hex[(r[i] >> 4) & 0x0f];
        s->trace_nonce[i * 2 + 1] = hex[r[i] & 0x0f];
    }
    s->trace_nonce[32] = '\0';
}

static int trace_hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int trace_parse_key_bytes(const uint8_t *raw, size_t len, uint8_t out[64], size_t *out_len) {
    while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == '\r' || raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
        len--;
    }
    if (len == 0) return 0;
    if (len >= 32 && (len % 2) == 0 && len <= 128) {
        int all_hex = 1;
        for (size_t i = 0; i < len; i++) {
            if (trace_hex_val(raw[i]) < 0) {
                all_hex = 0;
                break;
            }
        }
        if (all_hex) {
            size_t n = len / 2;
            for (size_t i = 0; i < n; i++) {
                out[i] = (uint8_t)((trace_hex_val(raw[i * 2]) << 4) | trace_hex_val(raw[i * 2 + 1]));
            }
            *out_len = n;
            return n >= 16;
        }
    }
    if (len < 16) return 0;
    if (len > 64) {
        uint8_t digest[32];
        kn_sha256_bytes(raw, len, digest);
        memcpy(out, digest, 32);
        *out_len = 32;
        return 1;
    }
    memcpy(out, raw, len);
    *out_len = len;
    return 1;
}

static void trace_load_hmac_key(V10Session *s) {
    s->trace_hmac_loaded = 0;
    s->trace_hmac_key_len = 0;
    const char *key_file = getenv("KR_HUMAN_TRACE_KEY_FILE");
    if (key_file && key_file[0] != '\0') {
        int fd = open(key_file, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) {
            fprintf(stderr, "[v10-bridge] human_trace key file open failed (%s): %s\n", key_file, strerror(errno));
            return;
        }
        uint8_t buf[256];
        ssize_t n = read(fd, buf, sizeof buf);
        close(fd);
        if (n > 0 && trace_parse_key_bytes(buf, (size_t)n, s->trace_hmac_key, &s->trace_hmac_key_len)) {
            s->trace_hmac_loaded = 1;
        } else {
            fprintf(stderr, "[v10-bridge] human_trace key file invalid or too short (%s)\n", key_file);
        }
        memset(buf, 0, sizeof buf);
        return;
    }
    const char *env_key = getenv("KR_HUMAN_TRACE_HMAC_KEY");
    if (env_key && env_key[0] != '\0') {
        if (trace_parse_key_bytes((const uint8_t *)env_key, strlen(env_key), s->trace_hmac_key, &s->trace_hmac_key_len)) {
            s->trace_hmac_loaded = 1;
        }
    }
}

static void trace_hmac_sha256(const uint8_t *key, size_t key_len, const void *msg, size_t msg_len, char out_hex[65]) {
    uint8_t kblock[64];
    memset(kblock, 0, sizeof kblock);
    if (key_len > sizeof kblock) {
        kn_sha256_bytes(key, key_len, kblock);
    } else if (key_len > 0) {
        memcpy(kblock, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (size_t i = 0; i < 64; i++) {
        ipad[i] = kblock[i] ^ 0x36u;
        opad[i] = kblock[i] ^ 0x5cu;
    }
    uint8_t inner[32], outer[32];
    KnSha256 h;
    kn_sha256_init(&h);
    kn_sha256_update(&h, ipad, sizeof ipad);
    kn_sha256_update(&h, msg, msg_len);
    kn_sha256_final(&h, inner);

    kn_sha256_init(&h);
    kn_sha256_update(&h, opad, sizeof opad);
    kn_sha256_update(&h, inner, sizeof inner);
    kn_sha256_final(&h, outer);
    kn_sha256_hex(outer, out_hex);
    memset(kblock, 0, sizeof kblock);
    memset(ipad, 0, sizeof ipad);
    memset(opad, 0, sizeof opad);
    memset(inner, 0, sizeof inner);
}

static int trace_is_safe_lobby_id(const char *s) {
    if (!s || !s[0]) return 0;
    size_t n = 0;
    for (; s[n]; n++) {
        unsigned char c = (unsigned char)s[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == ':' || c == '-' || c == '_';
        if (!ok) return 0;
    }
    return n > 0 && n < 64;
}

static void fputs_json_str(FILE *fp, const char *s) {
    fputc('"', fp);
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
                case '"':  fputs("\\\"", fp); break;
                case '\\': fputs("\\\\", fp); break;
                case '\b': fputs("\\b", fp);  break;
                case '\f': fputs("\\f", fp);  break;
                case '\n': fputs("\\n", fp);  break;
                case '\r': fputs("\\r", fp);  break;
                case '\t': fputs("\\t", fp);  break;
                default:
                    if (*p < 0x20) {
                        fprintf(fp, "\\u%04x", (unsigned)*p);
                    } else {
                        fputc((int)*p, fp);
                    }
                    break;
            }
        }
    }
    fputc('"', fp);
}

static double trace_finite_or_zero(double v) {
    return isfinite(v) ? v : 0.0;
}

static uint64_t trace_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static const char *trace_dir_env(void) {
    const char *d = getenv("KR_HUMAN_TRACE_DIR");
    return (d && d[0] != '\0') ? d : NULL;
}

/* Fail-closed defaults (RT-01): unless operator explicitly attests human traffic,
 * source is "unverified", synthetic is true, and is_human is false. */
static const char *trace_source_env(void) {
    const char *src = getenv("KR_HUMAN_TRACE_SOURCE");
    return (src && src[0] != '\0') ? src : "unverified";
}

static int trace_synthetic_env(void) {
    const char *v = getenv("KR_HUMAN_TRACE_SYNTHETIC");
    if (!v || v[0] == '\0') return 1; /* fail-closed: synthetic unless explicitly "0"/"false" */
    if (!strcmp(v, "0") || !strcasecmp(v, "false")) return 0;
    return 1;
}

static int trace_attested_human_env(void) {
    const char *allow = getenv("KR_HUMAN_TRACE_ALLOW_HUMAN");
    if (!allow || strcmp(allow, "1") != 0) return 0;
    if (trace_synthetic_env() != 0) return 0;
    return strcmp(trace_source_env(), "server_auth") == 0;
}

static int trace_origin_is_allowed(const char *origin) {
    if (!origin || !origin[0]) return 0;
    return !strcmp(origin, "https://rust.krunk.io") ||
           !strcmp(origin, "https://beta.krunk.io") ||
           !strcmp(origin, "https://krunk.io");
}

/* Title of the game a trace row belongs to. Without it a krunk.io row and a
 * krunker.io row are byte-identical in shape, so the shard cannot be attributed
 * to a title. The canonical ids match the rest of the corpus: "krunk" and
 * "krunker" (the C11 sleeper writes the same two values).
 * Resolution order:
 *   1. KR_HUMAN_TRACE_TITLE, an operator override ("krunk", "krunker", ...).
 *   2. The request Host header, which the edge reverse proxy sets to $host.
 *   3. The Origin header, when it is an allowed game origin.
 *   4. "unknown", so the field is never absent. */
static void trace_host_only(const char *host, char *out, size_t out_len) {
    if (!host || !host[0] || out_len == 0) return;
    /* strip the port: "game.krunk.io:8443" -> "game.krunk.io" */
    size_t n = 0;
    for (const char *p = host; *p && n + 1 < out_len; p++) {
        if (*p == ':') break;
        out[n++] = *p;
    }
    out[n] = '\0';
    if (!n) out[0] = '\0';
}

/* Map a hostname to a canonical title id. A hostname that is not one of the
 * known game zones keeps its own name as the title, so the field still names
 * the site the shard came from. */
static void trace_title_from_hostname(const char *host, char *out, size_t out_len) {
    static const char *const krunk_hosts[] = {
        "krunk.io", "www.krunk.io", "beta.krunk.io", "rust.krunk.io",
        "game.rust.krunk.io", "krunker.party", NULL
    };
    static const char *const krunker_hosts[] = {
        "krunker.io", "www.krunker.io", "matchmaker.krunker.io", NULL
    };
    if (!host || !host[0] || out_len == 0) return;
    for (int i = 0; krunk_hosts[i]; i++) {
        if (!strcasecmp(host, krunk_hosts[i])) {
            snprintf(out, out_len, "krunk");
            return;
        }
    }
    for (int i = 0; krunker_hosts[i]; i++) {
        if (!strcasecmp(host, krunker_hosts[i])) {
            snprintf(out, out_len, "krunker");
            return;
        }
    }
    snprintf(out, out_len, "%s", host);
}

/* A hostname that is a bare IP address or localhost carries no zone meaning, so
 * the title cannot come from it. */
static int trace_host_is_address(const char *host) {
    if (!host || !host[0]) return 1;
    if (!strcasecmp(host, "localhost")) return 1;
    int digits = 0;
    for (const char *p = host; *p; p++) {
        if (*p == '.') continue;
        if (*p < '0' || *p > '9') return 0;
        digits++;
    }
    return digits > 0;
}

static void trace_resolve_title(const char *host, const char *origin,
                                char *title, size_t title_len,
                                char *hostout, size_t hostout_len) {
    if (title_len) title[0] = '\0';
    if (hostout_len) hostout[0] = '\0';
    char hn[128];
    hn[0] = '\0';
    const char *override = getenv("KR_HUMAN_TRACE_TITLE");
    if (override && override[0]) {
        size_t n = 0;
        for (const char *p = override; *p && n + 1 < title_len; p++) {
            title[n++] = ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-') ? *p : '_';
        }
        title[n] = '\0';
        if (n) {
            trace_host_only(host, hn, sizeof hn);
            if (hostout_len) snprintf(hostout, hostout_len, "%s", hn[0] ? hn : "unknown");
            return;
        }
    }
    /* The Host header is the server-side truth: the edge reverse proxy sets it
     * to $host, so it names the vhost that served the request. */
    trace_host_only(host, hn, sizeof hn);
    if (!hn[0] || trace_host_is_address(hn)) {
        /* No usable hostname (direct loopback probe): fall back to the Origin
         * hostname, which names the site the client came from. */
        if (trace_origin_is_allowed(origin)) {
            const char *p = strstr(origin, "://");
            char on[128];
            trace_host_only(p ? p + 3 : origin, on, sizeof on);
            if (on[0] && !trace_host_is_address(on)) {
                snprintf(hn, sizeof hn, "%s", on);
            }
        }
    }
    if (hn[0] && !trace_host_is_address(hn)) trace_title_from_hostname(hn, title, title_len);
    else snprintf(title, title_len, "unknown");
    if (hostout_len) snprintf(hostout, hostout_len, "%s", hn[0] ? hn : "unknown");
}

static uint16_t trace_pack_input_mask(const NetInputPacket *f) {
    uint16_t m = 0;
    /* move_dir in NetInputPacket is (v10_move_dir + 7) % 8: 0=W, 1=WD, 2=D, 3=SD, 4=S, 5=SA, 6=A, 7=WA */
    switch (f->move_dir) {
        case 0: m |= 0x0001; break;          /* W */
        case 1: m |= 0x0001 | 0x0008; break; /* WD */
        case 2: m |= 0x0008; break;          /* D */
        case 3: m |= 0x0002 | 0x0008; break; /* SD */
        case 4: m |= 0x0002; break;          /* S */
        case 5: m |= 0x0002 | 0x0004; break; /* SA */
        case 6: m |= 0x0004; break;          /* A */
        case 7: m |= 0x0001 | 0x0004; break; /* WA */
        default: break;
    }
    if (f->flags & NET_INPUT_JUMP) m |= 0x0010;
    if (f->flags & NET_INPUT_CROUCH) m |= 0x0020;
    if (f->flags & NET_INPUT_SHOOT) m |= 0x0040;
    if (f->flags & NET_INPUT_SCOPE) m |= 0x0080;
    if (f->flags & NET_INPUT_RELOAD) m |= 0x0100;
    if (f->flags & NET_INPUT_INTERACT) m |= 0x0200;
    if (f->swap > 0 || f->scroll != 0) m |= 0x0400;
    if (f->flags & (NET_INPUT_RESET_LAST | NET_INPUT_RESET_START)) m |= 0x0800;
    return m;
}

static void trace_close_session(V10Session *s) {
    if (s->trace_fp) {
        if (fflush(s->trace_fp) != 0) {
            fprintf(stderr, "[v10-bridge] human_trace fflush error on close %s: %s\n",
                    s->trace_path, strerror(errno));
            s->trace_dropped++;
        }
        fclose(s->trace_fp);
        s->trace_fp = NULL;
    }
    if (s->trace_dropped > 0 || s->trace_dedup_skipped > 0) {
        fprintf(stderr, "[v10-bridge] human_trace final rows=%llu bytes=%llu dropped=%llu dedup_skipped=%llu path=%s\n",
                (unsigned long long)s->trace_rows, (unsigned long long)s->trace_bytes,
                (unsigned long long)s->trace_dropped, (unsigned long long)s->trace_dedup_skipped,
                s->trace_path);
    }
}

static void trace_open_if_needed(V10Session *s) {
    if (s->trace_fp || s->trace_failed) return;
    const char *dir = trace_dir_env();
    if (!dir) return;
    char shards_dir[512];
    int sn = snprintf(shards_dir, sizeof shards_dir, "%s/shards", dir);
    if (sn <= 0 || (size_t)sn >= sizeof shards_dir) return;
    if (mkdir(dir, 0750) != 0 && errno != EEXIST) {
        fprintf(stderr, "[v10-bridge] human_trace mkdir %s failed: %s\n", dir, strerror(errno));
        s->trace_failed = 1;
        return;
    }
    if (mkdir(shards_dir, 0750) != 0 && errno != EEXIST) {
        fprintf(stderr, "[v10-bridge] human_trace mkdir %s failed: %s\n", shards_dir, strerror(errno));
        s->trace_failed = 1;
        return;
    }
    /* Open shards_dir with O_DIRECTORY | O_NOFOLLOW to prevent symlink-swap redirection. */
    int dirfd = open(shards_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dirfd < 0) {
        fprintf(stderr, "[v10-bridge] human_trace refuse shards dir %s: %s\n", shards_dir, strerror(errno));
        s->trace_failed = 1;
        return;
    }
    char safe_lobby[64];
    size_t i = 0;
    for (; s->lobby_id[i] && i + 1 < sizeof safe_lobby; i++) {
        char c = s->lobby_id[i];
        safe_lobby[i] = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_') ? c : '_';
    }
    safe_lobby[i] = '\0';
    if (s->trace_round <= 0) s->trace_round = 1;
    char filename[160];
    int fn = snprintf(filename, sizeof filename, "%s_%lld_%s_r%d.jsonl",
                      safe_lobby, (long long)s->started_ms,
                      s->socket_id[0] ? s->socket_id : "anon", s->trace_round);
    int pn = snprintf(s->trace_path, sizeof s->trace_path, "%s/%s", shards_dir, filename);
    if (fn <= 0 || (size_t)fn >= sizeof filename || pn <= 0 || (size_t)pn >= sizeof s->trace_path) {
        close(dirfd);
        s->trace_failed = 1;
        return;
    }
    /* RT-13 + CAP-02: refuse symlinks via O_NOFOLLOW, refuse pre-existing files/collisions via O_EXCL,
     * restrict mode to 0640, and verify the opened fd is a single-link regular file. */
    int fd = openat(dirfd, filename, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0640);
    close(dirfd);
    if (fd < 0) {
        fprintf(stderr, "[v10-bridge] human_trace failed to open %s: %s\n", s->trace_path, strerror(errno));
        s->trace_failed = 1;
        return;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        fprintf(stderr, "[v10-bridge] human_trace refuse non-regular or hardlinked %s\n", s->trace_path);
        close(fd);
        s->trace_failed = 1;
        return;
    }
    s->trace_fp = fdopen(fd, "a");
    if (!s->trace_fp) {
        fprintf(stderr, "[v10-bridge] human_trace fdopen failed for %s: %s\n", s->trace_path, strerror(errno));
        close(fd);
        s->trace_failed = 1;
        return;
    }
    trace_load_hmac_key(s);
}

static void trace_on_recon(V10Session *s, const uint8_t *p, size_t n) {
    if (!trace_dir_env()) return;
    if (n != 58 && n != 72 && n != 89) return;
    uint64_t t_ms = trace_now_ms();
    int prev_g = s->trace_have_recon ? s->trace_on_ground : 1;
    int prev_dj = s->trace_have_recon ? s->trace_did_jump : 0;
    int flags = p[57];
    float fx, fy, fz, vx, vy, vz, yaw, aim, crouch, slide_v1;
    double slide_ms;
    int32_t weap;
    memcpy(&fx, p + 4, 4);
    memcpy(&fy, p + 8, 4);
    memcpy(&fz, p + 12, 4);
    memcpy(&vx, p + 16, 4);
    memcpy(&vy, p + 20, 4);
    memcpy(&vz, p + 24, 4);
    memcpy(&yaw, p + 28, 4);
    memcpy(&aim, p + 32, 4);
    memcpy(&crouch, p + 36, 4);
    memcpy(&weap, p + 40, 4);
    if (n >= 72) {
        memcpy(&slide_ms, p + 64, 8);
    } else {
        memcpy(&slide_v1, p + 44, 4);
        slide_ms = (double)slide_v1 * 1000.0;
    }
    s->trace_prev_ground = prev_g;
    s->trace_prev_did_jump = prev_dj;
    if (!isfinite((double)fx) || !isfinite((double)fy) || !isfinite((double)fz) ||
        !isfinite((double)vx) || !isfinite((double)vy) || !isfinite((double)vz) ||
        !isfinite((double)yaw) || !isfinite((double)aim) ||
        !isfinite((double)crouch) || !isfinite(slide_ms) ||
        !trace_finite_bounded((double)fx, TRACE_MAX_POS_ABS) ||
        !trace_finite_bounded((double)fy, TRACE_MAX_POS_ABS) ||
        !trace_finite_bounded((double)fz, TRACE_MAX_POS_ABS) ||
        !trace_finite_bounded((double)vx * 1000.0, TRACE_MAX_VEL_ABS) ||
        !trace_finite_bounded((double)vy * 1000.0, TRACE_MAX_VEL_ABS) ||
        !trace_finite_bounded((double)vz * 1000.0, TRACE_MAX_VEL_ABS) ||
        !trace_finite_bounded((double)yaw, TRACE_MAX_ANGLE_ABS)) {
        s->trace_dropped++;
        return;
    }
    s->trace_pos[0] = (double)fx;
    s->trace_pos[1] = (double)fy;
    s->trace_pos[2] = (double)fz;
    /* Wire RECON vel is units/ms; v2 schema stores units/s. */
    s->trace_vel[0] = (double)vx * 1000.0;
    s->trace_vel[1] = (double)vy * 1000.0;
    s->trace_vel[2] = (double)vz * 1000.0;
    s->trace_yaw = (double)yaw;
    s->trace_aim = trace_finite_or_zero(1.0 - (double)aim);
    s->trace_crouch = trace_finite_or_zero((double)crouch);
    s->trace_slide = trace_finite_or_zero(slide_ms / 1000.0);
    s->trace_on_ground = (flags & 0x01) ? 1 : 0;
    s->trace_did_jump = (flags & 0x02) ? 1 : 0;
    s->trace_can_slide = (flags & 0x10) ? 1 : 0;
    s->trace_weapon = (int)weap;
    if (!prev_g && s->trace_on_ground) {
        s->trace_last_land_ms = t_ms;
        s->trace_have_land = 1;
    }
    if (s->trace_slide > 0.0) {
        s->trace_last_slide_ms = t_ms;
    }
    s->trace_have_recon = 1;
}

static void trace_on_input_frames(V10Session *s, const NetInputPacket *frames, size_t count) {
    if (!trace_dir_env() || !s->init_sent || !frames || count == 0 || s->trace_failed) return;
    if (s->trace_bytes >= TRACE_MAX_SESSION_BYTES ||
        (s->bridge && s->bridge->trace_total_bytes >= TRACE_MAX_TOTAL_BYTES)) {
        if (!s->trace_cap_logged) {
            fprintf(stderr, "[v10-bridge] human_trace cap reached (session=%llu total=%llu bytes) for %s; pausing writes\n",
                    (unsigned long long)s->trace_bytes,
                    (unsigned long long)(s->bridge ? s->bridge->trace_total_bytes : 0),
                    s->socket_id[0] ? s->socket_id : "anon");
            s->trace_cap_logged = 1;
        }
        s->trace_dropped += count;
        return;
    }
    trace_ensure_nonce(s);
    trace_open_if_needed(s);
    if (!s->trace_fp || s->trace_failed) {
        s->trace_dropped += count;
        return;
    }
    uint64_t t_ms = trace_now_ms();
    if (t_ms < s->trace_last_t_ms) t_ms = s->trace_last_t_ms;
    s->trace_last_t_ms = t_ms;
    const char *src = trace_source_env();
    int syn = trace_synthetic_env();
    int attested = trace_attested_human_env();
    /* HTTP Origin is client-settable and cannot attest a human player.
     * Fail closed (is_human=false, origin_verified=false) until a real
     * server-verified human attestation is wired into the bridge. */
    int origin_header_matched = s->trace_origin_verified ? 1 : 0;
    int human_attestation_verified = 0;
    int is_human = (attested && human_attestation_verified) ? 1 : 0;
    const char *human_attestation = origin_header_matched ? "unverified_origin_header_only" : "unverified";
    uint32_t tick_hz = s->pending_init.tick_rate > 0 ? s->pending_init.tick_rate : 30;
    int map_idx = s->pending_init.map_index;
    int pid = s->client_id > 0 ? s->client_id : 1;
    const char *sid_str = s->socket_id[0] ? s->socket_id : "anon";
    char match_id[128];
    snprintf(match_id, sizeof match_id, "%s_%lld", s->lobby_id, (long long)s->started_ms);
    char round_id[32];
    snprintf(round_id, sizeof round_id, "round-%d", s->trace_round);
    char map_name[32];
    snprintf(map_name, sizeof map_name, "map-%d", map_idx);

    for (size_t i = 0; i < count; i++) {
        if (s->trace_bytes >= TRACE_MAX_SESSION_BYTES ||
            (s->bridge && s->bridge->trace_total_bytes >= TRACE_MAX_TOTAL_BYTES)) {
            s->trace_dropped++;
            continue;
        }
        const NetInputPacket *f = &frames[i];
        /* CAP-04: skip negative, duplicate, or regressing input_seq frames.
         * Track replays separately in trace_dedup_skipped so trace_dropped
         * only reflects real data loss (queue overflow, non-finite, write error, cap). */
        if (f->seq < 0 || (s->trace_have_seq && f->seq <= s->trace_last_seq)) {
            s->trace_dedup_skipped++;
            continue;
        }
        double dt_ms = (double)f->delta * 1000.0;
        double f_yaw = (double)f->y_dir;
        double f_pitch = (double)f->x_dir;
        /* RT-08 + bounds: drop non-finite or out-of-range samples rather than emitting 0.0 or poisoned extremes. */
        if (!isfinite(dt_ms) || !isfinite(f_yaw) || !isfinite(f_pitch) ||
            !(dt_ms > 0.0 && dt_ms <= TRACE_MAX_DT_MS) ||
            !trace_finite_bounded(f_yaw, TRACE_MAX_ANGLE_ABS) ||
            !trace_finite_bounded(f_pitch, TRACE_MAX_PITCH_ABS) ||
            !trace_finite_bounded(s->trace_pos[0], TRACE_MAX_POS_ABS) ||
            !trace_finite_bounded(s->trace_pos[1], TRACE_MAX_POS_ABS) ||
            !trace_finite_bounded(s->trace_pos[2], TRACE_MAX_POS_ABS) ||
            !trace_finite_bounded(s->trace_vel[0], TRACE_MAX_VEL_ABS) ||
            !trace_finite_bounded(s->trace_vel[1], TRACE_MAX_VEL_ABS) ||
            !trace_finite_bounded(s->trace_vel[2], TRACE_MAX_VEL_ABS)) {
            s->trace_dropped++;
            continue;
        }
        s->trace_have_seq = 1;
        s->trace_last_seq = f->seq;
        int jump = (f->flags & NET_INPUT_JUMP) ? 1 : 0;
        int crouch = (f->flags & NET_INPUT_CROUCH) ? 1 : 0;
        int shoot = (f->flags & NET_INPUT_SHOOT) ? 1 : 0;
        int scope = (f->flags & NET_INPUT_SCOPE) ? 1 : 0;
        int reload = (f->flags & NET_INPUT_RELOAD) ? 1 : 0;
        int interact = (f->flags & NET_INPUT_INTERACT) ? 1 : 0;
        int reset = (f->flags & NET_INPUT_RESET_LAST) ? 2 : (f->flags & NET_INPUT_RESET_START) ? 1 : 0;
        uint16_t mask = trace_pack_input_mask(f);
        int v10_dir = (f->move_dir >= 0 && f->move_dir <= 7) ? ((f->move_dir + 1) % 8) : -1;
        int pitch_mrad = (int)(f_pitch * 1000.0);
        int yaw_mrad = (int)(f_yaw * 1000.0);
        double hspd = sqrt(s->trace_vel[0] * s->trace_vel[0] + s->trace_vel[2] * s->trace_vel[2]);
        int jumped = (!s->trace_prev_did_jump && jump && s->trace_prev_ground && s->trace_have_recon) ? 1 : 0;
        if (jumped) s->trace_prev_did_jump = 1;
        else if (!jump) s->trace_prev_did_jump = 0;

        long pos_before = ftell(s->trace_fp);
        char row_buf[8192];
        memset(row_buf, 0, sizeof row_buf);
        FILE *row_fp = fmemopen(row_buf, sizeof row_buf - 2, "w");
        if (!row_fp) {
            s->trace_dropped++;
            continue;
        }
        int cur_hp = s->trace_have_hp ? s->trace_hp : 100;
        int cur_mode = (s->mode_index >= 0 && s->mode_index < 38) ? s->mode_index : 0;
        int ne_idx = -1, ne_in_fov = 0;
        double ne_dist = 0.0, ne_yaw_err = 0.0, ne_pitch_err = 0.0;
        uint64_t ne_vis_ms = 0;
        int has_ne = trace_find_nearest_enemy(s, f_yaw, f_pitch, t_ms,
                                              &ne_idx, &ne_dist, &ne_yaw_err, &ne_pitch_err,
                                              &ne_in_fov, &ne_vis_ms);
        fputs("{\"schema_version\":2,\"title\":", row_fp);
        fputs_json_str(row_fp, s->trace_title[0] ? s->trace_title : "unknown");
        fputs(",\"host\":", row_fp);
        fputs_json_str(row_fp, s->trace_host[0] ? s->trace_host : "unknown");
        fputs(",\"origin\":", row_fp);
        fputs_json_str(row_fp, s->trace_origin[0] ? s->trace_origin : "");
        fputs(",", row_fp);
        fprintf(row_fp,
                "\"tick\":%llu,\"t_ms\":%llu,\"tick_rate_hz\":%u,\"send_rate_hz\":%u,\"client_dt_ms\":%.4f,\"match_id\":",
                (unsigned long long)s->trace_tick++, (unsigned long long)t_ms, tick_hz, (unsigned)V10_STATE_SEND_HZ, dt_ms);
        fputs_json_str(row_fp, match_id);
        fputs(",\"room_id\":", row_fp);
        fputs_json_str(row_fp, s->lobby_id);
        fputs(",\"round_id\":", row_fp);
        fputs_json_str(row_fp, round_id);
        fprintf(row_fp, ",\"map_index\":%d,\"map_name\":", map_idx);
        fputs_json_str(row_fp, map_name);
        fprintf(row_fp, ",\"player_id\":%d,\"player_sid\":%d,\"session_id\":", pid, pid);
        fputs_json_str(row_fp, sid_str);
        fprintf(row_fp, ",\"is_human\":%s,\"source\":", is_human ? "true" : "false");
        fputs_json_str(row_fp, src);
        fprintf(row_fp, ",\"synthetic\":%s,\"dropped_samples\":%llu,\"dedup_skipped\":%llu,\"human_proof\":",
                syn ? "true" : "false",
                (unsigned long long)s->trace_dropped,
                (unsigned long long)s->trace_dedup_skipped);
        fputs("{", row_fp);
        if (s->trace_hmac_loaded) {
            fprintf(row_fp,
                    "\"attested_env\":%s,\"origin_verified\":false,\"origin_header_matched\":%s,\"human_attestation\":\"%s\",\"crypto_verified\":true,\"attestation_kind\":\"hmac_sha256_v1\",\"session_nonce\":",
                    attested ? "true" : "false",
                    origin_header_matched ? "true" : "false",
                    human_attestation);
            fputs_json_str(row_fp, s->trace_nonce);
            fputs(",\"row_sig\":\"0000000000000000000000000000000000000000000000000000000000000000\"", row_fp);
        } else {
            fprintf(row_fp,
                    "\"attested_env\":%s,\"origin_verified\":false,\"origin_header_matched\":%s,\"human_attestation\":\"%s\",\"crypto_verified\":false,\"attestation_kind\":\"unverified\",\"session_nonce\":",
                    attested ? "true" : "false",
                    origin_header_matched ? "true" : "false",
                    human_attestation);
            fputs_json_str(row_fp, s->trace_nonce);
        }
        fputs(",\"source\":", row_fp);
        fputs_json_str(row_fp, src);
        fprintf(row_fp, ",\"synthetic\":%s", syn ? "true" : "false");
        fputs("}", row_fp);
        fprintf(row_fp,
                ",\"pos\":[%.5f,%.5f,%.5f],\"vel\":[%.5f,%.5f,%.5f],\"yaw\":%.6f,\"pitch\":%.6f,"
                "\"input_seq\":%d,\"move_dir\":%d,\"input_mask\":%u,"
                "\"cmd\":[%d,%.4f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.4f,%d,%d],"
                "\"on_ground\":%s,\"did_jump\":%s,\"crouch_val\":%.5f,\"slide_timer\":%.5f,\"can_slide\":%s,\"aim_val\":%.5f,"
                "\"weapon\":%d,\"class_index\":%d,\"mode_id\":%d,\"hp\":%d,\"recoil_anim_y\":null,\"recoil_mlt\":null,\"god_mode\":false,\"noclip\":false,\"air_time\":0.00000,\"jump_event\":",
                s->trace_pos[0], s->trace_pos[1], s->trace_pos[2],
                s->trace_vel[0], s->trace_vel[1], s->trace_vel[2],
                f_yaw, f_pitch,
                f->seq, v10_dir, (unsigned)mask,
                f->seq, dt_ms, pitch_mrad, yaw_mrad, v10_dir, shoot, scope, jump, reload, crouch,
                (int)f->scroll, (int)f->swap, (double)f->slowdown / 10.0, reset, interact,
                s->trace_on_ground ? "true" : "false", s->trace_did_jump ? "true" : "false",
                trace_finite_or_zero(s->trace_crouch), trace_finite_or_zero(s->trace_slide),
                s->trace_can_slide ? "true" : "false", trace_finite_or_zero(s->trace_aim),
                s->trace_weapon, s->trace_class_index, cur_mode, cur_hp);
        if (jumped) {
            int slide_recent = (s->trace_last_slide_ms > 0 && t_ms >= s->trace_last_slide_ms && (t_ms - s->trace_last_slide_ms) <= 500) ? 1 : 0;
            fprintf(row_fp,
                    "{\"tick\":%llu,\"t_ms\":%llu,\"input_seq\":%d,\"kind\":\"ground\",\"takeoff_y\":%.5f,\"vel_y_post\":%.5f,"
                    "\"horiz_speed_pre\":%.5f,\"horiz_speed_post\":%.5f,\"crouch_val\":%.5f,\"ground_dwell_ms\":",
                    (unsigned long long)(s->trace_tick - 1), (unsigned long long)t_ms, f->seq,
                    s->trace_pos[1], s->trace_vel[1], trace_finite_or_zero(hspd), trace_finite_or_zero(hspd),
                    trace_finite_or_zero(s->trace_crouch));
            if (s->trace_have_land) {
                fprintf(row_fp, "%.3f", (double)(t_ms >= s->trace_last_land_ms ? t_ms - s->trace_last_land_ms : 0));
            } else {
                fputs("null", row_fp);
            }
            fprintf(row_fp, ",\"slide_boost_recent\":%s}", slide_recent ? "true" : "false");
        } else {
            fputs("null", row_fp);
        }
        if (has_ne && ne_idx >= 0) {
            const double ex = s->trace_entities[ne_idx].x;
            const double ey = s->trace_entities[ne_idx].y;
            const double ez = s->trace_entities[ne_idx].z;
            const double evx = s->trace_entities[ne_idx].vx;
            const double evy = s->trace_entities[ne_idx].vy;
            const double evz = s->trace_entities[ne_idx].vz;
            fprintf(row_fp,
                    ",\"nearest_enemy\":{\"target_id\":%d,\"is_ai\":%s,\"pos\":[%.5f,%.5f,%.5f],\"vel\":[%.5f,%.5f,%.5f],"
                    "\"hp\":%d,\"height\":%.3f,\"dist_u\":%.5f,\"yaw_err_rad\":%.6f,\"pitch_err_rad\":%.6f,"
                    "\"in_fov\":%s,\"line_of_sight\":null,\"visible_since_ms\":",
                    s->trace_entities[ne_idx].id,
                    s->trace_entities[ne_idx].is_ai ? "true" : "false",
                    ex, ey, ez, evx, evy, evz,
                    s->trace_entities[ne_idx].hp,
                    s->trace_entities[ne_idx].height,
                    ne_dist, ne_yaw_err, ne_pitch_err,
                    ne_in_fov ? "true" : "false");
            if (ne_in_fov && ne_vis_ms > 0) {
                fprintf(row_fp, "%llu", (unsigned long long)ne_vis_ms);
            } else {
                fputs("null", row_fp);
            }
            fputc('}', row_fp);
        } else {
            fputs(",\"nearest_enemy\":null", row_fp);
        }
        fputs(",\"damage_events\":[", row_fp);
        for (size_t d = 0; d < s->trace_dmg_n; d++) {
            if (d > 0) fputc(',', row_fp);
            fprintf(row_fp,
                    "{\"type\":\"%s\",\"source_id\":%d,\"target_id\":%d,\"amount\":%.2f,\"damage\":%.2f,"
                    "\"headshot\":%s,\"crit\":%s,\"kill\":%s,\"is_ai\":%s,\"weapon_id\":%d,\"t_ms\":%llu}",
                    s->trace_dmg_q[d].is_hit ? "hit" : "damage",
                    s->trace_dmg_q[d].source_id,
                    s->trace_dmg_q[d].target_id,
                    s->trace_dmg_q[d].damage,
                    s->trace_dmg_q[d].damage,
                    s->trace_dmg_q[d].crit ? "true" : "false",
                    s->trace_dmg_q[d].crit ? "true" : "false",
                    s->trace_dmg_q[d].kill ? "true" : "false",
                    s->trace_dmg_q[d].is_ai ? "true" : "false",
                    s->trace_dmg_q[d].weapon_id,
                    (unsigned long long)s->trace_dmg_q[d].t_ms);
        }
        s->trace_dmg_n = 0;
        fputs("],\"events\":[", row_fp);
        for (size_t e = 0; e < s->trace_ev_n; e++) {
            if (e > 0) fputc(',', row_fp);
            fprintf(row_fp,
                    "{\"type\":\"kill\",\"source_id\":%d,\"killer_id\":%d,\"target_id\":%d,\"victim_id\":%d,"
                    "\"headshot\":%s,\"wallbang\":%s,\"weapon_id\":%d,\"t_ms\":%llu}",
                    s->trace_ev_q[e].killer_id,
                    s->trace_ev_q[e].killer_id,
                    s->trace_ev_q[e].victim_id,
                    s->trace_ev_q[e].victim_id,
                    s->trace_ev_q[e].headshot ? "true" : "false",
                    s->trace_ev_q[e].wallbang ? "true" : "false",
                    s->trace_ev_q[e].weapon_id,
                    (unsigned long long)s->trace_ev_q[e].t_ms);
        }
        s->trace_ev_n = 0;
        fputs("]}", row_fp);
        int mem_err = ferror(row_fp);
        if (fclose(row_fp) != 0 || mem_err) {
            s->trace_dropped++;
            continue;
        }
        size_t row_len = strlen(row_buf);
        if (s->trace_hmac_loaded) {
            char *sig_pos = strstr(row_buf, "\"row_sig\":\"");
            if (!sig_pos) {
                s->trace_dropped++;
                continue;
            }
            sig_pos += 11;
            char sig_hex[65];
            trace_hmac_sha256(s->trace_hmac_key, s->trace_hmac_key_len, row_buf, row_len, sig_hex);
            memcpy(sig_pos, sig_hex, 64);
        }
        row_buf[row_len] = '\n';
        row_len++;
        if (fwrite(row_buf, 1, row_len, s->trace_fp) != row_len || ferror(s->trace_fp)) {
            fprintf(stderr, "[v10-bridge] human_trace write error on %s; disabling session trace\n", s->trace_path);
            s->trace_failed = 1;
            s->trace_dropped++;
            trace_close_session(s);
            return;
        }
        long pos_after = ftell(s->trace_fp);
        uint64_t delta = (pos_after > pos_before && pos_before >= 0) ? (uint64_t)(pos_after - pos_before) : 512u;
        s->trace_bytes += delta;
        if (s->bridge) s->bridge->trace_total_bytes += delta;
        s->trace_rows++;
    }
    if ((s->trace_rows % 30) == 0) {
        if (fflush(s->trace_fp) != 0) {
            fprintf(stderr, "[v10-bridge] human_trace fflush error on %s; disabling session trace\n", s->trace_path);
            s->trace_failed = 1;
            s->trace_dropped++;
            trace_close_session(s);
        }
    }
}

static void handle_client(V10Session *s, const char *label, const KrunkerValue *args, uint32_t argc) {
    const KrunkerValue *a0 = argc ? &args[0] : NULL;
    if (!strcmp(label, V10_OUT_LOAD) || !strcmp(label, V10_OUT_SANDBOX_HOST)) {
        if (!strcmp(label, V10_OUT_SANDBOX_HOST)) s->is_sandbox = 1;
        /* the client is ready: the native server answers with INIT once it has HELLO */
        if (s->hello_sent) return;
        s->hello_sent = 1;
        uint8_t hello[V10_HELLO_PAYLOAD_SIZE];
        v10_hello_payload(hello);
        write_native(s, NET_PACKET_HELLO, hello, sizeof hello);
    } else if (!strcmp(label, V10_OUT_ENTER_GAME)) {
        if (!s->hello_sent) {
            /* If the client sent "en" before "load"/"sbxh", send HELLO first so server_bin does not
             * keep peer_minor=0, peer_patch=0 and emit V1 STATE (57 B) / V1 RECON (58 B) / V2 SPAWN (106 B). */
            s->hello_sent = 1;
            uint8_t hello[V10_HELLO_PAYLOAD_SIZE];
            v10_hello_payload(hello);
            write_native(s, NET_PACKET_HELLO, hello, sizeof hello);
        }
        uint8_t ent[V10_ENT_SIZE], copies[V10_SKIN_COPY_IDS_SIZE];
        /* v10.0.7 sends an owned copy's slot as "<copyId>#<index>" (deob-10.0.7.js:215052, :24381-24383): the ENT takes
         * the index, and the copies go to the native server right before it in NET_EXT_KN_SKIN_COPY_IDS, every time, as
         * a native client sends them (a slot that no longer names a copy goes back to 0) */
        if (v10_encode_enter(a0, ent)) {
            if (v10_encode_skin_copy_ids(a0, copies)) write_native(s, NET_PACKET_EXT, copies, sizeof copies);
            write_native(s, NET_PACKET_ENT, ent, sizeof ent);
        }
        /* challMode: the join's array item 7 (EN.CHALLENGE), truthy */
        s->chall_mode = a0 && a0->type == KRUNKER_ARRAY && a0->len > 7 && v10_truthy(&a0->u.items[7]) ? 1 : 0;
        /* The official server answers every ENT with our spawn and START, and the client's loading waits for that START (its
         * enterGame sets loading, and only START clears it). The native server does not spawn a player who is alive, so when
         * we are alive it answers neither: our last spawn goes out again here, as its SPAWN would (the add and START). */
        if (s->own_alive && s->own_spawn_n) {
            const size_t n = s->own_spawn_n;
            uint8_t *again = malloc(n);
            if (again) {
                memcpy(again, s->own_spawn, n);
                handle_native(s, NET_PACKET_SPAWN, again, n);
                free(again);
            }
        }
    } else if (!strcmp(label, V10_OUT_INPUT)) {
        /* the input window: every frame to the native server, NET_INPUT_BATCH_MAX to a packet (a malformed q is dropped) */
        size_t count = 0;
        NetInputPacket *frames = v10_decode_input(&s->input, args, argc, &count);
        if (frames) {
            trace_on_input_frames(s, frames, count);
            for (size_t i = 0; i < count; i += NET_INPUT_BATCH_MAX) {
                const size_t n = count - i < NET_INPUT_BATCH_MAX ? count - i : NET_INPUT_BATCH_MAX;
                uint8_t payload[1 + NET_INPUT_BATCH_MAX * sizeof(NetInputPacket)];
                const size_t len = v10_encode_input_batch(&frames[i], n, payload);
                write_native(s, NET_PACKET_INPUT_BATCH, payload, len);
            }
            free(frames);
        }
    } else if (!strcmp(label, V10_OUT_CHAT_MESSAGE)) {
        /* CHAT_MESSAGE is ["ct", channel, text] in the official client (game.deob 10.0.2): the text is the second
           argument, and channel 1 is the team chat (getChatTeam). A bare ["ct", text] is still read as global. A
           channel that is not a number is not a channel: the text is then the first argument, as before. */
        const int channelled = argc >= 2 && args[0].type == KRUNKER_NUM;
        const KrunkerValue *line = channelled ? &args[1] : a0;
        const int team = channelled && args[0].u.num == 1;
        uint8_t text[V10_CHAT_TEXT_SIZE];
        const size_t n = v10_encode_chat(line, text);
        if (n && team) {
            uint8_t v7[1 + V10_CHAT_TEXT_SIZE];
            v7[0] = 1; /* NetChatV7SendPacket.channel: CHAT_CHANNEL_TEAM */
            memcpy(v7 + 1, text, n);
            write_native(s, NET_PACKET_CHAT_V7, v7, n + 1);
        } else if (n) {
            write_native(s, NET_PACKET_CHAT_SEND, text, n);
        }
    } else if (!strcmp(label, V10_OUT_PING)) {
        if (s->ws_ping_inflight) {
            const uint64_t now = kn_now_ms();
            uint64_t rtt = now >= s->ws_ping_sent_ms ? (now - s->ws_ping_sent_ms) : 0;
            if (rtt < 1) rtt = 1;
            if (rtt > 60000) rtt = 60000;
            s->ws_ping_inflight = 0;
            s->ws_ping_measured = 1;
            s->last_ping_ms = (int32_t)rtt;
            send_ws(s, V10_IN_SOCKET_PING_RESULT, (KrunkerValue[]){KRUNKER_V_NUM((double)rtt)}, 1);
        }
    }
    /* anything else (movement input, the rest of the v10 labels) is not translated yet: dropped */
}

/* ---- the native packets (handleNativePacket) */

static int skins_index(const V10Session *s, int32_t uid) {
    for (size_t i = 0; i < s->skins_n; i++)
        if (s->skins[i].skins.uid == uid) return (int)i;
    return -1;
}

static void flush_bot_sync(V10Session *s) {
    if (!s->ai_active) return;
    s->ai_active = 0;
    trace_on_ai_sync(s, s->ai_sync, s->ai_n);
    V10Out o;
    v10_out_init(&o);
    KrunkerValue list = s->ai_n ? v10_bot_sync_list(&o, s->ai_sync, s->ai_n) : KRUNKER_V_NUM(0);
    v10_push(&o, V10_IN_SYNC_ALL_AI, &list, 1);
    send_out(s, &o);
    v10_out_free(&o);
    s->ai_n = 0;
}

static void flush_player_states(V10Session *s) {
    const int marked = s->k_marked;
    s->k_marked = 0;
    if ((s->kn == 0 && !marked) || s->stopped) {
        s->kn = 0;
        return;
    }
    V10Out o;
    v10_out_init(&o);
    /* v10 "k" UPDATE_PLAYERS expects a flat array of stride 13 (deob-10.0.3.js:258582, krunker_link.c:584). */
    const size_t flat_n = s->kn * V10_STATE_FIELDS;
    KrunkerValue *flat = s->kn ? v10_arena(&o, flat_n * sizeof *flat) : NULL;
    for (size_t i = 0; flat && i < s->kn; i++) {
        const KrunkerValue rec = v10_state_record(&o, &s->kbatch[i]);
        if (rec.type == KRUNKER_ARRAY && rec.len == V10_STATE_FIELDS) {
            memcpy(flat + i * V10_STATE_FIELDS, rec.u.items, V10_STATE_FIELDS * sizeof *flat);
        }
    }
    if (flat || !s->kn) { /* a marked sync with nobody in it: the empty list (v10 updateState, deob-10.0.3.js:222350) */
        const KrunkerValue args[3] = {
            KRUNKER_V_ARRAY(flat, (uint32_t)flat_n),
            KRUNKER_V_NUM(V10_STATE_SEND_HZ),
            KRUNKER_V_NUM((double)(kn_now_ms() - (uint64_t)s->started_ms)),
        };
        send_ws(s, V10_IN_UPDATE_PLAYERS, args, 3);
    }
    v10_out_free(&o);
    s->kn = 0;
}

static int kbatch_push(V10Session *s, const V10StateRec *r) {
    if (s->kn == s->kcap) {
        const size_t cap = s->kcap ? s->kcap * 2 : 16;
        V10StateRec *k = realloc(s->kbatch, cap * sizeof *k);
        if (!k) return -1;
        s->kbatch = k;
        s->kcap = cap;
    }
    s->kbatch[s->kn++] = *r;
    return 0;
}

static int ai_push(V10Session *s, const V10BotChunk *c) {
    for (size_t i = 0; i < c->count; i++) {
        if (s->ai_n == s->ai_cap) {
            const size_t cap = s->ai_cap ? s->ai_cap * 2 : 32;
            V10BotEntry *e = realloc(s->ai_sync, cap * sizeof *e);
            if (!e) return -1;
            s->ai_sync = e;
            s->ai_cap = cap;
        }
        s->ai_sync[s->ai_n++] = c->entries[i];
    }
    return 0;
}

static void set_skins(V10Session *s, const V10Skins *skins) {
    const int at = skins_index(s, skins->uid);
    if (at >= 0) {
        s->skins[at].skins = *skins;
        return;
    }
    if (s->skins_n == s->skins_cap) {
        const size_t cap = s->skins_cap ? s->skins_cap * 2 : 8;
        V10SkinsEntry *e = realloc(s->skins, cap * sizeof *e);
        if (!e) return;
        s->skins = e;
        s->skins_cap = cap;
    }
    s->skins[s->skins_n++].skins = *skins;
}

static void emit_init(V10Session *s);

static void try_emit_init(V10Session *s) {
    if (!s->have_pending_init || !s->have_map_text || !s->have_config_text || !s->network_received || !s->ranked_received) return;
    emit_init(s);
}

static void emit_init(V10Session *s) {
    if (!s->have_pending_init) return;
    const V10Init init = s->pending_init;
    s->have_pending_init = 0;
    V10Out o;
    v10_out_init(&o);
    const KrunkerValue config = v10_config_value(&o, s->config_root);
    const KrunkerValue network = v10_network_value(&o, &s->network);
    v10_init_game_ex(&o, &init, s->map_text, s->map_len, config, network, s->ranked, s->has_ent_seed, s->ent_seed,
                     s->is_sandbox ? s->socket_id : NULL, s->is_sandbox ? 0 : 1);
    send_out(s, &o);
    v10_out_free(&o);
    s->init_sent = 1;
    s->mode_index = init.mode_index;
    s->client_id = init.client_id;
    /* the held packets run in order; a stop empties the rest */
    const size_t held_n = s->queue_n;
    V10Queued *held = s->queue;
    s->queue = NULL;
    s->queue_n = 0;
    s->queue_cap = 0;
    for (size_t i = 0; i < held_n; i++) {
        if (!s->closed) handle_native(s, held[i].type, held[i].payload, held[i].len);
        free(held[i].payload);
    }
    free(held);
}

static void hold_push(V10Session *s, uint8_t type, const uint8_t *p, size_t n) {
    if (s->held_n == s->held_cap) {
        const size_t cap = s->held_cap ? s->held_cap * 2 : 4;
        V10Queued *q = realloc(s->held, cap * sizeof *q);
        if (!q) { close_session(s, 1011, "out of memory", 0); return; }
        s->held = q;
        s->held_cap = cap;
    }
    uint8_t *copy = malloc(n ? n : 1);
    if (!copy) { close_session(s, 1011, "out of memory", 0); return; }
    memcpy(copy, p, n);
    s->held[s->held_n++] = (V10Queued){.type = type, .payload = copy, .len = n};
}

/* the held packets run in order once START is out (they are the client's state after its spawn) */
static void flush_held(V10Session *s) {
    const size_t n = s->held_n;
    V10Queued *held = s->held;
    s->held = NULL;
    s->held_n = 0;
    s->held_cap = 0;
    for (size_t i = 0; i < n; i++) {
        if (!s->closed) handle_native(s, held[i].type, held[i].payload, held[i].len);
        free(held[i].payload);
    }
    free(held);
}

/* the name of a uid, from its SPAWN (the end table's name cell) */
static void remember_name(V10Session *s, int32_t uid, const char *name) {
    for (size_t i = 0; i < s->names_n; i++) {
        if (s->names[i].uid == uid) { snprintf(s->names[i].name, sizeof s->names[i].name, "%s", name); return; }
    }
    if (s->names_n == sizeof s->names / sizeof s->names[0]) return; /* more players than the table: the end table names them ""*/
    s->names[s->names_n].uid = uid;
    snprintf(s->names[s->names_n].name, sizeof s->names[s->names_n].name, "%s", name);
    s->names_n++;
}

/* an END with no MODE_END after it: it goes out without an end table */
static void flush_pending_end(V10Session *s) {
    uint8_t *end = s->pending_end;
    const size_t n = s->pending_end_n;
    s->pending_end = NULL;
    s->pending_end_n = 0;
    V10Out o;
    v10_out_init(&o);
    v10_map_end(&o, end, n, s->has_end_medals ? &s->end_medals : NULL, NULL);
    s->has_end_medals = 0;
    free(end);
    finish_out(s, &o, "END");
}

/* the end data kept for a MODE_END: used once, or dropped with the round */
static void clear_end_extras(V10Session *s) {
    s->has_end_stats = 0;
    s->end_row_n = 0;
    s->has_zombie_stats = 0;
    s->end_skin_n = 0;
}

/* NET_EXT_KN_END_STATS and NET_EXT_KN_END_ROW: they come between the ENDs and MODE_END, so they must not end the held END
 * without its table */
static int is_end_stats(uint8_t type, const uint8_t *p, size_t n) {
    return type == NET_PACKET_EXT && n >= 2 && (rd_u16(p, 0) == NET_EXT_KN_END_STATS || rd_u16(p, 0) == NET_EXT_KN_END_ROW);
}

/* a new round (the server's MAP_INFO after the init): the next map's config, networking, INIT and RANKED come after it
 * (net_send_init), so the client gets the same v10 "init" for that map. Those are waited for again; START comes with our
 * next active SPAWN, and the others' adds are held until then. */
static void round_restart(V10Session *s) {
    s->init_sent = 0;
    s->started = 0;
    s->has_ent_seed = 0; /* the next round's INIT is followed by its own */
    cJSON_Delete(s->controlled);
    s->controlled = NULL;
    s->own_alive = 0;
    s->have_config_text = 0;
    s->network_received = 0;
    s->ranked_received = 0;
    clear_end_extras(s);
}

/* our own SPAWN, kept while we are alive: an ENT from the client is answered with it (see the ENTER_GAME case). A dead or
 * waiting SPAWN only sets own_alive to 0. */
static void remember_own_spawn(V10Session *s, const uint8_t *p, size_t n, int active) {
    s->own_alive = active ? 1 : 0;
    if (!active) return;
    if (n > s->own_spawn_cap) {
        uint8_t *grown = realloc(s->own_spawn, n);
        if (!grown) { s->own_spawn_n = 0; return; }
        s->own_spawn = grown;
        s->own_spawn_cap = n;
    }
    memcpy(s->own_spawn, p, n);
    s->own_spawn_n = n;
}

/* One JSON record of NetExtJsonChunk slices (net_ext.h): the record once its last slice is in, NULL meanwhile or when
 * the slices are broken (a new record starts at slice 0) */
static cJSON *ent_record(V10Session *s, const uint16_t subtype, const uint8_t *body, const size_t n) {
    if (n < sizeof(NetExtJsonChunk)) return NULL;
    const int part = body[0], parts = body[1];
    const uint8_t *data = body + sizeof(NetExtJsonChunk);
    const size_t len = n - sizeof(NetExtJsonChunk);
    if (!parts || part >= parts) return NULL;
    if (parts == 1) return cJSON_ParseWithLength((const char *)data, len);
    if (part == 0 || s->ent_chunk_subtype != subtype || part != s->ent_chunk_next) {
        free(s->ent_chunk);
        s->ent_chunk = NULL;
        s->ent_chunk_len = 0;
        if (part != 0) return NULL;
        s->ent_chunk_subtype = subtype;
        s->ent_chunk_parts = parts;
    }
    char *grown = realloc(s->ent_chunk, s->ent_chunk_len + len);
    if (!grown) return NULL;
    s->ent_chunk = grown;
    memcpy(s->ent_chunk + s->ent_chunk_len, data, len);
    s->ent_chunk_len += len;
    s->ent_chunk_next = part + 1;
    if (s->ent_chunk_next < s->ent_chunk_parts) return NULL;
    cJSON *rec = cJSON_ParseWithLength(s->ent_chunk, s->ent_chunk_len);
    free(s->ent_chunk);
    s->ent_chunk = NULL;
    s->ent_chunk_len = 0;
    s->ent_chunk_next = 0;
    return rec;
}

static void handle_native(V10Session *s, uint8_t type, const uint8_t *p, size_t n) {
    if (s->closed) return;
    if (s->bridge->trace) {
        char hex[24] = "";
        if (n <= 8) {
            for (size_t i = 0; i < n; i++) snprintf(hex + 1 + 2 * i, sizeof hex - 1 - 2 * i, "%02x", p[i]);
            hex[0] = n ? ' ' : 0;
        }
        TRACE(s, "%.5s native %s (%zu B)%s\n", s->socket_id, native_name(type, p, n), n, hex);
    }
    if (type == NET_PACKET_PING) {
        write_native(s, NET_PACKET_PONG, p, n);
        return;
    }
    if (type == NET_PACKET_PING_RESULT) {
        if (n != sizeof(NetPingResultPacket)) { stop_at(s, "PING_RESULT", "malformed"); return; }
        const int32_t ms = rd_i32(p, 0);
        if (!s->ws_ping_inflight && !s->ws_ping_measured) {
            s->last_ping_ms = ms > 0 ? ms : 0;
        } else if (ms > 0 && s->last_ping_ms <= 0) {
            s->last_ping_ms = ms;
        }
        return;
    }
    if (s->stopped) return;
    /* an END waits for the MODE_END that follows it: any other packet first ends it without an end table */
    if (s->pending_end && type != NET_PACKET_MODE_END && !is_end_stats(type, p, n)) flush_pending_end(s);
    if (s->stopped) return;
    if (s->init_sent && type == NET_PACKET_MAP_INFO) round_restart(s);
    /* SYNC_PLAYER's sendVals (NET_EXT_PLAYER_MOVE_VALS, right before the RECON of the same ack): its "l" carries them */
    if (type == NET_PACKET_EXT && n >= 2 + sizeof(NetPlayerMoveValsPacket) && rd_u16(p, 0) == NET_EXT_PLAYER_MOVE_VALS) {
        memcpy(&s->move_vals, p + 2, sizeof(s->move_vals));
        s->has_move_vals = 1;
        return;
    }
    /* v10.0.3 entities: the match seed after an INIT goes into that init's syncData.entSeed (deob-10.0.3.js:220292). KN's
     * server sends it ahead of the ranked flag (net.c), the EXT this bridge builds its init on, so it is always in time; a
     * later one (an older server) cannot reach the client (v10 reads it in the init only): its ctx.rand then differs until
     * the baselines put the entities right. The controlled entity waits for the RECON it precedes ("l"'s tail). */
    if (type == NET_PACKET_EXT && n >= 2 && (rd_u16(p, 0) == NET_EXT_ENTITY_SEED || rd_u16(p, 0) == NET_EXT_ENTITY_CONTROLLED)) {
        const uint16_t sub = rd_u16(p, 0);
        cJSON *rec = ent_record(s, sub, p + 2, n - 2);
        if (!rec) return;
        if (sub == NET_EXT_ENTITY_SEED) {
            const cJSON *v = cJSON_IsArray(rec) ? cJSON_GetArrayItem(rec, 0) : rec;
            if (cJSON_IsNumber(v) && !s->init_sent) {
                s->has_ent_seed = 1;
                s->ent_seed = v->valuedouble;
            }
            cJSON_Delete(rec);
        } else {
            cJSON_Delete(s->controlled);
            s->controlled = rec;
        }
        return;
    }
    const int ranked = type == NET_PACKET_EXT && n >= 3 && rd_u16(p, 0) == V10_EXT_RANKED;
    const int init_part = type == NET_PACKET_MAP_DATA || type == NET_PACKET_GAME_CONFIG || type == NET_PACKET_NETWORK_DATA || ranked;
    if (s->have_pending_init && !init_part) {
        queue_push(s, type, p, n);
        return;
    }
    V10Out o;
    if (s->init_sent && type == NET_PACKET_GLOBAL_VALUE) {
        V10GlobalValue gv;
        if (!v10_parse_global_value(p, n, &gv)) {
            fprintf(stderr, "[v10-bridge] drop: malformed GLOBAL_VALUE len=%zu\n", n);
            return;
        }
        /* v10 gv cannot clear prior keys: log and drop the reset flag, keeping the session alive. */
        if (gv.reset && s->global_values_sent) {
            fprintf(stderr, "[v10-bridge] drop: GLOBAL_VALUE reset after values len=%zu (v10 gv cannot clear)\n", n);
        }
        if (gv.key[0] == 0) return;
        s->global_values_sent = 1;
        v10_out_init(&o);
        const KrunkerValue args[2] = {KRUNKER_V_STR(gv.key), KRUNKER_V_NUM(gv.value)};
        v10_push(&o, V10_IN_UPDATE_GLOBAL_VALUE, args, 2);
        finish_out(s, &o, "GLOBAL_VALUE");
        return;
    }
    /* the player's own custVals: cv [key, value] (v10 CUSTOM_VAL, deob-10.0.3.js:258558) */
    if (s->init_sent && type == NET_PACKET_CUSTOM_VALUE) {
        V10GlobalValue cv; /* the same NetValuePacket */
        if (!v10_parse_global_value(p, n, &cv)) {
            fprintf(stderr, "[v10-bridge] drop: malformed CUSTOM_VALUE len=%zu\n", n);
            return;
        }
        if (cv.key[0] == 0) return;
        v10_out_init(&o);
        const KrunkerValue args[2] = {KRUNKER_V_STR(cv.key), KRUNKER_V_NUM(cv.value)};
        v10_push(&o, V10_IN_CUSTOM_VAL, args, 2);
        finish_out(s, &o, "CUSTOM_VALUE");
        return;
    }
    /* a string "cv" / "gv" (net_ext.h NetValueTextPacket): v10 takes the string as it is (Load Data's non-number) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_VALUE_TEXT) {
        if (n < 2 + sizeof(NetValueTextPacket)) {
            fprintf(stderr, "[v10-bridge] drop: malformed EXT VALUE_TEXT len=%zu\n", n);
            return;
        }
        NetValueTextPacket t;
        memcpy(&t, p + 2, sizeof(t));
        t.key[sizeof(t.key) - 1] = 0;
        t.text[sizeof(t.text) - 1] = 0;
        const int global = t.type == NET_PACKET_GLOBAL_VALUE;
        if (global && (t.flags & 0x01) && s->global_values_sent) {
            fprintf(stderr, "[v10-bridge] drop: EXT VALUE_TEXT reset after values len=%zu (v10 gv cannot clear)\n", n);
        }
        if (t.key[0] == 0) return;
        if (global) s->global_values_sent = 1;
        v10_out_init(&o);
        const KrunkerValue args[2] = {KRUNKER_V_STR(t.key), KRUNKER_V_STR(t.text)};
        v10_push(&o, global ? V10_IN_UPDATE_GLOBAL_VALUE : V10_IN_CUSTOM_VAL, args, 2);
        finish_out(s, &o, "EXT VALUE_TEXT");
        return;
    }
    if (s->init_sent && (type == NET_PACKET_MODE_STATE || type == NET_PACKET_OBJECT_STATE)) {
        v10_out_init(&o);
        if (type == NET_PACKET_MODE_STATE) v10_map_mode_state(&o, p, n);
        else v10_map_object_state(&o, p, n);
        if (type == NET_PACKET_MODE_STATE && !o.stop) s->objective_weapon = rd_i32(p, 80) >= 0;
        finish_out(s, &o, native_name(type, p, n));
        return;
    }
    if (ranked) {
        const int value = p[2] != 0;
        if (s->init_sent && value != s->ranked) {
            { stop_at(s, "EXT 0x8050 RANKED", "the ranked flag changed after the init: v10 takes it in the init only"); return; }
        }
        s->ranked = value;
        s->ranked_received = 1;
        try_emit_init(s);
        return;
    }
    /* init's eventIndex (NET_EXT_INIT_EVENT, right after the INIT): v10 has no message for it after its init, which this
     * bridge may have built already (v10_init_game puts 0 there): consumed. Deliberate: a bridged v10 page plays no
     * event (an event 3 round would show the EVENT prefab's meshes, deob-10.0.3.js:256309) */
    if (type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_INIT_EVENT) return;
    /* the start of a player sync (net_ext.h NET_EXT_PLAYER_SYNC): this chunk's "k" goes out even when it lists nobody,
     * so the v10 client's hideAll runs for it as for the server's own "k" (deob-10.0.3.js:258582) */
    if (type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_PLAYER_SYNC) {
        if (s->init_sent) s->k_marked = 1;
        return;
    }
    /* the match phase (0 INITIALIZING .. 5 ENDED, v10's enum): gsc [gameState] (v10.js 218899) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 3 && rd_u16(p, 0) == NET_EXT_GAME_STATE) {
        v10_out_init(&o);
        const KrunkerValue arg = KRUNKER_V_NUM(p[2]);
        v10_push(&o, V10_IN_GAME_STATE_CHANGED, &arg, 1);
        finish_out(s, &o, "EXT 0x0901 GAME_STATE");
        return;
    }
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_GAME_ANNOUNCEMENT) {
        v10_out_init(&o);
        v10_map_game_announcement(&o, p + 2, n - 2);
        finish_out(s, &o, "EXT 0x0302 ANNOUNCEMENT");
        return;
    }
    if (s->init_sent && type == NET_PACKET_SOCIAL_V7) return;   /* a v7 capability notice: chat goes as CHAT_SEND */
    /* EXT 0x8120: a join or leave line about a player, formatted as a server line (v10_map_server_line) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_SERVER_LINE) {
        v10_out_init(&o);
        v10_map_server_line(&o, p + 2, n - 2);
        finish_out(s, &o, "EXT 0x8120 SERVER_LINE");
        return;
    }
    /* KN's account rights (EXT 0x8001): no v10 message, consumed (as the TS) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_ACCOUNT_RIGHTS) return;
    /* FAILED_TO_ENTER (EXT 0x8033): forward v10 "fe" [reason] so spawn hold or death delay does not kill the session */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_OFFICIAL_ENTER_FAILED) {
        size_t tlen = n - 2;
        while (tlen > 0 && p[2 + tlen - 1] == 0) tlen--;
        v10_out_init(&o);
        if (tlen > 0) {
            const KrunkerValue arg = v10_text(&o, p + 2, tlen);
            v10_push(&o, V10_IN_FAILED_TO_ENTER, &arg, 1);
        } else {
            v10_push(&o, V10_IN_FAILED_TO_ENTER, NULL, 0);
        }
        finish_out(s, &o, "EXT 0x8033 ENTER_FAILED");
        return;
    }
    /* Official chat i18n (EXT 0x8031): consume cleanly so live-event notices do not stop the bridge */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_OFFICIAL_CHAT_I18N) return;
    /* EXT 0x0200..0x0208 player state extensions: translate directly to v10 messages */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2) {
        switch (rd_u16(p, 0)) {
        case NET_EXT_PLAYER_POSE:
            v10_out_init(&o); v10_map_player_pose(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0200"); return;
        case NET_EXT_PLAYER_LOCKS:
            v10_out_init(&o); v10_map_player_locks(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0201"); return;
        case NET_EXT_PLAYER_SPEED_BOOST:
            v10_out_init(&o); v10_map_speed_boost(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0202"); return;
        case NET_EXT_PLAYER_ANIM:
            v10_out_init(&o); v10_map_player_anim(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0204"); return;
        case NET_EXT_PLAYER_ASSET_ID:
            v10_out_init(&o); v10_map_player_asset_id(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0205"); return;
        case NET_EXT_PLAYER_INTER_PROG:
            v10_out_init(&o); v10_map_inter_prog(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0208"); return;
        case NET_EXT_PLAYER_NAME:
            if (n == 2 + sizeof(NetPlayerNamePacket)) {
                NetPlayerNamePacket pn;
                memcpy(&pn, p + 2, sizeof pn);
                char nm[sizeof pn.name + 1];
                memcpy(nm, pn.name, sizeof pn.name);
                nm[sizeof pn.name] = 0;
                remember_name(s, pn.uid, nm);
            }
            v10_out_init(&o); v10_map_player_name(&o, p + 2, n - 2, s->client_id, s->socket_id); finish_out(s, &o, "EXT 0x0203"); return;
        case NET_EXT_UNBOX_MESSAGE:
            v10_out_init(&o); v10_map_unbox_message(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0304"); return;
        case NET_EXT_LOTTERY_PRIZE_WON:
            v10_out_init(&o); v10_map_lottery_prize(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0305"); return;
        case NET_EXT_SPIN_WHEEL_RESPONSE:
            v10_out_init(&o); v10_map_spin_wheel(&o, p + 2, n - 2, s->socket_id); finish_out(s, &o, "EXT 0x0306"); return;
        case NET_EXT_CHARGE_CONSENT_REQUEST:
            v10_out_init(&o); v10_map_charge_consent_request(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0500"); return;
        case NET_EXT_LATEST_RANKED_MMR_CHANGE:
            v10_out_init(&o); v10_map_latest_ranked_mmr(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0601"); return;
        case NET_EXT_WARS_CLAN:
            v10_out_init(&o); v10_map_wars_clan(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0602"); return;
        case NET_EXT_VOTE_KICK_STATE:
            v10_out_init(&o); v10_map_vote_kick_state(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0801"); return;
        case NET_EXT_KPD_RESPONSE:
            v10_out_init(&o); v10_map_kpd_response(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0803"); return;
        case NET_EXT_KPD_RESET:
            v10_out_init(&o); v10_push(&o, V10_IN_KPD_RESET, NULL, 0); finish_out(s, &o, "EXT 0x0804"); return;
        case NET_EXT_MARK_POSITION:
            v10_out_init(&o); v10_map_mark_position(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0900"); return;
        case NET_EXT_VOTE_FORFEIT:
            v10_out_init(&o); v10_map_vote_forfeit(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0902"); return;
        case NET_EXT_PROP_UPDATE:
            v10_out_init(&o); v10_map_prop_update(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0a00"); return;
        case NET_EXT_PROP_ROTATION:
            v10_out_init(&o); v10_map_prop_rotation(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0a01"); return;
        case NET_EXT_STALKER_PICKED:
            v10_out_init(&o); v10_push(&o, V10_IN_STALKER_PICKED, NULL, 0); finish_out(s, &o, "EXT 0x0a11"); return;
        case NET_EXT_TRADE_RESPONSE:
            v10_out_init(&o); v10_map_trade_response(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0b10"); return;
        case NET_EXT_TRADE_ITEM:
            v10_out_init(&o); v10_map_trade_item(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0b12"); return;
        case NET_EXT_TRADE_CURRENCY_STATE:
            v10_out_init(&o); v10_map_trade_currency_state(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0b13"); return;
        case NET_EXT_TRADE_CHAT_LINE:
            v10_out_init(&o); v10_map_trade_chat_line(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0b15"); return;
        case NET_EXT_CAPTCHA:
            v10_out_init(&o); v10_map_captcha(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x0c00"); return;
        case NET_EXT_CAPTCHA_ANSWER:
            v10_out_init(&o); v10_push(&o, V10_IN_CAPTCHA_ANSWER, NULL, 0); finish_out(s, &o, "EXT 0x0c01"); return;
        case NET_EXT_KN_OFFICIAL_AMMO:
            v10_out_init(&o); v10_map_official_ammo(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x8030"); return;
        case NET_EXT_KN_OFFICIAL_COUNTDOWN:
            v10_out_init(&o); v10_map_official_countdown(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x8038"); return;
        case NET_EXT_KN_OFFICIAL_OBJECT_MOVED:
            v10_out_init(&o); v10_map_object_moved(&o, p + 2, n - 2); finish_out(s, &o, "EXT 0x8082"); return;
        /* S->C EXT ids consumed cleanly (no standalone v10 wire message or metadata prefix) */
        case NET_EXT_KPD_DATA:
        case NET_EXT_BOT_CONFIG:
        case NET_EXT_PLAYER_SOUND_FALLOFF:
        case NET_EXT_TRADE_OPEN:
        case NET_EXT_TRADE_RESULT:
        case NET_EXT_SKIN_DEFINITION_CHANGED:
        case NET_EXT_SPIN_WHEELS_UPDATED:
        case NET_EXT_SPEECH_BUBBLE:
        case NET_EXT_DISCORD_LINK_RESULT:
        case NET_EXT_VOTE_FORFEIT_STATE:
            return;
        default:
            break;
        }
    }
    /* Optional KrunkNative-only metadata extensions (rank flags, titles, bot paths, hit/kill hints, etc.):
     * consume cleanly so live matches with bots/accounts never halt on non-essential KN extensions. */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2) {
        switch (rd_u16(p, 0)) {
        case NET_EXT_KN_LACED:
        case NET_EXT_KN_BOT_PATH:
        case NET_EXT_KN_STRIKE_ROUND:
        case NET_EXT_KN_HIT_DAMAGE:
            trace_on_hit_damage_ext(s, p + 2, n - 2);
            return;
        case NET_EXT_KN_SERVER_NAMES:
        case NET_EXT_KN_CHAT_NAMES:
        case NET_EXT_KN_STRIKE_KILL_FLAG:
        case NET_EXT_KN_GUEST_EARNED:
        case NET_EXT_KN_RANKED_NOTICE:
        case NET_EXT_KN_CHAT_ACTIONS:
        case NET_EXT_KN_END_ITEM:
        case NET_EXT_KN_SKIN_STAT:
        case NET_EXT_KN_VIDEO_AD:
        case NET_EXT_KN_CREATION_INFO:
        case NET_EXT_KN_HIT_SILENT:
        case NET_EXT_KN_KILL_PACKAGE:
        case NET_EXT_KN_PLAYER_RANK_FLAG:
        case NET_EXT_KN_PLAYER_TITLE:
            return;
        default:
            break;
        }
    }
    /* KN's account record (level, clan, flags) for the nametags: no v10 message; the add record carries the player */
    if (s->init_sent && type == NET_PACKET_PLAYER_INFO) return;
    if (s->init_sent && type == NET_PACKET_LEADERBOARD) {
        v10_out_init(&o);
        size_t rows = 0;
        v10_map_leaderboard(&o, p, n, s->mode_index, s->leader_rows, &rows);
        if (!o.stop && !o.oom) {
            s->leader_count = rows;
            s->leader_have = 1;
        }
        finish_out(s, &o, "LEADERBOARD");
        return;
    }
    if (s->init_sent && type == NET_PACKET_LEADER_STATS) {
        v10_out_init(&o);
        v10_map_leader_stats(&o, p, n, s->mode_index, s->leader_rows, s->leader_count, s->leader_have);
        finish_out(s, &o, "LEADER_STATS"); /* "7" for a mode whose columns are not the LEADERBOARD's */
        return;
    }
    /* the end data MODE_END and END lack, kept for the end table (v10_end_table) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_END_ROW) {
        NetEndRowPacket row;
        if (n != 2 + sizeof row) { stop_at(s, "EXT 0x81e1 END_ROW", "malformed"); return; }
        memcpy(&row, p + 2, sizeof row);
        /* the rows come in the end order (mode_send_end_rows); one out of order would put a player in another's place */
        if (row.index != (int32_t)(NET_MODE_END_MAX + s->end_row_n) || s->end_row_n >= sizeof s->end_rows / sizeof s->end_rows[0]) {
            stop_at(s, "EXT 0x81e1 END_ROW", "a row out of the end order");
            return;
        }
        s->end_rows[s->end_row_n++] = row;
        return;
    }
    if (s->init_sent && is_end_stats(type, p, n)) {
        if (n != 2 + sizeof s->end_stats) { stop_at(s, "EXT 0x81e0 END_STATS", "malformed"); return; }
        memcpy(&s->end_stats, p + 2, sizeof s->end_stats);
        s->has_end_stats = 1;
        return;
    }
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && rd_u16(p, 0) == NET_EXT_KN_END_REWARD) {
        NetEndRewardPacket reward;
        if (n != 2 + sizeof reward) { stop_at(s, "EXT 0x81d0 END_REWARD", "malformed"); return; }
        memcpy(&reward, p + 2, sizeof reward);
        size_t i = 0;
        while (i < s->end_skin_n && s->end_skins[i].uid != reward.uid) i++;
        if (i == s->end_skin_n && s->end_skin_n < NET_END_ROWS_MAX) s->end_skin_n++;
        if (i < s->end_skin_n) s->end_skins[i] = (V10EndSkin){reward.uid, reward.skin};
        return;
    }
    if (s->init_sent && type == NET_PACKET_ZOMBIE_STATS) {
        if (n != sizeof s->zombie_stats) { stop_at(s, "ZOMBIE_STATS", "malformed"); return; }
        memcpy(&s->zombie_stats, p, sizeof s->zombie_stats);
        s->has_zombie_stats = 1;
        return;
    }
    /* AI_ADD (90) is the v3 encoding of a bot; a 1.3+ peer gets AI_ADD_V7 (162) as well: the v3 one is consumed */
    if (s->init_sent && type == NET_PACKET_STATE) {
        V10StateRec rec;
        if (!v10_map_state(p, n, &rec)) {
            fprintf(stderr, "[v10-bridge] drop: malformed STATE len=%zu\n", n);
            return;
        }
        shooter_set(s, rec.uid, rec.x, rec.y, rec.z, rec.height); /* the origin of this player's shots */
        trace_on_state(s, &rec);
        if (rec.uid != s->client_id && kbatch_push(s, &rec)) close_session(s, 1011, "out of memory", 0);
        return;
    }
    /* MATCH_VOTE_STATE (181): the match cards' votes as "mv" [vo, mts] (mapMatchVoteState) */
    /* the vote list (mts) and END are held until START: the client's init picks its next map from a non-empty vote list,
     * and a list that arrives before its init runs breaks the pick (undefined map, "reading game") */
    if (s->init_sent && !s->started && (type == NET_PACKET_MATCH_VOTE_STATE || type == NET_PACKET_END || type == NET_PACKET_MODE_END)) {
        hold_push(s, type, p, n);
        return;
    }
    if (s->init_sent && type == NET_PACKET_END_MEDALS) {
        /* right before the player's END (game_send_end_medals): kept for that END, which may be held */
        if (!v10_parse_end_medals(p, n, &s->end_medals)) { stop_at(s, "END_MEDALS", "malformed"); return; }
        s->has_end_medals = 1;
        return;
    }
    if (s->init_sent && type == NET_PACKET_END) {
        if (n != 330) { stop_at(s, "END", "malformed"); return; }
        s->pending_end = malloc(n);
        if (!s->pending_end) { close_session(s, 1011, "out of memory", 0); return; }
        memcpy(s->pending_end, p, n);
        s->pending_end_n = n;
        return;
    }
    /* MODE_END (51) after the round's END (NetModeEndPacket): the end table (endData.ed), the team scores (endData.tms) and
     * the winner team go into that END */
    if (s->init_sent && type == NET_PACKET_MODE_END) {
        const int mode_id = v10_mode_end_id(p, n);
        if (mode_id < 0) {
            if (s->pending_end) flush_pending_end(s);
            stop_at(s, "MODE_END", "malformed or a mode the table does not have");
            return;
        }
        if (!s->pending_end) { clear_end_extras(s); return; } /* no END before it: nothing to end */
        const ModeColumns *cols = mode_columns(mode_id);
        const V10EndExtras extras = {
            .stats = s->has_end_stats ? &s->end_stats : NULL,
            .zombies = s->has_zombie_stats ? &s->zombie_stats : NULL,
            .skins = s->end_skins,
            .skin_n = s->end_skin_n,
            .rows = s->end_rows,
            .row_n = s->end_row_n,
        };
        V10Out e;
        v10_out_init(&e);
        const KrunkerValue ed = v10_end_table(&e, s->pending_end, s->pending_end_n, p, n, s->names, s->names_n, &extras);
        /* getTeamScores(true): exact from END_STATS; an older server sends only MODE_END's teams 1 and 2 */
        const KrunkerValue tms = !cols->teams ? KRUNKER_V_NIL
                                 : s->has_end_stats ? v10_end_team_scores_ext(&e, &s->end_stats, 1)
                                                    : v10_end_team_scores(&e, p, n, 1, NULL, NULL);
        const int32_t winner = cols->teams ? (int32_t)(p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24) : -1;
        if (!e.stop) v10_map_end_team(&e, s->pending_end, s->pending_end_n, s->has_end_medals ? &s->end_medals : NULL, &ed, &tms, winner);
        s->has_end_medals = 0;
        clear_end_extras(s);
        free(s->pending_end);
        s->pending_end = NULL;
        s->pending_end_n = 0;
        finish_out(s, &e, "END");
        return;
    }
    if (s->init_sent && type == NET_PACKET_MATCH_VOTE_STATE) {
        v10_out_init(&o);
        v10_map_match_vote(&o, p, n, s->socket_id);
        finish_out(s, &o, "MATCH_VOTE_STATE");
        return;
    }
    /* NET 9: a v3 chat line (game, server and trigger lines; the player lines of a v7 peer take CHAT_V7) */
    if (s->init_sent && type == NET_PACKET_CHAT) {
        v10_out_init(&o);
        v10_map_chat(&o, p, n);
        finish_out(s, &o, "CHAT");
        return;
    }
    if (s->init_sent && type == NET_PACKET_CHAT_V7) {
        v10_out_init(&o);
        v10_map_chat_v7(&o, p, n);
        finish_out(s, &o, "CHAT_V7");
        return;
    }
    if (s->init_sent && type == NET_PACKET_DOM_UPDATE) {
        v10_out_init(&o);
        v10_map_dom_update(&o, p, n);
        finish_out(s, &o, "DOM_UPDATE");
        return;
    }
    if (s->init_sent && type == NET_PACKET_AI_SYNC_V7) {
        V10BotChunk chunk;
        if (!v10_parse_bot_sync_chunk(p, n, &chunk)) { stop_at(s, "AI_SYNC_V7", "malformed"); return; }
        /* a sync starts with first; the previous one is complete by then. It is sent when a chunk comes short
         * (under 16 bots) or when the next sync starts: a full last chunk does not say it is the last. */
        if (chunk.first) flush_bot_sync(s);
        if (!s->ai_active) {
            if (!chunk.first) { stop_at(s, "AI_SYNC_V7", "a continuation without its first chunk"); return; }
            s->ai_active = 1;
            s->ai_n = 0;
        }
        if (ai_push(s, &chunk)) { close_session(s, 1011, "out of memory", 0); return; }
        if (chunk.count < 16) flush_bot_sync(s);
        return;
    }
    /* a bot's add (aai, the client's AI.cSpawn) waits for our START, as another player's add does: the bot is built in the
     * game's scene, which is not up before START (the page threw "reading 'add'" for each bot sent right after the INIT or
     * before the enter). flush_held sends it after our start, in order. The bot sync (ai) is not held: it only hides the
     * bots and moves those it finds by sid. */
    if (s->init_sent && !s->started && type == NET_PACKET_AI_ADD_V7) {
        hold_push(s, type, p, n);
        return;
    }
    if (s->init_sent && type == NET_PACKET_AI_ADD_V7) {
        v10_out_init(&o);
        v10_map_bot_add(&o, p, n);
        finish_out(s, &o, "AI_ADD_V7");
        return;
    }
    if (s->init_sent && type == NET_PACKET_MODE_SYNC_V7) {
        v10_out_init(&o);
        v10_map_mode_sync(&o, p, n, s->objective_weapon);
        finish_out(s, &o, "MODE_SYNC_V7");
        return;
    }
    if (s->init_sent && (type == NET_PACKET_AI_ADD || type == NET_PACKET_AI_SYNC)) return;
    /* SKINS come right before the SPAWN they belong to: kept for it, nothing sent */
    if (s->init_sent && type == NET_PACKET_SKINS) {
        V10Skins skins;
        memset(&skins, 0, sizeof skins);
        if (!v10_parse_skins(p, n, &skins)) { stop_at(s, "SKINS", "malformed"); return; }
        set_skins(s, &skins);
        return;
    }
    /* the worn copies' data the server sends after a SKINS and before the SPAWN (net.c net_send_skins / net_send_spawn,
     * and again after a mid-match inventory refresh): kept with that uid's SKINS for its next add record, which carries
     * them in each slot's {i, m} (v10_player_add_record) */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 &&
        (rd_u16(p, 0) == NET_EXT_KN_SKIN_COPIES || rd_u16(p, 0) == NET_EXT_KN_SKIN_META || rd_u16(p, 0) == NET_EXT_KN_SKIN_STYLES)) {
        const uint16_t sub = rd_u16(p, 0);
        V10Skins got;
        memset(&got, 0, sizeof got);
        int32_t uid = 0;
        const int ok = sub == NET_EXT_KN_SKIN_COPIES ? v10_parse_skin_copies(p + 2, n - 2, &uid, &got)
                     : sub == NET_EXT_KN_SKIN_META   ? v10_parse_skin_meta(p + 2, n - 2, &uid, &got)
                                                     : v10_parse_skin_styles(p + 2, n - 2, &uid, &got);
        if (!ok) { stop_at(s, native_name(type, p, n), "malformed"); return; }
        if (skins_index(s, uid) < 0) { /* no SKINS for the uid yet: its weapon slots wear none */
            V10Skins none;
            memset(&none, 0, sizeof none);
            none.uid = uid;
            none.primary = none.secondary = none.melee = -1;
            set_skins(s, &none);
        }
        const int at = skins_index(s, uid);
        if (at < 0) { close_session(s, 1011, "out of memory", 0); return; }
        V10Skins *e = &s->skins[at].skins;
        if (sub == NET_EXT_KN_SKIN_COPIES) {
            e->has_copies = got.has_copies;
            memcpy(e->base, got.base, sizeof e->base);
            memcpy(e->seed, got.seed, sizeof e->seed);
            memcpy(e->copy_wear, got.copy_wear, sizeof e->copy_wear);
        } else if (sub == NET_EXT_KN_SKIN_META) {
            e->meta_count = got.meta_count;
            memcpy(e->meta, got.meta, sizeof e->meta);
        } else {
            e->style_count = got.style_count;
            memcpy(e->style_skin, got.style_skin, sizeof e->style_skin);
            memcpy(e->style, got.style, sizeof e->style);
            memcpy(e->style_wear, got.style_wear, sizeof e->style_wear);
        }
        return;
    }
    /* SPAWN: a living player's add record (ADD_PLAYERS "0", one player) and, for our own spawn, the start */
    if (s->init_sent && type == NET_PACKET_SPAWN) {
        V10Spawn spawn;
        if (!v10_parse_spawn(p, n, &spawn)) {
            fprintf(stderr, "[v10-bridge] drop: malformed SPAWN len=%zu\n", n);
            return;
        }
        if (spawn.is_you) remember_own_spawn(s, p, n, spawn.active);
        trace_on_spawn(s, &spawn);
        /* another player's add waits for our START: the client's init (it fetches the map) runs after INIT, and a player in its
         * list before that breaks the init (the join's TypeErrors). flush_held sends it after our start, in order. */
        if (!s->started && spawn.active && !spawn.is_you) { hold_push(s, type, p, n); return; }
        shooter_set(s, spawn.uid, spawn.position[0], spawn.position[1], spawn.position[2], 11.0); /* standing: player_height */
        remember_name(s, spawn.uid, spawn.name);
        if (!spawn.active && !spawn.is_you) return; /* a player who is dead now: the v10 add is for players in play */
        const int at = skins_index(s, spawn.uid);
        v10_out_init(&o);
        /* the add is for players in play: our own dead SPAWN adds nobody (the other dead players return above). Before the
         * client's init runs (it fetches the map first) a player in the list breaks that init: startingLoadout of the mode not set
         * yet, then players.clear -> disposeMesh on a scene that is not there. Our player is added by its active SPAWN. */
        /* For our own active spawn, send "start" before "0": qwe (game.deob.js:264582) calls
         * n0.toggleGameUI(true) which unconditionally sets reloadMsg.style.display = "block" (:185131).
         * Sending ADD_PLAYERS ("0") right after calls player.reset() -> updatePlayerAmmo(), hiding
         * reloadMsg when the magazine is full. */
        if (spawn.active && spawn.is_you) {
            s->self_ammo_count = 0;
            KrunkerValue start[8];
            v10_start_game(&o, &spawn, s->game_timer, s->chall_mode, start);
            v10_push(&o, V10_IN_START_GAME, start, 8);
            s->started = 1;
        }
        if (spawn.active) {
            const KrunkerValue rec = v10_player_add_record(&o, &spawn, at >= 0 ? &s->skins[at].skins : NULL, at >= 0, s->socket_id);
            const KrunkerValue add_args[2] = {rec, KRUNKER_V_NUM(1)};
            v10_push(&o, V10_IN_ADD_PLAYERS, add_args, 2);
        }
        if (!spawn.active) {
            /* our own spawn while we wait to join: v10's death for us starts the death UI and the respawn countdown */
            v10_map_death_countdown(&o, spawn.uid);
            v10_map_enter_game(&o); /* frs [true]: enterGame(true) on the client, which sends "en" */
        }
        finish_out(s, &o, "SPAWN");
        if (s->started) flush_held(s);
        return;
    }
    if (s->init_sent && type == NET_PACKET_TIMER) {
        V10Timer timer;
        if (!v10_parse_timer(p, n, &timer)) { stop_at(s, "TIMER", "malformed"); return; }
        s->game_timer = timer.seconds;
        const int32_t sec = timer.seconds > 0 ? timer.seconds : 0;
        char buf[32];
        const int blen = snprintf(buf, sizeof buf, "%02d:%02d", sec / 60, sec % 60);
        v10_out_init(&o);
        const KrunkerValue args[3] = {
            v10_text(&o, (const uint8_t *)buf, blen > 0 ? (size_t)blen : 0),
            KRUNKER_V_NUM(timer.end ? 1 : 0),
            KRUNKER_V_NUM((double)sec * 1000.0),
        };
        v10_push(&o, V10_IN_UPDATE_TIMER, args, 3);
        finish_out(s, &o, "TIMER");
        return;
    }
    if (s->init_sent && type == NET_PACKET_PLAYER_SOUND) {
        V10PlayerSound sound;
        if (!v10_parse_player_sound(p, n, &sound)) { stop_at(s, "PLAYER_SOUND", "malformed"); return; }
        /* asnd: addPlayerSound(sid, name, {loop, vol, rate}); rsnd: removePlayerSound(sid, name, force) */
        v10_out_init(&o);
        if (!sound.add) {
            const KrunkerValue args[3] = {KRUNKER_V_NUM(sound.uid), KRUNKER_V_STR(sound.name), KRUNKER_V_BOOL(sound.force)};
            v10_push(&o, V10_IN_REMOVE_PLAYER_SOUND, args, 3);
        } else {
            static const char *const keys[3] = {"loop", "vol", "rate"};
            const KrunkerValue opts[3] = {KRUNKER_V_BOOL(sound.loop), KRUNKER_V_NUM(sound.volume), KRUNKER_V_NUM(sound.rate)};
            const KrunkerValue obj = v10_obj(&o, keys, opts, 3);
            const KrunkerValue args[3] = {KRUNKER_V_NUM(sound.uid), KRUNKER_V_STR(sound.name), obj};
            v10_push(&o, V10_IN_ADD_PLAYER_SOUND, args, 3);
        }
        finish_out(s, &o, "PLAYER_SOUND");
        return;
    }
    /* SOUND: game.playSound's "s" at a player or a position, "so" for a 2D sound; STOP_SOUND: the trigger's "sso". The
     * sound goes by its config.networkSounds id when the list has the name (see v10_map_sound) */
    if (s->init_sent && (type == NET_PACKET_SOUND || type == NET_PACKET_STOP_SOUND)) {
        const char *name = type == NET_PACKET_SOUND ? "SOUND" : "STOP_SOUND";
        v10_out_init(&o);
        if (type == NET_PACKET_SOUND) v10_map_sound(&o, p, n);
        else v10_map_stop_sound(&o, p, n);
        finish_out(s, &o, name);
        return;
    }
    /* LEAVE: another player disconnected: the v10 "2" (see v10_map_leave); its position is no longer a shot's origin */
    if (s->init_sent && type == NET_PACKET_LEAVE) {
        v10_out_init(&o);
        v10_map_leave(&o, p, n);
        if (!o.stop && n == 4) {
            shooter_remove(s, rd_i32(p, 0));
            trace_entity_deactivate(s, rd_i32(p, 0), 0);
        }
        finish_out(s, &o, "LEAVE");
        return;
    }
    /* HEALTH (12): a player's health update, v10 "h" [health, sid|null, srcX, srcZ, noHitMarker, resetMax] */
    if (s->init_sent && type == NET_PACKET_HEALTH) {
        trace_on_health(s, p, n);
        v10_out_init(&o);
        v10_map_health(&o, p, n, s->client_id);
        finish_out(s, &o, "HEALTH");
        return;
    }
    /* KILL (10): a kill event, v10 "3" [victimSid, victimDeaths, killerSid, [], killInfo, hideFeed] */
    if (s->init_sent && type == NET_PACKET_KILL) {
        trace_on_kill(s, p, n);
        v10_out_init(&o);
        v10_map_kill(&o, p, n);
        finish_out(s, &o, "KILL");
        return;
    }
    /* PROJECTILE (22): a projectile launch, v10 "pr" [x, y, z, yaw, pitch, index, sid, isStored, customProj, owner] */
    if (s->init_sent && type == NET_PACKET_PROJECTILE) {
        v10_out_init(&o);
        v10_map_projectile(&o, p, n);
        finish_out(s, &o, "PROJECTILE");
        return;
    }
    /* PROJECTILE_END (23): a projectile end, v10 "pre" [sid|ownShotCnt, isOwn, x, y, z, impact] */
    if (s->init_sent && type == NET_PACKET_PROJECTILE_END) {
        v10_out_init(&o);
        v10_map_projectile_end(&o, p, n);
        finish_out(s, &o, "PROJECTILE_END");
        return;
    }
    /* Full native S->C packet sweep dispatch */
    if (s->init_sent && type == NET_PACKET_SCRIPT_MSG) {
        if (n < sizeof(KsNetChunkHeader)) { stop_at(s, "SCRIPT_MSG", "malformed"); return; }
        KsNetChunkHeader hdr;
        memcpy(&hdr, p, sizeof hdr);
        if (hdr.chunk_count == 0 || hdr.chunk >= hdr.chunk_count) return;
        const uint8_t *data = p + sizeof hdr;
        const size_t dlen = n - sizeof hdr;
        if (hdr.chunk == 0 || hdr.msg_seq != s->ks_seq || hdr.chunk != s->ks_next || hdr.chunk_count != s->ks_count) {
            if (hdr.chunk != 0) return;
            s->ks_seq = hdr.msg_seq;
            s->ks_count = hdr.chunk_count;
            s->ks_next = 0;
            s->ks_len = 0;
        }
        if (s->ks_len + dlen > KS_NET_MAX_BODY) { s->ks_len = 0; s->ks_count = 0; return; }
        if (s->ks_len + dlen > s->ks_cap) {
            const size_t ncap = (s->ks_len + dlen) < 1024 ? 1024 : (s->ks_len + dlen) * 2;
            uint8_t *nb = realloc(s->ks_buf, ncap);
            if (!nb) { close_session(s, 1011, "out of memory", 0); return; }
            s->ks_buf = nb;
            s->ks_cap = ncap;
        }
        if (dlen) memcpy(s->ks_buf + s->ks_len, data, dlen);
        s->ks_len += dlen;
        s->ks_next++;
        if (s->ks_next < s->ks_count) return;
        v10_out_init(&o);
        v10_map_script_msg_body(&o, s->ks_buf, s->ks_len);
        s->ks_len = 0;
        s->ks_next = 0;
        s->ks_count = 0;
        finish_out(s, &o, "SCRIPT_MSG");
        return;
    }
    if (s->init_sent) {
        switch (type) {
        case NET_PACKET_HIT:
            trace_on_hit(s, p, n);
            v10_out_init(&o); v10_map_hit(&o, p, n); finish_out(s, &o, "HIT"); return;
        case NET_PACKET_SCORE:
            v10_out_init(&o); v10_map_score(&o, p, n); finish_out(s, &o, "SCORE"); return;
        case NET_PACKET_EXPLOSION:
            v10_out_init(&o); v10_map_explosion(&o, p, n); finish_out(s, &o, "EXPLOSION"); return;
        case NET_PACKET_ERROR:
            v10_out_init(&o); v10_map_error(&o, p, n); finish_out(s, &o, "ERROR"); return;
        case NET_PACKET_GAME_MESSAGE:
            v10_out_init(&o); v10_map_game_message(&o, p, n); finish_out(s, &o, "GAME_MESSAGE"); return;
        case NET_PACKET_TEAM:
            v10_out_init(&o); v10_map_team(&o, p, n); finish_out(s, &o, "TEAM"); return;
        case NET_PACKET_TEAM_SCORE:
            v10_out_init(&o); v10_map_team_score(&o, p, n); finish_out(s, &o, "TEAM_SCORE"); return;
        case NET_PACKET_OBJECTIVE:
            v10_out_init(&o); v10_map_objective(&o, p, n); finish_out(s, &o, "OBJECTIVE"); return;
        case NET_PACKET_LIVES:
            v10_out_init(&o); v10_map_lives(&o, p, n); finish_out(s, &o, "LIVES"); return;
        case NET_PACKET_ACTION:
            v10_out_init(&o); v10_map_action(&o, p, n); finish_out(s, &o, "ACTION"); return;
        case NET_PACKET_LOCK:
            v10_out_init(&o); v10_map_lock(&o, p, n); finish_out(s, &o, "LOCK"); return;
        case NET_PACKET_MEDAL:
            v10_out_init(&o); v10_map_medal(&o, p, n); finish_out(s, &o, "MEDAL"); return;
        case NET_PACKET_REFILL:
            v10_out_init(&o); v10_push(&o, V10_IN_REFILL_KNIFE, NULL, 0); finish_out(s, &o, "REFILL"); return;
        case NET_PACKET_KILL_MEDALS:
            v10_out_init(&o); v10_map_kill_medals(&o, p, n); finish_out(s, &o, "KILL_MEDALS"); return;
        case NET_PACKET_ASSIST:
            v10_out_init(&o); v10_push(&o, V10_IN_ASSIST, NULL, 0); finish_out(s, &o, "ASSIST"); return;
        case NET_PACKET_KILL_STREAK:
            v10_out_init(&o); v10_map_kill_streak(&o, p, n); finish_out(s, &o, "KILL_STREAK"); return;
        case NET_PACKET_CHECKPOINT:
            v10_out_init(&o); v10_map_checkpoint(&o, p, n); finish_out(s, &o, "CHECKPOINT"); return;
        case NET_PACKET_JUMP_SCARE:
            v10_out_init(&o); v10_map_jump_scare(&o, p, n); finish_out(s, &o, "JUMP_SCARE"); return;
        case NET_PACKET_POPUP:
            v10_out_init(&o); v10_map_popup(&o, p, n); finish_out(s, &o, "POPUP"); return;
        case NET_PACKET_GUI_TOGGLE:
            v10_out_init(&o); v10_map_gui_toggle(&o, p, n); finish_out(s, &o, "GUI_TOGGLE"); return;
        case NET_PACKET_AMBIENT_CHANGE:
            v10_out_init(&o); v10_map_ambient_change(&o, p, n); finish_out(s, &o, "AMBIENT_CHANGE"); return;
        case NET_PACKET_CONFIRM_INTERACT:
            v10_out_init(&o); v10_map_confirm_interact(&o, p, n); finish_out(s, &o, "CONFIRM_INTERACT"); return;
        case NET_PACKET_CHANGE_POSITION:
            v10_out_init(&o); v10_map_change_position(&o, p, n); finish_out(s, &o, "CHANGE_POSITION"); return;
        case NET_PACKET_ZONE:
            v10_out_init(&o); v10_map_zone(&o, p, n); finish_out(s, &o, "ZONE"); return;
        case NET_PACKET_OBJECT_ANIM:
            v10_out_init(&o); v10_map_object_anim(&o, p, n); finish_out(s, &o, "OBJECT_ANIM"); return;
        case NET_PACKET_OBJECTIVE_V7:
            v10_out_init(&o); v10_map_objective_v7(&o, p, n); finish_out(s, &o, "OBJECTIVE_V7"); return;
        case NET_PACKET_OBJECTIVE_OCCUPANCY:
            v10_out_init(&o); v10_map_objective_occupancy(&o, p, n); finish_out(s, &o, "OBJECTIVE_OCCUPANCY"); return;
        case NET_PACKET_DOM_CAPTURE:
            v10_out_init(&o); v10_map_dom_capture(&o, p, n); finish_out(s, &o, "DOM_CAPTURE"); return;
        case NET_PACKET_ROUNDS:
            v10_out_init(&o); v10_map_rounds(&o, p, n); finish_out(s, &o, "ROUNDS"); return;
        case NET_PACKET_LOCKOUT:
            v10_out_init(&o); v10_map_lockout(&o, p, n); finish_out(s, &o, "LOCKOUT"); return;
        case NET_PACKET_TEXT_POPUP:
            v10_out_init(&o); v10_map_text_popup(&o, p, n); finish_out(s, &o, "TEXT_POPUP"); return;
        case NET_PACKET_POWERUP:
            v10_out_init(&o); v10_map_powerup(&o, p, n); finish_out(s, &o, "POWERUP"); return;
        case NET_PACKET_ZOMBIE_WAVE:
            v10_out_init(&o); v10_map_zombie_wave(&o, p, n); finish_out(s, &o, "ZOMBIE_WAVE"); return;
        case NET_PACKET_SHARING:
            v10_out_init(&o); v10_map_sharing(&o, p, n); finish_out(s, &o, "SHARING"); return;
        case NET_PACKET_AI_REMOVE:
            trace_on_ai_remove(s, p, n);
            v10_out_init(&o); v10_map_ai_remove(&o, p, n); finish_out(s, &o, "AI_REMOVE"); return;
        case NET_PACKET_AI_ANIM:
            v10_out_init(&o); v10_map_ai_anim(&o, p, n); finish_out(s, &o, "AI_ANIM"); return;
        case NET_PACKET_EFFECT:
            v10_out_init(&o); v10_map_effect(&o, p, n); finish_out(s, &o, "EFFECT"); return;
        case NET_PACKET_STREAK:
            v10_out_init(&o); v10_map_streak(&o, p, n); finish_out(s, &o, "STREAK"); return;
        case NET_PACKET_NUKE:
            v10_out_init(&o); v10_map_nuke(&o, p, n); finish_out(s, &o, "NUKE"); return;
        case NET_PACKET_JUGGERNAUT:
            v10_out_init(&o); v10_map_juggernaut(&o, p, n); finish_out(s, &o, "JUGGERNAUT"); return;
        case NET_PACKET_AIRDROP_REMOVE:
            v10_out_init(&o); v10_map_airdrop_remove(&o, p, n); finish_out(s, &o, "AIRDROP_REMOVE"); return;
        case NET_PACKET_AIRDROP_CLAIM:
            v10_out_init(&o); v10_map_airdrop_claim(&o, p, n); finish_out(s, &o, "AIRDROP_CLAIM"); return;
        case NET_PACKET_WEAPON_STREAK:
            v10_out_init(&o); v10_map_weapon_streak(&o, p, n); finish_out(s, &o, "WEAPON_STREAK"); return;
        case NET_PACKET_SCRIPT_LOG:
            v10_out_init(&o); v10_map_script_log(&o, p, n); finish_out(s, &o, "SCRIPT_LOG"); return;
        case NET_PACKET_SCRIPT_CHAT:
            v10_out_init(&o); v10_map_script_chat(&o, p, n); finish_out(s, &o, "SCRIPT_CHAT"); return;
        case NET_PACKET_SPRAY_V7:
            v10_out_init(&o); v10_map_spray_v7(&o, p, n); finish_out(s, &o, "SPRAY_V7"); return;
        case NET_PACKET_LOADOUT: {
            if (n == sizeof(NetLoadoutPacket)) {
                NetLoadoutPacket lp;
                memcpy(&lp, p, sizeof lp);
                if (lp.uid == s->client_id && lp.count >= 0 && lp.count <= NET_LOADOUT_MAX) {
                    s->self_ammo_count = lp.count;
                    for (int32_t i = 0; i < lp.count; i++) s->self_ammo[i] = lp.ammo[i];
                }
            }
            v10_out_init(&o);
            v10_map_loadout(&o, p, n, s->client_id);
            finish_out(s, &o, "LOADOUT");
            return;
        }
        case NET_PACKET_RESERVE_AMMO:
            v10_out_init(&o);
            v10_map_reserve_ammo(&o, p, n, s->self_ammo, s->self_ammo_count);
            finish_out(s, &o, "RESERVE_AMMO");
            return;
        /* Consumed S->C packets (KrunkNative-only metadata or legacy v3 forms with no separate v10 message) */
        case NET_PACKET_SPECTATE:
        case NET_PACKET_VOICE:
        case NET_PACKET_STATE_DELTA:
        case NET_PACKET_FLAG:
        case NET_PACKET_SPAWNABLE:
        case NET_PACKET_SPRAY:
        case NET_PACKET_SOCIAL_REPLY:
        case NET_PACKET_REDIRECT:
        case NET_PACKET_TELEPORT_ACK:
        case NET_PACKET_NOTIFY:
        case NET_PACKET_POSITION:
        case NET_PACKET_BUILD:
        case NET_PACKET_LOG_TIME:
        case NET_PACKET_MODE_COUNTER:
        case NET_PACKET_SPAWNABLE_V7:
        case NET_PACKET_ZOMBIE_MACHINE:
        case NET_PACKET_MYSTERY_BOX_SWITCH:
        case NET_PACKET_AI_SHOT:
        case NET_PACKET_AIRDROP:
        case NET_PACKET_COMP_LOBBY:
        case NET_PACKET_PERKS:
        case NET_PACKET_UPGRADES:
        case NET_PACKET_GRAPPLE:
        case NET_PACKET_SCRIPT_SYNC:
        case NET_PACKET_DEATH_INFO:
        case NET_PACKET_SKIN_FOUND:
        case NET_PACKET_VOICE_V7:
        case NET_PACKET_SPAWN_RESULT:
        case NET_PACKET_LOADOUT_EXTRA:
        case NET_PACKET_SPAWNED_OBJ:
        case NET_PACKET_BILLBOARD:
        case NET_PACKET_BILLBOARD_IMAGE:
            return;
        default:
            break;
        }
    }
    /* SHOT: one hitscan ray of another player's shot, the tracer "9" (see v10_map_shot) */
    if (s->init_sent && type == NET_PACKET_SHOT) {
        const V10Shooter *shooter = n == 31 ? shooter_find(s, rd_i32(p, 0)) : NULL;
        v10_out_init(&o);
        v10_map_shot(&o, p, n, shooter);
        finish_out(s, &o, "SHOT");
        return;
    }
    /* RECON: the owner's movement state, the v10 "l" (one argument: see v10_map_recon), with the movement scheme's
     * sendVals and the controlled entity that came right before it */
    if (s->init_sent && type == NET_PACKET_RECON) {
        trace_on_recon(s, p, n);
        v10_out_init(&o);
        const int vals = s->has_move_vals && n >= 4 && s->move_vals.ack_seq == rd_i32(p, 0);
        v10_map_recon_ping(&o, p, n, vals ? &s->move_vals : NULL, s->controlled, s->last_ping_ms);
        s->has_move_vals = 0;
        cJSON_Delete(s->controlled);
        s->controlled = NULL;
        if (o.stop || o.oom) {
            fprintf(stderr, "[v10-bridge] drop: malformed RECON len=%zu (%s)\n", n, o.stop ? o.stop : "out of memory");
            v10_out_free(&o);
            return;
        }
        send_out(s, &o);
        v10_out_free(&o);
        return;
    }
    /* v10.0.3 entities and live objects: their messages build bodies in the game's scene, which is not up before START
     * (as a bot's add): held until then, in order */
    if (s->init_sent && type == NET_PACKET_EXT && n >= 2 && v10_entity_subtype(rd_u16(p, 0))) {
        if (!s->started) {
            hold_push(s, type, p, n);
            return;
        }
        const uint16_t sub = rd_u16(p, 0);
        cJSON *rec = ent_record(s, sub, p + 2, n - 2);
        if (!rec) return; /* a slice of a longer record */
        v10_out_init(&o);
        v10_map_entity_record(&o, sub, rec);
        cJSON_Delete(rec);
        finish_out(s, &o, native_name(type, p, n));
        return;
    }
    /* PICKUP: one pickup's state, the pickup half of v10's "inat" (see v10_map_pickup) */
    if (s->init_sent && type == NET_PACKET_PICKUP) {
        v10_out_init(&o);
        v10_map_pickup(&o, p, n);
        finish_out(s, &o, "PICKUP");
        return;
    }
    /* CHEAT: one chat command's flag, on or off: the v10 handler for that label takes the value (v10.js 220244-220264) */
    if (s->init_sent && type == NET_PACKET_CHEAT) {
        uint8_t flag = 0;
        int on = 0;
        if (!v10_parse_cheat(p, n, &flag, &on)) { stop_at(s, "CHEAT", "malformed"); return; }
        const char *label = v10_cheat_label(flag);
        if (!label) {
            char why[48];
            snprintf(why, sizeof why, "flag %d has no v10 label", (int)flag);
            stop_at(s, "CHEAT", why);
            return;
        }
        v10_out_init(&o);
        const KrunkerValue arg = KRUNKER_V_BOOL(on);
        v10_push(&o, label, &arg, 1);
        finish_out(s, &o, "CHEAT");
        return;
    }
    /* after the init, the server repeats the config for a peer whose HELLO came after its INIT: the same text is no change */
    if (s->init_sent && type == NET_PACKET_GAME_CONFIG) {
        uint32_t total = 0, offset = 0;
        const uint8_t *data = NULL;
        size_t dlen = 0;
        if (!v10_parse_game_config_chunk(p, n, &total, &offset, &data, &dlen) || total == 0) { stop_at(s, "GAME_CONFIG", "malformed"); return; }
        if (offset == 0) {
            v10_chunks_free(&s->config_assembly);
            if (v10_chunks_init(&s->config_assembly, total)) { stop_at(s, "GAME_CONFIG", "malformed"); return; }
            s->have_config_assembly = 1;
        }
        if (!s->have_config_assembly || !v10_chunks_add(&s->config_assembly, offset, data, dlen)) { stop_at(s, "GAME_CONFIG", "out of order"); return; }
        if (!v10_chunks_complete(&s->config_assembly)) return;
        const int same = s->have_config_text && s->config_assembly.total == s->config_len && !memcmp(s->config_assembly.buf, s->config_text, s->config_len);
        v10_chunks_free(&s->config_assembly);
        s->have_config_assembly = 0;
        if (same) return;
        { stop_at(s, "GAME_CONFIG", "the config changed after the init: v10 has no message for it"); return; }
    }
    if (s->init_sent && type == NET_PACKET_NETWORK_DATA) {
        V10Network net;
        if (!v10_parse_network_data(p, n, &net)) { stop_at(s, "NETWORK_DATA", "malformed"); return; }
        if (net.snf == s->network.snf && net.tf == s->network.tf && net.sf == s->network.sf) return;
        { stop_at(s, "NETWORK_DATA", "the networking changed after the init: v10 has no message for it"); return; }
    }
    if (s->init_sent) {
        stop_at(s, native_name(type, p, n), "after the init");
        return;
    }

    switch (type) {
    case NET_PACKET_MAP_INFO: {
        V10MapInfo info;
        if (!v10_parse_map_info(p, n, &info) || info.size == 0) { stop_at(s, "MAP_INFO", "malformed or empty map"); return; }
        if (info.size > V10_MAX_MAP_BYTES) { stop_at(s, "MAP_INFO", "malformed or empty map"); return; }
        s->map_info = info;
        s->have_map_info = 1;
        s->have_map_text = 0;
        v10_chunks_free(&s->map_assembly);
        if (v10_chunks_init(&s->map_assembly, info.size)) { stop_at(s, "MAP_INFO", "malformed or empty map"); return; }
        s->have_map_assembly = 1;
        /* the bridge never has the map: it asks by hash, as the native client does */
        uint8_t req[4];
        v10_encode_map_request(info.hash, req);
        write_native(s, NET_PACKET_MAP_REQUEST, req, sizeof req);
        return;
    }
    case NET_PACKET_MAP_DATA: {
        uint32_t hash = 0, offset = 0;
        const uint8_t *data = NULL;
        size_t dlen = 0;
        if (!v10_parse_map_data(p, n, &hash, &offset, &data, &dlen) || !s->have_map_info || !s->have_map_assembly ||
            hash != s->map_info.hash)
            { stop_at(s, "MAP_DATA", "not the map asked for"); return; }
        if (!v10_chunks_add(&s->map_assembly, offset, data, dlen)) { stop_at(s, "MAP_DATA", "out of order"); return; }
        if (!v10_chunks_complete(&s->map_assembly)) return;
        uint8_t *text = s->map_assembly.buf;
        const size_t len = s->map_assembly.total;
        s->map_assembly.buf = NULL;
        s->map_assembly.total = s->map_assembly.end = 0;
        s->have_map_assembly = 0;
        cJSON *probe = v10_config_parse(text, len);
        if (!probe) {
            free(text);
            { stop_at(s, "MAP_DATA", "the map is not JSON"); return; }
        }
        cJSON_Delete(probe);
        free(s->map_text);
        s->map_text = text;
        s->map_len = len;
        s->have_map_text = 1;
        try_emit_init(s);
        return;
    }
    case NET_PACKET_GAME_CONFIG: {
        uint32_t total = 0, offset = 0;
        const uint8_t *data = NULL;
        size_t dlen = 0;
        if (!v10_parse_game_config_chunk(p, n, &total, &offset, &data, &dlen) || total == 0) { stop_at(s, "GAME_CONFIG", "malformed"); return; }
        if (offset == 0) {
            v10_chunks_free(&s->config_assembly);
            if (v10_chunks_init(&s->config_assembly, total)) { stop_at(s, "GAME_CONFIG", "malformed"); return; }
            s->have_config_assembly = 1;
        }
        if (!s->have_config_assembly || !v10_chunks_add(&s->config_assembly, offset, data, dlen)) { stop_at(s, "GAME_CONFIG", "out of order"); return; }
        if (!v10_chunks_complete(&s->config_assembly)) return;
        uint8_t *text = s->config_assembly.buf;
        const size_t len = s->config_assembly.total;
        s->config_assembly.buf = NULL;
        s->config_assembly.total = s->config_assembly.end = 0;
        s->have_config_assembly = 0;
        cJSON *root = v10_config_parse(text, len);
        if (!root) {
            free(text);
            { stop_at(s, "GAME_CONFIG", "the config is not JSON"); return; }
        }
        cJSON_Delete(s->config_root);
        s->config_root = root;
        free(s->config_text);
        s->config_text = text;
        s->config_len = len;
        s->have_config_text = 1;
        try_emit_init(s);
        return;
    }
    case NET_PACKET_NETWORK_DATA: {
        V10Network net;
        if (!v10_parse_network_data(p, n, &net)) { stop_at(s, "NETWORK_DATA", "malformed"); return; }
        s->network = net;
        s->network_received = 1;
        try_emit_init(s);
        return;
    }
    case NET_PACKET_INIT: {
        V10Init init;
        if (!v10_parse_init(p, n, &init)) { stop_at(s, "INIT", "malformed"); return; }
        if (!s->have_map_info) { stop_at(s, "INIT", "no MAP_INFO before it"); return; }
        if (!s->have_map_text && !s->have_map_assembly) { stop_at(s, "INIT", "the map was not requested"); return; }
        s->pending_init = init;
        s->have_pending_init = 1;
        try_emit_init(s);
        return;
    }
    case NET_PACKET_AUTH_CHALLENGE: {
        /* online_mode 1 server_bin sends AUTH_CHALLENGE right after HELLO: reply with guest JOIN ("hj0") so it admits immediately */
        NetJoinPacket join;
        memset(&join, 0, sizeof join);
        snprintf(join.client_key, sizeof join.client_key, "%s", AUTH_JOIN_GUEST_KEY);
        write_native(s, NET_PACKET_JOIN, (const uint8_t *)&join, sizeof join);
        return;
    }
    default:
        if (type == NET_PACKET_BILLBOARD || type == NET_PACKET_BILLBOARD_IMAGE) return; /* not translated, sent before the init */
        stop_at(s, native_name(type, p, n), "before the init");
    }
}

/* ---- WebSocket callbacks */

static void on_ws_open(kn_ws *ws, void *ud) {
    V10Session *s = ud;
    hold(s);
    s->ws = ws;
    int ok = 0;
    make_socket_id(s->socket_id, &ok);
    s->started_ms = (int64_t)kn_now_ms();
    peer_address(ws, s->forwarded_addr);
    if (!ok) {
        close_session(s, 1011, "no random source", 0);
        release(s);
        return;
    }
    /* what the v10 client needs before it answers: the socket id, the load request and the instance id */
    send_ws(s, V10_IN_IO_INIT, (KrunkerValue[]){KRUNKER_V_STR(s->socket_id)}, 1);
    send_ws(s, V10_IN_INIT_LOAD, (KrunkerValue[]){KRUNKER_V_NUM(V10_INIT_LOAD_ARG), KRUNKER_V_STR(s->socket_id)}, 2);
    send_ws(s, V10_IN_GAME_INSTANCE_ID, (KrunkerValue[]){KRUNKER_V_STR(s->lobby_id[0] ? s->lobby_id : s->bridge->lobby_id)}, 1);
    {
        const uint64_t now = kn_now_ms();
        s->ws_ping_sent_ms = now;
        s->ws_ping_inflight = 1;
        s->ws_next_ping_ms = now + V10_WS_PING_INTERVAL_MS;
        send_ws(s, V10_IN_SOCKET_PING, NULL, 0);
    }
    /* the forwarded address first: the server accepts it only from the bridge's loopback peer */
    const size_t alen = strlen(s->forwarded_addr);
    const uint8_t head[V10_NET_HEADER] = {NET_PACKET_FORWARDED, (uint8_t)(alen >> 8), (uint8_t)alen};
    kn_buf_append(&s->out, head, sizeof head);
    kn_buf_append(&s->out, s->forwarded_addr, alen);
    if (connect_native(s)) {
        close_session(s, 1011, "native server unavailable", 0);
    }
    release(s);
}

static void on_ws_message(kn_ws *ws, const void *data, size_t len, int is_binary, void *ud) {
    (void)ws;
    V10Session *s = ud;
    hold(s);
    KrunkerFrame frame;
    memset(&frame, 0, sizeof frame);
    const int rc = krunker_proto_decode(data, len, 0, &frame);
    if (rc != KRUNKER_PROTO_OK) {
        char hex[129];
        const size_t nhex = len < 64 ? len : 64;
        const uint8_t *bp = data;
        for (size_t i = 0; i < nhex; i++) snprintf(hex + i * 2, 3, "%02x", bp[i]);
        hex[nhex * 2] = 0;
        s->bad_client_frames++;
        fprintf(stderr, "[v10-bridge] bad client frame #%d: rc=%d (%s) bin=%d len=%zu hex=%s\n",
                s->bad_client_frames, rc, krunker_proto_strerror(rc), is_binary, len, hex);
        krunker_frame_free(&frame);
        /* Reset bridge input delta state and ask the client to send a full resync "q" window. */
        v10_input_free(&s->input);
        v10_input_init(&s->input);
        if (s->bad_client_frames >= 16) close_session(s, 1002, "Invalid client packet", 0);
        else send_ws(s, V10_IN_SYNC_FAILED, (KrunkerValue[]){KRUNKER_V_NUM(2)}, 1);
        release(s);
        return;
    }
    s->bad_client_frames = 0;
    TRACE(s, "%.5s <- %s\n", s->socket_id, frame.name);
    handle_client(s, frame.name, frame.args, frame.argc);
    krunker_frame_free(&frame);
    release(s);
}

static void on_ws_close(kn_ws *ws, int code, const char *reason, void *ud) {
    (void)ws;
    (void)code;
    (void)reason;
    V10Session *s = ud;
    TRACE(s, "%.5s client socket closed %d %.*s\n", s->socket_id, code, (int)strlen(reason ? reason : ""), reason ? reason : "");
    s->ws = NULL;
    close_session(s, 1000, "client closed", 0);
    s->dead = 1;
    if (!s->busy) session_free(s);
}

static const kn_ws_callbacks WS_CALLBACKS = {
    .on_open = on_ws_open,
    .on_message = on_ws_message,
    .on_close = on_ws_close,
};

static void route_health(kn_http_req *req, void *ud) {
    V10Bridge *b = ud;
    int sessions = 0;
    for (V10Session *s = b->head; s; s = s->next) sessions++;
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        kn_http_respond_text(req, 503, "out of memory");
        return;
    }
    cJSON_AddBoolToObject(root, "ok", 1);
    cJSON_AddStringToObject(root, "bridge", "v10_bridge");
    cJSON_AddStringToObject(root, "native_host", b->native_host);
    cJSON_AddNumberToObject(root, "native_port", b->native_port);
    cJSON_AddNumberToObject(root, "native_count", b->native_count);
    cJSON_AddNumberToObject(root, "sessions", sessions);
    kn_http_respond_json(req, 200, root);
    cJSON_Delete(root);
}

static void route_ping(kn_http_req *req, void *ud) {
    (void)ud;
    kn_http_respond_text(req, 200, "ok");
}

int v10_game_id_port_offset(const char *gid, int native_count) {
    if (!gid || !gid[0] || native_count <= 1) return -1;
    const char *colon = strrchr(gid, ':');
    if (colon && colon[1]) {
        char *end = NULL;
        const long idx = strtol(colon + 1, &end, 10);
        if (end != colon + 1 && *end == 0 && idx >= 1 && idx <= native_count) return (int)(idx - 1);
    }
    const char *dash = strrchr(gid, '-');
    if (dash && dash[1] == 'm' && dash[2]) {
        char *end = NULL;
        const long map_idx = strtol(dash + 2, &end, 10);
        if (end != dash + 2 && *end == 0 && map_idx >= 0 && map_idx < native_count) return (int)map_idx;
    }
    /* Node-qualified room id such as ASHBURN30:uj76y -> 1-based instance 30 -> offset 29. */
    if (colon && colon > gid) {
        const char *d = colon;
        while (d > gid && d[-1] >= '0' && d[-1] <= '9') d--;
        if (d < colon && d > gid) {
            char *end = NULL;
            const long node_idx = strtol(d, &end, 10);
            if (end == colon && node_idx >= 1 && node_idx <= native_count) return (int)(node_idx - 1);
        }
    }
    return -1;
}

static void route_ws(kn_http_req *req, void *ud) {
    V10Bridge *b = ud;
    V10Session *s = calloc(1, sizeof *s);
    if (!s) {
        kn_http_respond_text(req, 503, "out of memory");
        return;
    }
    s->bridge = b;
    s->fd = -1;
    s->target_port = b->native_port;
    snprintf(s->lobby_id, sizeof s->lobby_id, "%s", b->lobby_id);
    {
        const char *origin = kn_http_header_get(req, "Origin");
        s->trace_origin_verified = trace_origin_is_allowed(origin);
        if (origin) snprintf(s->trace_origin, sizeof s->trace_origin, "%s", origin);
        trace_resolve_title(kn_http_header_get(req, "Host"), origin,
                            s->trace_title, sizeof s->trace_title,
                            s->trace_host, sizeof s->trace_host);
    }
    if (b->native_count > 1) {
        char gid[64] = "";
        if (kn_http_query_get(req, "gameId", gid, sizeof gid) > 0 && trace_is_safe_lobby_id(gid)) {
            const int off = v10_game_id_port_offset(gid, b->native_count);
            if (off >= 0) {
                s->target_port = b->native_port + off;
                snprintf(s->lobby_id, sizeof s->lobby_id, "%s", gid);
            } else if (strchr(gid, ':') != NULL) {
                /* Echo a validated region:room gameId ([A-Za-z0-9:_-] only) as inst-id even when port
                 * routing falls back to native_port. */
                snprintf(s->lobby_id, sizeof s->lobby_id, "%s", gid);
                if (!strncasecmp(gid, "SBX:", 4)) s->is_sandbox = 1;
            }
        }
    }
    v10_input_init(&s->input);
    session_link(s);
    kn_ws_options opts;
    memset(&opts, 0, sizeof opts);
    opts.max_message_bytes = V10_MAX_MESSAGE;
    opts.max_send_buffer = V10_MAX_SEND_BUFFER;
    hold(s);
    kn_ws *ws = kn_ws_accept(req, &WS_CALLBACKS, &opts, s);
    if (!ws) {
        /* a bad handshake or immediate close during open: release frees s cleanly once */
        s->dead = 1;
        release(s);
        return;
    }
    s->ws = ws;
    release(s);
}

static void on_ping_timer(kn_loop *loop, void *ud) {
    (void)loop;
    V10Bridge *b = ud;
    const uint64_t now = kn_now_ms();
    for (V10Session *s = b->head; s;) {
        if (s->closed || s->dead || !s->ws) {
            s = s->next;
            continue;
        }
        hold(s);
        if (s->ws_next_ping_ms && now >= s->ws_next_ping_ms) {
            s->ws_ping_sent_ms = now;
            s->ws_ping_inflight = 1;
            s->ws_next_ping_ms = now + V10_WS_PING_INTERVAL_MS;
            send_ws(s, V10_IN_SOCKET_PING, NULL, 0);
        }
        V10Session *next = s->next;
        release(s);
        s = next;
    }
}

/* ---- the bridge */

V10Bridge *v10_bridge_new(kn_loop *loop, const V10BridgeConfig *cfg) {
    V10Bridge *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->loop = loop;
    snprintf(b->bind_host, sizeof b->bind_host, "%s", cfg->bind_host ? cfg->bind_host : "127.0.0.1");
    b->listen_port = cfg->listen_port;
    snprintf(b->native_host, sizeof b->native_host, "%s", cfg->native_host ? cfg->native_host : "127.0.0.1");
    b->native_port = cfg->native_port > 0 ? cfg->native_port : V10_DEFAULT_NATIVE_PORT;
    b->native_count = cfg->native_count > 1 ? cfg->native_count : 1;
    snprintf(b->lobby_id, sizeof b->lobby_id, "%s", cfg->lobby_id ? cfg->lobby_id : V10_DEFAULT_LOBBY);
    snprintf(b->native_source_host, sizeof b->native_source_host, "%s",
             cfg->native_source_host ? cfg->native_source_host : "");
    const char *trace = getenv("KRUNK_NATIVE_V10_TRACE");
    b->trace = trace && !strcmp(trace, "1");
    kn_http_config hc;
    memset(&hc, 0, sizeof hc);
    kn_http_config_defaults(&hc);
    hc.host = b->bind_host;
    hc.port = b->listen_port;
    b->http = kn_http_server_new(loop, &hc);
    if (!b->http || kn_http_route(b->http, "GET", V10_WS_PATH, route_ws, b) != 0 ||
        kn_http_route(b->http, "GET", "/health", route_health, b) != 0 ||
        kn_http_route(b->http, "GET", "/ping", route_ping, b) != 0) {
        if (b->http) kn_http_server_free(b->http);
        free(b);
        return NULL;
    }
    b->ping_timer = kn_loop_add_timer(loop, V10_WS_PING_TICK_MS, V10_WS_PING_TICK_MS, on_ping_timer, b);
    return b;
}

int v10_bridge_listen(V10Bridge *b) { return kn_http_server_listen(b->http); }

int v10_bridge_port(const V10Bridge *b) { return kn_http_server_port(b->http); }

void v10_bridge_close_all(V10Bridge *b) {
    for (V10Session *s = b->head; s;) {
        V10Session *next = s->next;
        hold(s);
        close_session(s, 1001, "bridge stopping", 0);
        release(s);
        s = next;
    }
}

void v10_bridge_free(V10Bridge *b) {
    if (b->ping_timer) {
        kn_loop_cancel_timer(b->loop, b->ping_timer);
        b->ping_timer = 0;
    }
    while (b->head) {
        V10Session *s = b->head;
        hold(s);
        close_session(s, 1001, "bridge stopping", 1); /* abort: on_close has run by now */
        s->dead = 1;                                   /* freed by release: the close is complete */
        release(s);
    }
    if (b->http) kn_http_server_free(b->http);
    free(b);
}
