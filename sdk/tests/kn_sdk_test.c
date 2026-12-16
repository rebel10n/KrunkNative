#include <kn_sdk.h>

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;
static int g_joins = 0;
static int g_leaves = 0;
static int g_damages = 0;
static int g_kills = 0;
static int g_last_killer = -1;
static int g_last_victim = -1;
static int g_trig_enter = 0;
static int g_trig_exit = 0;
static int g_trig_interact = 0;
static int g_round_ends = 0;
static int g_last_round_mode = -1;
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
    switch (ev->type) {
        case KN_EV_PLAYER_JOIN: g_joins++; break;
        case KN_EV_PLAYER_LEAVE: g_leaves++; break;
        case KN_EV_PLAYER_DAMAGE: g_damages++; break;
        case KN_EV_PLAYER_KILL:
            g_kills++;
            g_last_killer = ev->data.kill.killer_uid;
            g_last_victim = ev->data.kill.victim_uid;
            break;
        case KN_EV_TRIGGER_ENTER: g_trig_enter++; break;
        case KN_EV_TRIGGER_EXIT: g_trig_exit++; break;
        case KN_EV_INTERACT: g_trig_interact++; break;
        case KN_EV_ROUND_END:
            g_round_ends++;
            g_last_round_mode = ev->data.round_end.mode_id;
            break;
        case KN_EV_KS_HOST_EVENT: g_host_events++; break;
        default: break;
    }
}

static int g_allow_dmg = 0;
static int g_filter_calls = 0;

static int damage_filter_cb(void *user, int attacker_uid, int victim_uid, int weapon_id) {
    (void) user;
    (void) attacker_uid;
    (void) victim_uid;
    (void) weapon_id;
    g_filter_calls++;
    return g_allow_dmg;
}

// Framed packet helpers matching ServerTransport wire format: [type u8][len_hi u8][len_lo u8][payload]
static void send_frame(KnSdkServer *s, int fd, uint8_t type, const void *payload, uint16_t len) {
    uint8_t buf[64];
    buf[0] = type;
    buf[1] = (uint8_t) (len >> 8);
    buf[2] = (uint8_t) (len & 0xff);
    if (len > 0 && payload) memcpy(buf + 3, payload, len);
    kn_sdk_server_client_push_rx(s, fd, buf, (size_t) (3u + len));
}

static void send_ent(KnSdkServer *s, int fd, int32_t class_index) {
    // NET_PACKET_ENT = 3, 4-byte class-only payload
    send_frame(s, fd, 3, &class_index, sizeof(class_index));
}

typedef struct {
    int32_t seq;
    int32_t move_dir;
    float delta;
    float x_dir;
    float y_dir;
    uint8_t flags;
    uint8_t swap;
    uint8_t slowdown;
    int8_t scroll;
} TestInputPacket;

static void send_input(KnSdkServer *s, int fd, int32_t *seq, int32_t move_dir,
                       float x_dir, float y_dir, uint8_t flags) {
    TestInputPacket pkt = {0};
    pkt.seq = ++(*seq);
    pkt.move_dir = move_dir;
    pkt.delta = 1000.0f / 60.0f;
    pkt.x_dir = x_dir;
    pkt.y_dir = y_dir;
    pkt.flags = flags;
    // NET_PACKET_INPUT = 5
    send_frame(s, fd, 5, &pkt, sizeof(pkt));
}

static const char *k_test_map =
    "{"
    "\"name\":\"sdk_arena\","
    "\"spawns\":[[0,10,0],[0,10,-25]],"
    "\"objects\":["
        "{\"p\":[0,0,0],\"s\":[400,10,400]},"
        "{\"id\":29,\"p\":[80,10,0],\"s\":[20,20,20],\"te\":3,\"in\":101,\"tct\":\"zone_enter\"},"
        "{\"id\":29,\"p\":[80,10,0],\"s\":[20,20,20],\"te\":23,\"in\":102,\"tct\":\"zone_exit\"},"
        "{\"id\":29,\"p\":[140,10,0],\"s\":[20,20,20],\"te\":10,\"tce\":1,\"in\":103,\"tct\":\"zone_interact\"},"
        "{\"id\":29,\"p\":[-80,10,0],\"s\":[20,20,20],\"te\":3,\"ta\":22,\"in\":104,\"tct\":\"round_finish\"}"
    "]"
    "}";

typedef struct {
    int id;
    int ok;
} WorkerTestArg;

