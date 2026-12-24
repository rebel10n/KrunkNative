#pragma once
// Krunker v7.1.4 bot players (TFUE / FTUE "First Time User Experience" bots): fake players
// that join the game like a connection would, with an account-style name, level, clan tag,
// class, loadout and random store skins, and an AI that pushes input frames into their
// Player exactly like a client's decoded input. Clients cannot tell them from humans except by
// behaviour: they get the same SKINS + SPAWN + PLAYER_INFO, states, kills and leaderboard rows.
//
// Reference (jails/kru/src/Krunker_v7.1.4):
//   src/data/bots.js        BotManager / Bot (the legacy "tfue" manager: spawn, update, onDeath,
//                           remove, setupLocal), src/data/names.js (generateName),
//   server/NextBotManager.ts the "nextbot" manager the dev console drives by default (identity,
//                           cosmetics, fake account), bot/nextbot/* (BotProfile presets, Idle /
//                           Hunt / Attack / Hide state machine, aim focus, dodge),
//   server/index.ts         handleDevConsoleBotCommand (bot_* console commands, BOT_CONFIG_TYPES,
//                           BOT_DIFFICULTY_PRESETS, BOT_STOP_CONFIG / BOT_RESUME_CONFIG),
//   mod/devConsole.ts       the registered bot_* commands and their help text.
//
// shared/src/bots.c runs on the authority only (server_bin and the offline in-process game):
// the commands are in shared/src/chat_commands.c (server console, rcon, chat, dev console).
// Intentional differences are documented in bots.c and doc/console.md.
#include <shared.h>
#include <bot_move.h>
#include <bot_sense.h>
#include <bot_squad.h>
#include <bot_debug.h>

#define GAME_BOTS_MAX 32            // parseBotConfigAssignments: Math.min(32, count) per bot_add
#define GAME_BOT_LIMIT 16           // config.botLimit: the server.cfg quota cap
#define BOT_QUOTA_GRACE_MS 10000.0f // fill: an empty lobby's bots wait this long for a rejoin (server.cfg bot_quota_grace)
#define BOT_HOLD_CAP_MS 4000.0f     // a bot in sight of one target this long with no damage landing on it moves on (bots.c)
#define GAME_BOT_UID_BASE 1         // offline (no alloc_uid hook): uids after the local player's 0
#define GAME_BOT_ACCOUNT_BASE 2000000 // NextBot createAccount: Account(2_000_000 + id)
#define GAME_BOT_CLAN_SIZE 8

// BOT_DIFFICULTY_PRESETS (server/index.ts) / krunkerConfig.ts *_BOT_DIFFICULTY
#define BOT_DIFFICULTY_EASY 0.65f
#define BOT_DIFFICULTY_NORMAL 1.0f
#define BOT_DIFFICULTY_HARD 1.8f
#define BOT_DIFFICULTY_MAX 3.0f

typedef enum {
    BOT_TYPE_NEXTBOT = 0,           // NextBotManager: state machine AI (dev console default)
    BOT_TYPE_TFUE = 1,              // bots.js BotManager: the legacy straight-line FTUE AI
} BotType;

// Lobby diversity archetypes (deterministic per map/instance so lobbies are not clones).
typedef enum {
    BOT_ARCHETYPE_STANDARD = 0,     // balanced bell-curve skill spread
    BOT_ARCHETYPE_FLANKERS = 1,     // tactical flankers: selective slide-hop, lower raw aim accuracy
    BOT_ARCHETYPE_ANCHOR = 2,       // one standout anchor rival + approachable support
    BOT_ARCHETYPE_BRAWLER = 3,      // close-range pressure, tighter engagement distance
} BotLobbyArchetype;

// Map footprint class for mode/map-driven lobby sizing.
typedef enum {
    BOT_MAP_COMPACT = 0,            // CQC / tight spawn span (< 480 units)
    BOT_MAP_MEDIUM = 1,             // standard arena (480..720 units)
    BOT_MAP_LARGE = 2,              // open / wide spawn span (> 720 units)
} BotMapSize;

