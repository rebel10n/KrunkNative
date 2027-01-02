#include "kn_asm.h"

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

/* =========================================================================
 * Portable C11 scalar fallbacks
 * ========================================================================= */

void kn_pcm_mix_clamp_scalar(float *dst, const float *src, size_t count, float gain) {
    if (!dst || !src || count == 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        float v = dst[i] + src[i] * gain;
        if (v < -1.0f) v = -1.0f;
        if (v > 1.0f) v = 1.0f;
        dst[i] = v;
    }
}

void kn_delta_xor_scalar(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len) {
    if (!dst || !cur || !prev || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        dst[i] = (uint8_t)(cur[i] ^ prev[i]);
    }
}

void kn_pcm_f32_to_s16_scalar(int16_t *dst, const float *src, size_t count) {
    if (!dst || !src || count == 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        float x = src[i];
        float c = (x < 1.0f) ? x : 1.0f;
        c = (c > -1.0f) ? c : -1.0f;
        dst[i] = (int16_t)(c * 32767.0f);
    }
}

/* =========================================================================
 * WASM SIMD128 implementations
 * ========================================================================= */

#if defined(__wasm_simd128__)

void kn_pcm_mix_clamp_wasm_simd128(float *dst, const float *src, size_t count, float gain) {
    if (!dst || !src || count == 0) {
        return;
    }
    const v128_t vgain = wasm_f32x4_splat(gain);
    const v128_t vneg1 = wasm_f32x4_splat(-1.0f);
    const v128_t vpos1 = wasm_f32x4_splat(1.0f);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        v128_t v = wasm_f32x4_add(wasm_v128_load(dst + i),
                                  wasm_f32x4_mul(wasm_v128_load(src + i), vgain));
        /* pmax(v, -1) returns v if v is NaN; pmin(v, 1) returns v if v is NaN. */
        v = wasm_f32x4_pmax(v, vneg1);
        v = wasm_f32x4_pmin(v, vpos1);
        wasm_v128_store(dst + i, v);
    }
    for (; i < count; i++) {
        float v = dst[i] + src[i] * gain;
        if (v < -1.0f) v = -1.0f;
        if (v > 1.0f) v = 1.0f;
        dst[i] = v;
    }
}

void kn_delta_xor_wasm_simd128(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len) {
    if (!dst || !cur || !prev || len == 0) {
        return;
    }
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        v128_t a = wasm_v128_load(cur + i);
        v128_t b = wasm_v128_load(prev + i);
        wasm_v128_store(dst + i, wasm_v128_xor(a, b));
    }
    for (; i < len; i++) {
        dst[i] = (uint8_t)(cur[i] ^ prev[i]);
    }
}

void kn_pcm_f32_to_s16_wasm_simd128(int16_t *dst, const float *src, size_t count) {
    if (!dst || !src || count == 0) {
        return;
    }
    const v128_t vneg1 = wasm_f32x4_splat(-1.0f);
    const v128_t vpos1 = wasm_f32x4_splat(1.0f);
    const v128_t vscale = wasm_f32x4_splat(32767.0f);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        v128_t lo = wasm_v128_load(src + i);
        v128_t hi = wasm_v128_load(src + i + 4);
        /* pmin(1.0f, x) returns 1.0f on NaN, matching fminf(1.0f, x). */
        lo = wasm_f32x4_pmax(vneg1, wasm_f32x4_pmin(vpos1, lo));
        hi = wasm_f32x4_pmax(vneg1, wasm_f32x4_pmin(vpos1, hi));
        v128_t ilo = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_mul(lo, vscale));
        v128_t ihi = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_mul(hi, vscale));
        wasm_v128_store(dst + i, wasm_i16x8_narrow_i32x4(ilo, ihi));
    }
    for (; i < count; i++) {
        float x = src[i];
        float c = (x < 1.0f) ? x : 1.0f;
        c = (c > -1.0f) ? c : -1.0f;
        dst[i] = (int16_t)(c * 32767.0f);
    }
}

#endif /* __wasm_simd128__ */

/* =========================================================================
 * Runtime dispatch (weak refs so builds without kn_net_dsp_x86_64.S still link)
 * ========================================================================= */

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__EMSCRIPTEN__)
extern void kn_pcm_mix_clamp_avx2(float *dst, const float *src, size_t count, float gain);
extern void kn_delta_xor_avx2(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len);
extern void kn_pcm_f32_to_s16_avx2(int16_t *dst, const float *src, size_t count);
#pragma weak kn_pcm_mix_clamp_avx2
#pragma weak kn_delta_xor_avx2
#pragma weak kn_pcm_f32_to_s16_avx2
#endif

void kn_asm_pcm_mix_clamp(float *dst, const float *src, size_t count, float gain) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_pcm_mix_clamp_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_pcm_mix_clamp_avx2(dst, src, count, gain);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_pcm_mix_clamp_wasm_simd128(dst, src, count, gain);
    return;
#endif
    kn_pcm_mix_clamp_scalar(dst, src, count, gain);
}

void kn_asm_delta_xor(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_delta_xor_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_delta_xor_avx2(dst, cur, prev, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_delta_xor_wasm_simd128(dst, cur, prev, len);
    return;
#endif
    kn_delta_xor_scalar(dst, cur, prev, len);
}

void kn_asm_pcm_f32_to_s16(int16_t *dst, const float *src, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_pcm_f32_to_s16_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_pcm_f32_to_s16_avx2(dst, src, count);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_pcm_f32_to_s16_wasm_simd128(dst, src, count);
    return;
#endif
    kn_pcm_f32_to_s16_scalar(dst, src, count);
}
