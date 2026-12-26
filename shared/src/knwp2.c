/*
 * KNWP2 pure-C11 implementation (zero dynamic allocation on hot paths).
 * Bit-exact wire parity with Rust `kr-ncomp-proto` v2.
 * Includes AVX2-accelerated XOR-FEC and portable scalar fallbacks.
 */

#include "knwp2.h"

#include <string.h>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

/* Wire flags matching Rust `src/v2_codec.rs`. */
#define F2_KEYFRAME      (1u << 0)
#define F2_ROSTER_SAME   (1u << 1)
#define F2_TICK_STEP     (1u << 2)
#define F2_DT_SAME       (1u << 3)
#define F2_SELF_SAME     (1u << 4)
#define F2_KIN_ONLY      (1u << 5)
#define F2_HAS_KILL_PAIR (1u << 6)
#define F2_ZERO_TICK     (1u << 7)

#define C2_KEYFRAME      (1u << 0)
#define C2_SEQ_STEP      (1u << 1)
#define C2_CTRL_SAME     (1u << 2)
#define C2_DDT_NZ        (1u << 3)
#define C2_DYAW_NZ       (1u << 4)
#define C2_DPITCH_NZ     (1u << 5)
#define C2_COMPACT_CTRL  (1u << 6)

#define PM_PX            (1u << 0)
#define PM_PY            (1u << 1)
#define PM_PZ            (1u << 2)
#define PM_VX            (1u << 3)
#define PM_VY            (1u << 4)
#define PM_VZ            (1u << 5)
#define PM_YAW           (1u << 6)
#define PM_PITCH         (1u << 7)
#define PM_HP            (1u << 8)
#define PM_WEAPON        (1u << 9)
#define PM_CROUCH        (1u << 10)
#define PM_GROUND        (1u << 11)
#define PM_SCORE         (1u << 12)
#define PM_KILLS         (1u << 13)
#define PM_DEATHS        (1u << 14)
#define PM_META          (1u << 15)

#define META_STREAK      (1u << 0)
#define META_TEAM        (1u << 1)
#define META_CLASS       (1u << 2)
#define META_GROUND_RAW  (1u << 3)

uint32_t knwp2_abi_version(void) {
    return KNWP2_ABI_VERSION;
}

uint32_t knwp2_simd_caps(void) {
    uint32_t caps = KNWP2_SIMD_NONE;
#if defined(__AVX2__)
    caps |= KNWP2_SIMD_AVX2;
#endif
#if defined(__BMI2__)
    caps |= KNWP2_SIMD_BMI2;
#endif
#if defined(__ARM_NEON)
    caps |= KNWP2_SIMD_NEON;
#endif
    return caps;
}

void knwp2_default_config(knwp2_pred_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->vel_div = 0; /* exact server/client parity, zero prediction drift */
    cfg->use_ema_dt = 1;
}

void knwp2_s2c_reset(knwp2_s2c_state_t *st) {
    if (!st) return;
    st->initialized = 0;
    st->last_self_sid = 0;
    st->last_tick = 0;
    st->last_t_ms = 0;
    st->last_dt_ms = 16;
    st->last_count = 0;
    st->v2_ext_valid = 0;
    memset(st->v2_ext, 0, sizeof(st->v2_ext));
}

void knwp2_c2s_reset(knwp2_c2s_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

/* ---- Deterministic integer helpers ---- */
static inline int64_t div_round_i64(int64_t num, int64_t den) {
    if (den == 0) return 0;
    int64_t half = den >> 1;
    return (num >= 0) ? ((num + half) / den) : ((num - half) / den);
}

static inline int32_t wrap_angle_delta(int32_t d) {
    if (d > KNWP2_PI_ANG && d <= KNWP2_TWO_PI_ANG + KNWP2_PI_ANG) {
        return d - KNWP2_TWO_PI_ANG;
    }
    if (d < -KNWP2_PI_ANG && d >= -(KNWP2_TWO_PI_ANG + KNWP2_PI_ANG)) {
        return d + KNWP2_TWO_PI_ANG;
    }
    return d;
}

static inline uint32_t zigzag_enc_i32(int32_t v) {
    return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31);
}

static inline int32_t zigzag_dec_i32(uint32_t u) {
    return (int32_t)(u >> 1) ^ -(int32_t)(u & 1u);
}

/* ---- Bounded zero-alloc byte cursor ---- */
typedef struct byte_writer {
    uint8_t *buf;
    size_t   cap;
    size_t   pos;
} byte_writer_t;

typedef struct byte_reader {
    const uint8_t *buf;
    size_t         len;
    size_t         pos;
} byte_reader_t;

static inline int bw_u8(byte_writer_t *w, uint8_t v) {
    if (w->pos >= w->cap) return KNWP2_ERR_NO_SPACE;
    w->buf[w->pos++] = v;
    return KNWP2_OK;
}

static inline int bw_u16_le(byte_writer_t *w, uint16_t v) {
    if (w->pos + 2 > w->cap) return KNWP2_ERR_NO_SPACE;
    w->buf[w->pos++] = (uint8_t)(v & 0xFFu);
    w->buf[w->pos++] = (uint8_t)((v >> 8) & 0xFFu);
    return KNWP2_OK;
}

static inline int bw_u32_le(byte_writer_t *w, uint32_t v) {
    if (w->pos + 4 > w->cap) return KNWP2_ERR_NO_SPACE;
    w->buf[w->pos++] = (uint8_t)(v & 0xFFu);
    w->buf[w->pos++] = (uint8_t)((v >> 8) & 0xFFu);
    w->buf[w->pos++] = (uint8_t)((v >> 16) & 0xFFu);
    w->buf[w->pos++] = (uint8_t)((v >> 24) & 0xFFu);
    return KNWP2_OK;
}

static inline int bw_uvar32(byte_writer_t *w, uint32_t v) {
    while (v >= 0x80u) {
        if (w->pos >= w->cap) return KNWP2_ERR_NO_SPACE;
        w->buf[w->pos++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    if (w->pos >= w->cap) return KNWP2_ERR_NO_SPACE;
    w->buf[w->pos++] = (uint8_t)v;
    return KNWP2_OK;
}

static inline int bw_uvar64(byte_writer_t *w, uint64_t v) {
    while (v >= 0x80u) {
        if (w->pos >= w->cap) return KNWP2_ERR_NO_SPACE;
        w->buf[w->pos++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    if (w->pos >= w->cap) return KNWP2_ERR_NO_SPACE;
    w->buf[w->pos++] = (uint8_t)v;
    return KNWP2_OK;
}

static inline int bw_svar32(byte_writer_t *w, int32_t v) {
    return bw_uvar32(w, zigzag_enc_i32(v));
}

static inline int br_u8(byte_reader_t *r, uint8_t *out) {
    if (r->pos >= r->len) return KNWP2_ERR_TRUNCATED;
    *out = r->buf[r->pos++];
    return KNWP2_OK;
}

static inline int br_u16_le(byte_reader_t *r, uint16_t *out) {
    if (r->pos + 2 > r->len) return KNWP2_ERR_TRUNCATED;
    *out = (uint16_t)r->buf[r->pos] | ((uint16_t)r->buf[r->pos + 1] << 8);
    r->pos += 2;
    return KNWP2_OK;
}

static inline int br_u32_le(byte_reader_t *r, uint32_t *out) {
    if (r->pos + 4 > r->len) return KNWP2_ERR_TRUNCATED;
    *out = (uint32_t)r->buf[r->pos]
         | ((uint32_t)r->buf[r->pos + 1] << 8)
         | ((uint32_t)r->buf[r->pos + 2] << 16)
         | ((uint32_t)r->buf[r->pos + 3] << 24);
    r->pos += 4;
    return KNWP2_OK;
}

static inline int br_uvar32(byte_reader_t *r, uint32_t *out) {
    uint32_t res = 0;
    uint32_t shift = 0;
    for (;;) {
        uint8_t b;
        if (br_u8(r, &b) != KNWP2_OK) return KNWP2_ERR_TRUNCATED;
        res |= (uint32_t)(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) {
            *out = res;
            return KNWP2_OK;
        }
        shift += 7;
        if (shift >= 35u) return KNWP2_ERR_CORRUPT;
    }
}

static inline int br_uvar64(byte_reader_t *r, uint64_t *out) {
    uint64_t res = 0;
    uint32_t shift = 0;
    for (;;) {
        uint8_t b;
        if (br_u8(r, &b) != KNWP2_OK) return KNWP2_ERR_TRUNCATED;
        res |= (uint64_t)(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) {
            *out = res;
            return KNWP2_OK;
        }
        shift += 7;
        if (shift >= 70u) return KNWP2_ERR_CORRUPT;
    }
}

static inline int br_svar32(byte_reader_t *r, int32_t *out) {
    uint32_t u;
    int rc = br_uvar32(r, &u);
    if (rc != KNWP2_OK) return rc;
    *out = zigzag_dec_i32(u);
    return KNWP2_OK;
}

/* ---- Predictors ---- */
static inline void slot_reset(knwp2_player_slot_t *sl, const knwp2_player_state_t *p) {
    sl->state = *p;
    sl->prev_dv[0] = 0;
    sl->prev_dv[1] = 0;
    sl->prev_dv[2] = 0;
    sl->prev_dyaw = 0;
    sl->prev_dpitch = 0;
    sl->active = 1;
}

static inline void slot_commit(knwp2_player_slot_t *sl, const knwp2_player_state_t *next) {
    sl->prev_dv[0] = (int32_t)((uint32_t)next->vel[0] - (uint32_t)sl->state.vel[0]);
    sl->prev_dv[1] = (int32_t)((uint32_t)next->vel[1] - (uint32_t)sl->state.vel[1]);
    sl->prev_dv[2] = (int32_t)((uint32_t)next->vel[2] - (uint32_t)sl->state.vel[2]);
    sl->prev_dyaw = wrap_angle_delta((int32_t)((uint32_t)next->yaw - (uint32_t)sl->state.yaw));
    sl->prev_dpitch = (int32_t)((uint32_t)next->pitch - (uint32_t)sl->state.pitch);
    sl->state = *next;
    sl->active = 1;
}

static inline int32_t predict_pos_axis(
    int32_t prev_pos,
    int32_t prev_vel,
    int32_t prev_dv,
    uint32_t dt_ms,
    const knwp2_pred_config_t *cfg
) {
    if (cfg->vel_div <= 0 || dt_ms == 0 || dt_ms > 250u) {
        return prev_pos;
    }
    int64_t delta = 0;
    if (prev_vel != 0) {
        delta = div_round_i64((int64_t)prev_vel * (int64_t)dt_ms, cfg->vel_div);
    }
    if (cfg->use_accel_pos && prev_dv != 0) {
        delta += div_round_i64((int64_t)prev_dv * (int64_t)dt_ms, cfg->vel_div * 2);
    }
    return (int32_t)((uint32_t)prev_pos + (uint32_t)(int32_t)delta);
}

static inline int32_t predict_vel_axis(
    int32_t prev_vel,
    int32_t prev_dv,
    const knwp2_pred_config_t *cfg
) {
    if (!cfg->use_accel_vel || cfg->accel_q8 == 0 || prev_dv == 0) {
        return prev_vel;
    }
    int64_t step = div_round_i64((int64_t)prev_dv * (int64_t)cfg->accel_q8, 256);
    return (int32_t)((uint32_t)prev_vel + (uint32_t)(int32_t)step);
}

static inline void slot_predict(
    const knwp2_player_slot_t *sl,
    uint32_t dt_ms,
    const knwp2_pred_config_t *cfg,
    int32_t p_pred[3],
    int32_t v_pred[3],
    int32_t *yaw_pred,
    int32_t *pitch_pred
) {
    p_pred[0] = predict_pos_axis(sl->state.pos[0], sl->state.vel[0], sl->prev_dv[0], dt_ms, cfg);
    p_pred[1] = predict_pos_axis(sl->state.pos[1], sl->state.vel[1], sl->prev_dv[1], dt_ms, cfg);
    p_pred[2] = predict_pos_axis(sl->state.pos[2], sl->state.vel[2], sl->prev_dv[2], dt_ms, cfg);

    v_pred[0] = predict_vel_axis(sl->state.vel[0], sl->prev_dv[0], cfg);
    v_pred[1] = predict_vel_axis(sl->state.vel[1], sl->prev_dv[1], cfg);
    if (cfg->gravity_vy_per_ms_q8 != 0 && sl->state.on_ground == 0 && dt_ms > 0 && dt_ms <= 250u) {
        int64_t g = div_round_i64((int64_t)cfg->gravity_vy_per_ms_q8 * (int64_t)dt_ms, 256);
        v_pred[1] = (int32_t)((uint32_t)v_pred[1] + (uint32_t)(int32_t)g);
    }
    v_pred[2] = predict_vel_axis(sl->state.vel[2], sl->prev_dv[2], cfg);

    if (cfg->ang_vel_q8 != 0 && sl->prev_dyaw != 0) {
        int64_t dy = div_round_i64((int64_t)sl->prev_dyaw * (int64_t)cfg->ang_vel_q8, 256);
        *yaw_pred = (int32_t)((uint32_t)sl->state.yaw + (uint32_t)(int32_t)dy);
    } else {
        *yaw_pred = sl->state.yaw;
    }
    if (cfg->ang_vel_q8 != 0 && sl->prev_dpitch != 0) {
        int64_t dp = div_round_i64((int64_t)sl->prev_dpitch * (int64_t)cfg->ang_vel_q8, 256);
        *pitch_pred = (int32_t)((uint32_t)sl->state.pitch + (uint32_t)(int32_t)dp);
    } else {
        *pitch_pred = sl->state.pitch;
    }
}

static inline int find_prev_slot(const knwp2_s2c_state_t *st, uint16_t sid) {
    uint32_t lo = 0, hi = st->last_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        uint16_t s = st->last_sids[mid];
        if (s == sid) return (int)mid;
        if (s < sid) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static inline int detect_kill_pair(
    const knwp2_player_slot_t *slots,
    const knwp2_player_state_t *players,
    uint32_t n,
    uint8_t *killer_out,
    uint8_t *victim_out
) {
    int killer = -1, victim = -1;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t dk = (int32_t)((uint32_t)players[i].kills - (uint32_t)slots[i].state.kills);
        int32_t dd = (int32_t)((uint32_t)players[i].deaths - (uint32_t)slots[i].state.deaths);
        if (dk == 1) {
            if (killer >= 0) return 0;
            killer = (int)i;
        } else if (dk != 0) {
            return 0;
        }
        if (dd == 1) {
            if (victim >= 0) return 0;
            victim = (int)i;
        } else if (dd != 0) {
            return 0;
        }
    }
    if (killer >= 0 && victim >= 0 && killer != victim) {
        *killer_out = (uint8_t)killer;
        *victim_out = (uint8_t)victim;
        return 1;
    }
    return 0;
}

static int write_full_player(byte_writer_t *w, const knwp2_player_state_t *p) {
    int rc;
    if ((rc = bw_svar32(w, p->pos[0])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->pos[1])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->pos[2])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->vel[0])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->vel[1])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->vel[2])) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->yaw)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->pitch)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->hp_x10)) != KNWP2_OK) return rc;
    if ((rc = bw_uvar32(w, p->weapon)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->crouch_x1000)) != KNWP2_OK) return rc;
    if ((rc = bw_u8(w, p->on_ground)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->score)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->kills)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->deaths)) != KNWP2_OK) return rc;
    if ((rc = bw_svar32(w, p->streak)) != KNWP2_OK) return rc;
    if ((rc = bw_u8(w, p->team)) != KNWP2_OK) return rc;
    if ((rc = bw_u8(w, p->class_index)) != KNWP2_OK) return rc;
    return KNWP2_OK;
}

