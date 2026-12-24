// Lobby diversity, smooth challenge curve, anti-rubber-band enforcement, and 30 Hz C11 simulation.
// Run from /home/dev/src/KrunkNative:
//   ./cmake-build-release/bot_diversity_test            (unit tests + 47-map distribution)
//   ./cmake-build-release/bot_diversity_test --sim 20   (unit tests + 4-arm x 120-episode 30 Hz sim)
#include <shared.h>
#include <bots.h>
#include <bot_sense.h>
#include <map_catalog.h>
#include <modes.h>
#include <pcg_basic.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static Game *g_game;
static double g_now;

#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } \
} while (0)

// Per-episode telemetry for subject (uid = g_subject_uid).
static int g_subject_uid = -1;
static int g_subject_kills;
static int g_subject_deaths;
static int g_subject_instant_deaths;
static double g_ep_start_time;
static double g_first_contact_time;
static double g_first_kill_time;
static double g_last_los_start;
static int g_los_active;
static int g_opp_kills[32];
static int g_opp_uids[32];
static int g_opp_count;

static void reset_ep_telemetry(const int subject_uid, const double start_time) {
    g_subject_uid = subject_uid;
    g_subject_kills = 0;
    g_subject_deaths = 0;
    g_subject_instant_deaths = 0;
    g_ep_start_time = start_time;
    g_first_contact_time = -1.0;
    g_first_kill_time = -1.0;
    g_last_los_start = -1.0;
    g_los_active = 0;
    g_opp_count = 0;
    memset(g_opp_kills, 0, sizeof(g_opp_kills));
    memset(g_opp_uids, 0, sizeof(g_opp_uids));
}

static void record_opp_kill(const int uid) {
    for (int i = 0; i < g_opp_count; i++) {
        if (g_opp_uids[i] == uid) { g_opp_kills[i]++; return; }
    }
    if (g_opp_count < 32) {
        g_opp_uids[g_opp_count] = uid;
        g_opp_kills[g_opp_count] = 1;
        g_opp_count++;
    }
}

static void sim_send(Game *game, const int uid, const int type, const void *payload, const uint16_t length) {
    (void) uid; (void) length;
    if (type != NET_PACKET_KILL || !payload || !game) return;
    const NetKillPacket *kill = payload;
    if (kill->killer_uid == kill->victim_uid) return;
    if (kill->killer_uid == g_subject_uid) {
        g_subject_kills++;
        if (g_first_kill_time < 0.0) g_first_kill_time = g_now - g_ep_start_time;
        if (g_first_contact_time < 0.0) g_first_contact_time = g_now - g_ep_start_time;
    } else if (kill->killer_uid > 0) {
        record_opp_kill(kill->killer_uid);
    }
    if (kill->victim_uid == g_subject_uid) {
        g_subject_deaths++;
        if (g_first_contact_time < 0.0) g_first_contact_time = g_now - g_ep_start_time;
        if (g_los_active && g_last_los_start >= 0.0 && (g_now - g_last_los_start) < 0.8) {
            g_subject_instant_deaths++;
        }
        g_los_active = 0;
        g_last_los_start = -1.0;
    }
}

static void tick_game(Game *game, const float seconds, const float hz) {
    const float dt = 1.0f / hz;
    const int steps = (int) lroundf(seconds * hz);
    for (int s = 0; s < steps; s++) {
        g_now += dt;
        game_tick(game, (float) g_now, dt);
        if (g_subject_uid > 0 && (s % 3 == 0)) {
            const Player *subj = game_find_player(game, g_subject_uid);
            if (subj && subj->active) {
                int any_los = 0;
                for (size_t i = 0; i < game->player_count; i++) {
                    const Player *o = game->players[i];
                    if (!o || !o->active || o->uid == g_subject_uid) continue;
                    if (bot_sense_los(game, o, subj) >= 0) { any_los = 1; break; }
                }
                if (any_los) {
                    if (g_first_contact_time < 0.0) g_first_contact_time = g_now - g_ep_start_time;
                    if (!g_los_active) { g_los_active = 1; g_last_los_start = g_now; }
                } else {
                    g_los_active = 0;
                    g_last_los_start = -1.0;
                }
            } else {
                g_los_active = 0;
                g_last_los_start = -1.0;
            }
        }
    }
}

