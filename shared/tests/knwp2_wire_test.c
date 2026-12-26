#include <knwp2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static void fill_s2c_frame(knwp2_s2c_frame_t *f, uint32_t tick, uint16_t count) {
    memset(f, 0, sizeof(*f));
    f->tick = tick;
    f->t_ms = 100000ull + (uint64_t) tick * 16ull;
    f->self_sid = 1u;
    f->player_count = count;
    for (uint16_t i = 0; i < count; i++) {
        knwp2_player_state_t *p = &f->players[i];
        p->sid = (uint16_t) (i + 1u);
        p->weapon = (uint16_t) ((i % 5u) + 1u);
        p->crouch_x1000 = (int16_t) (((tick + i) % 30u == 0u) ? 500 : 0);
        p->streak = (int16_t) (i % 7u);
        p->on_ground = (uint8_t) ((tick + i) % 5u != 0u);
        p->team = (uint8_t) (i % 2u);
        p->class_index = (uint8_t) (i % 4u);
        p->pos[0] = (int32_t) (i * 15000 + (int32_t) tick * 120);
        p->pos[1] = (int32_t) (p->on_ground ? 0 : 1800);
        p->pos[2] = (int32_t) (i * -9000 + (int32_t) tick * 80);
        p->vel[0] = 120 * 1000 / 16;
        p->vel[1] = p->on_ground ? 0 : -450;
        p->vel[2] = 80 * 1000 / 16;
        p->yaw = (int32_t) ((tick * 1200u + i * 31415u) % KNWP2_TWO_PI_ANG);
        p->pitch = (int32_t) (((int32_t) ((tick + i * 3u) % 40u) - 20) * 1500);
        p->hp_x10 = (int32_t) (1000 - (int32_t) ((i * 70u) % 600u));
        p->score = (int32_t) (i * 100u + (tick / 20u) * 50u);
        p->kills = (int32_t) (i + (tick / 30u));
        p->deaths = (int32_t) (i % 3u);
        p->step_val_x256 = (int16_t) (((int32_t) ((tick + i * 2u) % 16u) - 8) * 128);
        p->aim_x255 = (uint8_t) ((i % 2u == 0u) ? ((tick * 17u) % 256u) : 0u);
        p->active = 1u;
        p->ping_ms = (uint16_t) (20u + i * 7u + (tick % 3u));
        p->grapple_active = (uint8_t) ((i == 2u && (tick % 10u) < 6u) ? 1u : 0u);
        if (p->grapple_active) {
            p->grapple[0] = 12345 + (int32_t) tick * 10;
            p->grapple[1] = 6789;
            p->grapple[2] = -54321;
        }
    }
}

static void test_cap_handshake(void) {
    uint8_t buf[KNWP2_WIRE_CAP_SIZE];
    int n = knwp2_wire_cap_encode((uint8_t) KNWP2_PROFILE_WEBSOCKET, (uint8_t) KNWP2_CAP_ALL, buf, sizeof(buf));
    CHECK(n == (int) KNWP2_WIRE_CAP_SIZE, "cap encode size 6");
    CHECK(buf[0] == KNWP2_WIRE_MAGIC0 && buf[1] == KNWP2_WIRE_MAGIC1, "cap magic 0x4B 0x32");
    CHECK(knwp2_wire_is_magic(buf, (size_t) n) == 1, "cap magic detected");

    uint8_t kind = 0, ver = 0, profile = 0, caps = 0;
    CHECK(knwp2_wire_cap_decode(buf, (size_t) n, &kind, &ver, &profile, &caps) == (int) KNWP2_WIRE_CAP_SIZE, "cap decode ok");
    CHECK(kind == KNWP2_WIRE_CAP && ver == KNWP2_ABI_VERSION && profile == KNWP2_PROFILE_WEBSOCKET && caps == KNWP2_CAP_ALL, "cap fields match");

    n = knwp2_wire_cap_ack_encode((uint8_t) KNWP2_PROFILE_PLAIN_UDP, (uint8_t) (KNWP2_CAP_S2C | KNWP2_CAP_C2S), buf, sizeof(buf));
    CHECK(n == (int) KNWP2_WIRE_CAP_SIZE, "cap ack encode size 6");
    CHECK(knwp2_wire_cap_decode(buf, (size_t) n, &kind, &ver, &profile, &caps) == (int) KNWP2_WIRE_CAP_SIZE, "cap ack decode ok");
    CHECK(kind == KNWP2_WIRE_CAP_ACK && profile == KNWP2_PROFILE_PLAIN_UDP && caps == (KNWP2_CAP_S2C | KNWP2_CAP_C2S), "cap ack fields match");
}

