#include "kn_client_asm.h"

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

uint32_t kn_frustum_cull_aabb4_scalar(const float planes[24],
                                      const float minx[4],
                                      const float miny[4],
                                      const float minz[4],
                                      const float maxx[4],
                                      const float maxy[4],
                                      const float maxz[4]) {
    uint32_t visible = 0x0fu;
    for (int i = 0; i < 6; i++) {
        const float a = planes[i * 4 + 0];
        const float b = planes[i * 4 + 1];
        const float c = planes[i * 4 + 2];
        const float d = planes[i * 4 + 3];
        for (int k = 0; k < 4; k++) {
            const float px = (a >= 0.0f) ? maxx[k] : minx[k];
            const float py = (b >= 0.0f) ? maxy[k] : miny[k];
            const float pz = (c >= 0.0f) ? maxz[k] : minz[k];
            const float dist = a * px + b * py + c * pz + d;
            if (dist < 0.0f) {
                visible &= ~(1u << (unsigned)k);
            }
        }
    }
    return visible;
}

void kn_xform_vec4_batch_scalar(float *out_xyzw,
                                const float mat[16],
                                const float *in_xyzw,
                                size_t count) {
    const float m0 = mat[0],  m1 = mat[1],  m2 = mat[2],  m3 = mat[3];
    const float m4 = mat[4],  m5 = mat[5],  m6 = mat[6],  m7 = mat[7];
    const float m8 = mat[8],  m9 = mat[9],  m10 = mat[10], m11 = mat[11];
    const float m12 = mat[12], m13 = mat[13], m14 = mat[14], m15 = mat[15];

    for (size_t i = 0; i < count; i++) {
        const float x = in_xyzw[i * 4 + 0];
        const float y = in_xyzw[i * 4 + 1];
        const float z = in_xyzw[i * 4 + 2];
        const float w = in_xyzw[i * 4 + 3];
        out_xyzw[i * 4 + 0] = m0 * x + m4 * y + m8 * z + m12 * w;
        out_xyzw[i * 4 + 1] = m1 * x + m5 * y + m9 * z + m13 * w;
        out_xyzw[i * 4 + 2] = m2 * x + m6 * y + m10 * z + m14 * w;
        out_xyzw[i * 4 + 3] = m3 * x + m7 * y + m11 * z + m15 * w;
    }
}

#if defined(__wasm_simd128__)

uint32_t kn_frustum_cull_aabb4_wasm_simd(const float planes[24],
                                         const float minx[4],
                                         const float miny[4],
                                         const float minz[4],
                                         const float maxx[4],
                                         const float maxy[4],
                                         const float maxz[4]) {
    const v128_t vminx = wasm_v128_load(minx);
    const v128_t vminy = wasm_v128_load(miny);
    const v128_t vminz = wasm_v128_load(minz);
    const v128_t vmaxx = wasm_v128_load(maxx);
    const v128_t vmaxy = wasm_v128_load(maxy);
    const v128_t vmaxz = wasm_v128_load(maxz);
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    v128_t vculled = wasm_i32x4_splat(0);

    for (int i = 0; i < 6; i++) {
        const v128_t va = wasm_v128_load32_splat(&planes[i * 4 + 0]);
        const v128_t vb = wasm_v128_load32_splat(&planes[i * 4 + 1]);
        const v128_t vc = wasm_v128_load32_splat(&planes[i * 4 + 2]);
        const v128_t vd = wasm_v128_load32_splat(&planes[i * 4 + 3]);

        const v128_t px = wasm_v128_bitselect(vmaxx, vminx, wasm_f32x4_ge(va, vzero));
        const v128_t py = wasm_v128_bitselect(vmaxy, vminy, wasm_f32x4_ge(vb, vzero));
        const v128_t pz = wasm_v128_bitselect(vmaxz, vminz, wasm_f32x4_ge(vc, vzero));

        v128_t dist = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(va, px), wasm_f32x4_mul(vb, py)),
            wasm_f32x4_add(wasm_f32x4_mul(vc, pz), vd));
        vculled = wasm_v128_or(vculled, wasm_f32x4_lt(dist, vzero));
    }

    return (uint32_t)(wasm_i32x4_bitmask(vculled) ^ 0x0f);
}