// Anti-rubber-band slow macro adaptation constants (time constant tau = 20 matches).
#define BOT_RATING_EMA_ALPHA 0.05f
#define BOT_RATING_MAX_STEP 0.05f
#define BOT_CHALLENGE_MIN 0.65f
#define BOT_CHALLENGE_MAX 2.25f

// bots.d.ts BotConfig (+ NextBot's retreat / autoRespawn). One copy per manager (the
// defaults bot_config / bot_difficulty / bot_stop edit) and one per bot.
typedef struct {
    unsigned char target_bots;      // targetBots: bots may target other bots
    unsigned char target_team;      // targetTeam: target everyone (ignore teams)
    unsigned char force_crouch;
    unsigned char attack_target;
    unsigned char follow_target;
    unsigned char watch_target;
    unsigned char mimic_target;
    unsigned char slide_hop;
    unsigned char can_respawn;      // canRespawn (autoRespawn sets it too)
    unsigned char use_spawn_delay;  // respawn after config.deathDelay instead of at once
    unsigned char remove_on_death;  // lives ran out: remove instead of staying dead
    unsigned char nod_yes;
    unsigned char nod_no;
    unsigned char join_message;
    unsigned char leave_message;
    unsigned char voice_chat;       // parsed only (no voice clip natively)
    unsigned char god_mode;
    unsigned char roam;
    unsigned char no_recoil;        // parsed only
    unsigned char random_cosmetics;
    unsigned char featured;
    unsigned char random_jump;
    unsigned char retreat;          // NextBot: break off and hide when low on health
    unsigned char score_on_death;   // parsed only (no score drop spawnable natively)
    unsigned char use_pathing;      // v10.0.2 usePathing (tfue bots): idle bots walk the map's "botPaths"
    float dmg_mlt;
    float speed_mlt;
    float range_mlt;
    float spread_mlt;               // parsed only
    float health_mlt;
    int level;
    int premium;
    int cosmetic_rarity;            // -1 = undefined (no cap)
    float difficulty;
    float accuracy;
    float target_distance;
    float aim_latency_ms;           // -1 = tier default; else 0..800 ms before aim slews
    float aim_overshoot;            // -1 = tier default; else 0..0.50 flick overshoot fraction
    float aim_pitch_rate;           // -1 = tier default; else 0.002..0.045 rad/ms pitch limit
    float aim_dist_err;             // -1 = tier default; else 0..2.0 distance error growth
    char clan[GAME_BOT_CLAN_SIZE];  // "" = 0 (no clan)
} BotConfig;

// The per-bot overrides of BotManager.add(spawnPoint, spawn, skipSync, overrides): identity and
// loadout keys of BOT_CONFIG_TYPES that are not BotConfig fields. -1 / "" = not given.
typedef struct {
    char name[PLAYER_NAME_SIZE];
    int class_index, secondary, team, lives, persistent, force_class;
    int prim_skin, hat, body, waist, face, dye, melee, skin_color, hair_color;
    int head, back, shoes, pet, wrist; // v7.1.4 slots (WP-F): headIndex, backIndex, shoeIndex, petIndex, wristIndex
} BotSpawnOptions;

// The fields a key=value list set (bot_add / bot_config): what was given wins over defaults.
typedef struct {
    BotConfig config;
    BotSpawnOptions spawn;
    unsigned long long set;         // bit per BOT_KEY_* given
    int count;                      // a bare number: how many bots (0 = not given)
    char error[96];                 // the first error ("" = ok), v7 wording
} BotAssignments;

typedef enum { BOT_STATE_IDLE, BOT_STATE_HUNT, BOT_STATE_ATTACK, BOT_STATE_HIDE, BOT_STATE_OBJECTIVE } BotState; // OBJECTIVE: Hunt toward the mode's objective (bot_objective.c)