static int read_full_player(byte_reader_t *r, uint16_t sid, knwp2_player_state_t *p) {
    int rc;
    uint32_t u = 0;
    int32_t s = 0;
    memset(p, 0, sizeof(*p));
    p->sid = sid;
    if ((rc = br_svar32(r, &p->pos[0])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->pos[1])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->pos[2])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->vel[0])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->vel[1])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->vel[2])) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->yaw)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->pitch)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->hp_x10)) != KNWP2_OK) return rc;
    if ((rc = br_uvar32(r, &u)) != KNWP2_OK) return rc;
    p->weapon = (uint16_t)u;
    if ((rc = br_svar32(r, &s)) != KNWP2_OK) return rc;
    p->crouch_x1000 = (int16_t)s;
    if ((rc = br_u8(r, &p->on_ground)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->score)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->kills)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &p->deaths)) != KNWP2_OK) return rc;
    if ((rc = br_svar32(r, &s)) != KNWP2_OK) return rc;
    p->streak = (int16_t)s;
    if ((rc = br_u8(r, &p->team)) != KNWP2_OK) return rc;
    if ((rc = br_u8(r, &p->class_index)) != KNWP2_OK) return rc;
    return KNWP2_OK;
}

/* ---- S2C Fast Encode / Decode ---- */
int knwp2_encode_s2c_fast(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
) {
    if (!st || !frame || !cfg || !out) return KNWP2_ERR_BAD_ARG;
    uint32_t n = frame->player_count;
    if (n > KNWP2_MAX_PLAYERS) return KNWP2_ERR_TOO_MANY;

    byte_writer_t w = { out, out_cap, 0 };
    int rc;
    int keyframe = force_keyframe || !st->initialized;
    int roster_same = 0, tick_step = 0, dt_same = 0, self_same = 0;
    int32_t raw_dt = 0;

    if (!keyframe) {
        tick_step = (frame->tick == st->last_tick + 1u);
        raw_dt = (int32_t)((int64_t)frame->t_ms - (int64_t)st->last_t_ms);
        dt_same = (raw_dt == st->last_dt_ms);
        self_same = (frame->self_sid == st->last_self_sid);
        if (n == st->last_count) {
            roster_same = 1;
            for (uint32_t i = 0; i < n; ++i) {
                if (frame->players[i].sid != st->last_sids[i]) {
                    roster_same = 0;
                    break;
                }
            }
        }
    }

    uint32_t dt_ms = 0;
    if (!keyframe) {
        int32_t clamped = raw_dt < 0 ? 0 : (raw_dt > 250 ? 250 : raw_dt);
        dt_ms = (uint32_t)clamped;
    }

    uint8_t flags = 0;
    if (keyframe) flags |= F2_KEYFRAME;
    if (roster_same) flags |= F2_ROSTER_SAME;
    if (tick_step) flags |= F2_TICK_STEP;
    if (dt_same) flags |= F2_DT_SAME;
    if (self_same) flags |= F2_SELF_SAME;

    size_t hdr_pos = w.pos;
    if ((rc = bw_u8(&w, flags)) != KNWP2_OK) return rc;

    if (keyframe) {
        if ((rc = bw_u32_le(&w, frame->tick)) != KNWP2_OK) return rc;
        if ((rc = bw_uvar64(&w, frame->t_ms)) != KNWP2_OK) return rc;
        if ((rc = bw_uvar32(&w, frame->self_sid)) != KNWP2_OK) return rc;
        if ((rc = bw_u8(&w, (uint8_t)n)) != KNWP2_OK) return rc;
        uint32_t prev_sid = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t sid = frame->players[i].sid;
            uint32_t d = (i == 0) ? sid : (sid - prev_sid - 1u);
            if ((rc = bw_uvar32(&w, d)) != KNWP2_OK) return rc;
            prev_sid = sid;
        }
        for (uint32_t i = 0; i < n; ++i) {
            if ((rc = write_full_player(&w, &frame->players[i])) != KNWP2_OK) return rc;
            st->last_sids[i] = frame->players[i].sid;
            slot_reset(&st->slots[i], &frame->players[i]);
        }
        st->initialized = 1;
        st->last_tick = frame->tick;
        st->last_t_ms = frame->t_ms;
        st->last_dt_ms = 16;
        st->last_self_sid = frame->self_sid;
        st->last_count = n;
        return (int)w.pos;
    }

    if (!tick_step) {
        if ((rc = bw_svar32(&w, (int32_t)(frame->tick - st->last_tick))) != KNWP2_OK) return rc;
    }
    if (!dt_same) {
        if ((rc = bw_svar32(&w, (int32_t)((uint32_t)raw_dt - (uint32_t)st->last_dt_ms))) != KNWP2_OK) return rc;
    }
    if (!self_same) {
        if ((rc = bw_uvar32(&w, frame->self_sid)) != KNWP2_OK) return rc;
    }
    if (!roster_same) {
        if ((rc = bw_u8(&w, (uint8_t)n)) != KNWP2_OK) return rc;
        uint32_t prev_sid = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t sid = frame->players[i].sid;
            uint32_t d = (i == 0) ? sid : (sid - prev_sid - 1u);
            if ((rc = bw_uvar32(&w, d)) != KNWP2_OK) return rc;
            prev_sid = sid;
        }
    }

    uint8_t kp_k = 0, kp_v = 0;
    int has_kp = roster_same ? detect_kill_pair(st->slots, frame->players, n, &kp_k, &kp_v) : 0;
    if (has_kp) {
        flags |= F2_HAS_KILL_PAIR;
        if ((rc = bw_u8(&w, kp_k)) != KNWP2_OK) return rc;
        if ((rc = bw_u8(&w, kp_v)) != KNWP2_OK) return rc;
    }

    int any_changed = 0, has_new = 0, all_kin_only = 1;
    for (uint32_t i = 0; i < n; ++i) {
        const knwp2_player_state_t *p = &frame->players[i];
        int pi = roster_same ? (int)i : find_prev_slot(st, p->sid);
        if (pi < 0) {
            st->is_new[i] = 1;
            st->masks[i] = 0;
            st->meta_masks[i] = 0;
            has_new = 1;
            any_changed = 1;
            all_kin_only = 0;
        } else {
            st->is_new[i] = 0;
            st->prev_slot[i] = (uint8_t)pi;
            const knwp2_player_slot_t *hist = &st->slots[pi];
            const knwp2_player_state_t *prev = &hist->state;
            int32_t p_pred[3], v_pred[3], y_pred, pi_pred;
            slot_predict(hist, dt_ms, cfg, p_pred, v_pred, &y_pred, &pi_pred);

            int32_t rx = (int32_t)((uint32_t)p->pos[0] - (uint32_t)p_pred[0]);
            int32_t ry = (int32_t)((uint32_t)p->pos[1] - (uint32_t)p_pred[1]);
            int32_t rz = (int32_t)((uint32_t)p->pos[2] - (uint32_t)p_pred[2]);
            int32_t rvx = (int32_t)((uint32_t)p->vel[0] - (uint32_t)v_pred[0]);
            int32_t rvy = (int32_t)((uint32_t)p->vel[1] - (uint32_t)v_pred[1]);
            int32_t rvz = (int32_t)((uint32_t)p->vel[2] - (uint32_t)v_pred[2]);
            int32_t ryaw = (int32_t)((uint32_t)p->yaw - (uint32_t)y_pred);
            int32_t rpitch = (int32_t)((uint32_t)p->pitch - (uint32_t)pi_pred);

            st->res_px[i] = rx; st->res_py[i] = ry; st->res_pz[i] = rz;
            st->res_vx[i] = rvx; st->res_vy[i] = rvy; st->res_vz[i] = rvz;
            st->res_yaw[i] = ryaw; st->res_pitch[i] = rpitch;

            uint16_t mask = 0;
            uint8_t meta = 0;
            if (rx != 0) mask |= PM_PX;
            if (ry != 0) mask |= PM_PY;
            if (rz != 0) mask |= PM_PZ;
            if (rvx != 0) mask |= PM_VX;
            if (rvy != 0) mask |= PM_VY;
            if (rvz != 0) mask |= PM_VZ;
            if (ryaw != 0) mask |= PM_YAW;
            if (rpitch != 0) mask |= PM_PITCH;
            if (p->hp_x10 != prev->hp_x10) mask |= PM_HP;
            if (p->weapon != prev->weapon) mask |= PM_WEAPON;
            if (p->crouch_x1000 != prev->crouch_x1000) mask |= PM_CROUCH;
            if (p->on_ground != prev->on_ground) {
                mask |= PM_GROUND;
                if (prev->on_ground > 1u || p->on_ground > 1u) meta |= META_GROUND_RAW;
            }
            if (p->score != prev->score) mask |= PM_SCORE;
            if (!(has_kp && kp_k == i) && p->kills != prev->kills) mask |= PM_KILLS;
            if (!(has_kp && kp_v == i) && p->deaths != prev->deaths) mask |= PM_DEATHS;
            if (p->streak != prev->streak) meta |= META_STREAK;
            if (p->team != prev->team) meta |= META_TEAM;
            if (p->class_index != prev->class_index) meta |= META_CLASS;
            if (meta != 0) mask |= PM_META;

            st->masks[i] = mask;
            st->meta_masks[i] = meta;
            if (mask != 0) {
                any_changed = 1;
                if ((mask & 0xFF00u) != 0) all_kin_only = 0;
            }
        }
    }

    if (!any_changed && roster_same) {
        flags |= F2_ZERO_TICK;
        w.buf[hdr_pos] = flags;
        for (uint32_t i = 0; i < n; ++i) slot_commit(&st->slots[i], &frame->players[i]);
        st->last_tick = frame->tick;
        st->last_t_ms = frame->t_ms;
        st->last_dt_ms = raw_dt;
        st->last_self_sid = frame->self_sid;
        return (int)w.pos;
    }

    if (all_kin_only) flags |= F2_KIN_ONLY;
    w.buf[hdr_pos] = flags;

    size_t nb = (n + 7u) >> 3;
    if (w.pos + nb > w.cap) return KNWP2_ERR_NO_SPACE;
    size_t chg_off = w.pos;
    memset(w.buf + chg_off, 0, nb);
    w.pos += nb;
    for (uint32_t i = 0; i < n; ++i) {
        if (!st->is_new[i] && st->masks[i] != 0) {
            w.buf[chg_off + (i >> 3)] |= (uint8_t)(1u << (i & 7u));
        }
    }

    if (!roster_same) {
        if ((rc = bw_u8(&w, has_new ? 1u : 0u)) != KNWP2_OK) return rc;
        if (has_new) {
            if (w.pos + nb > w.cap) return KNWP2_ERR_NO_SPACE;
            size_t noff = w.pos;
            memset(w.buf + noff, 0, nb);
            w.pos += nb;
            for (uint32_t i = 0; i < n; ++i) {
                if (st->is_new[i]) w.buf[noff + (i >> 3)] |= (uint8_t)(1u << (i & 7u));
            }
        }
    }

    for (uint32_t i = 0; i < n; ++i) {
        if (!st->is_new[i] && st->masks[i] != 0) {
            if (all_kin_only) {
                if ((rc = bw_u8(&w, (uint8_t)st->masks[i])) != KNWP2_OK) return rc;
            } else {
                if ((rc = bw_u16_le(&w, st->masks[i])) != KNWP2_OK) return rc;
            }
        }
    }
    if (!all_kin_only) {
        for (uint32_t i = 0; i < n; ++i) {
            if (!st->is_new[i] && (st->masks[i] & PM_META) != 0) {
                if ((rc = bw_u8(&w, st->meta_masks[i])) != KNWP2_OK) return rc;
            }
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (st->is_new[i]) {
            if ((rc = write_full_player(&w, &frame->players[i])) != KNWP2_OK) return rc;
        }
    }

    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PX)) if ((rc = bw_svar32(&w, st->res_px[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PY)) if ((rc = bw_svar32(&w, st->res_py[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PZ)) if ((rc = bw_svar32(&w, st->res_pz[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VX)) if ((rc = bw_svar32(&w, st->res_vx[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VY)) if ((rc = bw_svar32(&w, st->res_vy[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VZ)) if ((rc = bw_svar32(&w, st->res_vz[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_YAW)) if ((rc = bw_svar32(&w, st->res_yaw[i])) != KNWP2_OK) return rc;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PITCH)) if ((rc = bw_svar32(&w, st->res_pitch[i])) != KNWP2_OK) return rc;

    if (!all_kin_only) {
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_HP)) {
            int32_t d = (int32_t)((uint32_t)frame->players[i].hp_x10 - (uint32_t)st->slots[st->prev_slot[i]].state.hp_x10);
            if ((rc = bw_svar32(&w, d)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_WEAPON)) {
            if ((rc = bw_uvar32(&w, frame->players[i].weapon)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_CROUCH)) {
            int32_t d = (int32_t)frame->players[i].crouch_x1000 - (int32_t)st->slots[st->prev_slot[i]].state.crouch_x1000;
            if ((rc = bw_svar32(&w, d)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_SCORE)) {
            int32_t d = (int32_t)((uint32_t)frame->players[i].score - (uint32_t)st->slots[st->prev_slot[i]].state.score);
            if ((rc = bw_svar32(&w, d)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_KILLS)) {
            int32_t d = (int32_t)((uint32_t)frame->players[i].kills - (uint32_t)st->slots[st->prev_slot[i]].state.kills);
            if ((rc = bw_svar32(&w, d)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_DEATHS)) {
            int32_t d = (int32_t)((uint32_t)frame->players[i].deaths - (uint32_t)st->slots[st->prev_slot[i]].state.deaths);
            if ((rc = bw_svar32(&w, d)) != KNWP2_OK) return rc;
        }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_META)) {
            uint8_t mm = st->meta_masks[i];
            const knwp2_player_state_t *prev = &st->slots[st->prev_slot[i]].state;
            if (mm & META_STREAK) if ((rc = bw_svar32(&w, (int32_t)frame->players[i].streak - (int32_t)prev->streak)) != KNWP2_OK) return rc;
            if (mm & META_TEAM) if ((rc = bw_u8(&w, frame->players[i].team)) != KNWP2_OK) return rc;
            if (mm & META_CLASS) if ((rc = bw_u8(&w, frame->players[i].class_index)) != KNWP2_OK) return rc;
            if (mm & META_GROUND_RAW) if ((rc = bw_u8(&w, frame->players[i].on_ground)) != KNWP2_OK) return rc;
        }
    }

    if (roster_same) {
        for (uint32_t i = 0; i < n; ++i) slot_commit(&st->slots[i], &frame->players[i]);
    } else {
        for (uint32_t i = 0; i < n; ++i) {
            if (st->is_new[i]) {
                slot_reset(&st->next_slots[i], &frame->players[i]);
            } else {
                st->next_slots[i] = st->slots[st->prev_slot[i]];
                slot_commit(&st->next_slots[i], &frame->players[i]);
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            st->last_sids[i] = frame->players[i].sid;
            st->slots[i] = st->next_slots[i];
        }
        st->last_count = n;
    }
    st->initialized = 1;
    st->last_tick = frame->tick;
    st->last_t_ms = frame->t_ms;
    st->last_dt_ms = raw_dt;
    st->last_self_sid = frame->self_sid;
    return (int)w.pos;
}

int knwp2_decode_s2c_fast(
    knwp2_s2c_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_s2c_frame_t *out_frame
) {
    if (!st || !in || !cfg || !out_frame) return KNWP2_ERR_BAD_ARG;
    byte_reader_t r = { in, in_len, 0 };
    uint8_t flags = 0;
    int rc;
    if ((rc = br_u8(&r, &flags)) != KNWP2_OK) return rc;

    int keyframe = (flags & F2_KEYFRAME) != 0;
    int roster_same = (flags & F2_ROSTER_SAME) != 0;
    int tick_step = (flags & F2_TICK_STEP) != 0;
    int dt_same = (flags & F2_DT_SAME) != 0;
    int self_same = (flags & F2_SELF_SAME) != 0;
    int kin_only = (flags & F2_KIN_ONLY) != 0;
    int has_kp = (flags & F2_HAS_KILL_PAIR) != 0;
    int zero_tick = (flags & F2_ZERO_TICK) != 0;

    if (!keyframe && !st->initialized) return KNWP2_ERR_MISSING_KF;

    if (keyframe) {
        uint32_t tick = 0, self_u = 0;
        uint64_t t_ms = 0;
        uint8_t nb_players = 0;
        if ((rc = br_u32_le(&r, &tick)) != KNWP2_OK) return rc;
        if ((rc = br_uvar64(&r, &t_ms)) != KNWP2_OK) return rc;
        if ((rc = br_uvar32(&r, &self_u)) != KNWP2_OK) return rc;
        if ((rc = br_u8(&r, &nb_players)) != KNWP2_OK) return rc;
        uint32_t n = nb_players;
        if (n > KNWP2_MAX_PLAYERS) return KNWP2_ERR_TOO_MANY;
        uint16_t sids[KNWP2_MAX_PLAYERS];
        uint32_t prev_sid = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t d = 0;
            if ((rc = br_uvar32(&r, &d)) != KNWP2_OK) return rc;
            uint32_t sid = (i == 0) ? d : (prev_sid + d + 1u);
            sids[i] = (uint16_t)sid;
            prev_sid = sid;
        }
        out_frame->tick = tick;
        out_frame->t_ms = t_ms;
        out_frame->self_sid = (uint16_t)self_u;
        out_frame->player_count = (uint16_t)n;
        for (uint32_t i = 0; i < n; ++i) {
            if ((rc = read_full_player(&r, sids[i], &out_frame->players[i])) != KNWP2_OK) return rc;
            st->last_sids[i] = sids[i];
            slot_reset(&st->slots[i], &out_frame->players[i]);
        }
        st->initialized = 1;
        st->last_tick = tick;
        st->last_t_ms = t_ms;
        st->last_dt_ms = 16;
        st->last_self_sid = (uint16_t)self_u;
        st->last_count = n;
        return (int)r.pos;
    }

    uint32_t tick = st->last_tick;
    if (tick_step) {
        tick += 1u;
    } else {
        int32_t dtick = 0;
        if ((rc = br_svar32(&r, &dtick)) != KNWP2_OK) return rc;
        tick = (uint32_t)(tick + (uint32_t)dtick);
    }

    int32_t raw_dt = st->last_dt_ms;
    if (!dt_same) {
        int32_t ddt = 0;
        if ((rc = br_svar32(&r, &ddt)) != KNWP2_OK) return rc;
        raw_dt = (int32_t)((uint32_t)raw_dt + (uint32_t)ddt);
    }
    uint64_t t_ms = (uint64_t)((int64_t)st->last_t_ms + (int64_t)raw_dt);
    uint32_t dt_ms = (uint32_t)(raw_dt < 0 ? 0 : (raw_dt > 250 ? 250 : raw_dt));

    uint16_t self_sid = st->last_self_sid;
    if (!self_same) {
        uint32_t s = 0;
        if ((rc = br_uvar32(&r, &s)) != KNWP2_OK) return rc;
        self_sid = (uint16_t)s;
    }

    uint32_t n = st->last_count;
    uint16_t sids[KNWP2_MAX_PLAYERS];
    if (roster_same) {
        memcpy(sids, st->last_sids, n * sizeof(uint16_t));
    } else {
        uint8_t nu = 0;
        if ((rc = br_u8(&r, &nu)) != KNWP2_OK) return rc;
        n = nu;
        if (n > KNWP2_MAX_PLAYERS) return KNWP2_ERR_TOO_MANY;
        uint32_t prev_sid = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t d = 0;
            if ((rc = br_uvar32(&r, &d)) != KNWP2_OK) return rc;
            uint32_t sid = (i == 0) ? d : (prev_sid + d + 1u);
            sids[i] = (uint16_t)sid;
            prev_sid = sid;
        }
    }

    uint8_t kp_k = 0, kp_v = 0;
    if (has_kp) {
        if ((rc = br_u8(&r, &kp_k)) != KNWP2_OK) return rc;
        if ((rc = br_u8(&r, &kp_v)) != KNWP2_OK) return rc;
    }

    out_frame->tick = tick;
    out_frame->t_ms = t_ms;
    out_frame->self_sid = self_sid;
    out_frame->player_count = (uint16_t)n;

    if (zero_tick) {
        for (uint32_t i = 0; i < n; ++i) {
            int32_t p_pred[3], v_pred[3], y_pred, pi_pred;
            slot_predict(&st->slots[i], dt_ms, cfg, p_pred, v_pred, &y_pred, &pi_pred);
            knwp2_player_state_t p = st->slots[i].state;
            p.pos[0] = p_pred[0]; p.pos[1] = p_pred[1]; p.pos[2] = p_pred[2];
            p.vel[0] = v_pred[0]; p.vel[1] = v_pred[1]; p.vel[2] = v_pred[2];
            p.yaw = y_pred; p.pitch = pi_pred;
            if (has_kp && kp_k == i) p.kills = (int32_t)((uint32_t)p.kills + 1u);
            if (has_kp && kp_v == i) p.deaths = (int32_t)((uint32_t)p.deaths + 1u);
            out_frame->players[i] = p;
            slot_commit(&st->slots[i], &p);
        }
        st->last_tick = tick;
        st->last_t_ms = t_ms;
        st->last_dt_ms = raw_dt;
        st->last_self_sid = self_sid;
        return (int)r.pos;
    }

    size_t nb = (n + 7u) >> 3;
    if (r.pos + nb > r.len) return KNWP2_ERR_TRUNCATED;
    const uint8_t *chg_bits = r.buf + r.pos;
    r.pos += nb;

    const uint8_t *new_bits = NULL;
    if (!roster_same) {
        uint8_t hn = 0;
        if ((rc = br_u8(&r, &hn)) != KNWP2_OK) return rc;
        if (hn) {
            if (r.pos + nb > r.len) return KNWP2_ERR_TRUNCATED;
            new_bits = r.buf + r.pos;
            r.pos += nb;
        }
    }

    for (uint32_t i = 0; i < n; ++i) {
        uint8_t is_n = (new_bits && (new_bits[i >> 3] & (1u << (i & 7u)))) ? 1u : 0u;
        st->is_new[i] = is_n;
        if (is_n) {
            st->masks[i] = 0;
            st->meta_masks[i] = 0;
        } else {
            int chg = (chg_bits[i >> 3] & (1u << (i & 7u))) != 0;
            if (chg) {
                if (kin_only) {
                    uint8_t m8 = 0;
                    if ((rc = br_u8(&r, &m8)) != KNWP2_OK) return rc;
                    st->masks[i] = m8;
                } else {
                    if ((rc = br_u16_le(&r, &st->masks[i])) != KNWP2_OK) return rc;
                }
            } else {
                st->masks[i] = 0;
            }
            int pi = roster_same ? (int)i : find_prev_slot(st, sids[i]);
            if (pi < 0) return KNWP2_ERR_CORRUPT;
            st->prev_slot[i] = (uint8_t)pi;
        }
    }
    if (!kin_only) {
        for (uint32_t i = 0; i < n; ++i) {
            if (!st->is_new[i] && (st->masks[i] & PM_META)) {
                if ((rc = br_u8(&r, &st->meta_masks[i])) != KNWP2_OK) return rc;
            } else {
                st->meta_masks[i] = 0;
            }
        }
    }

    for (uint32_t i = 0; i < n; ++i) {
        if (st->is_new[i]) {
            if ((rc = read_full_player(&r, sids[i], &out_frame->players[i])) != KNWP2_OK) return rc;
        } else {
            const knwp2_player_slot_t *hist = &st->slots[st->prev_slot[i]];
            int32_t p_pred[3], v_pred[3], y_pred, pi_pred;
            slot_predict(hist, dt_ms, cfg, p_pred, v_pred, &y_pred, &pi_pred);
            knwp2_player_state_t p = hist->state;
            p.sid = sids[i];
            p.pos[0] = p_pred[0]; p.pos[1] = p_pred[1]; p.pos[2] = p_pred[2];
            p.vel[0] = v_pred[0]; p.vel[1] = v_pred[1]; p.vel[2] = v_pred[2];
            p.yaw = y_pred; p.pitch = pi_pred;
            if (has_kp && kp_k == i) p.kills = (int32_t)((uint32_t)p.kills + 1u);
            if (has_kp && kp_v == i) p.deaths = (int32_t)((uint32_t)p.deaths + 1u);
            out_frame->players[i] = p;
        }
    }

    int32_t d = 0;
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PX)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].pos[0] = (int32_t)((uint32_t)out_frame->players[i].pos[0] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PY)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].pos[1] = (int32_t)((uint32_t)out_frame->players[i].pos[1] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PZ)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].pos[2] = (int32_t)((uint32_t)out_frame->players[i].pos[2] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VX)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].vel[0] = (int32_t)((uint32_t)out_frame->players[i].vel[0] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VY)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].vel[1] = (int32_t)((uint32_t)out_frame->players[i].vel[1] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_VZ)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].vel[2] = (int32_t)((uint32_t)out_frame->players[i].vel[2] + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_YAW)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].yaw = (int32_t)((uint32_t)out_frame->players[i].yaw + (uint32_t)d); }
    for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_PITCH)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].pitch = (int32_t)((uint32_t)out_frame->players[i].pitch + (uint32_t)d); }

    if (!kin_only) {
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_HP)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].hp_x10 = (int32_t)((uint32_t)out_frame->players[i].hp_x10 + (uint32_t)d); }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_WEAPON)) { uint32_t u = 0; if ((rc = br_uvar32(&r, &u)) != KNWP2_OK) return rc; out_frame->players[i].weapon = (uint16_t)u; }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_CROUCH)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].crouch_x1000 = (int16_t)((int32_t)out_frame->players[i].crouch_x1000 + d); }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_GROUND)) { if (!(st->meta_masks[i] & META_GROUND_RAW)) out_frame->players[i].on_ground ^= 1u; }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_SCORE)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].score = (int32_t)((uint32_t)out_frame->players[i].score + (uint32_t)d); }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_KILLS)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].kills = (int32_t)((uint32_t)out_frame->players[i].kills + (uint32_t)d); }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_DEATHS)) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].deaths = (int32_t)((uint32_t)out_frame->players[i].deaths + (uint32_t)d); }
        for (uint32_t i = 0; i < n; ++i) if (!st->is_new[i] && (st->masks[i] & PM_META)) {
            uint8_t mm = st->meta_masks[i];
            if (mm & META_STREAK) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->players[i].streak = (int16_t)((int32_t)out_frame->players[i].streak + d); }
            if (mm & META_TEAM) { if ((rc = br_u8(&r, &out_frame->players[i].team)) != KNWP2_OK) return rc; }
            if (mm & META_CLASS) { if ((rc = br_u8(&r, &out_frame->players[i].class_index)) != KNWP2_OK) return rc; }
            if (mm & META_GROUND_RAW) { if ((rc = br_u8(&r, &out_frame->players[i].on_ground)) != KNWP2_OK) return rc; }
        }
    }

    if (roster_same) {
        for (uint32_t i = 0; i < n; ++i) slot_commit(&st->slots[i], &out_frame->players[i]);
    } else {
        for (uint32_t i = 0; i < n; ++i) {
            if (st->is_new[i]) slot_reset(&st->next_slots[i], &out_frame->players[i]);
            else {
                st->next_slots[i] = st->slots[st->prev_slot[i]];
                slot_commit(&st->next_slots[i], &out_frame->players[i]);
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            st->last_sids[i] = sids[i];
            st->slots[i] = st->next_slots[i];
        }
        st->last_count = n;
    }
    st->initialized = 1;
    st->last_tick = tick;
    st->last_t_ms = t_ms;
    st->last_dt_ms = raw_dt;
    st->last_self_sid = self_sid;
    return (int)r.pos;
}

