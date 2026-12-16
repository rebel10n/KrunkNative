// Account-aware game behaviour + the game side of the brain protocol
// (server/include/server_accounts.h, doc/backend.md section 8).
#include <ruleset.h> // meta.ruleset
#include <server_accounts.h>
#include <account.h> // AccountInfo (GameHooks.account_info)
#include <server_skin_counters.h> // v10.0.4 counter skins: the owned list's stats, takeSkinStats at the commit
#include <server_captcha.h> // the in-game captcha: the welcome's flag, the brain's "captcha-r"
#include <server_brain_events.h> // v10.0.3 warsClan, map prize wheels, unb / lotWin, monetized studio games (brain_events.c)
#include <server_log.h>
#include <social_v7.h> // store_item_free: the free items everyone may wear
#include <director_gate.h> // Krunker Strike director tickets
#include <brain.h>
#include <bot_banter.h>
#include <build_info.h>
#include <central_auth.h>
#include <rcon.h>
#include <auth_join.h>
#include <net_ext.h>  // NET_EXT_KN_ACCOUNT_AUTH / _RIGHTS: live sign-in
#include <double_xp.h> // v10 double XP: the round's class XP flag (isDoubleClassXP at the round start)
#include <map_catalog.h>
#include <published_maps.h> // a hosted published map: the check and the cache
#include <map_validate.h>
#include <game_config.h> // WP-E: v7 host types, setupGameConfig / applyConfig per round
#include <ranked.h>      // RANKED_TEAM_SIZE
#include <turf_wars.h>   // v10 Turf Wars: which kills count
#include <ks_storage.h>    // WP6: GAME.STORAGE / KR reward replies ("acct-r")
#include <server_votekick.h> // vote-kick bans at join, the K.P.D call records (kpd_call / kpd_calls ops)
#include <server_trade.h>    // the live trade: "trade_inventories" / "live_trade" replies (trade.c)
#include <season.h>       // v7 endGame BPP of the commit (bp_match_points), map rewards
#include <bots.h>         // game_bots_count (lobby meta "bots")
#include <flavor_rules.h> // the flavor's lobby config (Krunker Strike)
#include <modes.h>        // mode_team_score: the ranked result's teamScores
#include <comp_lobby.h>   // comp_lobby_get / comp_lobby_update: a rejoining roster player keeps its class
#include <comp_webhook.h> // the comp host's match_end webhook body
#include <server_webhook.h> // ... and its transport (server_bin: a worker thread; the sandbox: none)
#include <progression.h>  // progression_medal_index("Headshot"): the webhook's headshots
#include <pcg_basic.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <flavor.h>         // Krunker Strike: auth / commit frames carry the flavor
#include <junk.h>           // the Junk wallet's amounts (doc/v10/junk.md)
#include <kill_pools.h>     // v10.0.3 event kill pools (doc/v10/kill-pools.md)
#include <server_live_events.h> // v10.0.3 live events: eventIndex, limitedTimeMode, the event reward (doc/v10/events.md)

// Krunker Strike: the brain answers a Strike server's auth with the account's Strike inventory,
// krunkies and level, and files its commits as Strike progress (services/brain/strike_econ.c).
// Base frames are unchanged (no "flavor" key).
static void acc_flavor_tag(cJSON *frame) {
    if (flavor_get() != FLAVOR_BASE) cJSON_AddStringToObject(frame, "flavor", flavor_current()->key);
}

#define ACC_SNAPSHOT_INTERVAL 5.0f   // brainClient.ts SNAPSHOT_INTERVAL_MS
#define ACC_PUSH_DEBOUNCE 0.25f      // DEBOUNCE_PUSH_MS
#define ACC_HOST_IDLE_REVERT 60.0f   // an empty hosted lobby goes back to the public rotation
#define ACC_VERSION "1.0.0"

static KN_SERVER_TLS struct {
    int brain;                 // brain configured (brain_start succeeded)
    char lobby_id[8];          // local lobby id (tuple slot 0), the brain namespaces it "<node>:<id>"
    char match_id[48];         // this round's id for idempotent stats commits
    unsigned int round_counter;
    unsigned int billboard_cycle;
    int round_end_seen;        // an END went out this round
    int round_committed;

    float next_snapshot;
    float push_at;             // 0 = no lobby-up pending
    int draining;
    int drain_down_sent;

    // hosted custom game (brain "host")
    int custom;
    float custom_since;
    int host_account_id;
    char host_guest[33];       // a guest host's device guest id (32 hex; host_account_id is 0 for a guest)
    char host_name[32];
    int custom_had_players;
    int host_transfers;        // this game's host transfers (v10.0.3 game.hostTransfers, ACC_HOST_TRANSFER_LIMIT)
    int transfer_on_leave;     // the host request's transferHostOnLeave (default on): the host passes on when it leaves
    cJSON *pending_host;       // "host" waiting for its published map (/api/map-data)
    uint32_t pending_rid;
    cJSON *hosted_map;         // the fetched published map of the current custom game (owned)
    char published_map[128];   // WP6: config.customMap of the current custom game ("" none)
    char published_creator[64]; // its creator's account name ("" unknown): the menu's map vote (NET_EXT_KN_CREATION_INFO)
    char webhook[COMP_WEBHOOK_URL_MAX + 1]; // the comp host's webhook ("" none): v10 game.webhook
    int webhook_posted;        // this match's match_end went out
    int kr_rewards;            // WP6: host option krRewards on that published map
    int default_setts;         // v10 game.defaultSetts of the current custom game (game_config_default_setts)

    // bans file
    int ban_accounts[256];
    int ban_account_count;
    char ban_names[64][32];
    int ban_name_count;
    unsigned long ip_ban_hash;
    int bans_dirty;            // account bans changed (/ban, /unban)
    float next_ban_check;

    const cJSON *cli_map;      // positional map.json of the command line (kept for reverts)

    // dedicated server (doc/backend.md 8.7-8.9)
    char server_nonce[AUTH_JOIN_NONCE_LEN + 1]; // per boot, AUTH_CHALLENGE / serverHash
    uint32_t next_central_rid;
    int class_double;          // v10 isDoubleClassXP of this round (double_xp.h), set at the round start
} g_acc;

// v10 Turf Wars (territorialWars): this round's counted clan kills per account, flushed to the brain
// at the round end (recordGameEndKills -> onRecordTerritorialWarsKills).
#define ACC_TURF_MAX 128
typedef struct {
    int account_id;
    char clan[8];
    int kills, deaths;
} TurfRecord;
static KN_SERVER_TLS struct {
    int eligible;              // this round counts (decided at the round start)
    int map_index;
    TurfRecord records[ACC_TURF_MAX];
    int count;
} g_turf;
static KN_SERVER_TLS char g_clan_war_claimed[2][8]; // knClanWar: the clans that claimed an untagged side

// Ranked lobby state (brain queue, see "ranked" below).
#define ACC_RANKED_MAX 8

typedef struct {
    int account_id;
    char name[32];
    int team;                  // 0 / 1 (brain team index)
    unsigned char joined:1;    // connected and settled at least once
    unsigned char left:1;      // left (or never came) before the end: abandoned
    int kills, deaths, score;  // snapshot when leaving
    int assists, damage, objective, reward; // v10 ranked profile totals (snapshot too)
    int shots, hits;           // hitscan rays fired / that hit a player or AI (match_shots / match_hits): accuracy
    float joined_at;           // server time of the first join (time played)
    float time_played;         // seconds in the match (snapshot)
    int class_index;           // the comp class at the leave (-1 none): kept for a rejoin (deob-10.0.3.js:216026-216033)
} RankedSlot;

static KN_SERVER_TLS struct {
    int active;
    char match_id[64];
    char queue[16];
    int team_size;
    RankedSlot slots[ACC_RANKED_MAX];
    int count;
    float created_at;
    float grace;
    int started;               // every roster player in the match (acc_ranked_in_match)
    float late_until;          // v10 needAllTimer 3000 after the first-connect time: the window to join (0 none)
    int ended;                 // END went out: result sent
    float ended_at;
    uint32_t result_rid;
} g_rk;

// ------------------------------------------------------------------ helpers

// true, a non-zero number or "1"/"true" (svc-accounts sends 0/1 flags)
static int acc_truthy(const cJSON *item) {
    if (cJSON_IsBool(item)) return cJSON_IsTrue(item);
    if (cJSON_IsNumber(item)) return item->valuedouble != 0.0;
    if (cJSON_IsString(item)) return !strcmp(item->valuestring, "1") || !strcasecmp(item->valuestring, "true");
    return 0;
}

static const char *acc_str(const cJSON *item, const char *def) {
    return cJSON_IsString(item) ? item->valuestring : def;
}

static ClientConnection *acc_client_by_id(const int id) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].id == id) return &g_server->clients[i];
    }
    return NULL;
}

static ClientConnection *acc_client_by_rid(const uint32_t rid) {
    if (!rid) return NULL;
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].acct.auth_rid == rid) return &g_server->clients[i];
    }
    return NULL;
}

static void acc_chat_to(ClientConnection *client, const char *text) {
    NetChatPacket packet;
    net_packet_chat(&packet, -1, NET_CHAT_SERVER, NULL, text);
    net_send_packet(client->fd, NET_PACKET_CHAT, &packet, sizeof(packet));
}

void accounts_notice(ClientConnection *client, const char *text) {
    if (client && text && text[0]) acc_chat_to(client, text);
}

static const char *acc_map_name(void) {
    const Game *game = &g_server->game;
    const int index = game->current_map_index;
    const cJSON *map = index >= 0 && (size_t) index < game->map_count ? game->maps[index] : NULL;
    const cJSON *name = cJSON_GetObjectItem(map, "name");
    return cJSON_IsString(name) ? name->valuestring : "Unknown";
}

static int acc_player_count(void) {
    int count = 0;
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].acct.join_state == SERVER_JOIN_READY && !g_server->clients[i].recorder) count++; // not the demo recorder
    }
    return count;
}

static void acc_new_match_id(void) {
    char rnd[20];
    brain_random_hex(rnd, sizeof(rnd), 6);
    snprintf(g_acc.match_id, sizeof(g_acc.match_id), "%s:%s:%u:%s", g_gs_config.node_id, g_acc.lobby_id, ++g_acc.round_counter, rnd);
}

// A map of this server's own list (public rotation, custom dirs, command line map) by name.
static const cJSON *acc_public_map_by_name(const char *name) {
    for (size_t i = 0; i < g_server->game.map_count; i++) {
        const cJSON *map_name = cJSON_GetObjectItem(g_server->game.maps[i], "name");
        if (cJSON_IsString(map_name) && !strcasecmp(map_name->valuestring, name)) return g_server->game.maps[i];
    }
    return NULL;
}

const char *accounts_join_message(void) { return g_gs_config.join_message; }
const char *accounts_leave_message(void) { return g_gs_config.leave_message; }

// ------------------------------------------------------------------ lobby state (brain)

static cJSON *acc_lobby_tuple(void) {
    const Game *game = &g_server->game;
    cJSON *tuple = cJSON_CreateArray();
    cJSON_AddItemToArray(tuple, cJSON_CreateString(g_acc.lobby_id));
    cJSON_AddItemToArray(tuple, cJSON_CreateString(g_gs_config.region));
    cJSON_AddItemToArray(tuple, cJSON_CreateNumber(acc_player_count())); // humans only: bots never fill a lobby
    cJSON_AddItemToArray(tuple, cJSON_CreateNumber(g_server->config.max_players));

    cJSON *meta = cJSON_CreateObject();
    const char *map = acc_map_name();
    const int mode_id = game_mode_id(game);
    // Krunker's mapIndex (map_catalog.h): -1 for a community map, which no official seek lists
    const int map_index = game->current_map_index >= 0 && (size_t) game->current_map_index < game->map_count
                              ? map_catalog_map_index_of_json(game->maps[game->current_map_index]) : -1;
    const int custom_map = map_index < 0;

    if (g_acc.custom) {
        char label[96];
        const GameModeConfig *mode = mode_config(mode_id);
        snprintf(label, sizeof(label), "%s_%s", mode ? mode->alias : "ffa", map);
        cJSON_AddStringToObject(meta, "i", label);
    } else {
        cJSON_AddStringToObject(meta, "i", map);
    }
    cJSON_AddStringToObject(meta, "v", ACC_VERSION);
    // build identity (build_info.h): the brain flags outdated lobbies and matches protocols
    // (services/brain/release_info.c); federated with the tuple like every meta field
    cJSON_AddStringToObject(meta, "proto", kn_build_protocol());
    // the Krunker version this server plays ("v10", ruleset.h): the brain keeps quick join from
    // matching clients into lobbies of builds from before v10 was the only version
    cJSON_AddStringToObject(meta, "ruleset", ruleset_current()->key);
    // the product flavor pool (flavor.h): the coordinator keeps Krunker Strike lobbies apart from
    // Box Office ones (registry.c); omitted for base, so base tuples are unchanged
    if (flavor_get() != FLAVOR_BASE) cJSON_AddStringToObject(meta, "flavor", flavor_current()->key);
    cJSON_AddStringToObject(meta, "build", kn_build_commit_id());
    cJSON_AddStringToObject(meta, "commit", kn_build_info()->commit);
    cJSON_AddNumberToObject(meta, "commitTime", (double) kn_build_info()->commit_time);
    cJSON_AddBoolToObject(meta, "cs", g_acc.custom);
    if (custom_map) cJSON_AddStringToObject(meta, "m", map);
    else cJSON_AddNullToObject(meta, "m");
    cJSON_AddBoolToObject(meta, "pr", g_gs_config.password[0] != 0); // password protected (never quick-joined)
    // a rented server: v10.0.7's ds (the blue 24/7 tag, no 2XP) and h, the row's own name (deob-10.0.7.js:218466-218476)
    if (g_gs_config.dedicated) {
        cJSON_AddBoolToObject(meta, "ds", 1);
        cJSON_AddStringToObject(meta, "h", g_gs_config.name);
    }
    cJSON_AddBoolToObject(meta, "earnKR", g_gs_config.earn_kr && !g_acc.custom);
    cJSON_AddNumberToObject(meta, "mode", mode_id);
    cJSON_AddStringToObject(meta, "modeName", mode_name(mode_id));
    cJSON_AddStringToObject(meta, "map", map);
    // Krunker's mapIndex of an official map (map_catalog.h): the matchmaker's seek_maps filter (v10
    // dataQuery dsma, doc/v10/matchmaker-token.md). A community map has none, so no seek lists it.
    if (map_index >= 0) cJSON_AddNumberToObject(meta, "mapIndex", map_index);
    cJSON_AddStringToObject(meta, "name", g_gs_config.name);
    cJSON_AddStringToObject(meta, "host", g_gs_config.public_host);
    cJSON_AddNumberToObject(meta, "port", g_gs_config.public_port ? g_gs_config.public_port : g_server->config.listen_port);
    if (g_gs_config.web_url[0]) cJSON_AddStringToObject(meta, "webUrl", g_gs_config.web_url);
    cJSON_AddNumberToObject(meta, "timeLeft", game->end_timer > 0.0f ? 0 : (int) ceilf(game->round_timer > 0.0f ? game->round_timer : 0.0f));
    cJSON_AddBoolToObject(meta, "draining", g_acc.draining);
    // bot players (server.cfg bot_quota): informational, never in the player count above, so a
    // bot-filled lobby neither looks full nor gets quick-joined as populated
    cJSON_AddNumberToObject(meta, "bots", game_bots_count(game));
    cJSON_AddBoolToObject(meta, "autofill", game_bots_autofill(game, NULL)); // KrunkNative chat `autofill`
    // WP-E: a hosted game's config.hostTypes index (comp / zombies / raid) and its privacy, for the
    // custom games list; the brain passes meta through, older brains and clients ignore them
    if (game->config.host_type > 0) cJSON_AddNumberToObject(meta, "hostType", game->config.host_type);
    if (game->config.is_private) cJSON_AddBoolToObject(meta, "private", 1);
    if (g_rk.active) {
        cJSON_AddBoolToObject(meta, "ranked", 1);
        cJSON_AddStringToObject(meta, "matchId", g_rk.match_id);
    }
    cJSON_AddItemToArray(tuple, meta);
    return tuple;
}

static void acc_send_snapshot(void) {
    if (!brain_linked()) return;
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "snapshot");
    cJSON *lobbies = cJSON_AddArrayToObject(frame, "lobbies");
    if (!(g_acc.draining && g_acc.drain_down_sent)) cJSON_AddItemToArray(lobbies, acc_lobby_tuple());
    brain_post(frame, 0);
    g_acc.push_at = 0.0f;
}

static void acc_push_lobby_now(void) {
    if (!brain_linked()) return;
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "lobby-up");
    cJSON_AddItemToObject(frame, "lobby", acc_lobby_tuple());
    brain_post(frame, 0);
    g_acc.push_at = 0.0f;
}

// joins / leaves / map changes: one lobby-up 250 ms later (brainClient.ts _queueLobbyPush)
static void acc_queue_push(void) {
    if (g_acc.brain && !g_acc.push_at) g_acc.push_at = g_server->now + ACC_PUSH_DEBOUNCE;
}

static cJSON *acc_hello(void) {
    cJSON *hello = cJSON_CreateObject();
    cJSON_AddStringToObject(hello, "type", "hello");
    cJSON_AddStringToObject(hello, "nodeId", g_gs_config.node_id);
    cJSON_AddStringToObject(hello, "region", g_gs_config.region);
    cJSON_AddStringToObject(hello, "name", g_gs_config.name);
    cJSON_AddStringToObject(hello, "publicHost", g_gs_config.public_host);
    cJSON_AddNumberToObject(hello, "publicPort", g_gs_config.public_port ? g_gs_config.public_port : g_server->config.listen_port);
    if (g_gs_config.web_url[0]) cJSON_AddStringToObject(hello, "webUrl", g_gs_config.web_url);
    cJSON_AddStringToObject(hello, "version", ACC_VERSION);
    const KnBuildInfo *build = kn_build_info();
    cJSON_AddStringToObject(hello, "build", kn_build_commit_id());
    cJSON_AddStringToObject(hello, "commit", build->commit);
    cJSON_AddNumberToObject(hello, "commitTime", (double) build->commit_time);
    cJSON_AddStringToObject(hello, "buildTime", build->build_time);
    cJSON_AddStringToObject(hello, "protocol", kn_build_protocol());
    cJSON_AddStringToObject(hello, "ruleset", ruleset_current()->key);
    // Krunker Strike node: the coordinator lists, seeks and hosts it in the Strike pool only
    // (services/brain/registry.c); a base hello carries no flavor and stays as it was
    if (flavor_get() != FLAVOR_BASE) cJSON_AddStringToObject(hello, "flavor", flavor_current()->key);
    cJSON_AddNumberToObject(hello, "maxPlayers", g_server->config.max_players);
    cJSON_AddBoolToObject(hello, "custom", g_gs_config.custom_games);
    cJSON_AddNumberToObject(hello, "maxLobbies", 1);
    // Matchmaking eligibility: the brain never quick-joins password protected nodes
    // (services/brain/registry.c). No "onlineMode": like Krunker's, every lobby takes guests and
    // accounts alike (online_mode only adds hasJoined verification), and that hello field
    // means "signed-in players only" to the brain (server_bin builds that refused guests).
    cJSON_AddBoolToObject(hello, "password", g_gs_config.password[0] != 0);
    cJSON *modes = cJSON_AddArrayToObject(hello, "modes");
    for (size_t i = 0; i < g_server->game.mode_count; i++) cJSON_AddItemToArray(modes, cJSON_CreateNumber(g_server->game.modes[i]));
    cJSON *maps = cJSON_AddArrayToObject(hello, "maps");
    for (size_t i = 0; i < g_server->game.map_count; i++) {
        const cJSON *name = g_server->game.maps ? cJSON_GetObjectItem(g_server->game.maps[i], "name") : NULL;
        if (cJSON_IsString(name)) {
            cJSON_AddItemToArray(maps, cJSON_CreateString(name->valuestring));
        } else {
            const int cat_id = game_map_catalog_id(&g_server->game, i);
            const MapCatalogEntry *entry = cat_id >= 0 ? map_catalog_at((size_t) cat_id) : NULL;
            if (entry && entry->name) cJSON_AddItemToArray(maps, cJSON_CreateString(entry->name));
        }
    }
    return hello;
}

// ------------------------------------------------------------------ bans file

static unsigned long acc_ip_ban_hash(void) {
    const ChatCommandHost *host = net_chat_host();
    unsigned long hash = 5381u + (unsigned long) host->ip_ban_count;
    for (int i = 0; i < host->ip_ban_count; i++) {
        for (const char *p = host->ip_bans[i]; *p; p++) hash = hash * 33u + (unsigned char) *p;
    }
    return hash;
}

static void acc_load_bans(void) {
    if (!g_gs_config.bans_file[0]) return;
    cJSON *json = NULL;
    if (load_json_file(g_gs_config.bans_file, &json)) {
        server_log("Bans file %s not found, starting with no bans", g_gs_config.bans_file);
        g_acc.ip_ban_hash = acc_ip_ban_hash();
        return;
    }

    ChatCommandHost *host = net_chat_host();
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(json, "ips")) {
        if (!cJSON_IsString(entry) || chat_command_ip_banned(host, entry->valuestring) || host->ip_ban_count >= CHAT_CMD_IP_BANS_MAX) continue;
        snprintf(host->ip_bans[host->ip_ban_count++], CHAT_CMD_ADDRESS_SIZE, "%s", entry->valuestring);
    }
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(json, "accounts")) {
        if (cJSON_IsNumber(entry) && g_acc.ban_account_count < 256) g_acc.ban_accounts[g_acc.ban_account_count++] = entry->valueint;
    }
    cJSON_ArrayForEach(entry, cJSON_GetObjectItem(json, "names")) {
        if (cJSON_IsString(entry) && g_acc.ban_name_count < 64) snprintf(g_acc.ban_names[g_acc.ban_name_count++], 32, "%s", entry->valuestring);
    }
    cJSON_Delete(json);
    g_acc.ip_ban_hash = acc_ip_ban_hash();
    server_log("Bans: %d IP(s), %d account(s), %d name(s) from %s", host->ip_ban_count, g_acc.ban_account_count, g_acc.ban_name_count,
               g_gs_config.bans_file);
}

// /banip and /unbanip change the chat host's list: persist it.
static void acc_save_bans_if_changed(void) {
    if (!g_gs_config.bans_file[0]) return;
    const unsigned long hash = acc_ip_ban_hash();
    if (hash == g_acc.ip_ban_hash && !g_acc.bans_dirty) return;
    g_acc.ip_ban_hash = hash;
    g_acc.bans_dirty = 0;

    const ChatCommandHost *host = net_chat_host();
    cJSON *json = cJSON_CreateObject();
    cJSON *ips = cJSON_AddArrayToObject(json, "ips");
    for (int i = 0; i < host->ip_ban_count; i++) cJSON_AddItemToArray(ips, cJSON_CreateString(host->ip_bans[i]));
    cJSON *accounts = cJSON_AddArrayToObject(json, "accounts");
    for (int i = 0; i < g_acc.ban_account_count; i++) cJSON_AddItemToArray(accounts, cJSON_CreateNumber(g_acc.ban_accounts[i]));
    cJSON *names = cJSON_AddArrayToObject(json, "names");
    for (int i = 0; i < g_acc.ban_name_count; i++) cJSON_AddItemToArray(names, cJSON_CreateString(g_acc.ban_names[i]));

    char *text = cJSON_Print(json);
    cJSON_Delete(json);
    if (!text) return;
    char tmp[GS_STR_LARGE + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_gs_config.bans_file);
    FILE *f = fopen(tmp, "wb");
    if (f && fputs(text, f) >= 0 && fclose(f) == 0) {
        if (rename(tmp, g_gs_config.bans_file)) server_log_error("Cannot write bans file %s", g_gs_config.bans_file);
        else server_log("Saved %d IP ban(s) to %s", host->ip_ban_count, g_gs_config.bans_file);
    } else {
        if (f) fclose(f);
        server_log_error("Cannot write bans file %s", tmp);
    }
    free(text);
}

// /ban /unban /bans on accounts (chat command host callbacks, net.c).
int accounts_ban_account(const int account_id, const char *name) {
    if (account_id <= 0) return 0;
    for (int i = 0; i < g_acc.ban_account_count; i++) {
        if (g_acc.ban_accounts[i] == account_id) return 1;
    }
    if (g_acc.ban_account_count >= 256) return 0;
    g_acc.ban_accounts[g_acc.ban_account_count++] = account_id;
    g_acc.bans_dirty = 1;
    server_log("Banned account %d (%s)%s", account_id, name ? name : "?", g_gs_config.bans_file[0] ? "" : " until restart (no gameserver.bans_file)");
    return 1;
}

int accounts_unban_account(const int account_id) {
    for (int i = 0; i < g_acc.ban_account_count; i++) {
        if (g_acc.ban_accounts[i] != account_id) continue;
        g_acc.ban_accounts[i] = g_acc.ban_accounts[--g_acc.ban_account_count];
        g_acc.bans_dirty = 1;
        return 1;
    }
    return 0;
}

int accounts_list_account_bans(int *out, const int max) {
    for (int i = 0; i < g_acc.ban_account_count && i < max; i++) out[i] = g_acc.ban_accounts[i];
    return g_acc.ban_account_count; // the total (chat_commands.h)
}

static int acc_account_banned(const int account_id, const char *username) {
    for (int i = 0; i < g_acc.ban_account_count; i++) {
        if (account_id > 0 && g_acc.ban_accounts[i] == account_id) return 1;
    }
    for (int i = 0; i < g_acc.ban_name_count; i++) {
        if (username && username[0] && !strcasecmp(g_acc.ban_names[i], username)) return 1;
    }
    return 0;
}

// ------------------------------------------------------------------ public rotation

void accounts_configure_public(Game *game, const cJSON *cli_map) {
    g_acc.cli_map = cli_map;
    size_t map_count = 0;
    const cJSON **maps = cli_map ? map_list_with_custom(cli_map, &map_count) : gs_build_map_list(&g_gs_config, &map_count);
    size_t mode_count = 0;
    int *modes = gs_build_mode_list(&g_gs_config, &mode_count);
    game_configure(game, g_gs_config.has_game ? &g_gs_config.game : NULL, maps, map_count, modes, mode_count, NULL, 0, NULL, 0);
    // WP-E server presets (gameserver.host_type / map_config): the rotation plays as a hosted game
    if (g_gs_config.host_type >= 0 || g_gs_config.map_config) {
        cJSON *request = g_gs_config.game_request[0] ? cJSON_Parse(g_gs_config.game_request) : NULL;
        game_config_host(game, request, g_gs_config.host_type >= 0 ? g_gs_config.host_type : GAME_HOST_CUSTOM);
        cJSON_Delete(request);
    }
}

// ------------------------------------------------------------------ PLAYER_INFO

static void acc_fill_info(const ClientConnection *client, NetPlayerInfoPacket *info, const ClientConnection *to) {
    memset(info, 0, sizeof(*info));
    info->uid = client->player ? client->player->uid : client->id;
    // anonMode: no clan, account or badges for everyone but the player and dev viewers, and the level is
    // `fakeLevel || randInt(1, 100)` (getPlayerAddData, deob-10.0.7.js:176753). fakeLevel starts at 1 (:171332)
    // and only bots get another (createPlayer's config level, :177064), so an anonymous player shows level 1:
    // the random level is never reached (it was rolled per send here before).
    if (client->player && client->player->anon_mode && to != client && !(to && (to->acct.flags & NET_PLAYER_INFO_DEV))) {
        info->level = 1;
        return;
    }
    info->account_id = client->acct.account_id;
    info->level = client->acct.level;
    info->flags = client->acct.flags;
    if (client->acct.hack) info->flags |= NET_PLAYER_INFO_HACKER; // v10 isHacker: the player list's red name
    if (accounts_is_custom_host(client)) info->flags |= NET_PLAYER_INFO_HOST; // v10 game.host: the list's star
    // WP-F: ENT showBadges (settings verifiedBadge / premiumBadge): the player may hide those badges
    // from others (players.js sync showBadges.verified / .premium)
    if (client->player && to != client) {
        if (!(client->player->show_badges & PLAYER_SHOW_BADGE_VERIFIED))
            info->flags &= (uint8_t) ~(NET_PLAYER_INFO_VERIFIED | NET_PLAYER_INFO_CREATOR); // v10 gates both on verifiedBadge
        if (!(client->player->show_badges & PLAYER_SHOW_BADGE_PREMIUM)) info->flags &= (uint8_t) ~NET_PLAYER_INFO_PREMIUM;
    }
    snprintf(info->clan, sizeof(info->clan), "%s", client->acct.clan);
}

// getPlayerAddData's [46] rankedRank and [26] flagIndex of `client` as `to` sees them (deob-10.0.7.js:176753):
//   rankedRank: `account && showBadges.rank ? rankedRank : 0`, for every viewer (anonMode does not gate it);
//   flagIndex:  `anonMode && !viewerIsDev ? -1 : account ? account.stats.flg : -1`, the player itself included.
static void acc_fill_rank_flag(const ClientConnection *client, NetPlayerRankFlagPacket *out, const ClientConnection *to) {
    memset(out, 0, sizeof(*out));
    out->uid = client->player ? client->player->uid : client->id;
    const int account = client->acct.account_id > 0;
    const Player *player = client->player;
    out->ranked_rank = account && (!player || (player->show_badges & PLAYER_SHOW_BADGE_RANK)) ? client->acct.ranked_rank : 0;
    const int anon_hidden = player && player->anon_mode && !(to && (to->acct.flags & NET_PLAYER_INFO_DEV));
    out->flag = account && !anon_hidden ? client->acct.flag : -1;
}

// NET_EXT_KN_PLAYER_RANK_FLAG right after `client`'s PLAYER_INFO to `to`, an EXT peer (an older one has no such subtype)
static void acc_send_rank_flag(const ClientConnection *client, const ClientConnection *to) {
    if (!to || to->peer_minor < NET_PROTOCOL_MINOR_EXT) return;
    NetPlayerRankFlagPacket body;
    acc_fill_rank_flag(client, &body, to);
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(body)];
    const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_PLAYER_RANK_FLAG, &body, sizeof(body));
    if (n) net_send_packet(to->fd, NET_PACKET_EXT, buf, n);
}

// 1 when the account owns title `id` (its "titles", acc_apply_account)
static int acc_owns_title(const ClientConnection *client, const int id) {
    return client->acct.account_id > 0 && id >= 0 && id < SERVER_TITLE_MAX && (client->acct.titles_owned[id / 8] & (1u << (id % 8)));
}

// getPlayerAddData's [52] `anonMode && !viewerIsDev ? -1 : titleIndex` (deob-10.0.7.js:176753) of `client` as `to` sees
// it: the ENT's titleIndex (NET_EXT_KN_LOOK, worn from the spawn), and only a title the account owns (a guest has none)
static int acc_title_for(const ClientConnection *client, const ClientConnection *to) {
    const Player *player = client->player;
    const int anon_hidden = player && player->anon_mode && !(to && (to->acct.flags & NET_PLAYER_INFO_DEV));
    return !anon_hidden && acc_owns_title(client, client->title_index) ? client->title_index : -1;
}

// NET_EXT_KN_PLAYER_TITLE right after `client`'s NET_EXT_KN_PLAYER_RANK_FLAG to `to`, an EXT peer
static void acc_send_title(const ClientConnection *client, const ClientConnection *to) {
    if (!to || to->peer_minor < NET_PROTOCOL_MINOR_EXT) return;
    const NetPlayerTitlePacket body = {.uid = client->player ? client->player->uid : client->id, .title_index = acc_title_for(client, to)};
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(body)];
    const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_PLAYER_TITLE, &body, sizeof(body));
    if (n) net_send_packet(to->fd, NET_PACKET_EXT, buf, n);
}

static void acc_broadcast_info(const ClientConnection *client) {
    if (!g_acc.brain || !client->player) return;
    NetPlayerInfoPacket info;
    for (size_t i = 0; i < g_server->client_count; i++) {
        acc_fill_info(client, &info, &g_server->clients[i]);
        net_send_packet(g_server->clients[i].fd, NET_PACKET_PLAYER_INFO, &info, sizeof(info));
        acc_send_rank_flag(client, &g_server->clients[i]);
        acc_send_title(client, &g_server->clients[i]);
    }
}

void accounts_send_infos_to(ClientConnection *target) {
    if (!g_acc.brain) return;
    for (size_t i = 0; i < g_server->client_count; i++) {
        const ClientConnection *client = &g_server->clients[i];
        if (!client->player || client == target) continue;
        NetPlayerInfoPacket info;
        acc_fill_info(client, &info, target);
        net_send_packet(target->fd, NET_PACKET_PLAYER_INFO, &info, sizeof(info));
        acc_send_rank_flag(client, target);
        acc_send_title(client, target);
    }
}

// ------------------------------------------------------------------ billboard