// shared/src/bot_objective.c: the mode objective a bot plays (its Hunt goal, the combat weighting)
typedef enum { BOT_ROLE_NONE, BOT_ROLE_ATTACK, BOT_ROLE_DEFEND, BOT_ROLE_SUPPORT } BotRole;
typedef enum {
    BOT_GOAL_NONE,
    BOT_GOAL_FLAG,      // a flag to take (the enemy's, the neutral one) or return (ours, dropped)
    BOT_GOAL_HOME,      // carrying a flag: our base
    BOT_GOAL_CARRIER,   // the enemy carrier (its flag ping)
    BOT_GOAL_ESCORT,    // a teammate carrier
    BOT_GOAL_GUARD,     // a spot by our base
    BOT_GOAL_KITE,      // carrying the neutral flag: away from the enemy
    BOT_GOAL_HILL,      // the active objective (Hardpoint / KOTH)
    BOT_GOAL_ZONE,      // a Domination zone
    BOT_GOAL_TAG,       // a tag / KR Tag spawnable
    BOT_GOAL_DEPOSIT,   // the active objective with KR Tags to deposit
    BOT_GOAL_SITE,      // a bomb site
    BOT_GOAL_HUNT,      // elimination: the nearest enemy
    BOT_GOAL_REGROUP,   // elimination, outnumbered: the nearest teammate
    BOT_GOAL_BOMB,      // Defuse: the bomb to take (attackers), to defuse (defenders) or to guard (attackers, planted)
} BotGoalKind;
typedef struct {
    BotRole role;
    BotGoalKind kind;
    int index;                      // the flag / objective uid / zone / spawnable sid / site the goal is about, -1
    vec3 goal;                      // feet position to walk to
    vec3 look;                      // the threat direction to face while holding (has_look)
    vec3 zone_center, zone_half;    // the volume the goal is in (has_zone): arrived = inside it
    unsigned char hold:1, arrived:1, has_look:1, has_zone:1, alt:1;
    float think_timer;              // ms until the next decision
    float fail_timer;               // ms left roaming instead of an unreachable goal
    float hold_time;                // ms spent holding at the goal
    float stalemate_ms;             // CTF: ms carrying while the enemy holds our flag (then hunt their carrier)
    float look_timer, look_offset;  // the hold look sweep
    vec3 wander;                    // holding: the spot inside the zone it walks to now (has_wander)
    float wander_timer;             // ms until it picks another
    unsigned char has_wander;
    int rank, team_bots;            // this bot among its team's bots (list order), their count
    int last_flag, last_tags;       // a change re-thinks at once
    int last_bomb;                  // Defuse: bot_objective.c's bomb state (carried / lying / planted), a change re-thinks
} BotObjective;

// Navigation counters since the manager was created (shared/include/bot_path.h bot_path_stats,
// the `bot_nav` console command): stuck recoveries, A* searches, searches forced by a stuck or
// blocked follow, goals reached, goals given up as unreachable.
typedef struct {
    int stuck, replans, forced_replans, goals_reached, unreachable;
} BotNavStats;

#define BOT_PATH_RADIUS 10.0f       // v10 BotManager.config.pathRadius: a path node counts as reached within it

// Route following state (shared/src/bot_path.c): progress toward the pursued point, the
// blocked / stuck escalation, the recovery in progress.
typedef struct {
    vec3 goal;                     // the goal of the last bot_path_route
    unsigned char has_goal, moving, force_replan, goal_counted;
    float move_yaw;                // the world yaw walked last
    float best_dist;               // the closest we got to the pursued point
    float no_progress;             // ms without getting closer while walking
    int block_count;               // no-progress events in a row toward this waypoint
    int boxed;                     // frames every lane was refused (debug / tests)
    unsigned char lanes[7];        // the last frame's lane results (wanted heading, then +-45, +-90, +-135 degrees)
    float recover_timer;           // ms of stuck recovery left
    int recover_code;              // the move code of the recovery
    vec3 stuck_pos, route_start, prev_waypoint;
} BotPathFollow;

