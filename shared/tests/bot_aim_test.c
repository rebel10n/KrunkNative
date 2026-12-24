// Aim model verification and measurement test (shared/src/bot_sense.c, bots.c).
// Measures reaction latency, p95/max yaw and pitch angular speeds, overshoot ratio,
// distance and angular-velocity error growth, per-bot RNG diversity, config clamps,
// hit rates at 200 ms and 500 ms after acquisition, and the aim perception rule.
#include <bots.h>
#include <bot_sense.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979323846f

static int g_failures = 0;

#define CHECK(cond, ...)                                                                        \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                         \
            printf(__VA_ARGS__);                                                                \
            printf("\n");                                                                       \
            g_failures++;                                                                       \
        }                                                                                       \
    } while (0)

static float angle_delta(const float from, const float to) {
    return atan2f(sinf(to - from), cosf(to - from));
}

static void true_angles(const vec3 eye, const vec3 target_pos, const float height, float *yaw, float *pitch) {
    const vec3 pt = {target_pos.x, target_pos.y + height * 0.6f, target_pos.z};
    const double p = eye.x - pt.x, q = eye.y - pt.y, u = eye.z - pt.z;
    *pitch = (float) -atan2(q, sqrt(p * p + u * u));
    *yaw = (float) -atan2(-p, u);
}

static int cmp_float(const void *a, const void *b) {
    const float fa = *(const float *) a, fb = *(const float *) b;
    return (fa > fb) - (fa < fb);
}

static void init_player(Player *p, const int uid, const vec3 pos, const int team) {
    memset(p, 0, sizeof(*p));
    p->uid = uid;
    p->active = 1;
    p->health = 100.0f;
    p->max_health = 100;
    p->height = 11.0f;
    p->team = team;
    p->position = pos;
}

static void seed_perceived_threat(BotSense *sense, const Player *target, const int visible, const int part) {
    BotThreat *t = &sense->threats[0];
    memset(t, 0, sizeof(*t));
    t->uid = target->uid;
    t->known = target->position;
    t->known_at = sense->time;
    t->acquired_at = sense->time;
    t->aware_at = sense->time;
    t->visible = (unsigned char) (visible ? 1 : 0);
    t->visible_at = visible ? sense->time : -1.0f;
    t->visible_since = visible ? sense->time : -1.0f;
    t->reacquired_at = -1.0f;
    t->sample_at = -1.0f;
    t->hit_at = -1.0f;
    t->part = (unsigned char) part;
}