void accounts_send_billboard(ClientConnection *client) {
    const GsBillboard *bb = gs_billboard_for_cycle(&g_gs_config, g_acc.billboard_cycle);
    if (!bb) return; // no billboard: the maps keep their own posters (no packet)
    if (bb->txt[0]) {
        NetBillboardPacket packet;
        memset(&packet, 0, sizeof(packet));
        snprintf(packet.txt, sizeof(packet.txt), "%s", bb->txt);
        snprintf(packet.txt_col, sizeof(packet.txt_col), "%s", bb->txt_col);
        snprintf(packet.bg_col, sizeof(packet.bg_col), "%s", bb->bg_col);
        net_send_packet(client->fd, NET_PACKET_BILLBOARD, &packet, sizeof(packet));
    }
    if (bb->image[0]) { // older clients ignore the unknown type
        NetBillboardImagePacket image;
        memset(&image, 0, sizeof(image));
        snprintf(image.path, sizeof(image.path), "%s", bb->image);
        net_send_packet(client->fd, NET_PACKET_BILLBOARD_IMAGE, &image, sizeof(image));
    }
}

// ------------------------------------------------------------------ stats commits

// endGame (deob-10.0.3.js:221756-221762): reward = min(premiumT ? 40 : 30, floor(score * rewardMlt / 100)),
// then floor(x 1.5) for a player in challenge mode, else floor(x 2) in a ranked match, for
// accounts that are not hack-flagged, none in hosted (custom) games or noReward modes. A guest
// earns the same (v10's guest profile, config.guestKRCap: the END's reward column is what the
// guest's client banks as Unclaimed Rewards, client/src/ui/v10_rewards.c); the server keeps none.
static int acc_reward(const ClientConnection *client, const Player *player) {
    const GameModeConfig *mode = mode_config(game_mode_id(&g_server->game));
    // a ranked match is hosted (custom) but pays KR like a public game: v10 endGame's reward x2
    // (deob-10.0.3.js:221760-221761) is the ranked branch, so only the custom gate is lifted for it
    if (!g_gs_config.earn_kr || (g_acc.custom && !g_rk.active) || client->acct.hack) return 0;
    if (mode && mode->no_reward) return 0;
    const double mlt = (mode && mode->reward_mlt ? mode->reward_mlt : 1) * (double) g_gs_config.kr_multiplier;
    const int cap = client->acct.premium ? g_gs_config.kr_cap_premium : g_gs_config.kr_cap;
    const int reward = (int) floor((double) player->score * mlt / 100.0);
    const int capped = reward < 0 ? 0 : reward > cap ? cap : reward;
    // after the cap: `if (challMode) reward = floor(reward * 1.5); else if (isRanked) reward = floor(reward * 2)`
    // (deob-10.0.3.js:221758-221762): challenge mode wins over the ranked x2. rules_reward_mlt is 1 outside ranked.
    const float ranked_mlt = rules_reward_mlt(&g_server->game);
    const int ranked = player->chall_mode ? (int) floor((double) capped * 1.5)
                       : ranked_mlt != 1.0f ? (int) floor((double) capped * ranked_mlt) : capped;
    // Claimed KR Packages pay past the cap (deob-10.0.3.js:221792 `reward += additionalReward`), accounts only
    return ranked + (player->additional_reward > 0 ? player->additional_reward : 0);
}

// GameHooks.reward (game_end_round): the END packets' reward column and the commit's "kr".
int accounts_reward(const Player *player) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    return client ? acc_reward(client, player) : 0;
}

// GameHooks.skin_reward (game_end_round, after accounts_reward): v10.0.7 endGame, in a public-type round
// (`isPubType() && null == endIndex`) for an account that is not flagged (deob-10.0.7.js:195123-195160): a 1 in 100
// chance of the official map's current-season mapReward skin (giveSkin "mapreward"), then the round's event pays one
// of its reward skins the account lacks (giveSkin "eventreward", server/src/live_events_server.c). skinReward is the
// later of the two; both are granted with the round's stats commit (acc_add_progress). Never in a Krunker Strike match:
// these are Box Office store skins; Strike's items are its own.
int accounts_skin_reward(const Player *player) {
    ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    if (!client) return 0;
    client->acct.end_map_skin = client->acct.end_event_skin = 0;
    const Game *g = &g_server->game;
    if (client->acct.account_id <= 0 || client->acct.hack || flavor_get() != FLAVOR_BASE || !game_is_pub_type(g)) return 0;
    const int map_index = g->current_map_index >= 0 && (size_t) g->current_map_index < g->map_count
                              ? map_catalog_map_index_of_json(g->maps[g->current_map_index]) : -1;
    const int map_skin = map_index >= 0 ? season_map_reward(SEASON_CURRENT, map_index) : 0;
    if (map_skin > 0 && pcg32_boundedrand(SEASON_MAP_REWARD_CHANCE) == SEASON_MAP_REWARD_CHANCE - 1) client->acct.end_map_skin = map_skin;
    const int event_skin = server_events_reward(client, map_index);
    if (event_skin > 0) client->acct.end_event_skin = event_skin;
    return client->acct.end_event_skin > 0 ? client->acct.end_event_skin : client->acct.end_map_skin;
}

// ------------------------------------------------------------------ WP-E part 2c: progression

// ------------------------------------------------------------------ v10.0.7 mid-match challenges
//
// v10's game server holds account.activeChallenges and runs challenges.update on every event; the event that brings a
// challenge to its target sends CHALLENGE_COMPLETED [index, true, REW] (players.challengeCompleted,
// deob-10.0.7.js:176746-176748, from :180731-180732): the player's "Finish the game to complete: [N] challenge" chat
// line and REW's junk and skins in the match summary (io_challengeCompleted, :225216-225229). The match end's
// finalize still completes and pays it. KrunkNative: the game server reads the account's active challenges from
// kn_brain ("challenges", the list its menu shows) at the join and at each round start, runs the commit's own rule
// (challenge_progress, shared/src/progression.c) over this round's tallies after every event, and on a target reached
// asks kn_brain ("challenge_reached" {id, ci}) to push the frame to the account's sockets. kn_brain stays the
// authority: P_PROGRESS decides and credits the challenge at the commit (services/brain/db_progress.c).

static void acc_challenges_drop(ServerAccount *a) {
    cJSON_Delete(a->challenges);
    a->challenges = NULL;
    a->chal_rid = 0;
    a->chal_told = 0;
}

// the account's activeChallenges again (the join, a new round): what was reported mid-match is forgotten
static void acc_challenges_fetch(ClientConnection *client) {
    ServerAccount *a = &client->acct;
    acc_challenges_drop(a);
    if (!g_acc.brain || !brain_linked() || a->account_id <= 0 || a->hack) return;
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "challenges");
    cJSON_AddNumberToObject(cJSON_AddObjectToObject(frame, "args"), "id", a->account_id);
    if (brain_post(frame, 0) != 0) return; // brain_post consumed the frame
    a->chal_rid = rid;
}

// the "challenges" reply: the list, each challenge's progVal starting at its PV
static int acc_handle_challenges_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid) || !rid->valuedouble) return 0;
    for (size_t i = 0; i < g_server->client_count; i++) {
        ServerAccount *a = &g_server->clients[i].acct;
        if (!a->chal_rid || a->chal_rid != (uint32_t) rid->valuedouble) continue;
        a->chal_rid = 0;
        const cJSON *data = cJSON_GetObjectItem(frame, "data");
        if (!cJSON_IsArray(data)) return 1; // refused (an unknown account): nothing to follow
        a->challenges = cJSON_Duplicate(data, 1);
        a->chal_told = 0;
        int k = 0;
        const cJSON *c;
        cJSON_ArrayForEach(c, a->challenges) {
            if (k >= SERVER_CHALLENGES_MAX) break;
            const cJSON *pv = cJSON_GetObjectItem(c, "PV");
            a->chal_pv[k++] = cJSON_IsNumber(pv) ? pv->valuedouble : 0.0;
        }
        return 1;
    }
    return 0;
}

static int acc_challenge_key_is(const cJSON *challenge, const char *key) {
    const cJSON *dat = cJSON_GetObjectItem(challenge, "DAT");
    const char *ky = cJSON_GetStringValue(cJSON_GetObjectItem(dat, "ky"));
    return ky && key && !strcmp(ky, key);
}

// challenges.update's completion check after the tally of `key` moved (the commit's gates: acc_player_stats `counts`,
// the match fields of acc_add_progress)
static void acc_challenges_update(ClientConnection *client, const Player *player, const char *key) {
    ServerAccount *a = &client->acct;
    if (!cJSON_IsArray(a->challenges) || !a->tally_count || !brain_linked()) return;
    const Game *game = &g_server->game;
    const GameModeConfig *mode = mode_config(game_mode_id(game));
    if (g_acc.custom || (mode && mode->no_reward)) return; // updateAccounts: no challenges (nothing is committed)
    int any = 0, k = 0;
    const cJSON *c;
    cJSON_ArrayForEach(c, a->challenges) {
        if (k >= SERVER_CHALLENGES_MAX) break;
        any |= !(a->chal_told >> k & 1u) && acc_challenge_key_is(c, key);
        k++;
    }
    if (!any) return;
    cJSON *events = cJSON_CreateArray();
    for (int i = 0; i < a->tally_count; i++) {
        const ServerChallengeTally *t = &a->tallies[i];
        cJSON *row = cJSON_CreateArray();
        cJSON_AddItemToArray(row, cJSON_CreateString(t->key));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->value));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->weapon));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->streak));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->item));
        cJSON_AddItemToArray(events, row);
    }
    const ChallengeMatch match = {
        .map_index = game->current_map_index >= 0 && (size_t) game->current_map_index < game->map_count
                         ? map_catalog_map_index_of_json(game->maps[game->current_map_index]) : -1,
        .map_id = -1, // as the commit (no mapId)
        .mode = game_mode_id(game),
        .class_index = player ? player->class_index : client->class_index,
        .ranked = game->config.comp,
        .lt_off = g_rk.active || (mode && mode->no_profile_stats),
        .quit = 0,
    };
    // the event's CHALLENGE_COMPLETED per challenge it completes (in list order), then its UPDATE_CHALLENGES_PROGRESS
    // [CI, progVal, ...] (deob-10.0.7.js:180731-180741, :180933): one "challenge_reached" {id, cis, prog} to kn_brain,
    // which pushes the chgC frames, then the uchp frame, to the account's sockets
    cJSON *cis = cJSON_CreateArray(), *prog = cJSON_CreateArray();
    k = 0;
    cJSON_ArrayForEach(c, a->challenges) {
        if (k >= SERVER_CHALLENGES_MAX) break;
        if (!(a->chal_told >> k & 1u) && acc_challenge_key_is(c, key)) {
            const double before = a->chal_pv[k], ci = cJSON_GetNumberValue(cJSON_GetObjectItem(c, "CI"));
            double pv = before;
            const int touched = challenge_progress(c, events, &match, &pv);
            const int done = challenge_reached_mid_match(c, before, pv);
            if (done) {
                a->chal_told |= 1ull << k;
                cJSON_AddItemToArray(cis, cJSON_CreateNumber(ci));
                server_log("[accounts] %s: challenge %g reached mid-match", client->name, ci);
            }
            if (touched && challenge_progress_reported(c, before, pv, done)) {
                cJSON_AddItemToArray(prog, cJSON_CreateNumber(ci));
                cJSON_AddItemToArray(prog, cJSON_CreateNumber(pv));
            }
            if (touched) a->chal_pv[k] = pv;
        }
        k++;
    }
    if (cJSON_GetArraySize(cis) || cJSON_GetArraySize(prog)) {
        cJSON *frame = cJSON_CreateObject();
        cJSON_AddStringToObject(frame, "type", "acct");
        cJSON_AddNumberToObject(frame, "rid", brain_next_rid());
        cJSON_AddStringToObject(frame, "op", "challenge_reached");
        cJSON *args = cJSON_AddObjectToObject(frame, "args");
        cJSON_AddNumberToObject(args, "id", a->account_id);
        cJSON_AddItemToObject(args, "cis", cis);
        cJSON_AddItemToObject(args, "prog", prog);
        brain_post(frame, 0);
    } else {
        cJSON_Delete(cis);
        cJSON_Delete(prog);
    }
    cJSON_Delete(events);
}

// GameHooks.progress: game.incStat / challenges.update of an account's player, tallied for the
// stats commit (doc/backend.md 8.4). Guests and hack-flagged accounts keep nothing.
void accounts_progress(const Player *player, const int stat, const char *key, const int value, const int weapon, const int streak,
                       const int item) {
    ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    if (!client || client->acct.account_id <= 0 || client->acct.hack || !key || !key[0] || strlen(key) >= sizeof(client->acct.tallies[0].key)) return;
    ServerAccount *a = &client->acct;
    if (stat) {
        const int index = progression_stat_index(key);
        if (index >= 0 && a->stat_counts[index] < UINT32_MAX) a->stat_counts[index]++;
        return;
    }
    const ChallengeKeyKind kind = challenge_key_kind(key);
    if (kind == CHALLENGE_KEY_UNKNOWN || kind == CHALLENGE_KEY_META) return;
    ServerChallengeTally *t = NULL;
    for (int i = 0; i < a->tally_count; i++) {
        ServerChallengeTally *c = &a->tallies[i];
        if (c->weapon == weapon && c->streak == streak && c->item == item && !strcmp(c->key, key)) t = c;
    }
    if (!t) {
        if (a->tally_count >= SERVER_TALLY_MAX) return;
        t = &a->tallies[a->tally_count++];
        memset(t, 0, sizeof(*t));
        snprintf(t->key, sizeof(t->key), "%s", key);
        t->weapon = (int16_t) weapon;
        t->streak = (int16_t) streak;
        t->item = item;
        t->value = kind == CHALLENGE_KEY_ADD ? 0 : value;
    }
    if (kind == CHALLENGE_KEY_ADD) t->value += value;
    else if (kind == CHALLENGE_KEY_MAX || !strcmp(key, "kstk")) t->value = value > t->value ? value : t->value;
    else t->value = value; // SET
    acc_challenges_update(client, player, key); // v10.0.7's mid-match CHALLENGE_COMPLETED
}

// ------------------------------------------------------------------ season-system: found skins

// v7 game.giveSkin -> sendUserSkin (proc 176 with the skin): kn_brain's give_skin op for an
// account in a game with rewards (the KR gate of acc_reward: earn_kr, not a hosted custom game,
// not hack-flagged). On success: challenges.update("find", 1, {item: skin}), "skin" to the
// finder and "skinF" to everyone else (NET_PACKET_SKIN_FOUND).
#ifndef ACC_SKIN_MAX
#define ACC_SKIN_MAX ((int) (sizeof(((ServerAccount *) 0)->skins_owned) * 8))
#endif
#define ACC_SKIN_PENDING 128 // finds awaiting their announcement (a boss kill: every eligible player, twice on a double-drop weekend)
static ClientConnection *acc_client_by_account(int account_id);
static KN_SERVER_TLS struct {
    uint32_t rid;
    int account_id;
    int skin;
} g_skin_pending[ACC_SKIN_PENDING];

// v10.0.7 "Fixed double raid drops sometimes being lost" (a krunker.io server fix, no game.js hunk). KN's loss: the
// frame was sent unreliably (a dropping brain link lost it), and a full g_skin_pending table skipped the grant itself.
// Every grant now carries a ref unique to this process ("gs:<10 random hex>:<n>"), goes out reliably (brain.c resends
// it after a reconnect until the reply comes) and the brain grants a ref once (give_skin_ref, skin_grants). The pending
// table only names who to announce the find to: when it is full the skin is still granted, just not announced.
static KN_SERVER_TLS char g_grant_prefix[24];
static KN_SERVER_TLS uint64_t g_grant_seq;

void accounts_give_skin(const Player *player, const int skin, const char *reason) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    // v10.0.3 KrunkScript player.giveSkin (sendUserSkin "scripting", deob-10.0.3.js:208302-208307) is checked by the
    // script binding (its six skins, a pub-type game or one of four hosted maps): a custom game may grant those
    const int scripting = reason && !strcmp(reason, "scripting");
    if (!g_acc.brain || !brain_linked() || !g_gs_config.earn_kr || (g_acc.custom && !scripting) || !client || client->acct.account_id <= 0 ||
        client->acct.hack || skin <= 0)
        return;
    int slot = -1;
    for (int i = 0; i < ACC_SKIN_PENDING && slot < 0; i++)
        if (!g_skin_pending[i].rid) slot = i;
    if (!g_grant_prefix[0]) {
        char hex[16];
        brain_random_hex(hex, sizeof(hex), 5);
        snprintf(g_grant_prefix, sizeof(g_grant_prefix), "gs:%s", hex);
    }
    char ref[48];
    snprintf(ref, sizeof(ref), "%s:%llu", g_grant_prefix, (unsigned long long) ++g_grant_seq);
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "give_skin");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddNumberToObject(args, "id", client->acct.account_id);
    cJSON_AddNumberToObject(args, "skin", skin);
    cJSON_AddStringToObject(args, "source", reason ? reason : "raid");
    cJSON_AddStringToObject(args, "ref", ref);
    if (brain_post(frame, 1) != 0) {
        server_log_error("[accounts] skin %d for account %d not sent (%s)", skin, client->acct.account_id, ref);
        return; // brain_post consumed the frame
    }
    if (slot < 0) {
        server_log("[accounts] skin %d for account %d granted unannounced: %d finds pending", skin, client->acct.account_id, ACC_SKIN_PENDING);
        return;
    }
    g_skin_pending[slot].rid = rid;
    g_skin_pending[slot].account_id = client->acct.account_id;
    g_skin_pending[slot].skin = skin;
}

// ------------------------------------------------------------------ the Junk wallet (doc/v10/junk.md)

// v7 game.sendUserJunk(reason, player, junk) -> kn_brain's junk_credit op (hundredths). The brain's
// reply prints the finder's "You found [x.xx] Junk" line (game_found_junk); a refused or lost credit
// prints nothing. Like give_skin, the frame is not reliable: a lost link loses the credit, it never
// doubles it. Guests and hack-flagged accounts have no wallet to credit.
#define ACC_JUNK_PENDING 16
static KN_SERVER_TLS struct {
    uint32_t rid;
    int account_id;
    int64_t hundredths;
} g_junk_pending[ACC_JUNK_PENDING];

void accounts_junk_credit(const Player *player, const int64_t hundredths, const char *reason) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    if (!g_acc.brain || !brain_linked() || g_acc.custom || !client || client->acct.account_id <= 0 || client->acct.hack ||
        hundredths <= 0)
        return;
    int slot = -1;
    for (int i = 0; i < ACC_JUNK_PENDING && slot < 0; i++)
        if (!g_junk_pending[i].rid) slot = i;
    if (slot < 0) return;
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "junk_credit");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddNumberToObject(args, "id", client->acct.account_id);
    cJSON_AddNumberToObject(args, "amount", (double) hundredths);
    cJSON_AddStringToObject(args, "reason", reason ? reason : "trigger");
    if (brain_post(frame, 0) != 0) return; // brain_post consumed the frame
    g_junk_pending[slot].rid = rid;
    g_junk_pending[slot].account_id = client->acct.account_id;
    g_junk_pending[slot].hundredths = hundredths;
}

// The junk_credit reply: the finder's line once the brain accepted the credit. -> 1 when it was ours.
static int acc_handle_junk_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_JUNK_PENDING; i++) {
        if (!g_junk_pending[i].rid || g_junk_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        const int account_id = g_junk_pending[i].account_id;
        const int64_t hundredths = g_junk_pending[i].hundredths;
        g_junk_pending[i].rid = 0;
        const cJSON *err = cJSON_GetObjectItem(frame, "err");
        if (cJSON_IsString(err) && err->valuestring[0]) {
            server_log("[accounts] junk %lld for account %d refused: %s", (long long) hundredths, account_id, err->valuestring);
            return 1;
        }
        const ClientConnection *client = acc_client_by_account(account_id);
        const Player *player = client ? client->player : NULL;
        if (player) game_found_junk(&g_server->game, player, junk_value(hundredths)); // io_foundJunk
        return 1;
    }
    return 0;
}

// ------------------------------------------------------------------ the K.P.D call (server_votekick.h)
//
// v10's "kpd" packet reaches its backend through the game server: KrunkNative records the call in
// kn_brain (op kpd_call: the kpd_calls table of migration 0209) with the lobby's identity, map and
// mode, and answers the caller like v10's KPD_RESPONSE ("Reported <name> to the K.P.D", or why not).
// Officers' lists (tabs 1..3) are the kpd_calls / kpd_log / kpd_stats ops, the Demos and Reviewers
// windows (tabs 4, 5) kpd_demos / kpd_reviewers (accounts_kpd_list). Without a coordinator the call is
// still applied (rate limits, log line) and acknowledged: there is nobody else to tell.
#define ACC_KPD_PENDING 8
static KN_SERVER_TLS struct {
    uint32_t rid;
    int conn_id;
    uint8_t tab;        // 0 a call, 1..5 an officer's list, ACC_KPD_RATE a verdict, ACC_KPD_APPLY / _OFFICER / _APPS
    int on;             // ACC_KPD_OFFICER: grant (1) or revoke (0)
    int suspect_id;     // a call's suspect connection (votekick_kpd_recorded)
    float since;        // the request's server time (acc_kpd_expire)
    char name[SERVER_PLAYER_NAME_MAX];
} g_kpd_pending[ACC_KPD_PENDING];
#define ACC_KPD_RATE 0xff
#define ACC_KPD_APPLY 0xfe   // an application (answer: policeRes code 6)
#define ACC_KPD_OFFICER 0xfd // a grant / revoke of the officer flag (/kpd <name> on|off)
#define ACC_KPD_APPS 0xfc    // the pending applications (/kpd apps)
// A brain answer that never comes (the link dropped with the frame on it) would hold its slot, and the
// caller's phone, for good: after this long the request is answered as unreachable and the slot freed.
// The brain answers in well under a second; the client's own no-answer timeout is longer (15 s).
#define ACC_KPD_TIMEOUT_S 10.0f

static int acc_kpd_slot(void) {
    for (int i = 0; i < ACC_KPD_PENDING; i++) {
        if (!g_kpd_pending[i].rid) return i;
    }
    return -1;
}

static const char *acc_map_name(void);

// v10 call types: 1 ranked, 2 comp, 3 custom (a hosted custom lobby), else 0 public
int accounts_kpd_call_type(const ClientConnection *client) {
    return g_server->game.is_ranked || accounts_ranked_active() ? 1 : g_server->game.comp_lobby ? 2
         : (client && accounts_is_custom_host(client)) || g_acc.hosted_map ? 3 : 0;
}

void accounts_kpd_request(ClientConnection *client, const int tab, const ClientConnection *target) {
    const char *name = target ? target->name : "";
    if (!g_acc.brain || !brain_linked()) {
        if (tab) votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_UNAVAILABLE, "No moderation backend on this server", "", "[]");
        else {
            char text[64];
            snprintf(text, sizeof(text), "Reported %s to the K.P.D", name);
            votekick_kpd_reply(client, 0, NET_KPD_REPORTED, text, name, NULL); // logged by this server only
        }
        return;
    }
    const int slot = acc_kpd_slot();
    if (slot < 0) {
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_BUSY, "K.P.D line busy, try again in a moment", name, tab ? "[]" : NULL);
        return;
    }
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", tab == 0 ? "kpd_call" : tab == 2 ? "kpd_log" : tab == 3 ? "kpd_stats" : "kpd_calls");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddNumberToObject(args, "id", client->acct.account_id);
    cJSON_AddStringToObject(args, "name", client->name);
    if (tab == 0) {
        char lobby[32];
        snprintf(lobby, sizeof(lobby), "%s:%s", g_gs_config.node_id, g_acc.lobby_id);
        cJSON_AddNumberToObject(args, "level", client->acct.level);
        cJSON_AddNumberToObject(args, "suspect", target && target->acct.account_id > 0 ? target->acct.account_id : 0);
        cJSON_AddStringToObject(args, "suspect_name", name);
        cJSON_AddStringToObject(args, "lobby", lobby);
        cJSON_AddStringToObject(args, "node", g_gs_config.node_id);
        cJSON_AddStringToObject(args, "region", g_gs_config.region);
        cJSON_AddStringToObject(args, "map", acc_map_name());
        cJSON_AddNumberToObject(args, "mode", game_mode_id(&g_server->game));
        // v10 call types: 1 ranked, 2 comp, 3 custom, else public
        cJSON_AddNumberToObject(args, "typ", accounts_kpd_call_type(client));
    } else {
        cJSON_AddNumberToObject(args, "limit", 50); // the lists; kpd_stats reads the officer's id
    }
    if (brain_post(frame, 0) != 0) {
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_UNAVAILABLE, "K.P.D is unreachable right now", name, tab ? "[]" : NULL);
        return;
    }
    g_kpd_pending[slot].rid = rid;
    g_kpd_pending[slot].conn_id = client->id;
    g_kpd_pending[slot].tab = (uint8_t) tab;
    g_kpd_pending[slot].suspect_id = target ? target->id : -1;
    g_kpd_pending[slot].since = g_server->now;
    snprintf(g_kpd_pending[slot].name, sizeof(g_kpd_pending[slot].name), "%s", name);
}

void accounts_kpd_rate(ClientConnection *officer, const int64_t call_id, const int tagged, const char *suspect) {
    const int slot = g_acc.brain && brain_linked() && call_id > 0 ? acc_kpd_slot() : -1;
    if (slot < 0) { // no coordinator / no record of the call: this server's log is the record
        server_log("[kpd] the verdict on %s is not recorded (no coordinator or call id)", suspect ? suspect : "");
        return;
    }
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "kpd_rate");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddNumberToObject(args, "call", (double) call_id);
    cJSON_AddNumberToObject(args, "id", officer->acct.account_id);
    cJSON_AddNumberToObject(args, "rating", tagged ? 1 : 0);
    if (brain_post(frame, 0) != 0) {
        acc_chat_to(officer, "K.P.D is unreachable right now");
        return;
    }
    g_kpd_pending[slot].rid = rid;
    g_kpd_pending[slot].conn_id = officer->id;
    g_kpd_pending[slot].tab = ACC_KPD_RATE;
    g_kpd_pending[slot].suspect_id = -1;
    g_kpd_pending[slot].since = g_server->now;
    snprintf(g_kpd_pending[slot].name, sizeof(g_kpd_pending[slot].name), "%s", suspect ? suspect : "");
}

// One brain "acct" op for a K.P.D request that answers someone (requester: a connection id, or
// CHAT_CMD_CONSOLE for the server console). -1 when no slot / no brain (nothing was sent).
static int acc_kpd_post(const int requester, const uint8_t tab, const char *op, cJSON *args, const char *name, const int on) {
    const int slot = g_acc.brain && brain_linked() ? acc_kpd_slot() : -1;
    if (slot < 0) {
        cJSON_Delete(args);
        return -1;
    }
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", op);
    cJSON_AddItemToObject(frame, "args", args);
    if (brain_post(frame, 0) != 0) return -1;
    g_kpd_pending[slot].rid = rid;
    g_kpd_pending[slot].conn_id = requester;
    g_kpd_pending[slot].tab = tab;
    g_kpd_pending[slot].on = on;
    g_kpd_pending[slot].suspect_id = -1;
    g_kpd_pending[slot].since = g_server->now;
    snprintf(g_kpd_pending[slot].name, sizeof(g_kpd_pending[slot].name), "%s", name ? name : "");
    return 0;
}

void accounts_kpd_apply(ClientConnection *client, const char *discord, const char *reason) {
    cJSON *args = cJSON_CreateObject();
    cJSON_AddNumberToObject(args, "id", client->acct.account_id);
    cJSON_AddStringToObject(args, "name", client->acct.username[0] ? client->acct.username : client->name);
    cJSON_AddStringToObject(args, "discord", discord);
    cJSON_AddStringToObject(args, "reason", reason);
    if (acc_kpd_post(client->id, ACC_KPD_APPLY, "kpd_apply", args, client->name, 0) != 0)
        votekick_kpd_reply(client, 6, NET_KPD_UNAVAILABLE, "K.P.D is unreachable right now", "", NULL);
}

// The K.P.D window's Demos (tab 4: kpd_demos, a page of 30 suspect groups from `off`, the name `q`) and
// Reviewers (tab 5: kpd_reviewers) lists (NET_EXT_KPD_LIST). The answer comes back through
// acc_handle_kpd_reply as codes 4 / 5 in pages (acc_kpd_send_list).
void accounts_kpd_list(ClientConnection *client, const int tab, const int off, const char *q) {
    if (!g_acc.brain || !brain_linked()) {
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_UNAVAILABLE, "No moderation backend on this server", "", "[]");
        return;
    }
    cJSON *args = cJSON_CreateObject();
    cJSON_AddNumberToObject(args, "id", client->acct.account_id);
    cJSON_AddStringToObject(args, "name", client->name);
    if (tab == 4) {
        cJSON_AddNumberToObject(args, "off", off);
        cJSON_AddNumberToObject(args, "limit", 30); // suspect groups a page: v10's Prev / Next step
        cJSON_AddStringToObject(args, "q", q ? q : "");
    }
    if (acc_kpd_post(client->id, (uint8_t) tab, tab == 4 ? "kpd_demos" : "kpd_reviewers", args, "", 0) != 0)
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_UNAVAILABLE, "K.P.D is unreachable right now", "", "[]");
}

// The answer of a console / chat command: the requester's chat, or the server log for the console
static void acc_kpd_tell(const int requester, const char *text) {
    ClientConnection *client = requester >= 0 ? acc_client_by_id(requester) : NULL;
    if (client) acc_chat_to(client, text);
    else server_log("[kpd] %s", text);
}

int accounts_kpd_officer(const int requester, const char *name, const int on) {
    const ClientConnection *by = requester >= 0 ? acc_client_by_id(requester) : NULL;
    cJSON *args = cJSON_CreateObject();
    cJSON_AddNumberToObject(args, "actor", by && by->acct.account_id > 0 ? by->acct.account_id : 0); // 0: console / config op
    cJSON_AddStringToObject(args, "name", name);
    cJSON_AddNumberToObject(args, "on", on ? 1 : 0);
    if (acc_kpd_post(requester, ACC_KPD_OFFICER, "kpd_officer", args, name, on) != 0) {
        acc_kpd_tell(requester, "K.P.D is unreachable right now (no coordinator)");
        return 0;
    }
    return 1;
}

int accounts_kpd_apps(const int requester) {
    cJSON *args = cJSON_CreateObject();
    cJSON_AddNumberToObject(args, "limit", 10);
    if (acc_kpd_post(requester, ACC_KPD_APPS, "kpd_apps", args, "", 0) != 0) {
        acc_kpd_tell(requester, "K.P.D is unreachable right now (no coordinator)");
        return 0;
    }
    return 1;
}

// ------------------------------------------------------------------ /xp and /kr (Krunker v7.1.4)
//
// v7.1.4's /xp and /kr (server/index.ts:3165-3171, the ct handler 4272-4290) add XP or KR to the sender's own
// account. Here they are kn_brain's op dev_grant (services/brain/db_accounts.c run_dev_grant), which grants only
// to a developer account: the command's host / dev gate (chat_commands.c) lets a custom lobby's host through,
// the brain refuses one that is not a developer. The answer is the sender's chat; the connection's level and KR
// follow (PLAYER_INFO on a level change), the account's social sockets get "ua" from the brain.
#define ACC_GRANT_PENDING 4
#define ACC_GRANT_TIMEOUT_S 10.0f
static KN_SERVER_TLS struct {
    uint32_t rid;
    int conn_id;
    int64_t account_id;
    int kr;
    int amount;
    float since;
} g_grant_pending[ACC_GRANT_PENDING];

int accounts_dev_grant(const int requester, const int kr, const int amount) {
    ClientConnection *client = requester >= 0 ? acc_client_by_id(requester) : NULL;
    if (!client) return 0; // the console has no account (chat_commands.c tells it)
    if (client->acct.account_id <= 0) {
        acc_chat_to(client, "Sign in to an account first");
        return 0;
    }
    int slot = -1;
    for (int i = 0; i < ACC_GRANT_PENDING && slot < 0; i++)
        if (!g_grant_pending[i].rid) slot = i;
    if (!g_acc.brain || !brain_linked() || slot < 0) {
        acc_chat_to(client, slot < 0 && g_acc.brain ? "The account service is busy, try again" : "No account service on this server");
        return 0;
    }
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "dev_grant");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddNumberToObject(args, "actor", (double) client->acct.account_id);
    cJSON_AddStringToObject(args, "kind", kr ? "kr" : "xp");
    cJSON_AddNumberToObject(args, "amount", amount);
    if (brain_post(frame, 0) != 0) { // brain_post consumed the frame
        acc_chat_to(client, "The account service is unreachable right now");
        return 0;
    }
    g_grant_pending[slot].rid = rid;
    g_grant_pending[slot].conn_id = client->id;
    g_grant_pending[slot].account_id = client->acct.account_id;
    g_grant_pending[slot].kr = kr;
    g_grant_pending[slot].amount = amount;
    g_grant_pending[slot].since = g_server->now;
    return 1;
}

