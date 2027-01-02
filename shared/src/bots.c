// Krunker v7.1.4 bot players (shared/include/bots.h): BotManager / Bot (src/data/bots.js), the
// NextBot manager and AI (server/NextBotManager.ts, bot/nextbot/*), the dev console's bot_*
// option parsing (server/index.ts) and names.js. Runs on the authority only.
//
// Intentional differences from v7.1.4 (also in doc/console.md):
// - Identity: v7 bots added by bot_add get level 0 and no clan; here every bot rolls a
//   setupLocal-style identity (level, clan tag over level 25, featured / premium chance,
//   cosmeticRarity by level) unless level= / clan= / ... are given, and both managers default
//   to randomCosmetics (v7's tfue default "Gnomies" with store items 3168 / 2428, which do not
//   exist in the v3.1.1 store, would be a nameless naked bot).
// - Cosmetics: v7 fills every slot with a uniform pick under the rarity cap; here each slot is
//   worn with a per-slot chance and lower rarities are likelier, so lobbies look like players.
// - Class: v7 re-rolls an unforced class on every respawn; here a bot keeps its class and
//   switches with a 10% chance per respawn. class= implies forceClass.
// - Bots survive round / map changes (v7 game.init runs bots.reset(), which removes every
//   non-persistent bot); bot_kick removes them.
// - Navigation: v7's generated nav areas are replaced by KrunkNative's own walkable grid
//   (shared/src/bot_nav.c: A* with jump / drop links) and follower (shared/src/bot_path.c:
//   lookahead, body sweeps against the map, ledge and player avoidance, replan-on-block stuck
//   handling, the void-edge guard). The NextBot state machine (Idle / Hunt / Attack / Hide,
//   profile reaction / aim focus / dodge / chase timeout / retreat) is the same; Hunt roams
//   between random walkable points, spawn points and the last known enemy positions.
// - Objectives (KrunkNative addition, shared/src/bot_objective.c): v7's NextBot only roams and
//   fights; here Hunt walks the mode's objective (flags, hills, zones, tags, sites: state
//   Objective) with team roles by rank, and a carrier / a holder keeps to it while fighting.
// - Slide hopping (shared/src/bot_move.c): slideHop is off by default (slideHop=on turns it on);
//   when enabled, the hop is simulated and
//   swept against the map first (no hops into ceilings / walls, off ledges or past route corners),
//   fired on the first frame after a landing that can jump, and every landing slides. AI jumps
//   (ledges, dodges, randomJump) are refused under a ceiling they would hit. Hopping is a per-bot
//   skill (none / learning / clean) from the personality seed, correlated with difficulty.
// - Perception / combat (shared/src/bot_sense.c): known threats with last known positions,
//   peripheral vision, hearing (gunfire, footsteps), a search of where a lost target went until
//   its memory expires (v7 KNOWN_THREAT_FORGET_MS), aim error that decays while locked on,
//   target leading and recoil-aware bursts. v7's chase timeout (2-4 s) is replaced by the memory.
// - Parsed but without effect natively: voiceChat (no clip), noRecoil, spreadMlt, rangeMlt
//   (only the AI's engage range), scoreOnDeath, head / pet / shoes / wrist (no such v3.1.1 slots).
#include <bots.h>
#include <bot_policy.h>
#include <ks_game.h> // ks_player_allows: skip Attack while a map script locks shooting / melee
#include <player_anim.h> // the "uai" of a spawn's onPlayerSpawn after its SPAWN
#include <prop_hunt.h> // Prop Hunt: a bot prop's disguise after its SPAWN
#include <bot_objective.h>
#include <bot_path.h>
#include <ai.h>
#include <flavor_rules.h> // flavor_class_allowed: Krunker Strike bots play its classes
#include <pcg_basic.h>
#include <ctype.h>
#include <time.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <strings.h>

#define BOT_PI 3.14159265358979323846f
#define BOT_TWO_PI (BOT_PI * 2.0f)
#define BOT_HALF_PI (BOT_PI * 0.5f)

// bot/nextbot/krunkerConfig.ts / states.ts / body.ts
#define NB_TARGET_REACHED_DISTANCE 56.0f
#define NB_MAX_AWARENESS_DISTANCE 5000.0f
#define NB_VISION_FOV_HALF (BOT_PI / 4.0f)  // VISION_DEFAULT_FOV_DEGREES 90
#define NB_VISION_SCAN_MS 100.0f           // VISION_SCAN_INTERVAL_MS 60 (LOS rays: 100 here)
#define NB_ATTACK_YAW_TOLERANCE 0.45f
#define NB_RETREAT_HEALTH_FRACTION 0.3f
#define NB_RETREAT_DURATION_MS 2500.0f
#define BOT_LOF_CONE_MAX 0.03f             // the line-of-fire gate's widest cone (radians, per axis; ~1.7 degrees)
#define NB_COMBAT_RANGE 350.0f
#define NB_HYSTERESIS_RANGE 100.0f
#define NB_DODGE_RANGE 600.0f
#define NB_ENGAGED_FACE_TOLERANCE 0.6f
#define NB_DODGE_HOLD_MIN_MS 600
#define NB_DODGE_HOLD_MAX_MS 1300
#define NB_JUMP_CHANCE 33
#define NB_ATTACK_CHASE_BASE_MS 2000.0f
#define NB_ATTACK_CHASE_AGGRO_MS 2000.0f
#define NB_ATTACK_CHASE_CROUCH_MS 1000.0f
#define NB_ATTACK_DROP_IGNORE_MS 1000.0f
#define NB_AIM_OFFSET_INTERVAL_MS 350.0f
#define NB_AIM_OFFSET_MAX_RAD 0.12f
#define NB_CLOSE_STOP_DISTANCE 45.0f
#define NB_TURN_RATE 0.012f
#define NB_PATH_TURN_RATE 0.004f

// bot_probe (Attack's dodge / back-off checks; the walking itself is shared/src/bot_path.c's)
#define BOT_PROBE_LENGTH 16.0f
#define BOT_KNEE 2.5f
#define BOT_JUMP_CLEAR 9.5f
#define BOT_GROUND_DROP 45.0f

// KrunkNative move codes (Input.move_dir, ui_controls.c): 0 forward, 2 right, 4 back, 6 left
#define MOVE_NONE (-1)
#define MOVE_FORWARD 0
#define MOVE_RIGHT 2
#define MOVE_BACK 4
#define MOVE_LEFT 6

// setupLocal clans (NextBotManager's ASCII "THIC" for the full-width one)
static const char *const k_bot_clans[] = {"StaZ", "X", "EMPY", "Sour", "KRM1", "SHOT", "HIZ", "RGB", "HALO", "GLXY", "SWEL", "Oras", "PNTM", "THIC"};
static const int k_setup_local_classes[] = {0, 2, 6, 13}; // setupLocal vA747

// ---------------------------------------------------------------- random

static double bot_rand(void) { return ldexp((double) pcg32_random(), -32); }

static int bot_rand_int(const int lo, const int hi) { // UTILS.randInt (inclusive)
    if (hi <= lo) return lo;
    return lo + (int) pcg32_boundedrand((uint32_t) (hi - lo + 1));
}

static float bot_rand_float(const float lo, const float hi) { return lo + (hi - lo) * (float) bot_rand(); }

static int bot_chance(const double p) { return bot_rand() < p; }

// ---------------------------------------------------------------- math

static float bot_angle_delta(const float from, const float to) { return atan2f(sinf(to - from), cosf(to - from)); }

static float bot_d3d(const vec3 a, const vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return sqrtf(x * x + y * y + z * z);
}

static float bot_d2d(const vec3 a, const vec3 b) { return kn_hypotf_inline(a.x - b.x, a.z - b.z); }

// UTILS.getDrs(target, self, yOff): [yaw, pitch] from self to target
static void bot_drs(const vec3 target, const vec3 self, const float y_off, float *yaw, float *pitch) {
    const double p = self.x - target.x, q = self.y + y_off - target.y, u = self.z - target.z;
    *pitch = (float) -atan2(q, sqrt(p * p + u * u));
    *yaw = (float) -atan2(-p, u);
}

static vec3 bot_eye(const Player *p) {
    return (vec3) {p->position.x, p->position.y + p->height - game_constants.camera_height, p->position.z};
}

static vec3 bot_forward(const float yaw) { return (vec3) {-sinf(yaw), 0.0f, -cosf(yaw)}; }

// The move code that walks toward world yaw `move_yaw` while looking at `look_yaw`.
static int bot_move_code(const float look_yaw, const float move_yaw) {
    const float rel = bot_angle_delta(look_yaw, move_yaw);
    int k = (int) lroundf(-rel / (BOT_PI / 4.0f));
    return ((k % 8) + 8) % 8;
}

static float bot_wrap(const float a) {
    float r = fmodf(a, BOT_TWO_PI);
    if (r < 0.0f) r += BOT_TWO_PI;
    return r;
}

// ---------------------------------------------------------------- names

static void bot_name_candidate(char *out, const size_t size) {
    // names.js generateName: f2117(1, 100) >= 20 -> a handle, else colour + separator + noun
    if (bot_rand_int(1, 100) >= 20) {
        snprintf(out, size, "%s", g_bot_name_handles[bot_rand_int(0, g_bot_name_handles_COUNT - 1)]);
        return;
    }
    snprintf(out, size, "%s%s%s", g_bot_name_colors[bot_rand_int(0, g_bot_name_colors_COUNT - 1)],
             g_bot_name_separators[bot_rand_int(0, g_bot_name_separators_COUNT - 1)], g_bot_name_nouns[bot_rand_int(0, g_bot_name_nouns_COUNT - 1)]);
}

void bot_generate_name(char *out, const size_t size) { bot_name_candidate(out, size); }

static int bot_name_taken(const Game *game, const char *name) {
    for (size_t i = 0; i < game->player_count; i++) {
        if (game->players[i] && !strcasecmp(game->players[i]->name, name)) return 1;
    }
    for (int i = 0; game->bots && i < game->bots->count; i++) {
        if (!strcasecmp(game->bots->list[i].name, name)) return 1;
    }
    return 0;
}

// A name nobody in the lobby has (two "Gobsmacked" would give the bots away).
static void bot_unique_name(const Game *game, char *out, const size_t size) {
    for (int tries = 0; tries < 12; tries++) {
        bot_name_candidate(out, size);
        if (!bot_name_taken(game, out)) return;
    }
    char base[PLAYER_NAME_SIZE];
    snprintf(base, sizeof(base), "%s", out);
    for (int n = 2; n < 100; n++) {
        snprintf(out, size, "%.*s%d", (int) (size - 4), base, n);
        if (!bot_name_taken(game, out)) return;
    }
}

// ---------------------------------------------------------------- store (assets/skins.json)

typedef struct {
    int index, type, weapon, rarity;
} BotItem;

static BotItem *g_items;
static int g_item_count;
static int g_items_loaded;

static void bot_items_load(void) {
    if (g_items_loaded) return;
    g_items_loaded = 1;
    char *path = concat(assets_path(), "skins.json");
    unsigned char *buffer = NULL;
    size_t length = 0;
    if (!path || read_file(path, &buffer, &length)) {
        fprintf(stderr, "bots: cannot read %s (bots wear no store items)\n", path ? path : "skins.json");
        free(path);
        return;
    }
    free(path);
    cJSON *json = cJSON_ParseWithLength((const char *) buffer, length);
    free(buffer);
    if (!cJSON_IsArray(json)) {
        cJSON_Delete(json);
        return;
    }
    const int n = cJSON_GetArraySize(json);
    g_items = calloc((size_t) (n > 0 ? n : 1), sizeof(BotItem));
    if (!g_items) {
        cJSON_Delete(json);
        return;
    }
    int index = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, json) {
        const cJSON *type = cJSON_GetObjectItemCaseSensitive(item, "type");
        const cJSON *weapon = cJSON_GetObjectItemCaseSensitive(item, "weapon");
        const cJSON *rarity = cJSON_GetObjectItemCaseSensitive(item, "rarity");
        g_items[g_item_count++] = (BotItem) {
            .index = index++,
            .type = cJSON_IsNumber(type) ? type->valueint : 0,
            .weapon = cJSON_IsNumber(weapon) ? weapon->valueint : 0,
            .rarity = cJSON_IsNumber(rarity) ? rarity->valueint : 0,
        };
    }
    cJSON_Delete(json);
#ifdef __GLIBC__
    // skins.json expands to ~20 MB of transient cJSON nodes; return freed arena pages to the OS.
    malloc_trim(0);
#endif
}

// f2112(weapon, type, classIndex, rarity): a store index of `type` (0 = a weapon skin for
// `weapon` = weapon id + 1) with rarity <= max_rarity (-1 = any), -1 when none. Lower rarities
// are likelier (KrunkNative weighting; v7 picks uniformly).
static int bot_pick_item(const int type, const int weapon, const int max_rarity) {
    static const double k_weight[7] = {10.0, 8.0, 6.0, 4.0, 2.5, 1.2, 0.6};
    bot_items_load();
    double total = 0.0;
    for (int i = 0; i < g_item_count; i++) {
        const BotItem *it = &g_items[i];
        if (it->type != type || (type == 0 && it->weapon != weapon) || (max_rarity >= 0 && it->rarity > max_rarity)) continue;
        total += k_weight[it->rarity < 0 ? 0 : it->rarity > 6 ? 6 : it->rarity];
    }
    if (total <= 0.0) return -1;
    double pick = bot_rand() * total;
    for (int i = 0; i < g_item_count; i++) {
        const BotItem *it = &g_items[i];
        if (it->type != type || (type == 0 && it->weapon != weapon) || (max_rarity >= 0 && it->rarity > max_rarity)) continue;
        pick -= k_weight[it->rarity < 0 ? 0 : it->rarity > 6 ? 6 : it->rarity];
        if (pick <= 0.0) return it->index;
    }
    return -1;
}

// ---------------------------------------------------------------- option keys

typedef enum { KT_BOOL, KT_NUM, KT_STR, KT_DIFF } BotKeyType;
typedef enum { KW_CFG, KW_SPAWN, KW_AUTORESPAWN, KW_TFUE, KW_IGNORE } BotKeyWhere;
typedef enum { KC_U8, KC_F32, KC_I32, KC_STR } BotKeyC;

typedef struct {
    const char *name;
    BotKeyType type;
    BotKeyWhere where;
    BotKeyC c;
    size_t offset;
    size_t size;
} BotKey;

#define K_CB(n, f) {n, KT_BOOL, KW_CFG, KC_U8, offsetof(BotConfig, f), 0}
#define K_CF(n, f) {n, KT_NUM, KW_CFG, KC_F32, offsetof(BotConfig, f), 0}
#define K_CI(n, f) {n, KT_NUM, KW_CFG, KC_I32, offsetof(BotConfig, f), 0}
#define K_SI(n, f) {n, KT_NUM, KW_SPAWN, KC_I32, offsetof(BotSpawnOptions, f), 0}
#define K_SB(n, f) {n, KT_BOOL, KW_SPAWN, KC_I32, offsetof(BotSpawnOptions, f), 0}
#define K_IGN(n) {n, KT_NUM, KW_IGNORE, KC_I32, 0, 0}

// server/index.ts BOT_CONFIG_TYPES (+ NextBot's retreat). body is store type 2, back type 14,
// head type 15 (v7.1.4 slots, WP-F).
static const BotKey k_keys[] = {
    K_CF("accuracy", accuracy),
    K_CB("attackTarget", attack_target),
    {"autoRespawn", KT_BOOL, KW_AUTORESPAWN, KC_U8, 0, 0},
    K_SI("back", back),
    K_SI("body", body),
    K_CB("canRespawn", can_respawn),
    K_SI("class", class_index),
    {"clan", KT_STR, KW_CFG, KC_STR, offsetof(BotConfig, clan), sizeof(((BotConfig *) 0)->clan)},
    K_CI("cosmeticRarity", cosmetic_rarity),
    {"difficulty", KT_DIFF, KW_CFG, KC_F32, offsetof(BotConfig, difficulty), 0},
    K_CF("dmgMlt", dmg_mlt),
    K_SI("dye", dye),
    K_SI("face", face),
    K_CB("featured", featured),
    K_CB("followTarget", follow_target),
    K_SB("forceClass", force_class),
    K_CB("forceCrouch", force_crouch),
    K_CB("godMode", god_mode),
    K_SI("hairColor", hair_color),
    K_SI("hat", hat),
    K_SI("head", head),
    K_CF("healthMlt", health_mlt),
    K_CB("joinMessage", join_message),
    K_CB("leaveMessage", leave_message),
    K_CI("level", level),
    K_SI("lives", lives),
    K_SI("melee", melee),
    K_CB("mimicTarget", mimic_target),
    {"name", KT_STR, KW_SPAWN, KC_STR, offsetof(BotSpawnOptions, name), sizeof(((BotSpawnOptions *) 0)->name)},
    K_CB("noRecoil", no_recoil),
    K_CB("nodNo", nod_no),
    K_CB("nodYes", nod_yes),
    K_SI("pet", pet),
    K_CI("premium", premium),
    K_SB("persistent", persistent),
    K_SI("primSkin", prim_skin),
    K_CB("randomCosmetics", random_cosmetics),
    K_CB("randomJump", random_jump),
    K_CF("rangeMlt", range_mlt),
    K_CB("removeOnDeath", remove_on_death),
    K_CB("retreat", retreat),
    K_CB("roam", roam),
    K_CB("scoreOnDeath", score_on_death),
    K_SI("secondary", secondary),
    K_SI("shoes", shoes),
    K_SI("skinColor", skin_color),
    K_CB("slideHop", slide_hop),
    K_CF("speedMlt", speed_mlt),
    K_CF("spreadMlt", spread_mlt),
    K_CB("targetBots", target_bots),
    K_CF("targetDistance", target_distance),
    K_CB("targetTeam", target_team),
    K_SI("team", team),
    {"tfue", KT_BOOL, KW_TFUE, KC_U8, 0, 0},
    K_CB("usePathing", use_pathing), // v10.0.2 (KrunkNative: also a bot_config key)
    K_CB("useSpawnDelay", use_spawn_delay),
    K_CB("voiceChat", voice_chat),
    K_SI("waist", waist),
    K_CB("watchTarget", watch_target),
    K_SI("wrist", wrist),
    K_CF("aimDistErr", aim_dist_err),
    K_CF("aimLatencyMs", aim_latency_ms),
    K_CF("aimOvershoot", aim_overshoot),
    K_CF("aimPitchRate", aim_pitch_rate),
};
#define BOT_KEY_COUNT ((int) (sizeof(k_keys) / sizeof(k_keys[0])))
_Static_assert(sizeof(k_keys) / sizeof(k_keys[0]) <= 64, "BotAssignments.set has one bit per key");

