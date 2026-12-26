// Unit test and verification harness for pure C11 KRBOT1 loader and MLP forward pass.
// Supports:
//   1. Default self-test mode (no args): loader validation, negative tests, perception invariant (AC-01).
//   2. Parity mode (--parity <model.krbot> <obs.f32> <out.f32> <count>): evaluates <count> 48-f32
//      observations and writes <count> 14-f32 outputs for exact comparison vs Rust PolicyNet.
//   3. Feature parity mode (--feature-sample): prints the 48 normalized floats for the canonical
//      verify_rust_parity.py sample vector.
#include <bot_policy.h>
#include <bot_sense.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

static void check(int cond, const char *msg) {
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_failures++;
    }
}

static void write_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t) (v & 0xffu);
    p[1] = (uint8_t) ((v >> 8) & 0xffu);
    p[2] = (uint8_t) ((v >> 16) & 0xffu);
    p[3] = (uint8_t) ((v >> 24) & 0xffu);
}

static void write_f32_le(uint8_t *p, float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    write_u32_le(p, bits);
}

static void make_valid_krbot(uint8_t *buf, float val) {
    memset(buf, 0, BOT_POLICY_FILE_BYTES);
    memcpy(buf, BOT_POLICY_MAGIC, BOT_POLICY_MAGIC_BYTES);
    write_u32_le(buf + 8, BOT_POLICY_OBS_DIM);
    write_u32_le(buf + 12, BOT_POLICY_HIDDEN1);
    write_u32_le(buf + 16, BOT_POLICY_HIDDEN2);
    write_u32_le(buf + 20, BOT_POLICY_ACT_DIM);
    for (int i = 0; i < BOT_POLICY_PARAM_COUNT; i++) {
        write_f32_le(buf + BOT_POLICY_HEADER_BYTES + (size_t) i * 4, val);
    }
}

static int run_feature_sample(void) {
    BotPolicyFeatures f = {
        .self_pos = {12.5f, 4.25f, -33.0f},
        .self_vel = {45.0f, -12.5f, -62.0f},
        .self_speed = 76.6094f,
        .on_ground = 0,
        .crouching = 1,
        .slide_timer = 0.175f,
        .can_slide = 0,
        .ammo_ratio = 0.65f,
        .hp_ratio = 0.85f,
        .reload_active = 0,
        .yaw = 1.2345f,
        .pitch = -0.321f,
        .has_enemy = 1,
        .enemy_rel_pos = {22.0f, 3.0f, -41.0f},
        .enemy_rel_vel = {-5.0f, 0.0f, 12.0f},
        .enemy_dist = 46.6f,
        .enemy_los = 1,
        .enemy_yaw_err = -0.42f,
        .enemy_pitch_err = 0.11f,
        .enemy_hp_ratio = 0.7f,
        .rays_8 = {0.9f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f, 0.2f},
        .weapon_class = 3.0f,
        .weapon_range = 140.0f,
        .bhop_chain = 4.0f,
        .arc_clearance = 0.92f,
        .threat_yaw_err = 0.25f,
        .goal_dist = 88.0f,
        .goal_yaw_err = -0.6f,
        .next_turn_angle = 0.4f,
        .stuck_ratio = 0.05f,
        .behavior_code = 0.5f,
        .air_time = 0.42f,
        .strafe_phase = 1.7f,
    };
    float obs[BOT_POLICY_OBS_DIM];
    bot_policy_build_features(&f, obs);
    printf("[");
    for (int i = 0; i < BOT_POLICY_OBS_DIM; i++) {
        if (i > 0) printf(",");
        printf("%.9g", (double) obs[i]);
    }
    printf("]\n");
    return 0;
}

