#define _POSIX_C_SOURCE 200809L

#include "kn_asm.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t g_rng_state = 0x9e3779b97f4a7c15ULL;

static uint64_t rng_next(void) {
    uint64_t x = g_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng_state = x;
    return x * 2685821657736338717ULL;
}

static float rng_f32(float lo, float hi) {
    uint32_t u = (uint32_t)(rng_next() >> 40);
    float t = (float)u * (1.0f / 16777216.0f);
    return lo + (hi - lo) * t;
}

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static volatile float g_sink_f32 = 0.0f;
static volatile uint32_t g_sink_u32 = 0;

static int test_mat4(float *out_max_err) {
    float max_err = 0.0f;
    float id[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float a[16], b[16], ref[16], got[16], aliased[16];

    for (int i = 0; i < 16; i++) {
        a[i] = rng_f32(-10.0f, 10.0f);
    }
    kn_asm_mat4_mul(got, a, id);
    for (int i = 0; i < 16; i++) {
        float err = fabsf(got[i] - a[i]);
        if (err > max_err) max_err = err;
        if (err > 1e-5f) return 1;
    }

    for (int iter = 0; iter < 10000; iter++) {
        for (int i = 0; i < 16; i++) {
            a[i] = rng_f32(-10.0f, 10.0f);
            b[i] = rng_f32(-10.0f, 10.0f);
        }
        kn_mat4_mul_scalar(ref, a, b);
        kn_asm_mat4_mul(got, a, b);
        for (int i = 0; i < 16; i++) {
            float err = fabsf(got[i] - ref[i]);
            if (err > max_err) max_err = err;
        }
        /* Verify aliasing out == a and out == b. */
        if (iter < 100) {
            memcpy(aliased, a, sizeof(aliased));
            kn_asm_mat4_mul(aliased, aliased, b);
            for (int i = 0; i < 16; i++) {
                float err = fabsf(aliased[i] - ref[i]);
                if (err > max_err) max_err = err;
            }
            memcpy(aliased, b, sizeof(aliased));
            kn_asm_mat4_mul(aliased, a, aliased);
            for (int i = 0; i < 16; i++) {
                float err = fabsf(aliased[i] - ref[i]);
                if (err > max_err) max_err = err;
            }
            memcpy(aliased, a, sizeof(aliased));
            kn_mat4_mul_scalar(got, a, a);
            kn_asm_mat4_mul(aliased, aliased, aliased);
            for (int i = 0; i < 16; i++) {
                float err = fabsf(aliased[i] - got[i]);
                if (err > max_err) max_err = err;
            }
        }
    }

    *out_max_err = max_err;
    return max_err > 1e-4f ? 2 : 0;
}

static int test_ray_aabb4(float *out_max_err, uint32_t *out_mask_mismatches) {
    float max_err = 0.0f;
    uint32_t mismatches = 0;

    /* Deterministic unit cases: hit, miss, inside, behind, beyond t_max, axis-aligned. */
    {
        float origin[3] = {0.0f, 0.0f, 0.0f};
        float dir[3] = {1.0f, 0.0f, 0.0f};
        float inv_dir[3] = {1.0f / dir[0], 1.0f / dir[1], 1.0f / dir[2]};
        float minx[4] = { 2.0f,  2.0f, -1.0f, -5.0f};
        float maxx[4] = { 4.0f,  4.0f,  1.0f, -2.0f};
        float miny[4] = {-1.0f,  2.0f, -1.0f, -1.0f};
        float maxy[4] = { 1.0f,  4.0f,  1.0f,  1.0f};
        float minz[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
        float maxz[4] = { 1.0f,  1.0f,  1.0f,  1.0f};
        float t_ref[4], t_got[4];
        uint32_t m_ref = kn_ray_aabb4_scalar(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 10.0f, t_ref);
        uint32_t m_got = kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 10.0f, t_got);
        uint32_t m_null = kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 10.0f, NULL);
        if (m_got != 0x5u || m_ref != 0x5u || m_null != 0x5u) {
            mismatches++;
        }
        for (int i = 0; i < 4; i++) {
            float err = fabsf(t_got[i] - t_ref[i]);
            if (err > max_err) max_err = err;
        }
        /* Clamp t_max below box 0 entry (2.0). */
        uint32_t m_short = kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 1.5f, t_got);
        if (m_short != 0x4u) {
            mismatches++;
        }
    }

    for (int iter = 0; iter < 100000; iter++) {
        float origin[3] = {rng_f32(-20.0f, 20.0f), rng_f32(-20.0f, 20.0f), rng_f32(-20.0f, 20.0f)};
        float dir[3] = {rng_f32(-1.0f, 1.0f), rng_f32(-1.0f, 1.0f), rng_f32(-1.0f, 1.0f)};
        float inv_dir[3] = {1.0f / dir[0], 1.0f / dir[1], 1.0f / dir[2]};
        float minx[4], miny[4], minz[4], maxx[4], maxy[4], maxz[4];
        for (int i = 0; i < 4; i++) {
            float cx = rng_f32(-20.0f, 20.0f);
            float cy = rng_f32(-20.0f, 20.0f);
            float cz = rng_f32(-20.0f, 20.0f);
            float hx = rng_f32(0.1f, 5.0f);
            float hy = rng_f32(0.1f, 5.0f);
            float hz = rng_f32(0.1f, 5.0f);
            minx[i] = cx - hx;
            maxx[i] = cx + hx;
            miny[i] = cy - hy;
            maxy[i] = cy + hy;
            minz[i] = cz - hz;
            maxz[i] = cz + hz;
        }
        float t_max = rng_f32(1.0f, 100.0f);
        float t_ref[4], t_got[4];
        uint32_t m_ref = kn_ray_aabb4_scalar(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, t_max, t_ref);
        uint32_t m_got = kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, t_max, t_got);
        if (m_got != m_ref) {
            mismatches++;
        }
        for (int i = 0; i < 4; i++) {
            if ((m_ref & (1u << i)) != 0) {
                float err = fabsf(t_got[i] - t_ref[i]);
                if (err > max_err) max_err = err;
            }
        }
    }

    *out_max_err = max_err;
    *out_mask_mismatches = mismatches;
    return (mismatches != 0 || max_err > 1e-6f) ? 1 : 0;
}