static void cleanup_game(Game *g) {
    if (!g) return;
    game_bots_remove_all(g);
    game_bots_free(g);
    for (size_t i = 0; i < g->player_count; i++) {
        Player *p = g->players[i];
        if (!p) continue;
        free(p->loadout); free(p->ammo); free(p->reloads); free(p->input_queue); free(p);
    }
    free(g->players);
    g->players = NULL;
    g->player_count = 0;
}

static Player *add_human(Game *game, const int uid, const char *name, const int account_level) {
    Player *p = player_init(game);
    p->uid = uid;
    p->class_index = 0;
    snprintf(p->name, sizeof(p->name), "%s", name);
    game_bots_record_human_level(game, account_level, 0.0f);
    game_players_add(game, p);
    player_spawn(p);
    return p;
}

static void remove_human(Game *game, const int uid) {
    for (size_t i = 0; i < game->player_count; i++) {
        Player *p = game->players[i];
        if (!p || p->uid != uid) continue;
        game_player_left(game, p);
        memmove(&game->players[i], &game->players[i + 1], (game->player_count - i - 1) * sizeof(Player *));
        game->player_count--;
        free(p->loadout); free(p->ammo); free(p->reloads); free(p->input_queue); free(p);
        return;
    }
}

static void wilson_ci95(const int wins, const int n, double *p_hat, double *lo, double *hi) {
    if (n <= 0) { *p_hat = *lo = *hi = 0.0; return; }
    const double z = 1.959963984540054;
    const double p = (double) wins / (double) n;
    const double z2 = z * z;
    const double denom = 1.0 + z2 / (double) n;
    const double center = (p + z2 / (2.0 * (double) n)) / denom;
    const double half = (z * sqrt((p * (1.0 - p) + z2 / (4.0 * (double) n)) / (double) n)) / denom;
    *p_hat = p;
    *lo = center - half < 0.0 ? 0.0 : center - half;
    *hi = center + half > 1.0 ? 1.0 : center + half;
}

// ---------------------------------------------------------------- Unit Test 1: Smooth Challenge Curve

static void test_smooth_curve(void) {
    printf("[test_smooth_curve]\n");
    float prev = bot_challenge_anchor(1, 0.0f);
    float max_step = 0.0f;
    for (int lvl = 2; lvl <= 60; lvl++) {
        const float cur = bot_challenge_anchor(lvl, 0.0f);
        const float step = cur - prev;
        CHECK(cur > prev, "curve must be strictly increasing at L=%d (%f <= %f)", lvl, cur, prev);
        CHECK(cur >= BOT_CHALLENGE_MIN && cur <= BOT_CHALLENGE_MAX, "curve out of bounds at L=%d (%f)", lvl, cur);
        if (step > max_step) max_step = step;
        prev = cur;
    }
    CHECK(max_step <= 0.04f, "curve step too steep (max_step=%f > 0.04)", max_step);
    printf("  L=1 -> %.3f, L=5 -> %.3f, L=10 -> %.3f, L=22 -> %.3f, L=40 -> %.3f, L=60 -> %.3f (max_step=%.4f)\n",
           bot_challenge_anchor(1, 0.0f), bot_challenge_anchor(5, 0.0f), bot_challenge_anchor(10, 0.0f),
           bot_challenge_anchor(22, 0.0f), bot_challenge_anchor(40, 0.0f), bot_challenge_anchor(60, 0.0f), max_step);

    // Verify smooth interpolation of bot_sense_profile (no cliff jump at 0.999 -> 1.000).
    const BotSenseProfile p_easy = bot_sense_profile(BOT_DIFFICULTY_EASY, 50.0f);
    const BotSenseProfile p_norm = bot_sense_profile(BOT_DIFFICULTY_NORMAL, 50.0f);
    const BotSenseProfile p_mid = bot_sense_profile(0.825f, 50.0f);
    const BotSenseProfile p_below = bot_sense_profile(0.99f, 50.0f);
    CHECK(fabsf(p_easy.reaction_ms - 900.0f) < 1e-3f && fabsf(p_norm.reaction_ms - 550.0f) < 1e-3f,
          "exact anchor values preserved (easy=%.1f normal=%.1f)", p_easy.reaction_ms, p_norm.reaction_ms);
    CHECK(p_mid.reaction_ms < p_easy.reaction_ms && p_mid.reaction_ms > p_norm.reaction_ms,
          "midpoint interpolated (%.1f)", p_mid.reaction_ms);
    CHECK(fabsf(p_below.reaction_ms - p_norm.reaction_ms) < 15.0f,
          "no cliff at 0.99 -> 1.00 (delta=%.1f ms)", fabsf(p_below.reaction_ms - p_norm.reaction_ms));
}