static void test_legacy_msgpack_fallback(void) {
    /* Legacy MsgPack frames never start with [0x4B, 0x32]. */
    const uint8_t mp_fixmap[] = {0x82, 0xA1, 'k', 0x90};
    const uint8_t mp_fixarr[] = {0x93, 0xA1, 'l', 0x01, 0x02};
    const uint8_t mp_map16[]  = {0xDE, 0x00, 0x02, 0xA1, 'a'};
    const uint8_t kn_state[]  = {0x05, 0x00, 0x4F, 0x00}; /* NET_PACKET_STATE V2 */
    const uint8_t kn_delta[]  = {0x25, 0x00, 0x10, 0x01}; /* NET_PACKET_STATE_DELTA */
    const uint8_t kn_input[]  = {0x02, 0x00, 0x18, 0x00}; /* NET_PACKET_INPUT */
    const uint8_t bad_ver[]   = {KNWP2_WIRE_MAGIC0, KNWP2_WIRE_MAGIC1, KNWP2_WIRE_CAP | KNWP2_WIRE_FLAG_CAP, 0xFF, 0x00, 0x00};
    uint8_t flags = 0;

    CHECK(knwp2_wire_is_magic(mp_fixmap, sizeof(mp_fixmap)) == 0, "legacy msgpack fixmap bypasses KNWP2");
    CHECK(knwp2_wire_is_magic(mp_fixarr, sizeof(mp_fixarr)) == 0, "legacy msgpack fixarr bypasses KNWP2");
    CHECK(knwp2_wire_is_magic(mp_map16, sizeof(mp_map16)) == 0, "legacy msgpack map16 bypasses KNWP2");
    CHECK(knwp2_wire_sniff_kind(kn_state, sizeof(kn_state), &flags) == 0, "legacy NET_PACKET_STATE bypasses KNWP2");
    CHECK(knwp2_wire_sniff_kind(kn_delta, sizeof(kn_delta), &flags) == 0, "legacy NET_PACKET_STATE_DELTA bypasses KNWP2");
    CHECK(knwp2_wire_sniff_kind(kn_input, sizeof(kn_input), &flags) == 0, "legacy NET_PACKET_INPUT bypasses KNWP2");
    CHECK(knwp2_wire_is_magic(NULL, 0) == 0, "null buffer rejected");
    CHECK(knwp2_wire_is_magic(bad_ver, 2) == 0, "2-byte truncated header rejected");

    uint8_t rk = 0, rv = 0, rp = 0, rc = 0;
    CHECK(knwp2_wire_cap_decode(bad_ver, sizeof(bad_ver), &rk, &rv, &rp, &rc) < 0, "wrong ABI version rejected");
}