// The dev_grant answer: the requester's line ("Added 500 KR (now 1500 KR)" / "Added 5000 XP (level 12)") or the
// brain's refusal; a connection of the account here takes the new level and KR. -> 1 when it was ours.
static int acc_handle_grant_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_GRANT_PENDING; i++) {
        if (!g_grant_pending[i].rid || g_grant_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        const int kr = g_grant_pending[i].kr, amount = g_grant_pending[i].amount;
        const int64_t account_id = g_grant_pending[i].account_id;
        ClientConnection *client = acc_client_by_id(g_grant_pending[i].conn_id);
        g_grant_pending[i].rid = 0;
        const cJSON *err = cJSON_GetObjectItem(frame, "err");
        const cJSON *data = cJSON_GetObjectItem(frame, "data");
        char text[128];
        if (cJSON_IsString(err) && err->valuestring[0]) {
            server_log("[accounts] %s %d for account %lld refused: %s", kr ? "kr" : "xp", amount, (long long) account_id, err->valuestring);
            if (client) acc_chat_to(client, err->valuestring);
            return 1;
        }
        const cJSON *level = cJSON_GetObjectItem(data, "level"), *funds = cJSON_GetObjectItem(data, "funds");
        server_log("[accounts] dev grant: %d %s to account %lld", amount, kr ? "KR" : "XP", (long long) account_id);
        for (size_t c = 0; c < g_server->client_count; c++) {
            ClientConnection *other = &g_server->clients[c];
            if (other->acct.account_id != account_id) continue;
            const int old_level = other->acct.level;
            if (cJSON_IsNumber(level)) other->acct.level = level->valueint;
            if (cJSON_IsNumber(funds)) other->acct.funds = funds->valueint;
            if (other->acct.level != old_level) acc_broadcast_info(other);
        }
        if (kr) snprintf(text, sizeof(text), "Added %d KR (now %d KR)", amount, cJSON_IsNumber(funds) ? funds->valueint : 0);
        else snprintf(text, sizeof(text), "Added %d XP (level %d)", amount, cJSON_IsNumber(level) ? level->valueint : 0);
        if (client) acc_chat_to(client, text);
        return 1;
    }
    return 0;
}

// No answer after ACC_GRANT_TIMEOUT_S (the link dropped with the frame on it): the requester is told, the slot freed;
// a late answer finds no slot. Whether the grant landed then is the account's own (the header shows it).
static void acc_grant_expire(const float now) {
    for (int i = 0; i < ACC_GRANT_PENDING; i++) {
        if (!g_grant_pending[i].rid || now - g_grant_pending[i].since < ACC_GRANT_TIMEOUT_S) continue;
        g_grant_pending[i].rid = 0;
        ClientConnection *client = acc_client_by_id(g_grant_pending[i].conn_id);
        server_log("[accounts] no answer from the brain for a %s grant: released", g_grant_pending[i].kr ? "kr" : "xp");
        if (client) acc_chat_to(client, "The account service did not answer");
    }
}

// A grant / revoke landed: a connection of that account here follows at once (the officer flag the
// cases go by, the player info); its client sees the officer view with its next account data.
static void acc_kpd_officer_live(const int64_t account_id, const int on) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *c = &g_server->clients[i];
        if (account_id <= 0 || c->acct.account_id != account_id) continue;
        if (on) c->acct.flags |= NET_PLAYER_INFO_MOD;
        else c->acct.flags &= (uint8_t) ~NET_PLAYER_INFO_MOD;
        acc_broadcast_info(c);
        if (on) votekick_officer_joined(c); // an open call here is the new officer's case
    }
}

static void acc_kpd_command_reply(const int requester, const int tab, const int on, const char *name, const cJSON *err, const cJSON *data) {
    char text[256];
    if (cJSON_IsString(err) && err->valuestring[0]) {
        snprintf(text, sizeof(text), "K.P.D: %s", err->valuestring);
        acc_kpd_tell(requester, text);
        return;
    }
    if (tab == ACC_KPD_OFFICER) {
        const cJSON *n = cJSON_GetObjectItem(data, "n"), *id = cJSON_GetObjectItem(data, "id");
        snprintf(text, sizeof(text), "%s %s a K.P.D officer", cJSON_IsString(n) ? n->valuestring : name, on ? "is now" : "is no longer");
        acc_kpd_tell(requester, text);
        if (cJSON_IsNumber(id)) acc_kpd_officer_live((int64_t) id->valuedouble, on);
        return;
    }
    const int count = cJSON_IsArray(data) ? cJSON_GetArraySize(data) : 0;
    if (!count) {
        acc_kpd_tell(requester, "No pending K.P.D applications");
        return;
    }
    snprintf(text, sizeof(text), "%d pending K.P.D application%s (/kpd <name> on grants):", count, count == 1 ? "" : "s");
    acc_kpd_tell(requester, text);
    const cJSON *r;
    cJSON_ArrayForEach(r, data) {
        const char *n = cJSON_GetStringValue(cJSON_GetObjectItem(r, "n")), *d = cJSON_GetStringValue(cJSON_GetObjectItem(r, "discord"));
        const char *why = cJSON_GetStringValue(cJSON_GetObjectItem(r, "reason"));
        const cJSON *jop = cJSON_GetObjectItem(r, "jop"), *jor = cJSON_GetObjectItem(r, "jor");
        snprintf(text, sizeof(text), "%s (%d/%d helpful, discord %s): %.120s", n ? n : "?", cJSON_IsNumber(jop) ? jop->valueint : 0,
                 cJSON_IsNumber(jor) ? jor->valueint : 0, d ? d : "?", why ? why : "");
        acc_kpd_tell(requester, text);
    }
}

// Pending K.P.D requests older than ACC_KPD_TIMEOUT_S: the caller gets the unreachable answer (a call's
// code 0, an officer's list its tab with no rows) and the slot is free again. A late brain answer for
// a freed request finds no slot and is ignored (acc_handle_kpd_reply).
static void acc_kpd_expire(const float now) {
    for (int i = 0; i < ACC_KPD_PENDING; i++) {
        if (!g_kpd_pending[i].rid || now - g_kpd_pending[i].since < ACC_KPD_TIMEOUT_S) continue;
        const int tab = g_kpd_pending[i].tab, conn_id = g_kpd_pending[i].conn_id;
        char name[SERVER_PLAYER_NAME_MAX];
        snprintf(name, sizeof(name), "%s", g_kpd_pending[i].name);
        g_kpd_pending[i].rid = 0;
        server_log("[kpd] no answer from the brain for %s (tab %d): released", name, tab);
        if (tab == ACC_KPD_RATE) continue;
        if (tab == ACC_KPD_OFFICER || tab == ACC_KPD_APPS) {
            acc_kpd_tell(conn_id, "K.P.D is unreachable right now");
            continue;
        }
        ClientConnection *client = acc_client_by_id(conn_id);
        if (client && tab == ACC_KPD_APPLY) {
            votekick_kpd_reply(client, 6, NET_KPD_UNAVAILABLE, "K.P.D is unreachable right now", "", NULL);
            continue;
        }
        if (client) votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_UNAVAILABLE, "K.P.D is unreachable right now", name, tab ? "[]" : NULL);
    }
}

// The pages of a list being built: each page is one JSON array that fits a NET_EXT_KPD_RESPONSE tail.
#define ACC_KPD_ROOM (NET_EXT_BODY_MAX - (int) sizeof(NetKpdResponsePacket))
#define ACC_KPD_PAGES_MAX 256 // a Demos page (30 suspect groups, ~200 bytes a demo row) is ~15 packets; more are cut
typedef struct {
    char *pages[ACC_KPD_PAGES_MAX];
    int count;
    char text[ACC_KPD_ROOM + 1];
    size_t len;
} KpdPages;

// Closes the page being built into the page list
static void kpd_pages_flush(KpdPages *kp) {
    if (!kp->len) return;
    kp->text[kp->len++] = ']';
    kp->text[kp->len] = 0;
    if (kp->count < ACC_KPD_PAGES_MAX) kp->pages[kp->count++] = strdup(kp->text);
    kp->len = 0;
}

// Adds one row (its JSON text) to the page being built. A row too long for a packet is left out.
static void kpd_pages_add(KpdPages *kp, const char *text) {
    const size_t n = strlen(text);
    if (!n || n + 2 > ACC_KPD_ROOM) return; // "[" row "]"
    if (kp->len && kp->len + 1 + n + 1 > ACC_KPD_ROOM) kpd_pages_flush(kp); // the page is full: close it
    kp->text[kp->len] = kp->len ? ',' : '[';
    kp->len++;
    memcpy(kp->text + kp->len, text, n);
    kp->len += n;
}

// An officer's list (policeRes code `tab`) in as many NET_EXT_KPD_RESPONSE packets as it needs: each
// carries a whole JSON array of rows and `name` "page/pages" (1-based); the client joins the pages and
// renders the list with the last one. A row longer than one packet is left out. (One packet holds
// about three Distress Calls rows: a list cut to fit one would not parse.)
// `more` (the Demos window, tab 4: another page of suspect groups exists after this one) is a trailer
// element {"more":1} as the array's last element, only then: the client drops it and reads it as more.
static void acc_kpd_send_list(const ClientConnection *client, const int tab, const cJSON *data, const int more) {
    KpdPages kp = {.count = 0, .len = 0};
    const cJSON *rows = cJSON_IsArray(data) ? data : NULL, *row;
    cJSON_ArrayForEach(row, rows) {
        char *text = cJSON_PrintUnformatted(row);
        if (text) kpd_pages_add(&kp, text);
        free(text);
    }
    if (more) kpd_pages_add(&kp, "{\"more\":1}");
    kpd_pages_flush(&kp);
    if (!kp.count) {
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_REPORTED, "", "", "[]");
        return;
    }
    for (int i = 0; i < kp.count; i++) {
        char tag[16];
        snprintf(tag, sizeof(tag), "%d/%d", i + 1, kp.count);
        votekick_kpd_reply(client, (uint8_t) tab, NET_KPD_REPORTED, "", tag, kp.pages[i] ? kp.pages[i] : "[]");
        free(kp.pages[i]);
    }
}

static int acc_handle_kpd_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_KPD_PENDING; i++) {
        if (!g_kpd_pending[i].rid || g_kpd_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        const int tab = g_kpd_pending[i].tab, suspect_id = g_kpd_pending[i].suspect_id;
        ClientConnection *client = acc_client_by_id(g_kpd_pending[i].conn_id);
        char name[SERVER_PLAYER_NAME_MAX];
        snprintf(name, sizeof(name), "%s", g_kpd_pending[i].name);
        g_kpd_pending[i].rid = 0;
        const cJSON *err = cJSON_GetObjectItem(frame, "err");
        const cJSON *data = cJSON_GetObjectItem(frame, "data");
        const int failed = cJSON_IsString(err) && err->valuestring[0];
        if (tab == 0 && !failed) { // the record's id: an officer joining later gets the case with it
            const cJSON *id = cJSON_GetObjectItem(data, "id");
            if (cJSON_IsNumber(id)) votekick_kpd_recorded(suspect_id, (int64_t) id->valuedouble);
        }
        if (tab == ACC_KPD_RATE) {
            server_log("[kpd] the verdict on %s: %s", name, failed ? err->valuestring : "recorded");
            if (failed && client) acc_chat_to(client, err->valuestring);
            return 1;
        }
        if (tab == ACC_KPD_OFFICER || tab == ACC_KPD_APPS) {
            server_log("[kpd] %s%s: %s", tab == ACC_KPD_APPS ? "applications" : g_kpd_pending[i].on ? "grant " : "revoke ",
                       tab == ACC_KPD_APPS ? "" : name, failed ? err->valuestring : "done");
            acc_kpd_command_reply(g_kpd_pending[i].conn_id, tab, g_kpd_pending[i].on, name, err, data);
            return 1;
        }
        if (tab == ACC_KPD_APPLY) {
            server_log("[kpd] application of %s: %s", name, failed ? err->valuestring : "received");
            if (client) votekick_kpd_reply(client, 6, failed ? NET_KPD_REFUSED : NET_KPD_REPORTED,
                                           failed ? err->valuestring : "Application sent! The K.P.D will review it.", "", NULL);
            return 1;
        }
        if (!client) return 1; // left meanwhile
        if (cJSON_IsString(err) && err->valuestring[0]) {
            const int already = strstr(err->valuestring, "lready") != NULL;
            votekick_kpd_reply(client, (uint8_t) tab, already ? NET_KPD_BUSY : NET_KPD_REFUSED, err->valuestring, name, tab ? "[]" : NULL);
            return 1;
        }
        if (tab == 0) {
            char text[64];
            snprintf(text, sizeof(text), "Reported %s to the K.P.D", name);
            votekick_kpd_reply(client, 0, NET_KPD_REPORTED, text, name, NULL);
        } else if (tab == 4) { // the Demos window: {demos: rows, more} (kpd_demos)
            acc_kpd_send_list(client, tab, cJSON_GetObjectItem(data, "demos"), cJSON_IsTrue(cJSON_GetObjectItem(data, "more")));
        } else if (tab == 5) { // the Reviewers window: {reviewers: rows} (kpd_reviewers)
            acc_kpd_send_list(client, tab, cJSON_GetObjectItem(data, "reviewers"), 0);
        } else {
            acc_kpd_send_list(client, tab, data, 0);
        }
        return 1;
    }
    return 0;
}

static int acc_handle_skin_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_SKIN_PENDING; i++) {
        if (!g_skin_pending[i].rid || g_skin_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        const int account_id = g_skin_pending[i].account_id, skin = g_skin_pending[i].skin;
        g_skin_pending[i].rid = 0;
        const cJSON *err = cJSON_GetObjectItem(frame, "err");
        if (cJSON_IsString(err) && err->valuestring[0]) {
            server_log("[accounts] skin %d for account %d refused: %s", skin, account_id, err->valuestring);
            return 1;
        }
        ClientConnection *client = acc_client_by_account(account_id);
        // account.addSkin: the found skin is wearable at once, as the event drops' (brain_events.c spin_reply); v10.0.7
        // "Fixed items sometimes being unusable without a game reload"
        if (client && client->acct.skins_known && skin >= 0 && skin < ACC_SKIN_MAX)
            client->acct.skins_owned[skin >> 3] |= (uint8_t) (1u << (skin & 7));
        const Player *player = client ? client->player : NULL;
        if (!player) return 1;
        accounts_progress(player, 0, "find", 1, -1, -1, skin); // challenges.update(game, "find", 1, {item})
        const NetSkinFoundPacket found = {.uid = player->uid, .skin = skin};
        game_send(&g_server->game, player->uid, NET_PACKET_SKIN_FOUND, &found, sizeof(found));                     // "skin"
        game_send(&g_server->game, NET_TARGET_EXCEPT(player->uid), NET_PACKET_SKIN_FOUND, &found, sizeof(found)); // broadcastEx "skinF"
        return 1;
    }
    return 0;
}

static void acc_progress_clear(ServerAccount *a) {
    memset(a->stat_counts, 0, sizeof(a->stat_counts));
    a->tally_count = 0;
}

// The commit's progression fields: "stats" (incStat deltas, transferStats), "prog" (the challenge
// tallies [key, value, weapon, streak], plus game.js endGame's "w" / "gp"), "medals" ({name:
// count}, player.medals) and the match context of checkChallenge (mapIndex, mapId, ranked).
static void acc_add_progress(cJSON *p, const ClientConnection *client, const Player *player, const int final, const int won) {
    const ServerAccount *a = &client->acct;
    const GameModeConfig *match_mode = mode_config(game_mode_id(&g_server->game));
    // v10.0.3 transferStats (deob-10.0.3.js:217372-217380): tmpStats reach account.stats only `isPubType() && !isRanked &&
    // !mode.noProfileStats` (Raid); the tallies are dropped either way
    if (!(match_mode && match_mode->no_profile_stats) && !g_rk.active) {
        cJSON *stats = cJSON_AddObjectToObject(p, "stats");
        for (int i = 0; i < PROGRESSION_STAT_COUNT; i++)
            if (a->stat_counts[i]) cJSON_AddNumberToObject(stats, g_progression_stats[i], a->stat_counts[i]);
    }
    cJSON *prog = cJSON_AddArrayToObject(p, "prog");
    for (int i = 0; i < a->tally_count; i++) {
        const ServerChallengeTally *t = &a->tallies[i];
        cJSON *row = cJSON_CreateArray();
        cJSON_AddItemToArray(row, cJSON_CreateString(t->key));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->value));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->weapon));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->streak));
        cJSON_AddItemToArray(row, cJSON_CreateNumber(t->item));
        cJSON_AddItemToArray(prog, row);
    }
    if (final) { // game.js endGame: challenges.update(game, "w") for the winners, "gp" for everyone
        const char *keys[2] = {"w", "gp"};
        for (int i = won ? 0 : 1; i < 2; i++) {
            cJSON *row = cJSON_CreateArray();
            cJSON_AddItemToArray(row, cJSON_CreateString(keys[i]));
            cJSON_AddItemToArray(row, cJSON_CreateNumber(1));
            cJSON_AddItemToArray(row, cJSON_CreateNumber(-1));
            cJSON_AddItemToArray(row, cJSON_CreateNumber(-1));
            cJSON_AddItemToArray(row, cJSON_CreateNumber(-1));
            cJSON_AddItemToArray(prog, row);
        }
        // endGame's tmpBPData before the cap (unbpp, bp_match_points): public matches only (isPubType), the
        // score part, and the play term, which 10.0.3 keeps off (isEmptyLobby is true for every match there).
        // kn_brain applies the daily cap and the pass (db_season.c).
        const Game *g = &g_server->game;
        const GameModeConfig *mode = mode_config(game_mode_id(g));
        const float minutes = (float) g->config.game_time;
        const float total = g->round_length > 0.0f ? g->round_length : minutes > 0.0f ? minutes * 60.0f : 240.0f;
        const float elapsed = total - (g->round_timer > 0.0f ? g->round_timer : 0.0f);
        const float played = client->acct.match_since > 0.0f ? g_server->now - client->acct.match_since : 0.0f;
        const BpMatchInput bp = {
            .score = player ? player->score : 0,
            .reward_mlt = mode && mode->reward_mlt ? mode->reward_mlt : 1.0,
            .pub_type = game_is_pub_type(g),
            .raid = game_mode_id(g) == MODE_ID_RAID,
            .empty_lobby = 1,
            .play_ms = played * 1000.0,
            .elapsed_ms = elapsed * 1000.0,
        };
        if (bp.pub_type) cJSON_AddNumberToObject(p, "bpp", (double) bp_match_points(&bp));
        // endGame's skin drops, decided with the END (accounts_skin_reward: the end table's skinReward cell): the map's
        // reward skin, then the event's
        if (player && client->acct.end_map_skin > 0) accounts_give_skin(player, client->acct.end_map_skin, "mapreward");
        if (player && client->acct.end_event_skin > 0) accounts_give_skin(player, client->acct.end_event_skin, "eventreward");
    }
    cJSON *medals = cJSON_AddObjectToObject(p, "medals");
    for (int i = 0; player && i < PLAYER_MEDAL_SLOTS && i < PROGRESSION_MEDAL_COUNT; i++)
        if (player->medal_counts[i]) cJSON_AddNumberToObject(medals, g_progression_medals[i], player->medal_counts[i]);
    const Game *game = &g_server->game;
    cJSON_AddNumberToObject(p, "mapIndex", game->current_map_index >= 0 && (size_t) game->current_map_index < game->map_count
                                              ? map_catalog_map_index_of_json(game->maps[game->current_map_index]) : -1);
    cJSON_AddBoolToObject(p, "ranked", game->config.comp); // checkChallenge: T "ranked" needs game.isComp
    // challenges.update: a DAT.lt challenge moves only `!game.isRanked && !mode.noProfileStats` (deob-10.0.3.js:202974)
    cJSON_AddBoolToObject(p, "ltOff", g_rk.active || (match_mode && match_mode->no_profile_stats));
}

// ------------------------------------------------------------------ v10.0.3 event kill pools

// The ongoing events the brain serves ("welcome" gameEvents, "game-events" pushes): v10's
// game.ongoingEvents, which its host sets from the events API (the bundle only reads it). Empty
// without a brain: no draws. accounts_round_changed reads it for the round's eventIndex.
static KN_SERVER_TLS KillPoolEvents g_kill_events;
// This round's draws of one connection, filled at the round's commit (acc_commit_round), read by its
// stats (acc_player_stats) and the end items (NET_EXT_KN_END_ITEM)
#define ACC_KILL_ITEMS_MAX 64
static KN_SERVER_TLS struct {
    int client_id;
    int count;
    KillReward items[KILL_POOL_DRAWS_MAX];
} g_kill_items[ACC_KILL_ITEMS_MAX];
static KN_SERVER_TLS int g_kill_item_count;

static void acc_kill_events_set(const cJSON *events) {
    const int had = g_kill_events.count;
    kill_pools_parse(&g_kill_events, events);
    if (had || g_kill_events.count) server_log("[events] %d ongoing event(s), kill pools %s", g_kill_events.count, kill_pools_any(&g_kill_events) ? "on" : "off");
    server_events_set(events); // the same list as config.events: eventIndex, limitedTimeMode, rewards (live_events_server.c)
}

static const KillReward *acc_kill_items(const ClientConnection *client, int *count) {
    for (int i = 0; i < g_kill_item_count; i++) {
        if (g_kill_items[i].client_id != client->id) continue;
        *count = g_kill_items[i].count;
        return g_kill_items[i].items;
    }
    *count = 0;
    return NULL;
}

// endGame (deob-10.0.3.js:221726, :221797-221807): an account that is not hack-flagged (nor a K.P.D
// officer's watch, kpdData: KrunkNative's officers play their own account) draws getKillReward once per
// kill, at most 30 times, when an ongoing event has kill pools, in a public-type game. KrunkNative
// differences: only a game whose items are kept draws (v10 still shows the draws of a noReward mode,
// Raid, which updateAccounts then drops, :217255), and Krunker Strike never (its items are its own).
static void acc_kill_pools_draw(ClientConnection *client) {
    const GameModeConfig *mode = mode_config(game_mode_id(&g_server->game));
    if (g_kill_item_count >= ACC_KILL_ITEMS_MAX || !client->player || client->acct.account_id <= 0 || client->acct.hack ||
        !game_is_pub_type(&g_server->game) || (mode && mode->no_reward) || flavor_get() != FLAVOR_BASE || !kill_pools_any(&g_kill_events))
        return;
    KillReward items[KILL_POOL_DRAWS_MAX];
    const int n = kill_pools_draw_kills(&g_kill_events, client->player->kills, NULL, NULL, items, KILL_POOL_DRAWS_MAX);
    if (!n) return;
    g_kill_items[g_kill_item_count].client_id = client->id;
    g_kill_items[g_kill_item_count].count = n;
    memcpy(g_kill_items[g_kill_item_count].items, items, sizeof(items[0]) * (size_t) n);
    g_kill_item_count++;
    // the END's otherData.items: one NET_EXT_KN_END_ITEM each, after the END (the end screen keeps them)
    for (int i = 0; i < n && client->peer_minor >= NET_PROTOCOL_MINOR_EXT; i++) {
        NetEndItemPacket item;
        memset(&item, 0, sizeof(item));
        item.skin = items[i].skin;
        snprintf(item.icon, sizeof(item.icon), "%s", items[i].icon);
        uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(item)];
        const uint16_t len = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_END_ITEM, &item, sizeof(item));
        if (len) net_send_packet(client->fd, NET_PACKET_EXT, buf, len);
    }
    server_log("[events] %s (account %d): %d kill pool item(s) for %u kill(s)", client->name, client->acct.account_id, n, client->player->kills);
}

// updateAccounts (deob-10.0.3.js:217260-217282): the items grouped by skin, {id, quantity}; kn_brain's
// "stats" op adds them to the inventory once per match (services/brain/accounts.c)
static void acc_add_kill_items(cJSON *p, const ClientConnection *client) {
    int n;
    const KillReward *items = acc_kill_items(client, &n);
    if (!n) return;
    cJSON *list = cJSON_AddArrayToObject(p, "itemRewards");
    for (int i = 0; i < n; i++) {
        int seen = 0, quantity = 0;
        for (int k = 0; k < n; k++) {
            if (items[k].skin != items[i].skin) continue;
            if (k < i) seen = 1;
            quantity++;
        }
        if (seen) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", items[i].skin);
        cJSON_AddNumberToObject(o, "quantity", quantity);
        cJSON_AddItemToArray(list, o);
    }
}

#define ACC_KRUNKCUP_JERSEY 7794 // config.krunkCupJersey (deob-10.0.7.js:19788): KrunkCup Jerseys, 48 team styles

// Not const: skin_counters_take drains the client's pending skin counters into the frame.
static cJSON *acc_player_stats(ClientConnection *client, const int final) {
    const Player *player = client->player;
    const GameModeConfig *mode = mode_config(game_mode_id(&g_server->game));
    // updateAccounts: hosted games and noReward modes only add time played
    const int counts = !g_acc.custom && !(mode && mode->no_reward) && !client->acct.hack;
    // v10 updateAccounts (deob-10.0.3.js:217213): the score is added outside the ranked branch (:217302), so a ranked
    // match adds it while its games, kills, deaths and wins stay out (a ranked match is hosted: custom)
    const int ranked_score = g_rk.active && !(mode && mode->no_reward) && !client->acct.hack;
    // v10.0.3 updateAccounts (deob-10.0.3.js:217283-217296): `if (mode.noProfileStats) ; else if (isRanked) ...; else
    // {games++, kills, deaths, wins}`: Raid adds no games, kills, deaths or wins, its score (XP) still counts
    const int profile = counts && !(mode && mode->no_profile_stats);
    const float seconds = client->acct.match_since > 0.0f ? g_server->now - client->acct.match_since : 0.0f;
    const int won = final && client->acct.round_result == 1;

    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "accountId", client->acct.account_id);
    cJSON_AddStringToObject(p, "name", client->name);
    cJSON_AddNumberToObject(p, "kills", profile && player ? player->kills : 0);
    cJSON_AddNumberToObject(p, "deaths", profile && player ? player->deaths : 0);
    cJSON_AddNumberToObject(p, "score", (counts || ranked_score) && player ? player->score : 0);
    cJSON_AddBoolToObject(p, "won", profile && won);
    cJSON_AddNumberToObject(p, "timePlayed", (double) (int64_t) (seconds * 1000.0f)); // ms (Krunker timePlayed)
    cJSON_AddNumberToObject(p, "games", profile && final ? 1 : 0);
    cJSON_AddNumberToObject(p, "kr", final && player ? player->reward : 0); // game_end_round -> accounts_reward
    cJSON_AddNumberToObject(p, "xp", counts && player && player->score > 0 ? player->score : 0);
    // v10 saveClassScores only `isPubType() && !isRanked` (v10:173631): no class index, no class XP (db "c<i>")
    const int class_index = rules_ranked_no_class_xp(&g_server->game) ? -1 : player ? player->class_index : client->class_index;
    cJSON_AddNumberToObject(p, "classIndex", class_index);
    if (counts) acc_add_progress(p, client, player, final, won); // WP-E part 2c (v7 updateAccounts / checkChallenges)
    // v10.0.7's KrunkCup (the Leaderboards' KrunkCup, deob-10.0.7.js:140281-140298: "Equip a KrunkCup jersey with a team
    // style and play!"): the match's kills, score and game count for the team of the KrunkCup Jerseys the player wears
    // (body slot, store 7794, config.krunkCupJersey :19788); kn_brain reads the style (the team) itself (db_krunkcup.c)
    if (profile && player && player->cosmetics.body == ACC_KRUNKCUP_JERSEY) cJSON_AddBoolToObject(p, "kcJersey", 1);
    if (final) acc_add_kill_items(p, client); // v10.0.3 event kill pools
    // v10.0.4 takeSkinStats (deob-10.0.4.js:191561-191585): the counter skins' counts, saved for an account (not a
    // hacker, not a K.P.D game) in a public-type game; endGame (:191612) and a leave (saveSkinStats) take them
    cJSON *skin_stats = skin_counters_take(client, client->acct.account_id > 0 && !client->acct.hack && game_is_pub_type(&g_server->game));
    if (skin_stats) cJSON_AddItemToObject(p, "skinStats", skin_stats);
    // v10.0.3's raid record (services/brain/raids.c, doc/v10/rules-1003.md): one run per player in a public-type
    // Raid round on an official map. noProfileStats keeps the run out of the profile stats above; the brain's
    // duplicate check makes it once per match. cleared is the winCondition's didWin, time player.timer (raid.onEnd).
    if (final && game_mode_id(&g_server->game) == MODE_ID_RAID && game_is_pub_type(&g_server->game)) {
        const Game *g = &g_server->game;
        const int map_index = g->current_map_index >= 0 && (size_t) g->current_map_index < g->map_count
                                  ? map_catalog_map_index_of_json(g->maps[g->current_map_index])
                                  : -1;
        if (map_index >= 0) {
            cJSON *raid = cJSON_AddObjectToObject(p, "raid");
            cJSON_AddNumberToObject(raid, "map", map_index);
            cJSON_AddBoolToObject(raid, "cleared", won);
            cJSON_AddNumberToObject(raid, "time", won && player && player->mode.has_timer ? (double) (int) (player->mode.timer * 1000.0f) : 0);
            cJSON_AddNumberToObject(raid, "aiKills", player ? player->mode.ai_kills : 0);
            cJSON_AddNumberToObject(raid, "bossKills", player ? player->mode.boss_kills : 0);
            cJSON_AddNumberToObject(raid, "deaths", player ? player->deaths : 0);
        }
    }
    return p;
}

// v10's endData.ed as endGame leaves it after the per-player ENDs (deob-10.0.7.js:195285-195292): for every player in
// the end order, one value per endStats column. "name" is [name] (getName, no account), the others go through endForm
// (deob-10.0.7.js:18315-18353): reward "<span style='color:#F8C55C'>+N</span> KR" / "NONE" ([that, skinReward] for a
// player endGame dropped a skin for, :195262), time the timer / "DNF",
// infected / found convs, weapon weaponTier, obj / objective objectiveScore, dmg round(dmgDealt), downs deaths,
// points score; a column without an endForm entry is the player's own field. A MatchResult post (typ 8) keeps it as
// its lnk2 (doc/v10/parity-audit-2026-11-20-social.md, round 8).
static const char *const k_acc_end_stats[] = {"sid", "name", "score", "kills", "deaths", "reward", NULL}; // config.endStats

static cJSON *acc_end_value(const Player *p, const char *stat) {
    if (!strcmp(stat, "sid")) return cJSON_CreateNumber(p->uid);
    if (!strcmp(stat, "name")) {
        cJSON *a = cJSON_CreateArray();
        cJSON_AddItemToArray(a, cJSON_CreateString(p->name));
        return a;
    }
    if (!strcmp(stat, "reward")) {
        char s[96] = "NONE";
        if (p->reward) snprintf(s, sizeof(s), "<span style='color:#F8C55C'>+%d</span> KR", p->reward);
        if (p->skin_reward <= 0) return cJSON_CreateString(s);
        // `"reward" == stat && skinReward`: the cell is [reward, skinReward] (deob-10.0.7.js:195262)
        cJSON *a = cJSON_CreateArray();
        cJSON_AddItemToArray(a, cJSON_CreateString(s));
        cJSON_AddItemToArray(a, cJSON_CreateNumber(p->skin_reward));
        return a;
    }
    if (!strcmp(stat, "time")) {
        if (!p->mode.has_timer) return cJSON_CreateString("DNF");
        const int tenths = (int) floorf(p->mode.timer * 10.0f + 0.0001f);
        char s[32];
        snprintf(s, sizeof(s), "%02d:%02d.%d", tenths / 600 % 60, tenths / 10 % 60, tenths % 10);
        return cJSON_CreateString(s);
    }
    if (!strcmp(stat, "infected") || !strcmp(stat, "found")) return cJSON_CreateNumber(p->mode.convs);
    if (!strcmp(stat, "weapon")) return cJSON_CreateNumber(p->mode.weapon_tier);
    if (!strcmp(stat, "obj")) return cJSON_CreateNumber(p->mode.objective_score);
    if (!strcmp(stat, "melees")) return cJSON_CreateNumber(p->mode.melees);
    if (!strcmp(stat, "setbacks")) return cJSON_CreateNumber(p->mode.setbacks);
    if (!strcmp(stat, "assists")) return cJSON_CreateNumber(p->assists);
    if (!strcmp(stat, "rounds")) return cJSON_CreateNumber(p->mode.rounds);
    return cJSON_CreateNumber(mode_leader_stat_value(p, stat)); // score, kills, deaths, caps, dmg, zombies, downs, ...
}

static cJSON *acc_end_table(void) {
    Game *game = &g_server->game;
    Player *sorted[64];
    size_t count = 0;
    for (size_t i = 0; i < game->player_count && count < 64; i++)
        if (game->players[i]) sorted[count++] = game->players[i];
    if (game->mode) mode_sort_players(game, sorted, count);
    const char *const *stats = game->mode && game->mode->config.end_stats ? game->mode->config.end_stats : k_acc_end_stats;
    cJSON *ed = cJSON_CreateArray();
    for (size_t i = 0; i < count; i++)
        for (int k = 0; stats[k]; k++) cJSON_AddItemToArray(ed, acc_end_value(sorted[i], stats[k]));
    return ed;
}

