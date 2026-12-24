#pragma once
// Pure C11 KRBOT1 binary policy loader and MLP forward pass (shared/src/bot_policy.c).
// Architecture matches engine/kr-bots/src/policy.rs bit-for-bit:
//   48 -> 128 (relu) -> 64 (relu) -> 14 (identity), 15,438 f32 params, 61,776 bytes total.
// Disabled by default (g_bot_policy.loaded == 0): live servers keep bot_sense_aim unchanged
// unless explicitly enabled via config (bot_policy_enabled + bot_policy_path).
#include <shared.h>
#include <bot_sense.h>
#include <stddef.h>
#include <stdint.h>

#define BOT_POLICY_MAGIC "KRBOT1\0\0"
#define BOT_POLICY_MAGIC_BYTES 8
#define BOT_POLICY_HEADER_BYTES 24
#define BOT_POLICY_OBS_DIM 48
#define BOT_POLICY_HIDDEN1 128
#define BOT_POLICY_HIDDEN2 64
#define BOT_POLICY_ACT_DIM 14
#define BOT_POLICY_W1_LEN (BOT_POLICY_OBS_DIM * BOT_POLICY_HIDDEN1)
#define BOT_POLICY_W2_LEN (BOT_POLICY_HIDDEN1 * BOT_POLICY_HIDDEN2)
#define BOT_POLICY_W3_LEN (BOT_POLICY_HIDDEN2 * BOT_POLICY_ACT_DIM)
#define BOT_POLICY_PARAM_COUNT (BOT_POLICY_W1_LEN + BOT_POLICY_HIDDEN1 + BOT_POLICY_W2_LEN + BOT_POLICY_HIDDEN2 + BOT_POLICY_W3_LEN + BOT_POLICY_ACT_DIM)
#define BOT_POLICY_FILE_BYTES (BOT_POLICY_HEADER_BYTES + BOT_POLICY_PARAM_COUNT * 4)
#define BOT_POLICY_MAX_ABS_WEIGHT 100.0f

// Raw per-tick bot observation matching kr_bots::features::BotFeatures.
typedef struct {
    float self_pos[3];
    float self_vel[3];
    float self_speed;
    int on_ground;
    int crouching;
    float slide_timer;
    int can_slide;
    float ammo_ratio;
    float hp_ratio;
    int reload_active;
    float yaw;
    float pitch;
    int has_enemy;
    float enemy_rel_pos[3];
    float enemy_rel_vel[3];
    float enemy_dist;
    int enemy_los;
    float enemy_yaw_err;
    float enemy_pitch_err;
    float enemy_hp_ratio;
    float rays_8[8];
    float weapon_class;
    float weapon_range;
    float bhop_chain;
    float arc_clearance;
    float threat_yaw_err;
    float goal_dist;
    float goal_yaw_err;
    float next_turn_angle;
    float stuck_ratio;
    float behavior_code;
    float air_time;
    float strafe_phase;
} BotPolicyFeatures;

// Loaded KRBOT1 dense MLP weights (row-major [out_dim][in_dim]).
typedef struct {
    float w1[BOT_POLICY_W1_LEN];
    float b1[BOT_POLICY_HIDDEN1];
    float w2[BOT_POLICY_W2_LEN];
    float b2[BOT_POLICY_HIDDEN2];
    float w3[BOT_POLICY_W3_LEN];
    float b3[BOT_POLICY_ACT_DIM];
    int loaded;
    char path[256];
} BotPolicyNet;

// Global optional policy instance; zero-initialized (OFF) by default.
extern BotPolicyNet g_bot_policy;

// Clear a policy struct back to unloaded state.
void bot_policy_clear(BotPolicyNet *net);
// Returns 1 when g_bot_policy is loaded and active, 0 otherwise.
int bot_policy_is_enabled(void);
// Validate and deserialize canonical KRBOT1 bytes (exact 61,776 bytes). Returns 0 on success.
int bot_policy_load_bytes(BotPolicyNet *net, const uint8_t *bytes, size_t len, char *err, size_t err_size);
// Bounded read + validate + load from a .krbot file on disk. Returns 0 on success.
int bot_policy_load_file(BotPolicyNet *net, const char *path, char *err, size_t err_size);
// Build normalized 48-element observation vector matching kr_bots::features::build_feature_vector.
void bot_policy_build_features(const BotPolicyFeatures *f, float out[BOT_POLICY_OBS_DIM]);
// Build normalized 48-element observation strictly from a perceived BotThreat (never raw Player.position).
void bot_policy_build_perceived_features(const BotSense *sense, const Player *self, const BotThreat *threat,
                                         int really_visible, float out[BOT_POLICY_OBS_DIM]);
// Exact non-FMA left-to-right IEEE-754 MLP forward pass matching kr_bots::PolicyNet::forward.
void bot_policy_forward(const BotPolicyNet *net, const float obs[BOT_POLICY_OBS_DIM], float out[BOT_POLICY_ACT_DIM]);
// Compute aim angles using a loaded KRBOT1 policy fed strictly from the perceived BotThreat set.
// If target is absent from sense->threats, holds current aim and never reads target->position.
void bot_policy_aim(const BotPolicyNet *net, BotSense *sense, const BotSenseProfile *profile, const Player *self,
                    const Player *target, int visible, vec3 fallback, float dt, float *want_yaw, float *want_pitch);