/* ---- C2S Fast Encode / Decode (unified 1-byte header) ---- */
static inline void c2s_commit(knwp2_c2s_state_t *st, const knwp2_c2s_frame_t *f) {
    if (st->initialized) {
        st->prev_dyaw = wrap_angle_delta((int32_t)((uint32_t)f->yaw - (uint32_t)st->last_yaw));
        st->prev_dpitch = (int32_t)((uint32_t)f->pitch - (uint32_t)st->last_pitch);
        st->prev_ddt = (int32_t)((uint32_t)f->client_dt_ms_x100 - (uint32_t)st->last_dt_x100);
        if (f->client_dt_ms_x100 > 0 && f->client_dt_ms_x100 < 20000) {
            st->ema_dt_x100 = (st->ema_dt_x100 * 7 + f->client_dt_ms_x100 + 4) >> 3;
        }
    } else {
        st->ema_dt_x100 = f->client_dt_ms_x100;
    }
    st->initialized = 1;
    st->last_seq = f->input_seq;
    st->last_dt_x100 = f->client_dt_ms_x100;
    st->last_move_dir = f->move_dir;
    st->last_flags = f->flags;
    st->last_yaw = f->yaw;
    st->last_pitch = f->pitch;
}

int knwp2_encode_c2s_fast(
    knwp2_c2s_state_t *st,
    const knwp2_c2s_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
) {
    if (!st || !frame || !cfg || !out) return KNWP2_ERR_BAD_ARG;
    byte_writer_t w = { out, out_cap, 0 };
    int rc;
    int kf = force_keyframe || !st->initialized;
    if (kf) {
        if ((rc = bw_u8(&w, C2_KEYFRAME)) != KNWP2_OK) return rc;
        if ((rc = bw_uvar32(&w, frame->input_seq)) != KNWP2_OK) return rc;
        if ((rc = bw_svar32(&w, frame->client_dt_ms_x100)) != KNWP2_OK) return rc;
        if ((rc = bw_u8(&w, (uint8_t)frame->move_dir)) != KNWP2_OK) return rc;
        if ((rc = bw_u8(&w, frame->flags)) != KNWP2_OK) return rc;
        if ((rc = bw_svar32(&w, frame->yaw)) != KNWP2_OK) return rc;
        if ((rc = bw_svar32(&w, frame->pitch)) != KNWP2_OK) return rc;
        c2s_commit(st, frame);
        return (int)w.pos;
    }

    int seq_step = (frame->input_seq == st->last_seq + 1u);
    int ctrl_same = (frame->move_dir == st->last_move_dir && frame->flags == st->last_flags);
    int32_t dt_pred = cfg->use_ema_dt ? st->ema_dt_x100 : st->last_dt_x100;
    int32_t ddt = (int32_t)((uint32_t)frame->client_dt_ms_x100 - (uint32_t)dt_pred);
    int32_t dyaw = (int32_t)((uint32_t)frame->yaw - (uint32_t)st->last_yaw);
    int32_t dpitch = (int32_t)((uint32_t)frame->pitch - (uint32_t)st->last_pitch);

    int compact_ctrl = (!ctrl_same && frame->move_dir >= -1 && frame->move_dir <= 14 && frame->flags < 16u);
    uint8_t hdr = 0;
    if (seq_step) hdr |= C2_SEQ_STEP;
    if (ctrl_same) hdr |= C2_CTRL_SAME;
    if (ddt != 0) hdr |= C2_DDT_NZ;
    if (dyaw != 0) hdr |= C2_DYAW_NZ;
    if (dpitch != 0) hdr |= C2_DPITCH_NZ;
    if (compact_ctrl) hdr |= C2_COMPACT_CTRL;

    if ((rc = bw_u8(&w, hdr)) != KNWP2_OK) return rc;
    if (!seq_step) if ((rc = bw_svar32(&w, (int32_t)(frame->input_seq - st->last_seq))) != KNWP2_OK) return rc;
    if (!ctrl_same) {
        if (compact_ctrl) {
            uint8_t md = (uint8_t)(frame->move_dir + 1);
            if ((rc = bw_u8(&w, (uint8_t)((md & 0x0Fu) | ((frame->flags & 0x0Fu) << 4)))) != KNWP2_OK) return rc;
        } else {
            if ((rc = bw_u8(&w, (uint8_t)frame->move_dir)) != KNWP2_OK) return rc;
            if ((rc = bw_u8(&w, frame->flags)) != KNWP2_OK) return rc;
        }
    }
    if (ddt != 0) if ((rc = bw_svar32(&w, ddt)) != KNWP2_OK) return rc;
    if (dyaw != 0) if ((rc = bw_svar32(&w, dyaw)) != KNWP2_OK) return rc;
    if (dpitch != 0) if ((rc = bw_svar32(&w, dpitch)) != KNWP2_OK) return rc;
    c2s_commit(st, frame);
    return (int)w.pos;
}