// Navigation (shared/src/bot_nav.c): a smoothed A* route over the map's walkable grid.
#define BOT_PATH_MAX 64
typedef struct BotNav_t BotNav;
typedef struct {
    vec3 points[BOT_PATH_MAX];     // waypoints (feet), the first one past the start
    unsigned char kinds[BOT_PATH_MAX]; // how to reach it: 0 walk, 1 jump, 2 drop
    int count;
    int reached;                   // 0: the goal was unreachable, the route ends closest to it
} BotPath;

typedef struct GameBot_t {
    int id;                         // NextBot id (manager counter from 1): bot_list / bot_kick index
    char socket_id[13];             // UTILS.randomString(12)
    char name[PLAYER_NAME_SIZE];
    BotType type;
    BotConfig config;
    BotSpawnOptions options;
    PlayerCosmetics cosmetics;
    PlayerCosmeticsV7 cosmetics_v7; // WP-F: head / back / shoes / pet / wrist
    PlayerSkins skins;
    int class_index, secondary_index, team, lives;
    unsigned char persistent:1, can_respawn:1, joined:1, cosmetics_rolled:1, pinned:1, pending:1, was_active:1;
    unsigned char quota:1;          // added by the server.cfg quota (removed by it too)
    unsigned char ads:1;            // this engagement aims down sights (players ADS most fights)
    unsigned char remove:1;         // lives ran out with removeOnDeath: removed after this tick
    int level;                      // the account level PLAYER_INFO shows (rolled when config.level is 0)
    int premium, featured;
    char clan[GAME_BOT_CLAN_SIZE];
    float last_health;              // a drop means someone hit us: turn to them
    vec3 pin_position;              // bot_place / spawnPoint
    float pin_yaw;
    int uid;                        // Player.uid (kept across respawns and map changes)
    Player *player;                 // NULL until spawned / after a map change
    float spawn_delay;              // ms until the respawn (useSpawnDelay)
    int seq;                        // input seq counter

    // AI (bots.js Bot / NextBot actor state). Times in ms, angles in radians.
    int tick;
    float action_freq;              // target re-acquire timer
    int target_uid;                 // -1 none
    float yaw, pitch;               // the look the AI steers (input[3] / input[2])
    unsigned char fire_prev:1, has_roam:1, sees_target:1, have_seen:1, crouch_hold:1, should_dodge:1, coward:1, first_dodge:1;
    vec3 start;                     // startP
    vec3 roam_target;
    float roam_timer;
    BotState state;
    float state_time;
    float reaction;                 // ms before a freshly seen target is fired at
    float not_seen;                 // ms without line of sight in Attack
    float aim_offset_yaw, aim_offset_pitch, aim_offset_timer;
    float scan_timer;
    int dodge, dodge_until;
    float coward_at;
    float hide_timer;
    float ignore_timer;             // DropCurrentTarget(ms): no re-lock on ignore_uid
    int ignore_uid;
    float hold_ms;                  // time locked on hold_uid in sight with no damage landing on it (BOT_HOLD_CAP_MS)
    float hold_health;              // hold_uid's health at the last check: lower = a hit landed
    int hold_uid;
    vec3 last_known;                // the target's last seen position
    vec3 stuck_pos;
    float stuck_timer, stuck_check, recover_timer;
    int recover_dir;
    float probe_timer;
    int probe_move;                 // cached obstacle steering: move code offset, -99 none
    int probe_jump;
    Input mimic;                    // last input of the mimicked target
    BotPath path;                   // the route bot_walk follows
    int path_index;
    vec3 path_goal;
    float path_timer;               // ms until the route may be recomputed
    int path_stranded;              // the goal is unreachable and we are as close as it gets
    BotPathFollow follow;           // shared/src/bot_path.c
    // v10.0.2 botPaths walking (Bot.pathInfo / pathTarget, usePathing; shared/src/bots.c bot_next_path_node)
    int route_path;                 // pathIndex: Map.bot_path_list index, -1 = null
    int route_node;                 // pathNodeIndex
    int route_dir;                  // pathDirection +1 / -1
    unsigned char has_route_target; // pathTarget != null
    vec3 route_target;
    BotObjective objective;         // the mode objective it plays (shared/src/bot_objective.c)
    BotMove move;                   // locomotion: slide hopping, jump / crouch gating (shared/src/bot_move.c)
    BotSense sense;                 // perception + combat state (shared/src/bot_sense.c)
    BotSquadMember squad;           // squad coordination role/state/behaviour (shared/src/bot_squad.c)
    int tier_slot;                  // diversity roster slot index (-1 = unassigned)
} GameBot;