// One commit frame for `clients` (final: round end, else a mid-round leave).
static void acc_commit(ClientConnection **clients, const int count, const int final, const char *match_id) {
    if (!g_acc.brain || !count) return;
    cJSON *frame = cJSON_CreateObject();
    const uint32_t rid = brain_next_rid();
    cJSON_AddStringToObject(frame, "type", "commit");
    acc_flavor_tag(frame);
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "lobbyId", g_acc.lobby_id);
    cJSON_AddStringToObject(frame, "matchId", match_id);
    cJSON_AddBoolToObject(frame, "final", final);
    cJSON_AddStringToObject(frame, "map", acc_map_name());
    cJSON_AddNumberToObject(frame, "mode", game_mode_id(&g_server->game));
    cJSON_AddBoolToObject(frame, "custom", g_acc.custom);
    cJSON_AddBoolToObject(frame, "comp", g_server->game.config.comp); // v10 isComp: a competitive game gets no end-screen 2x XP
    cJSON_AddBoolToObject(frame, "classDouble", g_acc.class_double);  // v10 isDoubleClassXP, set when the round started
    if (final) cJSON_AddItemToObject(frame, "ed", acc_end_table()); // the end table a Share Match Results posts (typ 8)
    cJSON *players = cJSON_AddArrayToObject(frame, "players");
    for (int i = 0; i < count; i++) {
        cJSON_AddItemToArray(players, acc_player_stats(clients[i], final));
        acc_progress_clear(&clients[i]->acct);
        clients[i]->acct.committed = 1;
        server_log("[stats] %s %s (account %d): K %u D %u S %d%s", final ? "final" : "partial", clients[i]->name, clients[i]->acct.account_id,
                   clients[i]->player ? clients[i]->player->kills : 0, clients[i]->player ? clients[i]->player->deaths : 0,
                   clients[i]->player ? clients[i]->player->score : 0, final && clients[i]->acct.round_result == 1 ? " won" : "");
    }
    brain_post(frame, 1);
}

static int acc_should_commit(const ClientConnection *client) {
    return client->acct.account_id > 0 && client->acct.match_since > 0.0f && !client->acct.committed;
}

// ------------------------------------------------------------------ v10 Turf Wars

static void acc_turf_round_start(void) {
    const Game *game = &g_server->game;
    memset(&g_turf, 0, sizeof(g_turf));
    const int map = game->current_map_index >= 0 && (size_t) game->current_map_index < game->map_count
                        ? map_catalog_map_index_of_json(game->maps[game->current_map_index]) : -1; // turf_wars.h: mapIndex
    // isEligibleGame (game.isPubType(): no host, or mimicPubs) + isEligibleMap: a round on Burg /
    // Sandstorm / Subzero in FFA / TDM. A published map (v10 isCustom && customMapData) and ranked
    // never count. A hosted game counts when its request (a player's Host Game config, the operator's preset)
    // sets mimicPubs, as v10 counts it: the flag reaches game.mimic_pubs through every round.
    g_turf.eligible = brain_enabled() && turf_game_eligible(map, game_mode_id(game), game_is_pub_type(game),
                                                            g_acc.published_map[0] != 0, g_rk.active);
    g_turf.map_index = map;
}

static TurfRecord *acc_turf_record(const ClientConnection *client) {
    for (int i = 0; i < g_turf.count; i++) {
        if (g_turf.records[i].account_id == client->acct.account_id) return &g_turf.records[i];
    }
    if (g_turf.count >= ACC_TURF_MAX) return NULL;
    TurfRecord *r = &g_turf.records[g_turf.count++];
    memset(r, 0, sizeof(*r));
    r->account_id = client->acct.account_id;
    snprintf(r->clan, sizeof(r->clan), "%s", client->acct.clan);
    return r;
}

// GameHooks.kill: territorialWars.onPlayerDeath
void accounts_on_kill(const Player *victim, const Player *killer) {
    if (!g_turf.eligible || !victim || !killer || killer == victim) return;
    ClientConnection *k = acc_client_by_id(killer->uid);
    ClientConnection *v = victim->is_bot ? NULL : acc_client_by_id(victim->uid);
    const int k_account = k && k->acct.account_id > 0 && k->acct.join_state == SERVER_JOIN_READY && !k->acct.hack;
    const char *v_clan = v && v->acct.account_id > 0 ? v->acct.clan : "";
    if (!k || !turf_kill_counts(k->acct.clan, killer->is_bot, k_account, v_clan)) return;
    TurfRecord *kr = acc_turf_record(k);
    if (kr) kr->kills++;
    if (v && v->acct.account_id > 0 && v->acct.clan[0]) { // deaths of clan members killed by another clan
        TurfRecord *vr = acc_turf_record(v);
        if (vr) vr->deaths++;
    }
}

// recordGameEndKills: [{clan_name, player_id, map_id, kills, deaths}] for the day (the brain's
// clock decides the day: a round crossing midnight counts for the day it ends on)
static void acc_turf_flush(void) {
    if (!g_turf.eligible || !g_turf.count || !brain_linked()) {
        g_turf.count = 0;
        return;
    }
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "turf-kills");
    cJSON_AddNumberToObject(frame, "rid", brain_next_rid()); // reliable: acknowledged by "turf-kills-reply"
    cJSON_AddStringToObject(frame, "matchId", g_acc.match_id);
    cJSON_AddNumberToObject(frame, "mapId", g_turf.map_index);
    cJSON_AddNumberToObject(frame, "mode", game_mode_id(&g_server->game));
    cJSON *records = cJSON_AddArrayToObject(frame, "records");
    for (int i = 0; i < g_turf.count; i++) {
        const TurfRecord *r = &g_turf.records[i];
        if (!r->kills && !r->deaths) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "clan_name", r->clan);
        cJSON_AddNumberToObject(o, "player_id", r->account_id);
        cJSON_AddNumberToObject(o, "map_id", g_turf.map_index);
        cJSON_AddNumberToObject(o, "kills", r->kills);
        cJSON_AddNumberToObject(o, "deaths", r->deaths);
        cJSON_AddItemToArray(records, o);
    }
    server_log("[turf] round on map %d: %d clan player record(s)", g_turf.map_index, cJSON_GetArraySize(records));
    if (cJSON_GetArraySize(records)) brain_post(frame, 1);
    else cJSON_Delete(frame);
    g_turf.count = 0;
}

static void acc_guest_round_credits(void);

// The comp webhook's match_end (comp_webhook.h), the first tick after a comp match's END packets: the map, the
// teams' round wins and every team player's stats, then server_webhook_post (server_bin: a worker thread with
// timeouts, so the tick never waits). v10's server posts from onGameEnd (deob-10.0.3.js:221913-221914), which
// endGame calls once per match (a round with rounds left returns before it, :221606-221646): KN's END is that.
static void acc_post_webhook(void) {
    g_acc.webhook_posted = 1;
    const Game *game = &g_server->game;
    CompWebhookPlayer players[64];
    size_t count = 0;
    const int headshot = progression_medal_index("Headshot");
    for (size_t i = 0; i < game->player_count && count < sizeof(players) / sizeof(players[0]); i++) {
        const Player *p = game->players[i];
        if (!p || p->is_bot || p->team < 1 || p->team > 2) continue; // players.list: no AI, no spectators
        const ClientConnection *client = acc_client_by_id(p->uid);
        CompWebhookPlayer *w = &players[count++];
        memset(w, 0, sizeof(*w));
        w->team = p->team;
        w->name = p->name;
        w->player_id = client ? client->acct.account_id : 0;
        w->score = p->score;
        w->kills = (int) p->kills;
        w->deaths = (int) p->deaths;
        w->assists = (int) p->assists;
        w->damage_done = (int) p->damage_dealt;
        w->objective_score = p->mode.objective_score;
        w->headshots = headshot >= 0 && headshot < PLAYER_MEDAL_SLOTS ? p->medal_counts[headshot] : 0;
        w->shots = p->match_shots;
        w->hits = p->match_hits;
        w->kr = p->reward;
    }
    const CompWebhookMatch match = {
        .map = game->map ? game->map->name : NULL,
        .mode = game_mode_id(game),
        .team_names = {game->config.team_names[1], game->config.team_names[2]},
        .round_wins = {game->mode ? game->mode->team_round_wins[1] : 0, game->mode ? game->mode->team_round_wins[2] : 0},
        .players = players,
        .player_count = count,
    };
    cJSON *body = comp_webhook_payload(&match);
    char *text = body ? cJSON_PrintUnformatted(body) : NULL;
    cJSON_Delete(body);
    if (text) server_webhook_post(g_acc.webhook, text);
}

// Round end (first tick after the END packets): every account that played this round.
static void acc_commit_round(void) {
    ClientConnection *list[64];
    int count = 0;
    for (size_t i = 0; i < g_server->client_count && count < 64; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (acc_should_commit(client) && client->player) list[count++] = client;
    }
    g_kill_item_count = 0;
    for (int i = 0; i < count; i++) acc_kill_pools_draw(list[i]); // endGame's itemRewards (the END is out)
    acc_commit(list, count, 1, g_acc.match_id);
    g_kill_item_count = 0;
    acc_guest_round_credits();
    g_acc.round_committed = 1;
    acc_turf_flush();
}

// ------------------------------------------------------------------ guests' unclaimed rewards

// v10's guest profile (the end card's Unclaimed Rewards; kn_brain services/brain/guest.c). A guest
// banks the END's reward and, in a counted match, its score under the guest id its menu sent
// (NET_EXT_KN_GUEST_ID), through kn_brain's "guest_credit" op: the same rules an account's stats
// commit follows (acc_player_stats: KR is the END's reward, XP the score in a counted match). The
// brain's answer sends NET_EXT_KN_GUEST_EARNED ("ger") to the connection, which asks the brain for
// its balance again. A live sign-in claims the id: "guest_claim" zeroes the balance, as v10's login
// does (v10.js:209787).
#define ACC_GUEST_PENDING 128

typedef struct {
    uint32_t rid;      // the "acct" frame's rid, 0 = free
    int connection_id; // ClientConnection.id of the guest
    char guest_id[33];
} GuestCreditPending;

static KN_SERVER_TLS GuestCreditPending g_guest_pending[ACC_GUEST_PENDING];

static int acc_guest_id_valid(const char *id) {
    if (!id || strlen(id) != 32) return 0;
    for (int i = 0; i < 32; i++) {
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return 0;
    }
    return 1;
}

// NET_EXT_KN_GUEST_ID (C -> S): kept on a guest connection only; an account never has a guest id.
void accounts_handle_guest_id(ClientConnection *client, const uint8_t *body, const uint16_t length) {
    NetGuestIdPacket packet;
    if (!client || !body || length < sizeof(packet)) return;
    memcpy(&packet, body, sizeof(packet));
    if (memchr(packet.id, 0, sizeof(packet.id)) == NULL || client->acct.account_id > 0 || !acc_guest_id_valid(packet.id)) return;
    snprintf(client->acct.guest_id, sizeof(client->acct.guest_id), "%s", packet.id);
}

// NET_EXT_KN_GUEST_EARNED to the guest's connection, when it is still the same guest there.
static void acc_guest_send_earned(const int connection_id, const char *guest_id) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (client->id != connection_id || client->acct.account_id > 0 || strcmp(client->acct.guest_id, guest_id) != 0) continue;
        uint8_t buf[NET_EXT_HEADER_SIZE];
        const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_GUEST_EARNED, NULL, 0);
        if (n) net_send_packet(client->fd, NET_PACKET_EXT, buf, n);
        return;
    }
}

// One reliable "guest_credit" frame for a guest connection (kn_brain's round credit, idempotent per
// match: a resent frame credits once).
static void acc_guest_post_credit(const ClientConnection *client, const int kr, const int xp) {
    if (!g_acc.brain) return;
    const uint32_t rid = brain_next_rid();
    if (!rid) return;
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "guest_credit");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddStringToObject(args, "guest", client->acct.guest_id);
    cJSON_AddStringToObject(args, "match", g_acc.match_id);
    cJSON_AddNumberToObject(args, "kr", kr);
    cJSON_AddNumberToObject(args, "xp", xp);
    if (brain_post(frame, 1) != 0) return; // brain_post consumed the frame
    for (int i = 0; i < ACC_GUEST_PENDING; i++) {
        if (g_guest_pending[i].rid) continue;
        g_guest_pending[i].rid = rid;
        g_guest_pending[i].connection_id = client->id;
        snprintf(g_guest_pending[i].guest_id, sizeof(g_guest_pending[i].guest_id), "%s", client->acct.guest_id);
        return;
    }
}

// The round's guest credits (acc_commit_round, after the accounts' commit): every guest that played
// the round and earned KR (the END's reward column: 0 where accounts earn none, see acc_reward) or
// XP (the score, only in a counted match: acc_player_stats' "xp"). Nothing for a round with neither.
static void acc_guest_round_credits(void) {
    const GameModeConfig *mode = mode_config(game_mode_id(&g_server->game));
    const int counts = !g_acc.custom && !(mode && mode->no_reward);
    for (size_t i = 0; i < g_server->client_count; i++) {
        const ClientConnection *client = &g_server->clients[i];
        if (!client->player || client->acct.account_id > 0 || !client->acct.guest_id[0] || client->acct.match_since <= 0.0f) continue;
        const int kr = client->player->reward > 0 ? client->player->reward : 0;
        const int xp = counts && client->player->score > 0 ? client->player->score : 0;
        if (kr || xp) acc_guest_post_credit(client, kr, xp);
    }
}

// The guest_credit reply (acct-r): a credit the brain took tells its connection to ask again ("ger").
static int acc_handle_guest_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_GUEST_PENDING; i++) {
        if (!g_guest_pending[i].rid || g_guest_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        const GuestCreditPending done = g_guest_pending[i];
        g_guest_pending[i].rid = 0;
        const cJSON *err = cJSON_GetObjectItem(frame, "err");
        if (cJSON_IsString(err) && err->valuestring[0]) {
            server_log_error("[guest] credit refused: %s", err->valuestring);
            return 1;
        }
        acc_guest_send_earned(done.connection_id, done.guest_id);
        return 1;
    }
    return 0;
}

// A live sign-in (acc_live_apply): the connection's guest id is claimed, its balance zeroed. The id
// stays on the connection: a sign-out makes it a guest again with the same balance.
static void acc_guest_claim(const ClientConnection *client) {
    if (!g_acc.brain || !client->acct.guest_id[0]) return;
    const uint32_t rid = brain_next_rid();
    if (!rid) return;
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "guest_claim");
    cJSON *args = cJSON_AddObjectToObject(frame, "args");
    cJSON_AddStringToObject(args, "guest", client->acct.guest_id);
    brain_post(frame, 1); // consumed; its reply needs no answer (no rid is kept for it)
}

// A leaving player, or players still in a round that is abandoned (map change): partial.
static void acc_commit_partial(ClientConnection *client) {
    if (!acc_should_commit(client)) return;
    char id[64];
    snprintf(id, sizeof(id), "%s#c%d", g_acc.match_id, client->id);
    acc_commit(&client, 1, 0, id);
}

void accounts_on_end_packet(const int uid, const NetEndPacket *end) {
    ClientConnection *client = acc_client_by_id(uid);
    if (client) client->acct.round_result = end->result;
    g_acc.round_end_seen = 1;
}

void accounts_round_ending(void) {
    // a round abandoned before its END (CLI / chat map change): what was played so far
    if (!g_acc.round_committed) {
        for (size_t i = 0; i < g_server->client_count; i++) acc_commit_partial(&g_server->clients[i]);
    }
}

void accounts_round_changed(void) {
    Game *game = &g_server->game;
    // v10 updateEventFlags: the class XP flag of this round, fixed at its start (double_xp.h)
    g_acc.class_double = dxp_schedule((int64_t) time(NULL) * 1000).double_class_xp;
    // v10 updateEventIndex (deob-10.0.3.js:219733-219751, at game.init): 0, and in a public round (no host, not
    // custom / official / comp) the first event of config.events running now, then forceEvent (gameserver.force_event).
    // KrunkNative's events are the brain's gameEvents (server/src/live_events_server.c). INIT carries it (net.c
    // NET_EXT_INIT_EVENT); its limitedTimeMode puts the event's mode first in this round's vote list (game_config.c).
    game->event_index = server_events_round_index(game, g_acc.custom || game_config_is_custom(game));
    game->event_ltm = (unsigned char) live_events_limited_time_mode(server_events(), game->event_index);
    server_events_round(game, g_acc.custom || game_config_is_custom(game)); // EVENT objects: inert in a custom game, the egg keys
    const int mode_id = game_mode_id(game);
    game_network_apply(game, g_server->config.tick_rate); // WP-E: the round's networkData (applyNetworking, mode.sendR)

    // per-mode lobby size and round length (config, CLI --round-seconds)
    // a hosted lobby's paid "40 Player Server" upgrade: maxPlayers = config.maxPS ? 40 : config.maxPlayers (deob-10.0.3.js:261891)
    g_server->config.max_players = (unsigned short) (g_acc.custom && game->config.max_ps ? 40
                                                     : g_acc.custom && game->config.max_players > 0 ? game->config.max_players
                                                                                                : gs_lobby_size(&g_gs_config, mode_id));
    // game_init already started the clock with the previous round_length: correct it
    const float seconds = g_acc.custom ? 0.0f : gs_round_seconds(&g_gs_config, mode_id);
    const float used = game->round_length;
    game->round_length = seconds;
    if (game->round_timer > 0.0f && seconds > 0.0f) {
        game->round_timer = seconds;
    } else if (game->round_timer > 0.0f && used > 0.0f && game->mode) { // back to the mode's own game time
        const float mode_time = game->mode->config.game_time;
        const float minutes = (float) game->config.game_time;
        game->round_timer = mode_time == MODE_GAME_TIME_CONFIG ? (minutes > 0.0f ? minutes * 60.0f : 240.0f) : mode_time;
    }

    if (g_acc.round_counter) g_acc.billboard_cycle++; // pickBillboard at every map cycle
    acc_new_match_id();
    acc_turf_round_start();
    brain_events_round_start(g_turf.eligible ? g_turf.map_index : -1); // the map's Turf Wars clan, spinners, studio game
    g_acc.round_end_seen = 0;
    g_acc.round_committed = 0;
    g_acc.webhook_posted = 0;
    for (size_t i = 0; i < g_server->client_count; i++) {
        ServerAccount *a = &g_server->clients[i].acct;
        a->match_since = 0.0f;
        a->round_result = -1;
        a->committed = 0;
        acc_progress_clear(a); // WP-E part 2c: a new round's tallies
        if (a->account_id > 0) acc_challenges_fetch(&g_server->clients[i]); // the committed round's progress (PV / PT)
    }
    acc_queue_push();

    if (g_acc.draining && g_acc.round_counter > 1 && !g_acc.drain_down_sent && brain_linked()) {
        cJSON *down = cJSON_CreateObject();
        cJSON_AddStringToObject(down, "type", "lobby-down");
        cJSON_AddStringToObject(down, "lobbyId", g_acc.lobby_id);
        brain_post(down, 0);
        g_acc.drain_down_sent = 1;
        server_log("[brain] drained: round finished, lobby-down sent");
    }
}

// ------------------------------------------------------------------ ranked (brain queue)
// doc/backend.md 6.5. A v7.1.4 ranked match is a comp lobby (game.isComp, config.hostTypes[1]
// "Comp Server Setup": Hardpoint, the comp maps, rankedClasses, fixMov / jumpMlt / slidSpd)
// for the queue's roster. v7's server strings: "Joined Ranked Match. Abandoning a match will
// result in a temporary ban" (ranked.join), "Game in Progress" (ranked.progress) for anyone
// else, "Spectating Disabled in Ranked", "Can't switch while in-game" (the roster's teams are
// the comp lobby's `t`). v7's server code is not in the reconstruction, so the lobby rules are
// v3.1.1's isFromQueue ones (src/data/game.js): minPlayers holds the start until everyone is in
// (needAllTimer, here the brain's startGraceS), a player leaving before the end screen ends the
// match (leaveGame -> endGame(3)) and is an abandoner (checkLeave: rankedDeduction and the
// rankedCooldown queue ban, applied by the brain); one round (comp endTimer "inf").


static RankedSlot *acc_ranked_slot(const int account_id) {
    for (int i = 0; i < g_rk.count; i++) {
        if (account_id > 0 && g_rk.slots[i].account_id == account_id) return &g_rk.slots[i];
    }
    return NULL;
}

static void acc_ranked_setup(const cJSON *config) {
    memset(&g_rk, 0, sizeof(g_rk));
    g_rk.active = 1;
    g_rk.created_at = g_server->now;
    snprintf(g_rk.match_id, sizeof(g_rk.match_id), "%s", acc_str(cJSON_GetObjectItem(config, "matchId"), ""));
    snprintf(g_rk.queue, sizeof(g_rk.queue), "%s", acc_str(cJSON_GetObjectItem(config, "queue"), ""));
    const cJSON *size = cJSON_GetObjectItem(config, "teamSize");
    g_rk.team_size = cJSON_IsNumber(size) && size->valueint > 0 ? size->valueint : 1;
    const cJSON *grace = cJSON_GetObjectItem(config, "startGraceS");
    // v10 rankedTimeForFirstConnect 60 s (needAllTimer when ranked)
    // (the ruleset's ranked.need_all_ms when it sets one: deob-10.0.3.js:219964 needAllTimer 60000)
    const int need_all_ms = game_ruleset(&g_server->game)->ranked.need_all_ms;
    g_rk.grace = cJSON_IsNumber(grace) && grace->valuedouble > 0.0 ? (float) grace->valuedouble
                                                                     : (need_all_ms > 0 ? need_all_ms : RANKED_TIME_FIRST_CONNECT_MS) / 1000.0f;
    const cJSON *team;
    int t = 0;
    cJSON_ArrayForEach(team, cJSON_GetObjectItem(config, "teams")) {
        const cJSON *member;
        cJSON_ArrayForEach(member, team) {
            if (g_rk.count >= ACC_RANKED_MAX) break;
            RankedSlot *slot = &g_rk.slots[g_rk.count];
            const cJSON *id = cJSON_GetObjectItem(member, "accountId");
            if (!cJSON_IsNumber(id) || id->valueint <= 0) continue;
            memset(slot, 0, sizeof(*slot));
            slot->account_id = id->valueint;
            slot->team = t;
            slot->class_index = -1;
            snprintf(slot->name, sizeof(slot->name), "%s", acc_str(cJSON_GetObjectItem(member, "name"), ""));
            g_rk.count++;
        }
        if (++t >= 2) break;
    }
    server_log("[ranked] match %s (%s): %d player(s), grace %.0f s", g_rk.match_id, g_rk.queue, g_rk.count, (double) g_rk.grace);
}

// players.setTeam for queued lobbies: the account's queue team + 1, else the mode picks.
// isPremiumCustomHost: this connection's account hosts the current custom lobby (brain "host").
// v3.1.1 also needs premiumT > 0, but every account has premium while accounts.free_premium
// is on, so the host account alone decides.
const char *accounts_published_map(void) {
    return g_acc.custom && g_acc.published_map[0] ? g_acc.published_map : NULL;
}

const char *accounts_published_creator(void) {
    return accounts_published_map() ? g_acc.published_creator : "";
}

int accounts_default_setts(void) {
    return g_acc.custom && g_acc.default_setts;
}

int accounts_kr_rewards(void) {
    return accounts_published_map() && g_acc.kr_rewards;
}

int accounts_is_custom_host(const ClientConnection *client) {
    if (!g_acc.custom) return 0;
    if (client->acct.account_id > 0) return g_acc.host_account_id && client->acct.account_id == g_acc.host_account_id;
    return g_acc.host_guest[0] && client->acct.guest_id[0] && strcmp(client->acct.guest_id, g_acc.host_guest) == 0;
}

// ------------------------------------------------------------------ clan war (v10 mode.clanWar)
// v10 players.setTeam: `if (mode.clanWar) team = account.clan || 1`. No v10 mode sets the flag, so
// KrunkNative offers it as host options of team modes (knClanWar, knClanA / knClanB): the two
// clans are the teams, members are sorted onto their clan's team and everyone else (no clan,
// another clan, guests) may only spectate. Untagged sides are claimed by the first clans to
// join. A clan war is a player-hosted game: it counts for Turf Wars only when its request sets
// mimicPubs (v10 isPubType: no host, or mimicPubs). Its own config never sets it.

static int acc_clan_war_active(void) {
    const Game *game = &g_server->game;
    return g_acc.custom && game->config.clan_war && game->mode && game->mode->config.teams && !game->mode->config.multi_team &&
           !g_rk.active;
}

// the team (1 / 2) of a clan in this war, 0 = not one of its two clans
static int acc_clan_war_team(const char *clan, const int claim) {
    if (!clan || !clan[0]) return 0;
    const GameConfig *cfg = &g_server->game.config;
    for (int t = 0; t < 2; t++) {
        const char *tag = cfg->clan_war_tags[t][0] ? cfg->clan_war_tags[t] : g_clan_war_claimed[t];
        if (tag[0] && !strcasecmp(tag, clan)) return t + 1;
    }
    for (int t = 0; claim && t < 2; t++) {
        if (!cfg->clan_war_tags[t][0] && !g_clan_war_claimed[t][0]) {
            snprintf(g_clan_war_claimed[t], sizeof(g_clan_war_claimed[t]), "%s", clan);
            server_log("[clanwar] clan [%s] takes team %d", clan, t + 1);
            return t + 1;
        }
    }
    return 0;
}

// 1 when `client` may play (not only spectate) in the current game
int accounts_clan_war_allowed(const ClientConnection *client) {
    if (!acc_clan_war_active()) return 1;
    const int account = client->acct.account_id > 0 && client->acct.join_state == SERVER_JOIN_READY;
    return account && acc_clan_war_team(client->acct.clan, 1) > 0;
}

const char *accounts_clan_war_label(void) {
    static KN_SERVER_TLS char label[64];
    if (!acc_clan_war_active()) return NULL;
    const GameConfig *cfg = &g_server->game.config;
    const char *a = cfg->clan_war_tags[0][0] ? cfg->clan_war_tags[0] : g_clan_war_claimed[0][0] ? g_clan_war_claimed[0] : "?";
    const char *b = cfg->clan_war_tags[1][0] ? cfg->clan_war_tags[1] : g_clan_war_claimed[1][0] ? g_clan_war_claimed[1] : "?";
    snprintf(label, sizeof(label), "Clan War: [%s] vs [%s]", a, b);
    return label;
}

int accounts_assigned_team(const ClientConnection *client) {
    const RankedSlot *slot = g_rk.active ? acc_ranked_slot(client->acct.account_id) : NULL;
    if (slot) return slot->team + 1;
    if (acc_clan_war_active() && client->acct.account_id > 0) return acc_clan_war_team(client->acct.clan, 1);
    return 0;
}

int accounts_ranked_active(void) {
    return g_rk.active;
}

int accounts_ranked_lobby_id(const ClientConnection *client) {
    if (!g_rk.active || !client) return 0;
    const RankedSlot *slot = acc_ranked_slot(client->acct.account_id);
    return slot ? (int) (slot - g_rk.slots) + 1 : 0;
}

// Only the roster plays a ranked lobby. A roster player may come back to its own slot at any time
// the lobby is open (v10 allowsReconnection, deob-10.0.3.js:222632-222634: a ranked game in WARMUP..POST_MATCH
// keeps the lobby player's team and class, :216026-216033); anyone else is refused.
static const char *acc_ranked_refusal(const ClientConnection *client) {
    if (!g_rk.active) return NULL;
    const RankedSlot *slot = acc_ranked_slot(client->acct.account_id);
    if (!slot) return "Game in Progress"; // ranked.progress
    return NULL;
}

// v10.0.7 "Fixed NO GAMES AVAILABLE sometimes showing when joining a ranked match as it starts" (a krunker.io server fix,
// no game.js hunk: v10 joins the assignment with the account's token, joinAssignment). KN's ranked assignment carries a
// seek ticket minted when the match was hosted (services/brain/ranked.c on_ranked_hosted), which expires
// brain.join_ttl_s (30 s) later. A roster player who joined after that (a late MATCHED poll, the Match-found popup, a
// reload through /mm/ranked/connection) was refused "Join key expired", and the client's fresh seek for a roster-only
// lobby ended on the No Games screen. An expired ticket (signature still checked) for this lobby whose account holds a
// slot of the live match is admitted: the roster, not the ticket's age, decides who plays.
static int acc_ranked_ticket_ok(const cJSON *claims) {
    if (!g_rk.active || g_rk.ended || !claims) return 0;
    const char *nid = cJSON_GetStringValue(cJSON_GetObjectItem(claims, "nid"));
    const char *lid = cJSON_GetStringValue(cJSON_GetObjectItem(claims, "lid"));
    const cJSON *acc = cJSON_GetObjectItem(claims, "acc");
    if (!nid || strcmp(nid, g_gs_config.node_id) || !lid || strcmp(lid, g_acc.lobby_id) || !cJSON_IsNumber(acc)) return 0;
    return acc->valueint > 0 && acc_ranked_slot(acc->valueint) != NULL;
}

static void acc_ranked_snapshot(RankedSlot *slot, const ClientConnection *client) {
    if (!client || !client->player) return;
    slot->kills = (int) client->player->kills;
    slot->deaths = (int) client->player->deaths;
    slot->score = client->player->score;
    slot->assists = (int) client->player->assists;
    slot->damage = (int) client->player->damage_dealt;
    slot->objective = client->player->mode.objective_score;
    slot->reward = client->player->reward;
    slot->shots = client->player->match_shots;
    slot->hits = client->player->match_hits;
    if (slot->joined) slot->time_played = g_server->now - slot->joined_at;
}

static ClientConnection *acc_client_by_account(const int account_id) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (account_id > 0 && client->acct.account_id == account_id && client->acct.join_state == SERVER_JOIN_READY) return client;
    }
    return NULL;
}

// A roster player who leaves mid-match does not end it (v10 checkLeave only logs the leave, deob-10.0.3.js:217383-217386):
// the slot is marked left, the team plays short, and the leave counts as an abandon at the result.
// The comp class is kept for a rejoin (acc_set_ready): accounts_on_disconnect runs before comp_lobby_leave.
static void acc_ranked_on_leave(const ClientConnection *client) {
    RankedSlot *slot = g_rk.active ? acc_ranked_slot(client->acct.account_id) : NULL;
    if (!slot || g_rk.ended || slot->left || client->acct.join_state != SERVER_JOIN_READY) return;
    acc_ranked_snapshot(slot, client);
    const CompLobbyEntry *entry = comp_lobby_get(&g_server->game, client->id);
    slot->class_index = entry ? entry->class_index : -1;
    slot->left = 1;
    server_log("[ranked] %s (account %d) left the match: the team plays short, abandoned at the result", client->name, slot->account_id);
}

// NET_EXT_JOINED_RANK ("joinedRank", v10 JOINED_RANK): the client is in the ranked match's game (its INIT is
// applied). acc_set_ready records a roster player's join too, with the same chat line; whichever comes first
// records it, so the order does not matter. Other accounts, games and joined players: nothing.
void accounts_handle_joined_rank(ClientConnection *client) {
    RankedSlot *slot = g_rk.active && client ? acc_ranked_slot(client->acct.account_id) : NULL;
    if (!slot || slot->left || slot->joined) return;
    acc_chat_to(client, "Joined Ranked Match. Abandoning a match will result in a temporary ban"); // ranked.join
    slot->joined_at = g_server->now;
    slot->joined = 1;
    server_log("[ranked] %s joined the match (joinedRank)", client->name);
}

// The winning team index (0/1), -1 draw: abandoners lose to a team that stayed, else the
// round's END (didWin of a roster player).
static int acc_ranked_winner(void) {
    int abandoned[2] = {0, 0}, present[2] = {0, 0};
    for (int i = 0; i < g_rk.count; i++) {
        const RankedSlot *slot = &g_rk.slots[i];
        if (slot->left || !slot->joined) abandoned[slot->team]++;
        else present[slot->team]++;
    }
    if (abandoned[0] && !abandoned[1] && present[1]) return 1;
    if (abandoned[1] && !abandoned[0] && present[0]) return 0;
    for (int i = 0; i < g_rk.count; i++) {
        const ClientConnection *client = acc_client_by_account(g_rk.slots[i].account_id);
        if (client && client->acct.round_result == 1) return g_rk.slots[i].team;
    }
    return -1;
}