// BOT_CONFIG_ALIASES (keys: lowercase without - and _)
static const char *const k_aliases[][2] = {
    {"bhop", "slideHop"},       {"cosmetic", "randomCosmetics"}, {"cosmetics", "randomCosmetics"}, {"crouch", "forceCrouch"},
    {"damage", "dmgMlt"},       {"diff", "difficulty"},          {"skill", "difficulty"},          {"follow", "followTarget"},
    {"god", "godMode"},         {"hp", "healthMlt"},             {"jump", "randomJump"},           {"mimic", "mimicTarget"},
    {"recoil", "noRecoil"},     {"respawn", "canRespawn"},       {"skin", "primSkin"},             {"stick", "persistent"},
    {"targetplayers", "targetTeam"}, {"target", "targetTeam"},   {"targetbots", "targetBots"},     {"watch", "watchTarget"},
};

static int bot_key_index(const char *name) {
    for (int i = 0; i < BOT_KEY_COUNT; i++) {
        if (!strcmp(k_keys[i].name, name)) return i;
    }
    return -1;
}

// canonicalBotConfigKey
static int bot_canonical_key(const char *raw) {
    char compact[64];
    size_t n = 0;
    for (const char *p = raw; *p && n + 1 < sizeof(compact); p++) {
        if (*p != '-' && *p != '_') compact[n++] = (char) tolower((unsigned char) *p);
    }
    compact[n] = 0;
    for (int i = 0; i < BOT_KEY_COUNT; i++) {
        if (!strcasecmp(k_keys[i].name, raw) || !strcasecmp(k_keys[i].name, compact)) return i;
    }
    for (size_t i = 0; i < sizeof(k_aliases) / sizeof(k_aliases[0]); i++) {
        if (!strcmp(k_aliases[i][0], compact)) return bot_key_index(k_aliases[i][1]);
    }
    return -1;
}

static int bot_parse_bool(const char *raw, int *out) {
    static const char *const yes[] = {"on", "1", "true", "yes", "y", "enable", "enabled"};
    static const char *const no[] = {"off", "0", "false", "no", "n", "disable", "disabled"};
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++) {
        if (!strcasecmp(raw, yes[i])) return *out = 1, 1;
        if (!strcasecmp(raw, no[i])) return *out = 0, 1;
    }
    return 0;
}

// Number(raw) finite ("" is 0 in JS)
static int bot_parse_number(const char *raw, double *out) {
    while (isspace((unsigned char) *raw)) raw++;
    if (!*raw) return *out = 0.0, 1;
    char *end = NULL;
    const double v = strtod(raw, &end);
    while (end && isspace((unsigned char) *end)) end++;
    if (!end || *end || !isfinite(v)) return 0;
    *out = v;
    return 1;
}

int bot_parse_difficulty(const char *raw, float *out) {
    if (!raw) return 0;
    static const struct { const char *name; float value; } k_presets[] = {
        {"easy", BOT_DIFFICULTY_EASY}, {"normal", BOT_DIFFICULTY_NORMAL}, {"hard", BOT_DIFFICULTY_HARD}, {"max", BOT_DIFFICULTY_MAX},
    };
    for (size_t i = 0; i < sizeof(k_presets) / sizeof(k_presets[0]); i++) {
        if (!strcasecmp(raw, k_presets[i].name)) return *out = k_presets[i].value, 1;
    }
    double v;
    if (!bot_parse_number(raw, &v) || !(v > 0.0)) return 0;
    *out = (float) v;
    return 1;
}

static void bot_spawn_options_none(BotSpawnOptions *o) {
    memset(o, 0, sizeof(*o));
    o->class_index = o->secondary = o->team = o->lives = o->persistent = o->force_class = -1;
    o->prim_skin = o->hat = o->body = o->waist = o->face = o->dye = o->melee = o->skin_color = o->hair_color = -1;
    o->head = o->back = o->shoes = o->pet = o->wrist = -1;
}

static void bot_assignments_init(BotAssignments *a) {
    memset(a, 0, sizeof(*a));
    bot_spawn_options_none(&a->spawn);
}

static void bot_key_store(BotAssignments *a, const int key, const double number, const char *text) {
    const BotKey *k = &k_keys[key];
    a->set |= 1ull << key;
    if (k->where == KW_IGNORE || k->where == KW_AUTORESPAWN || k->where == KW_TFUE) {
        if (k->where == KW_AUTORESPAWN) a->config.can_respawn = (unsigned char) (number != 0.0);
        if (k->where == KW_TFUE && number != 0.0) {
            a->config.dmg_mlt = 0.01f; // sandbox spawnBot: {name: "Bot", dmgMlt: 0.01}
            a->set |= 1ull << bot_key_index("dmgMlt");
        }
        return;
    }
    unsigned char *base = k->where == KW_CFG ? (unsigned char *) &a->config : (unsigned char *) &a->spawn;
    switch (k->c) {
        case KC_U8: base[k->offset] = (unsigned char) (number != 0.0); break;
        case KC_F32: *(float *) (base + k->offset) = (float) number; break;
        case KC_I32: *(int *) (base + k->offset) = (int) number; break;
        case KC_STR: snprintf((char *) (base + k->offset), k->size, "%s", text ? text : ""); break;
    }
}

// parseBotConfigAssignments (+ the devConsole keywords tfue / autoRespawn / noAutoRespawn /
// useSpawnDelay). The first error is kept in out->error.
void bot_parse_assignments(const int argc, char **argv, BotAssignments *out) {
    bot_assignments_init(out);
    for (int i = 0; i < argc; i++) {
        const char *token = argv[i];
        if (!token || !*token) continue;
        const char *eq = strchr(token, '=');
        if (!eq) {
            double n;
            if (!out->count && bot_parse_number(token, &n) && n == floor(n) && n > 0.0) {
                out->count = n > GAME_BOTS_MAX ? GAME_BOTS_MAX : (int) n; // Math.min(32, count)
                continue;
            }
            if (!strcasecmp(token, "tfue")) { bot_key_store(out, bot_key_index("tfue"), 1.0, NULL); continue; }
            if (!strcasecmp(token, "autorespawn")) { bot_key_store(out, bot_key_index("autoRespawn"), 1.0, NULL); continue; }
            if (!strcasecmp(token, "noautorespawn")) { bot_key_store(out, bot_key_index("autoRespawn"), 0.0, NULL); continue; }
            if (!strcasecmp(token, "usespawndelay")) { bot_key_store(out, bot_key_index("useSpawnDelay"), 1.0, NULL); continue; }
            if (!out->error[0]) snprintf(out->error, sizeof(out->error), "Expected key=value, got '%s'", token);
            continue;
        }
        char key[64];
        snprintf(key, sizeof(key), "%.*s", (int) (eq - token), token);
        const char *value = eq + 1;
        // rawKey / rawValue .trim()
        char *k = key;
        while (isspace((unsigned char) *k)) k++;
        for (size_t n = strlen(k); n && isspace((unsigned char) k[n - 1]); n--) k[n - 1] = 0;
        while (isspace((unsigned char) *value)) value++;
        const int index = bot_canonical_key(k);
        if (index < 0) {
            if (!out->error[0]) snprintf(out->error, sizeof(out->error), "Unknown bot option '%s'", k);
            continue;
        }
        const BotKey *def = &k_keys[index];
        double number = 0.0;
        int ok = 1;
        if (def->type == KT_BOOL) {
            int b = 0;
            ok = bot_parse_bool(value, &b);
            number = b;
        } else if (def->type == KT_DIFF) {
            float d = 0.0f;
            ok = bot_parse_difficulty(value, &d);
            number = d;
        } else if (def->type == KT_NUM) {
            ok = bot_parse_number(value, &number);
        }
        if (!ok) {
            static const char *const type_names[] = {"boolean", "number", "string", "difficulty"};
            if (!out->error[0]) snprintf(out->error, sizeof(out->error), "Invalid %s for '%s'", type_names[def->type], def->name);
            continue;
        }
        bot_key_store(out, index, number, value);
    }
}

// String(value) of a JS number
static void bot_js_number(char *out, const size_t size, const double v) {
    if (v == floor(v) && fabs(v) < 1e15) snprintf(out, size, "%lld", (long long) v);
    else snprintf(out, size, "%.6g", v);
}

static void bot_key_value(const BotAssignments *a, const int key, char *out, const size_t size) {
    const BotKey *k = &k_keys[key];
    if (k->where == KW_AUTORESPAWN) { snprintf(out, size, "%s", a->config.can_respawn ? "true" : "false"); return; }
    if (k->where == KW_TFUE) { snprintf(out, size, "%s", a->config.dmg_mlt > 0.0f && a->config.dmg_mlt <= 0.011f ? "true" : "false"); return; }
    if (k->where == KW_IGNORE) { snprintf(out, size, "-1"); return; }
    const unsigned char *base = k->where == KW_CFG ? (const unsigned char *) &a->config : (const unsigned char *) &a->spawn;
    switch (k->c) {
        case KC_U8: snprintf(out, size, "%s", base[k->offset] ? "true" : "false"); break;
        case KC_F32: bot_js_number(out, size, *(const float *) (base + k->offset)); break;
        case KC_I32:
            if (k->type == KT_BOOL) snprintf(out, size, "%s", *(const int *) (base + k->offset) > 0 ? "true" : "false");
            else if (k->offset == offsetof(BotConfig, cosmetic_rarity) && k->where == KW_CFG && *(const int *) (base + k->offset) < 0) snprintf(out, size, "undefined");
            else bot_js_number(out, size, *(const int *) (base + k->offset));
            break;
        case KC_STR: {
            const char *s = (const char *) (base + k->offset);
            snprintf(out, size, "%s", s[0] ? s : (k->offset == offsetof(BotConfig, clan) && k->where == KW_CFG ? "0" : ""));
            break;
        }
    }
}

// describeBotConfig: "key=value ..." sorted by key, "defaults" when empty. all = every config
// key (the manager's config object), else only the keys the assignments set.
void bot_describe_config(const BotAssignments *a, const int all, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    for (int i = 0; i < BOT_KEY_COUNT && len < size; i++) {
        const BotKey *k = &k_keys[i];
        if (all ? k->where != KW_CFG : !(a->set & (1ull << i))) continue;
        char value[64];
        bot_key_value(a, i, value, sizeof(value));
        len += (size_t) snprintf(out + len, size - len, "%s%s=%s", len ? " " : "", k->name, value);
    }
    if (!out[0]) snprintf(out, size, "defaults");
}

// botDifficultyConfig(value)
void bot_difficulty_assignments(const float value, BotAssignments *out) {
    bot_assignments_init(out);
    float accuracy = 25.0f, distance = 1200.0f;
    float difficulty = value;
    if (value >= BOT_DIFFICULTY_MAX) {
        difficulty = BOT_DIFFICULTY_MAX;
        accuracy = 100.0f;
        distance = 5000.0f;
        out->config.follow_target = 1;
        out->config.watch_target = 0;
        out->set |= (1ull << bot_key_index("followTarget")) | (1ull << bot_key_index("watchTarget"));
    } else if (value >= BOT_DIFFICULTY_HARD) {
        accuracy = 85.0f;
        distance = 1800.0f;
    } else if (value >= BOT_DIFFICULTY_NORMAL) {
        accuracy = 50.0f;
    }
    out->config.difficulty = difficulty;
    out->config.accuracy = accuracy;
    out->config.attack_target = 1;
    out->config.target_distance = distance;
    out->set |= (1ull << bot_key_index("difficulty")) | (1ull << bot_key_index("accuracy")) | (1ull << bot_key_index("attackTarget")) |
                (1ull << bot_key_index("targetDistance"));
}

// The config keys of `a` over `config`.
static void bot_apply_config(BotConfig *config, const BotAssignments *a) {
    for (int i = 0; i < BOT_KEY_COUNT; i++) {
        if (!(a->set & (1ull << i))) continue;
        const BotKey *k = &k_keys[i];
        if (k->where == KW_AUTORESPAWN) { config->can_respawn = a->config.can_respawn; continue; }
        if (k->where != KW_CFG) continue;
        memcpy((unsigned char *) config + k->offset, (const unsigned char *) &a->config + k->offset,
               k->c == KC_U8 ? 1 : k->c == KC_STR ? k->size : 4);
    }
    if (config->difficulty > BOT_DIFFICULTY_MAX) config->difficulty = BOT_DIFFICULTY_MAX;
    if (config->difficulty > 0.0f && config->difficulty < 0.05f) config->difficulty = 0.05f;
    config->accuracy = CLAMP(config->accuracy, 0.0f, 100.0f);
    config->target_distance = CLAMP(config->target_distance, 0.0f, NB_MAX_AWARENESS_DISTANCE);
    if (config->aim_latency_ms >= 0.0f) config->aim_latency_ms = CLAMP(config->aim_latency_ms, 0.0f, BOT_SENSE_AIM_LATENCY_MAX_MS);
    else config->aim_latency_ms = -1.0f;
    if (config->aim_overshoot >= 0.0f) config->aim_overshoot = CLAMP(config->aim_overshoot, 0.0f, BOT_SENSE_AIM_OVERSHOOT_MAX);
    else config->aim_overshoot = -1.0f;
    if (config->aim_pitch_rate >= 0.0f) config->aim_pitch_rate = CLAMP(config->aim_pitch_rate, BOT_SENSE_AIM_PITCH_RATE_MIN, BOT_SENSE_AIM_PITCH_RATE_MAX);
    else config->aim_pitch_rate = -1.0f;
    if (config->aim_dist_err >= 0.0f) config->aim_dist_err = CLAMP(config->aim_dist_err, 0.0f, BOT_SENSE_AIM_DIST_ERR_MAX);
    else config->aim_dist_err = -1.0f;
}

void bot_config_defaults(const BotType type, BotConfig *c) {
    memset(c, 0, sizeof(*c));
    c->attack_target = c->follow_target = c->roam = 1;
    c->can_respawn = c->use_spawn_delay = c->remove_on_death = 1;
    c->voice_chat = 1;
    c->dmg_mlt = c->speed_mlt = c->range_mlt = c->spread_mlt = c->health_mlt = 1.0f;
    c->aim_latency_ms = -1.0f;
    c->aim_overshoot = -1.0f;
    c->aim_pitch_rate = -1.0f;
    c->aim_dist_err = -1.0f;
    c->random_cosmetics = 1; // KrunkNative: both managers (v7 tfue: false)
    c->cosmetic_rarity = -1;
    if (type == BOT_TYPE_TFUE) { // BotManager.config
        c->watch_target = 1;
        c->difficulty = 1.0f;
        c->accuracy = 50.0f;
        c->target_distance = 1200.0f;
    } else { // NextBotManager.config (DEFAULT_AI_CONFIG + manager keys)
        c->watch_target = 0;
        c->retreat = 1;
        c->difficulty = BOT_DIFFICULTY_MAX;
        c->accuracy = 100.0f;
        c->target_distance = NB_MAX_AWARENESS_DISTANCE;
        c->slide_hop = 0; // KrunkNative: off by default, slideHop=on turns it on (bot_move.c)
    }
}

const char *bot_type_name(const BotType type) { return type == BOT_TYPE_TFUE ? "tfue" : "nextbot"; }

int bot_parse_type(const char *raw, BotType *out) {
    if (!raw) return 0;
    char v[16];
    size_t n = 0;
    while (isspace((unsigned char) *raw)) raw++;
    for (; *raw && n + 1 < sizeof(v); raw++) v[n++] = (char) tolower((unsigned char) *raw);
    while (n && isspace((unsigned char) v[n - 1])) n--;
    v[n] = 0;
    if (!strcmp(v, "next") || !strcmp(v, "nextbot") || !strcmp(v, "nextbots")) return *out = BOT_TYPE_NEXTBOT, 1;
    if (!strcmp(v, "tfue") || !strcmp(v, "legacy") || !strcmp(v, "old")) return *out = BOT_TYPE_TFUE, 1;
    return 0;
}

const char *bot_state_name(const BotState state) {
    switch (state) {
        case BOT_STATE_HUNT: return "Hunt";
        case BOT_STATE_ATTACK: return "Attack";
        case BOT_STATE_HIDE: return "Hide";
        case BOT_STATE_OBJECTIVE: return "Objective";
        default: return "Idle";
    }
}

// ---------------------------------------------------------------- manager

GameBots *game_bots(Game *game) {
    if (!game) return NULL;
    if (!game->bots) {
        game->bots = calloc(1, sizeof(GameBots));
        if (!game->bots) return NULL;
        game->bots->next_id = 1;
        game->bots->type = BOT_TYPE_NEXTBOT;
        game->bots->mimic_uid = -1;
        bot_config_defaults(BOT_TYPE_NEXTBOT, &game->bots->config[BOT_TYPE_NEXTBOT]);
        bot_config_defaults(BOT_TYPE_TFUE, &game->bots->config[BOT_TYPE_TFUE]);
        game->bots->quota_grace = BOT_QUOTA_GRACE_MS;
        game->bots->utc_hour_override = -1;
        game->bots->match_anchor = BOT_DIFFICULTY_NORMAL;
    }
    return game->bots;
}

