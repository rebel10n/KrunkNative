#pragma once
// Squad coordination layer for NextBot teams (shared/src/bot_squad.c):
//   - Deterministic room-state role assignment (Point, Support, Flanker, ObjectiveHolder, Lurker)
//   - Per-room, per-team, per-tick shared blackboard built strictly from perceived bot_sense threats
//     (zero wallhack: unperceived enemies never enter the blackboard)
//   - Time-bounded target claim system (released on death or TTL expiry)
//   - Focus fire target selection (low HP + multi-spotter + objective proximity)
//   - Trade-on-contact window, callout rotation, angle holding, overextend leash, push disruption,
//     and outnumbered retreat.
// Active only in team modes (game->mode->config.teams != 0).
#include <shared.h>

#define BOT_SQUAD_TEAMS 3            // index 1 and 2 (team 0 unused / FFA)
#define BOT_SQUAD_MAX_ENEMIES 16
#define BOT_SQUAD_MAX_KILLS 16
#define BOT_SQUAD_MAX_CLAIMS 16
#define BOT_SQUAD_MEMORY_MS 5000.0f
#define BOT_SQUAD_FOCUS_FRESH_MS 1500.0f
#define BOT_SQUAD_CALLOUT_FRESH_MS 2500.0f
#define BOT_SQUAD_TRADE_WINDOW_MS 3500.0f
#define BOT_SQUAD_CLAIM_TTL_MS 2500.0f
#define BOT_SQUAD_OVEREXTEND_DIST 220.0f
#define BOT_SQUAD_FLANK_OFFSET 70.0f
#define BOT_SQUAD_LURK_RANGE 105.0f
#define BOT_SQUAD_SUPPORT_DIST 85.0f

typedef enum {
    BOT_SQUAD_ROLE_POINT = 0,
    BOT_SQUAD_ROLE_SUPPORT = 1,
    BOT_SQUAD_ROLE_FLANKER = 2,
    BOT_SQUAD_ROLE_OBJECTIVE = 3,
    BOT_SQUAD_ROLE_LURKER = 4,
} BotSquadRole;

typedef enum {
    BOT_SQUAD_STATE_ADVANCING = 0,
    BOT_SQUAD_STATE_ENGAGING,
    BOT_SQUAD_STATE_TRADING,
    BOT_SQUAD_STATE_SUPPRESSING,
    BOT_SQUAD_STATE_FLANKING,
    BOT_SQUAD_STATE_HOLDING_ANGLE,
    BOT_SQUAD_STATE_HOLDING_OBJ,
    BOT_SQUAD_STATE_RETREATING,
    BOT_SQUAD_STATE_ROTATING,
} BotSquadState;

typedef enum {
    BOT_BEH_NONE = 0,
    BOT_BEH_TRADE_ON_CONTACT,
    BOT_BEH_ROTATE_ON_CALLOUT,
    BOT_BEH_HOLD_ANGLE,
    BOT_BEH_AVOID_OVEREXTEND,
    BOT_BEH_BREAK_PUSH,
    BOT_BEH_RETREAT_OUTNUMBERED,
} BotSquadBehaviour;

typedef struct {
    int uid;                     // -1 = unused
    vec3 last_seen;
    vec3 velocity;
    float seen_at_ms;
    float health;
    float max_health;
    int spotter_count;
    int first_spotter_uid;
    unsigned char visible_now;
} BotSquadEnemy;

typedef struct {
    float time_ms;
    int victim_uid;
    int killer_uid;
    vec3 killer_pos;
    unsigned char traded;
} BotSquadKill;

typedef struct {
    int target_uid;              // -1 = unused
    int claimant_uid;
    float claimed_at_ms;
    float expires_at_ms;
} BotSquadClaim;

typedef struct {
    int team;
    float now_ms;
    BotSquadEnemy enemies[BOT_SQUAD_MAX_ENEMIES];
    int enemy_count;
    BotSquadKill kills[BOT_SQUAD_MAX_KILLS];
    int kill_count;
    BotSquadClaim claims[BOT_SQUAD_MAX_CLAIMS];
    int claim_count;
    int focus_uid;               // -1 = none
    unsigned char obj_active;
    vec3 obj_pos;
    int obj_holder_uid;
    vec3 centroid;
    int alive_count;
    int known_enemy_count;
    unsigned char push_detected;
} BotSquadBoard;

typedef struct {
    BotSquadRole role;
    BotSquadState state;
    BotSquadBehaviour behaviour;
    float flank_side;            // +1.0f or -1.0f
    float flank_timer_ms;
    int claimed_target_uid;      // -1 = none
} BotSquadMember;

struct GameBot_t;
struct GameBots_t;

void bot_squad_reset(struct GameBots_t *bots);
void bot_squad_member_reset(BotSquadMember *m, int bot_id);
void bot_squad_tick(Game *game, struct GameBots_t *bots, float dt_ms);
void bot_squad_on_death(Game *game, struct GameBots_t *bots, const Player *victim, const Player *killer);

int bot_squad_try_claim(BotSquadBoard *board, int bot_uid, int target_uid);
int bot_squad_is_claimed_by_other(const BotSquadBoard *board, int bot_uid, int target_uid);
void bot_squad_release_claims_by(BotSquadBoard *board, int uid);

// Target selection override for team NextBots: returns preferred target uid, or -1 to fall back.
int bot_squad_select_target(const Game *game, struct GameBots_t *bots, struct GameBot_t *bot,
                            const Player *self, int current_uid, int ignore_uid);

// Tactical goal override for Hunt/Attack: returns 1 when squad coordination supplies *out_goal.
int bot_squad_goal(const Game *game, struct GameBots_t *bots, struct GameBot_t *bot,
                   const Player *self, vec3 *out_goal, int *out_hold_angle, vec3 *out_look_at);

// Returns 1 when BreakPushUtility or low-HP outnumbered suppression applies.
int bot_squad_should_suppress(const Game *game, const struct GameBots_t *bots,
                              const struct GameBot_t *bot, const Player *self);

const char *bot_squad_role_name(BotSquadRole role);
const char *bot_squad_behaviour_name(BotSquadBehaviour beh);