int knwp2_decode_c2s_fast(
    knwp2_c2s_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_c2s_frame_t *out_frame
) {
    if (!st || !in || !cfg || !out_frame) return KNWP2_ERR_BAD_ARG;
    byte_reader_t r = { in, in_len, 0 };
    uint8_t hdr = 0;
    int rc;
    if ((rc = br_u8(&r, &hdr)) != KNWP2_OK) return rc;
    int kf = (hdr & C2_KEYFRAME) != 0;
    if (!kf && !st->initialized) return KNWP2_ERR_MISSING_KF;
    memset(out_frame, 0, sizeof(*out_frame));

    if (kf) {
        uint8_t md = 0;
        if ((rc = br_uvar32(&r, &out_frame->input_seq)) != KNWP2_OK) return rc;
        if ((rc = br_svar32(&r, &out_frame->client_dt_ms_x100)) != KNWP2_OK) return rc;
        if ((rc = br_u8(&r, &md)) != KNWP2_OK) return rc;
        out_frame->move_dir = (int8_t)md;
        if ((rc = br_u8(&r, &out_frame->flags)) != KNWP2_OK) return rc;
        if ((rc = br_svar32(&r, &out_frame->yaw)) != KNWP2_OK) return rc;
        if ((rc = br_svar32(&r, &out_frame->pitch)) != KNWP2_OK) return rc;
        c2s_commit(st, out_frame);
        return (int)r.pos;
    }

    if (hdr & C2_SEQ_STEP) {
        out_frame->input_seq = st->last_seq + 1u;
    } else {
        int32_t ds = 0;
        if ((rc = br_svar32(&r, &ds)) != KNWP2_OK) return rc;
        out_frame->input_seq = (uint32_t)(st->last_seq + (uint32_t)ds);
    }

    if (hdr & C2_CTRL_SAME) {
        out_frame->move_dir = st->last_move_dir;
        out_frame->flags = st->last_flags;
    } else if (hdr & C2_COMPACT_CTRL) {
        uint8_t b = 0;
        if ((rc = br_u8(&r, &b)) != KNWP2_OK) return rc;
        out_frame->move_dir = (int8_t)((b & 0x0Fu) - 1u);
        out_frame->flags = (uint8_t)(b >> 4);
    } else {
        uint8_t md = 0;
        if ((rc = br_u8(&r, &md)) != KNWP2_OK) return rc;
        out_frame->move_dir = (int8_t)md;
        if ((rc = br_u8(&r, &out_frame->flags)) != KNWP2_OK) return rc;
    }

    int32_t dt_pred = cfg->use_ema_dt ? st->ema_dt_x100 : st->last_dt_x100;
    int32_t d = 0;
    out_frame->client_dt_ms_x100 = dt_pred;
    out_frame->yaw = st->last_yaw;
    out_frame->pitch = st->last_pitch;
    if (hdr & C2_DDT_NZ) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->client_dt_ms_x100 = (int32_t)((uint32_t)dt_pred + (uint32_t)d); }
    if (hdr & C2_DYAW_NZ) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->yaw = (int32_t)((uint32_t)st->last_yaw + (uint32_t)d); }
    if (hdr & C2_DPITCH_NZ) { if ((rc = br_svar32(&r, &d)) != KNWP2_OK) return rc; out_frame->pitch = (int32_t)((uint32_t)st->last_pitch + (uint32_t)d); }

    c2s_commit(st, out_frame);
    return (int)r.pos;
}