typedef struct GameBots_t {
    GameBot list[GAME_BOTS_MAX];
    int count;
    int next_id;                    // NextBot id counter
    int next_uid;                   // fallback uid counter (no alloc_uid hook)
    BotType type;                   // bot_type
    BotConfig config[2];            // manager defaults per type (BotManager.config / NextBotManager.config)
    // server.cfg (KrunkNative addition): keep `quota` bots, or (fill) fill the game up to
    // `quota` players with bots that leave as humans join. 0 = off. Fill keeps an empty lobby
    // empty: with no human in the game the quota bots stay `quota_grace` ms, then all leave.
    int quota;
    unsigned char quota_fill:1;
    int slots;                      // lobby size for the quota (0 = game->config.max_players, -1 = no quota bots: ranked / custom)
    float quota_timer;              // ms of the round-start hold before the quota acts (0 = none)
    float quota_stack;              // ms a missing quota bot has waited for a free spawn (joins onto a taken one at 1000)
    float quota_grace;              // fill: ms the bots wait for a human after the last one left
    float quota_empty;              // fill: ms the game has had no human (while quota bots remain)
    // Lobby diversity and match-locked challenge curve (anti-rubber-band).
    unsigned char diversity_enabled:1; // 1 = diverse per-slot bot mix driven by mode, map, UTC hour, and account level
    unsigned char match_locked:1;      // 1 = match anchor and bot tiers are frozen for the rest of this round
    int instance_seed;                 // server port / instance hash for deterministic archetype selection
    int utc_hour_override;             // -1 = real UTC hour, 0..23 = deterministic override for tests
    BotLobbyArchetype archetype;       // active lobby archetype for this match
    BotMapSize map_size;               // classified map size for this match
    int effective_quota;               // mode/map/time-adjusted quota for this match (0 = use raw quota)
    float match_anchor;                // frozen smooth difficulty anchor for this match
    int human_level_sum;               // sum of joining humans' account levels before match lock
    int human_level_count;             // count of joining humans recorded before match lock
    float long_run_rating;             // slow macro rating in [-1, 1] (EMA tau = 20 matches, applied between matches only)
    float pending_rating_delta;        // queued end-of-match rating update applied at next game_bots_on_init
    BotSquadBoard squad_boards[BOT_SQUAD_TEAMS]; // per-team shared blackboard (shared/src/bot_squad.c)
    BotNav *nav;                    // the current map's grid (built on first use)
    const void *nav_failed_key;     // a map the grid could not be built for
    // KrunkNative Object Manager map edits: the grid is stale (bot_nav_invalidate); it is rebuilt
    // on the next use at least BOT_NAV_REBUILD_SECONDS after the last rebuild (Game.now)
    unsigned char nav_dirty:1;
    float nav_built_at;
    int path_budget;                // A* searches left this tick
    BotNavStats nav_stats;          // bot_path_stats
    int nav_falls;                  // bots that died falling under deathY since the manager was created (bot_nav)
    unsigned char stopped:1;        // bot_stop is in effect (bot_start / bot_stop off resume)
    // bot_mimic's one controller (Game.players uid of the dev whose inputs the mimicking bots copy;
    // -1 = nobody holds control). Taking control replaces the holder; see game_bots_mimic_take.
    int mimic_uid;
    // KrunkNative chat `autofill` (game_bots_set_autofill): off stops the quota fill (its bots leave);
    // forced: turned on by a command, so a hosted custom game fills too (never ranked: server_core.c)
    unsigned char autofill_off:1;
    unsigned char autofill_forced:1;
} GameBots;