int main(void) {
    Player self, target_a, target_b;
    init_player(&self, 1, (vec3) {0.0f, 0.0f, 0.0f}, 1);
    init_player(&target_a, 2, (vec3) {0.0f, 0.0f, -300.0f}, 2);
    // Target B at ~0.6 rad yaw and elevated pitch relative to target A.
    init_player(&target_b, 3, (vec3) {170.0f, 75.0f, -248.0f}, 2);

    const vec3 eye = {self.position.x, self.position.y + self.height - game_constants.camera_height, self.position.z};
    float b_true_yaw = 0.0f, b_true_pitch = 0.0f;
    true_angles(eye, target_b.position, self.height, &b_true_yaw, &b_true_pitch);

    const BotSenseProfile normal = bot_sense_profile(BOT_DIFFICULTY_NORMAL, 50.0f);
    const BotSenseProfile easy = bot_sense_profile(BOT_DIFFICULTY_EASY, 25.0f);
    const BotSenseProfile hard = bot_sense_profile(BOT_DIFFICULTY_HARD, 85.0f);
    const BotSenseProfile maxp = bot_sense_profile(BOT_DIFFICULTY_MAX, 100.0f);

    // 1. Reaction latency, yaw/pitch angular speed limits, overshoot & settle on normal flick.
    printf("[aim_flick_metrics]\n");
    const BotSenseProfile *tiers[] = {&easy, &normal, &hard, &maxp};
    const char *tier_names[] = {"easy", "normal", "hard", "max"};
    const float dt = 16.0f;

    for (int ti = 0; ti < 4; ti++) {
        const BotSenseProfile *p = tiers[ti];
        BotSense sense;
        bot_sense_reset(&sense);
        bot_sense_seed_rng(&sense, 1000u + (uint32_t) ti);
        seed_perceived_threat(&sense, &target_a, 1, BOT_AIM_CHEST);
        float y = 0.0f, pt = 0.0f;
        bot_sense_aim(&sense, p, &self, &target_a, 1, target_a.position, dt, &y, &pt);
        const float start_yaw = y, start_pitch = pt;

        // Cold acquisition test (reset engagement clock so full aim_latency_ms applies).
        sense.has_engaged = 0;
        sense.aim_uid = -1;
        seed_perceived_threat(&sense, &target_b, 1, BOT_AIM_CHEST);
        const float disp_yaw = angle_delta(start_yaw, b_true_yaw);
        float prev_y = y, prev_pt = pt;
        float latency_ms = -1.0f;
        float yaw_rates[128], pitch_rates[128];
        int nr = 0;
        float max_yaw_rate = 0.0f, max_pitch_rate = 0.0f;
        float max_overshoot = 0.0f;
        float err_200 = 0.0f, err_500 = 0.0f, err_1200 = 0.0f;

        for (int step = 0; step < 80; step++) {
            const float t_ms = (float) (step + 1) * dt;
            sense.time += dt;
            bot_sense_aim(&sense, p, &self, &target_b, 1, target_b.position, dt, &y, &pt);
            const float dy = fabsf(angle_delta(prev_y, y));
            const float dp = fabsf(pt - prev_pt);
            if (latency_ms < 0.0f && (dy > 1e-4f || dp > 1e-4f)) latency_ms = t_ms;
            const float yr = dy / dt, pr = dp / dt;
            if (yr > max_yaw_rate) max_yaw_rate = yr;
            if (pr > max_pitch_rate) max_pitch_rate = pr;
            if (nr < 128 && (yr > 1e-5f || pr > 1e-5f)) {
                yaw_rates[nr] = yr;
                pitch_rates[nr] = pr;
                nr++;
            }
            const float past = angle_delta(b_true_yaw, y) * (disp_yaw >= 0.0f ? 1.0f : -1.0f);
            const float ov_ratio = fabsf(disp_yaw) > 0.05f ? past / fabsf(disp_yaw) : 0.0f;
            if (ov_ratio > max_overshoot) max_overshoot = ov_ratio;
            prev_y = y;
            prev_pt = pt;
        }
        // Average error at 200 / 500 / 1200 ms across 16 seeds so settle check is non-flaky.
        for (int s = 0; s < 16; s++) {
            BotSense sm;
            bot_sense_reset(&sm);
            bot_sense_seed_rng(&sm, 2000u + (uint32_t) ti * 50u + (uint32_t) s);
            seed_perceived_threat(&sm, &target_a, 1, BOT_AIM_CHEST);
            float sy = 0.0f, sp = 0.0f;
            bot_sense_aim(&sm, p, &self, &target_a, 1, target_a.position, dt, &sy, &sp);
            sm.has_engaged = 0;
            sm.aim_uid = -1;
            seed_perceived_threat(&sm, &target_b, 1, BOT_AIM_CHEST);
            for (int step = 0; step < 80; step++) {
                sm.time += dt;
                bot_sense_aim(&sm, p, &self, &target_b, 1, target_b.position, dt, &sy, &sp);
                // Marksman tiers (aim_error_locked < 0.015) deliberately transition from chest to head after 400 ms.
                const BotAimPart ref_part = (p->aim_error_locked < 0.015f && sm.lock_ms > 400.0f) ? BOT_AIM_HEAD : BOT_AIM_CHEST;
                const vec3 rpt = bot_sense_threat_aim_part(&sm.threats[0], self.height, ref_part);
                const double rpx = eye.x - rpt.x, rpy = eye.y - rpt.y, rpz = eye.z - rpt.z;
                const float ref_pitch = (float) -atan2(rpy, sqrt(rpx * rpx + rpz * rpz));
                const float ref_yaw = (float) -atan2(-rpx, rpz);
                const float e = hypotf(angle_delta(ref_yaw, sy), sp - ref_pitch);
                if (step == 12) err_200 += e;
                if (step == 30) err_500 += e;
                if (step == 74) err_1200 += e;
            }
        }
        err_200 /= 16.0f;
        err_500 /= 16.0f;
        err_1200 /= 16.0f;
        qsort(yaw_rates, (size_t) nr, sizeof(float), cmp_float);
        qsort(pitch_rates, (size_t) nr, sizeof(float), cmp_float);
        const float p95_yr = nr > 0 ? yaw_rates[(int) ((float) (nr - 1) * 0.95f)] : 0.0f;
        const float p95_pr = nr > 0 ? pitch_rates[(int) ((float) (nr - 1) * 0.95f)] : 0.0f;
        printf("  tier=%-6s latency=%.0fms p95_yaw=%.4f p95_pitch=%.4f max_yaw=%.4f max_pitch=%.4f ov_ratio=%.3f err@200=%.3f err@500=%.3f err@1200=%.3f\n",
               tier_names[ti], latency_ms, p95_yr, p95_pr, max_yaw_rate, max_pitch_rate, max_overshoot, err_200, err_500, err_1200);
        CHECK(latency_ms >= p->aim_latency_ms - dt && latency_ms <= p->aim_latency_ms + dt * 2.0f,
              "tier %s latency %.0f outside expected ~%.0f ms", tier_names[ti], latency_ms, p->aim_latency_ms);
        CHECK(max_yaw_rate <= p->track_rate + 1e-4f, "tier %s yaw rate %.4f exceeded limit %.4f", tier_names[ti], max_yaw_rate, p->track_rate);
        CHECK(max_pitch_rate <= p->aim_pitch_rate + 1e-4f, "tier %s pitch rate %.4f exceeded limit %.4f", tier_names[ti], max_pitch_rate, p->aim_pitch_rate);
        CHECK(err_1200 <= err_200, "tier %s settled after flick (%.3f -> %.3f)", tier_names[ti], err_200, err_1200);
        if (ti < 3) {
            CHECK(max_overshoot > 0.01f, "tier %s produced measurable overshoot (%.3f)", tier_names[ti], max_overshoot);
        }
        CHECK(max_overshoot <= p->aim_overshoot * 1.8f + 0.08f, "tier %s overshoot %.3f within bound", tier_names[ti], max_overshoot);
    }

    // 2. Hit rate at 200 ms and 500 ms across 64 seeded trials on normal tier.
    printf("[aim_hit_rate]\n");
    const float hit_radius_rad = 0.055f; // approximate torso half-angle at 300 u
    for (int ti = 0; ti < 4; ti++) {
        const BotSenseProfile *p = tiers[ti];
        int hits_200 = 0, hits_500 = 0;
        const int trials = 64;
        for (int s = 0; s < trials; s++) {
            BotSense sense;
            bot_sense_reset(&sense);
            bot_sense_seed_rng(&sense, 4200u + (uint32_t) ti * 100u + (uint32_t) s);
            seed_perceived_threat(&sense, &target_a, 1, BOT_AIM_CHEST);
            float y = 0.0f, pt = 0.0f;
            bot_sense_aim(&sense, p, &self, &target_a, 1, target_a.position, dt, &y, &pt);
            seed_perceived_threat(&sense, &target_b, 1, BOT_AIM_CHEST);
            for (int step = 0; step <= 31; step++) {
                sense.time += dt;
                bot_sense_aim(&sense, p, &self, &target_b, 1, target_b.position, dt, &y, &pt);
                const float err = hypotf(angle_delta(b_true_yaw, y), pt - b_true_pitch);
                if (step == 12 && err <= hit_radius_rad) hits_200++;
                if (step == 30 && err <= hit_radius_rad) hits_500++;
            }
        }
        printf("  tier=%-6s hit@200ms=%.1f%% (%d/%d) hit@500ms=%.1f%% (%d/%d)\n",
               tier_names[ti], 100.0f * (float) hits_200 / trials, hits_200, trials,
               100.0f * (float) hits_500 / trials, hits_500, trials);
        CHECK(hits_500 >= hits_200, "tier %s hit rate improves from 200ms to 500ms (%d -> %d)", tier_names[ti], hits_200, hits_500);
    }

    // 3. Error grows with distance (300 u vs 1300 u on normal).
    printf("[aim_distance_error]\n");
    Player far_target;
    init_player(&far_target, 4, (vec3) {0.0f, 0.0f, -1300.0f}, 2);
    float near_err = 0.0f, far_err = 0.0f;
    float near_y, near_p, far_y, far_p;
    true_angles(eye, target_a.position, self.height, &near_y, &near_p);
    true_angles(eye, far_target.position, self.height, &far_y, &far_p);
    for (int s = 0; s < 32; s++) {
        BotSense sn, sf;
        bot_sense_reset(&sn);
        bot_sense_reset(&sf);
        bot_sense_seed_rng(&sn, 7000u + (uint32_t) s);
        bot_sense_seed_rng(&sf, 7000u + (uint32_t) s);
        seed_perceived_threat(&sn, &target_a, 1, BOT_AIM_CHEST);
        seed_perceived_threat(&sf, &far_target, 1, BOT_AIM_CHEST);
        float yn = 0.0f, pn = 0.0f, yf = 0.0f, pf = 0.0f;
        for (int step = 0; step < 30; step++) {
            bot_sense_aim(&sn, &normal, &self, &target_a, 1, target_a.position, dt, &yn, &pn);
            bot_sense_aim(&sf, &normal, &self, &far_target, 1, far_target.position, dt, &yf, &pf);
        }
        near_err += hypotf(angle_delta(near_y, yn), pn - near_p);
        far_err += hypotf(angle_delta(far_y, yf), pf - far_p);
    }
    near_err /= 32.0f;
    far_err /= 32.0f;
    printf("  near(300u)=%.4f rad  far(1300u)=%.4f rad  ratio=%.2fx\n", near_err, far_err, near_err > 1e-6f ? far_err / near_err : 0.0f);
    CHECK(far_err > near_err * 1.15f, "error grows with distance (%.4f -> %.4f)", near_err, far_err);

    // 4. Error grows with vertical target angular velocity (C11-08 + aim_ang_vel_gain).
    printf("[aim_angular_velocity_error]\n");
    float still_err = 0.0f, vert_err = 0.0f;
    for (int s = 0; s < 32; s++) {
        BotSense ss, sv;
        bot_sense_reset(&ss);
        bot_sense_reset(&sv);
        bot_sense_seed_rng(&ss, 8000u + (uint32_t) s);
        bot_sense_seed_rng(&sv, 8000u + (uint32_t) s);
        Player moving = target_a;
        seed_perceived_threat(&ss, &target_a, 1, BOT_AIM_CHEST);
        seed_perceived_threat(&sv, &moving, 1, BOT_AIM_CHEST);
        float ys = 0.0f, ps = 0.0f, yv = 0.0f, pv = 0.0f;
        for (int step = 0; step < 40; step++) {
            moving.position.y = sinf((float) step * 0.25f) * 90.0f;
            sv.threats[0].known = moving.position;
            bot_sense_aim(&ss, &normal, &self, &target_a, 1, target_a.position, dt, &ys, &ps);
            bot_sense_aim(&sv, &normal, &self, &moving, 1, moving.position, dt, &yv, &pv);
        }
        float ty_s, tp_s, ty_v, tp_v;
        true_angles(eye, target_a.position, self.height, &ty_s, &tp_s);
        true_angles(eye, moving.position, self.height, &ty_v, &tp_v);
        still_err += hypotf(angle_delta(ty_s, ys), ps - tp_s);
        vert_err += hypotf(angle_delta(ty_v, yv), pv - tp_v);
    }
    still_err /= 32.0f;
    vert_err /= 32.0f;
    printf("  still=%.4f rad  vertical_moving=%.4f rad\n", still_err, vert_err);
    CHECK(vert_err > still_err, "error grows with vertical angular velocity (%.4f -> %.4f)", still_err, vert_err);

    // 5. Per-bot error seed diversity: 8 bots in a lobby must not aim identically.
    printf("[aim_per_bot_seeds]\n");
    float yaws[8], pitches[8];
    for (int i = 0; i < 8; i++) {
        BotSense s;
        bot_sense_reset(&s);
        bot_sense_seed_rng(&s, (uint32_t) ((i + 1) * 2654435761u));
        seed_perceived_threat(&s, &target_a, 1, BOT_AIM_CHEST);
        for (int step = 0; step < 10; step++) {
            bot_sense_aim(&s, &normal, &self, &target_a, 1, target_a.position, dt, &yaws[i], &pitches[i]);
        }
    }
    int identical = 0;
    for (int i = 0; i < 8; i++) {
        for (int j = i + 1; j < 8; j++) {
            if (fabsf(yaws[i] - yaws[j]) < 1e-6f && fabsf(pitches[i] - pitches[j]) < 1e-6f) identical++;
        }
    }
    printf("  identical pairs among 8 bots: %d/28\n", identical);
    CHECK(identical == 0, "all 8 bots must have distinct aim errors (found %d identical pairs)", identical);

    // 6. Clamps and bot_parse_assignments overrides.
    printf("[aim_clamps_and_config]\n");
    BotSenseProfile clamped = bot_sense_profile(BOT_DIFFICULTY_NORMAL, 50.0f);
    bot_sense_apply_overrides(&clamped, 99999.0f, 5.0f, 10.0f, 50.0f);
    CHECK(clamped.aim_latency_ms == BOT_SENSE_AIM_LATENCY_MAX_MS, "latency clamped max");
    CHECK(clamped.aim_overshoot == BOT_SENSE_AIM_OVERSHOOT_MAX, "overshoot clamped max");
    CHECK(clamped.aim_pitch_rate == BOT_SENSE_AIM_PITCH_RATE_MAX, "pitch rate clamped max");
    CHECK(clamped.aim_dist_err == BOT_SENSE_AIM_DIST_ERR_MAX, "dist err clamped max");
    clamped.track_rate = 0.0f;
    clamped.aim_pitch_rate = 0.0f;
    clamped.aim_settle_ms = 0.0f;
    bot_sense_clamp_profile(&clamped);
    CHECK(clamped.track_rate == BOT_SENSE_AIM_YAW_RATE_MIN, "yaw rate clamped min");
    CHECK(clamped.aim_pitch_rate == BOT_SENSE_AIM_PITCH_RATE_MIN, "pitch rate clamped min");
    CHECK(clamped.aim_settle_ms == BOT_SENSE_AIM_SETTLE_MS_MIN, "settle ms clamped min");

    char *argv[] = {"aimLatencyMs=220", "aimOvershoot=0.25", "aimPitchRate=0.015", "aimDistErr=0.5"};
    BotAssignments a;
    bot_parse_assignments(4, argv, &a);
    CHECK(a.error[0] == '\0', "bot_parse_assignments accepted new aim keys (%s)", a.error);
    CHECK(fabsf(a.config.aim_latency_ms - 220.0f) < 0.01f, "parsed aimLatencyMs");
    CHECK(fabsf(a.config.aim_overshoot - 0.25f) < 0.001f, "parsed aimOvershoot");
    CHECK(fabsf(a.config.aim_pitch_rate - 0.015f) < 0.0001f, "parsed aimPitchRate");
    CHECK(fabsf(a.config.aim_dist_err - 0.5f) < 0.001f, "parsed aimDistErr");

    // 7. Perception rule: refuse unperceived target and never read raw target->position.
    printf("[aim_perception_rule]\n");
    BotSense sp;
    bot_sense_reset(&sp);
    bot_sense_seed_rng(&sp, 9999u);
    sp.aim_cur_yaw = 0.25f;
    sp.aim_cur_pitch = -0.05f;
    sp.aim_cur_valid = 1;
    Player unperceived;
    init_player(&unperceived, 99, (vec3) {-400.0f, 120.0f, -100.0f}, 2);
    float wy = 9.0f, wp = 9.0f;
    bot_sense_aim(&sp, &maxp, &self, &unperceived, 1, unperceived.position, dt, &wy, &wp);
    CHECK(fabsf(wy - 0.25f) < 1e-6f && fabsf(wp - (-0.05f)) < 1e-6f,
          "must NOT aim at unperceived target (got %.4f, %.4f)", wy, wp);

    // Perceived at old spot (target_a), raw Player.position teleported behind bot, t->visible=1.
    // Aim must stay near t->known (yaw ~0), NEVER snap to raw position (yaw ~PI).
    Player spoofed = target_a;
    seed_perceived_threat(&sp, &spoofed, 1, BOT_AIM_CHEST);
    spoofed.position = (vec3) {0.0f, 0.0f, 500.0f}; // behind bot: raw yaw would be PI
    sp.aim_cur_valid = 0;
    bot_sense_aim(&sp, &maxp, &self, &spoofed, 1, spoofed.position, dt, &wy, &wp);
    CHECK(fabsf(angle_delta(0.0f, wy)) < 0.1f,
          "must aim at perceived t->known (~0 rad), not raw target->position (got %.4f rad)", wy);

    // Previously perceived target now NOT visible (t->visible = 0): even if caller passes visible=1,
    // bot_sense_aim must use fallback, never spoofed raw target->position.
    sp.threats[0].visible = 0;
    sp.aim_cur_valid = 0;
    sp.aim_uid = -1;
    const vec3 fb = target_a.position;
    bot_sense_aim(&sp, &maxp, &self, &spoofed, 1, fb, dt, &wy, &wp);
    CHECK(fabsf(angle_delta(0.0f, wy)) < 0.1f,
          "when t->visible=0 must use fallback (~0 rad), not raw target->position (got %.4f rad)", wy);

    if (g_failures) {
        printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("Test OK\n");
    return 0;
}