static void acc_ranked_send_result(void) {
    g_rk.ended = 1;
    g_rk.ended_at = g_server->now;
    const int winner = acc_ranked_winner();

    cJSON *frame = cJSON_CreateObject();
    g_rk.result_rid = brain_next_rid();
    cJSON_AddStringToObject(frame, "type", "ranked-result");
    cJSON_AddNumberToObject(frame, "rid", g_rk.result_rid);
    cJSON_AddStringToObject(frame, "matchId", g_rk.match_id);
    cJSON_AddStringToObject(frame, "lobbyId", g_acc.lobby_id);
    cJSON_AddNumberToObject(frame, "winner", winner);
    // the teams' final scores (Alpha = game team 1 = queue team 0): v10's score_alpha / score_bravo
    cJSON *team_scores = cJSON_AddArrayToObject(frame, "teamScores");
    cJSON_AddItemToArray(team_scores, cJSON_CreateNumber(mode_team_score(&g_server->game, 1)));
    cJSON_AddItemToArray(team_scores, cJSON_CreateNumber(mode_team_score(&g_server->game, 2)));
    cJSON *players = cJSON_AddArrayToObject(frame, "players");
    cJSON *abandoned = cJSON_AddArrayToObject(frame, "abandoned");
    for (int i = 0; i < g_rk.count; i++) {
        RankedSlot *slot = &g_rk.slots[i];
        acc_ranked_snapshot(slot, acc_client_by_account(slot->account_id));
        cJSON *p = cJSON_CreateObject();
        cJSON_AddNumberToObject(p, "accountId", slot->account_id);
        cJSON_AddNumberToObject(p, "team", slot->team);
        cJSON_AddNumberToObject(p, "score", slot->score);
        cJSON_AddNumberToObject(p, "kills", slot->kills);
        cJSON_AddNumberToObject(p, "deaths", slot->deaths);
        cJSON_AddNumberToObject(p, "assists", slot->assists);
        cJSON_AddNumberToObject(p, "damage", slot->damage);
        cJSON_AddNumberToObject(p, "objective", slot->objective);
        cJSON_AddNumberToObject(p, "reward", slot->reward);
        cJSON_AddNumberToObject(p, "shots", slot->shots);
        cJSON_AddNumberToObject(p, "hits", slot->hits);
        cJSON_AddNumberToObject(p, "timeMs", (double) (slot->time_played > 0.0f ? slot->time_played * 1000.0f : 0.0f));
        cJSON_AddItemToArray(players, p);
        if (slot->left || !slot->joined) cJSON_AddItemToArray(abandoned, cJSON_CreateNumber(slot->account_id));
    }
    server_log("[ranked] match %s over: winner team %d, %d abandoned", g_rk.match_id, winner, cJSON_GetArraySize(abandoned));
    brain_post(frame, 1); // reliable: the brain closes the match once
}

// NET_EXT_LATEST_RANKED_MMR_CHANGE (v10 lrmr) to a roster player with an EXT peer (client hud_endscreen_v10.c)
static void acc_send_latest_mmr(ClientConnection *client, const NetLatestRankedMmrPacket *packet) {
    if (client->peer_minor < NET_PROTOCOL_MINOR_EXT) return;
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(*packet)];
    const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_LATEST_RANKED_MMR_CHANGE, packet, sizeof(*packet));
    if (n) net_send_packet(client->fd, NET_PACKET_EXT, buf, n);
}

static void acc_handle_ranked_reply(const cJSON *frame) {
    const cJSON *rating;
    cJSON_ArrayForEach(rating, cJSON_GetObjectItem(frame, "ratings")) {
        const cJSON *id = cJSON_GetObjectItem(rating, "accountId");
        const cJSON *old_value = cJSON_GetObjectItem(rating, "old");
        const cJSON *new_value = cJSON_GetObjectItem(rating, "new");
        const cJSON *delta = cJSON_GetObjectItem(rating, "delta");
        if (!cJSON_IsNumber(id) || !cJSON_IsNumber(new_value)) continue;
        // v10 lrmr (LATEST_RANKED_MMR_CHANGE: mmrChange, latestRank) as the end screen's "Rating +N"
        const cJSON *rank = cJSON_GetObjectItem(rating, "rank"), *rp = cJSON_GetObjectItem(rating, "rp");
        const cJSON *matches = cJSON_GetObjectItem(rating, "matches");
        const int placed = cJSON_IsNumber(matches) && matches->valueint >= RANKED_PLACEMENT_MATCHES;
        char text[NET_CHAT_TEXT_SIZE];
        if (placed)
            snprintf(text, sizeof(text), "Ranked: %+.0f Rating (%.0f -> %.0f, %s)%s, +%d RP",
                     cJSON_IsNumber(delta) ? delta->valuedouble : 0.0, cJSON_IsNumber(old_value) ? old_value->valuedouble : 0.0,
                     new_value->valuedouble, ranked_rank_name(cJSON_IsNumber(rank) ? rank->valueint : 0),
                     acc_truthy(cJSON_GetObjectItem(rating, "abandoned")) ? " (abandoned)" : "", cJSON_IsNumber(rp) ? rp->valueint : 0);
        else
            snprintf(text, sizeof(text), "Ranked: %d games remaining until ranked%s, +%d RP",
                     RANKED_PLACEMENT_MATCHES - (cJSON_IsNumber(matches) ? matches->valueint : 0),
                     acc_truthy(cJSON_GetObjectItem(rating, "abandoned")) ? " (abandoned)" : "", cJSON_IsNumber(rp) ? rp->valueint : 0);
        server_log("[ranked] account %d %s", id->valueint, text);
        ClientConnection *client = acc_client_by_account(id->valueint);
        if (!client) continue;
        acc_chat_to(client, text);
        // the end screen's "Rating +N" (v10 lrmr): the change, the rank the player is left at (0 while placing), the RP
        const double change = cJSON_IsNumber(delta) ? delta->valuedouble
                                                     : new_value->valuedouble - (cJSON_IsNumber(old_value) ? old_value->valuedouble : new_value->valuedouble);
        const NetLatestRankedMmrPacket packet = {
            .mmr_change = (int32_t) lround(change),
            .latest_rank = placed && cJSON_IsNumber(rank) ? rank->valueint : 0,
            .rp_change = cJSON_IsNumber(rp) ? rp->valueint : 0,
        };
        acc_send_latest_mmr(client, &packet);
        // the new tier is the account's rankedRank from now on (its ADD_PLAYERS [46]): everyone's board and end table
        if (client->acct.ranked_rank != packet.latest_rank) {
            client->acct.ranked_rank = packet.latest_rank;
            acc_broadcast_info(client);
        }
    }
    if (!cJSON_IsTrue(cJSON_GetObjectItem(frame, "ok"))) {
        server_log_error("[ranked] result rejected: %s", acc_str(cJSON_GetObjectItem(frame, "err"), "?"));
    }
}

static void acc_revert_custom(const char *why);

// The roster player is in the match once it has spawned (v10 players.list / activeCount, deob-10.0.3.js:219964-222101):
// a connected player that has not pressed play is not in yet. The start waits for the whole roster to be in.
static int acc_ranked_in_match(const RankedSlot *slot) {
    if (!slot->joined || slot->left) return 0;
    const ClientConnection *client = acc_client_by_account(slot->account_id);
    return client && client->player && client->player->active;
}

// v10 needAllTimer for ranked (deob-10.0.3.js:219964 60 s, :222054-222101): the roster must be in before the
// first-connect time runs out. When it is not, every connection gets the ERROR (a player with no class: "You
// failed to select a class", the others "...did not join"), the connections close, and the match ends with
// no rating (endGame(3)): the brain aborts it, the players are not unqueued by a hold. KrunkNative has no
// partial start (it used to start with the players in): doc/v10/ranked-impl.md. by_class: the per-player
// class texts (v10's first-connect rule); 0 is v10's late timeout, the "did not join" text to everyone.
static void acc_ranked_cancel(const int by_class) {
    int joined = 0;
    for (int i = 0; i < g_rk.count; i++) joined += g_rk.slots[i].joined && !g_rk.slots[i].left;
    server_log("[ranked] match %s cancelled: %d of %d player(s) joined in time", g_rk.match_id, joined, g_rk.count);
    // the ERROR's message holds 96 bytes (NetErrorPacket, the wire size stays): the full text also goes to chat
    static const char *const k_joined_text = "Ranked Game: The required number of players did not join the match. The game has been cancelled.";
    static const char *const k_class_text = "Ranked Game: You failed to select a class. The game has been cancelled.";
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        const CompLobbyEntry *entry = comp_lobby_get(&g_server->game, client->id);
        const char *text = !by_class || (entry && entry->class_index >= 0) ? k_joined_text : k_class_text;
        accounts_notice(client, text);
        net_kick_client(client->id, text, "004007");
    }
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "ranked-cancel");
    cJSON_AddStringToObject(frame, "matchId", g_rk.match_id);
    brain_post(frame, 1); // reliable: the brain aborts the match once, with no rating
    g_rk.ended = 1;        // no result: acc_revert_custom must not send one
    g_rk.ended_at = g_server->now;
    acc_revert_custom("ranked match cancelled");
}

static void acc_tick_ranked(void) {
    if (!g_rk.active) return;
    Game *game = &g_server->game;

    if (!g_rk.started && !g_rk.ended) {
        int in_match = 0, classed = 0;
        for (int i = 0; i < g_rk.count; i++) {
            const RankedSlot *slot = &g_rk.slots[i];
            if (acc_ranked_in_match(slot)) in_match++;
            // v10 lobbyPlayers with a class (c): a connected roster player that picked one
            const ClientConnection *client = acc_client_by_account(slot->account_id);
            const CompLobbyEntry *entry = client ? comp_lobby_get(game, client->id) : NULL;
            if (entry && entry->class_index >= 0) classed++;
        }
        if (in_match == g_rk.count) {
            g_rk.started = 1;
            server_log("[ranked] all %d player(s) in: starting", in_match);
        } else if (g_rk.late_until > 0.0f) { // the window after the forced entries (v10 needAllTimer 3000)
            if (g_server->now >= g_rk.late_until) {
                acc_ranked_cancel(0);
                return;
            }
        } else if (g_server->now - g_rk.created_at >= g_rk.grace) {
            if (classed >= g_rk.count) {
                // deob-10.0.3.js:222058-222086: enough players with a class, so every roster player not in yet is pushed in
                // (ENTER_GAME to the socket: the forced ENT) and gets 3 s; the match goes on if all are in then
                int pushed = 0;
                for (int i = 0; i < g_rk.count; i++) {
                    if (acc_ranked_in_match(&g_rk.slots[i])) continue;
                    ClientConnection *client = acc_client_by_account(g_rk.slots[i].account_id);
                    if (!client) continue;
                    net_resume_ent(client, 0);
                    pushed++;
                }
                g_rk.late_until = g_server->now + 3.0f;
                server_log("[ranked] first connect over with %d of %d in: %d pushed in, 3 s to join", in_match, g_rk.count, pushed);
            } else {
                acc_ranked_cancel(1); // a player with no class, or one that never came
                return;
            }
        }
    }

    if (!g_rk.ended && g_acc.round_end_seen) acc_ranked_send_result();

    // infEndTimer: no next round; the lobby returns to the public rotation instead (v10: at the
    // latest shutdownTimer 120000 after the end when ranked, deob-10.0.3.js:221814-221815, ruleset ranked.shutdown_ms)
    const int shutdown_ms = game_ruleset(game)->ranked.shutdown_ms;
    const int shutdown = shutdown_ms > 0 && g_server->now - g_rk.ended_at >= shutdown_ms / 1000.0f;
    if (g_rk.ended && (game->end_timer <= 1.0f || !acc_player_count() || shutdown)) {
        g_rk.active = 0;
        acc_revert_custom("ranked match over");
    }
}


// ------------------------------------------------------------------ info query / skins

static char g_community[64]; // the coordinator's welcome "community" (brainId fallback)

int accounts_player_count(void) { return acc_player_count(); }

const char *accounts_community_name(void) {
    if (g_gs_config.community[0]) return g_gs_config.community;
    return g_acc.brain ? g_community : "";
}

int accounts_info_tags(char tags[][24], const int max) {
    int n = 0;
    if (n < max && g_rk.active) snprintf(tags[n++], 24, "ranked");
    if (n < max && g_acc.custom) snprintf(tags[n++], 24, "custom");
    if (n < max && g_acc.draining) snprintf(tags[n++], 24, "draining");
    if (n < max && g_acc.brain) snprintf(tags[n++], 24, "community");
    return n;
}

// enforce_skins: -1 auto = on while linked to a coordinator (that is where inventories live)
static int acc_skins_enforced(void) {
    return g_gs_config.enforce_skins > 0 || (g_gs_config.enforce_skins < 0 && g_acc.brain);
}

#ifndef ACC_SKIN_MAX
#define ACC_SKIN_MAX ((int) (sizeof(((ServerAccount *) 0)->skins_owned) * 8))
#endif

// The first custom game skin id (game.customSkins, deob-10.0.7.js:17253 iiiîìîï = 10000000)
#define ACC_CUSTOM_SKIN_MIN 10000000

// getSkins(account, true) (deob-10.0.7.js:217752-217795) and canUseSkin (:24320): what the account may wear
int accounts_owns_skin(const ClientConnection *client, const int skin) {
    if (skin < 0 || !acc_skins_enforced()) return 1;
    if (store_item_free(skin)) return 1; // the free items are everyone's, guests' too
    if (!client->acct.account_id) return 0;
    // acc.isDev: every store skin and the game's customSkins (the account's DEV flag, a gameserver op's as everywhere)
    if (client->acct.flags & NET_PLAYER_INFO_DEV) return store_item_exists(skin) || skin >= ACC_CUSTOM_SKIN_MIN;
    // item.creators / item.streamers / item.kpd / a skin maker's season 6+ item (:217781-217789). Box Office has no
    // Deputy role (player_role 3), so the K.P.D officer is a moderator.
    const StoreOwner owner = {client->acct.username, client->acct.twitch, (client->acct.flags & NET_PLAYER_INFO_MOD) != 0,
                              client->acct.skin_maker};
    if (store_item_owner_match(skin, &owner)) return 1;
    if (!client->acct.skins_known || skin >= ACC_SKIN_MAX) return 0;
    return (client->acct.skins_owned[skin >> 3] >> (skin & 7)) & 1; // acc.skins
}

int accounts_can_use_skin(const Player *player, const int skin) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    return client && accounts_owns_skin(client, skin);
}

int accounts_account_info(const Player *player, AccountInfo *out) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    if (!client || !out) return 0;
    // has_account stays Player.has_account (what trigger_account read before this hook existed); level, KR and
    // the rest stay 0 as they did, so only the premium / verified gates change: players.spray's
    // (isSandbox || account.premiumT > 0) wheel pick and maxSpraysP / maxSpraysF (shared/src/social_v7.c).
    out->has_account = player->has_account;
    out->premium = client->acct.premium ? 1 : 0;
    out->verified = (client->acct.flags & NET_PLAYER_INFO_VERIFIED) ? 1 : 0;
    return 1;
}

int accounts_has_skin(const Player *player, const int skin) {
    const ClientConnection *client = player ? acc_client_by_id(player->uid) : NULL;
    if (!client || client->acct.account_id <= 0 || !client->acct.skins_known || skin < 0 || skin >= ACC_SKIN_MAX) return 0;
    return (client->acct.skins_owned[skin >> 3] >> (skin & 7)) & 1;
}

int accounts_filter_cosmetics(const ClientConnection *client, PlayerCosmetics *c, PlayerCosmeticsV7 *v7) {
    int32_t *slots[14] = {&c->hat, &c->body, &c->waist, &c->face, &c->dye};
    int count = 5;
    if (v7) {
        int32_t *more[] = {&v7->head, &v7->back, &v7->shoe, &v7->pet, &v7->wrist, &v7->charms[0], &v7->charms[1], &v7->player_card};
        for (size_t i = 0; i < sizeof(more) / sizeof(more[0]); i++) slots[count++] = more[i];
    }
    int stripped = 0;
    for (int i = 0; i < count; i++) {
        if (*slots[i] >= 0 && !accounts_owns_skin(client, *slots[i])) {
            *slots[i] = -1;
            stripped++;
        }
    }
    // v7.1.4 premium slot rule: without premium a player wears a HEAD or a hat, a BACK or a body, not
    // both (the head / back wins, as on the Customize tab, v7 index.js:5169-5209). v7 only enforces
    // it in the menu; KrunkNative also drops the pair here, for accounts (sandbox / guests: no rule).
    if (v7 && client->acct.account_id && !client->acct.premium && !(client->acct.flags & NET_PLAYER_INFO_DEV)) {
        if (v7->head >= 0 && c->hat >= 0) c->hat = -1, stripped++;
        if (v7->back >= 0 && c->body >= 0) c->body = -1, stripped++;
    }
    return stripped;
}

int accounts_filter_skins(const ClientConnection *client, PlayerSkins *s) {
    int32_t *slots[3] = {&s->primary, &s->secondary, &s->melee};
    int stripped = 0;
    for (int i = 0; i < 3; i++) {
        if (*slots[i] >= 0 && !accounts_owns_skin(client, *slots[i])) {
            *slots[i] = -1;
            stripped++;
        }
    }
    return stripped;
}

static void acc_copy_field(char *dst, size_t size, const char *src);

void accounts_load_owner(ClientConnection *client, const cJSON *account) {
    // acc.twitch = tw_twitchname (deob-10.0.7.js:115113): kn_brain's "twitch" (account_life.c), else data[31]
    const cJSON *tw = cJSON_GetObjectItem(account, "twitch");
    if (!cJSON_IsString(tw)) {
        const cJSON *data = cJSON_GetObjectItem(account, "data");
        tw = cJSON_IsArray(data) ? cJSON_GetArrayItem(data, 31) : NULL;
    }
    acc_copy_field(client->acct.twitch, sizeof(client->acct.twitch), cJSON_GetStringValue(tw));
    // acc.isSkinMaker = ~~player_skinmaker (:115136)
    client->acct.skin_maker = acc_truthy(cJSON_GetObjectItem(account, "player_skinmaker")) ? 1 : 0;
}

// The paint of an owned copy's metadata m (the object, or its JSON string: the client's normaliser):
// paint "#rrggbb" (color 0xRRGGBB) and paintShader a number. Returns 0 when the copy has neither.
static int acc_copy_paint(const cJSON *entry, WornSkinPaint *out) {
    *out = WORN_SKIN_PAINT_NONE;
    const cJSON *m = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "m") : NULL;
    cJSON *parsed = cJSON_IsString(m) && m->valuestring ? cJSON_Parse(m->valuestring) : NULL;
    if (parsed) m = parsed;
    const cJSON *paint = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "paint") : NULL;
    const cJSON *shader = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "paintShader") : NULL;
    if (cJSON_IsString(paint) && paint->valuestring && strlen(paint->valuestring) == 7 && paint->valuestring[0] == '#') {
        char *end = NULL;
        const long rgb = strtol(paint->valuestring + 1, &end, 16);
        if (end && *end == 0) out->color = (int32_t) rgb;
    }
    if (cJSON_IsNumber(shader)) out->shader = shader->valueint;
    cJSON_Delete(parsed);
    return out->color >= 0 || out->shader >= 0;
}

// The style of an owned copy's metadata m (the object, or its JSON string): v10.0.7's m.style (items.setStyle,
// deob-10.0.7.js:27102-27106, read by generateMeshData at :173602). 0 when the copy has none.
static int acc_copy_style(const cJSON *entry) {
    const cJSON *m = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "m") : NULL;
    cJSON *parsed = cJSON_IsString(m) && m->valuestring ? cJSON_Parse(m->valuestring) : NULL;
    if (parsed) m = parsed;
    const cJSON *style = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "style") : NULL;
    const int out = cJSON_IsNumber(style) && style->valuedouble >= 1 && style->valuedouble < 1024 ? style->valueint : 0;
    cJSON_Delete(parsed);
    return out;
}

// The wear, mint serial and name tag of an owned copy's metadata m (the object, or its JSON string): v10.0.7's m.wear,
// m.serial and m.name (deob-10.0.7.js:173646-173651, :176440). 0 when the copy has none of them.
static int acc_copy_meta(const cJSON *entry, float *wear, int32_t *serial, char *name, const size_t name_size) {
    *wear = -1.0f;
    *serial = 0;
    name[0] = 0;
    const cJSON *m = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "m") : NULL;
    cJSON *parsed = cJSON_IsString(m) && m->valuestring ? cJSON_Parse(m->valuestring) : NULL;
    if (parsed) m = parsed;
    const cJSON *w = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "wear") : NULL;
    const cJSON *n = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "serial") : NULL;
    const cJSON *t = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "name") : NULL;
    if (cJSON_IsNumber(w) && w->valuedouble >= 0.0 && w->valuedouble < 1.0) *wear = (float) w->valuedouble;
    if (cJSON_IsNumber(n) && n->valuedouble >= 1 && n->valuedouble < 2147483647.0) *serial = (int32_t) n->valuedouble;
    if (cJSON_IsString(t) && t->valuestring) {
        // a whole UTF-8 sequence or none: cut the name at a character boundary when it is longer than the slot
        size_t len = strlen(t->valuestring);
        if (len >= name_size) {
            len = name_size - 1;
            while (len > 0 && ((unsigned char) t->valuestring[len] & 0xC0) == 0x80) len--;
        }
        memcpy(name, t->valuestring, len);
        name[len] = 0;
    }
    cJSON_Delete(parsed);
    return *wear >= 0.0f || *serial > 0 || name[0];
}

// The style the account's first styled copy of store index skin wears, 0 none.
static int acc_style_of(const ServerAccount *acct, const int skin) {
    for (uint16_t i = 0; i < acct->skin_style_count; i++)
        if (acct->skin_styles[i].skin == skin) return acct->skin_styles[i].style;
    return 0;
}

// whether the account already has a paint for store index skin (its first painted copy)
static int acc_has_paint(const ServerAccount *acct, const int skin) {
    for (uint16_t i = 0; i < acct->skin_paint_count; i++) {
        if (acct->skin_paints[i].skin == skin) return 1;
    }
    return 0;
}

// The wear of an owned copy's metadata m (the object, or its JSON string): v10.0.7's m.wear, 0 <= wear < 1 (a minted copy,
// migration 0398; the model's wearMap level, deob-10.0.7.js:173646-173651, :174184-174189). -1 when the copy has none.
static float acc_copy_wear(const cJSON *entry) {
    const cJSON *m = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "m") : NULL;
    cJSON *parsed = cJSON_IsString(m) && m->valuestring ? cJSON_Parse(m->valuestring) : NULL;
    if (parsed) m = parsed;
    const cJSON *wear = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "wear") : NULL;
    const float out = cJSON_IsNumber(wear) && wear->valuedouble >= 0.0 && wear->valuedouble <= 1.0 ? (float) wear->valuedouble : -1.0f;
    cJSON_Delete(parsed);
    return out;
}

// The seed of an owned copy (iiiíìiî, deob-10.0.7.js:24346-24352): m.seed, else its id; 0 for a stack
static int32_t acc_copy_seed(const cJSON *entry) {
    const cJSON *m = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "m") : NULL;
    cJSON *parsed = cJSON_IsString(m) && m->valuestring ? cJSON_Parse(m->valuestring) : NULL;
    if (parsed) m = parsed;
    const cJSON *seed = cJSON_IsObject(m) ? cJSON_GetObjectItem(m, "seed") : NULL;
    const cJSON *id = cJSON_IsObject(entry) ? cJSON_GetObjectItem(entry, "id") : NULL;
    const int32_t out = skin_copy_seed(cJSON_IsNumber(id) ? (int64_t) id->valuedouble : 0, cJSON_IsNumber(seed), cJSON_IsNumber(seed) ? seed->valuedouble : 0.0);
    cJSON_Delete(parsed);
    return out;
}

const ServerSkinCopy *accounts_worn_copy(const ClientConnection *owner, const int slot, const int skin) {
    if (!owner || skin < 0) return NULL;
    const int32_t id = net_skin_copy_id_of(&owner->worn_copies, slot, skin);
    if (id <= 0) return NULL;
    for (uint16_t i = 0; i < owner->acct.skin_copy_count; i++) {
        const ServerSkinCopy *c = &owner->acct.skin_copies[i];
        if (c->id == id) return c->skin == skin ? c : NULL; // a copy of another index: the plain-index rule
    }
    return NULL; // gone (traded, sold, consumed): the plain-index rule
}

float accounts_worn_wear(const ClientConnection *owner, const int slot, const int skin) {
    if (!owner || skin < 0) return -1.0f;
    const ServerSkinCopy *copy = accounts_worn_copy(owner, slot, skin);
    if (copy) return copy->wear;
    for (uint16_t i = 0; i < owner->acct.skin_copy_count; i++) // the plain-index rule: the first copy with a wear
        if (owner->acct.skin_copies[i].skin == skin && owner->acct.skin_copies[i].wear >= 0.0f) return owner->acct.skin_copies[i].wear;
    return -1.0f;
}

// account.data[10] (Account.getData skins): [{ind, cnt}, ...] -> bitset; a painted copy ({ind, cnt: 1, id, m}) also
// records its paint (the first copy of each store index keeps it), and every copy with an id its paint, style, seed and
// wear (skin_copies: what a slot naming that copy wears).
void accounts_load_skins(ClientConnection *client, const cJSON *account) {
    memset(client->acct.skins_owned, 0, sizeof(client->acct.skins_owned));
    client->acct.skin_paint_count = 0;
    client->acct.skin_copy_count = 0;
    const cJSON *data = cJSON_IsObject(account) ? cJSON_GetObjectItem(account, "data") : NULL;
    const cJSON *skins = cJSON_IsArray(data) ? cJSON_GetArrayItem(data, 10) : cJSON_IsObject(account) ? cJSON_GetObjectItem(account, "skins") : NULL;
    client->acct.skins_known = cJSON_IsArray(skins);
    client->acct.skin_style_count = 0;
    client->acct.skin_meta_count = 0;
    int count = 0;
    const cJSON *e;
    cJSON_ArrayForEach(e, skins) {
        const cJSON *ind = cJSON_IsObject(e) ? cJSON_GetObjectItem(e, "ind") : e;
        const cJSON *cnt = cJSON_IsObject(e) ? cJSON_GetObjectItem(e, "cnt") : NULL;
        if (!cJSON_IsNumber(ind) || (cnt && cJSON_IsNumber(cnt) && cnt->valueint <= 0)) continue;
        const int skin = ind->valueint;
        if (skin < 0 || skin >= ACC_SKIN_MAX) continue;
        client->acct.skins_owned[skin >> 3] |= (uint8_t) (1u << (skin & 7));
        count++;
        WornSkinPaint paint;
        if (acc_copy_paint(e, &paint) && !acc_has_paint(&client->acct, skin) && client->acct.skin_paint_count < SERVER_SKIN_PAINT_MAX) {
            client->acct.skin_paints[client->acct.skin_paint_count++] = (ServerSkinPaint) {skin, paint};
        }
        float wear;
        int32_t serial;
        char tag[SERVER_SKIN_META_NAME];
        if (acc_copy_meta(e, &wear, &serial, tag, sizeof(tag)) && client->acct.skin_meta_count < SERVER_SKIN_META_MAX) {
            int known = 0;
            for (uint16_t i = 0; i < client->acct.skin_meta_count && !known; i++) known = client->acct.skin_metas[i].skin == skin;
            if (!known) { // the first copy of the index keeps it
                const uint16_t i = client->acct.skin_meta_count++;
                client->acct.skin_metas[i].skin = skin;
                client->acct.skin_metas[i].wear = wear;
                client->acct.skin_metas[i].serial = serial;
                snprintf(client->acct.skin_metas[i].name, sizeof(client->acct.skin_metas[i].name), "%s", tag);
            }
        }
        const int style = acc_copy_style(e);
        if (style > 0 && !acc_style_of(&client->acct, skin) && client->acct.skin_style_count < SERVER_SKIN_STYLE_MAX) {
            client->acct.skin_styles[client->acct.skin_style_count].skin = skin;
            client->acct.skin_styles[client->acct.skin_style_count++].style = style;
        }
        const cJSON *id = cJSON_IsObject(e) ? cJSON_GetObjectItem(e, "id") : NULL;
        if (cJSON_IsNumber(id) && id->valuedouble >= 1 && id->valuedouble <= 0x7fffffff && client->acct.skin_copy_count < SERVER_SKIN_COPY_MAX) {
            ServerSkinCopy *c = &client->acct.skin_copies[client->acct.skin_copy_count++];
            c->id = (int32_t) id->valuedouble;
            c->skin = skin;
            acc_copy_paint(e, &c->paint);
            c->style = style;
            c->seed = acc_copy_seed(e);
            c->wear = acc_copy_wear(e);
            float meta_wear;
            acc_copy_meta(e, &meta_wear, &c->serial, c->name, sizeof(c->name));
        }
    }
    skin_counters_load(client, skins); // v10.0.4 counter skins: each one's copy stat m[stat]
    if (client->acct.skins_known) server_log("%s owns %d skin(s) on this network", client->name, count);
}

// The paint each worn skin of a player shows (SKINS V2): the copy its slot names ("<copyId>#<index>", v10.0.7's skinId,
// deob-10.0.7.js:24362-24380), whatever its paint (an unpainted copy shows none); a plain index (or a copy that is gone)
// wears the owner's painted copy of that store index, the way the official client reads a plain index
// (deob-10.0.3.js:252090-252095). owner NULL (a bot, a guest): none.
void accounts_skin_paints(const ClientConnection *owner, const PlayerSkins *skins, PlayerSkinPaints *out) {
    *out = PLAYER_SKIN_PAINTS_NONE;
    if (!owner || !skins) return;
    const int32_t worn[3] = {skins->primary, skins->secondary, skins->melee};
    WornSkinPaint *slots[3] = {&out->primary, &out->secondary, &out->melee};
    for (int k = 0; k < 3; k++) {
        if (worn[k] < 0) continue;
        const ServerSkinCopy *copy = accounts_worn_copy(owner, SKIN_COPY_SLOT_PRIMARY + k, worn[k]);
        if (copy) {
            *slots[k] = copy->paint;
            continue;
        }
        for (uint16_t i = 0; i < owner->acct.skin_paint_count; i++) {
            if (owner->acct.skin_paints[i].skin == worn[k]) {
                *slots[k] = owner->acct.skin_paints[i].paint;
                break;
            }
        }
    }
}

void accounts_skin_meta_send(ClientConnection *to, const ClientConnection *owner, const Player *player) {
    if (!to || !owner || !player || to->peer_minor < NET_PROTOCOL_MINOR_EXT) return;
    // the worn items: the weapon skins and melee (SKINS), then generateMeshes' cosmetic slots
    const int32_t worn[NET_SKIN_META_MAX] = {player->skins.primary, player->skins.secondary, player->skins.melee,
                                             player->cosmetics.hat, player->cosmetics.body, player->cosmetics.waist,
                                             player->cosmetics.face, player->cosmetics_v7.head, player->cosmetics_v7.back,
                                             player->cosmetics_v7.shoe, player->cosmetics_v7.pet, player->cosmetics_v7.wrist};
    static const int slot_of[NET_SKIN_META_MAX] = {SKIN_COPY_SLOT_PRIMARY, SKIN_COPY_SLOT_SECONDARY, SKIN_COPY_SLOT_MELEE,
                                                   SKIN_COPY_SLOT_HAT, SKIN_COPY_SLOT_BODY, SKIN_COPY_SLOT_WAIST,
                                                   SKIN_COPY_SLOT_FACE, SKIN_COPY_SLOT_HEAD, SKIN_COPY_SLOT_BACK,
                                                   SKIN_COPY_SLOT_SHOE, SKIN_COPY_SLOT_PET, SKIN_COPY_SLOT_WRIST};
    NetSkinMetaPacket packet;
    memset(&packet, 0, sizeof(packet));
    packet.uid = player->uid;
    for (int k = 0; k < NET_SKIN_META_MAX; k++) {
        if (worn[k] < 0) continue;
        int dup = 0;
        for (int j = 0; j < packet.count && !dup; j++) dup = packet.e[j].skin == worn[k];
        // the copy the slot names ("<copyId>#<index>", accounts_worn_copy) shows its own m; else the plain-index rule
        const ServerSkinCopy *copy = dup ? NULL : accounts_worn_copy(owner, slot_of[k], worn[k]);
        if (copy) {
            if (copy->wear < 0.0f && copy->serial <= 0 && !copy->name[0]) continue;
            NetSkinMetaEntry *e = &packet.e[packet.count++];
            e->skin = worn[k];
            e->wear = copy->wear;
            e->serial = copy->serial;
            snprintf(e->name, sizeof(e->name), "%s", copy->name);
            continue;
        }
        for (uint16_t i = 0; !dup && i < owner->acct.skin_meta_count; i++) {
            if (owner->acct.skin_metas[i].skin != worn[k]) continue;
            NetSkinMetaEntry *e = &packet.e[packet.count++];
            e->skin = worn[k];
            e->wear = owner->acct.skin_metas[i].wear;
            e->serial = owner->acct.skin_metas[i].serial;
            snprintf(e->name, sizeof(e->name), "%s", owner->acct.skin_metas[i].name);
            break;
        }
    }
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(packet)];
    const uint16_t len = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_SKIN_META, &packet, sizeof(packet));
    if (len) net_send_packet(to->fd, NET_PACKET_EXT, buf, len);
}

