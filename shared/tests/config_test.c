// WP-E custom game config (shared/src/game_config.c) against Krunker v7.1.4's own code:
// shared/tests/data/v7/config_cases.json holds what v7's setupGameConfig + applyConfig produce
// for each request (tools/kref/v7-config-dump.js); every serverConfig value, config.classes and
// the overridden weapon / class / effect entries must match. Then the KN-only parts: validation,
// server.cfg merging, the v7 bugs fixed, class overrides at spawn, map "config" on hosted /
// offline games, GAME_CONFIG sync, match votes and network rates.
// Run from the repository root: ./<build>/config_test
#include <shared.h>
#include <game_config.h>
#include <map_catalog.h>
#include <account.h>
#include <modes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ruleset.h>
#include <clan_recruit.h>
#include <js_int.h>

static int g_failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } \
} while (0)

#define MAX_SENT 2048
typedef struct {
    int uid, type;
    uint16_t length;
    uint8_t payload[NET_MAX_PAYLOAD];
} SentPacket;
static SentPacket g_sent[MAX_SENT];
static int g_sent_count;

static void test_send(Game *game, const int uid, const int type, const void *payload, const uint16_t length) {
    (void) game;
    if (g_sent_count >= MAX_SENT) return;
    SentPacket *p = &g_sent[g_sent_count++];
    p->uid = uid;
    p->type = type;
    p->length = length;
    memcpy(p->payload, payload, length);
}

static const SentPacket *last_sent(const int type, const int uid) {
    for (int i = g_sent_count - 1; i >= 0; i--) {
        if (g_sent[i].type == type && (uid == -100 || g_sent[i].uid == uid)) return &g_sent[i];
    }
    return NULL;
}

static cJSON *load(const char *path) {
    cJSON *json = NULL;
    char alt[512];
    snprintf(alt, sizeof(alt), "../%s", path);
    if (load_json_file(path, &json) && load_json_file(alt, &json)) return NULL;
    return json;
}

static int near(const double a, const double b) {
    return fabs(a - b) <= 1e-4 * fmax(1.0, fabs(b));
}

// A fresh authority game on `map` (default rotation weapons / classes).
static void game_on(Game *game, const cJSON *map) {
    memset(game, 0, sizeof(*game));
    static const cJSON *maps[1];
    maps[0] = map;
    game_configure(game, NULL, maps, 1, NULL, 0, NULL, 0, NULL, 0);
    game->hooks.send = test_send;
}

static void game_off(Game *game) {
    game_config_free(game);
    if (game->map) map_fini(game->map);
    if (game->mode) mode_fini(game->mode);
    free(game->weapons);
    free(game->classes);
    free(game->modes);
    memset(game, 0, sizeof(*game));
}

// One expected value: number / bool vs the KN value read back in v7 units.
static void check_value(const char *what, const GameConfigTable table, const void *entry, const cJSON *expect) {
    double num = 0.0;
    const char *str = NULL;
    if (!game_config_value(table, entry, expect->string, &num, &str)) return; // not kept by KN
    if (cJSON_IsString(expect)) {
        CHECK(str && !strcmp(str, expect->valuestring), "%s %s = \"%s\", v7 \"%s\"", what, expect->string, str ? str : "(null)", expect->valuestring);
    } else if (cJSON_IsBool(expect)) {
        CHECK((num != 0.0) == cJSON_IsTrue(expect), "%s %s = %g, v7 %s", what, expect->string, num, cJSON_IsTrue(expect) ? "true" : "false");
    } else if (cJSON_IsNumber(expect)) {
        const double want = expect->valuedouble;
        // lckCmYR: movement keeps a flag (ClassMovement.lock_pitch), the class camera its value
        // (ClassOverrides.lock_y_rot), which the value read back is
        CHECK(near(num, want), "%s %s = %g, v7 %g", what, expect->string, num, want);
    }
}

// The config's own value of weps / cls entry `id`'s `key` (the request, after setupGameConfig)
static int requested(const cJSON *cfg, const char *list, const int id, const char *key) {
    char index[16];
    snprintf(index, sizeof(index), "%d", id);
    const cJSON *entry = cJSON_GetObjectItem(cJSON_GetObjectItem(cfg, list), index);
    return entry && cJSON_GetObjectItemCaseSensitive(entry, key);
}

// A weapon / class value the config leaves alone is the base table's: v7.1.4's setupGameConfig
// produced the expectations, and Krunker v10.0.2 (the ruleset) rebalanced some defaults
// (doc/v10/gameplay.md sections 4-5), so those are compared with the v10 base entry instead.
static void check_entry(const char *what, const GameConfigTable table, const void *entry, const void *base, const cJSON *cfg,
                        const char *list, const int id, const cJSON *expect) {
    double base_num = 0.0;
    const char *str = NULL;
    if (!requested(cfg, list, id, expect->string) && cJSON_IsNumber(expect) &&
        game_config_value(table, base, expect->string, &base_num, &str) && !near(base_num, expect->valuedouble)) {
        cJSON *v10 = cJSON_CreateNumber(base_num);
        v10->string = expect->string;
        check_value(what, table, entry, v10);
        v10->string = NULL;
        cJSON_Delete(v10);
        return;
    }
    check_value(what, table, entry, expect);
}

static void check_case(const cJSON *c, const cJSON *map) {
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(c, "name"));
    const int host = cJSON_GetObjectItem(c, "host")->valueint;
    const int clamp = cJSON_GetObjectItem(c, "clamp")->valueint;
    const cJSON *request = cJSON_GetObjectItem(c, "request");
    const int setup = cJSON_IsTrue(cJSON_GetObjectItem(c, "setup"));
    cJSON *cfg = setup ? game_config_setup(host, request, NULL, 0) : cJSON_Duplicate(request, 1);

    if (setup) {
        static const char *const lists[2][2] = {{"setupMaps", "maps"}, {"setupModes", "modes"}};
        for (int l = 0; l < 2; l++) {
            const cJSON *want = cJSON_GetObjectItem(c, lists[l][0]);
            const cJSON *have = cJSON_GetObjectItem(cfg, lists[l][1]);
            char *a = cJSON_PrintUnformatted(want), *b = have ? cJSON_PrintUnformatted(have) : NULL;
            const int same = cJSON_IsNull(want) ? !have : (b && !strcmp(a, b));
            CHECK(same, "%s: setup %s %s, v7 %s", name, lists[l][1], b ? b : "(none)", a);
            cJSON_free(a);
            cJSON_free(b);
        }
    }

    Game game;
    game_on(&game, map);
    game_config_apply(&game, cfg, clamp, host);

    const cJSON *expect;
    char what[160];
    snprintf(what, sizeof(what), "%s: settings", name);
    cJSON_ArrayForEach(expect, cJSON_GetObjectItem(c, "settings")) {
        if (!strcmp(expect->string, "hitBoxPad") && !game.config.hitbox_pad_set) {
            CHECK(near(0.6, expect->valuedouble), "%s hitBoxPad: KN mode default 0.6, v7 %g", what, expect->valuedouble);
            continue;
        }
        check_value(what, GAME_CONFIG_SERVER, &game.config, expect);
    }
    CHECK(game.config.comp == cJSON_IsTrue(cJSON_GetObjectItem(c, "isComp")) || host == GAME_HOST_COMP, "%s: isComp", name);
    CHECK(game.config.mimic_pubs == cJSON_IsTrue(cJSON_GetObjectItem(c, "mimicPubs")), "%s: mimicPubs", name);
    CHECK(game.config.is_private == cJSON_IsTrue(cJSON_GetObjectItem(c, "private")), "%s: private", name);

    // config.classes (KN: 0 entries = every class, what resetClasses gives a custom game)
    const cJSON *classes = cJSON_GetObjectItem(c, "classes");
    if (!game.config.class_list_count) {
        // (v7's 16; the game's table also holds the KrunkNative Nettspend, CLASS_TABLE_COUNT)
        CHECK(cJSON_GetArraySize(classes) == CLASS_COUNT && game.class_count == CLASS_TABLE_COUNT, "%s: classes reset, v7 has %d", name, cJSON_GetArraySize(classes));
    } else {
        int ok = cJSON_GetArraySize(classes) == game.config.class_list_count;
        for (int i = 0; ok && i < game.config.class_list_count; i++) ok = cJSON_GetArrayItem(classes, i)->valueint == game.config.class_list[i];
        CHECK(ok, "%s: classes list", name);
    }

    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(c, "weps")) {
        const int id = atoi(entry->string);
        snprintf(what, sizeof(what), "%s: weapon %d", name, id);
        cJSON_ArrayForEach(expect, entry)
            check_entry(what, GAME_CONFIG_WEAPON, game.weapons[id], rules_weapon(id), cfg, "weps", id, expect);
    }
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(c, "cls")) {
        const int id = atoi(entry->string);
        snprintf(what, sizeof(what), "%s: class %d", name, id);
        cJSON_ArrayForEach(expect, entry)
            check_entry(what, GAME_CONFIG_CLASS, &game.classes[id], &rules_classes()[id], cfg, "cls", id, expect);
    }
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(c, "prks")) {
        const int id = atoi(entry->string);
        snprintf(what, sizeof(what), "%s: effect %d", name, id);
        cJSON_ArrayForEach(expect, entry) check_value(what, GAME_CONFIG_EFFECT, game.effects ? &game.effects[id] : &g_effects[id], expect);
    }
    cJSON_Delete(cfg);
    game_off(&game);
}