static void test_s2c_roundtrip_and_bytes(void) {
    static knwp2_s2c_state_t enc, dec;
    static knwp2_s2c_frame_t in_frame, out_frame;
    knwp2_pred_config_t cfg;
    knwp2_default_config(&cfg);
    CHECK(cfg.vel_div == 0, "default config vel_div == 0 for exact parity");
    knwp2_s2c_reset(&enc);
    knwp2_s2c_reset(&dec);

    const uint16_t players = 12u;
    const uint32_t ticks = 120u;
    size_t total_knwp2_bytes = 0;
    size_t legacy_v2_bytes_per_tick = (size_t) players * 79u; /* NET_STATE_PACKET_V2_SIZE = 79 B */
    uint8_t wire[4096];

    for (uint32_t t = 1u; t <= ticks; t++) {
        fill_s2c_frame(&in_frame, t, players);
        int force_kf = (t == 1u) || ((t % 60u) == 0u);
        uint8_t tx_flags = (uint8_t) (KNWP2_WIRE_FLAG_FRAME_START | KNWP2_WIRE_FLAG_V2_EXT);
        int n = knwp2_wire_encode_s2c(&enc, &in_frame, &cfg, force_kf, tx_flags, wire, sizeof(wire));
        CHECK(n > (int) KNWP2_WIRE_HDR_SIZE, "s2c encode ok");
        CHECK(wire[0] == KNWP2_WIRE_MAGIC0 && wire[1] == KNWP2_WIRE_MAGIC1, "s2c wire magic");
        total_knwp2_bytes += (size_t) n;

        uint8_t flags = 0;
        int d = knwp2_wire_decode_s2c(&dec, wire, (size_t) n, &cfg, &out_frame, &flags);
        CHECK(d == n, "s2c decode exact consumed bytes");
        CHECK((flags & KNWP2_WIRE_FLAG_FRAME_START) != 0u, "s2c FRAME_START flag preserved");
        CHECK((flags & KNWP2_WIRE_FLAG_V2_EXT) != 0u, "s2c V2_EXT flag preserved");
        CHECK(out_frame.tick == in_frame.tick, "s2c tick exact");
        CHECK(out_frame.t_ms == in_frame.t_ms, "s2c t_ms exact");
        CHECK(out_frame.self_sid == in_frame.self_sid, "s2c self_sid exact");
        CHECK(out_frame.player_count == in_frame.player_count, "s2c player_count exact");
        for (uint16_t i = 0; i < players; i++) {
            CHECK(out_frame.players[i].step_val_x256 == in_frame.players[i].step_val_x256, "s2c V2 step_val exact");
            CHECK(out_frame.players[i].aim_x255 == in_frame.players[i].aim_x255, "s2c V2 aim_val exact");
            CHECK(out_frame.players[i].active == in_frame.players[i].active, "s2c V2 active exact");
            CHECK(out_frame.players[i].ping_ms == in_frame.players[i].ping_ms, "s2c V2 ping exact");
            CHECK(out_frame.players[i].grapple_active == in_frame.players[i].grapple_active, "s2c V2 grapple_active exact");
            CHECK(out_frame.players[i].grapple[0] == in_frame.players[i].grapple[0] &&
                  out_frame.players[i].grapple[1] == in_frame.players[i].grapple[1] &&
                  out_frame.players[i].grapple[2] == in_frame.players[i].grapple[2], "s2c V2 grapple[3] exact");
            CHECK(memcmp(&out_frame.players[i], &in_frame.players[i], sizeof(knwp2_player_state_t)) == 0,
                  "s2c player state bit-exact");
        }
    }

    double avg_knwp2 = (double) total_knwp2_bytes / (double) ticks;
    double ratio = (double) legacy_v2_bytes_per_tick / avg_knwp2;
    printf("S2C (%u players, %u ticks): legacy V2 = %zu B/tick, KNWP2 = %.2f B/tick (%.2fx smaller)\n",
           players, ticks, legacy_v2_bytes_per_tick, avg_knwp2, ratio);
    CHECK(avg_knwp2 < (double) legacy_v2_bytes_per_tick, "KNWP2 S2C smaller than legacy V2");
}