static void *tls_worker_thread(void *arg) {
    WorkerTestArg *w = (WorkerTestArg *) arg;
    KnSdkServerConfig cfg = {
        .map_json = k_test_map,
        .map_json_len = 0,
        .mode_id = 0,
        .max_players = 8,
        .tick_rate = 60,
        .enable_bots = 0,
    };
    KnSdkServer *s = kn_sdk_server_create(&cfg);
    if (!s) {
        w->ok = 0;
        return NULL;
    }
    const int fd = kn_sdk_server_client_connect(s, w->id == 0 ? "127.0.0.1" : "127.0.0.2");
    if (fd < 0) {
        kn_sdk_server_destroy(s);
        w->ok = 0;
        return NULL;
    }
    send_ent(s, fd, 1);
    for (int i = 0; i < 30; i++) kn_sdk_server_step(s, 1.0 / 60.0);

    char ks_src[128];
    snprintf(ks_src, sizeof(ks_src), "public action start() { GAME.HOST.emit(\"tls\", \"w%d\"); }", w->id);
    char err[128] = "";
    int ok = kn_sdk_ks_eval(s, ks_src, err, sizeof(err)) == 1;

    KnSdkEvent evs[32];
    int found = 0;
    for (;;) {
        const int n = kn_sdk_server_drain_events(s, evs, 32);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            if (evs[i].type == KN_EV_KS_HOST_EVENT && strcmp(evs[i].data.ks_event.channel, "tls") == 0) {
                char expected[8];
                snprintf(expected, sizeof(expected), "w%d", w->id);
                if (evs[i].data.ks_event.payload_len == strlen(expected) &&
                    memcmp(evs[i].data.ks_event.payload, expected, strlen(expected)) == 0) {
                    found = 1;
                }
            }
        }
    }
    ok = ok && found && kn_sdk_server_client_count(s) == 1;
    kn_sdk_server_destroy(s);
    w->ok = ok;
    return NULL;
}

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
    kn_sdk_server_set_damage_filter(s, damage_filter_cb, NULL);

    // 1. Register custom melee + hitscan weapons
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
    KnSdkWeaponDef carbine = {
        .id = 41,
        .name = "SDK Carbine",
        .kind = KN_WEP_HITSCAN,
        .damage = 40.0f,
        .head_multiplier = 2.0f,
        .pellets = 1,
        .spread_rad = 0.001f,
        .magazine_rounds = 24,
        .reload_ms = 1200.0f,
        .cooldown_ms = 120.0f,
        .range = 600.0f,
        .damage_drop = 0.0f,
        .cone_rad = 0.0f,
    };
    CHECK(kn_sdk_register_weapon(s, &fists) == 1, "register custom melee weapon");
    CHECK(kn_sdk_register_weapon(s, &carbine) == 1, "register custom hitscan weapon");

    // 2. Connect two virtual clients and spawn both as active players (class 1 = Hunter/Sniper)
    const int fd1 = kn_sdk_server_client_connect(s, "127.0.0.1");
    const int fd2 = kn_sdk_server_client_connect(s, "127.0.0.1");
    CHECK(fd1 >= 0 && fd2 >= 0 && fd1 != fd2, "connected 2 virtual clients");
    CHECK(g_joins == 2, "KN_EV_PLAYER_JOIN fired twice");
    CHECK(kn_sdk_server_client_count(s) == 2, "client_count == 2");

    uint8_t tx[4096];
    const int n1 = kn_sdk_server_client_pop_tx(s, fd1, tx, sizeof(tx));
    CHECK(n1 > 0, "client 1 received initial server frames");

    send_ent(s, fd1, 1);
    send_ent(s, fd2, 1);
    for (int i = 0; i < 65; i++) kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(kn_sdk_server_player_count(s) == 2, "2 players active after ENT");

    // 3. Teleport + player flags (noclip, frozen, lock_shooting, lock_melee)
    CHECK(kn_sdk_teleport_player(s, 0, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f) == 1, "teleport player 0");
    CHECK(kn_sdk_teleport_player(s, 1, 0.0f, 10.0f, -20.0f, 0.0f, 0.0f) == 1, "teleport player 1");
    CHECK(kn_sdk_set_player_flags(s, 0, KN_PFLAG_NOCLIP | KN_PFLAG_FROZEN | KN_PFLAG_LOCK_SHOOTING | KN_PFLAG_LOCK_MELEE) == 1,
          "set all player flags");
    CHECK(kn_sdk_set_player_flags(s, 0, 0) == 1, "clear player flags");

    // 4. Damage filter BLOCK: player 0 aims (NET_INPUT_SCOPE = 2u) at player 1 and shoots (1u) with filter returning 0
    int32_t seq0 = 0;
    int32_t seq1 = 0;
    g_allow_dmg = 0;
    g_filter_calls = 0;
    for (int i = 0; i < 20; i++) {
        kn_sdk_teleport_player(s, 0, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f);
        kn_sdk_teleport_player(s, 1, 0.0f, 10.0f, -15.0f, 0.0f, 0.0f);
        send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, i >= 15 ? (1u | 2u) : 2u); // scope then shoot
        send_input(s, fd2, &seq1, -1, 0.0f, 0.0f, 0u);
        kn_sdk_server_step(s, 1.0 / 60.0);
    }
    CHECK(g_filter_calls >= 1, "damage filter invoked on shot");
    CHECK(g_damages == 0 && g_kills == 0, "damage filter blocked damage and kill");

    // Wait out fire cooldown while staying scoped
    for (int i = 0; i < 70; i++) {
        send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 2u);
        kn_sdk_server_step(s, 1.0 / 60.0);
    }

    // 5. Damage filter ALLOW: player 0 shoots player 1 -> KN_EV_PLAYER_DAMAGE + KN_EV_PLAYER_KILL
    g_allow_dmg = 1;
    for (int shot = 0; shot < 3 && g_kills == 0; shot++) {
        kn_sdk_teleport_player(s, 0, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f);
        kn_sdk_teleport_player(s, 1, 0.0f, 10.0f, -15.0f, 0.0f, 0.0f);
        send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 1u | 2u);
        send_input(s, fd2, &seq1, -1, 0.0f, 0.0f, 0u);
        kn_sdk_server_step(s, 1.0 / 60.0);
        for (int w = 0; w < 65; w++) {
            send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 2u);
            kn_sdk_server_step(s, 1.0 / 60.0);
        }
    }
    CHECK(g_damages >= 1, "KN_EV_PLAYER_DAMAGE fired when filter allows");
    CHECK(g_kills >= 1 && g_last_killer == 0 && g_last_victim == 1, "KN_EV_PLAYER_KILL fired with killer=0, victim=1");

    // 6. Trigger ENTER and EXIT events
    kn_sdk_teleport_player(s, 0, 80.0f, 10.0f, 0.0f, 0.0f, 0.0f);
    send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 0u);
    kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(g_trig_enter >= 1, "KN_EV_TRIGGER_ENTER fired");

    kn_sdk_teleport_player(s, 0, 0.0f, 10.0f, 0.0f, 0.0f, 0.0f);
    send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 0u);
    kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(g_trig_exit >= 1, "KN_EV_TRIGGER_EXIT fired");

    // 7. Trigger INTERACT event (hold M1 on ground inside interact trigger for 1s)
    kn_sdk_teleport_player(s, 0, 140.0f, 10.0f, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 80 && g_trig_interact == 0; i++) {
        send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 1u);
        kn_sdk_server_step(s, 1.0 / 60.0);
    }
    CHECK(g_trig_interact >= 1, "KN_EV_INTERACT fired");

    // 8. Drain ring buffer before testing KrunkScript + ring buffer isolation
    KnSdkEvent drained[128];
    while (kn_sdk_server_drain_events(s, drained, 128) > 0) {}

    // 9. KrunkScript start + ks_call + GAME.HOST.emit + GAME.NETWORK.send -> KN_EV_KS_HOST_EVENT
    char ks_err[256] = "";
    const char *ks_src =
        "public action start() { GAME.HOST.emit(\"ks.boot\", \"ready\"); }\n"
        "public action ping(str msg) { GAME.HOST.emit(\"ks.pong\", msg, 9); GAME.NETWORK.send(\"ks.net\", \"ok\"); }\n";
    const int ks_ok = kn_sdk_ks_eval(s, ks_src, ks_err, sizeof(ks_err));
    CHECK(ks_ok == 1, "kn_sdk_ks_eval succeeded");
    CHECK(kn_sdk_ks_call(s, "ping", "{\"n\":7}") == 1, "kn_sdk_ks_call succeeded");

    const int n_ev = kn_sdk_server_drain_events(s, drained, 16);
    CHECK(n_ev == 3, "drain_events returned 3 KrunkScript host events");
    if (n_ev == 3) {
        CHECK(drained[0].type == KN_EV_KS_HOST_EVENT &&
              strcmp(drained[0].data.ks_event.channel, "ks.boot") == 0 &&
              drained[0].data.ks_event.payload_len == 5 &&
              memcmp(drained[0].data.ks_event.payload, "ready", 5) == 0,
              "drained[0] GAME.HOST.emit from start() intact");
        CHECK(drained[1].type == KN_EV_KS_HOST_EVENT &&
              drained[1].data.ks_event.uid == 9 &&
              strcmp(drained[1].data.ks_event.channel, "ks.pong") == 0 &&
              drained[1].data.ks_event.payload_len == 7 &&
              memcmp(drained[1].data.ks_event.payload, "{\"n\":7}", 7) == 0,
              "drained[1] GAME.HOST.emit from ks_call() intact");
        CHECK(drained[2].type == KN_EV_KS_HOST_EVENT &&
              strcmp(drained[2].data.ks_event.channel, "ks.net") == 0 &&
              drained[2].data.ks_event.payload_len == 2 &&
              memcmp(drained[2].data.ks_event.payload, "ok", 2) == 0,
              "drained[2] GAME.NETWORK.send fallback intact");
    }
    CHECK(kn_sdk_server_drain_events(s, drained, 16) == 0, "ring buffer empty after drain");

    // 10. kn_sdk_ks_load_bytecode clean error path
    const uint8_t bad_bc[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    char bc_err[128] = "";
    CHECK(kn_sdk_ks_load_bytecode(s, bad_bc, sizeof(bad_bc), NULL, 0, bc_err, sizeof(bc_err)) == 0 && bc_err[0] != '\0',
          "kn_sdk_ks_load_bytecode rejects invalid/unavailable bytecode cleanly");

    // 11. Round-end event via End Round trigger (ta: 22 sets mode->skip = 1, ending round on next tick)
    kn_sdk_teleport_player(s, 0, -80.0f, 10.0f, 0.0f, 0.0f, 0.0f);
    send_input(s, fd1, &seq0, -1, 0.0f, 0.0f, 0u);
    for (int i = 0; i < 3; i++) kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(g_round_ends >= 1 && g_last_round_mode == 0, "KN_EV_ROUND_END fired on round end");

    // 12. Snapshot JSON
    char snap[4096];
    const size_t slen = kn_sdk_server_snapshot_json(s, snap, sizeof(snap));
    CHECK(slen > 10 && strstr(snap, "\"clients\":2") != NULL, "snapshot JSON valid");

    // 13. Disconnect and verify leave event on next step
    kn_sdk_server_client_disconnect(s, fd1);
    kn_sdk_server_step(s, 1.0 / 60.0);
    CHECK(g_leaves == 1, "KN_EV_PLAYER_LEAVE fired on disconnect");
    CHECK(kn_sdk_server_client_count(s) == 1, "client_count == 1 after disconnect");

    // 14. Regression: re-registering existing custom weapon reuses slot; bad ids rejected; projectile kind works
    int rereg_ok = 1;
    for (int i = 0; i < 40; i++) {
        fists.damage = 30.0f + (float) i;
        if (kn_sdk_register_weapon(s, &fists) != 1) {
            rereg_ok = 0;
            break;
        }
    }
    CHECK(rereg_ok == 1, "re-registering same custom weapon id 40 times reuses slot");
    KnSdkWeaponDef bad_wep = carbine;
    bad_wep.id = -1;
    CHECK(kn_sdk_register_weapon(s, &bad_wep) == 0, "register_weapon rejects negative id");
    bad_wep.id = 999999;
    CHECK(kn_sdk_register_weapon(s, &bad_wep) == 0, "register_weapon rejects oversized id");
    KnSdkWeaponDef rocket = carbine;
    rocket.id = 42;
    rocket.name = "SDK Launcher";
    rocket.kind = KN_WEP_PROJECTILE;
    CHECK(kn_sdk_register_weapon(s, &rocket) == 1, "register_weapon projectile kind succeeded");

    // 15. Regression: NaN/Inf guards on teleport and step
    CHECK(kn_sdk_teleport_player(s, 1, NAN, 10.0f, 0.0f, 0.0f, 0.0f) == 0, "teleport rejects NaN");
    CHECK(kn_sdk_teleport_player(s, 1, 0.0f, INFINITY, 0.0f, 0.0f, 0.0f) == 0, "teleport rejects Inf");
    kn_sdk_server_step(s, NAN);
    kn_sdk_server_step(s, INFINITY);
    const size_t slen_nan = kn_sdk_server_snapshot_json(s, snap, sizeof(snap));
    CHECK(slen_nan > 10 && strstr(snap, "null") == NULL, "step(NaN/Inf) did not poison server clock");

    // 16. Regression: NULL payload with non-zero len does not expose stale inline_payload bytes
    while (kn_sdk_server_drain_events(s, drained, 128) > 0) {}
    kn_sdk_emit_host_event(s, 1, "null_test", NULL, 64);
    const int n_null = kn_sdk_server_drain_events(s, drained, 8);
    CHECK(n_null == 1 && drained[0].data.ks_event.payload == NULL && drained[0].data.ks_event.payload_len == 0,
          "emit_host_event(NULL, 64) clamps payload_len to 0");

    // 17. Regression: event ring buffer wrap (> 512 events keeps newest 512 in FIFO order)
    for (int i = 0; i < 600; i++) {
        char pbuf[16];
        snprintf(pbuf, sizeof(pbuf), "%d", i);
        kn_sdk_emit_host_event(s, i, "ring", (const uint8_t *) pbuf, strlen(pbuf));
    }
    int total_ring = 0;
    int first_uid = -1;
    int last_uid = -1;
    int mono_ok = 1;
    int prev_uid = -1;
    for (;;) {
        const int n = kn_sdk_server_drain_events(s, drained, 64);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            const int u = drained[i].data.ks_event.uid;
            if (first_uid < 0) first_uid = u;
            if (prev_uid >= 0 && u != prev_uid + 1) mono_ok = 0;
            prev_uid = u;
            last_uid = u;
            total_ring++;
        }
    }
    CHECK(total_ring == 512 && first_uid == 88 && last_uid == 599 && mono_ok,
          "event ring buffer wrap preserved newest 512 events in FIFO order");

    // 18. Regression: link slot reclamation across > KN_SDK_MAX_CLIENTS (128) connect/disconnect cycles
    int churn_ok = 1;
    for (int i = 0; i < 150; i++) {
        const int cfd = kn_sdk_server_client_connect(s, "127.0.0.1");
        if (cfd < 0) {
            churn_ok = 0;
            break;
        }
        kn_sdk_server_client_disconnect(s, cfd);
        kn_sdk_server_step(s, 1.0 / 60.0);
    }
    CHECK(churn_ok == 1, "client link slots reclaimed across 150 connect/disconnect cycles");

    kn_sdk_server_destroy(s);

    // 19. Regression: max_players rejection returns -1 and does not emit bogus join event
    KnSdkServerConfig cap_cfg = cfg;
    cap_cfg.max_players = 2;
    KnSdkServer *s2 = kn_sdk_server_create(&cap_cfg);
    CHECK(s2 != NULL, "create max_players=2 server");
    if (s2) {
        const int c1 = kn_sdk_server_client_connect(s2, "127.0.0.1");
        const int c2 = kn_sdk_server_client_connect(s2, "127.0.0.2");
        const int c3 = kn_sdk_server_client_connect(s2, "127.0.0.3");
        CHECK(c1 >= 0 && c2 >= 0 && c3 == -1, "connect beyond max_players returns -1");
        CHECK(kn_sdk_server_client_count(s2) == 2, "client_count stays 2 after rejected connect");
        const int n_cap = kn_sdk_server_drain_events(s2, drained, 16);
        int cap_joins = 0;
        for (int i = 0; i < n_cap; i++) {
            if (drained[i].type == KN_EV_PLAYER_JOIN) cap_joins++;
        }
        CHECK(cap_joins == 2, "no bogus KN_EV_PLAYER_JOIN emitted on rejected connect");
        kn_sdk_server_destroy(s2);
    }

    // 20. Regression: concurrent pthread KnSdkServer instances verify KN_SERVER_TLS isolation
    pthread_t t0, t1;
    WorkerTestArg a0 = {.id = 0, .ok = 0};
    WorkerTestArg a1 = {.id = 1, .ok = 0};
    pthread_create(&t0, NULL, tls_worker_thread, &a0);
    pthread_create(&t1, NULL, tls_worker_thread, &a1);
    pthread_join(t0, NULL);
    pthread_join(t1, NULL);
    CHECK(a0.ok == 1 && a1.ok == 1, "concurrent pthread KnSdkServer instances isolated via KN_SERVER_TLS");

    printf("kn_sdk_test: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
