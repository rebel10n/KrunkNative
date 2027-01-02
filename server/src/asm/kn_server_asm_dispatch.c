#include "kn_server_asm.h"
#include "kn_asm.h"

#include <math.h>
#include <string.h>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

#define KN_SRV_INV_2PI     0.15915494309189535f
#define KN_SRV_TWO_PI      6.28318530717958647f
#define KN_SRV_NEG_HALF_PI (-1.57079632679489662f)
#define KN_SRV_POS_HALF_PI 1.57079632679489662f
#define KN_SRV_ANG_SCALE   10430.3783504704527f /* 32767.0f / pi */

/* =========================================================================
 * Portable C11 scalar fallbacks
 * ========================================================================= */

void kn_srv_quantize_pos4_scalar(int16_t out[4], const float pos[4], float scale) {
    if (!out || !pos) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        float v = pos[i] * scale;
        long r = lrintf(v);
        if (r > 32767) r = 32767;
        if (r < -32768) r = -32768;
        out[i] = (int16_t)r;
    }
}

void kn_srv_unquantize_pos4_scalar(float out[4], const int16_t in_q[4], float inv_scale) {
    if (!out || !in_q) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        out[i] = (float)in_q[i] * inv_scale;
    }
}

void kn_srv_quantize_i16_sym4_scalar(int16_t out[4], const float vals[4], const float scales[4]) {
    if (!out || !vals || !scales) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (!isfinite(vals[i])) {
            out[i] = 0;
            continue;
        }
        const float s = roundf(vals[i] * scales[i]);
        if (s <= -32767.0f) {
            out[i] = -32767;
        } else if (s >= 32767.0f) {
            out[i] = 32767;
        } else {
            out[i] = (int16_t)s;
        }
    }
}

void kn_srv_quantize_dir4_scalar(int16_t out_q[8], const float yaw[4], const float pitch[4]) {
    if (!out_q || !yaw || !pitch) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        float y = isfinite(yaw[i]) ? yaw[i] : 0.0f;
        float turns = rintf(y * KN_SRV_INV_2PI);
        y = y - turns * KN_SRV_TWO_PI;
        long yq = lrintf(y * KN_SRV_ANG_SCALE);
        if (yq > 32767) yq = 32767;
        if (yq < -32767) yq = -32767;

        float p = isfinite(pitch[i]) ? pitch[i] : 0.0f;
        if (p < KN_SRV_NEG_HALF_PI) p = KN_SRV_NEG_HALF_PI;
        if (p > KN_SRV_POS_HALF_PI) p = KN_SRV_POS_HALF_PI;
        long pq = lrintf(p * KN_SRV_ANG_SCALE);
        if (pq > 32767) pq = 32767;
        if (pq < -32767) pq = -32767;

        out_q[i * 2 + 0] = (int16_t)yq;
        out_q[i * 2 + 1] = (int16_t)pq;
    }
}

size_t kn_srv_diff_u32_mask_scalar(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask) {
    if (!cur || !prev || count == 0) {
        return 0;
    }
    size_t diff_count = 0;
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        uint8_t m = 0;
        for (size_t b = 0; b < 8; b++) {
            if (cur[i + b] != prev[i + b]) {
                m |= (uint8_t)(1u << b);
                diff_count++;
            }
        }
        if (out_mask) {
            out_mask[i >> 3] = m;
        }
    }
    if (i < count) {
        uint8_t m = 0;
        for (size_t b = 0; i + b < count; b++) {
            if (cur[i + b] != prev[i + b]) {
                m |= (uint8_t)(1u << b);
                diff_count++;
            }
        }
        if (out_mask) {
            out_mask[i >> 3] = m;
        }
    }
    return diff_count;
}

/* =========================================================================
 * WASM SIMD128 implementations
 * ========================================================================= */

#if defined(__wasm_simd128__)

void kn_srv_quantize_pos4_wasm_simd128(int16_t out[4], const float pos[4], float scale) {
    if (!out || !pos) {
        return;
    }
    v128_t v = wasm_f32x4_mul(wasm_v128_load(pos), wasm_f32x4_splat(scale));
    v = wasm_f32x4_nearest(v);
    v128_t q32 = wasm_i32x4_trunc_sat_f32x4(v);
    v128_t q16 = wasm_i16x8_narrow_i32x4(q32, q32);
    wasm_v128_store64_lane(out, q16, 0);
}