void accounts_skin_styles_send(ClientConnection *to, const ClientConnection *owner, const Player *player) {
    if (!to || !owner || !player || to->peer_minor < NET_PROTOCOL_MINOR_EXT) return;
    // the worn cosmetics (generateMeshes' slots: hat, body, waist, face, head, back, shoe, pet, wrist)
    const int32_t worn[] = {player->cosmetics.hat, player->cosmetics.body, player->cosmetics.waist, player->cosmetics.face,
                            player->cosmetics_v7.head, player->cosmetics_v7.back, player->cosmetics_v7.shoe,
                            player->cosmetics_v7.pet, player->cosmetics_v7.wrist};
    // the copy slot of each (net_skin_copy_id_of falls back to any slot holding the index: cosmetics_route moves items)
    static const int copy_slot[] = {SKIN_COPY_SLOT_HAT, SKIN_COPY_SLOT_BODY, SKIN_COPY_SLOT_WAIST, SKIN_COPY_SLOT_FACE, SKIN_COPY_SLOT_HEAD,
                                    SKIN_COPY_SLOT_BACK, SKIN_COPY_SLOT_SHOE, SKIN_COPY_SLOT_PET, SKIN_COPY_SLOT_WRIST};
    NetSkinStylesPacketV2 packet = {.v1.uid = player->uid};
    for (size_t k = 0; k < sizeof(worn) / sizeof(worn[0]) && packet.v1.count < NET_SKIN_STYLES_MAX; k++) {
        if (worn[k] < 0) continue;
        // the copy the slot names: its m.style and m.wear (v10.0.7's slot metadata, deob-10.0.7.js:173681-173688); a plain
        // index: the first styled copy's style and the first worn copy's wear (the plain-index rule)
        const ServerSkinCopy *copy = accounts_worn_copy(owner, copy_slot[k], worn[k]);
        const int style = copy ? copy->style : acc_style_of(&owner->acct, worn[k]);
        const float wear = accounts_worn_wear(owner, copy_slot[k], worn[k]);
        if (style <= 0 && wear < 0.0f) continue;
        packet.v1.skin[packet.v1.count] = worn[k];
        packet.wear[packet.v1.count] = wear;
        packet.v1.style[packet.v1.count++] = style > 0 ? style : 0;
    }
    for (int k = packet.v1.count; k < NET_SKIN_STYLES_MAX; k++) packet.wear[k] = -1.0f;
    // always one (count 0 too), so a client drops a style or a wear the player stopped wearing
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(packet)];
    const uint16_t len = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_SKIN_STYLES, &packet, sizeof(packet));
    if (len) net_send_packet(to->fd, NET_PACKET_EXT, buf, len);
}

// ------------------------------------------------------------------ connection lifecycle

int accounts_refuse_connect(const char *address, NetErrorPacket *error) {
    (void) address;
    if (g_acc.draining) {
        snprintf(error->message, sizeof(error->message), "GAME UPDATING"); // gameserver.ts UPDATING_SHUTDOWN_MESSAGE
        snprintf(error->code, sizeof(error->code), "004004");
        return 1;
    }
    return 0;
}

static void acc_reject(ClientConnection *client, const char *message, const char *code);

// A client cannot wear a skin it does not own (the coordinator's inventory): unowned
// cosmetic, weapon and melee slots fall back to none before the spawn, with a chat notice once per ENT.
// v10.0.7 "Fixed items sometimes being unusable without a game reload" (a krunker.io server fix, no game.js hunk). The
// server's copy of an inventory (skins_owned) is the join's, plus what this server granted itself; an item bought, spun,
// traded or won in the menu while the player is in this game was stripped at every spawn until a reconnect. A strip now
// asks the brain for the owned list again (op owned_skins: one request per account at a time, ACC_OWNED_SPACING_S
// apart), so the item is worn from the next spawn on.
#define ACC_OWNED_PENDING 16
#define ACC_OWNED_SPACING_S 1.0
static KN_SERVER_TLS struct {
    uint32_t rid;
    int account_id;
    double at; // monotonic seconds of the request
} g_owned_pending[ACC_OWNED_PENDING];

static double acc_mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec + ts.tv_nsec / 1e9;
}

static void acc_refresh_owned(const ClientConnection *client) {
    if (!client || client->acct.account_id <= 0 || !client->acct.skins_known || !g_acc.brain || !brain_linked()) return;
    const double now = acc_mono_s();
    int slot = -1;
    for (int i = 0; i < ACC_OWNED_PENDING; i++) {
        if (g_owned_pending[i].rid && now - g_owned_pending[i].at > 30.0) g_owned_pending[i].rid = 0; // no answer: give up
        if (g_owned_pending[i].account_id == client->acct.account_id && (g_owned_pending[i].rid || now - g_owned_pending[i].at < ACC_OWNED_SPACING_S))
            return; // in flight, or asked a moment ago
    }
    for (int i = 0; i < ACC_OWNED_PENDING && slot < 0; i++)
        if (!g_owned_pending[i].rid && (g_owned_pending[i].account_id == client->acct.account_id || now - g_owned_pending[i].at >= ACC_OWNED_SPACING_S))
            slot = i;
    if (slot < 0) return;
    const uint32_t rid = brain_next_rid();
    cJSON *frame = cJSON_CreateObject();
    cJSON_AddStringToObject(frame, "type", "acct");
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, "op", "owned_skins");
    cJSON_AddNumberToObject(cJSON_AddObjectToObject(frame, "args"), "id", client->acct.account_id);
    if (brain_post(frame, 0) != 0) return;
    g_owned_pending[slot].rid = rid;
    g_owned_pending[slot].account_id = client->acct.account_id;
    g_owned_pending[slot].at = now;
}

void accounts_refresh_skin_styles(const ClientConnection *client) {
    // The client sends no style values. The existing owned-skins rate limit and account
    // validation fetch the source of truth after the authenticated brain write succeeds.
    acc_refresh_owned(client);
}

static int acc_handle_owned_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!cJSON_IsNumber(rid)) return 0;
    for (int i = 0; i < ACC_OWNED_PENDING; i++) {
        if (!g_owned_pending[i].rid || g_owned_pending[i].rid != (uint32_t) rid->valuedouble) continue;
        g_owned_pending[i].rid = 0; // the account's entry keeps its time: the rate limit
        const cJSON *data = cJSON_GetObjectItem(frame, "data");
        ClientConnection *client = acc_client_by_account(g_owned_pending[i].account_id);
        if (client && cJSON_IsObject(data) && cJSON_IsArray(cJSON_GetObjectItem(data, "skins"))) {
            accounts_load_skins(client, data);
            if (client->player) {
                // A skin's new m.style can be chosen in the menu mid-match. The revalidated
                // worn styles go to all peers, including this player, while they are alive.
                for (size_t j = 0; j < g_server->client_count; j++) {
                    accounts_skin_styles_send(&g_server->clients[j], client, client->player);
                    accounts_skin_meta_send(&g_server->clients[j], client, client->player); // its copies' wear / name tag
                }
            }
            server_log("[accounts] %s: inventory refreshed (an item from mid-session)", client->name);
        }
        return 1;
    }
    return 0;
}

static void acc_enforce_skins(ClientConnection *client) {
    const int stripped = accounts_filter_cosmetics(client, &client->cosmetics, &client->cosmetics_v7) + accounts_filter_skins(client, &client->skins);
    if (!stripped) return;
    acc_refresh_owned(client);
    server_log("%s: removed %d unowned cosmetic(s)", client->name, stripped);
    acc_chat_to(client, "You don't own some of the skins you equipped on this server");
}

static void acc_resume_note(const char *jti, int connected);

static void acc_set_ready(ClientConnection *client) {
    const char *ranked_refusal = acc_ranked_refusal(client);
    if (ranked_refusal) { // isFromQueue: the queued accounts only
        acc_reject(client, ranked_refusal, "004001");
        return;
    }
    char vk_message[96];
    if (votekick_banned(client->acct.account_id, client->address, vk_message, sizeof(vk_message))) { // voteKickBan (30 min)
        acc_reject(client, vk_message, "004003");
        return;
    }
    RankedSlot *slot = g_rk.active ? acc_ranked_slot(client->acct.account_id) : NULL;
    if (slot && !slot->joined) acc_chat_to(client, "Joined Ranked Match. Abandoning a match will result in a temporary ban"); // ranked.join
    if (slot && !slot->joined) slot->joined_at = g_server->now;
    // a roster player who was out (left, or never came) is back in its slot: no abandon at the result,
    // and a player who left goes on with its time played
    const int rejoined = slot && slot->joined && slot->left;
    if (slot) slot->left = 0;
    if (rejoined) {
        slot->joined_at = g_server->now - slot->time_played;
        server_log("[ranked] %s (account %d) rejoined the match", client->name, slot->account_id);
    }
    if (slot) slot->joined = 1;
    const int was_waiting = client->acct.join_state != SERVER_JOIN_READY;
    client->acct.join_state = SERVER_JOIN_READY;
    acc_resume_note(client->acct.ticket_jti, 1); // a reconnect may resume this ticket (accounts_handle_join)
    net_comp_lobby_sync(client); // comp lobby: the account identity (+ the roster team)
    if (rejoined && slot->class_index >= 0) comp_lobby_update(&g_server->game, client->id, 'c', slot->class_index); // its class back
    client->acct.auth_rid = 0;
    if (client->acct.account_id && gs_is_op(&g_gs_config, client->acct.account_id, client->acct.username)) {
        client->op = 1;
        client->op_account = 1;
        client->acct.flags |= NET_PLAYER_INFO_DEV;
        server_log("%s is an op (config gameserver.ops)", client->name);
    }
    accounts_push_rights(client); // the settled identity: tells the client live sign-ins work here
    votekick_send_state(client);  // a vote kick in progress: the prompt (a 1.4 peer)
    votekick_officer_joined(client); // a K.P.D officer: the open case of this lobby (kpdData)
    net_send_game_announcement(client); // v10's banner: the current game announcement ("" hides it)

    if (g_acc.brain && (client->acct.ticket_jti[0] || client->acct.account_id)) {
        cJSON *join = cJSON_CreateObject();
        cJSON_AddStringToObject(join, "type", "player-join");
        cJSON_AddStringToObject(join, "lobbyId", g_acc.lobby_id);
        if (client->acct.ticket_jti[0]) cJSON_AddStringToObject(join, "clientId", client->acct.ticket_jti);
        cJSON_AddNumberToObject(join, "accountId", client->acct.account_id);
        brain_post(join, 0);
    }
    acc_queue_push();

    if (was_waiting && client->acct.spawn_deferred) {
        client->acct.spawn_deferred = 0;
        acc_enforce_skins(client); // the deferred ENT's cosmetics, now that the inventory is known
        net_resume_ent(client, client->acct.spawn_spectate);
    }
}

void accounts_on_connect(ClientConnection *client) {
    memset(&client->acct, 0, sizeof(client->acct));
    client->acct.badge = -1;
    client->acct.flag = -1;
    client->acct.round_result = -1;
    const int gated = g_acc.brain || g_gs_config.online_mode || g_gs_config.password[0] || director_gate_enabled();
    client->acct.join_state = gated ? SERVER_JOIN_AWAIT : SERVER_JOIN_READY;
    client->acct.join_deadline = g_server->now + g_gs_config.join_timeout;
    if (g_gs_config.online_mode) {
        // Mojang-style join: the client tells central "joining <serverHash>", then JOINs with
        // client_key "hj1:<client nonce>", or AUTH_JOIN_GUEST_KEY as a guest (shared/include/auth_join.h)
        NetAuthChallengePacket challenge;
        memset(&challenge, 0, sizeof(challenge));
        snprintf(challenge.server_nonce, sizeof(challenge.server_nonce), "%s", g_acc.server_nonce);
        challenge.online_mode = 1;
        snprintf(challenge.auth_url, sizeof(challenge.auth_url), "%s", g_gs_config.auth_url);
        net_send_packet(client->fd, NET_PACKET_AUTH_CHALLENGE, &challenge, sizeof(challenge));
    }
    if (!g_acc.brain) return;
    acc_queue_push();
}

static void acc_reject(ClientConnection *client, const char *message, const char *code) {
    server_log("Rejecting %s (id %d): %s", client->address, client->id, message);
    client->acct.join_state = SERVER_JOIN_AUTH; // never spawns while the kick is pending
    client->acct.auth_rid = 0;
    net_kick_client(client->id, message, code);
}

static void acc_become_guest(ClientConnection *client, const char *why) {
    // online_mode verifies accounts but admits guests, like every Krunker lobby: whoever is not
    // a verified account plays as a guest (Guest_N, nothing saved), never under a claimed name
    client->acct.central_pending = 0;
    client->acct.flag = -1;
    client->acct.ranked_rank = 0;
    memset(client->acct.titles_owned, 0, sizeof(client->acct.titles_owned));
    client->acct.username[0] = 0;
    if (director_gate_enabled()) { // Krunker Strike: required tickets, private lobbies (director_gate.h)
        char msg[96] = "";
        if (director_gate_check(NULL, acc_player_count() == 0, msg, sizeof(msg)) != DIRECTOR_GATE_PASS) {
            acc_reject(client, msg, "004001");
            return;
        }
    }
    if (g_gs_config.password[0] && !client->acct.password_ok) {
        acc_reject(client, "This server needs a password", "004005");
        return;
    }
    if (!g_acc.brain) { // standalone: guests always (allow_guests / require_ticket are coordinator rules)
        if (why) server_log("%s joins as a guest (%s)", client->name, why);
        client->acct.account_id = 0;
        acc_set_ready(client);
        return;
    }
    if (!g_gs_config.allow_guests || g_gs_config.require_ticket) {
        acc_reject(client, g_gs_config.allow_guests ? "Join through the server list" : "Guests are not allowed on this server", "004001");
        return;
    }
    if (why) server_log("%s joins as a guest (%s)", client->name, why);
    client->acct.account_id = 0;
    acc_set_ready(client);
}

// Krunker Strike director tickets (director_gate.h): 1 = handled (admitted or refused). A ticket
// that does not verify is refused, unless a brain links this server (then it may be a brain join
// ticket: the brain path below decides). No ticket: refused when required or into a private lobby
// with players, else the usual paths.
static int acc_director_join(ClientConnection *client, const NetJoinPacket *join) {
    const int ticket = join->client_key[0] && strncmp(join->client_key, "hj1:", 4) != 0;
    char msg[96] = "";
    const DirectorGateResult r = director_gate_check(ticket ? join->client_key : NULL, acc_player_count() == 0, msg, sizeof(msg));
    if (r == DIRECTOR_GATE_PASS || (r == DIRECTOR_GATE_INVALID && g_acc.brain)) return 0;
    if (r != DIRECTOR_GATE_OK) {
        acc_reject(client, msg, "004001");
        return 1;
    }
    // the director's guest: no account (Strike accounts are not kn accounts)
    client->acct.central_pending = 0;
    client->acct.flag = -1;
    client->acct.ranked_rank = 0;
    memset(client->acct.titles_owned, 0, sizeof(client->acct.titles_owned));
    client->acct.username[0] = 0;
    client->acct.account_id = 0;
    acc_set_ready(client);
    return 1;
}

static void acc_send_auth(ClientConnection *client, const char *key, const char *value) {
    cJSON *frame = cJSON_CreateObject();
    const uint32_t rid = brain_next_rid();
    cJSON_AddStringToObject(frame, "type", "auth");
    acc_flavor_tag(frame);
    cJSON_AddNumberToObject(frame, "rid", rid);
    cJSON_AddStringToObject(frame, key, value);
    if (client->acct.resumed) cJSON_AddBoolToObject(frame, "resume", 1); // the brain skips the ticket's expiry
    client->acct.auth_rid = rid;
    client->acct.join_state = SERVER_JOIN_AUTH;
    client->acct.join_deadline = g_server->now + 10.0f; // brainClient.ts DB_CALL_TIMEOUT_MS
    brain_post(frame, 0);
}

static void acc_apply_account(ClientConnection *client, const cJSON *account);

// one connection per account: the newer one wins (a reconnect after a network drop)
static void acc_kick_duplicates(ClientConnection *client) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *other = &g_server->clients[i];
        if (other != client && other->acct.account_id == client->acct.account_id && other->acct.join_state == SERVER_JOIN_READY) {
            net_kick_client(other->id, "Logged in from another location", "004002");
        }
    }
}

static void acc_copy_field(char *dst, const size_t size, const char *src) {
    char clean[NET_CHAT_TEXT_SIZE];
    if (!src || !net_chat_sanitize(clean, sizeof(clean), src, strlen(src))) {
        dst[0] = 0;
        return;
    }
    snprintf(dst, size, "%s", clean);
}

// online_mode JOIN (contract-auth): "hj1:<client nonce>" -> serverHash -> hasJoined, through
// the coordinator when linked (it creates the community account, returns skins/stats),
// else straight to central auth (session-only stats). Seek-game tickets and session tokens
// of the coordinator are verified as on any linked server. Guests are welcome (Krunker: every
// public lobby admits them, v10 /ws "at=" only when a token exists): the client answers the
// challenge with AUTH_JOIN_GUEST_KEY, and an older client that never answers it joins as a
// guest at its join_timeout. A join that fails verification (a forged or replayed "hj1:", a
// serverHash nobody announced) is never the account it claims: it plays as a guest, as
// Krunker's client falls back to a guest when its token does not refresh (v10:27589). Returns
// 1 when the JOIN was consumed (or must be ignored).
static int acc_online_join(ClientConnection *client, const NetJoinPacket *join, const int guest_ack) {
    const size_t prefix = strlen(AUTH_JOIN_KEY_PREFIX);
    if (strncmp(join->client_key, AUTH_JOIN_KEY_PREFIX, prefix)) {
        if (g_acc.brain && (join->client_key[0] || join->session[0])) return 0; // ticket / session: verified below
        if (guest_ack) return 0; // the client saw the challenge and is a guest
        // the client's first JOIN goes out before it saw the challenge: wait for its answer
        return 1;
    }
    const char *client_nonce = join->client_key + prefix;
    char username[32];
    acc_copy_field(username, sizeof(username), join->name);
    if (!kn_auth_is_hex(client_nonce, AUTH_JOIN_NONCE_LEN) || !username[0]) {
        acc_become_guest(client, "malformed hasJoined JOIN");
        return 1;
    }
    char hash[AUTH_SERVER_HASH_LEN + 1];
    kn_server_hash(g_acc.server_nonce, "", client_nonce, hash);
    snprintf(client->acct.username, sizeof(client->acct.username), "%s", username);
    client->acct.join_state = SERVER_JOIN_AUTH;
    client->acct.join_deadline = g_server->now + 10.0f;
    client->acct.central_pending = 1;
    if (brain_linked()) {
        cJSON *frame = cJSON_CreateObject();
        const uint32_t rid = brain_next_rid();
        cJSON_AddStringToObject(frame, "type", "auth");
        acc_flavor_tag(frame);
        cJSON_AddNumberToObject(frame, "rid", rid);
        cJSON *hj = cJSON_AddObjectToObject(frame, "hasJoined");
        cJSON_AddStringToObject(hj, "username", username);
        cJSON_AddStringToObject(hj, "serverHash", hash);
        cJSON_AddStringToObject(hj, "ip", client->address);
        client->acct.auth_rid = rid;
        brain_post(frame, 0);
        return 1;
    }
    const uint32_t rid = 0x80000000u | ++g_acc.next_central_rid; // never collides with brain rids
    client->acct.auth_rid = rid;
    if (central_auth_has_joined(g_gs_config.auth_url, rid, username, hash, client->address)) {
        acc_become_guest(client, "authentication servers are down");
    }
    return 1;
}

// The account of a central hasJoined answer: its profile, the central id and username.
static cJSON *acc_central_account(const CentralAuthResult *r, const char *claimed) {
    const cJSON *profile = cJSON_GetObjectItem(r->reply, "profile");
    cJSON *account = cJSON_IsObject(profile) ? cJSON_Duplicate(profile, 1) : cJSON_CreateObject();
    cJSON_DeleteItemFromObject(account, "id");
    cJSON_AddNumberToObject(account, "id", cJSON_GetNumberValue(cJSON_GetObjectItem(r->reply, "id")));
    if (!cJSON_GetObjectItem(account, "username"))
        cJSON_AddStringToObject(account, "username", acc_str(cJSON_GetObjectItem(r->reply, "username"), claimed));
    return account;
}

static int acc_live_central_reply(const CentralAuthResult *r);

// central hasJoined finished (standalone online_mode)
static void acc_handle_central(const CentralAuthResult *r) {
    if (acc_live_central_reply(r)) return; // a live sign-in's
    ClientConnection *client = acc_client_by_rid(r->rid);
    if (!client || client->acct.join_state != SERVER_JOIN_AUTH || !client->acct.central_pending) return;
    client->acct.central_pending = 0;
    if (r->status != 1) {
        server_log("%s (%s): %s", client->acct.username, client->address, r->error);
        acc_become_guest(client, r->status == 0 ? "failed to verify username" : "authentication servers are down");
        return;
    }
    cJSON *account = acc_central_account(r, client->acct.username);
    acc_apply_account(client, account);
    const int banned = acc_truthy(cJSON_GetObjectItem(account, "banned"));
    cJSON_Delete(account);
    client->acct.central_verified = 1;
    if (banned || acc_account_banned(client->acct.account_id, client->acct.username)) {
        acc_reject(client, "Banned", "004003");
        return;
    }
    acc_kick_duplicates(client);
    server_log("%s verified by central auth as %s (account %d, session-only stats)", client->address, client->acct.username,
               client->acct.account_id);
    acc_set_ready(client);
}

// ---- resuming admitted join tickets (KrunkNative). The client sends its seek ticket in every
// JOIN of the session, also when its transport reconnects mid-match: the WebRTC gateway or a UDP
// (knet) session dropping, the WebRTC -> WebSocket fallback, a net-bridge / gateway restart (the
// edges log these as "Join key expired" a few minutes into a match: the ticket expires
// brain.join_ttl_s, 30 s, after the seek). A ticket this lobby admitted is accepted again,
// expired, while the lobby lives: until ACC_RESUME_SECONDS after its last connection ended. A
// restarted server has a new lobby id ("Join key is for another server": the client seeks a
// fresh ticket, servers_ui.c), so a resume never crosses a restart.
#define ACC_RESUME_MAX 256
#define ACC_RESUME_SECONDS 1800

typedef struct {
    char jti[40];
    char lid[8];
    time_t ended; // wall clock of the last connection's end, 0 = connected
} AccResume;

static KN_SERVER_TLS AccResume g_resume[ACC_RESUME_MAX];

static AccResume *acc_resume_find(const char *jti) {
    for (int i = 0; i < ACC_RESUME_MAX; i++) {
        if (g_resume[i].jti[0] && !strcmp(g_resume[i].jti, jti)) return &g_resume[i];
    }
    return NULL;
}

static void acc_resume_note(const char *jti, const int connected) {
    if (!jti || !jti[0]) return;
    AccResume *r = acc_resume_find(jti);
    if (!r) { // a free slot, else the entry that ended longest ago (connected ones last)
        r = &g_resume[0];
        for (int i = 0; i < ACC_RESUME_MAX; i++) {
            AccResume *e = &g_resume[i];
            if (!e->jti[0]) {
                r = e;
                break;
            }
            if ((r->ended == 0 && e->ended != 0) || (e->ended != 0 && e->ended < r->ended)) r = e;
        }
        snprintf(r->jti, sizeof(r->jti), "%s", jti);
    }
    snprintf(r->lid, sizeof(r->lid), "%s", g_acc.lobby_id);
    r->ended = connected ? 0 : time(NULL);
}

static int acc_resume_allowed(const char *jti) {
    const AccResume *r = jti && jti[0] ? acc_resume_find(jti) : NULL;
    return r && !strcmp(r->lid, g_acc.lobby_id) && (r->ended == 0 || time(NULL) - r->ended <= ACC_RESUME_SECONDS);
}

// The resumed connection replaces the one it left behind (a dead transport the server has not
// timed out yet: it would stay in the game as an idle ghost until the idle kick).
static void acc_resume_replace(const ClientConnection *client) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        const ClientConnection *other = &g_server->clients[i];
        if (other != client && !strcmp(other->acct.ticket_jti, client->acct.ticket_jti))
            net_kick_client(other->id, "Logged in from another location", "004002");
    }
}

// KrunkNative (security, doc/v7/command-auth.md): the server password (gameserver.password) is
// checked in constant time (kn_secret_equal) and guessing is throttled per address: after
// ACC_PW_FAILS_MAX wrong passwords an address is refused for ACC_PW_LOCK_SECONDS without a
// comparison. A web player's address is the bridge's unless it forwards one (net_handle_forwarded).
#define ACC_PW_SLOTS 64
#define ACC_PW_FAILS_MAX 5
#define ACC_PW_LOCK_SECONDS 60.0f

static KN_SERVER_TLS struct {
    char address[48];
    int fails;
    float until; // g_server->now the lock ends (fails reset then)
} g_pw_fails[ACC_PW_SLOTS];

static int acc_pw_slot(const char *address, const int create) {
    int free_slot = -1, oldest = 0;
    for (int i = 0; i < ACC_PW_SLOTS; i++) {
        if (g_pw_fails[i].address[0] && !strcmp(g_pw_fails[i].address, address)) return i;
        if (!g_pw_fails[i].address[0] && free_slot < 0) free_slot = i;
        if (g_pw_fails[i].until < g_pw_fails[oldest].until) oldest = i;
    }
    if (!create) return -1;
    const int slot = free_slot >= 0 ? free_slot : oldest;
    memset(&g_pw_fails[slot], 0, sizeof(g_pw_fails[slot]));
    snprintf(g_pw_fails[slot].address, sizeof(g_pw_fails[slot].address), "%s", address);
    return slot;
}

static int acc_pw_locked(const char *address) {
    const int slot = acc_pw_slot(address, 0);
    if (slot < 0 || g_pw_fails[slot].fails < ACC_PW_FAILS_MAX) return 0;
    if (g_server->now < g_pw_fails[slot].until) return 1;
    g_pw_fails[slot].address[0] = 0; // the lock ran out: a fresh count
    return 0;
}

static void acc_pw_failed(const char *address) {
    const int slot = acc_pw_slot(address, 1);
    if (++g_pw_fails[slot].fails >= ACC_PW_FAILS_MAX) {
        g_pw_fails[slot].until = g_server->now + ACC_PW_LOCK_SECONDS;
        server_log("[gameserver] %s: %d wrong server passwords, refused for %.0f s", address, g_pw_fails[slot].fails,
                   (double) ACC_PW_LOCK_SECONDS);
    }
}

void accounts_handle_join(ClientConnection *client, const NetPacket *packet) {
    if (client->acct.join_state != SERVER_JOIN_AWAIT) return; // standalone without password: guests, as always
    if (packet->length != sizeof(NetJoinPacket) && packet->length != NET_JOIN_PACKET_V1_SIZE &&
        packet->length != NET_JOIN_PACKET_V2_SIZE) return;

    NetJoinPacket join;
    memset(&join, 0, sizeof(join));
    memcpy(&join, packet->payload, packet->length);
    join.game_id[sizeof(join.game_id) - 1] = 0;
    join.client_key[sizeof(join.client_key) - 1] = 0;
    join.session[sizeof(join.session) - 1] = 0;
    join.name[sizeof(join.name) - 1] = 0;
    join.password[sizeof(join.password) - 1] = 0;
    // the client's answer to an online_mode challenge without an account (online_mode.c)
    const int guest_ack = !strcmp(join.client_key, AUTH_JOIN_GUEST_KEY);
    if (guest_ack) join.client_key[0] = 0;

    // the password is checked once per connection: an online_mode client's second JOIN (its
    // "hj1:" / AUTH_JOIN_GUEST_KEY answer to the challenge) does not repeat it
    if (g_gs_config.password[0] && !client->acct.password_ok) {
        if (acc_pw_locked(client->address)) {
            acc_reject(client, "Too many wrong passwords, try again later", "004005");
            return;
        }
        if (!kn_secret_equal(join.password, g_gs_config.password)) { // constant time (was strcmp)
            if (join.password[0]) acc_pw_failed(client->address);
            acc_reject(client, join.password[0] ? "Wrong server password" : "This server needs a password", "004005");
            return;
        }
        client->acct.password_ok = 1;
    }

    if (director_gate_enabled() && acc_director_join(client, &join)) return;
    if (g_gs_config.online_mode && acc_online_join(client, &join, guest_ack)) return;

    if (!g_acc.brain) {
        acc_become_guest(client, NULL); // standalone: a password-checked guest
        return;
    }

    if (join.client_key[0]) {
        char err[96] = "";
        cJSON *claims = brain_verify_ticket(join.client_key, err, sizeof(err));
        int resumed = 0;
        if (!claims && strstr(err, "exp")) { // a transport reconnect of a session this lobby admitted
            char age_err[96] = "";
            cJSON *old = brain_verify_ticket_any_age(join.client_key, age_err, sizeof(age_err));
            if (old && (acc_resume_allowed(cJSON_GetStringValue(cJSON_GetObjectItem(old, "jti"))) || acc_ranked_ticket_ok(old))) {
                claims = old;
                resumed = 1;
            } else {
                cJSON_Delete(old);
            }
        }
        const char *nid = cJSON_GetStringValue(cJSON_GetObjectItem(claims, "nid"));
        const char *lid = cJSON_GetStringValue(cJSON_GetObjectItem(claims, "lid"));
        if (!claims) {
            cJSON_Delete(claims);
            acc_reject(client, strstr(err, "exp") ? "Join key expired" : "Invalid join key", "004001");
            return;
        }
        if (!nid || strcmp(nid, g_gs_config.node_id) || !lid || strcmp(lid, g_acc.lobby_id)) {
            cJSON_Delete(claims);
            acc_reject(client, "Join key is for another server", "004001");
            return;
        }
        const char *jti = cJSON_GetStringValue(cJSON_GetObjectItem(claims, "jti"));
        snprintf(client->acct.ticket_jti, sizeof(client->acct.ticket_jti), "%s", jti ? jti : "");
        client->acct.resumed = (unsigned char) resumed;
        if (resumed) server_log("%s resumes join ticket %.8s... (expired, admitted by this lobby before)", client->address, client->acct.ticket_jti);
        // mm-token (doc/v10/matchmaker-token.md "Replay"): a join ticket is one seat. A second
        // connection with it (a fresh one too, not only a resume) replaces the first, so one
        // seek can never put several players into the lobby.
        if (client->acct.ticket_jti[0]) acc_resume_replace(client);
        const cJSON *acc = cJSON_GetObjectItem(claims, "acc");
        const int account_id = cJSON_IsNumber(acc) ? acc->valueint : 0;
        if (account_id > 0) {
            // the ticket is authoritative for who it is; the brain adds level, clan, bans
            client->acct.account_id = account_id;
            acc_copy_field(client->acct.username, sizeof(client->acct.username), cJSON_GetStringValue(cJSON_GetObjectItem(claims, "name")));
            if (client->acct.username[0]) snprintf(client->name, sizeof(client->name), "%s", client->acct.username);
            cJSON_Delete(claims);
            if (brain_linked()) acc_send_auth(client, "ticket", join.client_key);
            else acc_set_ready(client);
            return;
        }
        cJSON_Delete(claims);
        // a guest ticket: a session token may still identify the player
        if (!join.session[0]) {
            acc_become_guest(client, NULL);
            return;
        }
    }

    if (join.session[0]) {
        if (!brain_linked()) {
            acc_become_guest(client, "account service unavailable");
            return;
        }
        acc_send_auth(client, "token", join.session);
        client->acct.auth_session = 1;
        return;
    }

    if (g_gs_config.require_ticket) {
        acc_reject(client, "Join through the server list", "004001");
        return;
    }
    acc_become_guest(client, guest_ack ? "no account" : NULL);
}