static void test_v7_cases(const cJSON *map) {
    printf("v7 reference cases (setupGameConfig + applyConfig)...\n");
    cJSON *cases = load("shared/tests/data/v7/config_cases.json");
    CHECK(cases && cJSON_GetArraySize(cases) > 10, "shared/tests/data/v7/config_cases.json");
    const cJSON *c;
    cJSON_ArrayForEach(c, cases) check_case(c, map);
    cJSON_Delete(cases);
}

static void test_tables(void) {
    printf("option tables...\n");
    size_t n = 0;
    game_config_options(GAME_CONFIG_SERVER, &n);
    CHECK(n == 95, "serverConfig has %zu entries, v7 85 + v10 hurtboxScale / noPvp / transferHostOnLeave / webhook + KrunkNative knOmWeps (Object Manager) + knTPCam (third person) + knClanWar / knClanA / knClanB + v10.0.3 rampFix (Solid Ramp Sides)", n);
    game_config_options(GAME_CONFIG_CLASS, &n);
    CHECK(n == 80, "classConfig has %zu entries, v7 79 + v10 hurtboxScale", n);
    game_config_options(GAME_CONFIG_WEAPON, &n);
    CHECK(n == 48, "weaponConfig has %zu entries, v7 48", n);
    game_config_options(GAME_CONFIG_EFFECT, &n);
    CHECK(n == 5, "effectConfig has %zu entries, v7 5", n);
    const GameConfigOption *o = game_config_find_option(GAME_CONFIG_SERVER, "maxPlayers");
    CHECK(o && o->max == 10 && o->max_p == 16 && o->max_f == 20 && o->max_d == 50 && o->max_g == 6, "maxPlayers columns");
    o = game_config_find_option(GAME_CONFIG_SERVER, "gravMlt");
    CHECK(o && o->min == 0.0f, "gravMlt min 0 (v3 0.1)");
    CHECK(!game_config_find_option(GAME_CONFIG_SERVER, "requireCaptcha") && !game_config_find_option(GAME_CONFIG_SERVER, "maxPS"), "removed keys");
    CHECK(!strcmp(game_host_type_name(GAME_HOST_RAID), "Raid Server Setup") && !game_host_type_name(5), "host types");
}