void kn_xform_vec4_batch_wasm_simd(float *out_xyzw,
                                   const float mat[16],
                                   const float *in_xyzw,
                                   size_t count) {
    const v128_t c0 = wasm_v128_load(mat + 0);
    const v128_t c1 = wasm_v128_load(mat + 4);
    const v128_t c2 = wasm_v128_load(mat + 8);
    const v128_t c3 = wasm_v128_load(mat + 12);

    for (size_t i = 0; i < count; i++) {
        const v128_t v = wasm_v128_load(in_xyzw + i * 4);
        const v128_t vx = wasm_i32x4_shuffle(v, v, 0, 0, 0, 0);
        const v128_t vy = wasm_i32x4_shuffle(v, v, 1, 1, 1, 1);
        const v128_t vz = wasm_i32x4_shuffle(v, v, 2, 2, 2, 2);
        const v128_t vw = wasm_i32x4_shuffle(v, v, 3, 3, 3, 3);

        v128_t r01 = wasm_f32x4_add(wasm_f32x4_mul(c0, vx), wasm_f32x4_mul(c1, vy));
        v128_t r23 = wasm_f32x4_add(wasm_f32x4_mul(c2, vz), wasm_f32x4_mul(c3, vw));
        wasm_v128_store(out_xyzw + i * 4, wasm_f32x4_add(r01, r23));
    }
}

#endif /* __wasm_simd128__ */

#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
/*
 * Weak declarations keep existing CMake targets linking cleanly when
 * client/src/asm/kn_client_x86_64.S is not yet listed in CMakeLists.txt;
 * linking kn_client_x86_64.S overrides these with the strong assembly symbols.
 */
extern uint32_t kn_frustum_cull_aabb4_avx2(const float planes[24],
                                           const float minx[4],
                                           const float miny[4],
                                           const float minz[4],
                                           const float maxx[4],
                                           const float maxy[4],
                                           const float maxz[4]) __attribute__((weak));

extern void kn_xform_vec4_batch_avx2(float *out_xyzw,
                                     const float mat[16],
                                     const float *in_xyzw,
                                     size_t count) __attribute__((weak));

int kn_client_asm_has_avx2_fma(void) {
    static int cached = -1;
    if (cached < 0) {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_cpu_init();
        cached = (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) ? 1 : 0;
#else
        cached = 0;
#endif
    }
    return cached;
}

static int kn_client_asm_use_avx2_cull(void) {
    return kn_frustum_cull_aabb4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_xform(void) {
    return kn_xform_vec4_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

#else

int kn_client_asm_has_avx2_fma(void) {
    return 0;
}

#endif

const char *kn_client_asm_backend_name(void) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_cull() && kn_client_asm_use_avx2_xform()) {
        return "x86_64-avx2-fma";
    }
    return "scalar-c11";
#elif defined(__wasm_simd128__)
    return "wasm-simd128";
#else
    return "scalar-c11";
#endif
}

uint32_t kn_frustum_cull_aabb4(const float planes[24],
                               const float minx[4],
                               const float miny[4],
                               const float minz[4],
                               const float maxx[4],
                               const float maxy[4],
                               const float maxz[4]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_cull()) {
        return kn_frustum_cull_aabb4_avx2(planes, minx, miny, minz, maxx, maxy, maxz);
    }
    return kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
#elif defined(__wasm_simd128__)
    return kn_frustum_cull_aabb4_wasm_simd(planes, minx, miny, minz, maxx, maxy, maxz);
#else
    return kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
#endif
}

void kn_xform_vec4_batch(float *out_xyzw,
                         const float mat[16],
                         const float *in_xyzw,
                         size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_xform()) {
        kn_xform_vec4_batch_avx2(out_xyzw, mat, in_xyzw, count);
        return;
    }
    kn_xform_vec4_batch_scalar(out_xyzw, mat, in_xyzw, count);
#elif defined(__wasm_simd128__)
    kn_xform_vec4_batch_wasm_simd(out_xyzw, mat, in_xyzw, count);
#else
    kn_xform_vec4_batch_scalar(out_xyzw, mat, in_xyzw, count);
#endif
}