void kn_srv_unquantize_pos4_wasm_simd128(float out[4], const int16_t in_q[4], float inv_scale) {
    if (!out || !in_q) {
        return;
    }
    v128_t q16 = wasm_v128_load64_zero(in_q);
    v128_t q32 = wasm_i32x4_extend_low_i16x8(q16);
    v128_t f = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(q32), wasm_f32x4_splat(inv_scale));
    wasm_v128_store(out, f);
}

void kn_srv_quantize_i16_sym4_wasm_simd128(int16_t out[4], const float vals[4], const float scales[4]) {
    if (!out || !vals || !scales) {
        return;
    }
    const v128_t abs_mask = wasm_i32x4_splat(0x7fffffff);
    const v128_t sign_mask = wasm_i32x4_splat((int32_t)0x80000000u);
    const v128_t vinf = wasm_f32x4_splat(INFINITY);
    const v128_t vmin = wasm_f32x4_splat(-32767.0f);
    const v128_t vmax = wasm_f32x4_splat(32767.0f);
    const v128_t vhalf = wasm_f32x4_splat(0.5f);
    const v128_t vone = wasm_f32x4_splat(1.0f);

    v128_t v = wasm_v128_load(vals);
    v128_t fin = wasm_f32x4_lt(wasm_v128_and(v, abs_mask), vinf);
    v = wasm_v128_and(v, fin);

    v128_t s = wasm_f32x4_mul(v, wasm_v128_load(scales));
    s = wasm_f32x4_min(wasm_f32x4_max(s, vmin), vmax);

    /* Exact round-half-away-from-zero matching roundf() on [-32767, 32767]. */
    v128_t t = wasm_f32x4_trunc(s);
    v128_t frac = wasm_f32x4_abs(wasm_f32x4_sub(s, t));
    v128_t ge_half = wasm_f32x4_ge(frac, vhalf);
    v128_t bump = wasm_v128_and(ge_half, wasm_v128_or(wasm_v128_and(s, sign_mask), vone));
    v128_t q32 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_add(t, bump));
    v128_t q16 = wasm_i16x8_narrow_i32x4(q32, q32);
    wasm_v128_store64_lane(out, q16, 0);
}

void kn_srv_quantize_dir4_wasm_simd128(int16_t out_q[8], const float yaw[4], const float pitch[4]) {
    if (!out_q || !yaw || !pitch) {
        return;
    }
    const v128_t abs_mask = wasm_i32x4_splat(0x7fffffff);
    const v128_t vinf = wasm_f32x4_splat(INFINITY);

    v128_t vy = wasm_v128_load(yaw);
    v128_t y_fin = wasm_f32x4_lt(wasm_v128_and(vy, abs_mask), vinf);
    vy = wasm_v128_and(vy, y_fin);
    v128_t turns = wasm_f32x4_nearest(wasm_f32x4_mul(vy, wasm_f32x4_splat(KN_SRV_INV_2PI)));
    vy = wasm_f32x4_sub(vy, wasm_f32x4_mul(turns, wasm_f32x4_splat(KN_SRV_TWO_PI)));

    v128_t vp = wasm_v128_load(pitch);
    v128_t p_fin = wasm_f32x4_lt(wasm_v128_and(vp, abs_mask), vinf);
    vp = wasm_v128_and(vp, p_fin);
    vp = wasm_f32x4_max(vp, wasm_f32x4_splat(KN_SRV_NEG_HALF_PI));
    vp = wasm_f32x4_min(vp, wasm_f32x4_splat(KN_SRV_POS_HALF_PI));

    const v128_t vscale = wasm_f32x4_splat(KN_SRV_ANG_SCALE);
    const v128_t vmin = wasm_i32x4_splat(-32767);
    const v128_t vmax = wasm_i32x4_splat(32767);
    v128_t yq = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(wasm_f32x4_mul(vy, vscale)));
    v128_t pq = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(wasm_f32x4_mul(vp, vscale)));
    yq = wasm_i32x4_min(vmax, wasm_i32x4_max(vmin, yq));
    pq = wasm_i32x4_min(vmax, wasm_i32x4_max(vmin, pq));

    v128_t lo = wasm_i32x4_shuffle(yq, pq, 0, 4, 1, 5);
    v128_t hi = wasm_i32x4_shuffle(yq, pq, 2, 6, 3, 7);
    wasm_v128_store(out_q, wasm_i16x8_narrow_i32x4(lo, hi));
}