static void test_c2s_roundtrip_and_bytes(void) {
    static knwp2_c2s_state_t enc, dec;
    knwp2_pred_config_t cfg;
    knwp2_default_config(&cfg);
    knwp2_c2s_reset(&enc);
    knwp2_c2s_reset(&dec);

    const uint32_t ticks = 240u;
    size_t total_knwp2_bytes = 0;
    const size_t legacy_input_bytes = 24u; /* sizeof(NetInputPacket) */
    uint8_t wire[256];

    for (uint32_t t = 1u; t <= ticks; t++) {
        knwp2_c2s_frame_t in = {0};
        in.input_seq = t;
        in.client_dt_ms_x100 = 1667 + (int32_t) ((t % 5u == 0u) ? 33 : 0);
        in.move_dir = (int8_t) ((t % 40u < 20u) ? 0 : 2);
        in.flags = (uint8_t) ((t % 30u == 0u) ? 0x01u : 0x00u);
        in.yaw = (int32_t) ((t * 1400u) % KNWP2_TWO_PI_ANG);
        in.pitch = (int32_t) (((int32_t) (t % 20u) - 10) * 300);

        int force_kf = (t == 1u);
        int n = knwp2_wire_encode_c2s(&enc, &in, &cfg, force_kf, wire, sizeof(wire));
        CHECK(n > (int) KNWP2_WIRE_HDR_SIZE, "c2s encode ok");
        CHECK(wire[0] == KNWP2_WIRE_MAGIC0 && wire[1] == KNWP2_WIRE_MAGIC1, "c2s wire magic");
        total_knwp2_bytes += (size_t) n;

        knwp2_c2s_frame_t out = {0};
        uint8_t flags = 0;
        int d = knwp2_wire_decode_c2s(&dec, wire, (size_t) n, &cfg, &out, &flags);
        CHECK(d == n, "c2s decode exact consumed bytes");
        CHECK(out.input_seq == in.input_seq, "c2s seq exact");
        CHECK(out.client_dt_ms_x100 == in.client_dt_ms_x100, "c2s dt exact");
        CHECK(out.move_dir == in.move_dir, "c2s move_dir exact");
        CHECK(out.flags == in.flags, "c2s flags exact");
        CHECK(out.yaw == in.yaw, "c2s yaw exact");
        CHECK(out.pitch == in.pitch, "c2s pitch exact");
    }

    double avg_knwp2 = (double) total_knwp2_bytes / (double) ticks;
    double ratio = (double) legacy_input_bytes / avg_knwp2;
    printf("C2S (%u ticks): legacy NetInputPacket = %zu B/tick, KNWP2 = %.2f B/tick (%.2fx smaller)\n",
           ticks, legacy_input_bytes, avg_knwp2, ratio);
    CHECK(avg_knwp2 < (double) legacy_input_bytes, "KNWP2 C2S smaller than legacy NetInputPacket");
}

static void test_udp_s2c_roundtrip(void) {
    static knwp2_udp_endpoint_t tx, rx;
    static knwp2_s2c_frame_t in_frame, out_frame;
    knwp2_pred_config_t cfg;
    knwp2_default_config(&cfg);
    knwp2_udp_reset(&tx);
    knwp2_udp_reset(&rx);

    uint8_t pkt[4096];
    for (uint32_t seq = 1u; seq <= 20u; seq++) {
        fill_s2c_frame(&in_frame, seq, 8u);
        int n = knwp2_wire_encode_udp_s2c(&tx, seq, (uint8_t) (seq - 1u), 0xFFu, &in_frame, &cfg, pkt, sizeof(pkt));
        CHECK(n > (int) KNWP2_WIRE_HDR_SIZE, "udp s2c encode ok");

        knwp2_udp_hdr4_t hdr = {0};
        int applied = 0;
        int rc = knwp2_wire_decode_udp_s2c(&rx, pkt, (size_t) n, &cfg, &hdr, &out_frame, &applied);
        CHECK(rc == KNWP2_OK && applied == 1, "udp s2c decode applied");
        CHECK(hdr.seq == (uint8_t) seq, "udp hdr seq exact");
        CHECK(out_frame.player_count == 8u, "udp player_count exact");
        for (uint16_t i = 0; i < 8u; i++) {
            CHECK(out_frame.players[i].sid == in_frame.players[i].sid &&
                  out_frame.players[i].pos[0] == in_frame.players[i].pos[0] &&
                  out_frame.players[i].pos[1] == in_frame.players[i].pos[1] &&
                  out_frame.players[i].pos[2] == in_frame.players[i].pos[2] &&
                  out_frame.players[i].vel[0] == in_frame.players[i].vel[0] &&
                  out_frame.players[i].vel[1] == in_frame.players[i].vel[1] &&
                  out_frame.players[i].vel[2] == in_frame.players[i].vel[2] &&
                  out_frame.players[i].yaw == in_frame.players[i].yaw &&
                  out_frame.players[i].pitch == in_frame.players[i].pitch &&
                  out_frame.players[i].hp_x10 == in_frame.players[i].hp_x10,
                  "udp s2c core player bit-exact");
        }
        knwp2_udp_mark_acked(&tx, seq);
    }
}

int main(void) {
    test_cap_handshake();
    test_legacy_msgpack_fallback();
    test_s2c_roundtrip_and_bytes();
    test_c2s_roundtrip_and_bytes();
    test_udp_s2c_roundtrip();
    printf("knwp2_wire_test: %d checks, %d failures (simd_caps=0x%x, abi=%u)\n",
           g_checks, g_fails, knwp2_simd_caps(), knwp2_abi_version());
    return g_fails ? 1 : 0;
}