static int run_parity(const char *krbot_path, const char *obs_path, const char *out_path, int count) {
    static BotPolicyNet net;
    char err[256] = "";
    if (bot_policy_load_file(&net, krbot_path, err, sizeof(err)) != 0) {
        fprintf(stderr, "load failed: %s\n", err);
        return 2;
    }
    FILE *fin = fopen(obs_path, "rb");
    if (!fin) {
        fprintf(stderr, "failed to open obs file: %s\n", obs_path);
        return 2;
    }
    FILE *fout = fopen(out_path, "wb");
    if (!fout) {
        fclose(fin);
        fprintf(stderr, "failed to open out file: %s\n", out_path);
        return 2;
    }
    for (int s = 0; s < count; s++) {
        float obs[BOT_POLICY_OBS_DIM];
        float act[BOT_POLICY_ACT_DIM];
        if (fread(obs, sizeof(float), BOT_POLICY_OBS_DIM, fin) != BOT_POLICY_OBS_DIM) {
            fprintf(stderr, "short read on obs sample %d\n", s);
            fclose(fin);
            fclose(fout);
            return 2;
        }
        bot_policy_forward(&net, obs, act);
        if (fwrite(act, sizeof(float), BOT_POLICY_ACT_DIM, fout) != BOT_POLICY_ACT_DIM) {
            fprintf(stderr, "short write on out sample %d\n", s);
            fclose(fin);
            fclose(fout);
            return 2;
        }
    }
    fclose(fin);
    fclose(fout);
    return 0;
}