static int test_crc32c(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const uint8_t vec[] = "123456789";
    uint32_t c_ref = kn_crc32c_scalar(0, vec, 9);
    uint32_t c_got = kn_asm_crc32c(0, vec, 9);
    if (c_ref != 0xe3069283u || c_got != 0xe3069283u) {
        fprintf(stderr, "crc32c standard vector mismatch: ref=0x%08x got=0x%08x\n", c_ref, c_got);
        mismatches++;
    }
    if (kn_asm_crc32c(0, NULL, 0) != 0u || kn_crc32c_scalar(0, NULL, 0) != 0u) {
        mismatches++;
    }

    uint8_t *buf = (uint8_t *)malloc(65536 + 32);
    if (!buf) return 1;
    for (size_t i = 0; i < 65536 + 32; i++) {
        buf[i] = (uint8_t)(rng_next() & 0xffu);
    }

    for (size_t len = 0; len <= 128; len++) {
        for (size_t off = 0; off < 16; off++) {
            uint32_t seed = (uint32_t)rng_next();
            uint32_t r = kn_crc32c_scalar(seed, buf + off, len);
            uint32_t g = kn_asm_crc32c(seed, buf + off, len);
            if (r != g) mismatches++;
        }
    }

    /* Chaining and large buffer. */
    uint32_t full = kn_asm_crc32c(0, buf, 65536);
    uint32_t full_ref = kn_crc32c_scalar(0, buf, 65536);
    uint32_t chain = kn_asm_crc32c(0, buf, 12345);
    chain = kn_asm_crc32c(chain, buf + 12345, 5432);
    chain = kn_asm_crc32c(chain, buf + 17777, 65536 - 17777);
    if (full != full_ref || chain != full_ref) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ws_unmask(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const uint32_t masks[] = {0x00000000u, 0xffffffffu, 0x12345678u, 0xdeadbeefu, 0xa55a3cc3u};
    const size_t cap = 65536 + 64;
    uint8_t *orig = (uint8_t *)malloc(cap);
    uint8_t *ref = (uint8_t *)malloc(cap);
    uint8_t *got = (uint8_t *)malloc(cap);
    if (!orig || !ref || !got) {
        free(orig);
        free(ref);
        free(got);
        return 1;
    }
    for (size_t i = 0; i < cap; i++) {
        orig[i] = (uint8_t)(rng_next() & 0xffu);
    }

    for (size_t mi = 0; mi < sizeof(masks) / sizeof(masks[0]); mi++) {
        uint32_t mask = masks[mi];
        for (size_t len = 0; len <= 260; len++) {
            size_t off = (len + mi) & 31u;
            memcpy(ref + off, orig + off, len);
            memcpy(got + off, orig + off, len);
            kn_ws_unmask_scalar(ref + off, len, mask);
            kn_asm_ws_unmask(got + off, len, mask);
            if (memcmp(ref + off, got + off, len) != 0) {
                mismatches++;
            }
            /* Roundtrip unmask restores original bytes. */
            kn_asm_ws_unmask(got + off, len, mask);
            if (memcmp(orig + off, got + off, len) != 0) {
                mismatches++;
            }
        }
    }

    memcpy(ref, orig, 65536);
    memcpy(got, orig, 65536);
    kn_ws_unmask_scalar(ref, 65536, 0x89abcdefu);
    kn_asm_ws_unmask(got, 65536, 0x89abcdefu);
    if (memcmp(ref, got, 65536) != 0) mismatches++;

    free(orig);
    free(ref);
    free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static void bench_all(void) {
    /* 1. mat4_mul */
    {
        float a[16], b[16], out[16];
        for (int i = 0; i < 16; i++) {
            a[i] = rng_f32(-1.0f, 1.0f);
            b[i] = rng_f32(-1.0f, 1.0f);
        }
        const int iters = 2000000;
        for (int i = 0; i < 10000; i++) {
            kn_mat4_mul_scalar(out, a, b);
            a[0] = out[0] * 0.0001f + 1.0f;
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_mat4_mul_scalar(out, a, b);
            a[0] = out[0];
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_f32 += out[15];

        for (int i = 0; i < 16; i++) a[i] = rng_f32(-1.0f, 1.0f);
        for (int i = 0; i < 10000; i++) {
            kn_asm_mat4_mul(out, a, b);
            a[0] = out[0] * 0.0001f + 1.0f;
        }
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_asm_mat4_mul(out, a, b);
            a[0] = out[0];
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_f32 += out[15];
        printf("BENCH mat4_mul:    scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 2. ray_aabb4 */
    {
        float origin[3] = {0.5f, 1.0f, -2.0f};
        float dir[3] = {0.6f, 0.2f, 0.77f};
        float inv_dir[3] = {1.0f / dir[0], 1.0f / dir[1], 1.0f / dir[2]};
        float minx[4] = {1.0f, 3.0f, -1.0f, 10.0f};
        float maxx[4] = {2.0f, 5.0f,  2.0f, 12.0f};
        float miny[4] = {0.0f, 0.5f, -1.0f, -2.0f};
        float maxy[4] = {3.0f, 4.0f,  3.0f,  4.0f};
        float minz[4] = {1.0f, 2.0f,  0.0f,  4.0f};
        float maxz[4] = {4.0f, 6.0f,  5.0f,  8.0f};
        float tmin_out[4];
        uint32_t acc = 0;
        const int iters = 2000000;

        for (int i = 0; i < 10000; i++) {
            acc ^= kn_ray_aabb4_scalar(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 50.0f, tmin_out);
            origin[0] = (float)(acc & 3u) * 0.01f;
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc ^= kn_ray_aabb4_scalar(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 50.0f, tmin_out);
            origin[0] += tmin_out[0] * 1e-6f;
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;

        acc = 0;
        origin[0] = 0.5f;
        for (int i = 0; i < 10000; i++) {
            acc ^= kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 50.0f, tmin_out);
            origin[0] = (float)(acc & 3u) * 0.01f;
        }
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc ^= kn_asm_ray_aabb4(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, 50.0f, tmin_out);
            origin[0] += tmin_out[0] * 1e-6f;
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        printf("BENCH ray_aabb4:   scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 3. crc32c (4 KiB and 64 KiB) */
    const size_t sizes[2] = {4096, 65536};
    const int crc_iters[2] = {20000, 2000};
    uint8_t *buf = (uint8_t *)malloc(65536);
    if (!buf) return;
    for (size_t i = 0; i < 65536; i++) buf[i] = (uint8_t)(rng_next() & 0xffu);

    for (int s = 0; s < 2; s++) {
        size_t sz = sizes[s];
        int iters = crc_iters[s];
        uint32_t acc = 0;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc = kn_crc32c_scalar(acc, buf, sz);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;

        acc = 0;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc = kn_asm_crc32c(acc, buf, sz);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        printf("BENCH crc32c_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
               sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
    }

    /* 4. ws_unmask (4 KiB and 64 KiB) */
    const int ws_iters[2] = {50000, 5000};
    for (int s = 0; s < 2; s++) {
        size_t sz = sizes[s];
        int iters = ws_iters[s];
        uint32_t mask = 0x13579bdfu;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_ws_unmask_scalar(buf, sz, mask + (uint32_t)i);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= buf[0];

        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_asm_ws_unmask(buf, sz, mask + (uint32_t)i);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= buf[0];
        printf("BENCH ws_unmask_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
               sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
    }

    free(buf);
}

int main(void) {
    printf("backend=%s caps=0x%x\n", kn_asm_backend_name(), kn_asm_cpu_caps());

    float mat4_err = 0.0f;
    int rc_mat4 = test_mat4(&mat4_err);
    printf("PARITY mat4_mul:   err=%.8g  status=%s\n", (double)mat4_err, rc_mat4 == 0 ? "PASS" : "FAIL");

    float ray_err = 0.0f;
    uint32_t ray_mm = 0;
    int rc_ray = test_ray_aabb4(&ray_err, &ray_mm);
    printf("PARITY ray_aabb4:  err=%.8g  mask_mismatches=%u  status=%s\n",
           (double)ray_err, ray_mm, rc_ray == 0 ? "PASS" : "FAIL");

    uint32_t crc_mm = 0;
    int rc_crc = test_crc32c(&crc_mm);
    printf("PARITY crc32c:     mismatches=%u  status=%s\n", crc_mm, rc_crc == 0 ? "PASS" : "FAIL");

    uint32_t ws_mm = 0;
    int rc_ws = test_ws_unmask(&ws_mm);
    printf("PARITY ws_unmask:  mismatches=%u  status=%s\n", ws_mm, rc_ws == 0 ? "PASS" : "FAIL");

    if (rc_mat4 || rc_ray || rc_crc || rc_ws) {
        return 1;
    }

    bench_all();
    return 0;
}