int game_bots_count(const Game *game) { return game && game->bots ? game->bots->count : 0; }

GameBot *game_bot_of(Game *game, const Player *player) {
    if (!game || !game->bots || !player) return NULL;
    for (int i = 0; i < game->bots->count; i++) {
        if (game->bots->list[i].player == player) return &game->bots->list[i];
    }
    return NULL;
}

int game_player_is_bot(const Game *game, const Player *player) { return player && player->is_bot && game; }

static int bot_alloc_uid(Game *game) {
    if (game->hooks.alloc_uid) return game->hooks.alloc_uid(game);
    GameBots *bots = game->bots;
    int uid = bots->next_uid > GAME_BOT_UID_BASE ? bots->next_uid : GAME_BOT_UID_BASE;
    for (size_t i = 0; i < game->player_count; i++) {
        if (game->players[i] && game->players[i]->uid >= uid) uid = game->players[i]->uid + 1;
    }
    for (int i = 0; i < bots->count; i++) {
        if (bots->list[i].uid >= uid) uid = bots->list[i].uid + 1;
    }
    bots->next_uid = uid + 1;
    return uid;
}

static int bot_class_allowed(const Game *game, const int index) {
    // NextBotManager.isBotClassAllowed: no Rocketeer (7). KrunkNative: no Runner (9, knife only) either,
    // nor v7.1.4's hidden Survivor (14: its Build Tool never fires outside build modes, WP-B).
    // KrunkNative's Nettspend is open to bots like everyone else.
    // Krunker Strike: only its own classes (flavor_rules.h; base: every class)
    return index >= 0 && (size_t) index < game->class_count && index != 7 && index != 9 && index != CLASS_ID_SURVIVOR &&
           game->classes[index].loadout && flavor_class_allowed(index);
}

static int bot_random_class(const Game *game) {
    int allowed[32], n = 0;
    for (size_t i = 0; i < game->class_count && n < 32; i++) {
        if (bot_class_allowed(game, (int) i)) allowed[n++] = (int) i;
    }
    return n ? allowed[bot_rand_int(0, n - 1)] : 0;
}

// Select Secondary: the Pistol most of the time, else another secondary weapon.
static int bot_random_secondary(const Game *game) {
    int list[32], n = 0;
    for (size_t i = 0; i < game->weapon_count && n < 32; i++) {
        const Weapon *w = game->weapons[i];
        // KrunkNative weapons too (the Money Spread); never the KN tools
        if (w && w->secondary && !w->melee && !w->kn_tool && !w->kn_physgun && (int) i != WEAPON_ID_PISTOL) list[n++] = (int) i;
    }
    if (!n || bot_chance(0.55)) return WEAPON_ID_PISTOL;
    return list[bot_rand_int(0, n - 1)];
}

static void bot_roll_weapon_skins(const Game *game, GameBot *bot) {
    const int cap = bot->config.cosmetic_rarity;
    const ClassConfig *class_config = bot->class_index >= 0 && (size_t) bot->class_index < game->class_count ? &game->classes[bot->class_index] : NULL;
    const int primary = class_config && class_config->loadout ? class_config->loadout[0] : -1;
    bot->skins = PLAYER_SKINS_NONE;
    if (!bot->config.random_cosmetics) {
        if (bot->options.prim_skin >= 0) bot->skins.primary = bot->options.prim_skin;
        if (bot->options.melee >= 0) bot->skins.melee = bot->options.melee;
        return;
    }
    if (primary >= 0 && bot_chance(0.7)) bot->skins.primary = bot_pick_item(0, primary + 1, cap);
    if (class_config && class_config->secondary && bot->secondary_index >= 0 && bot_chance(0.4)) bot->skins.secondary = bot_pick_item(0, bot->secondary_index + 1, cap);
    if (bot_chance(0.35)) bot->skins.melee = bot_pick_item(3, 0, cap);
    if (bot->options.prim_skin >= 0) bot->skins.primary = bot->options.prim_skin;
    if (bot->options.melee >= 0) bot->skins.melee = bot->options.melee;
}

static void bot_roll_cosmetics(GameBot *bot) {
    const int cap = bot->config.cosmetic_rarity;
    PlayerCosmetics c = PLAYER_COSMETICS_NONE;
    PlayerCosmeticsV7 v7 = PLAYER_COSMETICS_V7_NONE;
    if (bot->config.random_cosmetics) {
        // v7.1.4 NextBot.randomizeCosmetics rolls every slot; KrunkNative keeps its per-slot chances
        // (a bot wearing all 11 slots looks nothing like a public lobby) and only one of hat / head
        // and body / back, the non-premium rule.
        if (bot_chance(0.35)) c.hat = bot_pick_item(1, 0, cap);
        else if (bot_chance(0.35)) v7.head = bot_pick_item(15, 0, cap);
        if (bot_chance(0.2)) c.body = bot_pick_item(2, 0, cap);
        else if (bot_chance(0.25)) v7.back = bot_pick_item(14, 0, cap);
        if (bot_chance(0.15)) c.waist = bot_pick_item(6, 0, cap);
        if (bot_chance(0.12)) c.face = bot_pick_item(7, 0, cap);
        if (bot_chance(0.3)) c.dye = bot_pick_item(5, 0, cap);
        if (bot_chance(0.3)) v7.shoe = bot_pick_item(8, 0, cap);
        if (bot_chance(0.12)) v7.pet = bot_pick_item(9, 0, cap);
        if (bot_chance(0.3)) v7.player_card = bot_pick_item(16, 0, cap);
    }
    const BotSpawnOptions *o = &bot->options;
    if (o->hat >= 0) c.hat = o->hat;
    if (o->body >= 0) c.body = o->body;
    if (o->head >= 0) v7.head = o->head;
    if (o->back >= 0) v7.back = o->back;
    if (o->shoes >= 0) v7.shoe = o->shoes;
    if (o->pet >= 0) v7.pet = o->pet;
    if (o->wrist >= 0) v7.wrist = o->wrist;
    bot->cosmetics_v7 = v7;
    if (o->waist >= 0) c.waist = o->waist;
    if (o->face >= 0) c.face = o->face;
    if (o->dye >= 0) c.dye = o->dye;
    if (o->skin_color >= 0) c.skin_color = o->skin_color;
    if (o->hair_color >= 0) c.hair_color = o->hair_color;
    bot->cosmetics = c;
}

// The account the scoreboard / nametag shows (NextBot createAccount + setupLocal's roll).
static void bot_roll_identity(GameBot *bot, const BotAssignments *a) {
    const int level_set = a && (a->set & (1ull << bot_key_index("level")));
    int level = bot->config.level;
    if (!level_set || level <= 0) level = bot_chance(0.25) ? bot_rand_int(26, 60) : bot_rand_int(1, 25);
    bot->level = level;
    if (!(a && (a->set & (1ull << bot_key_index("cosmeticRarity")))) && bot->config.cosmetic_rarity < 0) bot->config.cosmetic_rarity = level > 25 ? 6 : 2;
    bot->featured = a && (a->set & (1ull << bot_key_index("featured"))) ? bot->config.featured : level >= 20 && bot_rand_float(0.0f, 100.0f) >= 80.0f;
    bot->premium = a && (a->set & (1ull << bot_key_index("premium"))) ? bot->config.premium : bot_rand_float(0.0f, 100.0f) >= 90.0f;
    if (a && (a->set & (1ull << bot_key_index("clan")))) snprintf(bot->clan, sizeof(bot->clan), "%s", strcmp(bot->config.clan, "0") ? bot->config.clan : "");
    else if (bot->config.clan[0]) memcpy(bot->clan, bot->config.clan, sizeof(bot->clan));
    else snprintf(bot->clan, sizeof(bot->clan), "%s", level > 25 ? k_bot_clans[bot_rand_int(0, (int) (sizeof(k_bot_clans) / sizeof(k_bot_clans[0])) - 1)] : "");
}

static void bot_random_socket_id(char *out) { // UTILS.randomString(12)
    static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 12; i++) out[i] = chars[bot_rand_int(0, (int) sizeof(chars) - 2)];
    out[12] = 0;
}

// ---------------------------------------------------------------- packets

static void bot_send_info(Game *game, const GameBot *bot, const int target) {
    NetPlayerInfoPacket info;
    memset(&info, 0, sizeof(info));
    info.uid = bot->uid;
    // Only expose synthetic bot account IDs and NET_PLAYER_INFO_BOT in modes where bots
    // are explicitly AIs (botsAsAI); otherwise use guest account_id 0 so human clients
    // cannot fingerprint bots by sequential GAME_BOT_ACCOUNT_BASE + bot->id values.
    const int ai_mode = game->mode && game->mode->config.bots_as_ai;
    info.account_id = ai_mode ? (GAME_BOT_ACCOUNT_BASE + bot->id) : 0;
    info.level = bot->level > 0 ? bot->level : 1;
    info.flags = (uint8_t) ((bot->premium ? NET_PLAYER_INFO_PREMIUM : 0) | (bot->featured ? NET_PLAYER_INFO_VERIFIED : 0) |
                            (ai_mode ? NET_PLAYER_INFO_BOT : 0));
    snprintf(info.clan, sizeof(info.clan), "%s", bot->clan);
    game_send(game, target, NET_PACKET_PLAYER_INFO, &info, sizeof(info));
}

void game_bots_send_infos(Game *game, const int uid) {
    if (!game || !game->bots) return;
    for (int i = 0; i < game->bots->count; i++) {
        if (game->bots->list[i].player) bot_send_info(game, &game->bots->list[i], uid);
    }
}

// What server_bin's net_send_spawn sends a connection: SKINS, then SPAWN (never is_you).
static void bot_broadcast_spawn(Game *game, const Player *p) {
    const NetSkinsPacket skins = {.uid = p->uid, .skins = p->skins};
    game_send(game, NET_TARGET_ALL, NET_PACKET_SKINS, &skins, sizeof(skins));
    NetSpawnPacket packet;
    memset(&packet, 0, sizeof(packet));
    packet.uid = p->uid;
    packet.active = p->active;
    packet.class_index = p->class_index;
    packet.secondary_index = p->secondary_index;
    packet.cosmetics = p->cosmetics;
    packet.attach_index = p->attach_index;
    packet.head_mlt = p->head_mlt > 0.0f ? p->head_mlt : 1.0f;
    packet.cosmetics_v7 = p->cosmetics_v7; // WP-F (bots have no account badge)
    packet.team = p->team;
    packet.health = p->health;
    packet.max_health = p->max_health;
    packet.position[0] = p->position.x;
    packet.position[1] = p->position.y;
    packet.position[2] = p->position.z;
    packet.direction[0] = p->direction.x;
    packet.direction[1] = p->direction.y;
    snprintf(packet.name, sizeof(packet.name), "%s", p->name);
    game_send(game, NET_TARGET_ALL, NET_PACKET_SPAWN, &packet, sizeof(packet));
    game_prop_send(game, p, NET_TARGET_ALL); // Prop Hunt: a Prop-team bot's disguise
}

// config.serverMessages[0 / 1] ("$ joined the game" / "$ left the game"): the bot's uid and name apart from the
// template (game_send_server_line), so a client that hides names shows the bot as it shows it everywhere else
static void bot_server_message(Game *game, const int uid, const char *name, const int join) {
    game_send_server_line(game, NET_TARGET_ALL, uid, name, join ? "$ joined the game" : "$ left the game");
}

// ---------------------------------------------------------------- spawn / remove

static void bot_reset_ai(GameBot *bot, const Player *p) {
    bot->tick = 0;
    bot->action_freq = 0.0f;
    bot->target_uid = -1;
    bot->yaw = p->direction.y;
    bot->pitch = 0.0f;
    bot->fire_prev = 0;
    bot->has_roam = 0;
    bot->roam_timer = 0.0f;
    bot->sees_target = 0;
    bot->state = BOT_STATE_IDLE;
    bot->state_time = 0.0f;
    bot->reaction = 0.0f;
    bot->not_seen = 0.0f;
    bot->aim_offset_timer = 0.0f;
    bot->aim_offset_yaw = bot->aim_offset_pitch = 0.0f;
    bot->hide_timer = 0.0f;
    bot->ignore_timer = 0.0f;
    bot->ignore_uid = -1;
    bot->hold_uid = -1;
    bot->hold_ms = 0.0f;
    bot->hold_health = 0.0f;
    bot->have_seen = 0;
    bot->crouch_hold = 0;
    bot->should_dodge = 0;
    bot->coward = 0;
    bot->coward_at = 0.0f;
    bot->first_dodge = 0;
    bot->dodge = 0;
    bot->dodge_until = 0;
    bot->ads = 0;
    bot->last_known = p->position;
    bot_sense_reset(&bot->sense);
    bot_sense_seed_rng(&bot->sense, (uint32_t) ((uint32_t) bot->id * 2654435761u) ^ (uint32_t) ((uint32_t) bot->uid * 40503u));
    bot_squad_member_reset(&bot->squad, bot->id);
    bot->stuck_pos = p->position;
    bot->stuck_timer = bot->stuck_check = bot->recover_timer = 0.0f;
    bot->probe_timer = 0.0f;
    bot->probe_move = -99;
    bot->probe_jump = 0;
    bot->start = p->position;
    bot->last_health = p->health;
    bot_path_reset(bot, p); // the route and the follower (path, path_index, path_timer, path_stranded)
    bot->route_path = -1; // resetTargeting -> resetPathInfo
    bot->route_node = 0;
    bot->route_dir = 1;
    bot->has_route_target = 0;
    memset(&bot->mimic, 0, sizeof(bot->mimic));
    bot->mimic.move_dir = MOVE_NONE;
    bot_move_reset(&bot->move);
}

// Bot.spawn(skipSync): players.add on the first spawn, the loadout / outfit, the multipliers,
// then the SKINS / SPAWN / PLAYER_INFO every client gets for a connection's spawn.
static int bot_spawn(Game *game, GameBot *bot) {
    Player *p = bot->player;
    // spawn(): canRespawn && config.canRespawn gate the respawns (KrunkNative: never the first
    // spawn of a round, so `bot_add noAutoRespawn` still joins)
    if (p && (!bot->can_respawn || !bot->config.can_respawn)) return 0;
    const int first = !p;
    if (!p) {
        p = player_init(game);
        if (!p) return 0;
        p->uid = bot->uid;
        p->is_bot = 1;
        // v7.1.4 NextBots keep player.js streakIndexs = [] (handleEnter is the only place that
        // sets them): no streak is ever earned, maxPossibleStreak 0
        static const int no_streaks[STREAK_SLOTS] = {-1, -1, -1};
        player_set_streak_indexes(p, no_streaks);
        snprintf(p->name, sizeof(p->name), "%s", bot->name);
        const GameModeConfig *mode = game->mode ? &game->mode->config : NULL;
        p->team = mode && mode->teams && bot->team >= 1 && bot->team <= 2 ? bot->team : 0; // validTeam
        bot->player = p;
        game_players_add(game, p); // players.add: setTeam (mode) + lives
    }

    // class: forced, kept, or (first spawn / 10% of respawns) a new random one
    const int class_changed = !first && !(bot->options.force_class > 0) && bot_chance(0.1);
    if (bot->options.force_class > 0 && bot_class_allowed(game, bot->options.class_index)) bot->class_index = bot->options.class_index;
    else if (bot->class_index < 0 || class_changed || !bot_class_allowed(game, bot->class_index)) bot->class_index = bot_random_class(game);
    const ClassConfig *class_config = &game->classes[bot->class_index];
    if (class_config->secondary) {
        const int s = bot->options.secondary;
        if (s >= 0 && (size_t) s < game->weapon_count && game->weapons[s] && game->weapons[s]->secondary) bot->secondary_index = s;
        else if (bot->secondary_index < 0) bot->secondary_index = bot_random_secondary(game);
    }
    if (!bot->cosmetics_rolled) {
        bot->cosmetics_rolled = 1;
        bot_roll_cosmetics(bot);
        bot_roll_weapon_skins(game, bot);
    } else if (class_changed) {
        bot_roll_weapon_skins(game, bot);
    }

    if (game->hooks.bot_spawning) game->hooks.bot_spawning(game, p, 0);
    p->class_index = bot->class_index;
    p->secondary_index = bot->secondary_index;
    p->cosmetics = bot->cosmetics;
    p->cosmetics_v7 = bot->cosmetics_v7;
    p->skins = bot->skins;
    p->spray_index = 0;
    p->slid_cont = 1;
    p->lag_comp = 1.0f;
    player_spawn(p);
    if (!p->active) return 0;
    if (bot->pinned) { // bot_place / add(spawnPoint)
        p->position = bot->pin_position;
        p->last_position = p->position;
        p->direction.y = bot->pin_yaw;
    }
    p->dmg_mlt = bot->config.dmg_mlt > 0.0f ? bot->config.dmg_mlt : 1.0f;
    if (bot->config.speed_mlt > 0.0f) p->speed *= bot->config.speed_mlt;
    if (bot->config.health_mlt > 0.0f && bot->config.health_mlt != 1.0f) {
        p->max_health = (int) ((float) p->max_health * bot->config.health_mlt);
        if (p->max_health < 1) p->max_health = 1;
        p->health = (float) p->max_health;
    }
    p->god_mode = bot->config.god_mode;
    bot_reset_ai(bot, p);
    bot->was_active = 1;
    bot->spawn_delay = 0.0f;
    bot->pending = 0;

    bot_broadcast_spawn(game, p);
    player_anim_spawn_sent(p); // a class-model swap of its onPlayerSpawn, after the SPAWN (player_anim.h)
    bot_send_info(game, bot, NET_TARGET_ALL);
    if (game->hooks.bot_spawning) game->hooks.bot_spawning(game, p, 1);
    if (first && !bot->joined && bot->config.join_message) bot_server_message(game, p->uid, bot->name, 1);
    bot->joined = 1;
    game->leaders_dirty = 1; // syncLeaders(true)
    return 1;
}