/* ---- WebTransport Dual-Channel Split ---- */
int knwp2_encode_webtransport(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap,
    int *is_reliable
) {
    int n = knwp2_encode_s2c_fast(st, frame, cfg, force_keyframe, out, out_cap);
    if (n < 0) return n;
    if (is_reliable) {
        uint8_t flags = out[0];
        *is_reliable = ((flags & F2_KEYFRAME) != 0)
                    || ((flags & F2_ROSTER_SAME) == 0)
                    || (((flags & F2_ZERO_TICK) == 0) && ((flags & F2_KIN_ONLY) == 0));
    }
    return n;
}

/* ---- Plain UDP / WebRTC Ring-Buffered Ack-Delta ---- */
static inline void seed_state_from_frame(knwp2_s2c_state_t *st, const knwp2_s2c_frame_t *f) {
    uint32_t n = f->player_count;
    if (n > KNWP2_MAX_PLAYERS) n = KNWP2_MAX_PLAYERS;
    st->initialized = 1;
    st->last_tick = f->tick;
    st->last_t_ms = f->t_ms;
    st->last_dt_ms = 16;
    st->last_self_sid = f->self_sid;
    st->last_count = n;
    for (uint32_t i = 0; i < n; ++i) {
        st->last_sids[i] = f->players[i].sid;
        slot_reset(&st->slots[i], &f->players[i]);
    }
}

void knwp2_udp_reset(knwp2_udp_endpoint_t *ep) {
    if (!ep) return;
    memset(ep->ring_valid, 0, sizeof(ep->ring_valid));
    ep->last_acked_seq = 0;
    ep->has_acked = 0;
    knwp2_s2c_reset(&ep->scratch);
}

void knwp2_udp_mark_acked(knwp2_udp_endpoint_t *ep, uint32_t seq) {
    if (!ep) return;
    uint32_t slot = seq % KNWP2_UDP_RING_SIZE;
    if (ep->ring_valid[slot] && ep->ring_seq[slot] == seq) {
        ep->last_acked_seq = seq;
        ep->has_acked = 1;
    }
}

static int udp_encode_profile(
    knwp2_udp_endpoint_t *ep,
    knwp2_transport_profile_t profile,
    uint32_t seq,
    uint8_t ack_seq,
    uint8_t ack_bitmap,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    uint8_t *out,
    size_t out_cap
) {
    if (!ep || !frame || !cfg || !out || out_cap < 5u) return KNWP2_ERR_BAD_ARG;
    int use_delta = 0;
    uint32_t base_slot = 0;
    if (ep->has_acked) {
        base_slot = ep->last_acked_seq % KNWP2_UDP_RING_SIZE;
        if (ep->ring_valid[base_slot] && ep->ring_seq[base_slot] == ep->last_acked_seq) {
            use_delta = 1;
        }
    }
    uint8_t tag = (uint8_t)((KNWP2_ABI_VERSION << 6) | (((uint32_t)profile & 0x7u) << 3) | (use_delta ? 1u : 0u));
    out[0] = tag;
    out[1] = (uint8_t)(seq & 0xFFu);
    out[2] = ack_seq;
    out[3] = ack_bitmap;
    size_t pos = 4u;
    knwp2_s2c_reset(&ep->scratch);
    int n;
    if (use_delta) {
        out[pos++] = (uint8_t)(ep->last_acked_seq & 0xFFu);
        seed_state_from_frame(&ep->scratch, &ep->ring_frames[base_slot]);
        n = knwp2_encode_s2c_fast(&ep->scratch, frame, cfg, 0, out + pos, out_cap - pos);
    } else {
        n = knwp2_encode_s2c_fast(&ep->scratch, frame, cfg, 1, out + pos, out_cap - pos);
    }
    if (n < 0) return n;
    uint32_t slot = seq % KNWP2_UDP_RING_SIZE;
    ep->ring_seq[slot] = seq;
    ep->ring_valid[slot] = 1;
    ep->ring_frames[slot] = *frame;
    return (int)(pos + (size_t)n);
}

int knwp2_udp_encode(
    knwp2_udp_endpoint_t *ep,
    uint32_t seq,
    uint8_t ack_seq,
    uint8_t ack_bitmap,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    uint8_t *out,
    size_t out_cap
) {
    return udp_encode_profile(ep, KNWP2_PROFILE_PLAIN_UDP, seq, ack_seq, ack_bitmap, frame, cfg, out, out_cap);
}

int knwp2_udp_decode(
    knwp2_udp_endpoint_t *ep,
    const uint8_t *pkt,
    size_t pkt_len,
    const knwp2_pred_config_t *cfg,
    knwp2_udp_hdr4_t *out_hdr,
    knwp2_s2c_frame_t *out_frame,
    int *out_applied
) {
    if (!ep || !pkt || !cfg || !out_hdr || !out_frame || !out_applied) return KNWP2_ERR_BAD_ARG;
    if (pkt_len < 4u) return KNWP2_ERR_TRUNCATED;
    out_hdr->tag = pkt[0];
    out_hdr->seq = pkt[1];
    out_hdr->ack_seq = pkt[2];
    out_hdr->ack_bitmap = pkt[3];
    int is_delta = (pkt[0] & 1u) != 0;
    size_t pos = 4u;
    *out_applied = 0;

    knwp2_s2c_reset(&ep->scratch);
    int rc;
    if (is_delta) {
        if (pos >= pkt_len) return KNWP2_ERR_TRUNCATED;
        uint8_t base_lo = pkt[pos++];
        int bi = -1;
        for (uint32_t i = 0; i < KNWP2_UDP_RING_SIZE; ++i) {
            if (ep->ring_valid[i] && (uint8_t)(ep->ring_seq[i] & 0xFFu) == base_lo) {
                bi = (int)i;
                break;
            }
        }
        if (bi < 0) return KNWP2_OK;
        seed_state_from_frame(&ep->scratch, &ep->ring_frames[bi]);
        rc = knwp2_decode_s2c_fast(&ep->scratch, pkt + pos, pkt_len - pos, cfg, out_frame);
    } else {
        rc = knwp2_decode_s2c_fast(&ep->scratch, pkt + pos, pkt_len - pos, cfg, out_frame);
    }
    if (rc < 0) return rc;
    uint32_t slot = (uint32_t)out_hdr->seq % KNWP2_UDP_RING_SIZE;
    ep->ring_seq[slot] = out_hdr->seq;
    ep->ring_valid[slot] = 1;
    ep->ring_frames[slot] = *out_frame;
    *out_applied = 1;
    return KNWP2_OK;
}

/* ---- AVX2-Accelerated XOR FEC ---- */
static inline void xor_buf(uint8_t *dst, const uint8_t *src, size_t len) {
    size_t i = 0;
#if defined(__AVX2__)
    for (; i + 32u <= len; i += 32u) {
        __m256i a = _mm256_loadu_si256((const __m256i *)(const void *)(dst + i));
        __m256i b = _mm256_loadu_si256((const __m256i *)(const void *)(src + i));
        _mm256_storeu_si256((__m256i *)(void *)(dst + i), _mm256_xor_si256(a, b));
    }
#endif
    for (; i < len; ++i) dst[i] ^= src[i];
}

void knwp2_fec_reset(knwp2_fec_group_t *fg) {
    if (!fg) return;
    memset(fg, 0, sizeof(*fg));
}

int knwp2_fec_feed(knwp2_fec_group_t *fg, const uint8_t *pkt, size_t len) {
    if (!fg || !pkt || len > KNWP2_FEC_MAX_PKT) return KNWP2_ERR_BAD_ARG;
    xor_buf(fg->parity, pkt, len);
    if (len > fg->max_len) fg->max_len = len;
    fg->len_parity ^= len;
    fg->count++;
    return KNWP2_OK;
}

int knwp2_fec_recover(
    const knwp2_fec_group_t *fg,
    const uint8_t *const *received_pkts,
    const size_t *received_lens,
    size_t received_count,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
) {
    if (!fg || !received_pkts || !received_lens || !out || !out_len) return KNWP2_ERR_BAD_ARG;
    size_t rec_len = fg->len_parity;
    for (size_t i = 0; i < received_count; ++i) rec_len ^= received_lens[i];
    if (rec_len > out_cap || rec_len > KNWP2_FEC_MAX_PKT) return KNWP2_ERR_NO_SPACE;
    memcpy(out, fg->parity, rec_len);
    for (size_t i = 0; i < received_count; ++i) {
        size_t n = received_lens[i] < rec_len ? received_lens[i] : rec_len;
        xor_buf(out, received_pkts[i], n);
    }
    *out_len = rec_len;
    return KNWP2_OK;
}

/* ---- L1-Resident 10-bit 4-way Interleaved tANS (FSE) ---- */
static inline uint32_t highbit_u32(uint32_t x) {
#if defined(__GNUC__) || defined(__clang__)
    return 31u - (uint32_t)__builtin_clz(x);
#else
    uint32_t r = 0;
    while (x >>= 1) r++;
    return r;
#endif
}

void knwp2_tans_uniform_freqs(uint16_t freqs[256]) {
    for (uint32_t i = 0; i < 256u; ++i) {
        freqs[i] = (uint16_t)(KNWP2_TANS_TABLE_SIZE / 256u);
    }
}

int knwp2_tans_build(knwp2_tans_table_t *tbl, const uint16_t freqs[256]) {
    if (!tbl || !freqs) return KNWP2_ERR_BAD_ARG;
    uint16_t sym_next[256];
    uint16_t cum[256];
    uint32_t total = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        uint32_t f = freqs[s];
        tbl->freqs[s] = (uint16_t)f;
        cum[s] = (uint16_t)total;
        sym_next[s] = (uint16_t)f;
        if (f > 0u) {
            uint32_t hb = highbit_u32(f);
            uint32_t max_b = KNWP2_TANS_TABLE_LOG - hb;
            tbl->enc_syms[s].state_offset = (uint16_t)total;
            tbl->enc_syms[s].freq = (uint16_t)f;
            tbl->enc_syms[s].min_state_plus = (uint16_t)(f << max_b);
            tbl->enc_syms[s].max_bits_out = (uint8_t)max_b;
            tbl->enc_syms[s]._pad = 0;
        }
        total += f;
    }
    if (total != KNWP2_TANS_TABLE_SIZE) return KNWP2_ERR_CORRUPT;

    uint8_t spread[KNWP2_TANS_TABLE_SIZE];
    uint32_t pos = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        uint32_t f = freqs[s];
        for (uint32_t k = 0; k < f; ++k) {
            spread[pos] = (uint8_t)s;
            pos = (pos + KNWP2_TANS_STEP) & KNWP2_TANS_TABLE_MASK;
        }
    }

    for (uint32_t st = 0; st < KNWP2_TANS_TABLE_SIZE; ++st) {
        uint8_t sym = spread[st];
        uint32_t x_val = sym_next[sym]++;
        uint32_t u = x_val - freqs[sym];
        tbl->state_table[cum[sym] + u] = (uint16_t)st;

        uint32_t hb = highbit_u32(x_val);
        uint32_t nb = KNWP2_TANS_TABLE_LOG - hb;
        tbl->dec_table[st].next_state_base = (uint16_t)((x_val << nb) - KNWP2_TANS_TABLE_SIZE);
        tbl->dec_table[st].sym = sym;
        tbl->dec_table[st].nb_bits = (uint8_t)nb;
    }
    return KNWP2_OK;
}

int knwp2_tans_encode4(
    const knwp2_tans_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    uint8_t *rev_scratch,
    size_t rev_cap
) {
    if (!tbl || !out || !rev_scratch) return KNWP2_ERR_BAD_ARG;
    if (in_len == 0) return 0;
    if (!in || out_cap < 6u) return KNWP2_ERR_NO_SPACE;

    uint32_t st[4] = { 0, 0, 0, 0 };
    uint64_t bit_buf = 0;
    uint32_t bit_cnt = 0;
    size_t rev_pos = 0;

    for (size_t i = in_len; i > 0; --i) {
        size_t idx = i - 1u;
        uint32_t lane = (uint32_t)(idx & 3u);
        const knwp2_tans_enc_sym_t *es = &tbl->enc_syms[in[idx]];
        uint32_t s_enc = st[lane] + KNWP2_TANS_TABLE_SIZE;
        uint32_t nb = (uint32_t)es->max_bits_out - (uint32_t)(s_enc < (uint32_t)es->min_state_plus);
        if (nb > 0u) {
            uint64_t low = (uint64_t)(s_enc & ((1u << nb) - 1u));
            bit_buf |= low << bit_cnt;
            bit_cnt += nb;
            while (bit_cnt >= 8u) {
                if (rev_pos >= rev_cap) return KNWP2_ERR_NO_SPACE;
                rev_scratch[rev_pos++] = (uint8_t)(bit_buf & 0xFFu);
                bit_buf >>= 8;
                bit_cnt -= 8u;
            }
        }
        uint32_t x_val = s_enc >> nb;
        uint32_t u = x_val - (uint32_t)es->freq;
        st[lane] = tbl->state_table[es->state_offset + u];
    }
    if (bit_cnt > 0u) {
        if (rev_pos >= rev_cap) return KNWP2_ERR_NO_SPACE;
        rev_scratch[rev_pos++] = (uint8_t)(bit_buf & 0xFFu);
    }
    if (6u + rev_pos > out_cap) return KNWP2_ERR_NO_SPACE;

    uint32_t hdr_lo = (st[0] & 0x3FFu) | ((st[1] & 0x3FFu) << 10) | ((st[2] & 0x3FFu) << 20);
    uint16_t hdr_hi = (uint16_t)((st[3] & 0x3FFu) | ((bit_cnt & 7u) << 10));
    out[0] = (uint8_t)(hdr_lo & 0xFFu);
    out[1] = (uint8_t)((hdr_lo >> 8) & 0xFFu);
    out[2] = (uint8_t)((hdr_lo >> 16) & 0xFFu);
    out[3] = (uint8_t)((hdr_lo >> 24) & 0xFFu);
    out[4] = (uint8_t)(hdr_hi & 0xFFu);
    out[5] = (uint8_t)((hdr_hi >> 8) & 0xFFu);
    for (size_t i = 0; i < rev_pos; ++i) {
        out[6u + i] = rev_scratch[rev_pos - 1u - i];
    }
    return (int)(6u + rev_pos);
}