// ---------------------------------------------------------------- Unit Test 2: 47-Instance Lobby Distribution

static const char *const k_edge_47_maps[47] = {
    "burg_new", "littletown", "sandstorm_v3", "subzero_new", "undergrowth", "shipment", "freight",
    "lostworld_s6", "citadel", "oasis_v3", "kanji", "industry", "lumber", "evacuation", "site",
    "skytemple_v2", "lagoon", "bureau", "shipwrecked", "tropicano", "krunk_plaza_v2", "arena",
    "habitat_v2", "atomic", "burg_2018", "throwback_2018", "stockade_2018", "facility", "clockwork",
    "laboratory", "shipyard", "sanctum", "bazaar", "erupt", "hq", "khepri", "lush", "vivo",
    "slide_moonlight_v10", "eterno_simulator", "stalk_factory", "eterno_jump_v10", "frontier",
    "bastion", "piazza", "barnyard", "candy_heist",
};

static void test_47_instances(void) {
    printf("[test_47_instances]\n");
    int size_counts[3] = {0};
    int arch_counts[4] = {0};
    int quota_peak[17] = {0}, quota_shoulder[17] = {0}, quota_offpeak[17] = {0};
    int loaded = 0;

    for (int i = 0; i < 47; i++) {
        const int key = map_catalog_index_of_key(k_edge_47_maps[i]);
        const cJSON *mjson = key >= 0 ? map_catalog_json((size_t) key) : NULL;
        if (!mjson) {
            printf("  WARN: map %d (%s) not in catalog\n", i + 1, k_edge_47_maps[i]);
            continue;
        }
        const cJSON *maps[1] = {mjson};
        int modes[1] = {MODE_ID_FFA};
        Game g = {0};
        game_configure(&g, NULL, maps, 1, modes, 1, NULL, 0, NULL, 0);
        g.config.max_players = 10;
        game_init(&g, 0, 0, 1);
        if (!g.ready) continue;
        loaded++;

        BotMapSize sz = BOT_MAP_MEDIUM;
        const int qp = bot_effective_quota(&g, 8, 20, &sz); // Peak UTC 20
        const int qs = bot_effective_quota(&g, 8, 14, &sz); // Shoulder UTC 14
        const int qo = bot_effective_quota(&g, 8, 8, &sz);  // Off-peak UTC 08
        const BotLobbyArchetype arch = bot_select_archetype(&g, 21015 + i);

        size_counts[sz]++;
        arch_counts[arch]++;
        if (qp >= 0 && qp <= 16) quota_peak[qp]++;
        if (qs >= 0 && qs <= 16) quota_shoulder[qs]++;
        if (qo >= 0 && qo <= 16) quota_offpeak[qo]++;
        cleanup_game(&g);
    }

    printf("  Loaded %d/47 live edge maps\n", loaded);
    printf("  Map sizes: compact=%d, medium=%d, large=%d\n", size_counts[0], size_counts[1], size_counts[2]);
    printf("  Archetypes: standard=%d, flankers=%d, anchor=%d, brawler=%d\n",
           arch_counts[0], arch_counts[1], arch_counts[2], arch_counts[3]);
    printf("  Peak UTC 20 quotas:     ");
    for (int q = 4; q <= 12; q++) if (quota_peak[q]) printf("q=%d:%d ", q, quota_peak[q]);
    printf("\n  Shoulder UTC 14 quotas: ");
    for (int q = 4; q <= 12; q++) if (quota_shoulder[q]) printf("q=%d:%d ", q, quota_shoulder[q]);
    printf("\n  Off-peak UTC 08 quotas: ");
    for (int q = 4; q <= 12; q++) if (quota_offpeak[q]) printf("q=%d:%d ", q, quota_offpeak[q]);
    printf("\n");

    int distinct_arch = 0, distinct_sizes = 0;
    for (int a = 0; a < 4; a++) if (arch_counts[a] > 0) distinct_arch++;
    for (int s = 0; s < 3; s++) if (size_counts[s] > 0) distinct_sizes++;
    CHECK(loaded == 47, "all 47 live edge maps loaded (%d)", loaded);
    CHECK(distinct_arch == 4, "all 4 archetypes represented across 47 instances (%d)", distinct_arch);
    CHECK(distinct_sizes >= 3, "all 3 map size classes represented (%d)", distinct_sizes);
}