static void run_selftest(void) {
    static uint8_t buf[BOT_POLICY_FILE_BYTES];
    static BotPolicyNet net;
    char err[256];

    // 1. Default global policy must be OFF.
    check(!bot_policy_is_enabled(), "default global policy must be disabled");

    // 2. Valid load.
    make_valid_krbot(buf, 0.01f);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) == 0, "valid KRBOT1 should load");
    check(net.loaded == 1, "net.loaded must be 1 after valid load");

    // 3. Reject bad magic.
    buf[0] = 'X';
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) != 0, "bad magic must fail");
    check(net.loaded == 0, "net.loaded must be 0 after failed load");

    // 4. Reject bad architecture dim.
    make_valid_krbot(buf, 0.01f);
    write_u32_le(buf + 8, 49);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) != 0, "bad obs_dim must fail");

    // 5. Reject truncated payload.
    make_valid_krbot(buf, 0.01f);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf) - 4, err, sizeof(err)) != 0, "truncated payload must fail");

    // 6. Reject NaN / Inf / extreme weight (> 100.0).
    make_valid_krbot(buf, 0.0f);
    write_f32_le(buf + BOT_POLICY_HEADER_BYTES, NAN);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) != 0, "NaN weight must fail");

    make_valid_krbot(buf, 0.0f);
    write_f32_le(buf + BOT_POLICY_HEADER_BYTES, INFINITY);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) != 0, "Inf weight must fail");

    make_valid_krbot(buf, 0.0f);
    write_f32_le(buf + BOT_POLICY_HEADER_BYTES, 100.5f);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) != 0, "weight > 100.0 must fail");

    // 7. Perception invariant (AC-01): unperceived or null target holds aim unchanged,
    //    and moving spoofed raw Player.position produces 0.0 aim delta.
    make_valid_krbot(buf, 0.01f);
    check(bot_policy_load_bytes(&net, buf, sizeof(buf), err, sizeof(err)) == 0, "reload valid KRBOT1");

    BotSense sense;
    bot_sense_reset(&sense);
    sense.aim_yaw = 0.25f;
    sense.aim_pitch = -0.05f;
    sense.aim_valid = 1;

    BotSenseProfile prof = bot_sense_profile(1.0f, 50.0f);
    Player self = {0};
    self.uid = 1;
    self.height = 11.0f;
    self.max_health = 100.0f;
    self.health = 100.0f;
    self.on_ground = 1;

    Player ghost = {0};
    ghost.uid = 99;
    ghost.position = (vec3) {0.0f, 0.0f, -300.0f};
    ghost.height = 11.0f;

    float wy1 = 0.0f, wp1 = 0.0f, wy2 = 0.0f, wp2 = 0.0f;
    vec3 fallback = {0.0f, 0.0f, 0.0f};

    // Null target refused.
    bot_policy_aim(&net, &sense, &prof, &self, NULL, 1, fallback, 16.0f, &wy1, &wp1);
    check(fabsf(wy1 - 0.25f) < 1e-7f && fabsf(wp1 - (-0.05f)) < 1e-7f, "null target must hold aim");

    // Unperceived target refused even when caller passes visible=1.
    bot_policy_aim(&net, &sense, &prof, &self, &ghost, 1, fallback, 16.0f, &wy1, &wp1);
    check(fabsf(wy1 - 0.25f) < 1e-7f && fabsf(wp1 - (-0.05f)) < 1e-7f, "unperceived target must hold aim");

    // Move spoofed raw Player.position behind bot: delta must be 0.0.
    ghost.position = (vec3) {0.0f, 0.0f, 500.0f};
    bot_policy_aim(&net, &sense, &prof, &self, &ghost, 1, fallback, 16.0f, &wy2, &wp2);
    check(wy1 == wy2 && wp1 == wp2, "moving unperceived Player.position must yield 0.0 delta");

    // Perceived target: spoofing raw Player.position must not change policy aim output.
    sense.threats[0].uid = 99;
    sense.threats[0].known = (vec3) {120.0f, 0.0f, -200.0f};
    sense.threats[0].velocity = (vec3) {5.0f, 0.0f, -2.0f};
    sense.threats[0].visible = 1;
    sense.threats[0].part = BOT_AIM_CHEST;
    sense.threats[0].known_at = 0.0f;

    float obs_a[BOT_POLICY_OBS_DIM], obs_b[BOT_POLICY_OBS_DIM];
    float act_a[BOT_POLICY_ACT_DIM], act_b[BOT_POLICY_ACT_DIM];
    ghost.position = (vec3) {120.0f, 0.0f, -200.0f};
    bot_policy_build_perceived_features(&sense, &self, &sense.threats[0], 1, obs_a);
    bot_policy_forward(&net, obs_a, act_a);
    ghost.position = (vec3) {-999.0f, 200.0f, 999.0f};
    bot_policy_build_perceived_features(&sense, &self, &sense.threats[0], 1, obs_b);
    bot_policy_forward(&net, obs_b, act_b);
    float max_spoof_delta = 0.0f;
    for (int i = 0; i < BOT_POLICY_ACT_DIM; i++) {
        const float d = fabsf(act_a[i] - act_b[i]);
        if (d > max_spoof_delta) max_spoof_delta = d;
    }
    check(max_spoof_delta == 0.0f, "spoofed raw Player.position must produce 0.0 delta for perceived threat");

    // Verify bot_policy_aim ignores spoofed raw Player.position when threat is known.
    sense.aim_yaw = 0.1f;
    sense.aim_pitch = 0.0f;
    sense.aim_valid = 1;
    sense.aim_cur_valid = 0;
    ghost.position = (vec3) {120.0f, 0.0f, -200.0f};
    bot_policy_aim(&net, &sense, &prof, &self, &ghost, 1, fallback, 16.0f, &wy1, &wp1);
    sense.aim_yaw = 0.1f;
    sense.aim_pitch = 0.0f;
    sense.aim_valid = 1;
    sense.aim_cur_valid = 0;
    ghost.position = (vec3) {-999.0f, 200.0f, 999.0f};
    bot_policy_aim(&net, &sense, &prof, &self, &ghost, 1, fallback, 16.0f, &wy2, &wp2);
    check(wy1 == wy2 && wp1 == wp2, "bot_policy_aim must ignore spoofed raw Player.position");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--feature-sample") == 0) {
        return run_feature_sample();
    }
    if (argc == 6 && strcmp(argv[1], "--parity") == 0) {
        const int count = atoi(argv[5]);
        if (count <= 0) {
            fprintf(stderr, "invalid sample count: %s\n", argv[5]);
            return 2;
        }
        return run_parity(argv[2], argv[3], argv[4], count);
    }
    run_selftest();
    if (g_failures > 0) {
        fprintf(stderr, "bot_policy_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("bot_policy_test: Test OK\n");
    return 0;
}