static void bot_free_player(Game *game, Player *p) {
    game_player_left(game, p);
    const NetLeavePacket leave = {.uid = p->uid};
    game_send(game, NET_TARGET_ALL, NET_PACKET_LEAVE, &leave, sizeof(leave));
    if (game->hooks.bot_removing) game->hooks.bot_removing(game, p);
    for (size_t i = 0; i < game->player_count; i++) {
        if (game->players[i] != p) continue;
        memmove(&game->players[i], &game->players[i + 1], (game->player_count - i - 1) * sizeof(Player *));
        game->player_count--;
        break;
    }
    free(p->loadout);
    free(p->ammo);
    free(p->reloads);
    free(p->input_queue);
    free(p->ramp_fix);
    free(p);
    game->leaders_dirty = 1;
}

void game_bots_remove(Game *game, GameBot *bot) {
    GameBots *bots = game ? game->bots : NULL;
    if (!bots || bot < bots->list || bot >= bots->list + bots->count) return;
    const int leave_message = bot->config.leave_message && bot->player;
    const int uid = bot->player ? bot->player->uid : -1;
    char name[PLAYER_NAME_SIZE];
    snprintf(name, sizeof(name), "%s", bot->name);
    if (bot->player) bot_free_player(game, bot->player);
    const int index = (int) (bot - bots->list);
    memmove(&bots->list[index], &bots->list[index + 1], (size_t) (bots->count - index - 1) * sizeof(GameBot));
    bots->count--;
    if (leave_message) bot_server_message(game, uid, name, 0); // after its LEAVE, like a player's (server/src/net.c)
}

int game_bots_remove_all(Game *game) {
    const int n = game_bots_count(game);
    while (game_bots_count(game)) game_bots_remove(game, &game->bots->list[game->bots->count - 1]);
    return n;
}

void game_bots_reset(Game *game) {
    for (int i = game_bots_count(game) - 1; i >= 0; i--) {
        if (!game->bots->list[i].persistent) game_bots_remove(game, &game->bots->list[i]);
    }
}

void game_bots_free(Game *game) {
    if (!game || !game->bots) return;
    bot_nav_free(game->bots->nav);
    free(game->bots);
    game->bots = NULL;
}

static int bot_can_spawn_now(const Game *game) {
    return game->ready && game_is_authority(game) && game->end_timer <= 0.0f && game->map;
}

GameBot *game_bots_add(Game *game, const BotAssignments *a, const vec3 *at, const float yaw) {
    GameBots *bots = game_bots(game);
    if (!bots || bots->count >= GAME_BOTS_MAX) return NULL;
    GameBot *bot = &bots->list[bots->count++];
    memset(bot, 0, sizeof(*bot));
    bot->id = bots->next_id++;
    bot->type = bots->type;
    bot->config = bots->config[bots->type]; // { ...config }
    bot_spawn_options_none(&bot->options);
    if (a) {
        bot_apply_config(&bot->config, a); // overrides[key] != null
        bot->options = a->spawn;
    }
    bot_random_socket_id(bot->socket_id);
    char name[PLAYER_NAME_SIZE] = "";
    if (bot->options.name[0]) snprintf(name, sizeof(name), "%s", bot->options.name);
    else bot_unique_name(game, name, sizeof(name)); // overrides.name || names() (bot->name is still "")
    snprintf(bot->name, sizeof(bot->name), "%s", name);
    bot->class_index = bot->options.class_index >= 0 ? bot->options.class_index : -1;
    if (bot->options.class_index >= 0 && bot->options.force_class < 0) bot->options.force_class = 1; // class= implies forceClass
    bot->secondary_index = -1;
    bot->team = bot->options.team > 0 ? bot->options.team : 0;
    bot->lives = bot->options.lives > 0 ? bot->options.lives : 0;
    bot->persistent = bot->options.persistent > 0;
    bot->can_respawn = 1;
    bot->target_uid = -1;
    bot->ignore_uid = -1;
    bot->hold_uid = -1;
    bot->tier_slot = -1;
    bot->uid = bot_alloc_uid(game);
    bot_roll_identity(bot, a);
    if (at) {
        bot->pinned = 1;
        bot->pin_position = *at;
        bot->pin_yaw = yaw;
    }
    bot->pending = 1;
    if (bot_can_spawn_now(game)) bot_spawn(game, bot);
    return bot;
}

// bots.js setupLocal: five persistent bots that look like a populated public lobby.
void game_bots_setup_local(Game *game) {
    for (int i = 0; i < 5; i++) {
        BotAssignments a;
        bot_assignments_init(&a);
        const int level = bot_rand_int(i == 0 ? 26 : 1, i == 0 ? 50 : 25);
        char *argv[20];
        char buf[20][48];
        int argc = 0;
        snprintf(buf[argc], sizeof(buf[argc]), "targetBots=on"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "randomCosmetics=on"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "cosmeticRarity=%d", level > 25 ? 6 : 2); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "level=%d", level); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "featured=%s", level >= 20 && bot_rand_float(0.0f, 100.0f) >= 80.0f ? "on" : "off"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "premium=%d", bot_rand_float(0.0f, 100.0f) >= 90.0f ? 1 : 0); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "clan=%s", level > 25 ? k_bot_clans[bot_rand_int(0, 13)] : "0"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "difficulty=%g", level > 25 ? 0.75 : (double) bot_rand_float(0.1f, 0.5f)); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "randomJump=on"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "dmgMlt=0.3"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "class=%d", k_setup_local_classes[bot_rand_int(0, 3)]); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "accuracy=%d", bot_rand_int(1, 5)); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "roam=on"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "targetDistance=500"); argv[argc] = buf[argc]; argc++;
        snprintf(buf[argc], sizeof(buf[argc]), "persistent=on"); argv[argc] = buf[argc]; argc++;
        // v10 setupLocal adds usePathing: true (L174979); v7's had no such key
        snprintf(buf[argc], sizeof(buf[argc]), "usePathing=on"); argv[argc] = buf[argc]; argc++;
        bot_parse_assignments(argc, argv, &a);
        game_bots_add(game, &a, NULL, 0.0f);
    }
}

int game_bots_configure(Game *game, const BotAssignments *a) {
    GameBots *bots = game_bots(game);
    if (!bots || !a) return 0;
    bot_apply_config(&bots->config[BOT_TYPE_NEXTBOT], a);
    bot_apply_config(&bots->config[BOT_TYPE_TFUE], a);
    for (int i = 0; i < bots->count; i++) {
        GameBot *bot = &bots->list[i];
        bot_apply_config(&bot->config, a);
        Player *p = bot->player;
        if (!p) continue;
        // live multipliers (the next spawn applies the rest)
        p->dmg_mlt = bot->config.dmg_mlt > 0.0f ? bot->config.dmg_mlt : 1.0f;
        p->god_mode = bot->config.god_mode;
    }
    return bots->count;
}

// ---------------------------------------------------------------- bot_mimic control

void game_bots_mimic_take(Game *game, const int uid) {
    GameBots *bots = game_bots(game);
    if (bots) bots->mimic_uid = uid;
}

int game_bots_mimic_holder(const Game *game) {
    return game && game->bots ? game->bots->mimic_uid : -1;
}

const Player *game_bots_mimic_controller(const Game *game) {
    const int uid = game_bots_mimic_holder(game);
    if (uid < 0) return NULL;
    for (size_t i = 0; i < game->player_count; i++) {
        const Player *p = game->players[i];
        if (p && p->uid == uid) return p->active ? p : NULL;
    }
    return NULL;
}

// mimicTarget off on every bot and the defaults. The combat follow config comes back unless bot_stop
// is in effect (it owns attackTarget / followTarget / watchTarget / roam then).
int game_bots_mimic_release(Game *game) {
    GameBots *bots = game_bots(game);
    if (!bots) return 0;
    bots->mimic_uid = -1;
    char *argv_stopped[] = {"mimicTarget=off"};
    char *argv_combat[] = {"mimicTarget=off", "attackTarget=on", "followTarget=on", "watchTarget=off", "roam=on"};
    BotAssignments a;
    bot_parse_assignments(bots->stopped ? 1 : 5, bots->stopped ? argv_stopped : argv_combat, &a);
    return game_bots_configure(game, &a);
}

void game_bots_mimic_player_left(Game *game, const Player *player) {
    if (player && game_bots_mimic_holder(game) == player->uid) game_bots_mimic_release(game);
}

int game_bots_assignments_mimic(const BotAssignments *a) {
    for (int i = 0; i < BOT_KEY_COUNT; i++) {
        if ((a->set & (1ull << i)) && !strcmp(k_keys[i].name, "mimicTarget")) return 1;
    }
    return 0;
}

int game_bots_set_type(Game *game, const BotType type) {
    GameBots *bots = game_bots(game);
    if (!bots) return 0;
    const int removed = game_bots_remove_all(game);
    bots->type = type;
    return removed;
}

void game_bots_set_quota(Game *game, const int quota, const int fill) {
    GameBots *bots = game_bots(game);
    if (!bots) return;
    bots->quota = quota < 0 ? 0 : quota > GAME_BOT_LIMIT ? GAME_BOT_LIMIT : quota;
    bots->quota_fill = (unsigned char) !!fill;
    bots->quota_timer = 0.0f;
    bots->quota_stack = 0.0f;
    bots->quota_empty = 0.0f;
}

int game_bots_set_autofill(Game *game, const int on, const int quota) {
    GameBots *bots = game_bots(game);
    if (!bots) return 0;
    int removed = 0;
    if (!on) {
        bots->autofill_off = 1;
        bots->autofill_forced = 0;
        for (int i = bots->count - 1; i >= 0; i--) {
            if (!bots->list[i].quota) continue;
            game_bots_remove(game, &bots->list[i]);
            removed++;
        }
        return removed;
    }
    bots->autofill_off = 0;
    bots->autofill_forced = 1;
    if (quota > 0) {
        bots->quota = quota > GAME_BOT_LIMIT ? GAME_BOT_LIMIT : quota;
        bots->quota_fill = 1;
    } else if (!bots->quota) { // the lobby size
        const int slots = bots->slots > 0 ? bots->slots : game->config.max_players > 0 ? game->config.max_players : 8;
        bots->quota = slots > GAME_BOT_LIMIT ? GAME_BOT_LIMIT : slots;
        bots->quota_fill = 1;
    }
    bots->quota_timer = 0.0f;
    bots->quota_stack = 0.0f;
    bots->quota_empty = 0.0f;
    return 0;
}

int game_bots_autofill(const Game *game, int *quota) {
    const GameBots *bots = game ? game->bots : NULL;
    if (quota) *quota = bots ? bots->quota : 0;
    return bots && bots->quota > 0 && !bots->autofill_off && bots->slots >= 0;
}

void game_bots_set_quota_grace(Game *game, const float seconds) {
    GameBots *bots = game_bots(game);
    if (bots) bots->quota_grace = seconds > 0.0f ? seconds * 1000.0f : 0.0f;
}

// ---------------------------------------------------------------- lobby diversity & challenge curve

const char *bot_archetype_name(const BotLobbyArchetype a) {
    switch (a) {
        case BOT_ARCHETYPE_FLANKERS: return "flankers";
        case BOT_ARCHETYPE_ANCHOR: return "anchor";
        case BOT_ARCHETYPE_BRAWLER: return "brawler";
        default: return "standard";
    }
}

const char *bot_map_size_name(const BotMapSize s) {
    switch (s) {
        case BOT_MAP_COMPACT: return "compact";
        case BOT_MAP_LARGE: return "large";
        default: return "medium";
    }
}

// Smooth logistic challenge anchor over account level L plus a slow macro rating offset.
// Max derivative is ~0.033 difficulty units per account level (no cliff walls).
float bot_challenge_anchor(const int account_level, const float long_run_rating) {
    const float lvl = account_level > 0 ? (float) account_level : 1.0f;
    const float d_level = 0.72f + (1.92f - 0.72f) / (1.0f + expf(-0.11f * (lvl - 22.0f)));
    const float r = CLAMP(long_run_rating, -1.0f, 1.0f);
    return CLAMP(d_level + 0.20f * r, BOT_CHALLENGE_MIN, BOT_CHALLENGE_MAX);
}

// Tactics-first accuracy curve: keeps aim accuracy human-like (22..60%) while difficulty drives
// reaction time, recognition, dodging, cover, bursts, and selective slide-hopping.
float bot_tactics_accuracy(const float difficulty) {
    const float d = CLAMP(difficulty, BOT_CHALLENGE_MIN, BOT_DIFFICULTY_MAX);
    return CLAMP(22.0f + 24.0f * (d - BOT_DIFFICULTY_EASY), 20.0f, 72.0f);
}

BotMapSize bot_classify_map(const Map *map) {
    if (!map) return BOT_MAP_MEDIUM;
    float min_x = 1e9f, max_x = -1e9f, min_z = 1e9f, max_z = -1e9f;
    int pts = 0;
    for (size_t i = 0; i < map->spawn_count; i++) {
        if (!map->spawns[i]) continue;
        const vec3 p = map->spawns[i]->position;
        if (p.x < min_x) min_x = p.x;
        if (p.x > max_x) max_x = p.x;
        if (p.z < min_z) min_z = p.z;
        if (p.z > max_z) max_z = p.z;
        pts++;
    }
    if (pts < 2) {
        for (size_t i = 0; i < map->object_count; i++) {
            const Object *o = map->objects[i];
            if (!o || !bot_object_blocks_player(o)) continue;
            const vec3 p = o->position;
            if (p.x < min_x) min_x = p.x;
            if (p.x > max_x) max_x = p.x;
            if (p.z < min_z) min_z = p.z;
            if (p.z > max_z) max_z = p.z;
            pts++;
        }
    }
    if (pts < 2) return BOT_MAP_MEDIUM;
    const float span = MAX(max_x - min_x, max_z - min_z);
    if (span < 480.0f) return BOT_MAP_COMPACT;
    if (span > 720.0f) return BOT_MAP_LARGE;
    return BOT_MAP_MEDIUM;
}

static int bot_current_utc_hour(const GameBots *bots) {
    if (bots && bots->utc_hour_override >= 0 && bots->utc_hour_override <= 23) return bots->utc_hour_override;
    const time_t now = time(NULL);
    struct tm utc;
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    return utc.tm_hour;
}

int bot_effective_quota(const Game *game, const int base_quota, const int utc_hour, BotMapSize *out_size) {
    const BotMapSize sz = bot_classify_map(game ? game->map : NULL);
    if (out_size) *out_size = sz;
    if (base_quota <= 0) return 0;

    int q = base_quota;
    if (sz == BOT_MAP_COMPACT) q -= 2;
    else if (sz == BOT_MAP_LARGE) q += 2;

    const GameModeConfig *mode = game && game->mode ? &game->mode->config : NULL;
    const int mode_id = game ? game_mode_id(game) : -1;
    // Non-combat / parkour modes (Bhop=4, Race=7, Trade=18): keep minimal ambient quota.
    if (mode_id == 4 || mode_id == 7 || mode_id == 18) return 0;
    // Elimination modes (LMS=8, King=16) keep tighter rooms on compact/medium maps.
    if ((mode_id == 8 || mode_id == 16) && q > 6) q -= 1;

    // Time-of-day adjustment (UTC): peak 18..01 leaves 1 slot headroom; off-peak 04..11 adds +1 for lively solo lobbies.
    const int h = ((utc_hour % 24) + 24) % 24;
    if (h >= 18 || h <= 1) q -= 1;
    else if (h >= 4 && h <= 11) q += 1;

    // Team modes round to an even lobby size so team splits stay symmetric.
    if (mode && mode->teams && (q & 1)) q += (q < 10 ? 1 : -1);

    int cap = game && game->config.max_players > 0 ? game->config.max_players : GAME_BOT_LIMIT;
    if (cap > GAME_BOT_LIMIT) cap = GAME_BOT_LIMIT;
    if (q < 4) q = 4;
    if (q > cap) q = cap;
    if (mode && mode->teams && (q & 1) && q > 2) q -= 1;
    return q;
}

static uint32_t bot_fnv1a(const char *s, uint32_t seed) {
    uint32_t h = 2166136261u ^ seed;
    for (; s && *s; s++) {
        h ^= (unsigned char) *s;
        h *= 16777619u;
    }
    return h;
}

BotLobbyArchetype bot_select_archetype(const Game *game, const int instance_seed) {
    const char *map_name = game && game->map ? game->map->name : "";
    const int mode_id = game ? game_mode_id(game) : 0;
    const uint32_t h = bot_fnv1a(map_name, (uint32_t) instance_seed * 2654435761u ^ (uint32_t) (mode_id + 17));
    const uint32_t r = h % 100u;
    if (r < 40u) return BOT_ARCHETYPE_STANDARD;
    if (r < 65u) return BOT_ARCHETYPE_FLANKERS;
    if (r < 85u) return BOT_ARCHETYPE_ANCHOR;
    return BOT_ARCHETYPE_BRAWLER;
}

void game_bots_set_diversity(Game *game, const int enabled, const int instance_seed) {
    GameBots *bots = game_bots(game);
    if (!bots) return;
    bots->diversity_enabled = (unsigned char) !!enabled;
    bots->instance_seed = instance_seed;
    bots->match_locked = 0;
}

void game_bots_set_utc_hour(Game *game, const int utc_hour) {
    GameBots *bots = game_bots(game);
    if (!bots) return;
    bots->utc_hour_override = (utc_hour >= 0 && utc_hour <= 23) ? utc_hour : -1;
}