size_t kn_srv_diff_u32_mask_wasm_simd128(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask) {
    if (!cur || !prev || count == 0) {
        return 0;
    }
    size_t diff_count = 0;
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        v128_t eq0 = wasm_i32x4_eq(wasm_v128_load(cur + i), wasm_v128_load(prev + i));
        v128_t eq1 = wasm_i32x4_eq(wasm_v128_load(cur + i + 4), wasm_v128_load(prev + i + 4));
        uint32_t m0 = (uint32_t)wasm_i32x4_bitmask(eq0) ^ 0xFu;
        uint32_t m1 = (uint32_t)wasm_i32x4_bitmask(eq1) ^ 0xFu;
        uint32_t m = m0 | (m1 << 4);
        if (out_mask) {
            out_mask[i >> 3] = (uint8_t)m;
        }
        diff_count += (size_t)__builtin_popcount(m);
    }
    if (i < count) {
        uint8_t m = 0;
        for (size_t b = 0; i + b < count; b++) {
            if (cur[i + b] != prev[i + b]) {
                m |= (uint8_t)(1u << b);
                diff_count++;
            }
        }
        if (out_mask) {
            out_mask[i >> 3] = m;
        }
    }
    return diff_count;
}

#endif /* __wasm_simd128__ */

/* =========================================================================
 * Runtime CPU dispatch (weak refs so builds without .S still link)
 * ========================================================================= */

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__EMSCRIPTEN__)
#pragma weak kn_srv_quantize_pos4_avx2
#pragma weak kn_srv_unquantize_pos4_avx2
#pragma weak kn_srv_quantize_i16_sym4_avx2
#pragma weak kn_srv_quantize_dir4_avx2
#pragma weak kn_srv_diff_u32_mask_avx2

static inline int kn_srv_use_avx2(void) {
    static int cached = -1;
    if (__builtin_expect(cached < 0, 0)) {
        cached = (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2) ? 1 : 0;
    }
    return cached;
}
#endif

void kn_asm_srv_quantize_pos4(int16_t out[4], const float pos[4], float scale) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_srv_quantize_pos4_avx2 && kn_srv_use_avx2()) {
        kn_srv_quantize_pos4_avx2(out, pos, scale);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_srv_quantize_pos4_wasm_simd128(out, pos, scale);
    return;
#endif
    kn_srv_quantize_pos4_scalar(out, pos, scale);
}

void kn_asm_srv_unquantize_pos4(float out[4], const int16_t in_q[4], float inv_scale) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_srv_unquantize_pos4_avx2 && kn_srv_use_avx2()) {
        kn_srv_unquantize_pos4_avx2(out, in_q, inv_scale);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_srv_unquantize_pos4_wasm_simd128(out, in_q, inv_scale);
    return;
#endif
    kn_srv_unquantize_pos4_scalar(out, in_q, inv_scale);
}

void kn_asm_srv_quantize_i16_sym4(int16_t out[4], const float vals[4], const float scales[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_srv_quantize_i16_sym4_avx2 && kn_srv_use_avx2()) {
        kn_srv_quantize_i16_sym4_avx2(out, vals, scales);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_srv_quantize_i16_sym4_wasm_simd128(out, vals, scales);
    return;
#endif
    kn_srv_quantize_i16_sym4_scalar(out, vals, scales);
}

void kn_asm_srv_quantize_dir4(int16_t out_q[8], const float yaw[4], const float pitch[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_srv_quantize_dir4_avx2 && kn_srv_use_avx2()) {
        kn_srv_quantize_dir4_avx2(out_q, yaw, pitch);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_srv_quantize_dir4_wasm_simd128(out_q, yaw, pitch);
    return;
#endif
    kn_srv_quantize_dir4_scalar(out_q, yaw, pitch);
}

size_t kn_asm_srv_diff_u32_mask(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_srv_diff_u32_mask_avx2 && kn_srv_use_avx2()) {
        return kn_srv_diff_u32_mask_avx2(cur, prev, count, out_mask);
    }
#elif defined(__wasm_simd128__)
    return kn_srv_diff_u32_mask_wasm_simd128(cur, prev, count, out_mask);
#endif
    return kn_srv_diff_u32_mask_scalar(cur, prev, count, out_mask);
}