int knwp2_tans_decode4(
    const knwp2_tans_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    size_t out_len,
    uint8_t *out,
    size_t out_cap
) {
    if (!tbl || !in || !out) return KNWP2_ERR_BAD_ARG;
    if (out_len == 0) return 0;
    if (in_len < 6u) return KNWP2_ERR_TRUNCATED;
    if (out_len > out_cap) return KNWP2_ERR_NO_SPACE;

    uint32_t hdr_lo = (uint32_t)in[0]
                    | ((uint32_t)in[1] << 8)
                    | ((uint32_t)in[2] << 16)
                    | ((uint32_t)in[3] << 24);
    uint16_t hdr_hi = (uint16_t)((uint16_t)in[4] | ((uint16_t)in[5] << 8));
    uint32_t st[4] = {
        hdr_lo & 0x3FFu,
        (hdr_lo >> 10) & 0x3FFu,
        (hdr_lo >> 20) & 0x3FFu,
        (uint32_t)(hdr_hi & 0x3FFu)
    };
    uint32_t tail_bits = (uint32_t)((hdr_hi >> 10) & 7u);
    const uint8_t *src = in + 6u;
    size_t src_len = in_len - 6u;
    size_t pos = 0;
    uint64_t bit_buf = 0;
    uint32_t bit_cnt = 0;
    if (tail_bits > 0u) {
        if (src_len == 0u) return KNWP2_ERR_TRUNCATED;
        bit_buf = (uint64_t)src[0] & ((1ull << tail_bits) - 1ull);
        bit_cnt = tail_bits;
        pos = 1u;
    }

    const knwp2_tans_dec_entry_t *dt = tbl->dec_table;
    size_t full4 = out_len & ~(size_t)3u;
    size_t i = 0;
    while (i < full4) {
        while (bit_cnt <= 56u && pos < src_len) {
            bit_buf = (bit_buf << 8) | (uint64_t)src[pos++];
            bit_cnt += 8u;
        }
        for (uint32_t lane = 0; lane < 4u; ++lane) {
            knwp2_tans_dec_entry_t e = dt[st[lane]];
            uint32_t nb = e.nb_bits;
            while (bit_cnt < nb && pos < src_len) {
                bit_buf = (bit_buf << 8) | (uint64_t)src[pos++];
                bit_cnt += 8u;
            }
            uint32_t add = 0u;
            if (nb > 0u) {
                if (bit_cnt < nb) return KNWP2_ERR_TRUNCATED;
                bit_cnt -= nb;
                add = (uint32_t)((bit_buf >> bit_cnt) & ((1ull << nb) - 1ull));
                bit_buf &= (bit_cnt == 0u) ? 0ull : ((1ull << bit_cnt) - 1ull);
            }
            st[lane] = (uint32_t)e.next_state_base + add;
            out[i + lane] = e.sym;
        }
        i += 4u;
    }
    for (uint32_t lane = 0; lane < (uint32_t)(out_len - full4); ++lane) {
        knwp2_tans_dec_entry_t e = dt[st[lane]];
        uint32_t nb = e.nb_bits;
        while (bit_cnt < nb && pos < src_len) {
            bit_buf = (bit_buf << 8) | (uint64_t)src[pos++];
            bit_cnt += 8u;
        }
        uint32_t add = 0u;
        if (nb > 0u) {
            if (bit_cnt < nb) return KNWP2_ERR_TRUNCATED;
            bit_cnt -= nb;
            add = (uint32_t)((bit_buf >> bit_cnt) & ((1ull << nb) - 1ull));
            bit_buf &= (bit_cnt == 0u) ? 0ull : ((1ull << bit_cnt) - 1ull);
        }
        st[lane] = (uint32_t)e.next_state_base + add;
        out[full4 + lane] = e.sym;
    }
    size_t extra_bytes = (size_t)(bit_cnt >> 3);
    return (int)(6u + pos - extra_bytes);
}

/* ---- Wave 2: Context-Switched 2-Table 4-Way Interleaved tANS ---- */
int knwp2_tans_encode2_4(
    const knwp2_tans_table_t *tbl_lo,
    const knwp2_tans_table_t *tbl_hi,
    uint8_t split_thresh,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    uint8_t *rev_scratch,
    size_t rev_cap
) {
    if (!tbl_lo || !tbl_hi || !out || !rev_scratch) return KNWP2_ERR_BAD_ARG;
    if (in_len == 0) return 0;
    if (!in || out_cap < 6u) return KNWP2_ERR_NO_SPACE;

    uint32_t st[4] = { 0, 0, 0, 0 };
    uint64_t bit_buf = 0;
    uint32_t bit_cnt = 0;
    size_t rev_pos = 0;

    for (size_t i = in_len; i > 0; --i) {
        size_t idx = i - 1u;
        uint32_t lane = (uint32_t)(idx & 3u);
        uint8_t prev = (idx == 0u) ? 0u : in[idx - 1u];
        const knwp2_tans_table_t *tbl = (prev <= split_thresh) ? tbl_lo : tbl_hi;
        const knwp2_tans_enc_sym_t *es = &tbl->enc_syms[in[idx]];
        uint32_t s_enc = st[lane] + KNWP2_TANS_TABLE_SIZE;
        uint32_t nb = (uint32_t)es->max_bits_out - (uint32_t)(s_enc < (uint32_t)es->min_state_plus);
        if (nb > 0u) {
            uint64_t low = (uint64_t)(s_enc & ((1u << nb) - 1u));
            bit_buf |= low << bit_cnt;
            bit_cnt += nb;
            while (bit_cnt >= 8u) {
                if (rev_pos >= rev_cap) return KNWP2_ERR_NO_SPACE;
                rev_scratch[rev_pos++] = (uint8_t)(bit_buf & 0xFFu);
                bit_buf >>= 8;
                bit_cnt -= 8u;
            }
        }
        uint32_t x_val = s_enc >> nb;
        uint32_t u = x_val - (uint32_t)es->freq;
        st[lane] = tbl->state_table[es->state_offset + u];
    }
    if (bit_cnt > 0u) {
        if (rev_pos >= rev_cap) return KNWP2_ERR_NO_SPACE;
        rev_scratch[rev_pos++] = (uint8_t)(bit_buf & 0xFFu);
    }
    if (6u + rev_pos > out_cap) return KNWP2_ERR_NO_SPACE;

    uint32_t hdr_lo = (st[0] & 0x3FFu) | ((st[1] & 0x3FFu) << 10) | ((st[2] & 0x3FFu) << 20);
    uint16_t hdr_hi = (uint16_t)((st[3] & 0x3FFu) | ((bit_cnt & 7u) << 10));
    out[0] = (uint8_t)(hdr_lo & 0xFFu);
    out[1] = (uint8_t)((hdr_lo >> 8) & 0xFFu);
    out[2] = (uint8_t)((hdr_lo >> 16) & 0xFFu);
    out[3] = (uint8_t)((hdr_lo >> 24) & 0xFFu);
    out[4] = (uint8_t)(hdr_hi & 0xFFu);
    out[5] = (uint8_t)((hdr_hi >> 8) & 0xFFu);
    for (size_t i = 0; i < rev_pos; ++i) {
        out[6u + i] = rev_scratch[rev_pos - 1u - i];
    }
    return (int)(6u + rev_pos);
}

int knwp2_tans_decode2_4(
    const knwp2_tans_table_t *tbl_lo,
    const knwp2_tans_table_t *tbl_hi,
    uint8_t split_thresh,
    const uint8_t *in,
    size_t in_len,
    size_t out_len,
    uint8_t *out,
    size_t out_cap
) {
    if (!tbl_lo || !tbl_hi || !in || !out) return KNWP2_ERR_BAD_ARG;
    if (out_len == 0) return 0;
    if (in_len < 6u) return KNWP2_ERR_TRUNCATED;
    if (out_len > out_cap) return KNWP2_ERR_NO_SPACE;

    uint32_t hdr_lo = (uint32_t)in[0]
                    | ((uint32_t)in[1] << 8)
                    | ((uint32_t)in[2] << 16)
                    | ((uint32_t)in[3] << 24);
    uint16_t hdr_hi = (uint16_t)((uint16_t)in[4] | ((uint16_t)in[5] << 8));
    uint32_t st[4] = {
        hdr_lo & 0x3FFu,
        (hdr_lo >> 10) & 0x3FFu,
        (hdr_lo >> 20) & 0x3FFu,
        (uint32_t)(hdr_hi & 0x3FFu)
    };
    uint32_t tail_bits = (uint32_t)((hdr_hi >> 10) & 7u);
    const uint8_t *src = in + 6u;
    size_t src_len = in_len - 6u;
    size_t pos = 0;
    uint64_t bit_buf = 0;
    uint32_t bit_cnt = 0;
    if (tail_bits > 0u) {
        if (src_len == 0u) return KNWP2_ERR_TRUNCATED;
        bit_buf = (uint64_t)src[0] & ((1ull << tail_bits) - 1ull);
        bit_cnt = tail_bits;
        pos = 1u;
    }

    const knwp2_tans_dec_entry_t *dt_lo = tbl_lo->dec_table;
    const knwp2_tans_dec_entry_t *dt_hi = tbl_hi->dec_table;
    uint8_t prev = 0u;
    for (size_t i = 0; i < out_len; ++i) {
        uint32_t lane = (uint32_t)(i & 3u);
        knwp2_tans_dec_entry_t e = (prev <= split_thresh) ? dt_lo[st[lane]] : dt_hi[st[lane]];
        uint32_t nb = e.nb_bits;
        while (bit_cnt < nb && pos < src_len) {
            bit_buf = (bit_buf << 8) | (uint64_t)src[pos++];
            bit_cnt += 8u;
        }
        uint32_t add = 0u;
        if (nb > 0u) {
            if (bit_cnt < nb) return KNWP2_ERR_TRUNCATED;
            bit_cnt -= nb;
            add = (uint32_t)((bit_buf >> bit_cnt) & ((1ull << nb) - 1ull));
            bit_buf &= (bit_cnt == 0u) ? 0ull : ((1ull << bit_cnt) - 1ull);
        }
        st[lane] = (uint32_t)e.next_state_base + add;
        out[i] = e.sym;
        prev = e.sym;
    }
    return (int)(6u + pos - (size_t)(bit_cnt >> 3));
}

/* ---- Wave 2: Adaptive FEC Controller ---- */
void knwp2_afec_reset(knwp2_adaptive_fec_t *af) {
    if (!af) return;
    af->loss_ema_q16 = 0;
    af->current_k = 0;
}

void knwp2_afec_observe(knwp2_adaptive_fec_t *af, int lost) {
    if (!af) return;
    uint32_t sample = lost ? 65535u : 0u;
    af->loss_ema_q16 = (af->loss_ema_q16 * 31u + sample + 16u) >> 5;
    if (af->loss_ema_q16 < 328u) {
        af->current_k = 0u;
    } else if (af->loss_ema_q16 < 2294u) {
        af->current_k = 8u;
    } else {
        af->current_k = 4u;
    }
}

uint32_t knwp2_afec_k(const knwp2_adaptive_fec_t *af) {
    return af ? af->current_k : 0u;
}

/* ---- Wave 2: Pluggable Callback Streaming Wrapper (`knwp2_stream_*`) ---- */
int knwp2_stream_init(
    knwp2_stream_t *s,
    knwp2_transport_profile_t profile,
    const knwp2_pred_config_t *cfg,
    knwp2_send_fn send_cb,
    knwp2_recv_fn recv_cb,
    void *io_ctx
) {
    if (!s || !cfg) return KNWP2_ERR_BAD_ARG;
    memset(s, 0, sizeof(*s));
    s->profile = profile;
    s->cfg = *cfg;
    s->send_cb = send_cb;
    s->recv_cb = recv_cb;
    s->io_ctx = io_ctx;
    knwp2_stream_reset(s);
    return KNWP2_OK;
}