void game_bots_record_human_level(Game *game, const int account_level, const float long_run_rating) {
    GameBots *bots = game_bots(game);
    if (!bots) return;
    const int lvl = account_level > 0 ? account_level : 1;
    // Anti-rubber-band rule: once match_locked is set for this round, human joins or in-match events
    // never alter match_anchor or live bot tiers. We only record levels for the next round's init.
    bots->human_level_sum += lvl;
    bots->human_level_count++;
    if (!bots->match_locked) {
        if (long_run_rating != 0.0f) bots->long_run_rating = CLAMP(long_run_rating, -1.0f, 1.0f);
        const int mean_lvl = bots->human_level_sum / bots->human_level_count;
        bots->match_anchor = bot_challenge_anchor(mean_lvl, bots->long_run_rating);
    }
}

void game_bots_queue_rating_update(Game *game, const float match_outcome_delta) {
    GameBots *bots = game_bots(game);
    if (!bots) return;
    // Anti-rubber-band rule: queued only; NEVER applied mid-match. Takes effect at next game_bots_on_init
    // with EMA alpha = 0.05 (tau = 20 matches) and clamped step <= BOT_RATING_MAX_STEP.
    const float clamped = CLAMP(match_outcome_delta, -1.0f, 1.0f);
    bots->pending_rating_delta = clamped;
}

static void bot_refresh_lobby_plan(Game *game, GameBots *bots) {
    if (!bots->diversity_enabled) return;
    const int hour = bot_current_utc_hour(bots);
    bots->effective_quota = bot_effective_quota(game, bots->quota, hour, &bots->map_size);
    bots->archetype = bot_select_archetype(game, bots->instance_seed);
    const int mean_lvl = bots->human_level_count > 0 ? (bots->human_level_sum / bots->human_level_count) : 1;
    bots->match_anchor = bot_challenge_anchor(mean_lvl, bots->long_run_rating);
}

static void bot_slot_assignments(const Game *game, const GameBots *bots, const int slot, BotAssignments *out) {
    bot_assignments_init(out);
    // Relative difficulty offsets per slot index (team modes mirror pairs 0/1, 2/3, 4/5 so teams stay balanced).
    static const float k_offsets[4][8] = {
        /* STANDARD */ {-0.20f, -0.05f, +0.05f, +0.18f, -0.12f, +0.10f, +0.28f, -0.15f},
        /* FLANKERS */ {-0.18f, +0.02f, +0.12f, +0.24f, -0.10f, +0.15f, +0.30f, -0.08f},
        /* ANCHOR   */ {-0.22f, -0.12f, +0.00f, +0.42f, -0.16f, +0.04f, +0.12f, -0.08f},
        /* BRAWLER  */ {-0.15f, +0.00f, +0.08f, +0.20f, -0.10f, +0.12f, +0.22f, -0.05f},
    };
    const int arch = (int) bots->archetype >= 0 && (int) bots->archetype < 4 ? (int) bots->archetype : 0;
    const GameModeConfig *mode = game && game->mode ? &game->mode->config : NULL;
    const int idx = (mode && mode->teams) ? ((slot / 2) % 8) : (slot % 8);
    const float d = CLAMP(bots->match_anchor + k_offsets[arch][idx], BOT_CHALLENGE_MIN, BOT_CHALLENGE_MAX);
    float acc = bot_tactics_accuracy(d);
    float dist = bots->map_size == BOT_MAP_COMPACT ? 1100.0f : bots->map_size == BOT_MAP_LARGE ? 1800.0f : 1400.0f;
    unsigned char slide_hop = 0;

    if (bots->archetype == BOT_ARCHETYPE_FLANKERS) {
        acc = CLAMP(acc - 5.0f, 20.0f, 68.0f);
        if (idx == 2 || idx == 3 || idx == 6) slide_hop = 1;
    } else if (bots->archetype == BOT_ARCHETYPE_BRAWLER) {
        acc = CLAMP(acc - 4.0f, 20.0f, 68.0f);
        dist *= 0.85f;
    } else if (bots->archetype == BOT_ARCHETYPE_ANCHOR) {
        if (idx == 3) slide_hop = 1;
    } else {
        if (d >= 1.25f) slide_hop = 1;
    }

    out->config.difficulty = d;
    out->config.accuracy = acc;
    out->config.attack_target = 1;
    out->config.target_distance = dist;
    out->config.slide_hop = slide_hop;
    out->set |= (1ull << bot_key_index("difficulty")) | (1ull << bot_key_index("accuracy")) |
                (1ull << bot_key_index("attackTarget")) | (1ull << bot_key_index("targetDistance")) |
                (1ull << bot_key_index("slideHop"));
}

void game_bots_on_init(Game *game) {
    bot_objective_reset();
    GameBots *bots = game ? game->bots : NULL;
    if (!bots) return;
    // Apply any queued between-match slow rating update (EMA alpha = 0.05, max step <= 0.05).
    if (bots->pending_rating_delta != 0.0f) {
        const float step = CLAMP(BOT_RATING_EMA_ALPHA * (bots->pending_rating_delta - bots->long_run_rating),
                                 -BOT_RATING_MAX_STEP, BOT_RATING_MAX_STEP);
        bots->long_run_rating = CLAMP(bots->long_run_rating + step, -1.0f, 1.0f);
        bots->pending_rating_delta = 0.0f;
    }
    bots->match_locked = 0;
    bot_refresh_lobby_plan(game, bots);
    for (int i = 0; i < bots->count; i++) {
        GameBot *bot = &bots->list[i];
        bot->player = NULL; // freed with the old round's players by the host
        bot->pending = 1;
        bot->was_active = 0;
        bot->spawn_delay = 0.0f;
        bot->can_respawn = 1;
        bot->lives = bot->options.lives > 0 ? bot->options.lives : 0;
        bot->target_uid = -1;
        bot->ignore_uid = -1;
        bot->ignore_timer = 0.0f;
        bot->hold_uid = -1;
        bot->hold_ms = 0.0f;
        bot->hold_health = 0.0f;
        bot_sense_reset(&bot->sense);
        memset(&bot->objective, 0, sizeof(bot->objective));
        bot->path.count = 0;
        if (bots->diversity_enabled && bot->quota && bot->tier_slot >= 0) {
            BotAssignments a;
            bot_slot_assignments(game, bots, bot->tier_slot, &a);
            bot_apply_config(&bot->config, &a);
        }
    }
    bot_squad_reset(bots);
    bots->quota_timer = 1000.0f; // let the round's humans spawn first
    bots->quota_stack = 0.0f;
}

// ---------------------------------------------------------------- world queries

#define bot_object_solid bot_object_blocks_player // shared/src/bot_nav.c

// Spatial-index helper defined in shared/src/bot_nav.c.
extern int bot_nav_segment_hit(const Game *game, vec3 a, vec3 d, int ramps);

// Segment a -> a + d against every solid box (lineInRect slabs). ramps: include ramps.
static int bot_segment_hits(const Game *game, const vec3 a, const vec3 d, const int ramps) {
    const int indexed = bot_nav_segment_hit(game, a, d, ramps);
    if (indexed >= 0) return indexed;
    const Map *map = game->map;
    if (!map) return 0;
    const float min_x = MIN(a.x, a.x + d.x), max_x = MAX(a.x, a.x + d.x);
    const float min_y = MIN(a.y, a.y + d.y), max_y = MAX(a.y, a.y + d.y);
    const float min_z = MIN(a.z, a.z + d.z), max_z = MAX(a.z, a.z + d.z);
    const float org[3] = {a.x, a.y, a.z};
    const int small[3] = {fabsf(d.x) < 1e-6f, fabsf(d.y) < 1e-6f, fabsf(d.z) < 1e-6f};
    const float inv_dir[3] = {small[0] ? 0.0f : 1.0f / d.x, small[1] ? 0.0f : 1.0f / d.y, small[2] ? 0.0f : 1.0f / d.z};
    const float qa = d.x * d.x + d.z * d.z;
    const float inv_2qa = qa >= 1e-8f ? 1.0f / (2.0f * qa) : 0.0f;
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (!bot_object_solid(o) || (!ramps && o->ramp)) continue;
        const vec3 size = object_box_size(o);
        const float hx = size.x * 0.5f, hz = size.z * 0.5f;
        const float bx0 = o->position.x - hx, bx1 = o->position.x + hx;
        const float by0 = o->position.y, by1 = o->position.y + size.y;
        const float bz0 = o->position.z - hz, bz1 = o->position.z + hz;
        if (max_x < bx0 || min_x > bx1 || max_y < by0 || min_y > by1 || max_z < bz0 || min_z > bz1) continue;
        const int is_cyl = o->collision_type == COLLISION_TYPE_CYLINDER && !o->ramp;
        const float rad = MIN(size.x, size.z) * 0.5f;
        if (is_cyl) {
            const float qx = CLAMP(o->position.x, min_x, max_x) - o->position.x;
            const float qz = CLAMP(o->position.z, min_z, max_z) - o->position.z;
            if (qx * qx + qz * qz >= rad * rad) continue;
        }
        float t0 = 0.0f, t1 = 1.0f;
        const float lo[3] = {bx0, by0, bz0}, hi[3] = {bx1, by1, bz1};
        int hit = 1;
        for (int k = 0; k < 3 && hit; k++) {
            if (small[k]) {
                if (org[k] < lo[k] || org[k] > hi[k]) hit = 0;
                continue;
            }
            float n = (lo[k] - org[k]) * inv_dir[k], f = (hi[k] - org[k]) * inv_dir[k];
            if (n > f) { const float t = n; n = f; f = t; }
            if (n > t0) t0 = n;
            if (f < t1) t1 = f;
            if (t0 > t1) hit = 0;
        }
        if (hit && is_cyl) {
            const float ox = a.x - o->position.x, oz = a.z - o->position.z;
            const float qb = 2.0f * (ox * d.x + oz * d.z), qc = ox * ox + oz * oz - rad * rad;
            const float disc = qb * qb - 4.0f * qa * qc;
            if (qa < 1e-8f) hit = qc < 0.0f;
            else if (disc <= 0.0f) hit = 0;
            else {
                const float sq = sqrtf(disc);
                t0 = MAX(t0, (-qb - sq) * inv_2qa);
                t1 = MIN(t1, (-qb + sq) * inv_2qa);
                hit = t0 <= t1;
            }
        }
        if (hit && t1 > 0.0f && t0 < 1.0f) return 1;
    }
    return 0;
}

static int bot_has_ground(const Game *game, const vec3 p) {
    return bot_segment_hits(game, (vec3) {p.x, p.y + 3.0f, p.z}, (vec3) {0.0f, -(3.0f + BOT_GROUND_DROP), 0.0f}, 1);
}

// 0 clear, 1 low obstacle (jump), 2 blocked (wall or no ground). Over the nav grid's boxes
// when the map has one (a body-wide sweep), else a centre-line scan of the map.
static int bot_probe(const Game *game, const Player *self, const float yaw) {
    const vec3 f = bot_forward(yaw);
    const vec3 p = self->position;
    if (game->bots && game->bots->nav) {
        float low_top, end_y;
        const int sweep = bot_nav_sweep((Game *) game, p, f, BOT_PROBE_LENGTH, self->on_terrain ? 1e9f : BOT_GROUND_DROP, &low_top, &end_y);
        if (sweep >= 2) return 2;
        const vec3 ahead = {p.x + f.x * BOT_PROBE_LENGTH, p.y, p.z + f.z * BOT_PROBE_LENGTH};
        if (bot_hazard_at(game, ahead)) return 2;
        return sweep;
    }
    const vec3 d = {f.x * BOT_PROBE_LENGTH, 0.0f, f.z * BOT_PROBE_LENGTH};
    if (bot_segment_hits(game, (vec3) {p.x, p.y + BOT_KNEE, p.z}, d, 0)) {
        return bot_segment_hits(game, (vec3) {p.x, p.y + BOT_JUMP_CLEAR, p.z}, d, 0) ? 2 : 1;
    }
    const vec3 ahead = {p.x + d.x, p.y, p.z + d.z};
    if (!self->on_terrain && !bot_has_ground(game, ahead)) return 2;
    if (bot_hazard_at(game, ahead)) return 2; // a jump pad / kill volume
    return 0;
}

// Enemy for this bot: alive, not itself, other team (team 0 = everyone), noBots for tfue.
static int bot_is_enemy(const GameBot *bot, const Player *self, const Player *other) {
    if (!other || other == self || !other->active || other->notarget) return 0; // /notarget
    if (bot->type == BOT_TYPE_TFUE && !bot->config.target_bots && other->is_bot) return 0; // findNearestTo noBots
    if (!bot->config.target_team && self->team && self->team == other->team) return 0;
    return 1;
}

// game.canSee to any of the aim parts (gut, chest, head, feet): a head over a crate or feet under
// a gap are in sight (vision.ts VisiblePointOnThreat).
static int bot_line_of_sight(const Game *game, const Player *self, const Player *other) {
    return bot_sense_los(game, self, other) >= 0;
}

// ---------------------------------------------------------------- AI

typedef struct {
    int move;
    unsigned char jump, crouch, shoot, scope, reload;
    unsigned char jump_late;        // press jump on the tick's second frame (the first releases it after a landing)
    int swap;
    float yaw, pitch;
} BotFrame;

typedef struct {
    float skill, aggression, reaction, attack_delay;
} BotProfile;

static float bot_lerp(const float a, const float b, const float t) { return a + (b - a) * t; }

// BOT_PROFILE_PRESETS by profileForDifficulty: exact at preset anchors (0.65 / 1.0 / 1.8 / 3.0)
// and smoothly interpolated between them so there are no sudden difficulty walls.
static BotProfile bot_profile(const float difficulty) {
    static const BotProfile k_easy = {0.2f, 0.3f, 0.5f, 0.4f};
    static const BotProfile k_normal = {0.5f, 0.5f, 0.35f, 0.2f};
    static const BotProfile k_hard = {0.75f, 0.7f, 0.2f, 0.1f};
    static const BotProfile k_max = {1.0f, 0.9f, 0.05f, 0.0f};
    const BotProfile *lo = &k_easy, *hi = &k_normal;
    float t = 0.0f;
    if (difficulty >= BOT_DIFFICULTY_MAX) return k_max;
    if (difficulty >= BOT_DIFFICULTY_HARD) {
        lo = &k_hard; hi = &k_max;
        t = (difficulty - BOT_DIFFICULTY_HARD) / (BOT_DIFFICULTY_MAX - BOT_DIFFICULTY_HARD);
    } else if (difficulty >= BOT_DIFFICULTY_NORMAL) {
        lo = &k_normal; hi = &k_hard;
        t = (difficulty - BOT_DIFFICULTY_NORMAL) / (BOT_DIFFICULTY_HARD - BOT_DIFFICULTY_NORMAL);
    } else if (difficulty > BOT_DIFFICULTY_EASY) {
        lo = &k_easy; hi = &k_normal;
        t = (difficulty - BOT_DIFFICULTY_EASY) / (BOT_DIFFICULTY_NORMAL - BOT_DIFFICULTY_EASY);
    } else {
        return k_easy;
    }
    return (BotProfile) {
        bot_lerp(lo->skill, hi->skill, t),
        bot_lerp(lo->aggression, hi->aggression, t),
        bot_lerp(lo->reaction, hi->reaction, t),
        bot_lerp(lo->attack_delay, hi->attack_delay, t),
    };
}

static Player *bot_target(Game *game, const GameBot *bot) {
    if (bot->target_uid < 0) return NULL;
    Player *t = game_find_player(game, bot->target_uid);
    return t && t->active && !t->notarget ? t : NULL; // /notarget drops a current target too
}

// Turn `value` toward `want` by at most rate * dt along the shortest arc.
static float bot_turn_yaw(const float value, const float want, const float step) {
    const float err = bot_angle_delta(value, want);
    const float s = fabsf(err) < step ? fabsf(err) : step;
    return bot_wrap(value + (err < 0.0f ? -s : s));
}

static float bot_turn_pitch(const float value, const float want, const float step) {
    const float err = want - value;
    const float s = fabsf(err) < step ? fabsf(err) : step;
    const float v = value + (err < 0.0f ? -s : s);
    return CLAMP(v, -BOT_HALF_PI, BOT_HALF_PI);
}

static float bot_engage_range(const GameBot *bot, const Player *self) {
    const Weapon *w = self->weapon;
    const float range = w && w->range > 0.0f ? w->range : 700.0f;
    return range * (bot->config.range_mlt > 0.0f ? bot->config.range_mlt : 1.0f);
}

// (bot_steer / bot_stuck_update of the probe-only locomotion are gone: shared/src/bot_path.c)

// Hunt's roam goal: a spawn point away from us, or where an enemy is now (KrunkNative: no
// nav areas; CS bots head for the enemy too). NextBot ROAM_* radii are too small to find
// anyone on a Krunker map without a nav mesh.
static void bot_pick_roam(Game *game, GameBot *bot, const Player *self) {
    const Map *map = game->map;
    bot->has_roam = 0;
    if (bot_chance(0.45)) {
        // Only roam toward threats this bot has already perceived (no omniscient wallhack).
        vec3 candidates[BOT_SENSE_THREATS];
        int n = 0;
        for (int i = 0; i < BOT_SENSE_THREATS; i++) {
            const BotThreat *t = &bot->sense.threats[i];
            if (t->uid < 0 || t->aware_at < 0.0f || t->given_up) continue;
            if (bot_d3d(t->known, self->position) <= bot->config.target_distance * 2.0f) candidates[n++] = t->known;
        }
        if (n) {
            bot->roam_target = candidates[bot_rand_int(0, n - 1)];
            bot->has_roam = 1;
        }
    }
    if (!bot->has_roam && bot_chance(0.6) && bot_nav_random_point_from(game, &self->position, &bot->roam_target)) bot->has_roam = 1;
    if (!bot->has_roam && map && map->spawn_count) {
        for (int tries = 0; tries < 6; tries++) {
            const Spawn *s = map->spawns[bot_rand_int(0, (int) map->spawn_count - 1)];
            if (bot_d2d(s->position, self->position) < 120.0f && tries < 5) continue;
            bot->roam_target = s->position;
            bot->has_roam = 1;
            break;
        }
    }
    if (!bot->has_roam) { // tfue roam: a point on the roamRad circle around startP
        const float a = bot_rand_float(-BOT_PI, BOT_PI), r = bot->config.difficulty * 500.0f;
        bot->roam_target = (vec3) {bot->start.x + r * cosf(a), bot->start.y, bot->start.z + r * sinf(a)};
        bot->has_roam = 1;
    }
    bot->roam_timer = bot_rand_float(7000.0f, 14000.0f);
}

