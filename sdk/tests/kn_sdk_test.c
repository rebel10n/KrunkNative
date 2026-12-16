#include <kn_sdk.h>

#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;
static int g_joins = 0;
static int g_leaves = 0;
static int g_host_events = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static void on_event(void *user, const KnSdkEvent *ev) {
    (void) user;
    if (ev->type == KN_EV_PLAYER_JOIN) g_joins++;
    else if (ev->type == KN_EV_PLAYER_LEAVE) g_leaves++;
    else if (ev->type == KN_EV_KS_HOST_EVENT) g_host_events++;
}

static int deny_damage(void *user, int attacker_uid, int victim_uid, int weapon_id) {
    (void) user; (void) attacker_uid; (void) victim_uid; (void) weapon_id;
    return 0;
}

static const char *k_test_map =
    "{\"name\":\"sdk_arena\",\"spawns\":[[0,10,0],[40,10,0]],"
    "\"objects\":[{\"p\":[0,0,0],\"s\":[200,10,200]}]}";

int main(void) {
    KnSdkServerConfig cfg = {
        .map_json = k_test_map,
        .map_json_len = 0,
        .mode_id = 0,
        .max_players = 16,
        .tick_rate = 60,
        .enable_bots = 0,
    };
    KnSdkServer *s = kn_sdk_server_create(&cfg);
    CHECK(s != NULL, "kn_sdk_server_create succeeded");
    if (!s) return 1;

    kn_sdk_server_set_event_cb(s, on_event, NULL);
    kn_sdk_server_set_damage_filter(s, deny_damage, NULL);

    // Register a custom arena weapon (boxing fists)
    KnSdkWeaponDef fists = {
        .id = 40,
        .name = "Boxing Gloves",
        .kind = KN_WEP_MELEE,
        .damage = 35.0f,
        .head_multiplier = 1.5f,
        .pellets = 1,
        .spread_rad = 0.0f,
        .magazine_rounds = 0,
        .reload_ms = 0.0f,
        .cooldown_ms = 350.0f,
        .range = 18.0f,
        .damage_drop = 0.0f,
        .cone_rad = 0.7f,
    };
    CHECK(kn_sdk_register_weapon(s, &fists) == 1, "register custom melee weapon");

    // Connect two virtual clients and drain initial server frames (MAP_INFO / INIT)
    const int fd1 = kn_sdk_server_client_connect(s, "127.0.0.1");
    const int fd2 = kn_sdk_server_client_connect(s, "127.0.0.1");
    CHECK(fd1 >= 0 && fd2 >= 0 && fd1 != fd2, "connected 2 virtual clients");
    CHECK(g_joins == 2, "KN_EV_PLAYER_JOIN fired twice");
    CHECK(kn_sdk_server_client_count(s) == 2, "client_count == 2");

    uint8_t tx[4096];
    const int n1 = kn_sdk_server_client_pop_tx(s, fd1, tx, sizeof(tx));
    CHECK(n1 > 0, "client 1 received initial server frames");

    // Step 10 ticks at 60 Hz
    for (int i = 0; i < 10; i++) kn_sdk_server_step(s, 1.0 / 60.0);

    // Emit custom host event through SDK event sink
    const uint8_t payload[] = "{\"table\":1}";
    kn_sdk_emit_host_event(s, 0, "pool.shot", payload, sizeof(payload) - 1);
    CHECK(g_host_events == 1, "KN_EV_KS_HOST_EVENT delivered");

    // Evaluate KrunkScript snippet & call function
    char ks_err[256] = "";
    const int ks_ok = kn_sdk_ks_eval(s, "public action start() {} public action ping(str msg) {}", ks_err, sizeof(ks_err));
    CHECK(ks_ok == 1, "kn_sdk_ks_eval succeeded");
    CHECK(kn_sdk_ks_call(s, "ping", "hello") == 1, "kn_sdk_ks_call succeeded");

    // Snapshot JSON
    char snap[4096];
    const size_t slen = kn_sdk_server_snapshot_json(s, snap, sizeof(snap));
    CHECK(slen > 10 && strstr(snap, "\"clients\":2") != NULL, "snapshot JSON valid");

    // Disconnect and verify leave event on next step
    kn_sdk_server_client_disconnect(s, fd1);
    kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(g_leaves == 1, "KN_EV_PLAYER_LEAVE fired on disconnect");
    CHECK(kn_sdk_server_client_count(s) == 1, "client_count == 1 after disconnect");

    kn_sdk_server_destroy(s);
    printf("kn_sdk_test: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