void knwp2_stream_reset(knwp2_stream_t *s) {
    if (!s) return;
    knwp2_s2c_reset(&s->s2c_enc);
    knwp2_s2c_reset(&s->s2c_dec);
    knwp2_c2s_reset(&s->c2s_enc);
    knwp2_c2s_reset(&s->c2s_dec);
    knwp2_udp_reset(&s->udp_tx);
    knwp2_udp_reset(&s->udp_rx);
    knwp2_fec_reset(&s->fec_tx);
    knwp2_afec_reset(&s->afec);
    s->tx_seq = 0;
    s->rx_ack_seq = 0;
    s->rx_ack_bitmap = 0;
    s->has_rx = 0;
    s->coalesce_len = 0;
    s->coalesce_count = 0;
}

void knwp2_stream_on_ack(knwp2_stream_t *s, uint32_t seq, int lost) {
    if (!s) return;
    knwp2_afec_observe(&s->afec, lost);
    if (!lost) knwp2_udp_mark_acked(&s->udp_tx, seq);
}

int knwp2_stream_flush(knwp2_stream_t *s) {
    if (!s || !s->send_cb) return KNWP2_ERR_BAD_ARG;
    if (s->coalesce_len == 0) return KNWP2_OK;
    int rc = s->send_cb(s->io_ctx, s->coalesce_buf, s->coalesce_len, 1);
    s->coalesce_len = 0;
    s->coalesce_count = 0;
    return rc;
}

int knwp2_stream_send_s2c(knwp2_stream_t *s, const knwp2_s2c_frame_t *frame, int force_kf) {
    if (!s || !frame || !s->send_cb) return KNWP2_ERR_BAD_ARG;
    int n = 0;
    switch (s->profile) {
    case KNWP2_PROFILE_WEBRTC_DC:
    case KNWP2_PROFILE_PLAIN_UDP: {
        uint32_t seq = s->tx_seq++;
        n = udp_encode_profile(&s->udp_tx, s->profile, seq, s->rx_ack_seq, s->rx_ack_bitmap, frame, &s->cfg, s->tx_buf, sizeof(s->tx_buf));
        if (n < 0) return n;
        int rc = s->send_cb(s->io_ctx, s->tx_buf, (size_t)n, 0);
        if (rc < 0) return rc;
        uint32_t k = knwp2_afec_k(&s->afec);
        if (k > 0u) {
            if (knwp2_fec_feed(&s->fec_tx, s->tx_buf, (size_t)n) == KNWP2_OK && s->fec_tx.count >= k) {
                /* Emit lightweight parity packet tagged with 0xFE + uint16_t LE length on unreliable channel. */
                if (s->fec_tx.max_len + 3u <= sizeof(s->tx_buf) && s->fec_tx.len_parity <= 0xFFFFu) {
                    uint16_t lp = (uint16_t)s->fec_tx.len_parity;
                    s->tx_buf[0] = 0xFEu;
                    s->tx_buf[1] = (uint8_t)(lp & 0xFFu);
                    s->tx_buf[2] = (uint8_t)((lp >> 8) & 0xFFu);
                    memcpy(s->tx_buf + 3u, s->fec_tx.parity, s->fec_tx.max_len);
                    (void)s->send_cb(s->io_ctx, s->tx_buf, s->fec_tx.max_len + 3u, 0);
                }
                knwp2_fec_reset(&s->fec_tx);
            }
        }
        return n;
    }
    case KNWP2_PROFILE_WEBTRANSPORT: {
        int rel = 0;
        n = knwp2_encode_webtransport(&s->s2c_enc, frame, &s->cfg, force_kf, s->tx_buf, sizeof(s->tx_buf), &rel);
        if (n < 0) return n;
        int rc = s->send_cb(s->io_ctx, s->tx_buf, (size_t)n, rel);
        return (rc < 0) ? rc : n;
    }
    case KNWP2_PROFILE_WEBSOCKET: {
        n = knwp2_encode_s2c_fast(&s->s2c_enc, frame, &s->cfg, force_kf, s->tx_buf, sizeof(s->tx_buf));
        if (n < 0) return n;
        int rc = s->send_cb(s->io_ctx, s->tx_buf, (size_t)n, 1);
        return (rc < 0) ? rc : n;
    }
    case KNWP2_PROFILE_PLAIN_TCP: {
        n = knwp2_encode_s2c_fast(&s->s2c_enc, frame, &s->cfg, force_kf, s->tx_buf, sizeof(s->tx_buf));
        if (n < 0) return n;
        if (s->coalesce_len + (size_t)n > sizeof(s->coalesce_buf)) {
            int frc = knwp2_stream_flush(s);
            if (frc < 0) return frc;
        }
        memcpy(s->coalesce_buf + s->coalesce_len, s->tx_buf, (size_t)n);
        s->coalesce_len += (size_t)n;
        s->coalesce_count++;
        return n;
    }
    }
    return KNWP2_ERR_BAD_ARG;
}

int knwp2_stream_recv_s2c(knwp2_stream_t *s, knwp2_s2c_frame_t *out_frame, int *out_applied) {
    if (!s || !out_frame || !out_applied || !s->recv_cb) return KNWP2_ERR_BAD_ARG;
    *out_applied = 0;
    int is_rel = 0;
    int n = s->recv_cb(s->io_ctx, s->tx_buf, sizeof(s->tx_buf), &is_rel);
    if (n <= 0) return n;
    if (s->profile == KNWP2_PROFILE_WEBRTC_DC || s->profile == KNWP2_PROFILE_PLAIN_UDP) {
        if (s->tx_buf[0] == 0xFEu) return 0; /* parity packet handled by caller FEC ring */
        knwp2_udp_hdr4_t hdr;
        int rc = knwp2_udp_decode(&s->udp_rx, s->tx_buf, (size_t)n, &s->cfg, &hdr, out_frame, out_applied);
        if (rc == KNWP2_OK && *out_applied) {
            if (s->has_rx) {
                uint8_t d = (uint8_t)(hdr.seq - s->rx_ack_seq);
                s->rx_ack_bitmap = (d < 8u) ? (uint8_t)((s->rx_ack_bitmap << d) | 1u) : 1u;
            } else {
                s->rx_ack_bitmap = 1u;
                s->has_rx = 1u;
            }
            s->rx_ack_seq = hdr.seq;
        }
        return rc < 0 ? rc : n;
    }
    int used = knwp2_decode_s2c_fast(&s->s2c_dec, s->tx_buf, (size_t)n, &s->cfg, out_frame);
    if (used < 0) return used;
    *out_applied = 1;
    return used;
}

int knwp2_stream_send_c2s(knwp2_stream_t *s, const knwp2_c2s_frame_t *frame, int force_kf) {
    if (!s || !frame || !s->send_cb) return KNWP2_ERR_BAD_ARG;
    int n = knwp2_encode_c2s_fast(&s->c2s_enc, frame, &s->cfg, force_kf, s->tx_buf, sizeof(s->tx_buf));
    if (n < 0) return n;
    int rel = (s->profile != KNWP2_PROFILE_PLAIN_UDP && s->profile != KNWP2_PROFILE_WEBRTC_DC);
    int rc = s->send_cb(s->io_ctx, s->tx_buf, (size_t)n, rel);
    return (rc < 0) ? rc : n;
}

int knwp2_stream_recv_c2s(knwp2_stream_t *s, knwp2_c2s_frame_t *out_frame) {
    if (!s || !out_frame || !s->recv_cb) return KNWP2_ERR_BAD_ARG;
    int is_rel = 0;
    int n = s->recv_cb(s->io_ctx, s->tx_buf, sizeof(s->tx_buf), &is_rel);
    if (n <= 0) return n;
    return knwp2_decode_c2s_fast(&s->c2s_dec, s->tx_buf, (size_t)n, &s->cfg, out_frame);
}

/* ---- Negotiated KNWP2 Wire Framing (magic 0x4B, 0x32 = "K2") ---- */

int knwp2_wire_is_magic(const uint8_t *data, size_t len) {
    return (data != NULL && len >= KNWP2_WIRE_HDR_SIZE &&
            data[0] == KNWP2_WIRE_MAGIC0 && data[1] == KNWP2_WIRE_MAGIC1) ? 1 : 0;
}

uint8_t knwp2_wire_sniff_kind(const uint8_t *in, size_t in_len, uint8_t *out_flags) {
    if (!knwp2_wire_is_magic(in, in_len)) return 0u;
    uint8_t tag = in[2];
    if (out_flags) *out_flags = (uint8_t)(tag & ~KNWP2_WIRE_KIND_MASK);
    return (uint8_t)(tag & KNWP2_WIRE_KIND_MASK);
}

static int wire_cap_encode_kind(uint8_t kind, uint8_t profile, uint8_t cap_bits, uint8_t *out, size_t out_cap) {
    if (!out || out_cap < KNWP2_WIRE_CAP_SIZE) return KNWP2_ERR_NO_SPACE;
    out[0] = KNWP2_WIRE_MAGIC0;
    out[1] = KNWP2_WIRE_MAGIC1;
    out[2] = (uint8_t)((kind & KNWP2_WIRE_KIND_MASK) | KNWP2_WIRE_FLAG_CAP);
    out[3] = (uint8_t)KNWP2_ABI_VERSION;
    out[4] = profile;
    out[5] = cap_bits;
    return (int)KNWP2_WIRE_CAP_SIZE;
}

int knwp2_wire_cap_encode(uint8_t profile, uint8_t cap_bits, uint8_t *out, size_t out_cap) {
    return wire_cap_encode_kind(KNWP2_WIRE_CAP, profile, cap_bits, out, out_cap);
}

int knwp2_wire_cap_ack_encode(uint8_t profile, uint8_t cap_bits, uint8_t *out, size_t out_cap) {
    return wire_cap_encode_kind(KNWP2_WIRE_CAP_ACK, profile, cap_bits, out, out_cap);
}

int knwp2_wire_cap_decode(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out_kind,
    uint8_t *out_ver,
    uint8_t *out_profile,
    uint8_t *out_cap_bits
) {
    if (!in || in_len < KNWP2_WIRE_CAP_SIZE) return KNWP2_ERR_TRUNCATED;
    uint8_t flags = 0;
    uint8_t kind = knwp2_wire_sniff_kind(in, in_len, &flags);
    if (kind != KNWP2_WIRE_CAP && kind != KNWP2_WIRE_CAP_ACK) return KNWP2_ERR_CORRUPT;
    if (in[3] != (uint8_t)KNWP2_ABI_VERSION) return KNWP2_ERR_CORRUPT;
    if (out_kind) *out_kind = kind;
    if (out_ver) *out_ver = in[3];
    if (out_profile) *out_profile = in[4];
    if (out_cap_bits) *out_cap_bits = in[5];
    return (int)KNWP2_WIRE_CAP_SIZE;
}

/* V2 extension tail bitmask per player (1 byte mask + only changed fields). */
#define KNWP2_V2E_STEP           (1u << 0) /* int16 step_val_x256 (2 B) */
#define KNWP2_V2E_AIM            (1u << 1) /* uint8 aim_x255 (1 B) */
#define KNWP2_V2E_ACTIVE         (1u << 2) /* inline bit (0 B) */
#define KNWP2_V2E_PING           (1u << 3) /* uint16 ping_ms (2 B) */
#define KNWP2_V2E_GRAPPLE_ACTIVE (1u << 4) /* inline bit (0 B) */
#define KNWP2_V2E_GRAPPLE        (1u << 5) /* int32[3] grapple point (12 B) */

static void v2_put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t) (v & 0xFFu);
    p[1] = (uint8_t) ((v >> 8) & 0xFFu);
}

static uint16_t v2_get_u16_le(const uint8_t *p) {
    return (uint16_t) p[0] | ((uint16_t) p[1] << 8);
}

static void v2_put_i32_le(uint8_t *p, int32_t v) {
    uint32_t u = (uint32_t) v;
    p[0] = (uint8_t) (u & 0xFFu);
    p[1] = (uint8_t) ((u >> 8) & 0xFFu);
    p[2] = (uint8_t) ((u >> 16) & 0xFFu);
    p[3] = (uint8_t) ((u >> 24) & 0xFFu);
}