static void acc_apply_account(ClientConnection *client, const cJSON *account) {
    const cJSON *id = cJSON_GetObjectItem(account, "id");
    if (cJSON_IsNumber(id)) client->acct.account_id = id->valueint;
    acc_copy_field(client->acct.username, sizeof(client->acct.username), cJSON_GetStringValue(cJSON_GetObjectItem(account, "username")));
    char alias[32];
    acc_copy_field(alias, sizeof(alias), cJSON_GetStringValue(cJSON_GetObjectItem(account, "alias")));
    const char *display = alias[0] ? alias : client->acct.username;
    if (display[0]) snprintf(client->name, sizeof(client->name), "%s", display);

    const cJSON *level = cJSON_GetObjectItem(account, "level");
    client->acct.level = cJSON_IsNumber(level) ? level->valueint : 1;
    acc_copy_field(client->acct.clan, sizeof(client->acct.clan), cJSON_GetStringValue(cJSON_GetObjectItem(account, "clan")));
    const cJSON *funds = cJSON_GetObjectItem(account, "funds");
    client->acct.funds = cJSON_IsNumber(funds) ? funds->valueint : 0;
    client->acct.premium = acc_truthy(cJSON_GetObjectItem(account, "premium"));
    client->acct.hack = acc_truthy(cJSON_GetObjectItem(account, "hack"));
    client->acct.chat_banned = acc_truthy(cJSON_GetObjectItem(account, "chat_banned"));
    client->acct.flags = 0;
    if (client->acct.premium) client->acct.flags |= NET_PLAYER_INFO_PREMIUM;
    if (acc_truthy(cJSON_GetObjectItem(account, "featured"))) client->acct.flags |= NET_PLAYER_INFO_VERIFIED;
    if (acc_truthy(cJSON_GetObjectItem(account, "creator_badge"))) client->acct.flags |= NET_PLAYER_INFO_CREATOR;
    if (acc_truthy(cJSON_GetObjectItem(account, "dev"))) client->acct.flags |= NET_PLAYER_INFO_DEV;
    if (acc_truthy(cJSON_GetObjectItem(account, "mod"))) client->acct.flags |= NET_PLAYER_INFO_MOD;
    // WP-F: the custom badge (v7 account.stats.bdg, badges.js index), when the brain supplies one
    const cJSON *stats = cJSON_GetObjectItem(account, "stats");
    if (!cJSON_IsObject(stats)) { // kn_brain's join account keeps the stats in the 40-slot "data" array (Account.getData(), slot 16)
        const cJSON *data = cJSON_GetObjectItem(account, "data");
        const cJSON *slot = cJSON_IsArray(data) ? cJSON_GetArrayItem(data, 16) : NULL;
        if (cJSON_IsObject(slot)) stats = slot;
    }
    const cJSON *bdg = cJSON_IsObject(stats) ? cJSON_GetObjectItem(stats, "bdg") : cJSON_GetObjectItem(account, "badge");
    // the Country Flag (stats.flg, an index into the client's Country Flag list): the Strike kill card's flag
    const cJSON *flg = cJSON_IsObject(stats) ? cJSON_GetObjectItem(stats, "flg") : NULL;
    client->acct.flag = cJSON_IsNumber(flg) && flg->valueint >= 0 ? flg->valueint : -1;
    // v10 account.rankedRank = ranked_rank || 0 (deob-10.0.7.js:115141): kn_brain's account carries the running season's
    // tier (db_common.c db_account_ranked_rank), sent as ADD_PLAYERS' rankedRank (NET_EXT_KN_PLAYER_RANK_FLAG)
    const cJSON *rr = cJSON_GetObjectItem(account, "ranked_rank");
    client->acct.ranked_rank = cJSON_IsNumber(rr) && rr->valueint > 0 && rr->valueint <= RANK_KRACKED ? rr->valueint : 0;
    // v10 account.titles (setData; acc.titles.indexOf(titleIndex)): kn_brain's account "titles" (player_titles ids,
    // db_common.c db_account_titles); the ENT's titleIndex is sent as ADD_PLAYERS' [52] only when it is one of them
    memset(client->acct.titles_owned, 0, sizeof(client->acct.titles_owned));
    const cJSON *title;
    cJSON_ArrayForEach(title, cJSON_GetObjectItem(account, "titles")) {
        if (cJSON_IsNumber(title) && title->valueint >= 0 && title->valueint < SERVER_TITLE_MAX)
            client->acct.titles_owned[title->valueint / 8] |= (uint8_t) (1u << (title->valueint % 8));
    }
    client->acct.badge = cJSON_IsNumber(bdg) && bdg->valueint >= 0 ? bdg->valueint : -1;
    // WP-E part 2c: only a badge the account owns (kn_brain's account "badges", badges.js indices)
    const cJSON *owned = cJSON_GetObjectItem(account, "badges");
    if (client->acct.badge >= 0 && cJSON_IsArray(owned)) {
        int found = 0;
        const cJSON *b;
        cJSON_ArrayForEach(b, owned) found |= cJSON_IsNumber(b) && b->valueint == client->acct.badge;
        if (!found) client->acct.badge = -1;
    }
    accounts_load_skins(client, account);
    accounts_load_owner(client, account);
    // WP-E: the death screen's account values (class levels, config.playerCardStats)
    client->acct.has_stats = 1;
    for (int i = 0; i < SERVER_CLASS_STATS_MAX; i++) {
        char key[8];
        snprintf(key, sizeof(key), "c%d", i);
        const cJSON *c = cJSON_IsObject(stats) ? cJSON_GetObjectItemCaseSensitive(stats, key) : NULL;
        client->acct.class_stats[i] = cJSON_IsNumber(c) && c->valuedouble > 0.0 ? (int) c->valuedouble : 0;
    }
    for (int i = 0; i < PLAYER_CARD_STAT_COUNT; i++) player_card_stat_format(i, account, client->acct.pc_stats[i], sizeof(client->acct.pc_stats[i]));
    acc_challenges_fetch(client); // v10.0.7's mid-match challenges: this account's list (another account's goes)
}

void accounts_player_card(const ClientConnection *client, Player *player) {
    const int account = client->acct.account_id > 0 && client->acct.has_stats;
    const int cls = player->class_index;
    // players.js:4860: account.stats["c" + classIndex] unless anonMode; [pcStatIndex, stat] with an account
    player->class_stat = account && !player->anon_mode && cls >= 0 && cls < SERVER_CLASS_STATS_MAX ? client->acct.class_stats[cls] : 0;
    player->pc_stat_index = account && client->pc_stat_index >= 0 && client->pc_stat_index < PLAYER_CARD_STAT_COUNT ? client->pc_stat_index : -1;
    if (player->pc_stat_index >= 0) snprintf(player->pc_stat_value, sizeof(player->pc_stat_value), "%s", client->acct.pc_stats[player->pc_stat_index]);
    else player->pc_stat_value[0] = 0;
}

static int acc_live_brain_reply(const cJSON *frame);

static void acc_handle_auth_reply(const cJSON *frame) {
    if (acc_live_brain_reply(frame)) return; // a live sign-in's
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    ClientConnection *client = cJSON_IsNumber(rid) ? acc_client_by_rid((uint32_t) rid->valuedouble) : NULL;
    if (!client || client->acct.join_state != SERVER_JOIN_AUTH) return;

    const cJSON *account = cJSON_GetObjectItem(frame, "account");
    if (!cJSON_IsTrue(cJSON_GetObjectItem(frame, "ok")) || !cJSON_IsObject(account)) {
        const char *err = cJSON_GetStringValue(cJSON_GetObjectItem(frame, "err"));
        if (client->acct.resumed && err && strstr(err, "expired")) {
            // a brain without "resume": the ticket identity stands, as when the brain is unreachable
            server_log("%s: the coordinator refused the resumed ticket (%s); keeping account %d", client->address, err,
                       client->acct.account_id);
            acc_set_ready(client);
            return;
        }
        const int banned = err && !strncasecmp(err, "Banned", 6);
        if (!banned && (client->acct.central_pending || client->acct.auth_session)) {
            // a hasJoined or session token that does not verify is nobody's account: a guest
            // (Krunker: a token that fails to refresh connects without "at=", v10:27589)
            server_log("%s: %s", client->address, err && err[0] ? err : "Invalid session");
            acc_become_guest(client, client->acct.central_pending ? "failed to verify username" : "invalid session");
            return;
        }
        acc_reject(client, err && err[0] ? err : "Invalid session", banned ? "004003" : "004001");
        return;
    }

    acc_apply_account(client, account);

    if (acc_truthy(cJSON_GetObjectItem(account, "banned"))) {
        const char *reason = cJSON_GetStringValue(cJSON_GetObjectItem(account, "ban_reason"));
        char message[96];
        snprintf(message, sizeof(message), "Banned%s%s", reason && reason[0] ? ": " : "", reason ? reason : "");
        acc_reject(client, message, "004003");
        return;
    }
    if (acc_account_banned(client->acct.account_id, client->acct.username)) {
        acc_reject(client, "Banned", "004003");
        return;
    }

    acc_kick_duplicates(client);
    if (client->acct.central_pending) {
        client->acct.central_pending = 0;
        client->acct.central_verified = 1;
    }

    server_log("%s authenticated as account %d (level %d%s%s)", client->address, client->acct.account_id, client->acct.level,
               client->acct.clan[0] ? ", clan " : "", client->acct.clan);
    acc_set_ready(client);
}

int accounts_gate_ent(ClientConnection *client, const int spectate) {
    if (client->acct.join_state == SERVER_JOIN_READY) {
        acc_enforce_skins(client);
        return 1;
    }
    client->acct.spawn_deferred = 1;
    client->acct.spawn_spectate = (unsigned char) (spectate != 0);
    return 0;
}

void accounts_on_spawn(ClientConnection *client, const int first_spawn) {
    if (client->acct.match_since <= 0.0f) client->acct.match_since = g_server->now;
    acc_broadcast_info(client);
    if (!first_spawn) return;
    accounts_send_infos_to(client);
    for (int i = 0; i < g_gs_config.motd_count; i++) { // the first "$" is the player's own name: a line about that player, not a text rewrite
        net_server_line_to(client, client->id, client->name, g_gs_config.motd[i]);
    }
}

static void acc_revert_custom(const char *why);

void accounts_on_disconnect(ClientConnection *client) {
    server_events_forget_client(client->id); // tempEggs belong to this connection, not to a later one with the same id
    acc_challenges_drop(&client->acct);
    if (!g_acc.brain) return;
    if (client->acct.join_state == SERVER_JOIN_READY) acc_resume_note(client->acct.ticket_jti, 0);
    acc_ranked_on_leave(client);
    acc_commit_partial(client);
    if (client->acct.join_state == SERVER_JOIN_READY && (client->acct.account_id || client->acct.ticket_jti[0])) {
        cJSON *leave = cJSON_CreateObject();
        cJSON_AddStringToObject(leave, "type", "player-leave");
        cJSON_AddStringToObject(leave, "lobbyId", g_acc.lobby_id);
        if (client->acct.ticket_jti[0]) cJSON_AddStringToObject(leave, "clientId", client->acct.ticket_jti);
        cJSON_AddNumberToObject(leave, "accountId", client->acct.account_id);
        brain_post(leave, 0);
    }
    acc_queue_push();
}


// ------------------------------------------------------------------ live sign-in (KrunkNative)
// NET_EXT_KN_ACCOUNT_AUTH (shared/include/net_ext.h): a player who signs in, switches accounts or
// signs out from the menu keeps the connection. Krunker v3.1.1 logs in on the game socket itself;
// before this, a guest who signed in kept guest rights (no Object Manager, no dev commands) until
// a rejoin. The claim is verified exactly as a JOIN's: a session token through the coordinator's
// token auth (brain-linked servers), "hj1:" through hasJoined (online_mode: via the coordinator,
// or central auth standalone). Nothing changes before the answer verifies; a refusal, a timeout or
// a lost link change nothing either. Then the account, DEV (account flag, config op), the custom
// host and the cheats they allowed are derived again and pushed to the client
// (NET_EXT_KN_ACCOUNT_RIGHTS). One account per connection (a switch leaves the old one: its
// partial stats, presence), one connection per account (the newer wins, as at join), a banned
// account is kicked at once, a few attempts per minute, every change logged ("[rights]").
// The new account's stats count from the next round (this round was played as someone else).
// The name changes at the next spawn (the live Player keeps the one the others were sent).

#define ACC_LIVE_WINDOW 60.0f  // s of the rate-limit window
#define ACC_LIVE_MAX 6         // verifications per connection in a window
#define ACC_LIVE_TIMEOUT 10.0f // s, as a JOIN's auth (brainClient.ts DB_CALL_TIMEOUT_MS)

static unsigned acc_rights(const ClientConnection *client) {
    unsigned rights = 0;
    if (net_client_is_dev(client)) rights |= NET_RIGHTS_DEV;
    if (accounts_is_custom_host(client)) rights |= NET_RIGHTS_HOST;
    if (client->op) rights |= NET_RIGHTS_OP;
    if (client->acct.flags & NET_PLAYER_INFO_MOD) rights |= NET_RIGHTS_MOD;
    return rights;
}

// the kinds this server verifies (GUEST always)
static unsigned acc_live_kinds(void) {
    unsigned kinds = 0;
    if (g_acc.brain) kinds |= NET_ACCOUNT_LIVE_SESSION;
    if (g_gs_config.online_mode) kinds |= NET_ACCOUNT_LIVE_HAS_JOINED;
    return kinds;
}

static void acc_send_rights(ClientConnection *client, const int status, const int seq, const char *message) {
    if (client->peer_minor < NET_PROTOCOL_MINOR_EXT) return; // an older client keeps its rejoin
    NetAccountRightsPacket r;
    memset(&r, 0, sizeof(r));
    r.status = (uint8_t) status;
    r.seq = (uint8_t) seq;
    r.rights = (uint8_t) acc_rights(client);
    r.live_kinds = (uint8_t) acc_live_kinds();
    r.conn_id = client->id;
    r.account_id = client->acct.account_id;
    snprintf(r.name, sizeof(r.name), "%s", client->name);
    snprintf(r.message, sizeof(r.message), "%s", message ? message : "");
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(r)];
    const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_ACCOUNT_RIGHTS, &r, sizeof(r));
    if (n) net_send_packet(client->fd, NET_PACKET_EXT, buf, n);
}

void accounts_push_rights(ClientConnection *client) {
    if (client && client->acct.join_state == SERVER_JOIN_READY) acc_send_rights(client, NET_ACCOUNT_RIGHTS_STATE, 0, NULL);
}

static void acc_rights_text(const unsigned rights, char *out, const size_t size) {
    static const char *const names[] = {"dev", "host", "op", "mod"}; // NET_RIGHTS_* bit order
    size_t len = 0;
    out[0] = 0;
    for (unsigned i = 0; i < 4; i++)
        if (rights & (1u << i)) len += (size_t) snprintf(out + len, len < size ? size - len : 0, "%s%s", len ? "+" : "", names[i]);
    if (!len) snprintf(out, size, "none");
}

static ClientConnection *acc_client_by_live_rid(const uint32_t rid) {
    if (!rid) return NULL;
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].acct.live_rid == rid) return &g_server->clients[i];
    }
    return NULL;
}

// The account the connection leaves (a switch, a sign-out): its partial stats and presence, then
// a guest identity.
static void acc_live_leave_account(ClientConnection *client) {
    ServerAccount *a = &client->acct;
    server_events_forget_client(client->id); // the next account gets a fresh tempEggs session
    if (a->account_id) {
        acc_commit_partial(client);
        if (g_acc.brain) { // presence only: the seat (clientId) stays the connection's
            cJSON *leave = cJSON_CreateObject();
            cJSON_AddStringToObject(leave, "type", "player-leave");
            cJSON_AddStringToObject(leave, "lobbyId", g_acc.lobby_id);
            cJSON_AddNumberToObject(leave, "accountId", a->account_id);
            brain_post(leave, 0);
        }
    }
    a->account_id = 0;
    a->username[0] = 0;
    a->level = 0;
    a->clan[0] = 0;
    a->flags = 0;
    a->hack = 0;
    a->premium = 0;
    a->funds = 0;
    a->badge = -1;
    a->flag = -1;
    a->ranked_rank = 0;
    memset(a->titles_owned, 0, sizeof(a->titles_owned));
    a->skins_known = 0;
    a->skin_paint_count = 0;
    memset(a->skins_owned, 0, sizeof(a->skins_owned));
    a->has_stats = 0;
    memset(a->class_stats, 0, sizeof(a->class_stats));
    memset(a->pc_stats, 0, sizeof(a->pc_stats));
    a->central_verified = 0;
    a->auth_session = 0;
    a->committed = 1; // nothing of this round goes to whoever comes next
    acc_progress_clear(a);
    if (client->op_account) { // a config op is the account's: it goes with it
        client->op = 0;
        client->op_account = 0;
    }
}

// After a change: everything that follows the identity, the log line and the answer.
static void acc_live_settled(ClientConnection *client, const int seq, const unsigned old_rights, const int old_account, const char *via) {
    net_comp_lobby_sync(client);
    acc_enforce_skins(client); // the next spawn's cosmetics: what this account owns
    const unsigned lost = old_rights & ~acc_rights(client) & (NET_RIGHTS_DEV | NET_RIGHTS_HOST);
    const unsigned off = net_revoke_lost_cheats(client, lost != 0);
    acc_broadcast_info(client);
    acc_queue_push();
    const unsigned rights = acc_rights(client);
    char was[48], now[48];
    acc_rights_text(old_rights, was, sizeof(was));
    acc_rights_text(rights, now, sizeof(now));
    server_log("[rights] %s (id %d, %s): account %d -> %d (%s), rights %s -> %s%s", client->name, client->id, client->address, old_account,
               client->acct.account_id, via, was, now, off ? ", cheats off" : "");
    acc_send_rights(client, NET_ACCOUNT_RIGHTS_OK, seq, NULL);
    votekick_officer_joined(client); // a K.P.D officer signed in here: the lobby's open case
}

static void acc_live_refuse(ClientConnection *client, const int status, const int seq, const char *log_reason, const char *message) {
    server_log("[rights] %s (id %d, %s): sign-in %s (%s), nothing changed", client->name, client->id, client->address,
               status == NET_ACCOUNT_RIGHTS_BUSY ? "throttled" : status == NET_ACCOUNT_RIGHTS_UNAVAILABLE ? "not verifiable" : "refused",
               log_reason);
    acc_send_rights(client, status, seq, message);
}

static void acc_live_banned(ClientConnection *client, const char *message) {
    server_log("[rights] %s (id %d, %s): signed in to a banned account: kicked", client->name, client->id, client->address);
    acc_reject(client, message && message[0] ? message : "Banned", "004003");
}

// A verified account: applied to the connection (a refresh when it is the same one).
static void acc_live_apply(ClientConnection *client, const cJSON *account, const int seq, const char *via) {
    const cJSON *id = cJSON_GetObjectItem(account, "id");
    const int account_id = cJSON_IsNumber(id) ? id->valueint : 0;
    if (account_id <= 0) {
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, seq, "no account id", "Could not verify the account");
        return;
    }
    char username[32];
    acc_copy_field(username, sizeof(username), cJSON_GetStringValue(cJSON_GetObjectItem(account, "username")));
    if (acc_truthy(cJSON_GetObjectItem(account, "banned")) || acc_account_banned(account_id, username)) {
        const char *reason = cJSON_GetStringValue(cJSON_GetObjectItem(account, "ban_reason"));
        char message[96];
        snprintf(message, sizeof(message), "Banned%s%s", reason && reason[0] ? ": " : "", reason ? reason : "");
        acc_live_banned(client, message);
        return;
    }
    char vk_message[96];
    if (votekick_banned(account_id, NULL, vk_message, sizeof(vk_message))) { // voteKickBan holds the account
        acc_live_banned(client, vk_message);
        return;
    }
    const unsigned old_rights = acc_rights(client);
    const int old_account = client->acct.account_id;
    const int switched = old_account != account_id;
    if (switched) acc_live_leave_account(client);
    acc_apply_account(client, account); // (flags from the account: the old ones go)
    if (client->op_account) {
        client->op = 0;
        client->op_account = 0;
    }
    if (gs_is_op(&g_gs_config, client->acct.account_id, client->acct.username)) {
        client->op = 1;
        client->op_account = 1;
        client->acct.flags |= NET_PLAYER_INFO_DEV;
    }
    if (switched) {
        acc_kick_duplicates(client); // one connection per account: this one, as at join
        if (g_acc.brain) {
            cJSON *join = cJSON_CreateObject(); // presence (game_presence_join); the seat is already counted
            cJSON_AddStringToObject(join, "type", "player-join");
            cJSON_AddStringToObject(join, "lobbyId", g_acc.lobby_id);
            cJSON_AddNumberToObject(join, "accountId", client->acct.account_id);
            brain_post(join, 0);
        }
    }
    acc_guest_claim(client); // the guest's unclaimed rewards are zeroed by this login (v10.js:209787)
    acc_live_settled(client, seq, old_rights, old_account, via);
}

// GUEST: signed out in the menu. Never verified: dropping rights is always allowed.
static void acc_live_sign_out(ClientConnection *client, const int seq) {
    if (!client->acct.account_id && !client->op_account) {
        acc_send_rights(client, NET_ACCOUNT_RIGHTS_OK, seq, NULL); // a guest already
        return;
    }
    if (g_acc.brain && !g_gs_config.allow_guests) { // as a guest JOIN here
        server_log("[rights] %s (id %d, %s): signed out on a server without guests: kicked", client->name, client->id, client->address);
        acc_reject(client, "Guests are not allowed on this server", "004001");
        return;
    }
    const unsigned old_rights = acc_rights(client);
    const int old_account = client->acct.account_id;
    acc_live_leave_account(client);
    net_client_guest_name(client);
    acc_live_settled(client, seq, old_rights, old_account, "signed out");
}

void accounts_handle_live_auth(ClientConnection *client, const uint8_t *body, const uint16_t length) {
    if (!client || !body || length < 2) return; // kind + seq at least
    NetAccountAuthPacket req;
    memset(&req, 0, sizeof(req));
    memcpy(&req, body, length < sizeof(req) ? length : sizeof(req));
    req.name[sizeof(req.name) - 1] = 0;
    req.key[sizeof(req.key) - 1] = 0;
    ServerAccount *a = &client->acct;
    if (a->join_state != SERVER_JOIN_READY) {
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_BUSY, req.seq, "still joining", "Still joining");
        return;
    }
    if (a->live_rid) {
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_BUSY, req.seq, "another one is running", "A sign-in is already being verified");
        return;
    }
    if (g_rk.active) { // the roster is fixed (isFromQueue): no switch, and a sign-out would abandon the match
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, req.seq, "ranked match", "Can't switch accounts in a ranked match");
        return;
    }
    if (req.kind == NET_ACCOUNT_AUTH_GUEST) {
        acc_live_sign_out(client, req.seq);
        return;
    }
    if (req.kind != NET_ACCOUNT_AUTH_SESSION && req.kind != NET_ACCOUNT_AUTH_HAS_JOINED) {
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, req.seq, "unknown kind", "Unknown sign-in");
        return;
    }
    if (a->live_window_at <= 0.0f || g_server->now - a->live_window_at >= ACC_LIVE_WINDOW) {
        a->live_window_at = g_server->now > 0.0f ? g_server->now : 0.001f;
        a->live_attempts = 0;
    }
    if (a->live_attempts >= ACC_LIVE_MAX) {
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_BUSY, req.seq, "rate limit", "Too many sign-in attempts, try again later");
        return;
    }
    a->live_attempts++;

    uint32_t rid = 0;
    if (req.kind == NET_ACCOUNT_AUTH_SESSION) {
        if (!g_acc.brain || !brain_linked()) {
            acc_live_refuse(client, NET_ACCOUNT_RIGHTS_UNAVAILABLE, req.seq, "no coordinator link", "Account service unavailable");
            return;
        }
        if (!req.key[0]) {
            acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, req.seq, "empty token", "Could not verify the account");
            return;
        }
        cJSON *frame = cJSON_CreateObject();
        rid = brain_next_rid();
        cJSON_AddStringToObject(frame, "type", "auth");
        acc_flavor_tag(frame);
        cJSON_AddNumberToObject(frame, "rid", rid);
        cJSON_AddStringToObject(frame, "token", req.key);
        brain_post(frame, 0);
    } else {
        if (!g_gs_config.online_mode) {
            acc_live_refuse(client, NET_ACCOUNT_RIGHTS_UNAVAILABLE, req.seq, "not online_mode", "This server does not verify accounts");
            return;
        }
        const size_t prefix = strlen(AUTH_JOIN_KEY_PREFIX);
        char username[32];
        acc_copy_field(username, sizeof(username), req.name);
        if (strncmp(req.key, AUTH_JOIN_KEY_PREFIX, prefix) || !kn_auth_is_hex(req.key + prefix, AUTH_JOIN_NONCE_LEN) || !username[0]) {
            acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, req.seq, "malformed hasJoined", "Could not verify the account");
            return;
        }
        char hash[AUTH_SERVER_HASH_LEN + 1];
        kn_server_hash(g_acc.server_nonce, "", req.key + prefix, hash);
        snprintf(a->live_username, sizeof(a->live_username), "%s", username);
        if (brain_linked()) {
            cJSON *frame = cJSON_CreateObject();
            rid = brain_next_rid();
            cJSON_AddStringToObject(frame, "type", "auth");
            acc_flavor_tag(frame);
            cJSON_AddNumberToObject(frame, "rid", rid);
            cJSON *hj = cJSON_AddObjectToObject(frame, "hasJoined");
            cJSON_AddStringToObject(hj, "username", username);
            cJSON_AddStringToObject(hj, "serverHash", hash);
            cJSON_AddStringToObject(hj, "ip", client->address);
            brain_post(frame, 0);
        } else {
            rid = 0x80000000u | ++g_acc.next_central_rid; // never collides with brain rids
            if (central_auth_has_joined(g_gs_config.auth_url, rid, username, hash, client->address)) {
                acc_live_refuse(client, NET_ACCOUNT_RIGHTS_UNAVAILABLE, req.seq, "authentication servers are down", "Account service unavailable");
                return;
            }
        }
    }
    a->live_rid = rid;
    a->live_seq = req.seq;
    a->live_kind = req.kind;
    a->live_deadline = g_server->now + ACC_LIVE_TIMEOUT;
    server_log("[rights] %s (id %d, %s): verifying a %s sign-in", client->name, client->id, client->address,
               req.kind == NET_ACCOUNT_AUTH_SESSION ? "session token" : "hasJoined");
}

// auth-reply of a live sign-in (brain token auth or hasJoined through the coordinator); 0 = not one
static int acc_live_brain_reply(const cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    ClientConnection *client = cJSON_IsNumber(rid) ? acc_client_by_live_rid((uint32_t) rid->valuedouble) : NULL;
    if (!client) return 0;
    const int seq = client->acct.live_seq;
    const int kind = client->acct.live_kind;
    client->acct.live_rid = 0;
    const cJSON *account = cJSON_GetObjectItem(frame, "account");
    if (!cJSON_IsTrue(cJSON_GetObjectItem(frame, "ok")) || !cJSON_IsObject(account)) {
        const char *err = cJSON_GetStringValue(cJSON_GetObjectItem(frame, "err"));
        if (err && !strncasecmp(err, "Banned", 6)) {
            acc_live_banned(client, err);
            return 1;
        }
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_REFUSED, seq, err && err[0] ? err : "invalid session", "Could not verify the account");
        return 1;
    }
    acc_live_apply(client, account, seq, kind == NET_ACCOUNT_AUTH_HAS_JOINED ? "hasJoined via the coordinator" : "session token");
    return 1;
}

// central hasJoined of a live sign-in (standalone online_mode); 0 = not one
static int acc_live_central_reply(const CentralAuthResult *r) {
    ClientConnection *client = acc_client_by_live_rid(r->rid);
    if (!client) return 0;
    const int seq = client->acct.live_seq;
    client->acct.live_rid = 0;
    if (r->status != 1) {
        acc_live_refuse(client, r->status == 0 ? NET_ACCOUNT_RIGHTS_REFUSED : NET_ACCOUNT_RIGHTS_UNAVAILABLE, seq, r->error,
                        r->status == 0 ? "Could not verify the account" : "Account service unavailable");
        return 1;
    }
    cJSON *account = acc_central_account(r, client->acct.live_username);
    acc_live_apply(client, account, seq, "hasJoined via central auth");
    if (client->acct.account_id > 0 && client->acct.join_state == SERVER_JOIN_READY) client->acct.central_verified = 1;
    cJSON_Delete(account);
    return 1;
}

static void acc_live_fail_pending(const char *why) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (!client->acct.live_rid) continue;
        client->acct.live_rid = 0;
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_UNAVAILABLE, client->acct.live_seq, why, "Account service unavailable");
    }
}

static void acc_live_tick(const float now) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (!client->acct.live_rid || now < client->acct.live_deadline) continue;
        client->acct.live_rid = 0; // a late answer finds nobody
        acc_live_refuse(client, NET_ACCOUNT_RIGHTS_UNAVAILABLE, client->acct.live_seq, "timed out", "Account service unavailable");
    }
}

// ------------------------------------------------------------------ hosted custom games

static void acc_revert_custom(const char *why) {
    if (!g_acc.custom) return;
    server_log("[brain] custom game over (%s): back to the public rotation", why);
    if (g_rk.active && !g_rk.ended) acc_ranked_send_result(); // everyone left: the match still closes once
    g_rk.active = 0;
    g_server->game.is_ranked = 0;
    g_acc.custom = 0;
    g_acc.host_account_id = 0;
    g_acc.host_guest[0] = 0;
    g_acc.published_map[0] = 0;
    g_acc.published_creator[0] = 0;
    g_acc.webhook[0] = 0;
    memset(g_clan_war_claimed, 0, sizeof(g_clan_war_claimed));
    g_acc.kr_rewards = 0;
    g_acc.default_setts = 0;
    accounts_configure_public(&g_server->game, g_acc.cli_map);
    net_change_map(-1, -1);
}

// brain "host": v3.1.1 custom config (maps, modes, server-config varNs).
static void acc_host_reply_error(const cJSON *frame, const char *err) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    cJSON *reply = cJSON_CreateObject();
    cJSON_AddStringToObject(reply, "type", "host-reply");
    if (cJSON_IsNumber(rid)) cJSON_AddNumberToObject(reply, "rid", rid->valuedouble);
    cJSON_AddBoolToObject(reply, "ok", 0);
    cJSON_AddStringToObject(reply, "err", err);
    brain_post(reply, 0);
}

// config.customMap / config.mapName: a map this server has (its own list, then a catalogue
// entry with exactly that name or key), else NULL = a published map to fetch.
static const cJSON *acc_local_custom_map(const char *name) {
    const cJSON *json = acc_public_map_by_name(name);
    if (json) return json;
    for (size_t i = 0; i < map_catalog_count(); i++) {
        const MapCatalogEntry *e = map_catalog_at(i);
        if (e && ((e->name && !strcasecmp(e->name, name)) || (e->key && !strcasecmp(e->key, name)))) return map_catalog_json(i);
    }
    const int renamed = map_catalog_index_of_old_key(name); // an older client's "v3_burg" / "old_burg"
    return renamed >= 0 ? map_catalog_json((size_t) renamed) : NULL;
}

static void acc_host_apply(const cJSON *frame, const cJSON *custom_map);

// A host config's community map: customMap (or mapName) as a name, or "published:<creator>/<name>"
// (published_maps.h); the creator also from config.mapCreator. Returns name ("" none) and fills
// creator ("" any).
static const char *acc_custom_map_name(const cJSON *config, char *name, const size_t name_size, char *creator, const size_t creator_size) {
    const char *custom = acc_str(cJSON_GetObjectItem(config, "customMap"), acc_str(cJSON_GetObjectItem(config, "mapName"), ""));
    creator[0] = 0;
    if (!published_map_parse(custom, name, name_size, creator, creator_size)) {
        snprintf(name, name_size, "%s", custom);
        snprintf(creator, creator_size, "%s", acc_str(cJSON_GetObjectItem(config, "mapCreator"), ""));
    }
    return name;
}

static void acc_handle_host(const cJSON *frame) {
    const cJSON *config = cJSON_GetObjectItem(frame, "config");
    const char *err = NULL;
    if (!g_gs_config.custom_games) err = "custom games are disabled on this server";
    else if (g_acc.draining) err = "server is draining";
    else if (g_acc.custom || g_acc.pending_host) err = "already hosting a custom game";
    else if (acc_player_count() > 0) err = "lobby is not empty";
    if (err) {
        acc_host_reply_error(frame, err);
        return;
    }

    // v3.1.1 hosting a community map (playMap / Host Game "customMap"): a catalogue map, else a
    // published one by name (and its creator: "published:<creator>/<name>", or config.mapCreator)
    char name[96], creator[64];
    const char *custom = acc_custom_map_name(config, name, sizeof(name), creator, sizeof(creator));
    if (custom && custom[0]) {
        const cJSON *local = creator[0] ? NULL : acc_local_custom_map(custom);
        if (!local) local = published_map_cached(custom, creator); // fetched and checked before
        if (!local) {
            g_acc.pending_rid = brain_next_rid();
            if (brain_fetch_map(g_acc.pending_rid, custom, creator)) {
                acc_host_reply_error(frame, "cannot fetch the map");
                return;
            }
            g_acc.pending_host = cJSON_Duplicate(frame, 1);
            return; // acc_handle_map_data finishes it
        }
        acc_host_apply(frame, local);
        return;
    }
    // v10's Raw Game Data (createPrivateRoom's rawMapData, deob-10.0.7.js:204712; the field is on the Custom host window
    // without a community map, :219951): the pasted game is the one hosted. Here it passes the published maps' checks
    // first (published_map_verify: v10 prepareGame + validateMap with a creator's limits).
    const char *raw = acc_str(cJSON_GetObjectItem(config, "rawMapData"), "");
    if (raw[0]) {
        cJSON *map = cJSON_Parse(raw);
        const char *invalid = cJSON_IsObject(map) ? published_map_verify(map) : "Invalid Map";
        if (invalid) {
            server_log_error("[brain] raw game data for a hosted game rejected: %s", invalid);
            acc_host_reply_error(frame, invalid);
            cJSON_Delete(map);
            return;
        }
        cJSON *previous = g_acc.hosted_map;
        g_acc.hosted_map = map;
        acc_host_apply(frame, map);
        cJSON_Delete(previous); // only referenced by a reverted game (the current one is map)
        return;
    }
    acc_host_apply(frame, NULL);
}

