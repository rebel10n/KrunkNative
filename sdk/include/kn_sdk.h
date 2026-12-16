#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// KrunkNative Embeddable Server SDK (C11 public ABI).
// Wraps server_core + ServerTransport + KrunkScript + authoritative gameplay events
// with zero sockets, zero OpenGL, and zero external service dependencies.

#define KN_SDK_ABI_VERSION 1u
#define KN_SDK_MAX_CLIENTS 128

typedef struct KnSdkServer KnSdkServer;

typedef enum {
    KN_EV_PLAYER_JOIN   = 1,
    KN_EV_PLAYER_LEAVE  = 2,
    KN_EV_PLAYER_DAMAGE = 3,
    KN_EV_PLAYER_KILL   = 4,
    KN_EV_TRIGGER_ENTER = 5,
    KN_EV_TRIGGER_EXIT  = 6,
    KN_EV_INTERACT      = 7,
    KN_EV_ROUND_END     = 8,
    KN_EV_KS_HOST_EVENT = 9,
} KnSdkEventType;

typedef struct {
    KnSdkEventType type;
    union {
        struct {
            int uid;
            int client_fd;
            char name[32];
        } player;
        struct {
            int attacker_uid;
            int victim_uid;
            int weapon_id;
            float damage;
            int headshot;
            float remaining_hp;
        } damage;
        struct {
            int killer_uid;
            int victim_uid;
            int weapon_id;
            int headshot;
        } kill;
        struct {
            int uid;
            int object_index;
            int trigger_id;
            char tag[64];
        } trigger;
        struct {
            int winner_uid;
            int winning_team;
            int mode_id;
        } round_end;
        struct {
            int uid;
            char channel[64];
            const uint8_t *payload;
            size_t payload_len;
        } ks_event;
    } data;
} KnSdkEvent;

typedef void (*KnSdkEventFn)(void *user, const KnSdkEvent *ev);

// Return non-zero to allow damage from attacker_uid to victim_uid, 0 to block.
typedef int (*KnSdkDamageFilterFn)(void *user, int attacker_uid, int victim_uid, int weapon_id);

typedef enum {
    KN_WEP_HITSCAN    = 0,
    KN_WEP_MELEE      = 1,
    KN_WEP_PROJECTILE = 2,
} KnSdkWeaponKind;

typedef struct {
    int id;                  // weapon slot/id (>= 0; overwrites existing slot or extends table)
    const char *name;        // display/lookup name
    KnSdkWeaponKind kind;
    float damage;
    float head_multiplier;
    int pellets;             // shots per fire (>= 1)
    float spread_rad;
    int magazine_rounds;     // 0 = infinite / melee
    float reload_ms;
    float cooldown_ms;       // fire rate in ms
    float range;
    float damage_drop;
    float cone_rad;          // melee cone half-angle (radians)
} KnSdkWeaponDef;

// Player control flags for kn_sdk_set_player_flags()
enum {
    KN_PFLAG_NOCLIP        = 1u << 0,
    KN_PFLAG_FROZEN        = 1u << 1,
    KN_PFLAG_LOCK_SHOOTING = 1u << 2,
    KN_PFLAG_LOCK_MELEE    = 1u << 3,
};

typedef struct {
    const char *map_json;    // raw Krunker map JSON string (required)
    size_t map_json_len;     // 0 = strlen(map_json)
    int mode_id;             // MODE_ID_FFA (0) default
    int max_players;         // default 16, max 64
    int tick_rate;           // default 60 Hz
    int enable_bots;         // 0 = no auto-fill bots (recommended for SDK hosts)
} KnSdkServerConfig;

// Lifecycle (one active KnSdkServer per process; wraps g_server cleanly).
KnSdkServer *kn_sdk_server_create(const KnSdkServerConfig *cfg);
void kn_sdk_server_destroy(KnSdkServer *s);

// Callbacks.
void kn_sdk_server_set_event_cb(KnSdkServer *s, KnSdkEventFn fn, void *user);
void kn_sdk_server_set_damage_filter(KnSdkServer *s, KnSdkDamageFilterFn fn, void *user);

// Advance simulation by dt_s seconds (polls queued client RX frames, runs server_core_tick, flushes TX).
void kn_sdk_server_step(KnSdkServer *s, double dt_s);

// Virtual client transport (in-memory framed packets: [type, len_hi, len_lo, payload]).
// Returns virtual client fd (>= 0) on success, -1 if full.
int kn_sdk_server_client_connect(KnSdkServer *s, const char *remote_ip);
void kn_sdk_server_client_disconnect(KnSdkServer *s, int fd);
int kn_sdk_server_client_push_rx(KnSdkServer *s, int fd, const uint8_t *data, size_t len);
// Pops up to `cap` bytes from the client's outbound TX queue. Returns bytes read (0 = empty, -1 = closed).
int kn_sdk_server_client_pop_tx(KnSdkServer *s, int fd, uint8_t *out, size_t cap);

// Authoritative host controls (callable from Node/TS).
int kn_sdk_teleport_player(KnSdkServer *s, int uid, float x, float y, float z, float yaw, float pitch);
int kn_sdk_set_player_flags(KnSdkServer *s, int uid, uint32_t flags);
int kn_sdk_register_weapon(KnSdkServer *s, const KnSdkWeaponDef *def);

// Emit a custom KN_EV_KS_HOST_EVENT or trigger/interact event through the server event sink.
void kn_sdk_emit_host_event(KnSdkServer *s, int uid, const char *channel, const uint8_t *payload, size_t len);

// KrunkScript bridge: evaluate a server script or call a named KS function with optional JSON payload.
// Returns 1 on success, 0 on error (writing diagnostic text into err_buf if provided).
int kn_sdk_ks_eval(KnSdkServer *s, const char *source, char *err_buf, size_t err_cap);
int kn_sdk_ks_call(KnSdkServer *s, const char *fn_name, const char *payload_json);

// Serialize a compact authoritative snapshot (players: uid, name, pos, dir, hp, active, weapon) as JSON.
// Returns bytes written (excluding NUL), or 0 on error.
size_t kn_sdk_server_snapshot_json(KnSdkServer *s, char *out, size_t cap);

// Query active player count and client count.
int kn_sdk_server_player_count(const KnSdkServer *s);
int kn_sdk_server_client_count(const KnSdkServer *s);

#ifdef __cplusplus
}
#endif