static int32_t v2_get_i32_le(const uint8_t *p) {
    uint32_t u = (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
    return (int32_t) u;
}

static knwp2_v2_ext_slot_t *v2_ext_find(knwp2_s2c_state_t *st, uint16_t sid) {
    for (uint32_t i = 0; i < KNWP2_MAX_PLAYERS; i++) {
        if (st->v2_ext[i].valid && st->v2_ext[i].sid == sid) return &st->v2_ext[i];
    }
    return NULL;
}

static knwp2_v2_ext_slot_t *v2_ext_slot_for(knwp2_s2c_state_t *st, uint16_t sid, uint32_t fallback_idx) {
    knwp2_v2_ext_slot_t *s = v2_ext_find(st, sid);
    if (s) return s;
    for (uint32_t i = 0; i < KNWP2_MAX_PLAYERS; i++) {
        if (!st->v2_ext[i].valid) return &st->v2_ext[i];
    }
    return &st->v2_ext[fallback_idx % KNWP2_MAX_PLAYERS];
}

static void v2_ext_prune(knwp2_s2c_state_t *st, const knwp2_player_state_t *players, uint16_t count) {
    for (uint32_t i = 0; i < KNWP2_MAX_PLAYERS; i++) {
        if (!st->v2_ext[i].valid) continue;
        int present = 0;
        for (uint16_t j = 0; j < count; j++) {
            if (players[j].sid == st->v2_ext[i].sid) {
                present = 1;
                break;
            }
        }
        if (!present) memset(&st->v2_ext[i], 0, sizeof(st->v2_ext[i]));
    }
}

int knwp2_wire_encode_s2c(
    knwp2_s2c_state_t *st,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t extra_flags,
    uint8_t *out,
    size_t out_cap
) {
    if (!st || !frame || !out || out_cap <= KNWP2_WIRE_HDR_SIZE) return KNWP2_ERR_BAD_ARG;
    const int is_kf = force_keyframe || !st->initialized;
    int n = knwp2_encode_s2c_fast(st, frame, cfg, force_keyframe, out + KNWP2_WIRE_HDR_SIZE, out_cap - KNWP2_WIRE_HDR_SIZE);
    if (n < 0) return n;
    size_t pos = (size_t) KNWP2_WIRE_HDR_SIZE + (size_t) n;
    uint8_t flags = (uint8_t) (extra_flags & ~KNWP2_WIRE_KIND_MASK);
    if (is_kf) flags |= KNWP2_WIRE_FLAG_KF;

    if (flags & KNWP2_WIRE_FLAG_V2_EXT) {
        for (uint16_t i = 0; i < frame->player_count; i++) {
            const knwp2_player_state_t *p = &frame->players[i];
            knwp2_v2_ext_slot_t *base = v2_ext_slot_for(st, p->sid, i);
            int full = is_kf || !st->v2_ext_valid || !base->valid || base->sid != p->sid;
            uint8_t m = 0u;
            if (p->active) m |= KNWP2_V2E_ACTIVE;
            if (p->grapple_active) m |= KNWP2_V2E_GRAPPLE_ACTIVE;
            if (full ? (p->step_val_x256 != 0) : (p->step_val_x256 != base->step_val_x256)) m |= KNWP2_V2E_STEP;
            if (full ? (p->aim_x255 != 0) : (p->aim_x255 != base->aim_x255)) m |= KNWP2_V2E_AIM;
            if (full ? (p->ping_ms != 0) : (p->ping_ms != base->ping_ms)) m |= KNWP2_V2E_PING;
            if (p->grapple_active &&
                (full || !base->grapple_active ||
                 p->grapple[0] != base->grapple[0] ||
                 p->grapple[1] != base->grapple[1] ||
                 p->grapple[2] != base->grapple[2])) {
                m |= KNWP2_V2E_GRAPPLE;
            }
            size_t need = 1u + ((m & KNWP2_V2E_STEP) ? 2u : 0u) + ((m & KNWP2_V2E_AIM) ? 1u : 0u) +
                          ((m & KNWP2_V2E_PING) ? 2u : 0u) + ((m & KNWP2_V2E_GRAPPLE) ? 12u : 0u);
            if (pos + need > out_cap) return KNWP2_ERR_NO_SPACE;
            out[pos++] = m;
            if (m & KNWP2_V2E_STEP) { v2_put_u16_le(out + pos, (uint16_t) p->step_val_x256); pos += 2u; }
            if (m & KNWP2_V2E_AIM)  { out[pos++] = p->aim_x255; }
            if (m & KNWP2_V2E_PING) { v2_put_u16_le(out + pos, p->ping_ms); pos += 2u; }
            if (m & KNWP2_V2E_GRAPPLE) {
                v2_put_i32_le(out + pos, p->grapple[0]); pos += 4u;
                v2_put_i32_le(out + pos, p->grapple[1]); pos += 4u;
                v2_put_i32_le(out + pos, p->grapple[2]); pos += 4u;
            }
            base->sid = p->sid;
            base->valid = 1u;
            base->step_val_x256 = p->step_val_x256;
            base->aim_x255 = p->aim_x255;
            base->active = p->active;
            base->ping_ms = p->ping_ms;
            base->grapple_active = p->grapple_active;
            if (p->grapple_active) {
                base->grapple[0] = p->grapple[0];
                base->grapple[1] = p->grapple[1];
                base->grapple[2] = p->grapple[2];
            } else {
                base->grapple[0] = base->grapple[1] = base->grapple[2] = 0;
            }
        }
        v2_ext_prune(st, frame->players, frame->player_count);
        st->v2_ext_valid = 1u;
    }

    out[0] = KNWP2_WIRE_MAGIC0;
    out[1] = KNWP2_WIRE_MAGIC1;
    out[2] = (uint8_t) (KNWP2_WIRE_S2C | flags);
    return (int) pos;
}

int knwp2_wire_decode_s2c(
    knwp2_s2c_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_s2c_frame_t *out_frame,
    uint8_t *out_flags
) {
    if (!st || !in || !out_frame) return KNWP2_ERR_BAD_ARG;
    uint8_t flags = 0;
    if (knwp2_wire_sniff_kind(in, in_len, &flags) != KNWP2_WIRE_S2C) return KNWP2_ERR_CORRUPT;
    int n = knwp2_decode_s2c_fast(st, in + KNWP2_WIRE_HDR_SIZE, in_len - KNWP2_WIRE_HDR_SIZE, cfg, out_frame);
    if (n < 0) return n;
    size_t pos = (size_t) KNWP2_WIRE_HDR_SIZE + (size_t) n;

    if (flags & KNWP2_WIRE_FLAG_V2_EXT) {
        int full_kf = (flags & KNWP2_WIRE_FLAG_KF) != 0;
        for (uint16_t i = 0; i < out_frame->player_count; i++) {
            if (pos >= in_len) return KNWP2_ERR_TRUNCATED;
            uint8_t m = in[pos++];
            knwp2_player_state_t *p = &out_frame->players[i];
            knwp2_v2_ext_slot_t *base = v2_ext_slot_for(st, p->sid, i);
            int use_base = (!full_kf && st->v2_ext_valid && base->valid && base->sid == p->sid);

            p->active = (m & KNWP2_V2E_ACTIVE) ? 1u : 0u;
            p->grapple_active = (m & KNWP2_V2E_GRAPPLE_ACTIVE) ? 1u : 0u;

            if (m & KNWP2_V2E_STEP) {
                if (pos + 2u > in_len) return KNWP2_ERR_TRUNCATED;
                p->step_val_x256 = (int16_t) v2_get_u16_le(in + pos); pos += 2u;
            } else {
                p->step_val_x256 = use_base ? base->step_val_x256 : 0;
            }

            if (m & KNWP2_V2E_AIM) {
                if (pos + 1u > in_len) return KNWP2_ERR_TRUNCATED;
                p->aim_x255 = in[pos++];
            } else {
                p->aim_x255 = use_base ? base->aim_x255 : 0u;
            }

            if (m & KNWP2_V2E_PING) {
                if (pos + 2u > in_len) return KNWP2_ERR_TRUNCATED;
                p->ping_ms = v2_get_u16_le(in + pos); pos += 2u;
            } else {
                p->ping_ms = use_base ? base->ping_ms : 0u;
            }

            if (m & KNWP2_V2E_GRAPPLE) {
                if (pos + 12u > in_len) return KNWP2_ERR_TRUNCATED;
                p->grapple[0] = v2_get_i32_le(in + pos); pos += 4u;
                p->grapple[1] = v2_get_i32_le(in + pos); pos += 4u;
                p->grapple[2] = v2_get_i32_le(in + pos); pos += 4u;
            } else if (p->grapple_active && use_base) {
                p->grapple[0] = base->grapple[0];
                p->grapple[1] = base->grapple[1];
                p->grapple[2] = base->grapple[2];
            } else {
                p->grapple[0] = p->grapple[1] = p->grapple[2] = 0;
            }

            base->sid = p->sid;
            base->valid = 1u;
            base->step_val_x256 = p->step_val_x256;
            base->aim_x255 = p->aim_x255;
            base->active = p->active;
            base->ping_ms = p->ping_ms;
            base->grapple_active = p->grapple_active;
            base->grapple[0] = p->grapple[0];
            base->grapple[1] = p->grapple[1];
            base->grapple[2] = p->grapple[2];
        }
        v2_ext_prune(st, out_frame->players, out_frame->player_count);
        st->v2_ext_valid = 1u;
    } else {
        for (uint16_t i = 0; i < out_frame->player_count; i++) {
            knwp2_player_state_t *p = &out_frame->players[i];
            p->step_val_x256 = 0;
            p->aim_x255 = 0u;
            p->active = 1u;
            p->ping_ms = 0u;
            p->grapple_active = 0u;
            p->grapple[0] = p->grapple[1] = p->grapple[2] = 0;
        }
    }

    if (out_flags) *out_flags = flags;
    return (int) pos;
}

int knwp2_wire_encode_c2s(
    knwp2_c2s_state_t *st,
    const knwp2_c2s_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    int force_keyframe,
    uint8_t *out,
    size_t out_cap
) {
    if (!st || !frame || !out || out_cap <= KNWP2_WIRE_HDR_SIZE) return KNWP2_ERR_BAD_ARG;
    int n = knwp2_encode_c2s_fast(st, frame, cfg, force_keyframe, out + KNWP2_WIRE_HDR_SIZE, out_cap - KNWP2_WIRE_HDR_SIZE);
    if (n < 0) return n;
    uint8_t flags = force_keyframe ? KNWP2_WIRE_FLAG_KF : 0u;
    out[0] = KNWP2_WIRE_MAGIC0;
    out[1] = KNWP2_WIRE_MAGIC1;
    out[2] = (uint8_t)(KNWP2_WIRE_C2S | flags);
    return (int)KNWP2_WIRE_HDR_SIZE + n;
}

int knwp2_wire_decode_c2s(
    knwp2_c2s_state_t *st,
    const uint8_t *in,
    size_t in_len,
    const knwp2_pred_config_t *cfg,
    knwp2_c2s_frame_t *out_frame,
    uint8_t *out_flags
) {
    if (!st || !in || !out_frame) return KNWP2_ERR_BAD_ARG;
    uint8_t flags = 0;
    if (knwp2_wire_sniff_kind(in, in_len, &flags) != KNWP2_WIRE_C2S) return KNWP2_ERR_CORRUPT;
    int n = knwp2_decode_c2s_fast(st, in + KNWP2_WIRE_HDR_SIZE, in_len - KNWP2_WIRE_HDR_SIZE, cfg, out_frame);
    if (n < 0) return n;
    if (out_flags) *out_flags = flags;
    return (int)KNWP2_WIRE_HDR_SIZE + n;
}

int knwp2_wire_encode_udp_s2c(
    knwp2_udp_endpoint_t *ep,
    uint32_t seq,
    uint8_t ack_seq,
    uint8_t ack_bitmap,
    const knwp2_s2c_frame_t *frame,
    const knwp2_pred_config_t *cfg,
    uint8_t *out,
    size_t out_cap
) {
    if (!ep || !frame || !out || out_cap <= KNWP2_WIRE_HDR_SIZE) return KNWP2_ERR_BAD_ARG;
    int n = knwp2_udp_encode(ep, seq, ack_seq, ack_bitmap, frame, cfg,
                             out + KNWP2_WIRE_HDR_SIZE, out_cap - KNWP2_WIRE_HDR_SIZE);
    if (n < 0) return n;
    out[0] = KNWP2_WIRE_MAGIC0;
    out[1] = KNWP2_WIRE_MAGIC1;
    out[2] = KNWP2_WIRE_UDP_S2C;
    return (int)KNWP2_WIRE_HDR_SIZE + n;
}

int knwp2_wire_decode_udp_s2c(
    knwp2_udp_endpoint_t *ep,
    const uint8_t *pkt,
    size_t pkt_len,
    const knwp2_pred_config_t *cfg,
    knwp2_udp_hdr4_t *out_hdr,
    knwp2_s2c_frame_t *out_frame,
    int *out_applied
) {
    if (!ep || !pkt || !out_hdr || !out_frame || !out_applied) return KNWP2_ERR_BAD_ARG;
    uint8_t flags = 0;
    if (knwp2_wire_sniff_kind(pkt, pkt_len, &flags) != KNWP2_WIRE_UDP_S2C) return KNWP2_ERR_CORRUPT;
    return knwp2_udp_decode(ep, pkt + KNWP2_WIRE_HDR_SIZE, pkt_len - KNWP2_WIRE_HDR_SIZE,
                            cfg, out_hdr, out_frame, out_applied);
}