// ---------------------------------------------------------------- Unit Test 3: Team-Mirrored Pairing

static void test_team_balance(void) {
    printf("[test_team_balance]\n");
    const int key = map_catalog_index_of_key("sandstorm_v3");
    const cJSON *maps[1] = {map_catalog_json((size_t) key)};
    int modes[1] = {mode_find("tdm")};
    Game g = {0};
    g_game = &g;
    game_configure(&g, NULL, maps, 1, modes, 1, NULL, 0, NULL, 0);
    g.hooks.send = sim_send;
    g.config.max_players = 8;
    g.round_length = 100000.0f;
    game_init(&g, 0, 0, 1);

    game_bots_set_quota(&g, 8, 1);
    game_bots_set_diversity(&g, 1, 21017);
    game_bots_set_utc_hour(&g, 14);
    Player *human = add_human(&g, 900, "NewPlayer", 1);
    tick_game(&g, 2.5f, 30.0f);

    int t1_n = 0, t2_n = 0;
    float t1_d = 0.0f, t2_d = 0.0f;
    for (int i = 0; i < g.bots->count; i++) {
        const GameBot *b = &g.bots->list[i];
        if (!b->player) continue;
        if (b->player->team == 1) { t1_n++; t1_d += b->config.difficulty; }
        else if (b->player->team == 2) { t2_n++; t2_d += b->config.difficulty; }
    }
    const int t1_total = t1_n + (human->team == 1 ? 1 : 0);
    const int t2_total = t2_n + (human->team == 2 ? 1 : 0);
    const float m1 = t1_n ? t1_d / (float) t1_n : 0.0f;
    const float m2 = t2_n ? t2_d / (float) t2_n : 0.0f;
    printf("  TDM 4v4: human=team%d, team1=%d total (%d bots, mean_d=%.3f); team2=%d total (%d bots, mean_d=%.3f, diff=%.3f)\n",
           human->team, t1_total, t1_n, m1, t2_total, t2_n, m2, fabsf(m1 - m2));
    CHECK(t1_total == 4 && t2_total == 4, "TDM teams balanced 4v4 (%d vs %d total)", t1_total, t2_total);
    CHECK(fabsf(m1 - m2) <= 0.12f, "TDM team bot difficulties balanced (diff=%.3f)", fabsf(m1 - m2));
    remove_human(&g, 900);
    cleanup_game(&g);
}

// ---------------------------------------------------------------- Unit Test 4: HARD ANTI-RUBBER-BAND ENFORCEMENT