GameBots *game_bots(Game*);                      // lazily allocated manager (NULL on OOM)
void game_bots_free(Game*);
int game_bots_count(const Game*);                // bots in the list (spawned or not)
GameBot *game_bot_of(Game*, const Player*);      // the bot driving `player`, NULL for humans
int game_player_is_bot(const Game*, const Player*);

// BotManager.add(spawnPoint, spawn, skipSync, overrides): a new bot with a generated identity;
// `a` (NULL = defaults) are bot_add's key=value overrides. at: bot_place position (NULL = spawn
// point). Spawns it now when the game is running. NULL when the list is full.
GameBot *game_bots_add(Game*, const BotAssignments *a, const vec3 *at, float yaw);
void game_bots_remove(Game*, GameBot*);          // BotManager.remove: LEAVE, frees the player
int  game_bots_remove_all(Game*);                // returns how many
void game_bots_reset(Game*);                     // BotManager.reset: the non-persistent ones
// bots.js setupLocal: the canonical 5-bot FTUE roster (persistent, fighting each other).
void game_bots_setup_local(Game*);
// BotManager.configure(patch): every live bot and the defaults; returns the live bot count.
int  game_bots_configure(Game*, const BotAssignments*);
// bot_mimic, one controller at a time: the dev holding control is the only player whose inputs the
// mimicTarget bots copy. take: `on` by a dev (replaces the holder); release: `off`, bot_stop and the
// holder leaving (game_bots_mimic_player_left) free the slot and turn mimicTarget off, with the
// combat follow config (none of it while bot_stop is in effect); returns the live bot count.
void game_bots_mimic_take(Game*, int uid);
int  game_bots_mimic_release(Game*);
int  game_bots_mimic_holder(const Game*);        // the controller's uid, -1 for none
const Player *game_bots_mimic_controller(const Game*); // the holder's player when it is in the game and alive
void game_bots_mimic_player_left(Game*, const Player*);
int  game_bots_assignments_mimic(const BotAssignments*); // the assignments set mimicTarget (bot_config refuses it)
// bot_type: switching removes every bot; returns how many.
int  game_bots_set_type(Game*, BotType);
// server.cfg bots / bot_quota (+ bot_difficulty applied with game_bots_configure).
void game_bots_set_quota(Game*, int quota, int fill);
void game_bots_set_quota_grace(Game*, float seconds);   // fill: empty-lobby grace (default 10 s)
// Lobby diversity, smooth account-level challenge curve, and match-locked anti-rubber-band control.
void game_bots_set_diversity(Game*, int enabled, int instance_seed);
void game_bots_set_utc_hour(Game*, int utc_hour);       // -1 = real UTC clock, 0..23 = deterministic test override
void game_bots_record_human_level(Game*, int account_level, float long_run_rating);
void game_bots_queue_rating_update(Game*, float match_outcome_delta); // applied ONLY at next game_bots_on_init
float bot_challenge_anchor(int account_level, float long_run_rating);
float bot_tactics_accuracy(float difficulty);
BotMapSize bot_classify_map(const Map *map);
int bot_effective_quota(const Game *game, int base_quota, int utc_hour, BotMapSize *out_size);
BotLobbyArchetype bot_select_archetype(const Game *game, int instance_seed);
const char *bot_archetype_name(BotLobbyArchetype);
const char *bot_map_size_name(BotMapSize);
// KrunkNative chat `autofill on|off|<n>`: the quota fill at run time, for the server's lifetime. Off:
// every quota bot leaves now and none come; on: fill to `quota` players (> 0), else the quota the
// server had, else the lobby size. Returns how many bots left.
int game_bots_set_autofill(Game*, int on, int quota);
// 1 while a fill / keep quota runs (on, a quota, a lobby that takes quota bots); *quota its size
int game_bots_autofill(const Game*, int *quota);
// game_players_add of a human (authority): a fill quota bot over the lobby size leaves at once
// (from the human's team in team modes), so a join never waits for the 300 ms quota tick.
void game_bots_human_joined(Game*, const Player*);