// /api/map-data answer for the pending "host".
static void acc_handle_map_data(cJSON *frame) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    if (!g_acc.pending_host || !cJSON_IsNumber(rid) || (uint32_t) rid->valuedouble != g_acc.pending_rid) return;
    cJSON *pending = g_acc.pending_host;
    g_acc.pending_host = NULL;
    char name[96], creator[64];
    acc_custom_map_name(cJSON_GetObjectItem(pending, "config"), name, sizeof(name), creator, sizeof(creator));
    cJSON *map = cJSON_IsTrue(cJSON_GetObjectItem(frame, "ok")) ? cJSON_DetachItemFromObject(frame, "map") : NULL;
    // the brain's map_id (v10.0.3 customMapData.id: KrunkScript giveSkin's maps, ks_server_round_init); none for a cached copy
    const cJSON *map_id = cJSON_GetObjectItem(frame, "id");
    published_map_note_id(name, map && cJSON_IsNumber(map_id) ? map_id->valueint : 0);
    if (!map) {
        const char *err = acc_str(cJSON_GetObjectItem(frame, "err"), "map not found");
        // the brain could not answer (not a 404): the copy cached when it last passed
        map = strcmp(err, "map not found") ? published_map_cache_read(name, creator) : NULL;
        if (map && !published_map_verify(map)) {
            server_log_error("[brain] published map '%s' for a hosted game: %s; playing the cached copy", name, err);
        } else {
            cJSON_Delete(map);
            server_log_error("[brain] published map '%s' for a hosted game: %s", name, err);
            acc_host_reply_error(pending, err);
            cJSON_Delete(pending);
            return;
        }
    } else {
        // v7.1.4 / v10 game.prepareGame + customGameConfig.validateMap with a creator's limits
        // (published_map_verify), then the copy is cached for a brain that cannot answer later
        const char *invalid = published_map_verify(map);
        if (invalid) {
            server_log_error("[brain] published map for a hosted game rejected: %s", invalid);
            acc_host_reply_error(pending, invalid);
            cJSON_Delete(pending);
            cJSON_Delete(map);
            return;
        }
        published_map_cache_store(name, creator, map);
    }
    if (acc_player_count() > 0 || g_acc.custom || g_acc.draining) { // the lobby changed meanwhile
        acc_host_reply_error(pending, "lobby is not empty");
        cJSON_Delete(map);
    } else {
        cJSON *previous = g_acc.hosted_map;
        g_acc.hosted_map = map;
        acc_host_apply(pending, map);
        cJSON_Delete(previous); // only referenced by a reverted game (the current one is map)
    }
    cJSON_Delete(pending);
}

static void acc_host_apply(const cJSON *frame, const cJSON *custom_map) {
    const cJSON *rid = cJSON_GetObjectItem(frame, "rid");
    const cJSON *config = cJSON_GetObjectItem(frame, "config");
    cJSON *reply = cJSON_CreateObject();
    cJSON_AddStringToObject(reply, "type", "host-reply");
    if (cJSON_IsNumber(rid)) cJSON_AddNumberToObject(reply, "rid", rid->valuedouble);

    // WP-E: the request is a v7 host config: "override" picks the host type (config.hostTypes);
    // every round then runs setupGameConfig(override, map config + request) -> applyConfig(cfg, 3)
    // (game_apply_map_config). The setup below only decides the forced maps / modes.
    cJSON *request = cJSON_IsObject(config) ? cJSON_Duplicate(config, 1) : cJSON_CreateObject();
    const cJSON *override = cJSON_GetObjectItem(config, "override");
    const int ranked = cJSON_IsTrue(cJSON_GetObjectItem(config, "ranked"));
    // ranked (doc/backend.md 6.5): v7's ranked match is a comp lobby, config.hostTypes[1]
    const int host_index = ranked ? GAME_HOST_COMP
                         : cJSON_IsNumber(override) && override->valueint >= 0 && override->valueint < GAME_HOST_TYPE_COUNT ? override->valueint : GAME_HOST_CUSTOM;

    if (ranked && request) {
        // the roster is the lobby: tmSize = team size - 1 (comp minPlayers / maxPlayers = 2 x
        // (tmSize + 1) + specSlots, so everyone must be in before the countdown, v3.1.1 needAll),
        // no spectator slots (ranked.spectate), the overDat's map / mode replaced by the queue's
        const cJSON *team_size = cJSON_GetObjectItem(config, "teamSize");
        int size = cJSON_IsNumber(team_size) && team_size->valueint > 0 ? team_size->valueint : RANKED_TEAM_SIZE;
        if (size > 4) size = 4; // tmSize options 1v1..4v4
        const char *const replaced[] = {"tmSize", "specSlots", "allowSpect", "override", "maxPlayers", "minPlayers"};
        for (size_t i = 0; i < sizeof(replaced) / sizeof(replaced[0]); i++) cJSON_DeleteItemFromObjectCaseSensitive(request, replaced[i]);
        cJSON_AddNumberToObject(request, "tmSize", size - 1);
        cJSON_AddNumberToObject(request, "specSlots", 0);
        cJSON_AddBoolToObject(request, "allowSpect", 0);
        cJSON_AddNumberToObject(request, "override", GAME_HOST_COMP);
    }
    // v10 Force Default Settings (game_config_default_setts): the host's Game Settings / Advanced rows are dropped
    // here too, so round 1 and the mode list come from the map's own config, as every later round does
    const int default_setts = !ranked && host_index != GAME_HOST_COMP && game_config_default_setts(config);
    const cJSON *map_config = custom_map ? cJSON_GetObjectItem(custom_map, "config") : NULL;
    if (default_setts && request) {
        cJSON *kept = game_config_without_host_settings(request);
        cJSON_Delete(request);
        request = kept;
    }
    // Comp (ranked), Zombies and Raid hosts: setupGameConfig's overDat / forceDat / allowedDat
    cJSON *forced = ranked || host_index == GAME_HOST_ZOMBIES || host_index == GAME_HOST_RAID ? game_config_setup(host_index, request, NULL, ranked) : NULL;
    GameConfig game_config = *flavor_default_game_config(); // base: g_default_game_config
    // round 1 before its map loads; numbers clamped by the host's account type (v10 applyConfig(config, accType),
    // deob-10.0.7.js:191282: the brain's hostAccType, game_config_host_clamp)
    game_config_read(&game_config, forced ? forced : request, game_config_host_clamp(request), host_index);

    // maps: Krunker mapIndexes (the Host Game window's official maps, host_flow_ui.c), or names (this
    // server's own maps first: custom dirs / the command line map), else the public rotation
    const cJSON *chosen[GS_MAX_LIST];
    size_t map_count = 0;
    cJSON *map_names = cJSON_Duplicate(cJSON_GetObjectItem(forced ? forced : config, "maps"), 1);
    const cJSON *single_map = cJSON_GetObjectItem(config, "map");
    if (!cJSON_IsArray(map_names) && cJSON_IsString(single_map)) {
        cJSON_Delete(map_names);
        map_names = cJSON_CreateArray();
        cJSON_AddItemToArray(map_names, cJSON_CreateString(single_map->valuestring));
    }
    const cJSON *entry;
    cJSON_ArrayForEach(entry, map_names) {
        if (map_count >= GS_MAX_LIST) break;
        const cJSON *json = NULL;
        if (cJSON_IsString(entry)) json = acc_public_map_by_name(entry->valuestring);
        if (!json && cJSON_IsNumber(entry)) json = map_catalog_official_json(entry->valueint);
        if (!json && cJSON_IsString(entry)) {
            const int index = map_catalog_find(entry->valuestring);
            json = index >= 0 ? map_catalog_json((size_t) index) : NULL;
        }
        if (json) chosen[map_count++] = json;
    }
    cJSON_Delete(map_names);
    if (custom_map) {
        chosen[0] = custom_map;
        map_count = 1;
    }
    const cJSON **maps = NULL;
    if (map_count) {
        maps = calloc(map_count, sizeof(cJSON *));
        if (maps) memcpy(maps, chosen, map_count * sizeof(cJSON *));
        else map_count = 0;
    } else if (g_server->game.map_count) {
        // Keep custom maps if any; if all slots are catalogue maps, pass NULL/0 so game_configure()
        // preserves lazy on-demand loading without materializing the full rotation.
        int has_custom = 0;
        for (size_t i = 0; i < g_server->game.map_count; i++) {
            if (game_map_catalog_id(&g_server->game, i) < 0) has_custom = 1;
        }
        if (has_custom) {
            for (size_t i = 0; i < g_server->game.map_count && map_count < GS_MAX_LIST; i++) {
                const cJSON *m = g_server->game.maps ? g_server->game.maps[i] : NULL;
                if (!m) {
                    const int cat_id = game_map_catalog_id(&g_server->game, i);
                    if (cat_id >= 0) m = map_catalog_json((size_t) cat_id);
                }
                if (m) chosen[map_count++] = m;
            }
            maps = map_count ? calloc(map_count, sizeof(cJSON *)) : NULL;
            if (maps) memcpy(maps, chosen, map_count * sizeof(cJSON *));
            else map_count = 0;
        }
    }

    int *modes = NULL;
    size_t mode_count = 0;
    cJSON *mode_list = cJSON_Duplicate(cJSON_GetObjectItem(forced ? forced : default_setts ? map_config : config, "modes"), 1);
    const cJSON *single_mode = default_setts ? NULL : cJSON_GetObjectItem(config, "mode");
    if (!cJSON_GetArraySize(mode_list) && cJSON_IsNumber(single_mode)) {
        cJSON_Delete(mode_list);
        mode_list = cJSON_CreateArray();
        cJSON_AddItemToArray(mode_list, cJSON_CreateNumber(single_mode->valueint));
    }
    if (cJSON_GetArraySize(mode_list) > 0) {
        modes = calloc((size_t) cJSON_GetArraySize(mode_list), sizeof(int));
        cJSON_ArrayForEach(entry, mode_list) {
            const int id = cJSON_IsNumber(entry) ? entry->valueint : cJSON_IsString(entry) ? mode_find(entry->valuestring) : -1;
            if (modes && mode_config(id) && (mode_hostable(id) || forced)) modes[mode_count++] = id;
        }
        if (!mode_count) {
            free(modes);
            modes = NULL;
        }
    }
    cJSON_Delete(mode_list);
    if (ranked && !mode_count) {
        modes = calloc(1, sizeof(int));
        if (modes) modes[mode_count++] = MODE_ID_POINT; // the comp host's overDat modes [2]: Hardpoint
    }
    if (default_setts && !mode_count) {
        // a map config with no modes: Free for All, as v10's preset of such a map ticks it (autoHostMap's
        // `modes.length || modes.push(0)`, deob-10.0.7.js:225364; the host window's mode 0, :219976)
        modes = calloc(1, sizeof(int));
        if (modes) modes[mode_count++] = MODE_ID_FFA;
    }

    g_acc.custom = 1;
    memset(g_clan_war_claimed, 0, sizeof(g_clan_war_claimed)); // a new clan war: the sides are open again
    g_acc.custom_since = g_server->now;
    // WP6: a hosted published map is v7's customMap: GAME.STORAGE, Save / Load Data and (host option krRewards,
    // customGameConfig.js:438-445) KR rewards use its name. v10 game.defaultSetts = !!cfg.defaultSetts
    // (deob-10.0.7.js:229449) gates the storage (storageUpdt / getStoragePlayer :192068, :192221; Save Data :165647,
    // Load Data :165813), so a host that turns Force Default Settings off gets none (ks_storage.c storage_map).
    g_acc.default_setts = default_setts;
    char published[96] = "", published_creator[64];
    if (custom_map) acc_custom_map_name(config, published, sizeof(published), published_creator, sizeof(published_creator));
    snprintf(g_acc.published_map, sizeof(g_acc.published_map), "%s", published); // the bare name (storage key)
    snprintf(g_acc.published_creator, sizeof(g_acc.published_creator), "%s", custom_map ? published_creator : "");
    g_acc.kr_rewards = g_acc.published_map[0] && cJSON_IsTrue(cJSON_GetObjectItem(config, "krRewards"));
    // v10 applyConfig (deob-10.0.3.js:216122-216129): a comp game (host type 1, ranked too) keeps a non-empty
    // webhook, any other game none; the match_end goes there at each match end (acc_post_webhook). Longer than
    // the option's input (200): none.
    const char *webhook = host_index == GAME_HOST_COMP ? cJSON_GetStringValue(cJSON_GetObjectItem(config, "webhook")) : NULL;
    snprintf(g_acc.webhook, sizeof(g_acc.webhook), "%s", webhook && strlen(webhook) <= COMP_WEBHOOK_URL_MAX ? webhook : "");
    g_acc.webhook_posted = 0;
    g_acc.custom_had_players = 0;
    g_acc.host_transfers = 0;
    // v10.0.3's Transfer Host on Leave (serverConfig transferHostOnLeave, Hosting, hostTypes 0 and 1, default on:
    // deob-10.0.3.js:19992-19998), read from the request as krRewards and webhook are (game_config.c validates it)
    const cJSON *on_leave = cJSON_GetObjectItem(config, "transferHostOnLeave");
    g_acc.transfer_on_leave = !(cJSON_IsFalse(on_leave) || (cJSON_IsNumber(on_leave) && on_leave->valuedouble == 0.0));
    const cJSON *host_id = cJSON_GetObjectItem(frame, "hostAccountId");
    g_acc.host_account_id = cJSON_IsNumber(host_id) ? host_id->valueint : 0;
    snprintf(g_acc.host_guest, sizeof(g_acc.host_guest), "%s", acc_str(cJSON_GetObjectItem(frame, "hostGuestId"), ""));
    snprintf(g_acc.host_name, sizeof(g_acc.host_name), "%s", acc_str(cJSON_GetObjectItem(frame, "hostName"), ""));

    if (ranked) acc_ranked_setup(config);
    game_configure(&g_server->game, &game_config, maps, map_count, modes, mode_count, NULL, 0, NULL, 0);
    g_server->game.is_ranked = (unsigned char) g_rk.active; // v10 game.isRanked: the ruleset's ranked rules (ruleset.h)
    game_config_host(&g_server->game, request, host_index); // WP-E: every round's map config + this request
    cJSON_Delete(request);
    cJSON_Delete(forced);
    net_change_map(0, 0);
    server_log("[brain] hosting a custom game for %s (account %d): %zu map(s), %zu mode(s), %d players", g_acc.host_name[0] ? g_acc.host_name : "?",
               g_acc.host_account_id, g_server->game.map_count, g_server->game.mode_count, g_server->config.max_players);

    cJSON_AddBoolToObject(reply, "ok", 1);
    cJSON_AddStringToObject(reply, "lobbyId", g_acc.lobby_id);
    brain_post(reply, 0);
    acc_push_lobby_now();
}

// The first player in the lobby with an account or a guest id: the next host (v10: a guest can host).
static ClientConnection *acc_next_host(void) {
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (client->acct.join_state == SERVER_JOIN_READY && (client->acct.account_id > 0 || client->acct.guest_id[0])) return client;
    }
    return NULL;
}

// v10.0.3 config.hostTransferLimit (deob-10.0.3.js:22620): a game's host passes at most 5 times (game.hostTransfers,
// 215732; "This server exceeded Host Transfer limit"). Past it the game goes on without a host (inferred: the official
// server's code is not in the bundle; a hostless game is what uh(null) shows the client, 256716-256717).
#define ACC_HOST_TRANSFER_LIMIT 5

// `next` hosts from now on: the host left (leaving 1) or handed the game over from the player list (leaving 0). The
// custom host's rights and cheats follow accounts_is_custom_host; the player list's star and the rights are sent to
// everyone and to `next`. The lines are v10.0.3's on a host change: "You are now Host!" to the new host, "Host
// Transfered to {0}" to everyone else (deob-10.0.3.js:256720-256727). Past the limit a manual transfer is refused (the
// host stays) and a leaving host leaves the game without one. Returns 1 when `next` hosts.
static int acc_transfer_host(ClientConnection *next, const int leaving) {
    if (g_acc.host_transfers >= ACC_HOST_TRANSFER_LIMIT) {
        server_log("[brain] custom game: the host transfer limit (%d) is reached%s", ACC_HOST_TRANSFER_LIMIT,
                   leaving ? ": no host from now on" : ": the host stays");
        if (leaving) {
            g_acc.host_account_id = 0;
            g_acc.host_guest[0] = 0;
            g_acc.host_name[0] = 0;
        }
        net_broadcast_chat(NULL, "This server exceeded Host Transfer limit");
        return 0;
    }
    g_acc.host_transfers++;
    server_log("[brain] custom game: %s, %s (account %d) hosts now (transfer %d of %d)", leaving ? "the host left" : "the host handed over",
               next->name, next->acct.account_id, g_acc.host_transfers, ACC_HOST_TRANSFER_LIMIT);
    g_acc.host_account_id = next->acct.account_id;
    snprintf(g_acc.host_guest, sizeof(g_acc.host_guest), "%s", next->acct.account_id > 0 ? "" : next->acct.guest_id);
    snprintf(g_acc.host_name, sizeof(g_acc.host_name), "%s", next->name);
    char message[SERVER_PLAYER_NAME_MAX + 32];
    snprintf(message, sizeof(message), "Host Transfered to %s", next->name);
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *c = &g_server->clients[i];
        if (c->acct.join_state != SERVER_JOIN_READY) continue;
        acc_chat_to(c, c == next ? "You are now Host!" : message);
    }
    acc_broadcast_info(next);
    accounts_push_rights(next);
    return 1;
}

// v10.0.3 ADMIN_ACTIONS 8, the player list's Transfer Host (shown to the host only, deob-10.0.3.js:254169; sent with
// the target's id, 254059-254071): the custom game's host hands it to another player here who could host (signed in,
// or a guest: acc_next_host's rule). 1 when the target hosts now.
int accounts_transfer_host_to(ClientConnection *host, ClientConnection *target) {
    if (!g_acc.custom || !host || !target || host == target || !accounts_is_custom_host(host)) return 0;
    if (target->acct.join_state != SERVER_JOIN_READY || (target->acct.account_id <= 0 && !target->acct.guest_id[0])) return 0;
    return acc_transfer_host(target, 0);
}

// Tests only (server/tests/votekick_test.c): `host`'s connection hosts a custom game here, as the brain's "host" frame
// makes it, without a brain or a rotation change, with that transferHostOnLeave. The transfer count starts at 0.
void accounts_host_for_test(ClientConnection *host, const int transfer_on_leave) {
    if (!host) return;
    g_acc.transfer_on_leave = transfer_on_leave;
    g_acc.custom = 1;
    g_acc.custom_since = g_server->now;
    g_acc.custom_had_players = 1;
    g_acc.host_transfers = 0;
    g_acc.host_account_id = host->acct.account_id;
    snprintf(g_acc.host_guest, sizeof(g_acc.host_guest), "%s", host->acct.account_id > 0 ? "" : host->acct.guest_id);
    snprintf(g_acc.host_name, sizeof(g_acc.host_name), "%s", host->name);
}

static void acc_tick_custom(void) {
    if (!g_acc.custom) return;
    const int players = acc_player_count();
    if (players) g_acc.custom_had_players = 1;

    if ((g_acc.host_account_id || g_acc.host_guest[0]) && g_acc.custom_had_players) {
        int host_present = 0;
        for (size_t i = 0; i < g_server->client_count; i++) host_present |= accounts_is_custom_host(&g_server->clients[i]);
        if (!host_present) {
            // v10.0.3's Transfer Host on Leave (transferHostOnLeave, default on, deob-10.0.3.js:19992-19998): on, two or
            // more players still in the lobby, the next signed-in or guest one hosts; off (the pre-setting rule, v3.1.1
            // gameserver.ts) or too few players, the game ends
            ClientConnection *next = g_acc.transfer_on_leave && players >= 2 ? acc_next_host() : NULL;
            if (!next) {
                net_broadcast_chat(NULL, "Host ended game"); // gameserver.ts HOST_ENDED_MESSAGE
                acc_revert_custom("host left");
                return;
            }
            acc_transfer_host(next, 1);
        }
    }
    if (!players && (g_acc.custom_had_players || g_server->now - g_acc.custom_since > ACC_HOST_IDLE_REVERT)) acc_revert_custom("lobby empty");
}

// Tests only: one custom-game tick (the host leaving), which accounts_tick runs only with a brain link
void accounts_tick_custom_for_test(void) { acc_tick_custom(); }

// v10 game.host (game_config_set_host): the uid of the custom game's host (accounts_is_custom_host, the first such
// connection), every tick, so a transfer, the host's sign-in / sign-out and the lobby going public reach the game
// (pickSimon, KrunkScript CONFIG.getHost). None outside a custom game, or while its host is not connected.
static void acc_sync_game_host(void) {
    int host = -1;
    for (size_t i = 0; g_acc.custom && host < 0 && i < g_server->client_count; i++) {
        if (accounts_is_custom_host(&g_server->clients[i])) host = g_server->clients[i].id;
    }
    game_config_set_host(&g_server->game, host);
}

// ------------------------------------------------------------------ brain events

// NET_EXT_KN_STRIKE_ROUND (Krunker Strike): the round's XP for the player's round end (strike_hud.c)
static void acc_send_strike_round(ClientConnection *client, const double xp, const double gained) {
    NetStrikeRoundPacket r;
    memset(&r, 0, sizeof(r));
    r.xp = (int32_t) xp;
    r.xp_gained = (int32_t) gained;
    uint8_t buf[NET_EXT_HEADER_SIZE + sizeof(r)];
    const uint16_t n = net_ext_pack(buf, sizeof(buf), NET_EXT_KN_STRIKE_ROUND, &r, sizeof(r));
    if (n) net_send_packet(client->fd, NET_PACKET_EXT, buf, n);
}

static void acc_handle_commit_reply(const cJSON *frame) {
    const cJSON *result;
    cJSON_ArrayForEach(result, cJSON_GetObjectItem(frame, "results")) {
        const cJSON *id = cJSON_GetObjectItem(result, "accountId");
        if (!cJSON_IsNumber(id)) continue;
        if (!cJSON_IsTrue(cJSON_GetObjectItem(result, "ok"))) {
            const char *err = cJSON_GetStringValue(cJSON_GetObjectItem(result, "err"));
            server_log_error("[stats] commit for account %d failed: %s", id->valueint, err ? err : "?");
            continue;
        }
        for (size_t i = 0; i < g_server->client_count; i++) {
            ClientConnection *client = &g_server->clients[i];
            if (client->acct.account_id != id->valueint) continue;
            const cJSON *level = cJSON_GetObjectItem(result, "level");
            const cJSON *funds = cJSON_GetObjectItem(result, "funds");
            const int old_level = client->acct.level;
            if (cJSON_IsNumber(level)) client->acct.level = level->valueint;
            if (cJSON_IsNumber(funds)) client->acct.funds = funds->valueint;
            const cJSON *xp = cJSON_GetObjectItem(result, "xp"), *gained = cJSON_GetObjectItem(result, "xpGained");
            if (flavor_get() == FLAVOR_STRIKE && cJSON_IsNumber(xp) && cJSON_IsNumber(gained)) acc_send_strike_round(client, xp->valuedouble, gained->valuedouble);
            if (client->acct.level != old_level) acc_broadcast_info(client);
        }
    }
}

static void acc_handle_drain(const cJSON *frame) {
    const char *reason = cJSON_GetStringValue(cJSON_GetObjectItem(frame, "reason"));
    if (g_acc.draining) return;
    g_acc.draining = 1;
    server_log("[brain] drain requested (%s): finishing the round, refusing new players", reason ? reason : "-");
    net_broadcast_chat(NULL, "Server is restarting after this round");
    acc_push_lobby_now();
}

void accounts_begin_drain(const char *why) {
    if (g_acc.draining) return;
    g_acc.draining = 1;
    const char *reason = server_shutdown_reason(); // "update" during a deploy (server_cli.h)
    server_log("Draining (%s%s%s): refusing new players, finishing the round", why ? why : "-", reason[0] ? ", reason " : "", reason);
    net_broadcast_chat(NULL, server_shutdown_notice());
    if (brain_linked()) { // the coordinator stops offering this lobby at once
        cJSON *drain = cJSON_CreateObject();
        cJSON_AddStringToObject(drain, "type", "drain");
        cJSON_AddStringToObject(drain, "reason", reason[0] ? reason : why ? why : "shutdown");
        brain_post(drain, 0);
    }
    acc_push_lobby_now();
}

int accounts_drained(void) {
    return !acc_player_count() || g_acc.round_end_seen;
}

static void acc_handle_frame(cJSON *frame) {
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(frame, "type"));
    if (!type) return;
    if (!strcmp(type, "auth-reply")) acc_handle_auth_reply(frame);
    else if (!strcmp(type, "commit-reply")) acc_handle_commit_reply(frame);
    else if (!strcmp(type, "host")) acc_handle_host(frame);
    else if (!strcmp(type, "drain")) acc_handle_drain(frame);
    else if (!strcmp(type, "rcon")) rcon_handle_brain_frame(frame);
    else if (!strcmp(type, "ranked-result-reply")) acc_handle_ranked_reply(frame);
    else if (!strcmp(type, "ranked-notice")) net_broadcast_ranked_notice(acc_str(cJSON_GetObjectItem(frame, "name"), ""), acc_str(cJSON_GetObjectItem(frame, "template"), "")); // a queue's line
    else if (!strcmp(type, "map-data")) acc_handle_map_data(frame);
    else if (!strcmp(type, "bot-banter-reply")) bot_banter_on_brain_frame(frame); // bot chat (server/src/bot_banter.c)
    else if (!strcmp(type, "game-events")) acc_kill_events_set(cJSON_GetObjectItem(frame, "events")); // ongoingEvents changed
    else if (!strcmp(type, "captcha-r")) game_captcha_on_brain_frame(frame); // the in-game captcha (game_captcha.c)
    else if (brain_events_on_brain_frame(frame)) {
        // v10.0.3 warsClan / spinW / chreq answers ("acct-r" of its own rids), the "unbox" / "raffle-win" pushes
    }
    else if (!strcmp(type, "assign")) {
        // best-effort heads-up; the ticket itself is verified on JOIN
        const char *jti = cJSON_GetStringValue(cJSON_GetObjectItem(frame, "jti"));
        server_log("[brain] assignment %s for lobby %s", jti ? jti : "?", acc_str(cJSON_GetObjectItem(frame, "lobbyId"), "?"));
    } else if (!strcmp(type, "acct-r") && acc_handle_skin_reply(frame)) {
        // season-system: give_skin replies (found skins)
    } else if (!strcmp(type, "acct-r") && acc_handle_challenges_reply(frame)) {
        // the account's active challenges (v10.0.7's mid-match CHALLENGE_COMPLETED)
    } else if (!strcmp(type, "acct-r") && acc_handle_owned_reply(frame)) {
        // owned_skins: the inventory again after a strip (an item from mid-session)
    } else if (!strcmp(type, "acct-r") && acc_handle_grant_reply(frame)) {
        // v7.1.4 /xp and /kr: dev_grant replies (the requester's line, the connection's level and KR)
    } else if (!strcmp(type, "acct-r") && acc_handle_junk_reply(frame)) {
        // the Junk wallet: junk_credit replies (the finder's line, doc/v10/junk.md)
    } else if (!strcmp(type, "acct-r") && acc_handle_guest_reply(frame)) {
        // a guest's round credit (guest_credit): the connection asks for its balance again ("ger")
    } else if (!strcmp(type, "acct-r") && ks_storage_on_brain_frame(frame)) {
        // WP6: GAME.STORAGE / Save / Load Data / KR rewards (server/src/ks_storage.c)
    } else if (!strcmp(type, "acct-r") && acc_handle_kpd_reply(frame)) {
        // the player list's K.P.D call: the record's id / the officers' lists (votekick.c)
    } else if (!strcmp(type, "acct-r") && trade_on_brain_frame(frame)) {
        // the live trade's inventories / settle (server/src/trade.c, doc/v10/trade.md)
    } else if (!strcmp(type, "acct-r") && server_events_on_brain_frame(frame)) {
        // the egg hunt's egg_found answers (server/src/live_events_server.c)
    } else if (!strcmp(type, "acct-r") || !strcmp(type, "host-request-reply")) {
        // no game-socket account ops / host requests on the native protocol yet
    }
}

static void acc_live_fail_pending(const char *why);

static void acc_link_down(void) {
    ks_storage_link_down(); // their replies never come
    brain_events_link_down(); // spins, charges and the round's Turf / studio questions (asked again once linked)
    trade_link_down();      // live trades waiting for their inventories end (a settle is resent)
    acc_live_fail_pending("account service unavailable"); // live sign-ins: nothing changes
    // pending auths will never be answered: ticket holders keep the ticket identity,
    // session-only joins become guests (or are refused)
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (client->acct.join_state != SERVER_JOIN_AUTH || !client->acct.auth_rid) continue;
        if (client->acct.central_pending) acc_become_guest(client, "coordinator link lost");
        else if (client->acct.account_id > 0) acc_set_ready(client);
        else acc_become_guest(client, "account service unavailable");
    }
}

// ------------------------------------------------------------------ lifecycle

void accounts_init(void) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    char rnd[16];
    brain_random_hex(rnd, sizeof(rnd), 5);
    for (int i = 0; i < 5; i++) {
        const unsigned v = (unsigned) strtoul((char[]) {rnd[i * 2], rnd[i * 2 + 1], 0}, NULL, 16);
        g_acc.lobby_id[i] = alphabet[v % (sizeof(alphabet) - 1)];
    }
    g_acc.lobby_id[5] = 0;
    brain_random_hex(g_acc.server_nonce, sizeof(g_acc.server_nonce), AUTH_JOIN_NONCE_LEN / 2);
    if (g_gs_config.online_mode)
        server_log("Online mode: accounts are verified by %s%s, guests welcome", g_gs_config.brain_url[0] ? "the coordinator + " : "", g_gs_config.auth_url);

    acc_load_bans();
    g_acc.brain = brain_start(&g_gs_config);
    accounts_round_changed(); // first round: lobby size / round length / match id
    if (g_acc.brain) {
        extern void brain_set_hello_and_run(cJSON *hello);
        server_log("[brain] linking to %s as %s:%s (region %s)", g_gs_config.brain_url, g_gs_config.node_id, g_acc.lobby_id, g_gs_config.region);
        brain_set_hello_and_run(acc_hello());
        g_acc.brain = brain_enabled();
    }
}

static void acc_live_tick(float now);

void accounts_tick(const float now) {
    if (now >= g_acc.next_ban_check) {
        g_acc.next_ban_check = now + 1.0f;
        acc_save_bans_if_changed();
    }
    CentralAuthResult central;
    while (central_auth_poll(&central)) {
        acc_handle_central(&central);
        cJSON_Delete(central.reply);
    }
    acc_live_tick(now);
    if (!g_acc.brain) {
        // standalone online_mode / password: the same JOIN deadline
        for (size_t i = 0; i < g_server->client_count; i++) {
            ClientConnection *client = &g_server->clients[i];
            if (client->acct.join_state == SERVER_JOIN_READY || now < client->acct.join_deadline) continue;
            acc_become_guest(client, "no JOIN");
        }
        return;
    }

    BrainEvent ev;
    while (brain_next_event(&ev)) {
        if (ev.kind == BRAIN_EV_LINK_UP) {
            // community name of this network (coordinator config), brainId as a fallback
            const char *community = cJSON_GetStringValue(cJSON_GetObjectItem(ev.frame, "community"));
            if (!community || !community[0]) community = cJSON_GetStringValue(cJSON_GetObjectItem(ev.frame, "communityName"));
            if (!community || !community[0]) community = cJSON_GetStringValue(cJSON_GetObjectItem(ev.frame, "brainId"));
            snprintf(g_community, sizeof(g_community), "%s", community ? community : "");
            acc_kill_events_set(cJSON_GetObjectItem(ev.frame, "gameEvents")); // the ongoing events (kill pools)
            game_captcha_set_enforce(ev.frame); // captcha.enforce: the in-game captcha (game_captcha.c)
            acc_send_snapshot();
        }
        else if (ev.kind == BRAIN_EV_LINK_DOWN) {
            acc_link_down();
            game_captcha_link_down();
        }
        else if (ev.kind == BRAIN_EV_FRAME) acc_handle_frame(ev.frame);
        cJSON_Delete(ev.frame);
    }

    // join timeouts (no JOIN / no auth-reply in time)
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *client = &g_server->clients[i];
        if (client->acct.join_state == SERVER_JOIN_READY || now < client->acct.join_deadline) continue;
        if (client->acct.join_state == SERVER_JOIN_AWAIT) acc_become_guest(client, "no JOIN");
        else if (client->acct.central_pending) acc_become_guest(client, "hasJoined timed out");
        else if (client->acct.auth_rid && client->acct.account_id > 0) acc_set_ready(client);
        else if (client->acct.auth_rid) acc_become_guest(client, "account lookup timed out");
    }

    if (g_acc.round_end_seen && !g_acc.round_committed && g_server->game.end_timer > 0.0f) acc_commit_round();
    if (g_acc.round_end_seen && !g_acc.webhook_posted && g_acc.custom && g_acc.webhook[0]) acc_post_webhook();
    acc_tick_ranked();
    acc_tick_custom();
    acc_sync_game_host();
    acc_kpd_expire(now);
    acc_grant_expire(now);

    if (g_acc.push_at && now >= g_acc.push_at) acc_push_lobby_now();
    if (now >= g_acc.next_snapshot) {
        g_acc.next_snapshot = now + ACC_SNAPSHOT_INTERVAL;
        acc_send_snapshot();
    }
}

void accounts_shutdown(void) {
    acc_save_bans_if_changed();
    if (!g_acc.brain) return;

    // what everyone played so far, then leave the brain's lists
    for (size_t i = 0; i < g_server->client_count; i++) acc_commit_partial(&g_server->clients[i]);
    if (brain_linked()) {
        cJSON *drain = cJSON_CreateObject();
        cJSON_AddStringToObject(drain, "type", "drain");
        cJSON_AddStringToObject(drain, "reason", "shutdown");
        brain_post(drain, 0);
        cJSON *down = cJSON_CreateObject();
        cJSON_AddStringToObject(down, "type", "lobby-down");
        cJSON_AddStringToObject(down, "lobbyId", g_acc.lobby_id);
        brain_post(down, 0);
    }
}
