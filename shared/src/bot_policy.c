// Pure C11 KRBOT1 binary policy loader and MLP forward pass (shared/include/bot_policy.h).
// Keeps non-FMA left-to-right IEEE-754 float32 accumulation to match Rust engine/kr-bots
// PolicyNet::forward bit-for-bit (0.000e+00 scalar error).
#include <bot_policy.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma STDC FP_CONTRACT OFF

#define BP_PI 3.14159265358979323846f
#define BP_HALF_PI 1.57079632679489661923f

// Normalization constants matching engine/kr-bots/src/features.rs.
#define BP_POS_SCALE 100.0f
#define BP_VEL_SCALE 100.0f
#define BP_SPEED_SCALE 120.0f
#define BP_SLIDE_TIMER_SCALE 0.35f
#define BP_PITCH_SCALE BP_HALF_PI
#define BP_ENEMY_REL_POS_SCALE 100.0f
#define BP_ENEMY_REL_VEL_SCALE 50.0f
#define BP_ENEMY_DIST_SCALE 100.0f
#define BP_ENEMY_YAW_ERR_SCALE BP_PI
#define BP_ENEMY_PITCH_ERR_SCALE BP_HALF_PI
#define BP_WEAPON_CLASS_SCALE 15.0f
#define BP_WEAPON_RANGE_SCALE 200.0f
#define BP_BHOP_CHAIN_SCALE 10.0f
#define BP_THREAT_YAW_ERR_SCALE BP_PI
#define BP_GOAL_DIST_SCALE 100.0f
#define BP_GOAL_YAW_ERR_SCALE BP_PI
#define BP_NEXT_TURN_WEIGHT 0.25f
#define BP_AIR_TIME_SCALE 2.0f

BotPolicyNet g_bot_policy;

static void bp_set_err(char *err, size_t err_size, const char *msg) {
    if (!err || err_size == 0) return;
    snprintf(err, err_size, "%s", msg ? msg : "unknown error");
}

static uint32_t bp_read_u32_le(const uint8_t *p) {
    return ((uint32_t) p[0]) |
           ((uint32_t) p[1] << 8) |
           ((uint32_t) p[2] << 16) |
           ((uint32_t) p[3] << 24);
}