// game.init: every Player was freed by the host; forget them, drop the non-persistent bots
// v7 resets, respawn the rest on the next tick.
void game_bots_on_init(Game*);
// bots.update(delta * deltaMlt) before players.update (game_tick_world, authority).
void game_bots_tick(Game*, float delta);
// PLAYER_INFO of every spawned bot to `uid` (a joining connection).
void game_bots_send_infos(Game*, int uid);

// Parsing (server/index.ts parseBotConfigAssignments / parseBotConfigValue) and formatting.
void bot_parse_assignments(int argc, char **argv, BotAssignments *out);

// The DEV Bot Debugging popup's bits of a config (BOT_DEBUG_FLAG_*, bot_debug.h).
uint32_t bot_debug_flags(const BotConfig*);
int  bot_parse_difficulty(const char *raw, float *out);  // preset name or number > 0
// botDifficultyConfig(value): the difficulty preset's accuracy / range / attack flags.
void bot_difficulty_assignments(float difficulty, BotAssignments *out);
void bot_describe_config(const BotAssignments *a, int all, char *out, size_t size); // describeBotConfig
void bot_config_defaults(BotType, BotConfig*);
const char *bot_type_name(BotType);
int  bot_parse_type(const char *raw, BotType *out);       // parseBotType
const char *bot_state_name(BotState);
// names.js generateName: a handle (80%) or colour + separator + noun
void bot_generate_name(char *out, size_t size);

// shared/src/bot_nav.c
BotNav *bot_nav_for(Game*);                       // the current map's grid (NULL: none could be built)
void bot_nav_free(BotNav*);
// The map's solid boxes changed (Object Manager map edits): rebuild the grid on a later use, at
// most once every BOT_NAV_REBUILD_SECONDS (the old grid serves until then)
#define BOT_NAV_REBUILD_SECONDS 1.0f
void bot_nav_invalidate(Game*);
int  bot_nav_node_count(const BotNav*);
int  bot_nav_find_path(Game*, vec3 from, vec3 to, BotPath *out); // 1 = a route (maybe partial)
int  bot_nav_random_point(Game*, vec3 *out);      // a walkable point of the largest area
int  bot_nav_random_point_from(Game*, const vec3 *from, vec3 *out); // ... of the area under `from`
int  bot_object_blocks_player(const Object*);     // player_do_map_collisions' solid objects
int  bot_hazard_at(const Game*, vec3 feet);       // inside a jump pad / kill volume
// Local queries over the grid's solid boxes (shared/src/bot_path.c's follower; the map scan
// of bots.c is the fallback without a grid). See bot_nav.c for the exact semantics.
void bot_nav_penalize(Game*, vec3 at, float radius, float ms); // route around a stuck spot for a while
int  bot_nav_sweep(Game*, vec3 feet, vec3 dir, float reach, float max_drop, float *low_top, float *end_y); // 0 clear, 1 low obstacle, 2 blocked, 3 edge
int  bot_nav_ground(Game*, vec3 p, float max_drop, float *ground_y);     // the floor under a point
float bot_nav_headroom(Game*, vec3 feet, float cap);                      // free height over the feet
int  bot_nav_on_grid(Game*, vec3 p);                                      // a node of this floor is within a cell
// The last word on a bot's move this frame, whatever chose it (walking, Attack's dodges, mimic;
// shared/src/bot_path.c): a move or a hop that would carry the body off a void edge (nothing to
// land on above deathY) is dropped, and a drift toward one (airborne or sliding) brakes.
void bot_path_guard(Game*, GameBot*, const Player *self, float look_yaw, int *move, unsigned char *jump);

// shared/src/bot_names.c
extern const char *const g_bot_name_colors[];
extern const int g_bot_name_colors_COUNT;
extern const char *const g_bot_name_nouns[];
extern const int g_bot_name_nouns_COUNT;
extern const char *const g_bot_name_separators[];
extern const int g_bot_name_separators_COUNT;
extern const char *const g_bot_name_handles[];
extern const int g_bot_name_handles_COUNT;