// The point to head for on the way to `goal`: the follower's pursued waypoint of an A* route
// over the nav grid (shared/src/bot_path.c), else the goal itself. *on_path: a route is being
// followed. A goal that cannot be reached from here is given up (another roam goal).
static vec3 bot_route(Game *game, GameBot *bot, Player *self, const vec3 goal, const float dt, int *on_path, unsigned char *jump) {
    int give_up = 0;
    (void) jump; // the hop at a jump link is bot_path_move's
    const vec3 point = bot_path_route(game, bot, self, goal, dt, on_path, &give_up);
    if (give_up) bot->has_roam = 0;
    return point;
}

// Walk toward `point` (look stays where the caller put it): the follower's move code with
// local avoidance (walls, ledges, players), hops and stuck recovery.
static void bot_move_toward(Game *game, GameBot *bot, Player *self, const vec3 point, const int on_path, const float dt, BotFrame *f) {
    BotPathMove move;
    bot_path_move(game, bot, self, point, on_path, f->yaw, dt, &move);
    f->move = move.move;
    if (move.jump) f->jump = 1;
    if (move.give_up) bot->has_roam = 0;
}

static void bot_walk(Game *game, GameBot *bot, Player *self, const vec3 goal, const float dt, BotFrame *f) {
    int on_path;
    const vec3 point = bot_route(game, bot, self, goal, dt, &on_path, &f->jump);
    bot_move_toward(game, bot, self, point, on_path, dt, f);
}

static int bot_secondary_reaches(const Player *self, const float range) {
    const int id = self->loadout[1];
    const Weapon *s = self->game && self->game->weapons && id >= 0 ? self->game->weapons[id] : NULL;
    return s && s->secondary && !s->melee && (s->range <= 0.0f || s->range >= range);
}

static void bot_weapon_upkeep(const GameBot *bot, const Player *self, BotFrame *f, const int in_combat, const float range) {
    const Weapon *w = self->weapon;
    if (!w || !self->ammo || !self->loadout) return;
    const int slot = self->loadout_index;
    const unsigned int ammo = self->ammo[slot];
    if (!w->melee && w->ammo && ammo == 0 && self->reload_timer <= 0.0f) {
        // maybeSwapEmptyWeapon: an empty primary in a close fight -> the secondary if it has
        // ammo; an empty secondary -> back to the primary (it reloads there)
        if (in_combat && slot == 0 && range < 200.0f && self->loadout_size > 2 && self->ammo[1] > 0) f->swap = 1;
        else if (slot != 0 && self->ammo[0] > 0) f->swap = 3;
        else f->reload = 1;
    } else if (in_combat && slot == 0 && !w->melee && range > (w->range > 0.0f ? w->range : 700.0f) && self->loadout_size > 2 && self->ammo[1] > 0 &&
               self->swap_timer <= 0.0f && self->reload_timer <= 0.0f && bot_secondary_reaches(self, range)) {
        // KrunkNative: the primary does not reach the target and the secondary does (the Nettspend's
        // Purple Drank sprays 47 units: holding a zone, its bots stood among the enemy without a shot)
        f->swap = 1;
    } else if (!in_combat && !w->melee && w->ammo && ammo < w->ammo && self->reload_timer <= 0.0f && bot->state_time > 1500.0f) {
        f->reload = 1; // tactical reload once things calm down
    } else if (!in_combat && slot != 0 && self->reload_timer <= 0.0f && self->swap_timer <= 0.0f) {
        f->swap = 3; // back to the primary
    }
}

// HideState's spot: a walkable point within reach that puts distance between us and the threat
// (a raw point "away" can be past the map edge).
static void bot_pick_hide(Game *game, GameBot *bot, const Player *self) {
    vec3 best = self->position;
    float best_score = -1e9f;
    for (int i = 0; i < 12; i++) {
        vec3 p;
        if (!bot_nav_random_point_from(game, &self->position, &p)) break;
        const float from_self = bot_d2d(p, self->position);
        if (from_self > 320.0f || from_self < 40.0f) continue;
        float score = bot_d2d(p, bot->last_known) - from_self * 0.5f;
        // a spot the threat cannot see from where it was last known is worth a lot more
        const vec3 eye = {p.x, p.y + self->height - game_constants.camera_height, p.z};
        const vec3 chest = {bot->last_known.x - eye.x, bot->last_known.y + self->height * 0.6f - eye.y, bot->last_known.z - eye.z};
        if (bot_segment_hits(game, eye, chest, 1)) score += 200.0f;
        if (score > best_score) {
            best_score = score;
            best = p;
        }
    }
    if (best_score <= -1e8f) { // no grid: straight away from the threat, not far
        float away, pitch;
        bot_drs(self->position, bot->last_known, 0.0f, &away, &pitch);
        best = (vec3) {self->position.x + bot_forward(away).x * 80.0f, self->position.y, self->position.z + bot_forward(away).z * 80.0f};
    }
    bot->roam_target = best;
}

static void bot_set_state(GameBot *bot, const BotState state) {
    if (bot->state == state) return;
    bot->state = state;
    bot->state_time = 0.0f;
}

// AttackState::OnEnter: dodge / crouch-and-hold / coward rolls from the profile.
static void bot_enter_attack(GameBot *bot, const BotProfile *profile, const BotSenseProfile *senses, Player *target, const int seen) {
    bot_set_state(bot, BOT_STATE_ATTACK);
    bot->target_uid = target->uid;
    bot->should_dodge = bot_rand_int(0, 100) <= (int) (80.0f * profile->skill);
    bot->crouch_hold = bot_rand_int(0, 100) < (int) (20.0f * (1.0f - profile->aggression));
    bot->coward = bot_rand_int(0, 100) > (int) (100.0f * profile->aggression);
    bot->coward_at = 0.0f;
    bot->first_dodge = 1;
    bot->dodge = 0;
    bot->dodge_until = 0;
    bot->not_seen = 0.0f;
    bot->have_seen = (unsigned char) seen;
    bot->reaction = (profile->reaction + profile->attack_delay) * 1000.0f + bot_rand_float(0.0f, 80.0f);
    bot_sense_engage(&bot->sense, senses, bot->player, target->uid, bot_rand_float(0.0f, 80.0f)); // the trigger waits the profile's reaction
    bot->ads = bot_chance(0.45 + 0.55 * profile->skill); // KrunkNative: hip fire spread is huge, players ADS
    if (!bot_sense_predict(&bot->sense, target->uid, &bot->last_known)) bot->last_known = target->position;
}

// Perception (bot_sense.c, vision.ts RefreshPrimaryThreat): the scan refreshes the known threats
// (sight within the FOV / peripheral band with line of sight, gunfire and footsteps in earshot,
// whoever hurt us), then every 1 s with a target / 0.5 s without (or at once when hurt) the best
// known threat is engaged: the current one keeps a 350 score margin, a closer visible one wins.
static int bot_attack_locked(const Player *self) {
    const Weapon *w = self ? self->weapon : NULL;
    if (!w) return 0;
    return w->melee ? !ks_player_allows(self, KS_PLAYER_CAN_MELEE) : !ks_player_allows(self, KS_PLAYER_CAN_SHOOT);
}

// Returns the target (NULL: none known).
static Player *bot_perceive(Game *game, GameBot *bot, Player *self, const BotProfile *profile, const BotSenseProfile *senses, const float distance,
                            const int hurt, const int attack_locked, Player *target, const float dt) {
    const BotConfig *cfg = &bot->config;
    const BotSenseRules rules = {cfg->target_team, (unsigned char) (bot->type != BOT_TYPE_TFUE || cfg->target_bots), distance};
    bot_sense_update(game, &bot->sense, self, bot->yaw, senses, &rules, hurt, dt);
    bot->sees_target = (unsigned char) (target && bot_sense_visible(&bot->sense, target->uid));
    if (!(cfg->attack_target || cfg->watch_target || cfg->follow_target)) return target;
    bot->action_freq -= dt;
    if (bot->action_freq > 0.0f && target && !hurt) return target;
    bot->action_freq = target ? 1000.0f : 500.0f;
    Player *pick = bot_sense_select(game, &bot->sense, self, &rules, target ? target->uid : -1, bot->ignore_timer > 0.0f ? bot->ignore_uid : -1);
    if (game->bots) {
        const int sq_uid = bot_squad_select_target(game, game->bots, bot, self,
                                                   pick ? pick->uid : (target ? target->uid : -1),
                                                   bot->ignore_timer > 0.0f ? bot->ignore_uid : -1);
        if (sq_uid >= 0) {
            for (size_t i = 0; i < game->player_count; i++) {
                Player *o = game->players[i];
                if (o && o->uid == sq_uid && bot_is_enemy(bot, self, o)) {
                    pick = o;
                    break;
                }
            }
        }
    }
    if (pick && pick != target) {
        target = pick;
        if (!attack_locked) bot_enter_attack(bot, profile, senses, target, bot_sense_visible(&bot->sense, target->uid));
        bot->sees_target = (unsigned char) bot_sense_visible(&bot->sense, target->uid);
    }
    return target;
}

// AttackState for one tick: the hunt for a target out of sight (its predicted position, then a
// search of where it went, until the memory expires), the aim (bot_sense_aim: the visible part,
// led, with the lock-state tracking error and the recoil pull), the movement (close in to combat
// range, hold / dodge) and the trigger (bot_sense_fire: reaction, bursts, recoil rests).
// The damage-less hold (KrunkNative, from the coordinator's report of bots shooting at a target they
// cannot hit): the time a bot keeps one target in sight with no damage landing on it. A hit (health
// below the last check) restarts it. Returns 1 once BOT_HOLD_CAP_MS has run out.
static int bot_hold_expired(GameBot *bot, const Player *target, const int in_sight, const float dt) {
    if (bot->hold_uid != target->uid || target->health < bot->hold_health) {
        bot->hold_uid = target->uid;
        bot->hold_ms = 0.0f;
    }
    bot->hold_health = target->health;
    if (in_sight) bot->hold_ms += dt;
    return bot->hold_ms > BOT_HOLD_CAP_MS;
}

static void bot_attack(Game *game, GameBot *bot, Player *self, Player *target, const BotProfile *profile, const BotSenseProfile *senses,
                       const float aim_rate, const float yaw_tolerance, const int max_mode, const float dt, BotFrame *f) {
    const BotConfig *cfg = &bot->config;
    const int aims = cfg->watch_target || cfg->attack_target || cfg->follow_target;
    const BotThreat *known = bot_sense_threat(&bot->sense, target->uid);
    if (!known) { // forgotten: no stimulus for memory_ms; IgnoreEnemies(1 s)
        bot->ignore_uid = target->uid;
        bot->ignore_timer = NB_ATTACK_DROP_IGNORE_MS;
        bot->target_uid = -1;
        bot->has_roam = 0;
        bot_set_state(bot, BOT_STATE_HUNT);
        return;
    }
    const float hit_age_now = bot_sense_hit_age(&bot->sense, target->uid);
    if (bot_hold_expired(bot, target, bot->sees_target && !(hit_age_now >= 0.0f && hit_age_now < BOT_HOLD_CAP_MS), dt)) { // in sight for BOT_HOLD_CAP_MS, nothing landed: move on
        bot->ignore_uid = target->uid;
        bot->ignore_timer = NB_ATTACK_DROP_IGNORE_MS;
        bot->target_uid = -1;
        bot->has_roam = 0;
        bot->hold_uid = -1;
        bot_sense_give_up(&bot->sense, target->uid);
        bot_set_state(bot, BOT_STATE_HUNT);
        return;
    }
    const float hit_age = bot_sense_hit_age(&bot->sense, target->uid);
    vec3 goal; // where to go and look when the target is out of sight
    if (bot->sees_target) {
        bot->have_seen = 1;
        bot->not_seen = 0.0f;
        bot->last_known = goal = known->known;
    } else {
        bot->not_seen += dt;
        // AttackState's lost-sight chase (v7 states.ts: 2 s + 2 s x (1 - aggression), +1 s crouched), for
        // a threat the bot never saw (a heard shot): past it the attack ends and the bot goes back to its
        // objective / roam route. A threat seen and then lost keeps its memory for the search (the
        // memory tests in bot_test.c).
        float chase = NB_ATTACK_CHASE_BASE_MS + NB_ATTACK_CHASE_AGGRO_MS * (1.0f - profile->aggression);
        if (self->crouch_val > 0.5f) chase += NB_ATTACK_CHASE_CROUCH_MS;
        // the lost-sight chase (v7 states.ts) is for a threat never seen and never hit: a heard shot that
        // went quiet. A shooter that hit the bot keeps its memory (the forget window), as does one seen
        // then lost (the memory tests in bot_test.c)
        if (!bot->have_seen && hit_age < 0.0f && bot->not_seen > chase) {
            bot_sense_give_up(&bot->sense, target->uid);
            bot->ignore_uid = target->uid;
            bot->ignore_timer = NB_ATTACK_DROP_IGNORE_MS;
            bot->target_uid = -1;
            bot->has_roam = 0;
            bot_set_state(bot, BOT_STATE_HUNT);
            return;
        }
        bot->last_known = known->known;
        bot_sense_search(game, &bot->sense, target->uid, self, bot->path_stranded, dt, &goal);
    }
    // coward: break off after a short hesitation
    if (bot->coward && cfg->retreat) {
        if (bot->coward_at == 0.0f) bot->coward_at = bot->state_time + (float) bot_rand_int(800, 1600);
        if (bot->state_time >= bot->coward_at && self->health < (float) self->max_health) {
            bot_set_state(bot, BOT_STATE_HIDE);
            bot->hide_timer = NB_RETREAT_DURATION_MS;
            bot->coward = 0;
            bot_pick_hide(game, bot, self);
            return;
        }
    }

    // aim (optional KRBOT1 MLP policy when explicitly enabled; default OFF keeps bot_sense_aim unchanged)
    float want_yaw, want_pitch;
    if (bot_policy_is_enabled()) {
        bot_policy_aim(&g_bot_policy, &bot->sense, senses, self, target, bot->sees_target, goal, dt, &want_yaw, &want_pitch);
    } else {
        bot_sense_aim(&bot->sense, senses, self, target, bot->sees_target, goal, dt, &want_yaw, &want_pitch);
    }
    const float slew = max_mode ? aim_rate : senses->track_rate;
    const float pitch_slew = max_mode ? MIN(aim_rate, senses->aim_pitch_rate) : senses->aim_pitch_rate;
    if (aims) {
        f->yaw = bot->yaw = bot_turn_yaw(bot->yaw, want_yaw, slew * dt);
        f->pitch = bot->pitch = bot_turn_pitch(bot->pitch, bot->sees_target ? want_pitch : 0.0f, pitch_slew * dt);
    }
    const float yaw_err = fabsf(bot_angle_delta(bot->yaw, want_yaw));
    const float range = bot_d3d(target->position, self->position);
    const Weapon *w = self->weapon;
    const int melee = w && w->melee;

    // movement: close in to combat range, then hold / dodge (AttackState::ApplyDodge);
    // the objective comes first for a flag carrier / a bot holding its point (bot_objective.c)
    vec3 objective_goal;
    if (cfg->roam && bot_objective_over_combat(game, bot, self, target, dt, &objective_goal)) {
        bot_walk(game, bot, self, objective_goal, dt, f);
    } else if (cfg->follow_target) {
        const float want_range = melee ? 4.0f : MIN(NB_COMBAT_RANGE, bot_engage_range(bot, self) * 0.6f);
        if (!bot->sees_target || range > want_range + NB_HYSTERESIS_RANGE * 0.5f) {
            bot_walk(game, bot, self, goal, dt, f);
        } else if (!melee && game->bots && bot_squad_should_suppress(game, game->bots, bot, self)) {
            bot->squad.state = BOT_SQUAD_STATE_SUPPRESSING;
            bot->squad.behaviour = BOT_BEH_BREAK_PUSH;
            f->crouch = 1;
            if (bot_probe(game, self, bot->yaw + BOT_PI) != 2) f->move = MOVE_BACK;
            else f->move = MOVE_NONE;
        } else if (bot->crouch_hold && !melee) {
            f->move = MOVE_NONE;
            f->crouch = 1;
        } else if (bot->should_dodge && range <= NB_DODGE_RANGE && yaw_err <= NB_ENGAGED_FACE_TOLERANCE) {
            if ((float) bot->dodge_until <= bot->state_time) {
                if (profile->skill > 0.5f) bot->dodge = bot->first_dodge ? (bot_chance(0.5) ? 2 : 1) : (bot->dodge == 1 ? 2 : 1);
                else {
                    int next;
                    do {
                        next = bot->first_dodge && bot_rand_int(0, 100) < NB_JUMP_CHANCE ? bot_rand_int(0, 3) : bot_rand_int(0, 2);
                    } while (!bot->first_dodge && next == bot->dodge);
                    bot->dodge = next;
                }
                bot->first_dodge = 0;
                bot->dodge_until = (int) bot->state_time + bot_rand_int(NB_DODGE_HOLD_MIN_MS, NB_DODGE_HOLD_MAX_MS);
            }
            switch (bot->dodge) {
                case 1: if (bot_probe(game, self, bot->yaw + BOT_HALF_PI) != 2) f->move = MOVE_LEFT; break;
                case 2: if (bot_probe(game, self, bot->yaw - BOT_HALF_PI) != 2) f->move = MOVE_RIGHT; break;
                case 3: if (self->on_ground) f->jump = 1; break;
                default: if (range < NB_COMBAT_RANGE - NB_HYSTERESIS_RANGE && bot_probe(game, self, bot->yaw + BOT_PI) != 2) f->move = MOVE_BACK; break;
            }
        } else if (range < NB_CLOSE_STOP_DISTANCE && !melee && bot_probe(game, self, bot->yaw + BOT_PI) != 2) {
            f->move = MOVE_BACK;
        }
    }

    // fire: aim down sights first (snipers always, others per engagement), shotguns hip fire up close
    if (cfg->attack_target && w) {
        const int sniper = w->scope && !melee;
        const int ads = bot->sees_target && !melee && !w->no_aim && (sniper || bot->ads) && range > (w->shots > 1 ? 45.0f : 15.0f);
        if (ads) f->scope = 1;
        const float tolerance = melee ? 0.6f : MAX(yaw_tolerance * (range > 300.0f ? 0.5f : 1.0f), 0.05f);
        const int aimed = yaw_err <= tolerance && fabsf(want_pitch - bot->pitch) <= tolerance * 1.5f;
        const int ready = !ads || self->aim_val >= (sniper ? 0.95f : 0.7f);
        const int in_range = range <= bot_engage_range(bot, self) * (melee ? 1.2f : 1.0f);
        // the line of fire: a wall on the look ray takes the bullet, so no trigger pull (the bot
        // re-aims or moves on; the damage-less hold above ends it). The ray of this tick's shot
        // leaves at the look plus the recoil climb as the tick moves it (player.c combat:
        // shot_angles.x += recoilAnimY * recoilMlt) and anywhere within the weapon's spread of that,
        // so the whole square around the climbed look must be clear (10% over the spread: the
        // movement share of it is not predicted)
        int clear = 0;
        if (aimed && ready && in_range) {
            const float climb = bot_sense_shot_climb(self, dt);
            // capped at BOT_LOF_CONE_MAX: past it the spread is a scatter of misses (a shotgun's pellets, a
            // hip-fire spray), and a gate over all of it held fire for any wall near the line (bots
            // facing an enemy across a zone never shot)
            const float spread = melee ? 0.0f : MIN(bot_sense_shot_spread(self, dt) * 1.1f, BOT_LOF_CONE_MAX);
            clear = bot_sense_clear_shot(game, self, bot->yaw, bot->pitch + climb, range, spread, target->position.y + 1.0f);
        }
        f->shoot = (unsigned char) (bot_sense_fire(&bot->sense, senses, self, aimed && ready && clear, bot->sees_target, in_range, dt) != 0);
    }
    bot_weapon_upkeep(bot, self, f, 1, range);
    if (cfg->random_jump && self->on_ground && bot->tick % 100 == 0 && bot_rand_int(0, 100) >= 25) f->jump = 1;
}