static void test_validate(void) {
    printf("validateConfigs...\n");
    struct { const char *json, *error; } cases[] = {
        {"{}", NULL},
        {"{\"modes\":[0,4]}", NULL},
        {"{\"modes\":[99]}", "Invalid Mode in Config."},
        {"{\"settings\":{\"foo\":1}}", "Invalid Setting in Config."},
        {"{\"settings\":{\"gravMlt\":\"x\"}}", "Invalid Config Value. (Set: Gravity)"},
        {"{\"settings\":{\"maxPlayers\":51}}", "Config Value out of Range. (Set: Players)"},
        {"{\"settings\":{\"maxPlayers\":50,\"tmSize\":2}}", NULL},
        {"{\"settings\":{\"tmSize\":4}}", "Config Value out of Range. (Set: Team Size)"},
        {"{\"weps\":{\"0\":{\"bogus\":1}}}", "Invalid Setting in weaponConfig. (ID: 0)"},
        {"{\"weps\":{\"0\":{\"dmg\":201}}}", "weaponConfig Value out of Range. (ID: 0, Set: Damage)"},
        {"{\"cls\":{\"1\":{\"aID\":\"a<b\"}}}", "Invalid classConfig Value. (ID: 1, Set: Custom Asset)"},
        {"{\"cls\":{\"1\":{\"camType\":7}}}", "Config Value out of Range. (ID: 1, Set: Type)"},
        {"{\"prks\":{\"2\":{\"max\":11}}}", "effectConfig Value out of Range. (ID: 2, Set: Max Limit)"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cJSON *json = cJSON_Parse(cases[i].json);
        const char *e = game_config_validate(json);
        CHECK(cases[i].error ? (e && !strcmp(e, cases[i].error)) : !e, "validate %s: \"%s\", want \"%s\"", cases[i].json, e ? e : "(ok)", cases[i].error ? cases[i].error : "(ok)");
        cJSON_Delete(json);
    }
    // config.classes: the table's last id is KrunkNative's Nettspend (CLASS_ID_NETTSPEND, after v10's CLASS_COUNT);
    // one past it is not a class
    for (int id = CLASS_ID_NETTSPEND; id <= CLASS_TABLE_COUNT; id++) {
        char text[48];
        snprintf(text, sizeof(text), "{\"classes\":[%d]}", id);
        cJSON *json = cJSON_Parse(text);
        const char *e = game_config_validate(json);
        const int want_ok = id < CLASS_TABLE_COUNT;
        CHECK(want_ok ? !e : (e && !strcmp(e, "Invalid Class in Config.")), "validate %s: \"%s\"", text, e ? e : "(ok)");
        cJSON_Delete(json);
    }
    // v7 bug fixed: "Too much data" measures the JSON
    cJSON *big = cJSON_CreateObject(), *weps = cJSON_AddObjectToObject(big, "weps");
    for (int i = 0; i < 2000; i++) {
        char id[16];
        snprintf(id, sizeof(id), "%d", i);
        cJSON *w = cJSON_AddObjectToObject(weps, id);
        cJSON_AddNumberToObject(w, "dmg", 1);
    }
    const char *e = game_config_validate(big);
    CHECK(e && !strcmp(e, "weaponConfig - Too much data."), "a 15000+ character weps is rejected (%s)", e ? e : "ok");
    cJSON_Delete(big);
}

static void test_recruit_fields(void) {
    /* deob-10.0.7.js:96870-96873: Number("10 ") is 10, and a blank box is 0 */
    CHECK(clan_recruit_level_ok("10 ") && clan_recruit_level_ok(" 200") && clan_recruit_level_ok(" ") && clan_recruit_level_ok(""),
          "a level keeps the spaces around it");
    CHECK(!clan_recruit_level_ok("10a") && !clan_recruit_level_ok("10.5") && !clan_recruit_level_ok("201") && !clan_recruit_level_ok("-1"),
          "a level is a whole number 0..200");
    CHECK(clan_recruit_kd_ok("1.5 ") && clan_recruit_kd_ok("99.99") && clan_recruit_kd_ok(""), "a K/D keeps the spaces around it");
    CHECK(!clan_recruit_kd_ok("100") && !clan_recruit_kd_ok("-0.1") && !clan_recruit_kd_ok("1.5x"), "a K/D stops at 99.99");
    /* chngMapFunds: parseInt, so a scientific amount is not a thousand */
    CHECK(js_parse_int("1e3") == 1 && js_parse_int("15.9") == 15 && js_parse_int("  -20") == -20 && js_parse_int("") == 0,
          "parseInt stops at the first non-digit");
    CHECK(js_list_price("10e2") == 10 && js_list_price("1e2") == 1 && js_list_price("15.9") == 15 && js_list_price("") == 0 &&
              js_list_price("-3") == 0,
          "a listing price stops at the first letter");
    CHECK(js_loot_share("") == 0 && js_loot_share("1e2") == 1 && js_loot_share("150") == 100 && js_loot_share("-5") == 0 &&
              js_loot_share("40") == 40,
          "a cleared top share is 0 and the rest is 100");
    CHECK(js_floor_tenth("1e2") == 10 && js_floor_tenth("15") == 1 && js_floor_tenth("15.9") == 1 && js_floor_tenth("-4") == 0 &&
              js_floor_tenth("9") == 0,
          "a clan deposit fee is floor of 10 percent of the number");
    /* the gift dialog: Number, then Math.ceil(0.1 * amount), shown with toLocaleString */
    char shown[48];
    js_locale_en(shown, sizeof shown, js_gift_amount("1e2"));
    CHECK(js_gift_amount("1e2") == 100 && js_gift_fee(js_gift_amount("1e2")) == 10 && !strcmp(shown, "100"),
          "1e2 is 100 KR with a 10 KR fee (%s)", shown);
    js_locale_en(shown, sizeof shown, js_gift_amount("10.4"));
    CHECK(js_gift_fee(js_gift_amount("10.4")) == 2 && !strcmp(shown, "10.4"), "10.4 KR has a 2 KR fee (%s)", shown);
    js_locale_en(shown, sizeof shown, js_gift_amount("1000") + js_gift_fee(js_gift_amount("1000")));
    CHECK(js_gift_fee(15) == 2 && js_gift_fee(10) == 1 && js_gift_fee(29) == 3 && !strcmp(shown, "1,100"),
          "an integer gift fee matches the ceil, and the total is grouped (%s)", shown);
    js_locale_en(shown, sizeof shown, 1000.5 + js_gift_fee(1000.5));
    CHECK(js_gift_fee(1000.5) == 101 && !strcmp(shown, "1,101.5"), "a fractional total keeps its fraction (%s)", shown);
    js_number_text(shown, sizeof shown, js_giveaway_total("10.4"));
    CHECK(!strcmp(shown, "12.4"), "a giveaway of 10.4 shows 12.4 (%s)", shown);
    js_number_text(shown, sizeof shown, js_giveaway_total("1e2"));
    CHECK(!strcmp(shown, "110"), "a giveaway of 1e2 totals 110 (%s)", shown);
    js_number_text(shown, sizeof shown, js_giveaway_total("1000"));
    CHECK(!strcmp(shown, "1100") && js_giveaway_total("15") == 17, "a whole giveaway total is not grouped (%s)", shown);
    char trimmed[32];
    js_trim_copy("  hi  ", trimmed, sizeof trimmed);
    CHECK(!strcmp(trimmed, "hi"), "a post drops the spaces around it (%s)", trimmed);
    js_trim_copy("\thello\n", trimmed, sizeof trimmed);
    CHECK(!strcmp(trimmed, "hello"), "a tab is trimmed (%s)", trimmed);
    js_trim_copy("\t\t", trimmed, sizeof trimmed);
    CHECK(!trimmed[0], "a line of tabs is not a post");
    js_trim_copy("\xc2\xa0x\xc2\xa0", trimmed, sizeof trimmed);
    CHECK(!strcmp(trimmed, "x"), "a no-break space is trimmed (%s)", trimmed);
}

static void test_inputs_and_merge(void) {
    printf("input names (sanitizeStr, as applyConfig stores it), server.cfg merge...\n");
    GameConfig g = g_default_game_config;
    cJSON *cfg = cJSON_Parse("{\"nameTeam1\":\"<b>Hi</b>\",\"nameTeam2\":\"A very long team name here\",\"nameTeam3\":\"ok-name|x\",\"nameTeam4\":\"\",\"nameTeam5\":\"Caf\\u00e9 #1\"}");
    game_config_read(&g, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    CHECK(!strcmp(g.team_names[1], "bHi/b"), "sanitizeStr keeps the slash (%s)", g.team_names[1]);
    CHECK(!strcmp(g.team_names[2], "A very long team name here"), "a long name is not cut to 16 (%s)", g.team_names[2]);
    CHECK(!strcmp(g.team_names[3], "ok-name|x") && g.team1_name == g.team_names[1] && !strcmp(g.team2_name, g.team_names[2]), "team names (%s)", g.team_names[3]);
    CHECK(!strcmp(g.team_names[4], "Delta"), "an empty name is the default (%s)", g.team_names[4]);
    CHECK(!strcmp(g.team_names[5], "Caf #1"), "non-ASCII is dropped, the rest kept (%s)", g.team_names[5]);
    cJSON_Delete(cfg);

    g = g_default_game_config;
    game_config_sync_teams(&g);
    cfg = cJSON_Parse("{\"gameTime\":7,\"canSlide\":false,\"gravMlt\":5,\"t4Dmg\":0.5,\"hitBoxPad\":-1,\"bogus\":1,\"jumpMlt\":\"x\"}");
    const int applied = game_config_merge(&g, cfg, GAME_CONFIG_CLAMP_DEDICATED);
    CHECK(applied == 5, "merge applies the known keys of the right type (%d)", applied);
    CHECK(g.game_time == 7 && !g.can_slide && g.gravity_mlt == 2.0f && g.team_damage[4] == 0.5f, "merged values");
    CHECK(g.hitbox_pad == -1.0f && g.hitbox_pad_set, "hitBoxPad set");
    CHECK(g.max_players == g_default_game_config.max_players && g.jump_mlt == 1.0f && g.health_regen, "absent keys keep the server's values");
    cJSON_Delete(cfg);

    cJSON *round = game_config_write(&g);
    GameConfig back = g_default_game_config;
    game_config_read(&back, round, GAME_CONFIG_CLAMP_DEDICATED, GAME_HOST_CUSTOM);
    cJSON *again = game_config_write(&back);
    char *a = cJSON_PrintUnformatted(round), *b = cJSON_PrintUnformatted(again);
    CHECK(!strcmp(a, b), "write -> read -> write is stable");
    cJSON_free(a);
    cJSON_free(b);
    cJSON_Delete(round);
    cJSON_Delete(again);
}

// v10.0.3 applyConfig's comp rosters and paid upgrades (deob-10.0.3.js:216139-216156, :216372-216381)
static void test_rosters_and_upgrades(void) {
    printf("comp rosters, lockedTeams, maxPS / promServ...\n");
    GameConfig g = g_default_game_config;
    // a 65-character name and a non-string are dropped (1..64 characters); with isComp the rosters lock the teams
    cJSON *cfg = cJSON_Parse("{\"isComp\":true,\"teams\":[[\"alice\",\"\",5,\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"],[\"bob\"]],"
                             "\"specs\":[\"carol\"],\"maxPS\":1}");
    game_config_read(&g, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    CHECK(g.comp && g.locked_teams && g.max_ps && !g.prom_serv, "rosters lock the teams, maxPS kept (locked %d maxPS %d)", g.locked_teams, g.max_ps);
    cJSON *out = game_config_write(&g);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(out, "lockedTeams")) && cJSON_IsTrue(cJSON_GetObjectItem(out, "maxPS")) &&
              cJSON_IsFalse(cJSON_GetObjectItem(out, "promServ")) && !cJSON_GetObjectItem(out, "teams"),
          "written: lockedTeams, maxPS, promServ false; the rosters are not");
    cJSON_Delete(out);

    Game game;
    memset(&game, 0, sizeof(game));
    game.config = g;
    game_config_host(&game, cfg, GAME_HOST_CUSTOM);
    CHECK(game_config_roster_team(&game, "alice") == 1 && game_config_roster_team(&game, "bob") == 2 &&
              !game_config_roster_team(&game, "carol") && !game_config_roster_team(&game, ""),
          "getAccountTeamIndex + 1: alice 1, bob 2, a spec or a stranger 0");
    game.config.comp = 0;
    CHECK(!game_config_roster_team(&game, "alice"), "outside a comp lobby: no roster team");
    game_config_free(&game);
    cJSON_Delete(cfg);

    // no rosters (or not comp): lockedTeams only from cfg.lockedTeams; empty lists lock nothing
    g = g_default_game_config;
    cfg = cJSON_Parse("{\"teams\":[[\"alice\"],[]],\"promServ\":true}");
    game_config_read(&g, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    CHECK(!g.locked_teams && g.prom_serv && !g.max_ps, "rosters of a non-comp lobby lock nothing (accountTeams needs isComp)");
    cJSON_Delete(cfg);
    g = g_default_game_config;
    cfg = cJSON_Parse("{\"isComp\":true,\"teams\":[[],[\"\"]],\"lockedTeams\":1}");
    game_config_read(&g, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    CHECK(g.locked_teams && !game_config_roster_given(cfg), "empty rosters: no accountTeams; cfg.lockedTeams still locks");
    cJSON_Delete(cfg);
}

// v10's applyConfig(config, accType) (deob-10.0.7.js:191282): a hosted game's numbers are clamped by the host's
// getAccountType (featured 3 maxF, premium 2 maxP, account 1 max, guest 0 maxG), the brain's hostAccType
static void test_host_clamp(void) {
    printf("hostAccType clamps...\n");
    static const struct {
        const char *request;
        int clamp, max_players;
    } cases[] = {
        {"{\"maxPlayers\":20}", GAME_CONFIG_CLAMP_HOSTED, 20},                    // no hostAccType: a node's own request, maxF
        {"{\"maxPlayers\":20,\"hostAccType\":3}", GAME_CONFIG_CLAMP_HOSTED, 20}, // featured: maxF 20
        {"{\"maxPlayers\":20,\"hostAccType\":2}", GAME_CONFIG_CLAMP_PRIVATE, 16}, // premium: maxP 16
        {"{\"maxPlayers\":20,\"hostAccType\":1}", GAME_CONFIG_CLAMP_PUBLIC, 10}, // an account: max 10
        {"{\"maxPlayers\":20,\"hostAccType\":0}", GAME_CONFIG_CLAMP_GUEST, 6},   // a guest: maxG 6
        {"{\"maxPlayers\":20,\"hostAccType\":9}", GAME_CONFIG_CLAMP_HOSTED, 20}, // out of range: maxF
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cJSON *request = cJSON_Parse(cases[i].request);
        const int clamp = game_config_host_clamp(request);
        GameConfig g = g_default_game_config;
        game_config_read(&g, request, clamp, GAME_HOST_CUSTOM);
        CHECK(clamp == cases[i].clamp && g.max_players == cases[i].max_players, "%s: clamp %d (want %d), maxPlayers %d (want %d)",
              cases[i].request, clamp, cases[i].clamp, g.max_players, cases[i].max_players);
        cJSON_Delete(request);
    }
}

static Player *spawn(Game *game, const int uid, const int class_index) {
    Player *p = player_init(game);
    p->uid = uid;
    p->class_index = class_index;
    game_players_add(game, p);
    player_spawn(p);
    return p;
}

static void test_class_overrides(const cJSON *map) {
    printf("class / weapon / effect overrides in play...\n");
    Game game;
    game_on(&game, map);
    game_init(&game, 0, 0, 1);
    cJSON *cfg = cJSON_Parse("{\"cls\":{\"0\":{\"health\":250,\"speed\":1.5,\"name\":\"Tank\",\"canShoot\":false,\"secondary\":false},"
                             "\"1\":{\"camType\":\"2\",\"movSch\":\"6\",\"arA\":0.03}},"
                             "\"weps\":{\"1\":{\"ammo\":99,\"rate\":200,\"name\":\"Hose\"}},\"prks\":{\"0\":{\"max\":3}},\"healthMlt\":2}");
    game_config_apply(&game, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    Player *p = spawn(&game, 1, 0);
    CHECK(p->max_health == 500, "cls health 250 x healthMlt 2 = %d", p->max_health);
    CHECK(fabsf(p->speed - 1.5f) < 1e-6f, "cls speed");
    CHECK(!strcmp(game.classes[0].name, "Tank") && !class_overrides(&game.classes[0])->can_shoot, "cls name / canShoot");
    CHECK(p->loadout_size == 2, "secondary off: primary + knife (%d)", p->loadout_size);
    CHECK(p->weapon && p->weapon->ammo == 99 && fabsf(p->weapon->rate - 0.2f) < 1e-6f && !strcmp(p->weapon->name, "Hose"), "weps on the spawned AR");
    CHECK(rules_weapon(1)->ammo != 99 && strcmp(rules_weapon(1)->name, "Hose"), "the base table is untouched");
    CHECK(class_overrides(&game.classes[1])->cam_type == 2 && game.classes[1].movement.scheme == 6 && near(game.classes[1].movement.air_accel, 0.03), "camera / movement scheme");
    CHECK(!game.classes[2].ext.set && class_overrides(&game.classes[2])->can_shoot && class_overrides(&game.classes[2])->ortho_f == 50.0f, "untouched classes read the v7 defaults");
    CHECK(game.effects && game.effects[0].max == 3 && g_effects[0].max != 3, "prks on the game's effect table");

    // a new apply without overrides is back on the base tables
    cJSON *plain = cJSON_Parse("{}");
    game_config_apply(&game, plain, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    CHECK(game.weapons[1] == rules_weapon(1) && game.classes[0].health == rules_classes()[0].health && !game.classes[0].ext.set && !game.effects, "overrides reset");
    // rampFix (v10.0.3 "Solid Ramp Sides", deob-10.0.3.js:20068-20075): def false, defC true (a comp host's default)
    CHECK(!game.config.ramp_fix, "rampFix: off by default");
    game_config_apply(&game, plain, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_COMP);
    CHECK(game.config.ramp_fix, "rampFix: on by default in a comp game (defC)");
    cJSON_Delete(plain);

    // config.classes: classes[0] when the pick is not listed
    cJSON *list = cJSON_Parse("{\"classes\":[9,1]}");
    game_config_apply(&game, list, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    Player *q = spawn(&game, 2, 0);
    CHECK(q->class_index == 9, "class 0 not in [9,1] -> 9 (%d)", q->class_index);
    Player *r = spawn(&game, 3, 1);
    CHECK(r->class_index == 1, "a listed class stays (%d)", r->class_index);
    cJSON_Delete(list);
    cJSON_Delete(cfg);
    game_off(&game);
}

static void test_map_config(cJSON *sandstorm) {
    printf("embedded map config (hosted / offline sandbox, public)...\n");
    cJSON *eterno = load("assets/maps/custom/eterno_jump.json");
    cJSON *plaza = load("assets/maps/custom/Krunk_Plaza.json");
    CHECK(eterno && plaza, "custom maps load");
    if (!eterno || !plaza) return;

    // public game: the map's config is a host preset only
    Game pub;
    game_on(&pub, eterno);
    game_init(&pub, 0, 0, 1);
    CHECK(pub.ready && pub.config.game_time == g_default_game_config.game_time && !pub.config.class_list_count && pub.classes[9].wall_jump == rules_classes()[9].wall_jump,
          "a public game ignores the map config");
    game_off(&pub);

    // the offline sandbox / a hosted game: setupGameConfig(0, map config) -> applyConfig(cfg, 3, 0)
    const cJSON *maps[3] = {eterno, plaza, sandstorm};
    const cJSON **list = malloc(sizeof(maps));
    memcpy(list, maps, sizeof(maps));
    Game game;
    memset(&game, 0, sizeof(game));
    game_configure(&game, NULL, list, 3, NULL, 0, NULL, 0, NULL, 0);
    game.hooks.send = test_send;
    game_config_host(&game, NULL, GAME_HOST_CUSTOM);
    game_init(&game, 0, 0, 1);
    CHECK(game.ready && game.config.game_time == 0 && game.config.max_players == 20 && game.config.head_clip_fix, "eterno_jump settings: gameTime 0, maxPlayers 20, headClipFix");
    CHECK(game.config.class_list_count == 1 && game.config.class_list[0] == 9 && !game.classes[9].wall_jump, "eterno_jump classes [9], cls 9 wallJ false");
    CHECK(game_config_is_custom(&game), "the sandbox is a custom game (isCustom)");

    game_init(&game, 1, 0, 1);
    CHECK(game.ready && game.classes[0].health == 120 && class_overrides(&game.classes[0])->cam_type == 3 && game.classes[0].movement.scheme == 7,
          "Krunk_Plaza cls 0: health 120, camType 3, movSch 7");
    CHECK(game.classes[3].movement.scheme == 6 && !strcmp(game.classes[3].name, "Farreri") && !strcmp(class_overrides(&game.classes[3])->asset_id, "48931cq"),
          "Krunk_Plaza cls 3: the vehicle class (%s)", game.classes[3].name);
    CHECK(game.config.class_list_count == 13 && game.config.max_players == 20 && game.config.game_time == 0 && game.config.wall_jump == 0.0f &&
          game.config.warmup_time == 0.0f && game.config.jump_mlt == 1.0f, "Krunk_Plaza: 13 classes, its settings, v7 defaults for the rest");
    CHECK(game.weapons[0]->ammo == 1 && fabsf(game.weapons[0]->reload_time - 5.0f) < 1e-6f && game.effects && game.effects[5].max == 10, "Krunk_Plaza weps / prks");

    game_init(&game, 2, 0, 1);
    CHECK(game.ready && game.config.game_time == g_default_game_config.game_time && !game.config.class_list_count && game.classes[0].health == rules_classes()[0].health,
          "a map without config: back to the sandbox's own settings");

    // the host's request wins over the map preset
    cJSON *request = cJSON_Parse("{\"gameTime\":9,\"cls\":{\"9\":{\"health\":33}}}");
    game_config_host(&game, request, GAME_HOST_CUSTOM);
    cJSON_Delete(request);
    game_init(&game, 0, 0, 1);
    CHECK(game.config.game_time == 9 && game.config.max_players == 20 && game.classes[9].health == 33, "host settings over eterno_jump's");
    game_off(&game);
    cJSON_Delete(eterno);
    cJSON_Delete(plaza);
}

// v10 Force Default Settings (createPrivateRoom's defaultSetts, deob-10.0.7.js:204709): toggleDefault hides the
// forcedSettings block (modes, classes, the serverConfig rows, weps / cls / prks, :219764-219779, :219967-220145),
// so with the switch on (or KR Rewards, which "forces the Server to use Default Settings", :204284) every round
// plays the map's own config, or the defaults on a map without one. The Server tab (private, passCode, the paid
// upgrades) still applies.
static void test_default_setts(cJSON *sandstorm) {
    printf("Force Default Settings: the host's game settings are ignored, the map's own config applies...\n");
    cJSON *eterno = load("assets/maps/custom/eterno_jump.json");
    CHECK(eterno != NULL, "eterno_jump loads");
    if (!eterno) return;
    const cJSON *maps[2] = {eterno, sandstorm};
    Game game;
    memset(&game, 0, sizeof(game));
    game_configure(&game, NULL, memcpy(malloc(sizeof(maps)), maps, sizeof(maps)), 2, NULL, 0, NULL, 0, NULL, 0);
    game.hooks.send = test_send;

    static const char *const host_rows = "\"gameTime\":9,\"maxPlayers\":7,\"classes\":[0,1],\"cls\":{\"9\":{\"health\":33}},"
                                         "\"weps\":{\"0\":{\"ammo\":77}},\"private\":true,\"maxPS\":true";
    char text[512];
    snprintf(text, sizeof(text), "{\"defaultSetts\":true,%s}", host_rows);
    cJSON *request = cJSON_Parse(text);
    game_config_host(&game, request, GAME_HOST_CUSTOM);
    cJSON_Delete(request);
    game_init(&game, 0, 0, 1);
    CHECK(game.ready && game.config.game_time == 0 && game.config.max_players == 20, "defaultSetts: eterno_jump's gameTime 0 / maxPlayers 20, not the host's 9 / 7 (%g, %d)",
          (double) game.config.game_time, game.config.max_players);
    CHECK(game.config.class_list_count == 1 && game.config.class_list[0] == 9, "defaultSetts: eterno_jump's classes [9], not the host's [0, 1]");
    CHECK(game.classes[9].health == rules_classes()[9].health && !game.classes[9].wall_jump && game.weapons[0]->ammo != 77,
          "defaultSetts: the host's cls / weps are dropped, the map's cls 9 wallJ false applies");
    CHECK(game.config.is_private && game.config.max_ps, "defaultSetts: the Server tab (private, 40 Player Server) still applies");
    game_init(&game, 1, 0, 1);
    CHECK(game.ready && game.config.game_time == g_default_game_config.game_time && !game.config.class_list_count && game.config.is_private,
          "defaultSetts on a map without config: the defaults, not the host's gameTime");

    snprintf(text, sizeof(text), "{\"krRewards\":true,%s}", host_rows);
    request = cJSON_Parse(text);
    game_config_host(&game, request, GAME_HOST_CUSTOM);
    cJSON_Delete(request);
    game_init(&game, 0, 0, 1);
    CHECK(game.config.game_time == 0 && game.config.class_list_count == 1 && game.classes[9].health == rules_classes()[9].health,
          "krRewards forces the default settings too");

    snprintf(text, sizeof(text), "{\"defaultSetts\":false,%s}", host_rows);
    request = cJSON_Parse(text);
    game_config_host(&game, request, GAME_HOST_CUSTOM);
    cJSON_Delete(request);
    game_init(&game, 0, 0, 1);
    CHECK(game.config.game_time == 9 && game.config.max_players == 7 && game.classes[9].health == 33 && game.config.class_list_count == 2,
          "defaultSetts off: the host's settings win over the map's");
    game_off(&game);
    cJSON_Delete(eterno);
}

static void test_mimic_pubs(cJSON *sandstorm) {
    printf("mimicPubs (game.isPubType): a host's request (operator preset, Host Game) and forced hosts carry it, a map's settings do not...\n");
    // setupGameConfig: forceDat (Zombies) sets it, overDat (Comp) has no key, a custom host keeps the request's
    cJSON *request = cJSON_Parse("{\"mimicPubs\":true}");
    cJSON *zombies = game_config_setup(GAME_HOST_ZOMBIES, NULL, NULL, 1);
    cJSON *comp = game_config_setup(GAME_HOST_COMP, request, NULL, 1);
    cJSON *custom = game_config_setup(GAME_HOST_CUSTOM, request, NULL, 1);
    CHECK(zombies && cJSON_IsTrue(cJSON_GetObjectItem(zombies, "mimicPubs")), "Zombies (forceDat) mimics pubs");
    CHECK(comp && !cJSON_IsTrue(cJSON_GetObjectItem(comp, "mimicPubs")), "Comp (overDat) never mimics pubs");
    CHECK(custom && cJSON_IsTrue(cJSON_GetObjectItem(custom, "mimicPubs")), "a custom host keeps the mimicPubs of its request");
    cJSON_Delete(zombies);
    cJSON_Delete(comp);
    cJSON_Delete(custom);
    cJSON_Delete(request);

    // a published map's embedded settings cannot set it
    cJSON *map_config = cJSON_Parse("{\"settings\":{\"mimicPubs\":true,\"gameTime\":5}}");
    cJSON *from_map = game_config_from_map(map_config);
    CHECK(from_map && !cJSON_GetObjectItem(from_map, "mimicPubs") && cJSON_GetObjectItem(from_map, "gameTime"), "a map's settings never set mimicPubs");
    cJSON_Delete(from_map);
    cJSON_Delete(map_config);

    // game.isPubType() = !hasHost() || mimicPubs, read on every round of a hosted game
    const cJSON *maps[1] = {sandstorm};
    Game pub;
    memset(&pub, 0, sizeof(pub));
    game_configure(&pub, NULL, memcpy(malloc(sizeof(maps)), maps, sizeof(maps)), 1, NULL, 0, NULL, 0, NULL, 0);
    pub.hooks.send = test_send;
    game_init(&pub, 0, 0, 1);
    CHECK(pub.ready && game_is_pub_type(&pub) && !game_config_is_custom(&pub), "a public game is a pub-type game");
    game_off(&pub);

    Game hosted;
    memset(&hosted, 0, sizeof(hosted));
    game_configure(&hosted, NULL, memcpy(malloc(sizeof(maps)), maps, sizeof(maps)), 1, NULL, 0, NULL, 0, NULL, 0);
    hosted.hooks.send = test_send;
    request = cJSON_Parse("{\"mimicPubs\":true}");
    game_config_host(&hosted, request, GAME_HOST_CUSTOM);
    cJSON_Delete(request);
    for (int round = 0; round < 2; round++) {
        game_init(&hosted, 0, 0, 1);
        CHECK(hosted.ready && game_config_is_custom(&hosted) && game_is_pub_type(&hosted), "a hosted game with mimicPubs is a pub-type game (round %d)", round + 1);
    }
    game_off(&hosted);

    Game plain;
    memset(&plain, 0, sizeof(plain));
    game_configure(&plain, NULL, memcpy(malloc(sizeof(maps)), maps, sizeof(maps)), 1, NULL, 0, NULL, 0, NULL, 0);
    plain.hooks.send = test_send;
    game_config_host(&plain, NULL, GAME_HOST_CUSTOM);
    game_init(&plain, 0, 0, 1);
    CHECK(plain.ready && game_config_is_custom(&plain) && !game_is_pub_type(&plain), "a hosted game without mimicPubs is not a pub-type game");
    game_off(&plain);
}

static void test_sync(const cJSON *map) {
    printf("GAME_CONFIG / NETWORK_DATA sync...\n");
    Game server, client;
    game_on(&server, map);
    game_on(&client, map);
    cJSON *cfg = cJSON_Parse("{\"gameTime\":13,\"nameTeam1\":\"Reds\",\"classes\":[2,3],\"weps\":{\"1\":{\"ammo\":77}},"
                             "\"cls\":{\"2\":{\"camType\":1,\"speedX\":0}},\"prks\":{\"1\":{\"timer\":99}},\"padding\":\""
                             "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
                             "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
                             "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
                             "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
                             "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
                             "\"}");
    game_config_apply(&server, cfg, GAME_CONFIG_CLAMP_HOSTED, GAME_HOST_CUSTOM);
    cJSON_Delete(cfg);
    g_sent_count = 0;
    game_config_send(&server, 5);
    int chunks = 0, applied = 0;
    for (int i = 0; i < g_sent_count; i++) {
        if (g_sent[i].type == NET_PACKET_GAME_CONFIG) {
            chunks++;
            applied += game_config_receive(&client, g_sent[i].payload, g_sent[i].length);
        }
    }
    CHECK(chunks >= 1 && applied == 1, "GAME_CONFIG chunks %d, applied %d", chunks, applied);
    CHECK(client.config.game_time == 13 && !strcmp(client.config.team1_name, "Reds") && client.config.class_list_count == 2, "client settings");
    CHECK(client.weapons[1]->ammo == 77 && class_overrides(&client.classes[2])->cam_type == 1 && client.effects && client.effects[1].timer == 99.0f, "client tables");
    CHECK(client.classes[2].movement.speed_x > 0.0f && client.classes[2].movement.speed_x < 1e-5f, "speedX 0 kept as an explicit 0");
    CHECK(last_sent(NET_PACKET_NETWORK_DATA, 5) != NULL, "NETWORK_DATA follows");

    // an INIT without GAME_CONFIG first (older server): the client plays the defaults
    game_config_on_init(&client); // this INIT had one
    CHECK(client.config.game_time == 13, "kept for the INIT it came with");
    game_config_on_init(&client); // the next INIT had none
    CHECK(client.config.game_time == g_default_game_config.game_time && client.weapons[1] == rules_weapon(1) && !client.effects, "reset without GAME_CONFIG");
    game_off(&server);
    game_off(&client);
}

static const NetMatchVoteStatePacket *votes_to(const int uid) {
    const SentPacket *p = last_sent(NET_PACKET_MATCH_VOTE_STATE, uid);
    return p && p->length == sizeof(NetMatchVoteStatePacket) ? (const NetMatchVoteStatePacket *) p->payload : NULL;
}

static void test_votes(void) {
    printf("endData.mts / maVote / init tally...\n");
    cJSON *maps_json[4];
    const char *names[4] = {"assets/maps/official/10_kanji.json", "assets/maps/official/00_burg.json", "assets/maps/official/12_lumber.json", "assets/maps/official/21_arena.json"};
    for (int i = 0; i < 4; i++) {
        maps_json[i] = load(names[i]);
        CHECK(maps_json[i] != NULL, "%s", names[i]);
        if (!maps_json[i]) return;
    }
    const cJSON **list = malloc(4 * sizeof(cJSON *));
    memcpy(list, maps_json, 4 * sizeof(cJSON *));
    int *modes = malloc(3 * sizeof(int));
    modes[0] = MODE_ID_FFA;
    modes[1] = 2;  // tdm
    modes[2] = 33; // only arena offers it (config.modes [33])
    Game game;
    memset(&game, 0, sizeof(game));
    game_configure(&game, NULL, list, 4, modes, 3, NULL, 0, NULL, 0);
    game.hooks.send = test_send;
    game_init(&game, 0, 0, 1);

    // a public game: genMatchList over each map's config.modes ∩ the rotation, FFA first
    for (int round = 0; round < 20; round++) {
        g_sent_count = 0;
        game.end_timer = 0.0f;
        game_end_round(&game);
        const NetMatchVoteStatePacket *v = votes_to(NET_TARGET_ALL);
        CHECK(v && v->count >= 2 && v->count <= NET_MATCH_PICKS && v->voted == -1, "MATCH_VOTE_STATE to everyone (%d picks)", v ? v->count : -1);
        if (!v) break;
        CHECK(v->entries[0].mode_id == MODE_ID_FFA, "FFA first");
        for (int i = 0; i < v->count; i++) {
            const NetMatchVoteEntry *e = &v->entries[i];
            const int ok_mode = e->mode_id == MODE_ID_FFA || e->mode_id == 2 || (e->mode_id == 33 && e->map_index == 3);
            CHECK(ok_mode && e->map_index >= 0 && e->map_index < 4 && e->map_name[0], "pick %d: mode %d map %d (%s)", i, e->mode_id, e->map_index, e->map_name);
            for (int j = 0; j < i; j++) CHECK(e->mode_id != v->entries[j].mode_id || e->map_index != v->entries[j].map_index, "no duplicate picks");
        }
    }

    // v10.0.3 live events (genMatchList's event bucket, deob-10.0.3.js:222421-222463): All or Nothing (event 4) and Mag
    // Dump (event 5) are in Kanji's config.modes; during their event they are possible, and with limitedTimeMode the
    // event's mode is the first pick (then FFA). Neither is in the server's rotation: the event brings it.
    static const int k_event_modes[2][2] = {{4, MODE_ID_AON}, {5, MODE_ID_MD}};
    for (int e = 0; e < 2; e++) {
        for (int ltm = 1; ltm >= 0; ltm--) {
            int first = 0, anywhere = 0;
            for (int round = 0; round < 10; round++) {
                game.event_index = k_event_modes[e][0];
                game.event_ltm = (unsigned char) ltm;
                g_sent_count = 0;
                game.end_timer = 0.0f;
                game_end_round(&game);
                const NetMatchVoteStatePacket *ev = votes_to(NET_TARGET_ALL);
                if (!ev || !ev->count) continue;
                first += ev->entries[0].mode_id == k_event_modes[e][1] && ev->entries[0].map_index == 0 &&
                         ev->count > 1 && ev->entries[1].mode_id == MODE_ID_FFA;
                for (int i = 0; i < ev->count; i++) anywhere += ev->entries[i].mode_id == k_event_modes[e][1];
            }
            if (ltm) CHECK(first == 10, "event %d with limitedTimeMode: mode %d on Kanji first, then FFA (%d / 10)", k_event_modes[e][0], k_event_modes[e][1], first);
            else CHECK(anywhere == 0, "event %d without limitedTimeMode: the event bucket is not picked (%d)", k_event_modes[e][0], anywhere);
        }
    }
    game.event_index = 5; // another event's mode stays out (Mag Dump's event is 5, All or Nothing's 4)
    game.event_ltm = 0;
    int stray = 0;
    for (int round = 0; round < 10; round++) {
        g_sent_count = 0;
        game.end_timer = 0.0f;
        game_end_round(&game);
        const NetMatchVoteStatePacket *ev = votes_to(NET_TARGET_ALL);
        for (int i = 0; ev && i < ev->count; i++) stray += ev->entries[i].mode_id == MODE_ID_AON;
    }
    CHECK(!stray, "event 5: All or Nothing (event 4, preventCustomGames) is never possible (%d)", stray);
    game.event_index = 0;
    g_sent_count = 0;
    game.end_timer = 0.0f;
    game_end_round(&game); // the list the vote checks below use: no event

    // votes: toggle, change, tally (ties go to the first), spectators vote too
    const NetMatchVoteStatePacket *v = votes_to(NET_TARGET_ALL);
    NetMatchVoteStatePacket list_now = *v;
    CHECK(!game_vote_match(&game, 1, 99, 0), "a pick that is not offered is rejected");
    CHECK(game_vote_match(&game, 1, list_now.entries[1].mode_id, list_now.entries[1].map_index), "vote 1 -> pick 1");
    const NetMatchVoteStatePacket *mine = votes_to(1), *others = votes_to(NET_TARGET_EXCEPT(1));
    CHECK(mine && mine->voted == 1 && mine->entries[1].votes == 1, "the voter sees its vote");
    CHECK(others && others->voted == -2 && others->entries[1].votes == 1, "the others keep theirs");
    CHECK(game_vote_match(&game, 1, list_now.entries[1].mode_id, list_now.entries[1].map_index), "the same pick again");
    CHECK(votes_to(1)->voted == -1 && votes_to(1)->entries[1].votes == 0, "withdrawn");
    game_vote_match(&game, 1, list_now.entries[1].mode_id, list_now.entries[1].map_index);
    game_vote_match(&game, 77, list_now.entries[0].mode_id, list_now.entries[0].map_index); // a spectator connection
    int map_index = -1, mode_index = -1;
    CHECK(game_next_match(&game, &map_index, &mode_index), "next match");
    CHECK(map_index == list_now.entries[0].map_index && game.modes[mode_index] == list_now.entries[0].mode_id, "a 1-1 tie goes to the first pick");
    CHECK(!game_vote_match(&game, 1, list_now.entries[0].mode_id, list_now.entries[0].map_index), "no votes after the tally");

    // no votes: random among the picks
    g_sent_count = 0;
    game.end_timer = 0.0f;
    game_end_round(&game);
    list_now = *votes_to(NET_TARGET_ALL);
    game_next_match(&game, &map_index, &mode_index);
    int found = 0;
    for (int i = 0; i < list_now.count; i++) found |= list_now.entries[i].map_index == map_index && list_now.entries[i].mode_id == game.modes[mode_index];
    CHECK(found, "no votes: one of the picks");

    // forceMap / forceMode
    game_force_next_match(&game, 2, 3);
    g_sent_count = 0;
    game.end_timer = 0.0f;
    game_end_round(&game);
    v = votes_to(NET_TARGET_ALL);
    CHECK(v && v->count == 1 && v->entries[0].mode_id == 2 && v->entries[0].map_index == 3, "forced pick");
    game_next_match(&game, &map_index, &mode_index);
    CHECK(map_index == 3 && game.modes[mode_index] == 2, "forced next match");

    // a custom game: random config.modes x config.maps pairs, mode 0 first
    game_config_host(&game, NULL, GAME_HOST_CUSTOM);
    g_sent_count = 0;
    game.end_timer = 0.0f;
    game_end_round(&game);
    v = votes_to(NET_TARGET_ALL);
    CHECK(v && v->count >= 2 && v->entries[0].mode_id == MODE_ID_FFA, "custom picks");
    game.end_timer = 0.0f;

    game_off(&game);
    free((void *) list);
    for (int i = 0; i < 4; i++) cJSON_Delete(maps_json[i]);
}

// The public rotation over Krunker's 24 rotation maps (decisions.md "Public mode rotation").
static int pair_ok(const Game *game, const int map_index, const int mode_id) {
    int listed = 0;
    for (size_t i = 0; i < game->mode_count; i++) listed |= game->modes[i] == mode_id;
    return listed && map_index >= 0 && (size_t) map_index < game->map_count && mode_config(mode_id) &&
           !mode_config(mode_id)->prevent_custom && game_map_offers_mode(game->maps[map_index], mode_id);
}

static const char *map_name_of(const Game *game, const int map_index) {
    const cJSON *name = cJSON_GetObjectItem(game->maps[map_index], "name");
    return cJSON_IsString(name) ? name->valuestring : "?";
}

static void test_rotation(void) {
    printf("public rotation: startup pair, no-vote picks, votes...\n");
    // the objects check: Arena has no flags / objectives, Kanji has them all
    load_default_maps();
    const cJSON *arena = g_maps[21], *kanji = g_maps[10], *lostworld = g_maps[7];
    CHECK(arena && kanji && lostworld, "official maps load");
    if (!arena || !kanji || !lostworld) return;
    CHECK(game_map_offers_mode(kanji, MODE_ID_CTF) && game_map_offers_mode(kanji, MODE_ID_DOM) && game_map_offers_mode(kanji, MODE_ID_POINT),
          "Kanji: ctf / dom / hardpoint");
    CHECK(!game_map_offers_mode(arena, MODE_ID_FFA) && game_map_offers_mode(arena, MODE_ID_CHS), "Arena: config.modes [33] only");
    CHECK(!game_map_offers_mode(lostworld, MODE_ID_KC), "Lostworld does not list Kill Confirmed");
    cJSON *bare = cJSON_Parse("{\"name\":\"bare\",\"objects\":[],\"config\":{\"modes\":[0,2,3,25]}}");
    CHECK(game_map_offers_mode(bare, MODE_ID_FFA) && !game_map_offers_mode(bare, MODE_ID_POINT) && !game_map_offers_mode(bare, MODE_ID_CTF) &&
          !game_map_offers_mode(bare, MODE_ID_DOM), "listed modes without their objects are left out");
    cJSON_Delete(bare);

    Game game;
    memset(&game, 0, sizeof(game));
    const size_t rotation_count = sizeof(g_rotation_modes) / sizeof(g_rotation_modes[0]);
    int *modes = malloc(rotation_count * sizeof(int));
    memcpy(modes, g_rotation_modes, rotation_count * sizeof(int));
    game_configure(&game, NULL, NULL, 0, modes, rotation_count, NULL, 0, NULL, 0); // Krunker's rotation maps
    game.hooks.send = test_send;
    CHECK(game.map_count == 34, "34 rotation maps (%zu)", game.map_count);

    // the first round: a random playable pair, every mode of the rotation comes up
    int seen_mode[MODE_COUNT] = {0}, seen_map[64] = {0}, bad = 0;
    for (int i = 0; i < 2000; i++) {
        int map_index = -1, mode_index = -1;
        if (!game_pick_rotation_pair(&game, &map_index, &mode_index)) {
            bad++;
            continue;
        }
        bad += !pair_ok(&game, map_index, game.modes[mode_index]);
        seen_mode[game.modes[mode_index]] = 1;
        seen_map[map_index] = 1;
    }
    int modes_seen = 0, maps_seen = 0;
    for (int i = 0; i < MODE_COUNT; i++) modes_seen += seen_mode[i];
    for (int i = 0; i < 64; i++) maps_seen += seen_map[i];
    CHECK(!bad, "startup pairs are playable (%d bad)", bad);
    CHECK(modes_seen == (int) rotation_count && maps_seen >= 18, "startup: %d modes, %d maps", modes_seen, maps_seen);
    for (int i = 0; i < 20; i++) {
        game_init(&game, -1, -1, 1);
        CHECK(game.ready && pair_ok(&game, game.current_map_index, game_mode_id(&game)), "game_init(-1, -1): %s on %s",
              mode_name(game_mode_id(&game)), map_name_of(&game, game.current_map_index));
    }

    // round ends nobody votes on: genMatchList's cards, one of them at random
    int count_mode[MODE_COUNT] = {0};
    memset(seen_map, 0, sizeof(seen_map));
    bad = 0;
    const int rounds = 600;
    printf("  20 consecutive no-vote rounds:");
    for (int round = 0; round < rounds; round++) {
        g_sent_count = 0;
        game.end_timer = 0.0f;
        game_end_round(&game);
        const NetMatchVoteStatePacket *v = votes_to(NET_TARGET_ALL);
        CHECK(v && v->count >= 2, "picks offered (%d)", v ? v->count : -1);
        for (int i = 0; v && i < v->count; i++) bad += !pair_ok(&game, v->entries[i].map_index, v->entries[i].mode_id);
        int map_index = -1, mode_index = -1;
        if (!game_next_match(&game, &map_index, &mode_index)) {
            bad++;
            continue;
        }
        const int mode_id = game.modes[mode_index];
        bad += !pair_ok(&game, map_index, mode_id);
        count_mode[mode_id]++;
        seen_map[map_index] = 1;
        if (round < 20) printf("%s(%s, %s)", round ? ", " : " ", mode_config(mode_id)->alias, map_name_of(&game, map_index));
    }
    printf("\n  modes over %d rounds:", rounds);
    modes_seen = maps_seen = 0;
    for (int i = 0; i < MODE_COUNT; i++) {
        if (count_mode[i]) printf(" %s %d", mode_config(i)->alias, count_mode[i]);
        modes_seen += count_mode[i] > 0;
    }
    for (int i = 0; i < 64; i++) maps_seen += seen_map[i];
    printf(", %d maps\n", maps_seen);
    CHECK(!bad, "every offered and played pair is playable (%d bad)", bad);
    CHECK(modes_seen == (int) rotation_count && maps_seen >= 18, "no votes: %d modes, %d maps", modes_seen, maps_seen);
    CHECK(count_mode[MODE_ID_FFA] < rounds * 3 / 4 && count_mode[MODE_ID_FFA] > rounds / 4, "FFA is one card of three (%d / %d)",
          count_mode[MODE_ID_FFA], rounds);

    // votes still win: two for the last card beat one for the first
    for (int round = 0; round < 50; round++) {
        g_sent_count = 0;
        game.end_timer = 0.0f;
        game_end_round(&game);
        const NetMatchVoteStatePacket *v = votes_to(NET_TARGET_ALL);
        if (!v || v->count < 2) {
            CHECK(0, "picks offered");
            break;
        }
        const NetMatchVoteEntry first = v->entries[0], last = v->entries[v->count - 1];
        game_vote_match(&game, 1, first.mode_id, first.map_index);
        game_vote_match(&game, 2, last.mode_id, last.map_index);
        game_vote_match(&game, 3, last.mode_id, last.map_index);
        int map_index = -1, mode_index = -1;
        CHECK(game_next_match(&game, &map_index, &mode_index) && map_index == last.map_index && game.modes[mode_index] == last.mode_id,
              "the most votes win (%d on %d)", last.mode_id, last.map_index);
    }
    game.end_timer = 0.0f;
    const cJSON **maps = game.maps;
    game_off(&game);
    free((void *) maps);
}

static void test_network(const cJSON *map) {
    printf("networkData rates, viewDis...\n");
    Game game;
    game_on(&game, map);
    game_init(&game, 0, 0, 1);
    game_network_apply(&game, 60);
    const NetNetworkDataPacket *net = game_network_data(&game);
    CHECK(net->send_hz == 10 && net->tick_hz == 60 && net->sync_hz == 1 && net->view_distance == 0.0f, "FFA: 10 Hz states");
    const int parkour = game_mode_index_for(&game, 4);
    game_init(&game, 0, parkour, 1);
    game_network_apply(&game, 30);
    CHECK(game_network_data(&game)->send_hz == 5, "Parkour: mode.sendR 5 (%u)", game_network_data(&game)->send_hz);
    const float dis = game.mode->config.view_dis; // Parkour: viewDis 1000 (modes.c)
    CHECK(dis > 0.0f && game_network_data(&game)->view_distance == dis, "view distance from the mode (%g)", dis);
    Player *a = spawn(&game, 1, 0), *b = spawn(&game, 2, 0);
    a->position = (vec3) {0, 0, 0};
    b->position = (vec3) {0, 0, dis * 0.5f};
    CHECK(game_network_relevant(&game, a, b), "inside viewDis");
    b->position.z = dis + 1.0f;
    CHECK(!game_network_relevant(&game, a, b) && game_network_relevant(&game, NULL, b), "past viewDis: only spectators");
    game_off(&game);
}

static void test_catalog_fallback_and_equivalence(void) {
    printf("catalog lookup fallback and metadata equivalence...\n");
    load_default_maps();
    const cJSON *kanji = g_maps[10], *arena = g_maps[21], *lostworld = g_maps[7];
    CHECK(kanji && arena && lostworld, "official maps load");
    if (!kanji || !arena || !lostworld) return;

    // Cold-cache / failed catalog lookup must fall back to the resident JSON on game->maps[slot].
    const int bad_cat_id = (int) map_catalog_count() + 100;
    CHECK(map_catalog_meta((size_t) bad_cat_id) == NULL, "out-of-range catalog meta returns NULL");

    const cJSON *maps_bad[1] = {kanji};
    int cat_ids_bad[2] = {bad_cat_id, MAP_CATALOG_ID_END};
    int ctf_only[1] = {MODE_ID_CTF};

    Game game;
    memset(&game, 0, sizeof(game));
    game.maps = maps_bad;
    game.map_count = 1;
    game.map_catalog_ids = cat_ids_bad;
    game.modes = ctf_only;
    game.mode_count = 1;
    game.hooks.send = test_send;
    CHECK(game_map_catalog_id(&game, 0) == bad_cat_id, "slot reports failing catalog id");

    int map_index = -1, mode_index = -1;
    CHECK(game_pick_rotation_pair(&game, &map_index, &mode_index) && map_index == 0 && mode_index == 0,
          "rotation pair falls back to resident JSON when catalog lookup fails");

    g_sent_count = 0;
    game_match_list_build(&game);
    const NetMatchVoteStatePacket *v = votes_to(NET_TARGET_ALL);
    CHECK(v && v->count == 1 && v->entries[0].map_index == 0 && v->entries[0].mode_id == MODE_ID_CTF,
          "match list falls back to resident JSON when catalog lookup fails (count=%d)", v ? v->count : -1);
    game.maps = NULL;
    game.map_count = 0;
    game.map_catalog_ids = NULL;
    game.modes = NULL;
    game.mode_count = 0;
    game_off(&game);

    // Metadata equivalence: cached catalog metadata agrees with resident JSON across sample official maps.
    const cJSON *sample[3] = {kanji, arena, lostworld};
    for (int s = 0; s < 3; s++) {
        const int cat_id = map_catalog_index_of_json(sample[s]);
        CHECK(cat_id >= 0, "sample map %d has catalog index", s);
        if (cat_id < 0) continue;
        const MapCatalogMeta *meta = map_catalog_meta((size_t) cat_id);
        CHECK(meta != NULL, "sample map %d catalog meta loads", s);
        if (!meta) continue;
        int modes[64];
        const int n = map_catalog_modes((size_t) cat_id, modes, 64);
        const int features = map_catalog_features((size_t) cat_id);
        for (size_t r = 0; r < sizeof(g_rotation_modes) / sizeof(g_rotation_modes[0]); r++) {
            const int mid = g_rotation_modes[r];
            const GameModeConfig *mc = mode_config(mid);
            int listed = 0;
            for (int k = 0; k < n; k++) listed |= modes[k] == mid;
            int fits = mc != NULL;
            if (fits && mc->objective && !(features & MAP_FEATURE_OBJECTIVE)) fits = 0;
            if (fits && mc->flags && !(features & MAP_FEATURE_FLAG)) fits = 0;
            if (fits && mc->dom && !(features & MAP_FEATURE_DOM)) fits = 0;
            if (fits && mc->site && !(features & MAP_FEATURE_SITE)) fits = 0;
            CHECK((listed && fits) == (game_map_offers_mode(sample[s], mid) != 0),
                  "sample map %d mode %d catalog matches resident JSON", s, mid);
        }
    }

    // Both cached catalog slot and resident-only custom slot agree on game_pick_rotation_pair and gc_gen_match_list.
    const int kanji_cat = map_catalog_index_of_json(kanji);
    CHECK(kanji_cat >= 0, "kanji catalog index valid");
    if (kanji_cat >= 0) {
        const cJSON *maps_kanji[1] = {kanji};
        int ids_cached[2] = {kanji_cat, MAP_CATALOG_ID_END};
        int ids_custom[2] = {-1, MAP_CATALOG_ID_END};
        int pair_ok_cached = 0, pair_ok_custom = 0;
        int count_cached = -1, count_custom = -1;
        int mode_cached = -1, mode_custom = -1;

        for (int which = 0; which < 2; which++) {
            Game g;
            memset(&g, 0, sizeof(g));
            g.maps = maps_kanji;
            g.map_count = 1;
            g.map_catalog_ids = which == 0 ? ids_cached : ids_custom;
            g.modes = ctf_only;
            g.mode_count = 1;
            g.hooks.send = test_send;
            int mi = -1, mo = -1;
            const int ok = game_pick_rotation_pair(&g, &mi, &mo);
            g_sent_count = 0;
            game_match_list_build(&g);
            const NetMatchVoteStatePacket *vp = votes_to(NET_TARGET_ALL);
            if (which == 0) {
                pair_ok_cached = ok && mi == 0 && mo == 0;
                count_cached = vp ? vp->count : -1;
                mode_cached = (vp && vp->count > 0) ? vp->entries[0].mode_id : -1;
            } else {
                pair_ok_custom = ok && mi == 0 && mo == 0;
                count_custom = vp ? vp->count : -1;
                mode_custom = (vp && vp->count > 0) ? vp->entries[0].mode_id : -1;
            }
            g.maps = NULL;
            g.map_count = 0;
            g.map_catalog_ids = NULL;
            g.modes = NULL;
            g.mode_count = 0;
            game_off(&g);
        }
        CHECK(pair_ok_cached && pair_ok_custom, "cached and custom slots both pick Kanji CTF");
        CHECK(count_cached == 1 && count_custom == 1 && mode_cached == MODE_ID_CTF && mode_custom == MODE_ID_CTF,
              "cached and custom slots produce equivalent match list");
    }
}

static void test_account_hook(void) {
    printf("account_info without a hook...\n");
    Game game = {0};
    Player player = {0};
    AccountInfo info;
    CHECK(!game_account_info(&game, &player, &info) && !info.has_account, "no hook: a guest");
}

int main(void) {
    cJSON *sandstorm = load("assets/maps/311_sandstorm.json");
    if (!sandstorm) {
        printf("Failed to load assets/maps/311_sandstorm.json (run from the repository root)\n");
        return 1;
    }
    test_recruit_fields();
    test_tables();
    test_v7_cases(sandstorm);
    test_validate();
    test_inputs_and_merge();
    test_rosters_and_upgrades();
    test_host_clamp();
    test_class_overrides(sandstorm);
    test_map_config(sandstorm);
    test_default_setts(sandstorm);
    test_mimic_pubs(sandstorm);
    test_sync(sandstorm);
    test_votes();
    test_rotation();
    test_catalog_fallback_and_equivalence();
    test_network(sandstorm);
    test_account_hook();
    cJSON_Delete(sandstorm);
    if (g_failures) {
        printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("Test OK\n");
    return 0;
}