static float bp_read_f32_le(const uint8_t *p) {
    const uint32_t bits = bp_read_u32_le(p);
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static float bp_clamp_finite(float x, float lo, float hi) {
    if (!isfinite(x)) return 0.0f;
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static float bp_angle_delta(float from, float to) {
    float d = to - from;
    while (d > BP_PI) d -= 2.0f * BP_PI;
    while (d < -BP_PI) d += 2.0f * BP_PI;
    return d;
}

static vec3 bp_eye(const Player *p) {
    const float h = p->height > 1.0f ? p->height : 1.0f;
    return (vec3) {p->position.x, p->position.y + h - game_constants.camera_height, p->position.z};
}

static vec3 bp_threat_aim_part(const BotThreat *t, const float height_in, const BotAimPart part) {
    const float height = height_in > 1.0f ? height_in : 1.0f;
    switch (part) {
        case BOT_AIM_GUT: return (vec3) {t->known.x, t->known.y + height * 0.48f, t->known.z};
        case BOT_AIM_CHEST: return (vec3) {t->known.x, t->known.y + height * 0.6f, t->known.z};
        case BOT_AIM_HEAD: return (vec3) {t->known.x, t->known.y + height - 1.4f, t->known.z};
        case BOT_AIM_FEET: return (vec3) {t->known.x, t->known.y + height * 0.18f, t->known.z};
        default: return t->known;
    }
}

static void bp_drs(vec3 to, vec3 from, float *yaw, float *pitch) {
    const float dx = to.x - from.x;
    const float dy = to.y - from.y;
    const float dz = to.z - from.z;
    *yaw = atan2f(-dx, -dz);
    *pitch = atan2f(dy, kn_hypotf_inline(dx, dz));
}

void bot_policy_clear(BotPolicyNet *net) {
    if (!net) return;
    memset(net, 0, sizeof(*net));
}

int bot_policy_is_enabled(void) {
    return g_bot_policy.loaded ? 1 : 0;
}

static int bp_read_vec(const uint8_t *bytes, size_t *cursor, float *dst, size_t len, char *err, size_t err_size) {
    for (size_t i = 0; i < len; i++) {
        const float v = bp_read_f32_le(bytes + *cursor);
        if (!isfinite(v) || fabsf(v) > BOT_POLICY_MAX_ABS_WEIGHT) {
            if (err && err_size > 0) {
                snprintf(err, err_size, "invalid KRBOT1 float at offset %zu (must be finite and |v| <= %.1f)",
                         *cursor, (double) BOT_POLICY_MAX_ABS_WEIGHT);
            }
            return -1;
        }
        dst[i] = v;
        *cursor += 4;
    }
    return 0;
}

int bot_policy_load_bytes(BotPolicyNet *net, const uint8_t *bytes, size_t len, char *err, size_t err_size) {
    if (!net || !bytes) {
        bp_set_err(err, err_size, "null policy or buffer");
        return -1;
    }
    bot_policy_clear(net);
    if (len < BOT_POLICY_HEADER_BYTES) {
        bp_set_err(err, err_size, "KRBOT1 buffer too short");
        return -1;
    }
    if (memcmp(bytes, BOT_POLICY_MAGIC, BOT_POLICY_MAGIC_BYTES) != 0) {
        bp_set_err(err, err_size, "invalid KRBOT1 magic header");
        return -1;
    }
    const uint32_t obs = bp_read_u32_le(bytes + 8);
    const uint32_t h1 = bp_read_u32_le(bytes + 12);
    const uint32_t h2 = bp_read_u32_le(bytes + 16);
    const uint32_t act = bp_read_u32_le(bytes + 20);
    if (obs != BOT_POLICY_OBS_DIM || h1 != BOT_POLICY_HIDDEN1 ||
        h2 != BOT_POLICY_HIDDEN2 || act != BOT_POLICY_ACT_DIM) {
        if (err && err_size > 0) {
            snprintf(err, err_size, "KRBOT1 architecture mismatch: got (%u,%u,%u,%u), expected (%d,%d,%d,%d)",
                     obs, h1, h2, act, BOT_POLICY_OBS_DIM, BOT_POLICY_HIDDEN1, BOT_POLICY_HIDDEN2, BOT_POLICY_ACT_DIM);
        }
        return -1;
    }
    if (len != BOT_POLICY_FILE_BYTES) {
        if (err && err_size > 0) {
            snprintf(err, err_size, "KRBOT1 payload size mismatch: got %zu, expected %d", len, BOT_POLICY_FILE_BYTES);
        }
        return -1;
    }

    size_t cursor = BOT_POLICY_HEADER_BYTES;
    if (bp_read_vec(bytes, &cursor, net->w1, BOT_POLICY_W1_LEN, err, err_size) != 0 ||
        bp_read_vec(bytes, &cursor, net->b1, BOT_POLICY_HIDDEN1, err, err_size) != 0 ||
        bp_read_vec(bytes, &cursor, net->w2, BOT_POLICY_W2_LEN, err, err_size) != 0 ||
        bp_read_vec(bytes, &cursor, net->b2, BOT_POLICY_HIDDEN2, err, err_size) != 0 ||
        bp_read_vec(bytes, &cursor, net->w3, BOT_POLICY_W3_LEN, err, err_size) != 0 ||
        bp_read_vec(bytes, &cursor, net->b3, BOT_POLICY_ACT_DIM, err, err_size) != 0) {
        bot_policy_clear(net);
        return -1;
    }
    net->loaded = 1;
    return 0;
}

int bot_policy_load_file(BotPolicyNet *net, const char *path, char *err, size_t err_size) {
    if (!net || !path || !path[0]) {
        bp_set_err(err, err_size, "empty policy path");
        return -1;
    }
    bot_policy_clear(net);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (err && err_size > 0) snprintf(err, err_size, "failed to open policy file: %s", path);
        return -1;
    }
    uint8_t buf[BOT_POLICY_FILE_BYTES + 1];
    const size_t nread = fread(buf, 1, sizeof(buf), fp);
    const int ferr = ferror(fp);
    fclose(fp);
    if (ferr) {
        if (err && err_size > 0) snprintf(err, err_size, "failed to read policy file: %s", path);
        return -1;
    }
    if (nread != BOT_POLICY_FILE_BYTES) {
        if (err && err_size > 0) {
            snprintf(err, err_size, "KRBOT1 file size mismatch: got %zu, expected %d", nread, BOT_POLICY_FILE_BYTES);
        }
        return -1;
    }
    if (bot_policy_load_bytes(net, buf, nread, err, err_size) != 0) return -1;
    snprintf(net->path, sizeof(net->path), "%s", path);
    return 0;
}

void bot_policy_build_features(const BotPolicyFeatures *f, float o[BOT_POLICY_OBS_DIM]) {
    const float yaw_sin = isfinite(f->yaw) ? sinf(f->yaw) : 0.0f;
    const float yaw_cos = isfinite(f->yaw) ? cosf(f->yaw) : 1.0f;
    o[0] = bp_clamp_finite(f->self_pos[0] / BP_POS_SCALE, -5.0f, 5.0f);
    o[1] = bp_clamp_finite(f->self_pos[1] / BP_POS_SCALE, -5.0f, 5.0f);
    o[2] = bp_clamp_finite(f->self_pos[2] / BP_POS_SCALE, -5.0f, 5.0f);
    o[3] = bp_clamp_finite(f->self_vel[0] / BP_VEL_SCALE, -3.0f, 3.0f);
    o[4] = bp_clamp_finite(f->self_vel[1] / BP_VEL_SCALE, -3.0f, 3.0f);
    o[5] = bp_clamp_finite(f->self_vel[2] / BP_VEL_SCALE, -3.0f, 3.0f);
    o[6] = bp_clamp_finite(f->self_speed / BP_SPEED_SCALE, 0.0f, 3.0f);
    o[7] = f->on_ground ? 1.0f : 0.0f;
    o[8] = f->crouching ? 1.0f : 0.0f;
    o[9] = bp_clamp_finite(f->slide_timer / BP_SLIDE_TIMER_SCALE, 0.0f, 1.0f);
    o[10] = f->can_slide ? 1.0f : 0.0f;
    o[11] = bp_clamp_finite(f->ammo_ratio, 0.0f, 1.0f);
    o[12] = bp_clamp_finite(f->hp_ratio, 0.0f, 1.0f);
    o[13] = f->reload_active ? 1.0f : 0.0f;
    o[14] = yaw_sin;
    o[15] = yaw_cos;
    o[16] = bp_clamp_finite(f->pitch / BP_PITCH_SCALE, -1.0f, 1.0f);
    o[17] = f->has_enemy ? 1.0f : 0.0f;
    o[18] = bp_clamp_finite(f->enemy_rel_pos[0] / BP_ENEMY_REL_POS_SCALE, -3.0f, 3.0f);
    o[19] = bp_clamp_finite(f->enemy_rel_pos[1] / BP_ENEMY_REL_POS_SCALE, -3.0f, 3.0f);
    o[20] = bp_clamp_finite(f->enemy_rel_pos[2] / BP_ENEMY_REL_POS_SCALE, -3.0f, 3.0f);
    o[21] = bp_clamp_finite(f->enemy_rel_vel[0] / BP_ENEMY_REL_VEL_SCALE, -3.0f, 3.0f);
    o[22] = bp_clamp_finite(f->enemy_rel_vel[1] / BP_ENEMY_REL_VEL_SCALE, -3.0f, 3.0f);
    o[23] = bp_clamp_finite(f->enemy_rel_vel[2] / BP_ENEMY_REL_VEL_SCALE, -3.0f, 3.0f);
    o[24] = bp_clamp_finite(f->enemy_dist / BP_ENEMY_DIST_SCALE, 0.0f, 3.0f);
    o[25] = f->enemy_los ? 1.0f : 0.0f;
    o[26] = bp_clamp_finite(f->enemy_yaw_err / BP_ENEMY_YAW_ERR_SCALE, -1.0f, 1.0f);
    o[27] = bp_clamp_finite(f->enemy_pitch_err / BP_ENEMY_PITCH_ERR_SCALE, -1.0f, 1.0f);
    o[28] = bp_clamp_finite(f->enemy_hp_ratio, 0.0f, 1.0f);
    for (int i = 0; i < 8; i++) {
        o[29 + i] = bp_clamp_finite(f->rays_8[i], 0.0f, 1.0f);
    }
    o[37] = bp_clamp_finite(f->weapon_class / BP_WEAPON_CLASS_SCALE, 0.0f, 1.0f);
    o[38] = bp_clamp_finite(f->weapon_range / BP_WEAPON_RANGE_SCALE, 0.0f, 2.0f);
    o[39] = bp_clamp_finite(f->bhop_chain / BP_BHOP_CHAIN_SCALE, 0.0f, 2.0f);
    o[40] = bp_clamp_finite(f->arc_clearance, 0.0f, 1.0f);
    o[41] = bp_clamp_finite(f->threat_yaw_err / BP_THREAT_YAW_ERR_SCALE, -1.0f, 1.0f);
    o[42] = bp_clamp_finite(f->goal_dist / BP_GOAL_DIST_SCALE, 0.0f, 3.0f);
    o[43] = bp_clamp_finite((f->goal_yaw_err + f->next_turn_angle * BP_NEXT_TURN_WEIGHT) / BP_GOAL_YAW_ERR_SCALE, -1.0f, 1.0f);
    o[44] = bp_clamp_finite(f->stuck_ratio, 0.0f, 1.0f);
    o[45] = bp_clamp_finite(f->behavior_code, 0.0f, 1.0f);
    o[46] = bp_clamp_finite(f->air_time / BP_AIR_TIME_SCALE, 0.0f, 1.0f);
    o[47] = isfinite(f->strafe_phase) ? sinf(f->strafe_phase) : 0.0f;
}

void bot_policy_build_perceived_features(const BotSense *sense, const Player *self, const BotThreat *threat,
                                         const int really_visible, float out[BOT_POLICY_OBS_DIM]) {
    BotPolicyFeatures f;
    memset(&f, 0, sizeof(f));
    for (int i = 0; i < 8; i++) f.rays_8[i] = 1.0f;
    f.arc_clearance = 1.0f;
    f.enemy_dist = 100.0f;
    f.enemy_hp_ratio = 1.0f;
    f.hp_ratio = 1.0f;
    f.ammo_ratio = 1.0f;
    f.weapon_range = 100.0f;
    f.can_slide = 1;
    f.on_ground = 1;

    if (self) {
        const float cur_yaw = (sense && sense->aim_cur_valid) ? sense->aim_cur_yaw : ((sense && sense->aim_valid) ? sense->aim_yaw : 0.0f);
        const float cur_pitch = (sense && sense->aim_cur_valid) ? sense->aim_cur_pitch : ((sense && sense->aim_valid) ? sense->aim_pitch : 0.0f);
        f.self_pos[0] = self->position.x;
        f.self_pos[1] = self->position.y;
        f.self_pos[2] = self->position.z;
        f.self_vel[0] = self->velocity.x;
        f.self_vel[1] = self->velocity.y;
        f.self_vel[2] = self->velocity.z;
        f.self_speed = sqrtf(f.self_vel[0] * f.self_vel[0] + f.self_vel[1] * f.self_vel[1] + f.self_vel[2] * f.self_vel[2]);
        f.on_ground = self->on_ground ? 1 : 0;
        f.crouching = self->crouch_val > 0.25f ? 1 : 0;
        f.slide_timer = self->slide_timer / 1000.0f;
        f.can_slide = self->can_slide_timer <= 0.0f ? 1 : 0;
        f.hp_ratio = self->max_health > 0.0f ? self->health / self->max_health : 1.0f;
        if (self->weapon && self->weapon->ammo > 0 && self->ammo &&
            self->loadout_index >= 0 && self->loadout_index < self->loadout_size) {
            f.ammo_ratio = (float) self->ammo[self->loadout_index] / (float) self->weapon->ammo;
            f.weapon_range = self->weapon->range > 0.0f ? self->weapon->range : 100.0f;
        }
        f.reload_active = self->reload_timer > 0.0f ? 1 : 0;
        f.yaw = cur_yaw;
        f.pitch = cur_pitch;
    }

    // Strict perception invariant: read enemy state ONLY from BotThreat, never from Player.
    if (self && threat) {
        const float self_h = self->height > 1.0f ? self->height : 1.0f;
        const BotAimPart part = threat->part < BOT_AIM_PARTS ? (BotAimPart) threat->part : BOT_AIM_CHEST;
        const vec3 eye = bp_eye(self);
        const vec3 pt = bp_threat_aim_part(threat, self_h, part);
        const float dx = pt.x - eye.x;
        const float dy = pt.y - eye.y;
        const float dz = pt.z - eye.z;
        float tyaw = 0.0f, tpitch = 0.0f;
        bp_drs(pt, eye, &tyaw, &tpitch);

        f.has_enemy = 1;
        f.enemy_rel_pos[0] = dx;
        f.enemy_rel_pos[1] = dy;
        f.enemy_rel_pos[2] = dz;
        f.enemy_rel_vel[0] = threat->velocity.x - self->velocity.x;
        f.enemy_rel_vel[1] = threat->velocity.y - self->velocity.y;
        f.enemy_rel_vel[2] = threat->velocity.z - self->velocity.z;
        f.enemy_dist = sqrtf(dx * dx + dy * dy + dz * dz);
        f.enemy_los = really_visible ? 1 : 0;
        f.enemy_yaw_err = bp_angle_delta(f.yaw, tyaw);
        f.enemy_pitch_err = tpitch - f.pitch;
        f.enemy_hp_ratio = 1.0f;
    }

    bot_policy_build_features(&f, out);
}

// Exact non-FMA left-to-right accumulation matching Rust DenseLayer::forward_into.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((optimize("fp-contract=off")))
#endif
static void bp_dense_forward(const float *weight, const float *bias, int in_dim, int out_dim,
                             const float *input, float *output, int relu) {
    for (int o = 0; o < out_dim; o++) {
        const float *row = weight + (size_t) o * (size_t) in_dim;
        float acc = bias[o];
        for (int i = 0; i < in_dim; i++) {
            const float prod = row[i] * input[i];
            acc = acc + prod;
        }
        if (relu && acc < 0.0f) acc = 0.0f;
        output[o] = acc;
    }
}

void bot_policy_forward(const BotPolicyNet *net, const float obs[BOT_POLICY_OBS_DIM], float out[BOT_POLICY_ACT_DIM]) {
    if (!net || !net->loaded || !obs || !out) return;
    float h1[BOT_POLICY_HIDDEN1];
    float h2[BOT_POLICY_HIDDEN2];
    bp_dense_forward(net->w1, net->b1, BOT_POLICY_OBS_DIM, BOT_POLICY_HIDDEN1, obs, h1, 1);
    bp_dense_forward(net->w2, net->b2, BOT_POLICY_HIDDEN1, BOT_POLICY_HIDDEN2, h1, h2, 1);
    bp_dense_forward(net->w3, net->b3, BOT_POLICY_HIDDEN2, BOT_POLICY_ACT_DIM, h2, out, 0);
}

void bot_policy_aim(const BotPolicyNet *net, BotSense *sense, const BotSenseProfile *profile, const Player *self,
                    const Player *target, const int visible, const vec3 fallback, const float dt,
                    float *want_yaw, float *want_pitch) {
    if (!net || !net->loaded) {
        bot_sense_aim(sense, profile, self, target, visible, fallback, dt, want_yaw, want_pitch);
        return;
    }
    const BotThreat *t = target ? bot_sense_threat(sense, target->uid) : NULL;
    // Perception invariant (AC-01): refuse to aim at any target missing from the perceived BotThreat set.
    if (!t) {
        *want_yaw = sense->aim_cur_valid ? sense->aim_cur_yaw : (sense->aim_valid ? sense->aim_yaw : 0.0f);
        *want_pitch = sense->aim_cur_valid ? sense->aim_cur_pitch : (sense->aim_valid ? sense->aim_pitch : 0.0f);
        return;
    }
    if (sense->aim_uid != t->uid) {
        sense->aim_uid = t->uid;
        sense->lock_ms = 0.0f;
        sense->unseen_ms = 0.0f;
    }
    const int really_visible = visible && t->visible;
    if (really_visible) {
        sense->lock_ms += dt;
        sense->unseen_ms = 0.0f;
    } else {
        sense->unseen_ms += dt;
        if (sense->unseen_ms > 300.0f) sense->lock_ms = 0.0f;
    }

    float obs[BOT_POLICY_OBS_DIM];
    float act[BOT_POLICY_ACT_DIM];
    bot_policy_build_perceived_features(sense, self, t, really_visible, obs);
    bot_policy_forward(net, obs, act);

    float dyaw = isfinite(act[5]) ? act[5] : 0.0f;
    float dpitch = isfinite(act[6]) ? act[6] : 0.0f;
    // Bound single-tick step to +/- PI/2 to guard against corrupted extreme outputs.
    dyaw = bp_clamp_finite(dyaw, -BP_HALF_PI, BP_HALF_PI);
    dpitch = bp_clamp_finite(dpitch, -BP_HALF_PI, BP_HALF_PI);

    const float base_yaw = sense->aim_cur_valid ? sense->aim_cur_yaw : (sense->aim_valid ? sense->aim_yaw : 0.0f);
    const float base_pitch = sense->aim_cur_valid ? sense->aim_cur_pitch : (sense->aim_valid ? sense->aim_pitch : 0.0f);
    const float ny = base_yaw + dyaw;
    sense->aim_yaw = atan2f(sinf(ny), cosf(ny));
    sense->aim_pitch = bp_clamp_finite(base_pitch + dpitch, -BP_HALF_PI, BP_HALF_PI);
    sense->aim_valid = 1;
    sense->aim_cur_yaw = sense->aim_yaw;
    sense->aim_cur_pitch = sense->aim_pitch;
    sense->aim_cur_valid = 1;

    *want_yaw = sense->aim_cur_yaw;
    *want_pitch = sense->aim_cur_pitch;
}