// The NextBot behaviour (Idle / Hunt / Attack / Hide) for one tick of dt ms.
// ---- v10.0.2 botPaths (L174340-174600). The pathing helpers are v10's functions _61139 / _61143
// and the usePathing branch of findTarget.

// _61139: the walk direction from node `index`: a reversible path heads away from its nearer end
// (in the middle a coin flip), a one-way path forwards.
static int bot_path_direction(const int index, const MapBotPath *path) {
    const float n = (float) path->node_count;
    if (!path->reversible) return 1;
    return (float) index >= 0.8f * n ? -1 : (float) index <= 0.2f * n ? 1 : bot_chance(0.5) ? -1 : 1;
}

// _61143: the nearest node over every path (one-way paths only their first 80 % of nodes), `skip`
// excluded (-1 none). Fills route_path / route_node / route_dir as it improves; a node within 20
// ends the search. Returns the path index, -1 none.
static int bot_nearest_path(GameBot *bot, const Map *map, const vec3 from, const int skip) {
    int best = -1;
    float best_d = INFINITY;
    for (size_t i = 0; i < map->bot_path_count; i++) {
        if ((int) i == skip) continue;
        const MapBotPath *path = &map->bot_path_list[i];
        const int limit = path->reversible ? (int) path->node_count : (int) floorf(0.8f * (float) path->node_count);
        for (int k = 0; k < limit; k++) {
            const float d = bot_d3d(from, path->nodes[k]);
            if (d >= best_d) continue;
            best = (int) i;
            best_d = d;
            bot->route_path = best;
            bot->route_node = k;
            bot->route_dir = bot_path_direction(k, path);
            if (d <= 20.0f) return best;
        }
    }
    return best;
}

// findTarget's usePathing function: the next node to walk to, 0 none (no paths, nothing found).
static int bot_next_path_node(GameBot *bot, const Map *map, const vec3 from, vec3 *out) {
    if (!map || !map->bot_path_count) return 0;
    if (bot->route_path >= 0 && (size_t) bot->route_path < map->bot_path_count) {
        const MapBotPath *path = &map->bot_path_list[bot->route_path];
        bot->route_node += bot->route_dir;
        if (bot->route_node < 0 || bot->route_node >= (int) path->node_count) {
            if (path->reversible) { // turn around at the end
                bot->route_dir = -bot->route_dir;
                bot->route_node += 2 * bot->route_dir;
                if (bot->route_node < 0 || bot->route_node >= (int) path->node_count) return 0; // a 1-node path (v10: undefined)
                *out = path->nodes[bot->route_node];
                return 1;
            }
            const int next = bot_nearest_path(bot, map, from, bot->route_path); // another path, ignoring this one
            if (next < 0) return 0;
            *out = map->bot_path_list[next].nodes[bot->route_node];
            return 1;
        }
        *out = path->nodes[bot->route_node];
        return 1;
    }
    const int first = bot_nearest_path(bot, map, from, -1);
    if (first < 0) return 0;
    *out = map->bot_path_list[first].nodes[bot->route_node];
    return 1;
}

// resetPathInfo
static void bot_reset_route(GameBot *bot) {
    bot->route_path = -1;
    bot->route_node = 0;
    bot->route_dir = 1;
    bot->has_route_target = 0;
}

static void bot_update_nextbot(Game *game, GameBot *bot, Player *self, const float dt, BotFrame *f) {
    const BotConfig *cfg = &bot->config;
    const BotProfile profile = bot_profile(cfg->difficulty);
    const int max_mode = cfg->difficulty >= BOT_DIFFICULTY_MAX;
    const float accuracy = max_mode ? 100.0f : CLAMP(MAX(cfg->accuracy, profile.skill * 100.0f), 0.0f, 100.0f);
    BotSenseProfile senses = bot_sense_profile(cfg->difficulty, accuracy);
    bot_sense_apply_overrides(&senses, cfg->aim_latency_ms, cfg->aim_overshoot, cfg->aim_pitch_rate, cfg->aim_dist_err);
    const float aim_rate = max_mode ? 0.035f : MAX(0.006f, NB_TURN_RATE * (0.55f + accuracy / 100.0f));
    const float path_rate = MAX(0.0025f, NB_PATH_TURN_RATE * (0.75f + accuracy / 200.0f));
    const float yaw_tolerance = max_mode ? 0.08f : NB_ATTACK_YAW_TOLERANCE;
    const float distance = max_mode ? MAX(cfg->target_distance, NB_MAX_AWARENESS_DISTANCE) : cfg->target_distance;
    const int aims = cfg->watch_target || cfg->attack_target || cfg->follow_target;

    bot->state_time += dt;
    if (bot->ignore_timer > 0.0f) bot->ignore_timer -= dt;
    if (bot->reaction > 0.0f) bot->reaction -= dt;

    Player *target = bot_target(game, bot);
    if (target && !bot_is_enemy(bot, self, target)) target = NULL;

    // perception (bot_sense.c): the known threats, and the one to engage
    const int attack_locked = bot_attack_locked(self);
    const int hurt = self->health < bot->last_health;
    target = bot_perceive(game, bot, self, &profile, &senses, distance, hurt, attack_locked, target, dt);
    bot->last_health = self->health;

    // retreat (shouldRetreat): low on health with a threat around
    if (cfg->retreat && target && bot->state != BOT_STATE_HIDE && self->health < (float) self->max_health * NB_RETREAT_HEALTH_FRACTION) {
        bot_set_state(bot, BOT_STATE_HIDE);
        bot->hide_timer = NB_RETREAT_DURATION_MS;
        if (!bot_sense_predict(&bot->sense, target->uid, &bot->last_known)) bot->last_known = target->position;
        bot_pick_hide(game, bot, self);
    }

    // A map script locking shooting / melee (e.g. Candy Heist's onPlayerSpawn) leaves the bot
    // unable to deal damage; keep roaming / playing the objective instead of holding in Attack.
    if (bot->state == BOT_STATE_ATTACK && (!target || attack_locked)) bot_set_state(bot, BOT_STATE_HUNT);
    if (bot->state == BOT_STATE_IDLE) bot_set_state(bot, (target && !attack_locked) ? BOT_STATE_ATTACK : BOT_STATE_HUNT);

    switch (bot->state) {
        case BOT_STATE_HIDE: {
            bot->hide_timer -= dt;
            if (bot->hide_timer <= 0.0f) {
                // HideState -> Idle -> Attack (v7 states.ts maybeEngageOrRetreat): a threat still known
                // is engaged again. KN bug fixed (the "forgor" report): only the state was set here, the
                // Hunt below overwrote it, and a bot in Hunt never re-engages the target it already has
                // (bot_perceive enters Attack on a new pick only), so it roamed off from its attacker
                if (target && !attack_locked) {
                    bot_enter_attack(bot, &profile, &senses, target, bot_sense_visible(&bot->sense, target->uid));
                    bot_attack(game, bot, self, target, &profile, &senses, aim_rate, yaw_tolerance, max_mode, dt, f);
                    return;
                }
                bot_set_state(bot, BOT_STATE_HUNT);
                break;
            }
            // run to the hide spot, looking where we go
            int on_path;
            const vec3 point = bot_route(game, bot, self, bot->roam_target, dt, &on_path, &f->jump);
            float away, pitch;
            bot_drs(point, self->position, 0.0f, &away, &pitch);
            if (aims) f->yaw = bot->yaw = bot_turn_yaw(bot->yaw, away, path_rate * 1.5f * dt);
            f->pitch = bot->pitch = bot_turn_pitch(bot->pitch, 0.0f, path_rate * dt);
            if (cfg->follow_target || cfg->roam) bot_move_toward(game, bot, self, point, on_path, dt, f);
            if (bot->hide_timer < 900.0f && self->on_ground && bot_chance(0.02)) f->crouch = 1;
            bot_weapon_upkeep(bot, self, f, 0, 0.0f);
            return;
        }
        case BOT_STATE_ATTACK: {
            if (!target || attack_locked) break;
            bot_attack(game, bot, self, target, &profile, &senses, aim_rate, yaw_tolerance, max_mode, dt, f);
            return;
        }
        default:
            break;
    }

    // Hunt: the mode's objective (bot_objective.c: flags, hills, zones, tags, sites) when it has a
    // goal for this bot (state Objective), else roam toward a goal; looking where we walk
    const int objective = cfg->roam && bot_objective_update(game, bot, self, dt);
    vec3 sq_goal = {0.0f, 0.0f, 0.0f}, sq_look = {0.0f, 0.0f, 0.0f};
    int sq_hold = 0;
    const int has_sq_goal = cfg->roam && game->bots &&
                            bot_squad_goal(game, game->bots, bot, self, &sq_goal, &sq_hold, &sq_look);
    bot_set_state(bot, objective ? BOT_STATE_OBJECTIVE : BOT_STATE_HUNT);
    if (cfg->roam) {
        const BotObjective *o = &bot->objective;
        bot->roam_timer -= dt;
        if (has_sq_goal && (!objective || bot->squad.behaviour == BOT_BEH_RETREAT_OUTNUMBERED ||
                            bot->squad.behaviour == BOT_BEH_TRADE_ON_CONTACT)) {
            bot->has_route_target = 0;
            bot->roam_target = sq_goal;
            bot->has_roam = 1;
            bot->roam_timer = 1500.0f;
        } else if (objective) {
            bot->has_route_target = 0;
            if (!bot->has_roam || bot_d3d(bot->roam_target, o->goal) > 0.01f) {
                bot->roam_target = o->goal;
                bot->has_roam = 1;
                bot->roam_timer = 5000.0f;
            }
        } else {
            // KrunkNative: usePathing on a NextBot walks the v10 botPaths node by node as its roam goal
            // (v10 has only the tfue-style Bot; this keeps the key meaningful for both managers)
            const float reached = bot->has_route_target ? BOT_PATH_RADIUS : NB_TARGET_REACHED_DISTANCE;
            if (!bot->has_roam || bot->roam_timer <= 0.0f || bot_d2d(bot->roam_target, self->position) < reached) {
                bot->has_route_target = 0;
                if (cfg->use_pathing && bot_next_path_node(bot, game->map, self->position, &bot->roam_target)) {
                    bot->has_roam = bot->has_route_target = 1;
                    bot->roam_timer = bot_rand_float(7000.0f, 14000.0f);
                } else {
                    bot_pick_roam(game, bot, self);
                }
            }
        }
        if (objective && o->hold && o->arrived) {
            // on the point: look out (a sweep around the threat direction) and keep moving inside it.
            // KN bug fixed (the user: "these bots just walk and get stuck at the zone"): arrived is
            // the body inside the volume, so a bot stood still from its first step in, at the edge;
            // v10's bots contest the zone, moving and strafing in it
            f->yaw = bot->yaw = bot_turn_yaw(bot->yaw, bot_objective_hold_yaw(bot, self, dt), path_rate * dt);
            f->pitch = bot->pitch = bot_turn_pitch(bot->pitch, 0.0f, path_rate * dt);
            int on_path;
            const vec3 point = bot_route(game, bot, self, bot_objective_hold_spot(game, bot, self, dt), dt, &on_path, &f->jump);
            bot_move_toward(game, bot, self, point, on_path, dt, f);
        } else {
            int on_path;
            const vec3 point = bot_route(game, bot, self, bot->roam_target, dt, &on_path, &f->jump);
            float want_yaw, want_pitch;
            bot_drs(sq_hold ? sq_look : point, self->position, 0.0f, &want_yaw, &want_pitch);
            if (aims || cfg->roam) {
                f->yaw = bot->yaw = bot_turn_yaw(bot->yaw, want_yaw, path_rate * dt);
                f->pitch = bot->pitch = bot_turn_pitch(bot->pitch, 0.0f, path_rate * dt);
            }
            // walk once roughly facing the next point (NAV_WALK_YAW_TOLERANCE ~100 degrees)
            if (fabsf(bot_angle_delta(bot->yaw, want_yaw)) < 1.75f) bot_move_toward(game, bot, self, point, on_path, dt, f);
        }
    }
    if (cfg->random_jump && self->on_ground && bot->tick % 100 == 0 && bot_rand_int(0, 100) >= 25) f->jump = 1;
    bot_weapon_upkeep(bot, self, f, 0, 0.0f);
}

// bots.js Bot.update (the legacy "tfue" AI) for one tick of dt ms.
static void bot_update_tfue(Game *game, GameBot *bot, Player *self, const float dt, BotFrame *f) {
    const BotConfig *cfg = &bot->config;
    const float difficulty = cfg->difficulty > 0.0f ? cfg->difficulty : 1.0f;
    const float accuracy = cfg->accuracy > 0.0f ? cfg->accuracy : 50.0f;
    const float turn_speed = accuracy * difficulty * 0.002f; // turnSpd per ms
    const float roam_rad = difficulty * 500.0f, roam_time = 3500.0f / difficulty;

    bot->action_freq -= dt;
    if (bot->action_freq <= 0.0f) {
        // game.findNearestTo(player, x, y + height, z, targetTeam ? 0 : team, targetDistance, xray, AIs, players, noBots)
        Player *best = NULL;
        float best_d = 0.0f;
        for (size_t i = 0; i < game->player_count; i++) {
            Player *o = game->players[i];
            if (!bot_is_enemy(bot, self, o)) continue;
            const float d = bot_d3d(o->position, (vec3) {self->position.x, self->position.y + self->height, self->position.z});
            if (d > cfg->target_distance || (best && d >= best_d) || !bot_line_of_sight(game, self, o)) continue;
            best = o;
            best_d = d;
        }
        if (best) {
            bot->target_uid = best->uid;
            bot->action_freq = 2000.0f;
            bot_reset_route(bot); // v10: a new target drops the path (resetPathInfo)
        } else {
            bot->target_uid = -1;
        }
    }
    Player *target = bot_target(game, bot);
    if (!target) bot->target_uid = -1;

    // v10 usePathing: no target and no current path target -> the next botPaths node (it wins over
    // roaming); goToTarget drops the path target once within pathRadius, so the next tick picks
    // the following node.
    if (!target && cfg->use_pathing && !bot->has_route_target && bot_next_path_node(bot, game->map, self->position, &bot->route_target)) {
        bot->has_route_target = 1;
        bot->has_roam = 0;
        bot->roam_timer = 0.0f; // resetRoam
    }
    if (!target && !bot->has_route_target && roam_rad > 0.0f && cfg->roam) {
        bot->roam_timer -= dt;
        if (bot->roam_timer <= 0.0f) {
            bot->roam_timer = roam_time;
            const float a = bot_rand_float(-BOT_PI, BOT_PI);
            bot->roam_target = (vec3) {bot->start.x + roam_rad * cosf(a), bot->start.y, bot->start.z + roam_rad * sinf(a)};
            bot->has_roam = 1;
        }
    }
    // target || roamTarget || pathTarget || startP
    const vec3 goal = target ? target->position : bot->has_roam ? bot->roam_target : bot->has_route_target ? bot->route_target : bot->start;
    const int on_route = !target && !bot->has_roam && bot->has_route_target;
    float yaw_t, pitch_t;
    bot_drs(goal, self->position, target ? game_constants.crouch_distance * target->crouch_val : 0.0f, &yaw_t, &pitch_t);
    if (bot->tick % 10 == 0) { // aim jitter: 0.2 - difficulty * 0.2
        const float off = 0.2f - difficulty * 0.2f;
        yaw_t += off;
        pitch_t += off;
    }
    if (cfg->watch_target || cfg->attack_target || cfg->follow_target) {
        f->yaw = bot->yaw = bot_turn_yaw(bot->yaw, yaw_t, turn_speed * dt);
        f->pitch = bot->pitch = bot_turn_pitch(bot->pitch, pitch_t, turn_speed * dt);
    }
    const float dist = bot_d3d(self->position, goal);
    // goToTarget(d, isPath): a path target is walked to until within pathRadius, then dropped
    if (on_route && dist <= BOT_PATH_RADIUS) bot->has_route_target = 0;
    if (cfg->follow_target && (on_route ? dist > BOT_PATH_RADIUS : dist >= 10.0f)) { // followDistance 10
        bot_walk(game, bot, self, goal, dt, f);
        // slideHop: bot_move_apply (bot_update) hops where the way is clear
    }
    if (cfg->random_jump && bot->tick % 100 == 0 && bot_rand_int(0, 100) >= 25) f->jump = 1;
    const float range = bot_engage_range(bot, self);
    f->shoot = (unsigned char) (cfg->attack_target && target && dist < range * 0.5f &&
                                fabsf(bot_angle_delta(bot->yaw, yaw_t)) <= NB_ATTACK_YAW_TOLERANCE &&
                                bot_line_of_sight(game, self, target));
    bot->last_health = self->health;
    bot->state = target ? BOT_STATE_ATTACK : BOT_STATE_HUNT;
    bot_weapon_upkeep(bot, self, f, target != NULL, target ? dist : 0.0f);
}