static void test_anti_rubber_band(void) {
    printf("[test_anti_rubber_band]\n");
    const int key = map_catalog_index_of_key("sandstorm_v3");
    const cJSON *maps[1] = {map_catalog_json((size_t) key)};
    int modes[1] = {MODE_ID_FFA};
    Game g = {0};
    g_game = &g;
    game_configure(&g, NULL, maps, 1, modes, 1, NULL, 0, NULL, 0);
    g.hooks.send = sim_send;
    g.config.max_players = 8;
    g.round_length = 100000.0f;
    game_init(&g, 0, 0, 1);

    game_bots_set_quota(&g, 8, 1);
    game_bots_set_diversity(&g, 1, 21017);
    game_bots_set_utc_hour(&g, 14);
    Player *human = add_human(&g, 901, "Rookie", 1);
    tick_game(&g, 2.5f, 30.0f);

    CHECK(g.bots->match_locked == 1, "match_locked must be set once bots spawn");
    const int n_bots = g.bots->count;
    CHECK(n_bots == 7, "expected 7 bots for quota 8 + 1 human (got %d)", n_bots);

    float snap_d[32], snap_acc[32], snap_dist[32];
    const float snap_anchor = g.bots->match_anchor;
    for (int i = 0; i < n_bots; i++) {
        snap_d[i] = g.bots->list[i].config.difficulty;
        snap_acc[i] = g.bots->list[i].config.accuracy;
        snap_dist[i] = g.bots->list[i].config.target_distance;
    }

    // Attempt 1: Human dies 10 times in a row mid-match AND a mid-match rating update is queued.
    for (int d = 0; d < 10; d++) {
        human->health = 0.0f;
        human->active = 0;
        human->deaths++;
        game_bots_queue_rating_update(&g, -1.0f);
        tick_game(&g, 0.5f, 30.0f);
        player_spawn(human);
    }
    CHECK(g.bots->match_anchor == snap_anchor, "mid-match anchor changed! (%.4f -> %.4f)", snap_anchor, g.bots->match_anchor);
    for (int i = 0; i < n_bots; i++) {
        CHECK(g.bots->list[i].config.difficulty == snap_d[i], "bot %d difficulty changed mid-match!", i);
        CHECK(g.bots->list[i].config.accuracy == snap_acc[i], "bot %d accuracy changed mid-match!", i);
        CHECK(g.bots->list[i].config.target_distance == snap_dist[i], "bot %d target_distance changed mid-match!", i);
    }

    // Attempt 2: Human loses 3 full rounds in a row with no rating update (same account level).
    // Bot tiers must remain bit-for-bit identical across all 3 lost rounds.
    g.bots->pending_rating_delta = 0.0f;
    for (int r = 0; r < 3; r++) {
        remove_human(&g, 901);
        game_init(&g, 0, 0, 1);
        human = add_human(&g, 901, "Rookie", 1);
        tick_game(&g, 2.5f, 30.0f);
        CHECK(fabsf(g.bots->match_anchor - snap_anchor) < 1e-6f,
              "round %d anchor drifted without macro rating update (%.4f vs %.4f)", r + 1, g.bots->match_anchor, snap_anchor);
        for (int i = 0; i < g.bots->count && i < n_bots; i++) {
            CHECK(fabsf(g.bots->list[i].config.difficulty - snap_d[i]) < 1e-6f,
                  "round %d bot %d difficulty drifted (%.4f vs %.4f)", r + 1, i, g.bots->list[i].config.difficulty, snap_d[i]);
        }
    }

    // Attempt 3: Slow macro rating update across 3 lost matches (EMA alpha=0.05 -> tau=20 matches).
    // Total drift over 3 consecutive -1.0 losses must be tiny (<= 0.03 difficulty units).
    const float before_macro = g.bots->match_anchor;
    for (int r = 0; r < 3; r++) {
        game_bots_queue_rating_update(&g, -1.0f);
        remove_human(&g, 901);
        game_init(&g, 0, 0, 1);
        human = add_human(&g, 901, "Rookie", 1);
        tick_game(&g, 2.5f, 30.0f);
    }
    const float macro_drift = fabsf(g.bots->match_anchor - before_macro);
    printf("  Anti-rubber-band: mid-match delta=0.0000 (10 deaths + queued update), 3-round unrated delta=0.0000, 3-round macro EMA drift=%.4f\n",
           macro_drift);
    CHECK(macro_drift > 0.0f && macro_drift <= 0.031f, "3-round macro drift out of slow-adaptation window (%.4f)", macro_drift);

    remove_human(&g, 901);
    cleanup_game(&g);
}

// ---------------------------------------------------------------- Real 30 Hz Multi-Bot Simulation

typedef struct {
    const char *name;
    int episodes;
    int top_half_wins;
    int first_place_wins;
    int duel_wins;
    int duel_total;
    int total_kills;
    int total_deaths;
    int total_instant_deaths;
    int blowouts;
    int walkovers;
    double sum_ttfc;
    int n_ttfc;
    double sum_ttfk;
    int n_ttfk;
} ArmStats;