// Queue this tick as input frames of at most 1/60 s (a client's frame rate), like the
// player.inputs push of bots.js. Semi-automatic weapons release the trigger every other frame.
static void bot_queue_frames(GameBot *bot, Player *self, const BotFrame *f, const float delta_s) {
    int frames = (int) ceilf(delta_s * 60.0f - 1e-3f);
    if (frames < 1) frames = 1;
    if (frames > 8) frames = 8;
    const float each = delta_s / (float) frames;
    const int semi = self->weapon && self->weapon->no_auto;
    for (int i = 0; i < frames; i++) {
        Input in;
        memset(&in, 0, sizeof(in));
        in.seq = ++bot->seq;
        in.move_dir = f->move;
        in.delta = each;
        in.x_dir = CLAMP(f->pitch, -BOT_HALF_PI, BOT_HALF_PI);
        in.y_dir = player_wrap_yaw(f->yaw);
        in.jump = (unsigned char) (f->jump && i == (f->jump_late && frames > 1 ? 1 : 0));
        in.crouch = f->crouch;
        in.reload = (unsigned char) (i == 0 && f->reload);
        in.swap = (unsigned char) (i == 0 ? f->swap : 0);
        in.scope = f->scope;
        int shoot = f->shoot;
        if (semi && shoot && bot->fire_prev) shoot = 0; // bots.js: if (prev && nAuto) input[5] = 0
        bot->fire_prev = (unsigned char) shoot;
        in.shoot = (unsigned char) shoot;
        player_queue_input(self, &in);
    }
}

static void bot_on_death(Game *game, GameBot *bot) {
    if (game && game->bots && bot->player) {
        const Player *killer = NULL;
        float best_hit = 1e30f;
        for (int i = 0; i < BOT_SENSE_THREATS; i++) {
            const BotThreat *th = &bot->sense.threats[i];
            if (th->uid < 0 || th->hit_at < 0.0f) continue;
            const float age = bot->sense.time - th->hit_at;
            if (age >= 0.0f && age < best_hit) {
                for (size_t j = 0; j < game->player_count; j++) {
                    if (game->players[j] && game->players[j]->uid == th->uid) {
                        killer = game->players[j];
                        best_hit = age;
                        break;
                    }
                }
            }
        }
        bot_squad_on_death(game, game->bots, bot->player, killer);
    }
    bot->target_uid = -1;
    if (bot->lives) {
        bot->lives--;
        if (bot->lives <= 0) {
            if (bot->config.remove_on_death) {
                bot->remove = 1;
                return;
            }
            bot->can_respawn = 0;
        }
    }
    if (bot->can_respawn && bot->config.can_respawn) bot->spawn_delay = bot->config.use_spawn_delay ? GAME_DEATH_DELAY * 1000.0f : 1.0f;
}

static void bot_update(Game *game, GameBot *bot, const float dt, const float delta_s) {
    Player *self = bot->player;
    if (!self) return;
    if (!self->active) {
        if (bot->was_active) {
            bot->was_active = 0;
            if (game->map && self->position.y <= game->map->death_y && game->bots) game->bots->nav_falls++; // fell out (bot_nav)
            bot_on_death(game, bot);
        }
        if (bot->spawn_delay > 0.0f) {
            bot->spawn_delay -= dt;
            if (bot->spawn_delay <= 0.0f) bot->spawn_delay = game_can_spawn(game, self) ? 0.0f : 1.0f;
            if (bot->spawn_delay <= 0.0f) bot_spawn(game, bot);
        }
        return;
    }
    bot->was_active = 1;
    bot->tick++;

    BotFrame f;
    memset(&f, 0, sizeof(f));
    f.move = MOVE_NONE;
    f.yaw = bot->yaw;
    f.pitch = bot->pitch;
    if (bot->type == BOT_TYPE_TFUE) bot_update_tfue(game, bot, self, dt, &f);
    else bot_update_nextbot(game, bot, self, dt, &f);
    // locomotion (shared/src/bot_move.c): slide hops where the way is clear, no jumps into
    // ceilings, the crouch for the landing slide
    bot_move_apply(game, bot, self, dt, f.yaw, &f.move, &f.jump, &f.crouch, &f.jump_late);
    // Defuse (bot_objective.c): planting on a site / defusing at the bomb is standing still with M1 held
    int defuse_swap = 0;
    const int defuse_hold = bot_objective_defuse_hold(game, bot, self, &defuse_swap);
    if (defuse_hold) {
        f.move = MOVE_NONE;
        f.jump = f.jump_late = 0;
        f.crouch = 0;
        f.shoot = (unsigned char) (defuse_hold == 1);
        f.swap = defuse_swap; // not bot_weapon_upkeep's "back to the primary"
    } else if (defuse_swap) {
        f.swap = defuse_swap;
    }

    if (bot->config.nod_yes) f.pitch = (bot->tick & 1) ? BOT_HALF_PI / 4.0f : -(BOT_HALF_PI / 4.0f);
    if (bot->config.force_crouch) f.crouch = 1;

    // mimicTarget (bot_mimic): the controller's inputs instead of ours. Only the one dev holding
    // control is copied (GameBots.mimic_uid); with nobody in control, or the holder dead or gone,
    // the mimicking bot stands still.
    if (bot->config.mimic_target) {
        const Player *controller = game_bots_mimic_controller(game);
        if (controller && controller->input_queue_size) bot->mimic = controller->input_queue[controller->input_queue_size - 1];
        if (!controller) {
            memset(&bot->mimic, 0, sizeof(bot->mimic));
            bot->mimic.move_dir = MOVE_NONE;
        }
        f.move = bot->mimic.move_dir;
        f.jump = bot->mimic.jump;
        f.crouch = bot->mimic.crouch;
        f.shoot = bot->mimic.shoot;
        f.scope = bot->mimic.scope;
        if (controller) {
            f.yaw = bot->yaw = controller->direction.y;
            f.pitch = bot->pitch = controller->direction.x;
        }
    }
    bot_path_guard(game, bot, self, f.yaw, &f.move, &f.jump); // never off a void edge, whatever chose the move
    bot_queue_frames(bot, self, &f, delta_s);
}

// ---------------------------------------------------------------- server.cfg quota
// KrunkNative addition (v7.1.4 has no auto-fill; doc/v7/decisions.md "Bot fill"). Humans are the
// non-bot players in the game: spectators and clients still in the menu have no Player, so they
// do not count (v7 checkPlayerLimit also counts players.list without isBot).

static int bot_quota_slots(const Game *game, const GameBots *bots) {
    return bots->slots < 0 ? 0 : bots->slots > 0 ? bots->slots : game->config.max_players > 0 ? game->config.max_players : 8;
}

static int bot_count_humans(const Game *game) {
    int humans = 0;
    for (size_t i = 0; i < game->player_count; i++) humans += game->players[i] && !game->players[i]->is_bot;
    return humans;
}

static int bot_count_quota(const GameBots *bots) {
    int n = 0;
    for (int i = 0; i < bots->count; i++) n += bots->list[i].quota;
    return n;
}

// The quota bots the lobby should have: fixed `quota`, or (fill) `quota` minus the humans, none
// without a human; never more than the slots the humans and the other bots leave.
static int bot_quota_want(const Game *game, const GameBots *bots, const int humans, const int quota_bots) {
    const int slots = bot_quota_slots(game, bots);
    const int target = (bots->diversity_enabled && bots->effective_quota > 0) ? bots->effective_quota : bots->quota;
    int want = bots->quota_fill ? (humans > 0 ? target - humans : 0) : target;
    const int room = slots - humans - (bots->count - quota_bots); // humans need slots
    if (want > room) want = room;
    return want < 0 ? 0 : want;
}

static int bot_next_tier_slot(const GameBots *bots) {
    unsigned int used = 0;
    for (int i = 0; i < bots->count; i++) {
        if (bots->list[i].quota && bots->list[i].tier_slot >= 0 && bots->list[i].tier_slot < 32)
            used |= 1u << (unsigned int) bots->list[i].tier_slot;
    }
    for (int s = 0; s < 32; s++) {
        if (!(used & (1u << (unsigned int) s))) return s;
    }
    return bots->count;
}

// The quota bot to remove: one on `team` when it has one, else one on the team with the most
// players (teams stay balanced), else the newest.
static GameBot *bot_quota_victim(Game *game, GameBots *bots, int team) {
    if (team <= 0) {
        int counts[MODE_TEAMS] = {0};
        for (size_t i = 0; i < game->player_count; i++) {
            const Player *p = game->players[i];
            if (p && p->team > 0 && p->team < MODE_TEAMS) counts[p->team]++;
        }
        for (int t = 1; t < MODE_TEAMS; t++) {
            if (!counts[t] || (team > 0 && counts[t] <= counts[team])) continue;
            int has_bot = 0;
            for (int i = 0; i < bots->count && !has_bot; i++) has_bot = bots->list[i].quota && bots->list[i].player && bots->list[i].player->team == t;
            if (has_bot) team = t;
        }
    }
    for (int i = bots->count - 1; team > 0 && i >= 0; i--) {
        if (bots->list[i].quota && bots->list[i].player && bots->list[i].player->team == team) return &bots->list[i];
    }
    for (int i = bots->count - 1; i >= 0; i--) {
        if (bots->list[i].quota) return &bots->list[i];
    }
    return NULL;
}

void game_bots_human_joined(Game *game, const Player *player) {
    GameBots *bots = game ? game->bots : NULL;
    if (!bots || !bots->quota || !player || player->is_bot || !game_is_authority(game)) return;
    bots->quota_empty = 0.0f;
    const int humans = bot_count_humans(game);
    int quota_bots = bot_count_quota(bots);
    // one bot leaves per human at once (from the human's team), and any over the lobby size
    while (quota_bots > bot_quota_want(game, bots, humans, quota_bots)) {
        GameBot *bot = bot_quota_victim(game, bots, player->team);
        if (!bot) break;
        game_bots_remove(game, bot);
        quota_bots--;
    }
}

// Toward the wanted count. Every missing bot joins in the tick it is wanted, as long as it gets a
// spawn point nobody stands on (game_spawn_point_free; a burst on a map with fewer spawns than
// bots would stack bodies), at most BOT_QUOTA_ADDS_PER_TICK per tick (the tick's cost); the rest
// follow as the first ones walk off their spawns (usually within 0.5 s), and when every spawn stays
// taken for BOT_QUOTA_STACK_MS one joins onto a taken one, as a respawn would (a shorter wait put
// bots inside the human still standing on its spawn while the first bots were walking off; a map
// with fewer spawns than players still fills, a bot a second). Bots over the count leave
// at once. Fill: after the last human left the bots wait `quota_grace` ms (a quick rejoin keeps
// the match), then all of them leave at once.
// (Until 2026-10-15 the quota added or removed one bot per 300 ms tick: 7 bots took 2.1 s, 15 took
// 4.5 s, the "bots fill in slowly" report.)
#define BOT_QUOTA_ADDS_PER_TICK 8
#define BOT_QUOTA_STACK_MS 1000.0f
static void bot_quota_tick(Game *game, GameBots *bots, const float dt) {
    if (!bots->quota || bots->autofill_off) return; // (autofill off: game_bots_set_autofill took them)
    const int humans = bot_count_humans(game);
    int quota_bots = bot_count_quota(bots);
    if (bots->quota_fill && !humans && quota_bots) {
        bots->quota_empty += dt;
        if (bots->quota_empty < bots->quota_grace) return; // hold the match for a rejoin
        for (GameBot *bot; (bot = bot_quota_victim(game, bots, 0));) game_bots_remove(game, bot);
        return;
    }
    if (humans) bots->quota_empty = 0.0f;
    if (bots->quota_timer > 0.0f) { // the round-start hold (game_bots_on_init)
        bots->quota_timer -= dt;
        return;
    }
    if (bots->diversity_enabled && !bots->match_locked && (humans > 0 || !bots->quota_fill)) {
        bot_refresh_lobby_plan(game, bots);
        bots->match_locked = 1; // freeze lobby anchor and tier assignments for the entire match
    }
    const int want = bot_quota_want(game, bots, humans, quota_bots);
    if (quota_bots >= want) bots->quota_stack = 0.0f; // the wait starts with the next missing bot
    for (int added = 0; quota_bots < want && added < BOT_QUOTA_ADDS_PER_TICK; added++) {
        if (!game_spawn_point_free(game)) {
            if (bots->quota_stack < BOT_QUOTA_STACK_MS) { // wait for a spawn to clear
                bots->quota_stack += dt;
                break;
            }
        }
        bots->quota_stack = 0.0f;
        BotAssignments slot_cfg;
        int slot = -1;
        const BotAssignments *use_cfg = NULL;
        if (bots->diversity_enabled) {
            slot = bot_next_tier_slot(bots);
            bot_slot_assignments(game, bots, slot, &slot_cfg);
            use_cfg = &slot_cfg;
        }
        GameBot *bot = game_bots_add(game, use_cfg, NULL, 0.0f); // team 0: players.add puts it on the smaller team
        if (!bot) break;
        bot->quota = 1;
        bot->tier_slot = slot;
        quota_bots++;
    }
    while (quota_bots > want) {
        GameBot *bot = bot_quota_victim(game, bots, 0);
        if (!bot) break;
        game_bots_remove(game, bot);
        quota_bots--;
    }
}

void game_bots_tick(Game *game, const float delta) {
    GameBots *bots = game ? game->bots : NULL;
    if (!bots || !game_is_authority(game) || !game->ready || game->end_timer > 0.0f) return;
    const float delta_s = delta * (game->config.delta_mlt > 0.0f ? game->config.delta_mlt : 1.0f);
    const float dt = delta_s * 1000.0f; // bots.update(delta * deltaMlt), ms

    bot_quota_tick(game, bots, dt);
    // Keep A* search rate ~90-128/sec across 30/60/128 Hz instead of scaling linearly with tick_rate.
    const int budget = dt > 0.0f ? (int) ceilf(dt * 0.09f) : 1;
    bots->path_budget = budget < 1 ? 1 : budget > 3 ? 3 : budget;
    bot_squad_tick(game, bots, dt);
    for (int i = 0; i < bots->count; i++) {
        GameBot *bot = &bots->list[i];
        if (!bot->player) {
            if (bot->pending && bot_can_spawn_now(game)) bot_spawn(game, bot);
            continue;
        }
        bot_update(game, bot, dt, delta_s);
    }
    for (int i = bots->count - 1; i >= 0; i--) {
        if (bots->list[i].remove) game_bots_remove(game, &bots->list[i]);
    }
}

// ---- the DEV Bot Debugging popup (bot_debug.h): each toggle's BotConfig byte, in BOT_DEBUG_FLAG_* order

static const size_t k_debug_offset[BOT_DEBUG_FLAG_COUNT] = {
    offsetof(BotConfig, follow_target), offsetof(BotConfig, watch_target),    offsetof(BotConfig, mimic_target),
    offsetof(BotConfig, attack_target), offsetof(BotConfig, target_team),     offsetof(BotConfig, target_bots),
    offsetof(BotConfig, slide_hop),     offsetof(BotConfig, force_crouch),    offsetof(BotConfig, nod_yes),
    offsetof(BotConfig, roam),          offsetof(BotConfig, can_respawn),     offsetof(BotConfig, use_spawn_delay),
    offsetof(BotConfig, join_message),  offsetof(BotConfig, leave_message),   offsetof(BotConfig, remove_on_death),
    offsetof(BotConfig, voice_chat),    offsetof(BotConfig, god_mode),
};

uint32_t bot_debug_flags(const BotConfig *cfg) {
    uint32_t bits = 0;
    for (int i = 0; cfg && i < BOT_DEBUG_FLAG_COUNT; i++)
        if (((const unsigned char *) cfg)[k_debug_offset[i]]) bits |= 1u << i;
    return bits;
}