static void configure_arm(Game *g, const int arm, const int port_seed) {
    if (arm == 0) {
        // Arm 0: Proposed diverse lobby for Account Level 1 (new player).
        game_bots_set_diversity(g, 1, port_seed);
        game_bots_set_utc_hour(g, 14);
        game_bots_record_human_level(g, 1, 0.0f);
        game_bots_set_quota(g, 8, 0);
    } else if (arm == 1) {
        // Arm 1: Current live edge config (uniform bot_difficulty normal, accuracy 50).
        game_bots_set_diversity(g, 0, port_seed);
        BotAssignments preset;
        bot_difficulty_assignments(BOT_DIFFICULTY_NORMAL, &preset);
        game_bots_configure(g, &preset);
        game_bots_set_quota(g, 7, 0);
    } else if (arm == 2) {
        // Arm 2: Accuracy-heavy lever (Easy tactics 0.65, high accuracy 85, no slide-hop).
        game_bots_set_diversity(g, 0, port_seed);
        BotAssignments a;
        char *argv[] = {"difficulty=0.65", "accuracy=85", "attackTarget=on", "targetDistance=1400", "slideHop=off"};
        bot_parse_assignments(5, argv, &a);
        game_bots_configure(g, &a);
        game_bots_set_quota(g, 7, 0);
    } else {
        // Arm 3: Tactics-heavy lever (Challenging tactics 1.35, modest accuracy 34, slide-hop on).
        game_bots_set_diversity(g, 0, port_seed);
        BotAssignments a;
        char *argv[] = {"difficulty=1.35", "accuracy=34", "attackTarget=on", "targetDistance=1400", "slideHop=on"};
        bot_parse_assignments(5, argv, &a);
        game_bots_configure(g, &a);
        game_bots_set_quota(g, 7, 0);
    }
}

static void run_simulation(const int eps_per_map) {
    static const char *const k_sim_maps[6] = {
        "burg_new", "littletown", "sandstorm_v3", "subzero_new", "undergrowth", "freight"
    };
    static const char *const k_arm_names[4] = {
        "diverse_new_player", "uniform_normal_live", "lever_accuracy_heavy", "lever_tactics_heavy"
    };

    printf("\n[30Hz C11 Simulation: %d maps x %d seeds = %d episodes/arm, 60s/episode]\n", 6, eps_per_map, 6 * eps_per_map);

    ArmStats stats[4];
    memset(stats, 0, sizeof(stats));
    for (int a = 0; a < 4; a++) stats[a].name = k_arm_names[a];

    for (int m = 0; m < 6; m++) {
        const int key = map_catalog_index_of_key(k_sim_maps[m]);
        const cJSON *mjson = key >= 0 ? map_catalog_json((size_t) key) : NULL;
        if (!mjson) { printf("FAIL: missing map %s\n", k_sim_maps[m]); g_failures++; return; }
        const cJSON *maps[1] = {mjson};
        int modes[1] = {MODE_ID_FFA};
        Game g = {0};
        g_game = &g;
        game_configure(&g, NULL, maps, 1, modes, 1, NULL, 0, NULL, 0);
        g.hooks.send = sim_send;
        g.config.max_players = 8;
        g.round_length = 100000.0f;

        for (int arm = 0; arm < 4; arm++) {
            for (int ep = 0; ep < eps_per_map; ep++) {
                pcg32_srandom((uint64_t) (10007u * (unsigned) (m + 1) + 7919u * (unsigned) (ep + 1) + (unsigned) arm), 54u);
                game_bots_remove_all(&g);
                if (g.bots) {
                    g.bots->human_level_sum = 0;
                    g.bots->human_level_count = 0;
                    g.bots->long_run_rating = 0.0f;
                    g.bots->pending_rating_delta = 0.0f;
                    g.bots->match_locked = 0;
                }
                game_init(&g, 0, 0, 1);

                // Spawn Subject: New Player proxy (difficulty=0.82, accuracy=32, slideHop=off, class=0 Triggerman).
                BotAssignments subj_cfg;
                char *subj_argv[] = {"difficulty=0.82", "accuracy=32", "attackTarget=on", "targetDistance=1300", "slideHop=off", "class=0", "forceClass=on"};
                bot_parse_assignments(7, subj_argv, &subj_cfg);
                GameBot *subj = game_bots_add(&g, &subj_cfg, NULL, 0.0f);
                if (!subj) continue;
                subj->quota = 0; // non-quota subject

                configure_arm(&g, arm, 21015 + m);
                g.bots->quota_timer = 0.0f; // spawn lobby immediately

                reset_ep_telemetry(subj->uid, g_now);
                tick_game(&g, 60.0f, 30.0f);

                // Compute rank and pairwise duel wins vs the other bots in the lobby.
                int better_than = 0, tied_with = 0, total_opps = 0;
                int max_opp_kills = 0;
                for (int i = 0; i < g.bots->count; i++) {
                    const GameBot *b = &g.bots->list[i];
                    if (b->uid == subj->uid) continue;
                    int ok = 0;
                    for (int j = 0; j < g_opp_count; j++) if (g_opp_uids[j] == b->uid) { ok = g_opp_kills[j]; break; }
                    if (ok > max_opp_kills) max_opp_kills = ok;
                    if (g_subject_kills > ok) better_than++;
                    else if (g_subject_kills == ok) tied_with++;
                    total_opps++;
                }

                ArmStats *st = &stats[arm];
                st->episodes++;
                // Pairwise win rate: fraction of lobby opponents the new player out-fragged (ties = 0.5).
                st->duel_wins += better_than * 2 + tied_with;
                st->duel_total += total_opps * 2;
                // Top-half finish in FFA (beats at least half the lobby).
                if (better_than * 2 + tied_with >= total_opps) st->top_half_wins++;
                if (g_subject_kills >= max_opp_kills && g_subject_kills > 0) st->first_place_wins++;
                st->total_kills += g_subject_kills;
                st->total_deaths += g_subject_deaths;
                st->total_instant_deaths += g_subject_instant_deaths;
                if (g_first_contact_time >= 0.0) { st->sum_ttfc += g_first_contact_time; st->n_ttfc++; }
                if (g_first_kill_time >= 0.0) { st->sum_ttfk += g_first_kill_time; st->n_ttfk++; }

                const double kd = (double) g_subject_kills / (double) (g_subject_deaths > 0 ? g_subject_deaths : 1);
                if (kd < 0.35 || (g_subject_deaths >= 3 && g_subject_kills == 0)) st->blowouts++;
                else if (kd > 2.50 || (max_opp_kills > 0 && g_subject_kills > max_opp_kills * 2)) st->walkovers++;
            }
        }
        cleanup_game(&g);
    }

    printf("\n%-22s | %4s | %19s | %19s | %5s | %6s | %6s | %6s | %7s | %6s | %6s | %6s\n",
           "Arm", "Eps", "TopHalf WR (CI95)", "Duel WR (CI95)", "K/D", "TTFC_s", "TTFK_s", "D/ep", "InstDel", "Blow%", "Walk%", "RetPrx");
    printf("-----------------------+------+---------------------+---------------------+-------+--------+--------+--------+---------+--------+--------+-------\n");
    for (int a = 0; a < 4; a++) {
        const ArmStats *st = &stats[a];
        double th_p, th_lo, th_hi, dw_p, dw_lo, dw_hi;
        wilson_ci95(st->top_half_wins, st->episodes, &th_p, &th_lo, &th_hi);
        wilson_ci95(st->duel_wins / 2, st->duel_total / 2, &dw_p, &dw_lo, &dw_hi);
        const double kd = (double) st->total_kills / (double) (st->total_deaths > 0 ? st->total_deaths : 1);
        const double ttfc = st->n_ttfc ? st->sum_ttfc / (double) st->n_ttfc : -1.0;
        const double ttfk = st->n_ttfk ? st->sum_ttfk / (double) st->n_ttfk : -1.0;
        const double d_ep = st->episodes ? (double) st->total_deaths / (double) st->episodes : 0.0;
        const double inst = st->total_deaths ? 100.0 * (double) st->total_instant_deaths / (double) st->total_deaths : 0.0;
        const double blow = st->episodes ? 100.0 * (double) st->blowouts / (double) st->episodes : 0.0;
        const double walk = st->episodes ? 100.0 * (double) st->walkovers / (double) st->episodes : 0.0;
        const double ret = 100.0 - blow - walk;
        printf("%-22s | %4d | %5.1f%% [%4.1f,%4.1f] | %5.1f%% [%4.1f,%4.1f] | %5.2f | %6.2f | %6.2f | %6.2f | %6.1f%% | %5.1f%% | %5.1f%% | %5.1f%%\n",
               st->name, st->episodes, th_p * 100.0, th_lo * 100.0, th_hi * 100.0,
               dw_p * 100.0, dw_lo * 100.0, dw_hi * 100.0, kd, ttfc, ttfk, d_ep, inst, blow, walk, ret);
    }
}

int main(int argc, char **argv) {
    int do_sim = 0, eps_per_map = 20;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--sim")) {
            do_sim = 1;
            if (i + 1 < argc && atoi(argv[i + 1]) > 0) eps_per_map = atoi(argv[++i]);
        }
    }

    test_smooth_curve();
    test_47_instances();
    test_team_balance();
    test_anti_rubber_band();

    if (do_sim) run_simulation(eps_per_map);

    if (g_failures) {
        printf("\n%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("\nTest OK\n");
    return 0;
}
