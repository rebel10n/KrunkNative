#define _POSIX_C_SOURCE 200809L

#include "kn_asm.h"
#include "map_spatial.h"

extern uint32_t map_spatial_ray_obb4(const MapShootableBox *const boxes[4], int count,
                                     vec3 origin, vec3 dir, float t_max, float out_tmin[4]);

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

    /* Offset-rotated ws_unmask across offsets 0..3, unaligned buffers, lengths 0..4099. */
    for (size_t mi = 0; mi < sizeof(masks) / sizeof(masks[0]); mi++) {
        uint8_t mbytes[4];
        memcpy(mbytes, &masks[mi], 4);
        for (size_t rot = 0; rot < 4; rot++) {
            uint8_t rbytes[4] = {
                mbytes[rot],
                mbytes[(rot + 1u) & 3u],
                mbytes[(rot + 2u) & 3u],
                mbytes[(rot + 3u) & 3u],
            };
            uint32_t rmask = 0;
            memcpy(&rmask, rbytes, 4);
            size_t align = ((mi + rot) & 15u) + 1;
            const size_t lens[] = {0, 1, 2, 3, 4, 7, 8, 15, 31, 32, 33, 127, 128, 129, 513, 4095, 4096, 4099};
            for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
                size_t len = lens[li];
                memcpy(ref + align, orig + align, len);
                memcpy(got + align, orig + align, len);
                for (size_t i = 0; i < len; i++) {
                    ref[align + i] ^= mbytes[(i + rot) & 3u];
                }
                kn_asm_ws_unmask(got + align, len, rmask);
                if (memcmp(ref + align, got + align, len) != 0) {
                    mismatches++;
                }
                kn_asm_ws_unmask(got + align, len, rmask);
                if (memcmp(orig + align, got + align, len) != 0) {
                    mismatches++;
                }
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

static int test_ws_mask_copy(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const uint32_t masks[] = {0x00000000u, 0xffffffffu, 0x12345678u, 0xdeadbeefu, 0xa55a3cc3u};
    const size_t cap = 65536 + 64;
    uint8_t *src = (uint8_t *)malloc(cap);
    uint8_t *ref = (uint8_t *)malloc(cap);
    uint8_t *got = (uint8_t *)malloc(cap);
    if (!src || !ref || !got) {
        free(src);
        free(ref);
        free(got);
        return 1;
    }
    for (size_t i = 0; i < cap; i++) {
        src[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL / zero guards. */
    kn_asm_ws_mask_copy(NULL, src, 16, 0x12345678u);
    kn_asm_ws_mask_copy(got, NULL, 16, 0x12345678u);
    got[0] = 0x7eu;
    kn_asm_ws_mask_copy(got, src, 0, 0x12345678u);
    if (got[0] != 0x7eu) mismatches++;

    /* Sweep lengths 0..64 + 127..131 + 255..260 across unaligned src/dst offsets with sentinels. */
    size_t lens[80];
    size_t nl = 0;
    for (size_t l = 0; l <= 64; l++) lens[nl++] = l;
    for (size_t l = 127; l <= 131; l++) lens[nl++] = l;
    for (size_t l = 255; l <= 260; l++) lens[nl++] = l;

    for (size_t mi = 0; mi < sizeof(masks) / sizeof(masks[0]); mi++) {
        uint32_t mask = masks[mi];
        for (size_t li = 0; li < nl; li++) {
            size_t len = lens[li];
            size_t soff = (len + mi) & 31u;
            size_t doff = (len * 3 + mi + 1) & 31u;
            memset(ref + doff, 0xCC, len + 2);
            memset(got + doff, 0xCC, len + 2);
            kn_ws_mask_copy_scalar(ref + doff + 1, src + soff, len, mask);
            kn_asm_ws_mask_copy(got + doff + 1, src + soff, len, mask);
            if (got[doff] != 0xCC || got[doff + len + 1] != 0xCC ||
                memcmp(ref + doff + 1, got + doff + 1, len) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ws_mask_copy mask=0x%08x len=%zu soff=%zu doff=%zu\n",
                            mask, len, soff, doff);
                    printed++;
                }
                mismatches++;
            }
            /* Roundtrip back into ref+doff+1 restores src+soff. */
            kn_asm_ws_mask_copy(ref + doff + 1, got + doff + 1, len, mask);
            if (memcmp(ref + doff + 1, src + soff, len) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ws_mask_copy roundtrip mask=0x%08x len=%zu\n", mask, len);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* In-place dst == src. */
    memcpy(ref, src, 517);
    memcpy(got, src, 517);
    kn_ws_mask_copy_scalar(ref + 1, ref + 1, 515, 0x0f1e2d3cu);
    kn_asm_ws_mask_copy(got + 1, got + 1, 515, 0x0f1e2d3cu);
    if (memcmp(ref, got, 517) != 0) mismatches++;

    /* 64 KiB parity. */
    kn_ws_mask_copy_scalar(ref, src, 65536, 0x89abcdefu);
    kn_asm_ws_mask_copy(got, src, 65536, 0x89abcdefu);
    if (memcmp(ref, got, 65536) != 0) mismatches++;

    free(src);
    free(ref);
    free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_aabb_overlap4(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;

    /* Deterministic cases: overlap, touching boundary, separated X/Y/Z, contained, NaN. */
    {
        float qmin[3] = {0.0f, 0.0f, 0.0f};
        float qmax[3] = {2.0f, 2.0f, 2.0f};
        float minx[4] = {1.0f, 2.0f, 2.001f, -3.0f};
        float maxx[4] = {3.0f, 4.0f, 5.0f,   -1.0f};
        float miny[4] = {1.0f, 0.0f, 0.0f,    0.0f};
        float maxy[4] = {3.0f, 2.0f, 2.0f,    2.0f};
        float minz[4] = {1.0f, 2.0f, 0.0f,    0.0f};
        float maxz[4] = {3.0f, 4.0f, 2.0f,    2.0f};
        uint32_t m_ref = kn_aabb_overlap4_scalar(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        uint32_t m_got = kn_asm_aabb_overlap4(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        if (m_ref != 0x3u || m_got != 0x3u) mismatches++;

        minx[0] = NAN;
        m_ref = kn_aabb_overlap4_scalar(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        m_got = kn_asm_aabb_overlap4(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        if (m_ref != 0x2u || m_got != 0x2u) mismatches++;
    }

    for (int iter = 0; iter < 100000; iter++) {
        float qcx = rng_f32(-20.0f, 20.0f), qcy = rng_f32(-20.0f, 20.0f), qcz = rng_f32(-20.0f, 20.0f);
        float qhx = rng_f32(0.0f, 5.0f), qhy = rng_f32(0.0f, 5.0f), qhz = rng_f32(0.0f, 5.0f);
        float qmin[3] = {qcx - qhx, qcy - qhy, qcz - qhz};
        float qmax[3] = {qcx + qhx, qcy + qhy, qcz + qhz};
        float minx[4], miny[4], minz[4], maxx[4], maxy[4], maxz[4];
        for (int i = 0; i < 4; i++) {
            float cx = rng_f32(-20.0f, 20.0f), cy = rng_f32(-20.0f, 20.0f), cz = rng_f32(-20.0f, 20.0f);
            float hx = rng_f32(0.0f, 5.0f), hy = rng_f32(0.0f, 5.0f), hz = rng_f32(0.0f, 5.0f);
            minx[i] = cx - hx; maxx[i] = cx + hx;
            miny[i] = cy - hy; maxy[i] = cy + hy;
            minz[i] = cz - hz; maxz[i] = cz + hz;
        }
        uint32_t m_ref = kn_aabb_overlap4_scalar(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        uint32_t m_got = kn_asm_aabb_overlap4(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        if (m_got != m_ref) mismatches++;
    }

    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_vec3_dist_sq4(float *out_max_err, uint32_t *out_mask_mismatches) {
    float max_err = 0.0f;
    uint32_t mismatches = 0;

    {
        float p[3] = {0.0f, 0.0f, 0.0f};
        float px[4] = {0.0f, 3.0f, 5.0f, 1.0f};
        float py[4] = {0.0f, 4.0f, 0.0f, 1.0f};
        float pz[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        float d_ref[4], d_got[4];
        uint32_t m_ref = kn_vec3_dist_sq4_scalar(p, px, py, pz, 25.0f, d_ref);
        uint32_t m_got = kn_asm_vec3_dist_sq4(p, px, py, pz, 25.0f, d_got);
        uint32_t m_null = kn_asm_vec3_dist_sq4(p, px, py, pz, 25.0f, NULL);
        if (m_ref != 0xFu || m_got != 0xFu || m_null != 0xFu) mismatches++;
        for (int i = 0; i < 4; i++) {
            float err = fabsf(d_got[i] - d_ref[i]);
            if (err > max_err) max_err = err;
        }
        uint32_t m_tight = kn_asm_vec3_dist_sq4(p, px, py, pz, 3.0f, d_got);
        if (m_tight != 0x9u) mismatches++;
    }

    for (int iter = 0; iter < 100000; iter++) {
        float p[3] = {rng_f32(-50.0f, 50.0f), rng_f32(-50.0f, 50.0f), rng_f32(-50.0f, 50.0f)};
        float px[4], py[4], pz[4];
        for (int i = 0; i < 4; i++) {
            px[i] = rng_f32(-50.0f, 50.0f);
            py[i] = rng_f32(-50.0f, 50.0f);
            pz[i] = rng_f32(-50.0f, 50.0f);
        }
        float r2 = rng_f32(1.0f, 10000.0f);
        float d_ref[4], d_got[4];
        uint32_t m_ref = kn_vec3_dist_sq4_scalar(p, px, py, pz, r2, d_ref);
        uint32_t m_got = kn_asm_vec3_dist_sq4(p, px, py, pz, r2, d_got);
        for (int i = 0; i < 4; i++) {
            float err = fabsf(d_got[i] - d_ref[i]);
            if (err > max_err) max_err = err;
            /* Allow <= 1e-3 relative slack for FMA rounding right on the boundary. */
            if (fabsf(d_ref[i] - r2) > 1e-3f && (((m_got ^ m_ref) >> i) & 1u)) {
                mismatches++;
            }
        }
    }

    *out_max_err = max_err;
    *out_mask_mismatches = mismatches;
    return (mismatches != 0 || max_err > 5e-3f) ? 1 : 0;
}

static int test_vel_integrate_batch(float *out_max_err) {
    float max_err = 0.0f;
    const size_t sizes[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 11, 12, 15, 16, 17, 31, 32, 33, 127, 256, 1029};
    const size_t max_n = 1029 + 16;
    float *buf_ref = (float *)malloc(max_n * 6 * sizeof(float));
    float *buf_got = (float *)malloc(max_n * 6 * sizeof(float));
    if (!buf_ref || !buf_got) {
        free(buf_ref);
        free(buf_got);
        return 1;
    }

    /* NULL pointer safety. */
    kn_asm_vel_integrate_batch(NULL, buf_got, buf_got, buf_got, buf_got, buf_got, 16, 0.016f, -9.81f, 0.99f);

    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t n = sizes[si];
        size_t off = si & 7u; /* exercise unaligned offsets */
        float *px_r = buf_ref + 0 * max_n + off;
        float *py_r = buf_ref + 1 * max_n + off;
        float *pz_r = buf_ref + 2 * max_n + off;
        float *vx_r = buf_ref + 3 * max_n + off;
        float *vy_r = buf_ref + 4 * max_n + off;
        float *vz_r = buf_ref + 5 * max_n + off;
        float *px_g = buf_got + 0 * max_n + off;
        float *py_g = buf_got + 1 * max_n + off;
        float *pz_g = buf_got + 2 * max_n + off;
        float *vx_g = buf_got + 3 * max_n + off;
        float *vy_g = buf_got + 4 * max_n + off;
        float *vz_g = buf_got + 5 * max_n + off;

        for (size_t i = 0; i < n; i++) {
            px_r[i] = px_g[i] = rng_f32(-100.0f, 100.0f);
            py_r[i] = py_g[i] = rng_f32(-100.0f, 100.0f);
            pz_r[i] = pz_g[i] = rng_f32(-100.0f, 100.0f);
            vx_r[i] = vx_g[i] = rng_f32(-20.0f, 20.0f);
            vy_r[i] = vy_g[i] = rng_f32(-20.0f, 20.0f);
            vz_r[i] = vz_g[i] = rng_f32(-20.0f, 20.0f);
        }

        const float dt = 1.0f / 60.0f;
        const float gravity = -9.81f;
        const float damping = 0.985f;
        kn_vel_integrate_batch_scalar(px_r, py_r, pz_r, vx_r, vy_r, vz_r, n, dt, gravity, damping);
        kn_asm_vel_integrate_batch(px_g, py_g, pz_g, vx_g, vy_g, vz_g, n, dt, gravity, damping);

        for (size_t i = 0; i < n; i++) {
            float e0 = fabsf(px_g[i] - px_r[i]);
            float e1 = fabsf(py_g[i] - py_r[i]);
            float e2 = fabsf(pz_g[i] - pz_r[i]);
            float e3 = fabsf(vx_g[i] - vx_r[i]);
            float e4 = fabsf(vy_g[i] - vy_r[i]);
            float e5 = fabsf(vz_g[i] - vz_r[i]);
            if (e0 > max_err) max_err = e0;
            if (e1 > max_err) max_err = e1;
            if (e2 > max_err) max_err = e2;
            if (e3 > max_err) max_err = e3;
            if (e4 > max_err) max_err = e4;
            if (e5 > max_err) max_err = e5;
        }
    }

    free(buf_ref);
    free(buf_got);
    *out_max_err = max_err;
    return max_err > 1e-4f ? 1 : 0;
}

static int test_quat_mul4(float *out_max_err) {
    float max_err = 0.0f;

    /* Deterministic identity and Hamilton basis products: i*j=k, j*k=i, k*i=j, i*i=-1. */
    {
        float ax[4] = {1.0f, 0.0f, 0.0f, 1.0f};
        float ay[4] = {0.0f, 1.0f, 0.0f, 0.0f};
        float az[4] = {0.0f, 0.0f, 1.0f, 0.0f};
        float aw[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float bx[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        float by[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        float bz[4] = {0.0f, 1.0f, 0.0f, 0.0f};
        float bw[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float ex[4] = {0.0f, 1.0f, 0.0f, 0.0f};
        float ey[4] = {0.0f, 0.0f, 1.0f, 0.0f};
        float ez[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        float ew[4] = {0.0f, 0.0f, 0.0f, -1.0f};
        float ox[4], oy[4], oz[4], ow[4];
        kn_asm_quat_mul4(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
        for (int i = 0; i < 4; i++) {
            float e0 = fabsf(ox[i] - ex[i]);
            float e1 = fabsf(oy[i] - ey[i]);
            float e2 = fabsf(oz[i] - ez[i]);
            float e3 = fabsf(ow[i] - ew[i]);
            if (e0 > max_err) max_err = e0;
            if (e1 > max_err) max_err = e1;
            if (e2 > max_err) max_err = e2;
            if (e3 > max_err) max_err = e3;
        }
        /* Identity check. */
        float ix[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float iy[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float iz[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float iw[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        kn_asm_quat_mul4(ox, oy, oz, ow, ax, ay, az, aw, ix, iy, iz, iw);
        for (int i = 0; i < 4; i++) {
            float e0 = fabsf(ox[i] - ax[i]);
            float e1 = fabsf(oy[i] - ay[i]);
            float e2 = fabsf(oz[i] - az[i]);
            float e3 = fabsf(ow[i] - aw[i]);
            if (e0 > max_err) max_err = e0;
            if (e1 > max_err) max_err = e1;
            if (e2 > max_err) max_err = e2;
            if (e3 > max_err) max_err = e3;
        }
    }

    for (int iter = 0; iter < 50000; iter++) {
        float ax[4], ay[4], az[4], aw[4], bx[4], by[4], bz[4], bw[4];
        float rx[4], ry[4], rz[4], rw[4], gx[4], gy[4], gz[4], gw[4];
        for (int i = 0; i < 4; i++) {
            ax[i] = rng_f32(-4.0f, 4.0f);
            ay[i] = rng_f32(-4.0f, 4.0f);
            az[i] = rng_f32(-4.0f, 4.0f);
            aw[i] = rng_f32(-4.0f, 4.0f);
            bx[i] = rng_f32(-4.0f, 4.0f);
            by[i] = rng_f32(-4.0f, 4.0f);
            bz[i] = rng_f32(-4.0f, 4.0f);
            bw[i] = rng_f32(-4.0f, 4.0f);
        }
        kn_quat_mul4_scalar(rx, ry, rz, rw, ax, ay, az, aw, bx, by, bz, bw);
        kn_asm_quat_mul4(gx, gy, gz, gw, ax, ay, az, aw, bx, by, bz, bw);
        for (int i = 0; i < 4; i++) {
            float e0 = fabsf(gx[i] - rx[i]);
            float e1 = fabsf(gy[i] - ry[i]);
            float e2 = fabsf(gz[i] - rz[i]);
            float e3 = fabsf(gw[i] - rw[i]);
            if (e0 > max_err) max_err = e0;
            if (e1 > max_err) max_err = e1;
            if (e2 > max_err) max_err = e2;
            if (e3 > max_err) max_err = e3;
        }
        /* Aliasing checks: out == a, out == b, out == a == b. */
        if (iter < 200) {
            memcpy(gx, ax, sizeof(gx)); memcpy(gy, ay, sizeof(gy));
            memcpy(gz, az, sizeof(gz)); memcpy(gw, aw, sizeof(gw));
            kn_asm_quat_mul4(gx, gy, gz, gw, gx, gy, gz, gw, bx, by, bz, bw);
            for (int i = 0; i < 4; i++) {
                float e0 = fabsf(gx[i] - rx[i]);
                float e1 = fabsf(gy[i] - ry[i]);
                float e2 = fabsf(gz[i] - rz[i]);
                float e3 = fabsf(gw[i] - rw[i]);
                if (e0 > max_err) max_err = e0;
                if (e1 > max_err) max_err = e1;
                if (e2 > max_err) max_err = e2;
                if (e3 > max_err) max_err = e3;
            }
            memcpy(gx, bx, sizeof(gx)); memcpy(gy, by, sizeof(gy));
            memcpy(gz, bz, sizeof(gz)); memcpy(gw, bw, sizeof(gw));
            kn_asm_quat_mul4(gx, gy, gz, gw, ax, ay, az, aw, gx, gy, gz, gw);
            for (int i = 0; i < 4; i++) {
                float e0 = fabsf(gx[i] - rx[i]);
                float e1 = fabsf(gy[i] - ry[i]);
                float e2 = fabsf(gz[i] - rz[i]);
                float e3 = fabsf(gw[i] - rw[i]);
                if (e0 > max_err) max_err = e0;
                if (e1 > max_err) max_err = e1;
                if (e2 > max_err) max_err = e2;
                if (e3 > max_err) max_err = e3;
            }
            kn_quat_mul4_scalar(rx, ry, rz, rw, ax, ay, az, aw, ax, ay, az, aw);
            memcpy(gx, ax, sizeof(gx)); memcpy(gy, ay, sizeof(gy));
            memcpy(gz, az, sizeof(gz)); memcpy(gw, aw, sizeof(gw));
            kn_asm_quat_mul4(gx, gy, gz, gw, gx, gy, gz, gw, gx, gy, gz, gw);
            for (int i = 0; i < 4; i++) {
                float e0 = fabsf(gx[i] - rx[i]);
                float e1 = fabsf(gy[i] - ry[i]);
                float e2 = fabsf(gz[i] - rz[i]);
                float e3 = fabsf(gw[i] - rw[i]);
                if (e0 > max_err) max_err = e0;
                if (e1 > max_err) max_err = e1;
                if (e2 > max_err) max_err = e2;
                if (e3 > max_err) max_err = e3;
            }
        }
    }

    *out_max_err = max_err;
    return max_err > 1e-4f ? 1 : 0;
}

static int test_pcm_mix_clamp(float *out_max_err, uint32_t *out_nan_mismatches) {
    float max_err = 0.0f;
    uint32_t nan_mm = 0;
    const size_t sizes[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 12, 15, 16, 17, 31, 32, 33, 255, 1029};
    const float gains[] = {0.0f, 0.25f, 0.5f, 1.0f, -0.75f, 2.5f};
    const size_t max_n = 1029 + 16;

    float *dst_r = (float *)malloc(max_n * sizeof(float));
    float *dst_g = (float *)malloc(max_n * sizeof(float));
    float *src = (float *)malloc(max_n * sizeof(float));
    if (!dst_r || !dst_g || !src) {
        free(dst_r); free(dst_g); free(src);
        return 1;
    }

    /* NULL safety. */
    kn_asm_pcm_mix_clamp(NULL, src, 16, 0.5f);
    kn_asm_pcm_mix_clamp(dst_g, NULL, 16, 0.5f);

    /* Special values: NaN, signed zero, clamp edges, in-place dst==src. */
    {
        float sp_r[12] = {NAN, -1.0f, 1.0f, -2.0f, 2.0f, -0.0f, 0.0f, 0.9f, -0.9f, 0.5f, -0.5f, NAN};
        float sp_g[12];
        float sp_s[12] = {0.1f, -0.5f, 0.5f, 0.1f, -0.1f, -0.0f, 0.0f, 0.5f, -0.5f, NAN, -1.0f, 0.0f};
        memcpy(sp_g, sp_r, sizeof(sp_r));
        kn_pcm_mix_clamp_scalar(sp_r, sp_s, 12, 1.0f);
        kn_asm_pcm_mix_clamp(sp_g, sp_s, 12, 1.0f);
        for (int i = 0; i < 12; i++) {
            if (isnan(sp_r[i]) != isnan(sp_g[i])) {
                nan_mm++;
            } else if (!isnan(sp_r[i])) {
                float e = fabsf(sp_g[i] - sp_r[i]);
                if (e > max_err) max_err = e;
            }
        }
        /* In-place dst == src. */
        float ip_r[19], ip_g[19];
        for (int i = 0; i < 19; i++) ip_r[i] = ip_g[i] = rng_f32(-1.5f, 1.5f);
        kn_pcm_mix_clamp_scalar(ip_r, ip_r, 19, 0.6f);
        kn_asm_pcm_mix_clamp(ip_g, ip_g, 19, 0.6f);
        for (int i = 0; i < 19; i++) {
            float e = fabsf(ip_g[i] - ip_r[i]);
            if (e > max_err) max_err = e;
        }
    }

    for (size_t gi = 0; gi < sizeof(gains) / sizeof(gains[0]); gi++) {
        float gain = gains[gi];
        for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
            size_t n = sizes[si];
            size_t off = (si + gi) & 7u;
            for (size_t i = 0; i < n; i++) {
                dst_r[off + i] = dst_g[off + i] = rng_f32(-1.5f, 1.5f);
                src[off + i] = rng_f32(-1.5f, 1.5f);
            }
            kn_pcm_mix_clamp_scalar(dst_r + off, src + off, n, gain);
            kn_asm_pcm_mix_clamp(dst_g + off, src + off, n, gain);
            for (size_t i = 0; i < n; i++) {
                if (isnan(dst_r[off + i]) != isnan(dst_g[off + i])) {
                    nan_mm++;
                } else {
                    float e = fabsf(dst_g[off + i] - dst_r[off + i]);
                    if (e > max_err) max_err = e;
                }
            }
        }
    }

    free(dst_r); free(dst_g); free(src);
    *out_max_err = max_err;
    *out_nan_mismatches = nan_mm;
    return (nan_mm != 0 || max_err > 1e-6f) ? 1 : 0;
}

static int test_delta_xor(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t cap = 65536 + 64;
    uint8_t *cur = (uint8_t *)malloc(cap);
    uint8_t *prev = (uint8_t *)malloc(cap);
    uint8_t *ref = (uint8_t *)malloc(cap);
    uint8_t *got = (uint8_t *)malloc(cap);
    if (!cur || !prev || !ref || !got) {
        free(cur); free(prev); free(ref); free(got);
        return 1;
    }
    for (size_t i = 0; i < cap; i++) {
        cur[i] = (uint8_t)(rng_next() & 0xffu);
        prev[i] = (uint8_t)(rng_next() & 0xffu);
    }

    kn_asm_delta_xor(NULL, cur, prev, 16);
    kn_asm_delta_xor(got, NULL, prev, 16);
    kn_asm_delta_xor(got, cur, NULL, 16);

    for (size_t len = 0; len <= 300; len++) {
        size_t off = len & 31u;
        kn_delta_xor_scalar(ref + off, cur + off, prev + off, len);
        kn_asm_delta_xor(got + off, cur + off, prev + off, len);
        if (memcmp(ref + off, got + off, len) != 0) {
            mismatches++;
        }
        /* Roundtrip: delta ^ prev == cur. */
        kn_asm_delta_xor(got + off, got + off, prev + off, len);
        if (memcmp(cur + off, got + off, len) != 0) {
            mismatches++;
        }
    }

    /* In-place dst == prev. */
    memcpy(ref, prev, 513);
    memcpy(got, prev, 513);
    kn_delta_xor_scalar(ref, cur, ref, 513);
    kn_asm_delta_xor(got, cur, got, 513);
    if (memcmp(ref, got, 513) != 0) mismatches++;

    /* 64 KiB. */
    kn_delta_xor_scalar(ref, cur, prev, 65536);
    kn_asm_delta_xor(got, cur, prev, 65536);
    if (memcmp(ref, got, 65536) != 0) mismatches++;

    free(cur); free(prev); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_pcm_f32_to_s16(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t sizes[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 12, 15, 16, 17, 31, 32, 33, 255, 512, 1029};
    const size_t max_n = 1029 + 16;

    float *src = (float *)malloc(max_n * sizeof(float));
    int16_t *ref = (int16_t *)malloc(max_n * sizeof(int16_t));
    int16_t *got = (int16_t *)malloc(max_n * sizeof(int16_t));
    if (!src || !ref || !got) {
        free(src); free(ref); free(got);
        return 1;
    }

    kn_asm_pcm_f32_to_s16(NULL, src, 16);
    kn_asm_pcm_f32_to_s16(got, NULL, 16);

    /* Exact edge cases vs client/src/audio.c formula. */
    {
        const float edges[] = {
            -2.0f, -1.0001f, -1.0f, -0.99999f, -0.5f, -1.5f / 32767.0f,
            -1.0f / 32767.0f, -0.5f / 32767.0f, -0.0f, 0.0f,
            0.5f / 32767.0f, 1.0f / 32767.0f, 1.5f / 32767.0f, 0.5f,
            32766.9f / 32767.0f, 0.99999f, 1.0f, 1.0001f, 2.0f,
            NAN, INFINITY, -INFINITY, 1e-30f, -1e-30f, 0.123456f, -0.765432f
        };
        const size_t ne = sizeof(edges) / sizeof(edges[0]);
        int16_t er[32], eg[32];
        for (size_t i = 0; i < ne; i++) {
            er[i] = (int16_t)(fmaxf(-1.0f, fminf(1.0f, edges[i])) * 32767.0f);
        }
        kn_asm_pcm_f32_to_s16(eg, edges, ne);
        for (size_t i = 0; i < ne; i++) {
            if (er[i] != eg[i]) {
                fprintf(stderr, "pcm_f32_to_s16 edge[%zu]=%.8g ref=%d got=%d\n",
                        i, (double)edges[i], (int)er[i], (int)eg[i]);
                mismatches++;
            }
        }
        /* Check scalar helper matches audio.c formula too. */
        kn_pcm_f32_to_s16_scalar(eg, edges, ne);
        for (size_t i = 0; i < ne; i++) {
            if (er[i] != eg[i]) mismatches++;
        }
    }

    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t n = sizes[si];
        size_t off = si & 7u;
        for (size_t i = 0; i < n; i++) {
            src[off + i] = rng_f32(-1.5f, 1.5f);
        }
        for (size_t i = 0; i < n; i++) {
            ref[off + i] = (int16_t)(fmaxf(-1.0f, fminf(1.0f, src[off + i])) * 32767.0f);
        }
        kn_asm_pcm_f32_to_s16(got + off, src + off, n);
        for (size_t i = 0; i < n; i++) {
            if (ref[off + i] != got[off + i]) mismatches++;
        }
    }

    free(src); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_vec3_dot_norm4(float *out_dot_err, float *out_norm_err, uint32_t *out_mask_mismatches) {
    float dot_err = 0.0f;
    float norm_err = 0.0f;
    uint32_t mismatches = 0;

    /* Deterministic cases: zero, negative zero, unit, 3-4-0, NaN, +Inf, -Inf, overflow. */
    {
        float ax[4] = {0.0f, -0.0f, 3.0f, 1.0f};
        float ay[4] = {0.0f,  0.0f, 4.0f, 0.0f};
        float az[4] = {0.0f,  0.0f, 0.0f, 0.0f};
        float bx[4] = {2.0f,  1.0f, 2.0f, 5.0f};
        float by[4] = {3.0f,  1.0f, -1.0f, 6.0f};
        float bz[4] = {4.0f,  1.0f, 9.0f, 7.0f};
        float dr[4], dg[4], rx[4], ry[4], rz[4], gx[4], gy[4], gz[4];
        uint32_t mr = kn_vec3_dot_norm4_scalar(ax, ay, az, bx, by, bz, dr, rx, ry, rz);
        uint32_t mg = kn_asm_vec3_dot_norm4(ax, ay, az, bx, by, bz, dg, gx, gy, gz);
        if (mr != 0xCu || mg != 0xCu) mismatches++;
        for (int i = 0; i < 4; i++) {
            if (fabsf(dg[i] - dr[i]) > dot_err) dot_err = fabsf(dg[i] - dr[i]);
            if (fabsf(gx[i] - rx[i]) > norm_err) norm_err = fabsf(gx[i] - rx[i]);
            if (fabsf(gy[i] - ry[i]) > norm_err) norm_err = fabsf(gy[i] - ry[i]);
            if (fabsf(gz[i] - rz[i]) > norm_err) norm_err = fabsf(gz[i] - rz[i]);
            if (i < 2 && (gx[i] != 0.0f || gy[i] != 0.0f || gz[i] != 0.0f ||
                          signbit(gx[i]) || signbit(gy[i]) || signbit(gz[i]))) {
                mismatches++;
            }
        }
        /* NULL out_dot and NULL bx/by/bz. */
        uint32_t mn = kn_asm_vec3_dot_norm4(ax, ay, az, NULL, NULL, NULL, NULL, gx, gy, gz);
        if (mn != 0xCu) mismatches++;
        /* NULL nx/ny/nz with valid out_dot. */
        uint32_t md = kn_asm_vec3_dot_norm4(ax, ay, az, bx, by, bz, dg, NULL, NULL, NULL);
        if (md != 0xCu) mismatches++;

        float ex[4] = {NAN, INFINITY, -INFINITY, 1e20f};
        float ey[4] = {1.0f, 0.0f, 0.0f, 1e20f};
        float ez[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        mr = kn_vec3_dot_norm4_scalar(ex, ey, ez, bx, by, bz, dr, rx, ry, rz);
        mg = kn_asm_vec3_dot_norm4(ex, ey, ez, bx, by, bz, dg, gx, gy, gz);
        if (mr != 0u || mg != 0u) mismatches++;
        for (int i = 0; i < 4; i++) {
            if (gx[i] != 0.0f || gy[i] != 0.0f || gz[i] != 0.0f ||
                isnan(gx[i]) || isnan(gy[i]) || isnan(gz[i])) {
                mismatches++;
            }
        }

        /* Subnormal squared length (len = 1e-20, len2 = 1e-40 > 0). */
        float sx[4] = {1e-20f, 0.0f, 3e-19f, 1e-22f};
        float sy[4] = {0.0f, 1e-20f, 4e-19f, 0.0f};
        float sz[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        mr = kn_vec3_dot_norm4_scalar(sx, sy, sz, bx, by, bz, NULL, rx, ry, rz);
        mg = kn_asm_vec3_dot_norm4(sx, sy, sz, bx, by, bz, NULL, gx, gy, gz);
        if (mr != mg) mismatches++;
        for (int i = 0; i < 4; i++) {
            if (fabsf(gx[i] - rx[i]) > norm_err) norm_err = fabsf(gx[i] - rx[i]);
            if (fabsf(gy[i] - ry[i]) > norm_err) norm_err = fabsf(gy[i] - ry[i]);
            if (fabsf(gz[i] - rz[i]) > norm_err) norm_err = fabsf(gz[i] - rz[i]);
        }
    }

    for (int iter = 0; iter < 100000; iter++) {
        float ax[4], ay[4], az[4], bx[4], by[4], bz[4];
        float dr[4], dg[4], rx[4], ry[4], rz[4], gx[4], gy[4], gz[4];
        for (int i = 0; i < 4; i++) {
            ax[i] = rng_f32(-10.0f, 10.0f);
            ay[i] = rng_f32(-10.0f, 10.0f);
            az[i] = rng_f32(-10.0f, 10.0f);
            bx[i] = rng_f32(-10.0f, 10.0f);
            by[i] = rng_f32(-10.0f, 10.0f);
            bz[i] = rng_f32(-10.0f, 10.0f);
        }
        if ((iter & 1023) == 0) {
            ax[iter & 3] = 0.0f;
            ay[iter & 3] = 0.0f;
            az[iter & 3] = 0.0f;
        }
        uint32_t mr = kn_vec3_dot_norm4_scalar(ax, ay, az, bx, by, bz, dr, rx, ry, rz);
        uint32_t mg = kn_asm_vec3_dot_norm4(ax, ay, az, bx, by, bz, dg, gx, gy, gz);
        if (mr != mg) mismatches++;
        for (int i = 0; i < 4; i++) {
            float ed = fabsf(dg[i] - dr[i]);
            float ex = fabsf(gx[i] - rx[i]);
            float ey = fabsf(gy[i] - ry[i]);
            float ez = fabsf(gz[i] - rz[i]);
            if (ed > dot_err) dot_err = ed;
            if (ex > norm_err) norm_err = ex;
            if (ey > norm_err) norm_err = ey;
            if (ez > norm_err) norm_err = ez;
        }
        /* Aliasing check: nx/ny/nz == ax/ay/az. */
        if (iter < 200) {
            memcpy(gx, ax, sizeof(gx));
            memcpy(gy, ay, sizeof(gy));
            memcpy(gz, az, sizeof(gz));
            uint32_t ma = kn_asm_vec3_dot_norm4(gx, gy, gz, bx, by, bz, dg, gx, gy, gz);
            if (ma != mr) mismatches++;
            for (int i = 0; i < 4; i++) {
                float ex = fabsf(gx[i] - rx[i]);
                float ey = fabsf(gy[i] - ry[i]);
                float ez = fabsf(gz[i] - rz[i]);
                if (ex > norm_err) norm_err = ex;
                if (ey > norm_err) norm_err = ey;
                if (ez > norm_err) norm_err = ez;
            }
        }
    }

    *out_dot_err = dot_err;
    *out_norm_err = norm_err;
    *out_mask_mismatches = mismatches;
    return (mismatches != 0 || dot_err > 1e-4f || norm_err > 1e-5f) ? 1 : 0;
}

static int test_mat4_invert(float *out_max_err, uint32_t *out_mismatches) {
    float max_err = 0.0f;
    uint32_t mismatches = 0;

    /* 1. Identity */
    {
        float id[16] = {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1
        };
        float ref[16], got[16];
        int rc_ref = kn_mat4_invert_scalar(ref, id);
        int rc_got = kn_asm_mat4_invert(got, id);
        if (rc_ref != 1 || rc_got != 1) mismatches++;
        for (int i = 0; i < 16; i++) {
            float err = fabsf(got[i] - id[i]);
            if (err > max_err) max_err = err;
        }
    }

    /* 2. Singular cases (zero, duplicate rows, near-singular, NaN): must return 0 and keep out untouched. */
    {
        const float singular_cases[4][16] = {
            {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0},
            {1,2,3,4, 1,2,3,4, 5,6,7,8, 9,10,11,12},
            {1e-4f,0,0,0, 0,1e-4f,0,0, 0,0,1e-4f,0, 0,0,0,1e-4f},
            {1,0,0,0, 0,NAN,0,0, 0,0,1,0, 0,0,0,1}
        };
        for (int c = 0; c < 4; c++) {
            float ref[16], got[16];
            for (int i = 0; i < 16; i++) {
                ref[i] = 7.25f + (float)i;
                got[i] = 7.25f + (float)i;
            }
            int rc_ref = kn_mat4_invert_scalar(ref, singular_cases[c]);
            int rc_got = kn_asm_mat4_invert(got, singular_cases[c]);
            if (rc_ref != 0 || rc_got != 0) mismatches++;
            for (int i = 0; i < 16; i++) {
                if (got[i] != 7.25f + (float)i) mismatches++;
            }
        }
    }

    /* 3. Anti-diagonal permutation (A == 0 and D == 0, det == 1), rigid rotation+translation, and perspective. */
    {
        float cases[3][16] = {
            {
                0, 0, 0, 1,
                0, 0, 1, 0,
                0, 1, 0, 0,
                1, 0, 0, 0
            },
            {
                0.8660254f, -0.5f, 0.0f, 12.5f,
                0.5f,  0.8660254f, 0.0f, -4.25f,
                0.0f,  0.0f,       1.0f, 33.0f,
                0.0f,  0.0f,       0.0f,  1.0f
            },
            {
                0.5625f, 0.0f,  0.0f,        0.0f,
                0.0f,    1.0f,  0.0f,        0.0f,
                0.0f,    0.0f, -1.0002f,    -0.20002f,
                0.0f,    0.0f, -1.0f,        0.0f
            }
        };
        for (int c = 0; c < 3; c++) {
            float ref[16], got[16], prod[16], aliased[16];
            int rc_ref = kn_mat4_invert_scalar(ref, cases[c]);
            int rc_got = kn_asm_mat4_invert(got, cases[c]);
            if (rc_ref != 1 || rc_got != 1) {
                mismatches++;
                continue;
            }
            for (int i = 0; i < 16; i++) {
                float denom = fmaxf(1.0f, fabsf(ref[i]));
                float err = fabsf(got[i] - ref[i]) / denom;
                if (err > max_err) max_err = err;
            }
            kn_mat4_mul_scalar(prod, cases[c], got);
            for (int r = 0; r < 4; r++) {
                for (int k = 0; k < 4; k++) {
                    float target = (r == k) ? 1.0f : 0.0f;
                    float err = fabsf(prod[r * 4 + k] - target);
                    if (err > 1e-4f) mismatches++;
                }
            }
            /* Aliasing out == m */
            memcpy(aliased, cases[c], sizeof(aliased));
            int rc_al = kn_asm_mat4_invert(aliased, aliased);
            if (rc_al != 1) mismatches++;
            for (int i = 0; i < 16; i++) {
                float denom = fmaxf(1.0f, fabsf(ref[i]));
                float err = fabsf(aliased[i] - ref[i]) / denom;
                if (err > max_err) max_err = err;
            }
        }
    }

    /* 4. Unaligned buffers (+1 float offset) with sentinel guards (N+2 floats). */
    {
        float raw_m[18], raw_ref[18], raw_got[18];
        raw_m[0] = raw_m[17] = 12345.5f;
        raw_ref[0] = raw_ref[17] = -9876.25f;
        raw_got[0] = raw_got[17] = -9876.25f;
        float *m = raw_m + 1;
        float *ref = raw_ref + 1;
        float *got = raw_got + 1;
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                m[r * 4 + c] = rng_f32(-0.5f, 0.5f) + ((r == c) ? 2.5f : 0.0f);
            }
        }
        int rc_ref = kn_mat4_invert_scalar(ref, m);
        int rc_got = kn_asm_mat4_invert(got, m);
        if (rc_ref != 1 || rc_got != 1) mismatches++;
        if (raw_got[0] != -9876.25f || raw_got[17] != -9876.25f) mismatches++;
        for (int i = 0; i < 16; i++) {
            float denom = fmaxf(1.0f, fabsf(ref[i]));
            float err = fabsf(got[i] - ref[i]) / denom;
            if (err > max_err) max_err = err;
        }
    }

    /* 5. 10,000 random diagonally dominant invertible matrices + aliasing check. */
    for (int iter = 0; iter < 10000; iter++) {
        float m[16], ref[16], got[16], aliased[16];
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                m[r * 4 + c] = rng_f32(-1.0f, 1.0f) + ((r == c) ? 3.0f : 0.0f);
            }
        }
        int rc_ref = kn_mat4_invert_scalar(ref, m);
        int rc_got = kn_asm_mat4_invert(got, m);
        if (rc_ref != rc_got || rc_got != 1) {
            mismatches++;
            continue;
        }
        for (int i = 0; i < 16; i++) {
            float denom = fmaxf(1.0f, fabsf(ref[i]));
            float err = fabsf(got[i] - ref[i]) / denom;
            if (err > max_err) max_err = err;
        }
        if (iter < 200) {
            memcpy(aliased, m, sizeof(aliased));
            int rc_al = kn_asm_mat4_invert(aliased, aliased);
            if (rc_al != 1) mismatches++;
            for (int i = 0; i < 16; i++) {
                float denom = fmaxf(1.0f, fabsf(ref[i]));
                float err = fabsf(aliased[i] - ref[i]) / denom;
                if (err > max_err) max_err = err;
            }
        }
    }

    *out_max_err = max_err;
    *out_mismatches = mismatches;
    return (mismatches != 0 || max_err > 1e-4f) ? 1 : 0;
}

static int test_vec3_lerp_batch(float *out_max_err, uint32_t *out_mismatches) {
    float max_err = 0.0f;
    uint32_t mismatches = 0;

    /* 1. Edge cases: count == 0 and NULL pointers. */
    float dummy[3] = {1.0f, 2.0f, 3.0f};
    kn_asm_vec3_lerp_batch(dummy, dummy, dummy, 0.5f, 0);
    kn_asm_vec3_lerp_batch(NULL, dummy, dummy, 0.5f, 4);
    kn_asm_vec3_lerp_batch(dummy, NULL, dummy, 0.5f, 4);
    kn_asm_vec3_lerp_batch(dummy, dummy, NULL, 0.5f, 4);

    /* 2. Sweep counts 1..35 (covers scalar, XMM, YMM, 16-unroll, all tails) + t values + unaligned sentinels. */
    const float ts[5] = {0.0f, 1.0f, 0.5f, -0.25f, 1.75f};
    for (size_t count = 1; count <= 35; count++) {
        const size_t n = count * 3;
        float raw_a[35 * 3 + 2], raw_b[35 * 3 + 2], raw_ref[35 * 3 + 2], raw_got[35 * 3 + 2];
        raw_a[0] = raw_a[n + 1] = 111.5f;
        raw_b[0] = raw_b[n + 1] = 222.5f;
        raw_ref[0] = raw_ref[n + 1] = -333.5f;
        raw_got[0] = raw_got[n + 1] = -333.5f;
        float *a = raw_a + 1;
        float *b = raw_b + 1;
        float *ref = raw_ref + 1;
        float *got = raw_got + 1;
        for (size_t i = 0; i < n; i++) {
            a[i] = rng_f32(-100.0f, 100.0f);
            b[i] = rng_f32(-100.0f, 100.0f);
        }
        for (int ti = 0; ti < 5; ti++) {
            float t = ts[ti];
            kn_vec3_lerp_batch_scalar(ref, a, b, t, count);
            kn_asm_vec3_lerp_batch(got, a, b, t, count);
            if (raw_got[0] != -333.5f || raw_got[n + 1] != -333.5f) mismatches++;
            for (size_t i = 0; i < n; i++) {
                float err = fabsf(got[i] - ref[i]);
                if (err > max_err) max_err = err;
            }
        }
        /* Aliasing: out == a and out == b */
        float al_a[35 * 3], al_b[35 * 3];
        memcpy(al_a, a, n * sizeof(float));
        memcpy(al_b, b, n * sizeof(float));
        kn_vec3_lerp_batch_scalar(ref, a, b, 0.37f, count);
        kn_asm_vec3_lerp_batch(al_a, al_a, b, 0.37f, count);
        kn_asm_vec3_lerp_batch(al_b, a, al_b, 0.37f, count);
        for (size_t i = 0; i < n; i++) {
            float ea = fabsf(al_a[i] - ref[i]);
            float eb = fabsf(al_b[i] - ref[i]);
            if (ea > max_err) max_err = ea;
            if (eb > max_err) max_err = eb;
        }
    }

    /* 3. Large batch parity (4099 vec3s = 12297 floats). */
    {
        const size_t count = 4099;
        const size_t n = count * 3;
        float *a = (float *)malloc(n * sizeof(float));
        float *b = (float *)malloc(n * sizeof(float));
        float *ref = (float *)malloc(n * sizeof(float));
        float *got = (float *)malloc(n * sizeof(float));
        if (a && b && ref && got) {
            for (size_t i = 0; i < n; i++) {
                a[i] = rng_f32(-50.0f, 50.0f);
                b[i] = rng_f32(-50.0f, 50.0f);
            }
            kn_vec3_lerp_batch_scalar(ref, a, b, 0.6180339f, count);
            kn_asm_vec3_lerp_batch(got, a, b, 0.6180339f, count);
            for (size_t i = 0; i < n; i++) {
                float err = fabsf(got[i] - ref[i]);
                if (err > max_err) max_err = err;
            }
        } else {
            mismatches++;
        }
        free(a); free(b); free(ref); free(got);
    }

    *out_max_err = max_err;
    *out_mismatches = mismatches;
    return (mismatches != 0 || max_err > 1e-4f) ? 1 : 0;
}

static int test_ray_obb4(float *out_max_err, uint32_t *out_mask_mismatches) {
    float max_err = 0.0f;
    float map_err = 0.0f;
    uint32_t mismatches = 0;

    /* 1. Deterministic axis-aligned, rotated, behind-origin, inside, parallel, tangent grazing. */
    {
        KnObb4Soa boxes;
        float angles[4] = {0.0f, 0.78539816f, -0.52359878f, 2.3561945f};
        float cx[4] = { 5.0f,  5.0f, -5.0f,  0.0f};
        float cz[4] = { 0.0f,  0.0f,  0.0f,  0.0f};
        float hx[4] = { 1.0f,  2.0f,  1.0f,  1.0f};
        float hz[4] = { 1.0f,  0.5f,  1.0f,  1.0f};
        float miny[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
        float maxy[4] = { 1.0f,  1.0f,  1.0f,  1.0f};
        for (int i = 0; i < 4; i++) {
            boxes.center_x[i] = cx[i];
            boxes.center_z[i] = cz[i];
            boxes.cos_y[i] = cosf(angles[i]);
            boxes.sin_y[i] = sinf(angles[i]);
            boxes.half_x[i] = hx[i];
            boxes.half_z[i] = hz[i];
            boxes.min_y[i] = miny[i];
            boxes.max_y[i] = maxy[i];
        }

        float origin[3] = {0.0f, 0.0f, 0.0f};
        float dir[3] = {1.0f, 0.0f, 0.0f};
        float t_raw[6] = {-777.0f, 0, 0, 0, 0, -777.0f};
        float t_ref[4];
        uint32_t m_ref = kn_ray_obb4_scalar(origin, dir, &boxes, 100.0f, t_ref);
        uint32_t m_got = kn_asm_ray_obb4(origin, dir, &boxes, 100.0f, t_raw + 1);
        uint32_t m_null = kn_asm_ray_obb4(origin, dir, &boxes, 100.0f, NULL);
        if (m_got != m_ref || m_null != m_ref || t_raw[0] != -777.0f || t_raw[5] != -777.0f) {
            mismatches++;
        }
        /* Boxes 0, 1, 3 should hit (box 2 is behind at x=-5). */
        if (m_got != 0xBu) mismatches++;
        for (int i = 0; i < 4; i++) {
            float e = fabsf(t_raw[1 + i] - t_ref[i]);
            if (e > max_err) max_err = e;
        }
        /* Negative t_max rejects everything. */
        if (kn_asm_ray_obb4(origin, dir, &boxes, -1.0f, NULL) != 0u) mismatches++;

        /* Parallel axis-aligned rays: inside, outside, and exact tangent grazing on +/-planes. */
        float graze_orig[3][3] = {
            {0.0f, 1.0f, 0.0f},   /* y == max_y, rdy == 0 */
            {0.0f, -1.0f, 0.0f},  /* y == min_y, rdy == 0 */
            {0.0f, 1.001f, 0.0f}  /* y > max_y, rdy == 0 */
        };
        uint32_t exp_m[3] = {0xBu, 0xBu, 0x0u};
        for (int g = 0; g < 3; g++) {
            uint32_t mr = kn_ray_obb4_scalar(graze_orig[g], dir, &boxes, 100.0f, t_ref);
            uint32_t mg = kn_asm_ray_obb4(graze_orig[g], dir, &boxes, 100.0f, t_raw + 1);
            if (mr != exp_m[g] || mg != exp_m[g]) mismatches++;
        }
        /* X/Z parallel tangent grazing on unrotated box 0. */
        float z_dir[3] = {0.0f, 0.0f, 1.0f};
        float x_graze[4][3] = {
            {4.0f, 0.0f, -5.0f},   /* ox == -half_x */
            {6.0f, 0.0f, -5.0f},   /* ox == +half_x */
            {3.99f, 0.0f, -5.0f},  /* ox < -half_x */
            {6.01f, 0.0f, -5.0f}   /* ox > +half_x */
        };
        uint32_t x_exp[4] = {1u, 1u, 0u, 0u};
        for (int g = 0; g < 4; g++) {
            uint32_t mr = kn_ray_obb4_scalar(x_graze[g], z_dir, &boxes, 100.0f, t_ref);
            uint32_t mg = kn_asm_ray_obb4(x_graze[g], z_dir, &boxes, 100.0f, t_raw + 1);
            if ((mr & 1u) != x_exp[g] || (mg & 1u) != x_exp[g] || mr != mg) mismatches++;
        }
        /* Y-only ray grazing local X/Z planes. */
        float y_dir[3] = {0.0f, 1.0f, 0.0f};
        float y_orig[3] = {5.0f, -5.0f, 0.0f};
        uint32_t myr = kn_ray_obb4_scalar(y_orig, y_dir, &boxes, 100.0f, t_ref);
        uint32_t myg = kn_asm_ray_obb4(y_orig, y_dir, &boxes, 100.0f, t_raw + 1);
        if (myr != 0x3u || myg != 0x3u) mismatches++;
    }

    /* 2. Parity against unaligned KnObb4Soa, scalar, and map_spatial_ray_box(). */
    uint8_t *raw_soa = (uint8_t *)malloc(sizeof(KnObb4Soa) + 16);
    if (!raw_soa) {
        *out_mask_mismatches = 1;
        return 1;
    }
    for (int iter = 0; iter < 50000; iter++) {
        KnObb4Soa *boxes = (KnObb4Soa *)(raw_soa + (iter & 7));
        MapShootableBox mb[4];
        memset(mb, 0, sizeof(mb));
        for (int i = 0; i < 4; i++) {
            float ang = (i == 0 && (iter & 3) == 0) ? 0.0f : rng_f32(-3.1415926f, 3.1415926f);
            float c = cosf(ang), s = sinf(ang);
            float cx = rng_f32(-20.0f, 20.0f);
            float cz = rng_f32(-20.0f, 20.0f);
            float hx = rng_f32(0.2f, 5.0f);
            float hz = rng_f32(0.2f, 5.0f);
            float y0 = rng_f32(-10.0f, 10.0f);
            float y1 = y0 + rng_f32(0.5f, 8.0f);
            boxes->center_x[i] = cx;
            boxes->center_z[i] = cz;
            boxes->cos_y[i] = c;
            boxes->sin_y[i] = s;
            boxes->half_x[i] = hx;
            boxes->half_z[i] = hz;
            boxes->min_y[i] = y0;
            boxes->max_y[i] = y1;
            mb[i].center_x = cx;
            mb[i].center_z = cz;
            mb[i].cos_y = c;
            mb[i].sin_y = s;
            mb[i].half_x = hx;
            mb[i].half_z = hz;
            mb[i].min_x = cx - hx;
            mb[i].max_x = cx + hx;
            mb[i].min_z = cz - hz;
            mb[i].max_z = cz + hz;
            mb[i].min_y = y0;
            mb[i].max_y = y1;
            mb[i].rotated = (fabsf(ang) > 1e-4f) ? 1u : 0u;
        }
        float origin[3] = {rng_f32(-25.0f, 25.0f), rng_f32(-15.0f, 15.0f), rng_f32(-25.0f, 25.0f)};
        float dir[3] = {rng_f32(-1.0f, 1.0f), rng_f32(-1.0f, 1.0f), rng_f32(-1.0f, 1.0f)};
        float t_max = rng_f32(1.0f, 100.0f);
        float t_ref[4], t_got[4];
        uint32_t m_ref = kn_ray_obb4_scalar(origin, dir, boxes, t_max, t_ref);
        uint32_t m_got = kn_asm_ray_obb4(origin, dir, boxes, t_max, t_got);
        if (m_got != m_ref) {
            mismatches++;
        }
        vec3 vo = {origin[0], origin[1], origin[2]};
        vec3 vd = {dir[0], dir[1], dir[2]};
        for (int i = 0; i < 4; i++) {
            if ((m_ref & (1u << i)) != 0) {
                float e = fabsf(t_got[i] - t_ref[i]);
                if (e > max_err) max_err = e;
                /* Cross-check strict interior hits against map_spatial_ray_box(). */
                if (t_ref[i] > 1e-3f && t_ref[i] < t_max - 1e-3f) {
                    float t_map = map_spatial_ray_box(vo, vd, &mb[i]);
                    if (t_map > 0.0f) {
                        float em = fabsf(t_got[i] - t_map);
                        if (em > map_err) map_err = em;
                    }
                }
            }
        }
    }
    free(raw_soa);
    if (map_err > max_err) max_err = map_err;

    *out_max_err = max_err;
    *out_mask_mismatches = mismatches;
    return (mismatches != 0 || max_err > 1e-4f) ? 1 : 0;
}

static int test_aabb_sweep_batch(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t sizes[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 11, 12, 15, 16, 17, 31, 32, 33, 127, 256, 1029};
    const size_t max_n = 1029 + 16;

    float *buf = (float *)malloc(max_n * 6 * sizeof(float));
    uint8_t *h_ref = (uint8_t *)malloc(max_n + 4);
    uint8_t *h_got = (uint8_t *)malloc(max_n + 4);
    if (!buf || !h_ref || !h_got) {
        free(buf); free(h_ref); free(h_got);
        return 1;
    }

    float *minx = buf + 0 * max_n, *miny = buf + 1 * max_n, *minz = buf + 2 * max_n;
    float *maxx = buf + 3 * max_n, *maxy = buf + 4 * max_n, *maxz = buf + 5 * max_n;

    /* 1. NULL / zero / non-finite guards. */
    {
        float qmin[3] = {0, 0, 0}, qmax[3] = {1, 1, 1}, d[3] = {1, 0, 0};
        memset(h_got, 0xAA, 16);
        if (kn_asm_aabb_sweep_batch(qmin, qmax, d, minx, miny, minz, maxx, maxy, maxz, 0, h_got) != 0) mismatches++;
        if (h_got[0] != 0xAA) mismatches++;
        if (kn_asm_aabb_sweep_batch(NULL, qmax, d, minx, miny, minz, maxx, maxy, maxz, 8, h_got) != 0) mismatches++;
        for (int i = 0; i < 8; i++) if (h_got[i] != 0) mismatches++;

        float d_nan[3] = {NAN, 0.0f, 0.0f};
        float d_inf[3] = {0.0f, INFINITY, 0.0f};
        memset(h_got, 0xAA, 16);
        if (kn_asm_aabb_sweep_batch(qmin, qmax, d_nan, minx, miny, minz, maxx, maxy, maxz, 9, h_got) != 0) mismatches++;
        for (int i = 0; i < 9; i++) if (h_got[i] != 0) mismatches++;
        memset(h_got, 0xAA, 16);
        if (kn_asm_aabb_sweep_batch(qmin, qmax, d_inf, minx, miny, minz, maxx, maxy, maxz, 9, h_got) != 0) mismatches++;
        for (int i = 0; i < 9; i++) if (h_got[i] != 0) mismatches++;
    }

    /* 2. Deterministic cases: start overlap, mid-sweep hit, end touch, behind, side miss. */
    {
        float qmin[3] = {0.0f, 0.0f, 0.0f};
        float qmax[3] = {1.0f, 1.0f, 1.0f};
        float delta[3] = {10.0f, 0.0f, 0.0f};
        /* 0: overlap at t=0, 1: mid-sweep x=[4,5], 2: end touch x=[11,12], 3: beyond x=[11.1,12],
         * 4: behind x=[-2,-1], 5: side miss y=[1.1,2], 6: side touch y=[1,2], 7: z miss */
        float bx0[8] = {0.5f, 4.0f, 11.0f, 11.1f, -2.0f, 4.0f, 4.0f, 4.0f};
        float bx1[8] = {1.5f, 5.0f, 12.0f, 12.0f, -1.0f, 5.0f, 5.0f, 5.0f};
        float by0[8] = {0.0f, 0.0f,  0.0f,  0.0f,  0.0f, 1.1f, 1.0f, 0.0f};
        float by1[8] = {1.0f, 1.0f,  1.0f,  1.0f,  1.0f, 2.0f, 2.0f, 1.0f};
        float bz0[8] = {0.0f, 0.0f,  0.0f,  0.0f,  0.0f, 0.0f, 0.0f, 1.1f};
        float bz1[8] = {1.0f, 1.0f,  1.0f,  1.0f,  1.0f, 1.0f, 1.0f, 2.0f};
        uint8_t exp[8] = {1, 1, 1, 0, 0, 0, 1, 0};
        size_t nr = kn_aabb_sweep_batch_scalar(qmin, qmax, delta, bx0, by0, bz0, bx1, by1, bz1, 8, h_ref);
        size_t ng = kn_asm_aabb_sweep_batch(qmin, qmax, delta, bx0, by0, bz0, bx1, by1, bz1, 8, h_got);
        size_t nn = kn_asm_aabb_sweep_batch(qmin, qmax, delta, bx0, by0, bz0, bx1, by1, bz1, 8, NULL);
        if (nr != 4 || ng != 4 || nn != 4 || memcmp(h_ref, exp, 8) != 0 || memcmp(h_got, exp, 8) != 0) {
            mismatches++;
        }
    }

    /* 3. All 8 moving-axis combinations x all sizes with unaligned offsets + N+2 sentinels. */
    for (int mask = 0; mask < 8; mask++) {
        float qmin[3] = {-1.0f, -1.0f, -1.0f};
        float qmax[3] = { 1.0f,  1.0f,  1.0f};
        float delta[3] = {
            (mask & 1) ? ((mask & 4) ? -12.0f : 12.0f) : 0.0f,
            (mask & 2) ? ((mask & 1) ?  -8.0f :  8.0f) : 0.0f,
            (mask & 4) ? ((mask & 2) ?  10.0f : -10.0f) : 0.0f
        };
        for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
            size_t n = sizes[si];
            size_t off = (si + (size_t)mask) & 7u;
            for (size_t i = 0; i < n; i++) {
                float cx = rng_f32(-18.0f, 18.0f), cy = rng_f32(-18.0f, 18.0f), cz = rng_f32(-18.0f, 18.0f);
                float hx = rng_f32(0.0f, 3.0f), hy = rng_f32(0.0f, 3.0f), hz = rng_f32(0.0f, 3.0f);
                minx[off + i] = cx - hx; maxx[off + i] = cx + hx;
                miny[off + i] = cy - hy; maxy[off + i] = cy + hy;
                minz[off + i] = cz - hz; maxz[off + i] = cz + hz;
            }
            h_ref[0] = h_ref[n + 1] = 0xCC;
            h_got[0] = h_got[n + 1] = 0xCC;
            size_t cr = kn_aabb_sweep_batch_scalar(
                qmin, qmax, delta,
                minx + off, miny + off, minz + off,
                maxx + off, maxy + off, maxz + off,
                n, h_ref + 1);
            size_t cg = kn_asm_aabb_sweep_batch(
                qmin, qmax, delta,
                minx + off, miny + off, minz + off,
                maxx + off, maxy + off, maxz + off,
                n, h_got + 1);
            size_t cn = kn_asm_aabb_sweep_batch(
                qmin, qmax, delta,
                minx + off, miny + off, minz + off,
                maxx + off, maxy + off, maxz + off,
                n, NULL);
            if (h_got[0] != 0xCC || h_got[n + 1] != 0xCC || cr != cg || cr != cn ||
                (n > 0 && memcmp(h_ref + 1, h_got + 1, n) != 0)) {
                mismatches++;
            }
        }
    }

    free(buf); free(h_ref); free(h_got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_quat_slerp4(float *out_max_err, uint32_t *out_mismatches) {
    float max_err = 0.0f;
    float max_norm_err = 0.0f;
    uint32_t mismatches = 0;

    /* 1. Deterministic edge cases: identical, antipodal, orthogonal, zero, NaN, Inf, non-unit. */
    {
        float ax[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float ay[4] = {0.0f, 0.70710678f, 0.0f, 0.0f};
        float az[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float aw[4] = {1.0f, 0.70710678f, 0.0f, NAN};

        float bx[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float by[4] = {0.0f, -0.70710678f, 1.0f, 0.0f};
        float bz[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float bw[4] = {1.0f, -0.70710678f, 0.0f, INFINITY};

        const float ts[] = {-0.5f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, NAN};
        for (size_t ti = 0; ti < sizeof(ts) / sizeof(ts[0]); ti++) {
            float rx[4], ry[4], rz[4], rw[4];
            float gx[6], gy[6], gz[6], gw[6];
            gx[0] = gx[5] = gy[0] = gy[5] = gz[0] = gz[5] = gw[0] = gw[5] = -999.0f;
            kn_quat_slerp4_scalar(rx, ry, rz, rw, ax, ay, az, aw, bx, by, bz, bw, ts[ti]);
            kn_asm_quat_slerp4(gx + 1, gy + 1, gz + 1, gw + 1, ax, ay, az, aw, bx, by, bz, bw, ts[ti]);
            if (gx[0] != -999.0f || gx[5] != -999.0f || gy[0] != -999.0f || gy[5] != -999.0f ||
                gz[0] != -999.0f || gz[5] != -999.0f || gw[0] != -999.0f || gw[5] != -999.0f) {
                mismatches++;
            }
            for (int i = 0; i < 4; i++) {
                float e0 = fabsf(gx[1 + i] - rx[i]);
                float e1 = fabsf(gy[1 + i] - ry[i]);
                float e2 = fabsf(gz[1 + i] - rz[i]);
                float e3 = fabsf(gw[1 + i] - rw[i]);
                if (e0 > max_err) max_err = e0;
                if (e1 > max_err) max_err = e1;
                if (e2 > max_err) max_err = e2;
                if (e3 > max_err) max_err = e3;
                float nrm = sqrtf(gx[1+i]*gx[1+i] + gy[1+i]*gy[1+i] + gz[1+i]*gz[1+i] + gw[1+i]*gw[1+i]);
                float ne = fabsf(nrm - 1.0f);
                if (ne > max_norm_err) max_norm_err = ne;
            }
            /* Antipodal lane 1 must stay unit equal (up to sign) to a[1] for all finite t. */
            if (isfinite(ts[ti])) {
                float d = fabsf(gx[2]*ax[1] + gy[2]*ay[1] + gz[2]*az[1] + gw[2]*aw[1]);
                if (fabsf(d - 1.0f) > 1e-5f) mismatches++;
            }
        }
    }

    /* 2. Nearly-identical (dot around 0.9995 threshold), negative dot, random + aliasing. */
    for (int iter = 0; iter < 50000; iter++) {
        float ax[4], ay[4], az[4], aw[4], bx[4], by[4], bz[4], bw[4];
        float rx[4], ry[4], rz[4], rw[4], gx[4], gy[4], gz[4], gw[4];
        for (int i = 0; i < 4; i++) {
            ax[i] = rng_f32(-3.0f, 3.0f); ay[i] = rng_f32(-3.0f, 3.0f);
            az[i] = rng_f32(-3.0f, 3.0f); aw[i] = rng_f32(-3.0f, 3.0f);
            if ((iter & 7) == 0) {
                /* Force near-identical / near-antipodal for linear fallback coverage. */
                float sgn = (i & 1) ? -1.0f : 1.0f;
                float eps = (i & 2) ? 0.005f : 0.04f;
                bx[i] = sgn * (ax[i] + rng_f32(-eps, eps));
                by[i] = sgn * (ay[i] + rng_f32(-eps, eps));
                bz[i] = sgn * (az[i] + rng_f32(-eps, eps));
                bw[i] = sgn * (aw[i] + rng_f32(-eps, eps));
            } else {
                bx[i] = rng_f32(-3.0f, 3.0f); by[i] = rng_f32(-3.0f, 3.0f);
                bz[i] = rng_f32(-3.0f, 3.0f); bw[i] = rng_f32(-3.0f, 3.0f);
            }
        }
        float t = (iter & 15) == 0 ? rng_f32(-1.5f, 2.5f) : rng_f32(0.0f, 1.0f);
        kn_quat_slerp4_scalar(rx, ry, rz, rw, ax, ay, az, aw, bx, by, bz, bw, t);
        kn_asm_quat_slerp4(gx, gy, gz, gw, ax, ay, az, aw, bx, by, bz, bw, t);
        for (int i = 0; i < 4; i++) {
            float e0 = fabsf(gx[i] - rx[i]);
            float e1 = fabsf(gy[i] - ry[i]);
            float e2 = fabsf(gz[i] - rz[i]);
            float e3 = fabsf(gw[i] - rw[i]);
            if (e0 > max_err) max_err = e0;
            if (e1 > max_err) max_err = e1;
            if (e2 > max_err) max_err = e2;
            if (e3 > max_err) max_err = e3;
            float nrm = sqrtf(gx[i]*gx[i] + gy[i]*gy[i] + gz[i]*gz[i] + gw[i]*gw[i]);
            float ne = fabsf(nrm - 1.0f);
            if (ne > max_norm_err) max_norm_err = ne;
        }
        if (iter < 200) {
            memcpy(gx, ax, sizeof(gx)); memcpy(gy, ay, sizeof(gy));
            memcpy(gz, az, sizeof(gz)); memcpy(gw, aw, sizeof(gw));
            kn_asm_quat_slerp4(gx, gy, gz, gw, gx, gy, gz, gw, bx, by, bz, bw, t);
            for (int i = 0; i < 4; i++) {
                float e = fmaxf(fmaxf(fabsf(gx[i] - rx[i]), fabsf(gy[i] - ry[i])),
                                fmaxf(fabsf(gz[i] - rz[i]), fabsf(gw[i] - rw[i])));
                if (e > max_err) max_err = e;
            }
            memcpy(gx, bx, sizeof(gx)); memcpy(gy, by, sizeof(gy));
            memcpy(gz, bz, sizeof(gz)); memcpy(gw, bw, sizeof(gw));
            kn_asm_quat_slerp4(gx, gy, gz, gw, ax, ay, az, aw, gx, gy, gz, gw, t);
            for (int i = 0; i < 4; i++) {
                float e = fmaxf(fmaxf(fabsf(gx[i] - rx[i]), fabsf(gy[i] - ry[i])),
                                fmaxf(fabsf(gz[i] - rz[i]), fabsf(gw[i] - rw[i])));
                if (e > max_err) max_err = e;
            }
        }
    }

    if (max_norm_err > 1e-5f) mismatches++;
    *out_max_err = max_err;
    *out_mismatches = mismatches;
    return (mismatches != 0 || max_err > 1e-5f) ? 1 : 0;
}

static int test_utf8_valid(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;

    if (kn_asm_utf8_valid(NULL, 0) != 1 || kn_utf8_valid_scalar(NULL, 0) != 1) mismatches++;
    if (kn_asm_utf8_valid(NULL, 1) != 0 || kn_utf8_valid_scalar(NULL, 1) != 0) mismatches++;

    /* Pure ASCII lengths 0..4099 across unaligned offsets with high-bit sentinels. */
    const size_t ascii_max = 4099;
    uint8_t *abuf = (uint8_t *)malloc(ascii_max + 34);
    if (!abuf) return 1;
    memset(abuf, 0xFF, ascii_max + 34);
    for (size_t i = 0; i < ascii_max + 32; i++) {
        abuf[1 + i] = (uint8_t)((i * 73u + 19u) & 0x7Fu);
    }
    for (size_t len = 0; len <= ascii_max; len++) {
        size_t off = (len & 15u) + 1u;
        uint8_t saved_l = abuf[off - 1];
        uint8_t saved_r = abuf[off + len];
        abuf[off - 1] = 0xFF;
        abuf[off + len] = 0xC0;
        int got = kn_asm_utf8_valid(abuf + off, len);
        int ref = kn_utf8_valid_scalar(abuf + off, len);
        if (got != 1 || ref != 1) {
            if (printed < 8) {
                fprintf(stderr, "FAIL utf8 ascii len=%zu off=%zu got=%d ref=%d\n", len, off, got, ref);
                printed++;
            }
            mismatches++;
        }
        abuf[off - 1] = saved_l;
        abuf[off + len] = saved_r;
    }

    /* Single high byte at every position inside 0..130 byte ASCII buffer. */
    for (size_t len = 1; len <= 130; len++) {
        for (size_t pos = 0; pos < len; pos++) {
            uint8_t saved = abuf[1 + pos];
            abuf[1 + pos] = 0x80;
            if (kn_asm_utf8_valid(abuf + 1, len) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL utf8 single 0x80 len=%zu pos=%zu\n", len, pos);
                    printed++;
                }
                mismatches++;
            }
            abuf[1 + pos] = saved;
        }
    }
    free(abuf);

    /* Curated RFC 3629 valid + invalid sequences placed across 32-byte chunk boundaries. */
    struct utf8_vec {
        const uint8_t bytes[8];
        size_t n;
        int valid;
        const char *name;
    };
    static const struct utf8_vec vecs[] = {
        /* Valid boundaries */
        {{0x00}, 1, 1, "U+0000"},
        {{0x7F}, 1, 1, "U+007F"},
        {{0xC2, 0x80}, 2, 1, "U+0080"},
        {{0xDF, 0xBF}, 2, 1, "U+07FF"},
        {{0xE0, 0xA0, 0x80}, 3, 1, "U+0800"},
        {{0xEC, 0xBF, 0xBF}, 3, 1, "U+CFFF"},
        {{0xED, 0x80, 0x80}, 3, 1, "U+D000"},
        {{0xED, 0x9F, 0xBF}, 3, 1, "U+D7FF"},
        {{0xEE, 0x80, 0x80}, 3, 1, "U+E000"},
        {{0xEF, 0xBF, 0xBF}, 3, 1, "U+FFFF"},
        {{0xF0, 0x90, 0x80, 0x80}, 4, 1, "U+10000"},
        {{0xF3, 0xBF, 0xBF, 0xBF}, 4, 1, "U+FFFFF"},
        {{0xF4, 0x8F, 0xBF, 0xBF}, 4, 1, "U+10FFFF"},
        /* Stray continuation / forbidden leads */
        {{0x80}, 1, 0, "cont_80"},
        {{0xBF}, 1, 0, "cont_BF"},
        {{0xC0}, 1, 0, "lead_C0"},
        {{0xC1}, 1, 0, "lead_C1"},
        {{0xF5}, 1, 0, "lead_F5"},
        {{0xFE}, 1, 0, "lead_FE"},
        {{0xFF}, 1, 0, "lead_FF"},
        /* Overlong encodings */
        {{0xC0, 0x80}, 2, 0, "overlong_2_00"},
        {{0xC0, 0xAF}, 2, 0, "overlong_2_2F"},
        {{0xC1, 0xBF}, 2, 0, "overlong_2_7F"},
        {{0xE0, 0x80, 0x80}, 3, 0, "overlong_3_00"},
        {{0xE0, 0x9F, 0xBF}, 3, 0, "overlong_3_7FF"},
        {{0xF0, 0x80, 0x80, 0x80}, 4, 0, "overlong_4_00"},
        {{0xF0, 0x8F, 0xBF, 0xBF}, 4, 0, "overlong_4_FFFF"},
        /* UTF-16 surrogates U+D800..U+DFFF */
        {{0xED, 0xA0, 0x80}, 3, 0, "surr_D800"},
        {{0xED, 0xAD, 0xBF}, 3, 0, "surr_DB7F"},
        {{0xED, 0xAE, 0x80}, 3, 0, "surr_DB80"},
        {{0xED, 0xAF, 0xBF}, 3, 0, "surr_DBFF"},
        {{0xED, 0xB0, 0x80}, 3, 0, "surr_DC00"},
        {{0xED, 0xBF, 0xBF}, 3, 0, "surr_DFFF"},
        /* Above U+10FFFF */
        {{0xF4, 0x90, 0x80, 0x80}, 4, 0, "above_110000"},
        {{0xF4, 0xBF, 0xBF, 0xBF}, 4, 0, "above_13FFFF"},
        {{0xF5, 0x80, 0x80, 0x80}, 4, 0, "above_140000"},
        {{0xF7, 0xBF, 0xBF, 0xBF}, 4, 0, "above_1FFFFF"},
        /* Truncated multi-byte sequences */
        {{0xC2}, 1, 0, "trunc_2"},
        {{0xDF}, 1, 0, "trunc_2_hi"},
        {{0xE0}, 1, 0, "trunc_3_0"},
        {{0xE0, 0xA0}, 2, 0, "trunc_3_1"},
        {{0xE1, 0x80}, 2, 0, "trunc_3_1_e1"},
        {{0xF0}, 1, 0, "trunc_4_0"},
        {{0xF0, 0x90}, 2, 0, "trunc_4_1"},
        {{0xF0, 0x90, 0x80}, 3, 0, "trunc_4_2"},
        {{0xF4, 0x8F, 0xBF}, 3, 0, "trunc_4_2_f4"},
        /* Bad continuation / extra continuation */
        {{0xC2, 0x41}, 2, 0, "badcont_2"},
        {{0xE1, 0x80, 0x41}, 3, 0, "badcont_3"},
        {{0xE1, 0x80, 0xC2, 0x80}, 4, 0, "lead_in_3"},
        {{0xE1, 0x80, 0x80, 0x80}, 4, 0, "extra_cont_3"},
        {{0xF0, 0x90, 0x80, 0x41}, 4, 0, "badcont_4"},
        {{0xF0, 0x90, 0x80, 0x80, 0x80}, 5, 0, "extra_cont_4"},
        {{0xF0, 0x90, 0xC2, 0x80, 0x80}, 5, 0, "lead_in_4"},
        /* Mixed multi-byte valid sequence */
        {{0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98}, 8, 0, "trunc_emoji_tail"},
    };
    const size_t pads[] = {0, 1, 2, 15, 28, 29, 30, 31, 32, 33, 34, 62, 63, 64, 65, 95, 96};
    const size_t trails[] = {0, 1, 2, 3, 30, 31, 32, 33, 64};
    uint8_t vbuf[256];
    for (size_t vi = 0; vi < sizeof(vecs) / sizeof(vecs[0]); vi++) {
        for (size_t pi = 0; pi < sizeof(pads) / sizeof(pads[0]); pi++) {
            for (size_t ti = 0; ti < sizeof(trails) / sizeof(trails[0]); ti++) {
                size_t pad = pads[pi];
                size_t trail = trails[ti];
                if (!vecs[vi].valid && trail > 0 && vecs[vi].bytes[0] >= 0xC2 &&
                    vecs[vi].bytes[vecs[vi].n - 1] >= 0x80) {
                    /* Still invalid when followed by ASCII 'B'. */
                }
                size_t off = ((vi + pi + ti) & 15u) + 1u;
                size_t total = pad + vecs[vi].n + trail;
                memset(vbuf, 0xFF, sizeof(vbuf));
                memset(vbuf + off, 'A', pad);
                memcpy(vbuf + off + pad, vecs[vi].bytes, vecs[vi].n);
                memset(vbuf + off + pad + vecs[vi].n, 'B', trail);
                int ref = kn_utf8_valid_scalar(vbuf + off, total);
                int got = kn_asm_utf8_valid(vbuf + off, total);
                if (got != ref || (trail == 0 && ref != vecs[vi].valid)) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL utf8 vec=%s pad=%zu trail=%zu off=%zu got=%d ref=%d exp=%d\n",
                                vecs[vi].name, pad, trail, off, got, ref, vecs[vi].valid);
                        printed++;
                    }
                    mismatches++;
                }
            }
        }
    }

    /* Random adversarial fuzz across 0..160 byte lengths. */
    static const uint8_t alph[] = {
        0x00, 0x01, 0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF,
        0xC0, 0xC1, 0xC2, 0xDF, 0xE0, 0xE1, 0xEC, 0xED, 0xEE, 0xEF,
        0xF0, 0xF1, 0xF4, 0xF5, 0xFF
    };
    static const uint32_t cps[] = {
        0x00, 0x41, 0x7F, 0x80, 0xE9, 0x7FF, 0x800, 0x20AC,
        0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x1F600, 0x10FFFF
    };
    uint8_t fbuf[200];
    for (int iter = 0; iter < 50000; iter++) {
        size_t off = (size_t)(rng_next() & 15u) + 1u;
        size_t n = 0;
        if ((iter & 1) == 0) {
            /* Mostly valid UTF-8 with occasional single-byte mutation. */
            int ncp = (int)(rng_next() % 40u);
            for (int k = 0; k < ncp && n + 4 < 160; k++) {
                uint32_t cp = cps[rng_next() % (sizeof(cps) / sizeof(cps[0]))];
                if (cp < 0x80u) fbuf[off + n++] = (uint8_t)cp;
                else if (cp < 0x800u) {
                    fbuf[off + n++] = (uint8_t)(0xC0u | (cp >> 6));
                    fbuf[off + n++] = (uint8_t)(0x80u | (cp & 0x3Fu));
                } else if (cp < 0x10000u) {
                    fbuf[off + n++] = (uint8_t)(0xE0u | (cp >> 12));
                    fbuf[off + n++] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                    fbuf[off + n++] = (uint8_t)(0x80u | (cp & 0x3Fu));
                } else {
                    fbuf[off + n++] = (uint8_t)(0xF0u | (cp >> 18));
                    fbuf[off + n++] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
                    fbuf[off + n++] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                    fbuf[off + n++] = (uint8_t)(0x80u | (cp & 0x3Fu));
                }
            }
            if ((iter & 3) == 2 && n > 0) {
                fbuf[off + (rng_next() % n)] = alph[rng_next() % sizeof(alph)];
            }
        } else {
            n = (size_t)(rng_next() % 120u);
            for (size_t k = 0; k < n; k++) {
                fbuf[off + k] = alph[rng_next() % sizeof(alph)];
            }
        }
        fbuf[off - 1] = 0xFF;
        fbuf[off + n] = 0xC0;
        int ref = kn_utf8_valid_scalar(fbuf + off, n);
        int got = kn_asm_utf8_valid(fbuf + off, n);
        if (got != ref) {
            if (printed < 8) {
                fprintf(stderr, "FAIL utf8 fuzz iter=%d n=%zu got=%d ref=%d\n", iter, n, got, ref);
                printed++;
            }
            mismatches++;
        }
    }

    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_hex_encode(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *in = (uint8_t *)malloc(cap);
    char *ref = (char *)malloc(cap * 2 + 4);
    char *got = (char *)malloc(cap * 2 + 4);
    if (!in || !ref || !got) {
        free(in);
        free(ref);
        free(got);
        return 1;
    }
    for (size_t i = 0; i < cap; i++) {
        in[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL and zero-length guards. */
    got[0] = (char)0xCC;
    kn_asm_hex_encode(NULL, in, 16);
    kn_asm_hex_encode(got, NULL, 16);
    kn_asm_hex_encode(got, in, 0);
    if ((uint8_t)got[0] != 0xCCu) {
        mismatches++;
    }

    /* Exhaustive lengths 0..129 with unaligned +1 offsets and sentinels. */
    for (size_t len = 0; len <= 129; len++) {
        for (size_t soff = 0; soff < 4; soff++) {
            size_t doff = ((len + soff) & 3u) + 1u;
            size_t out_n = len * 2;
            memset(ref + doff - 1, 0xCC, out_n + 2);
            memset(got + doff - 1, 0xCC, out_n + 2);
            kn_hex_encode_scalar(ref + doff, in + soff, len);
            kn_asm_hex_encode(got + doff, in + soff, len);
            if ((uint8_t)got[doff - 1] != 0xCCu || (uint8_t)got[doff + out_n] != 0xCCu ||
                memcmp(ref + doff, got + doff, out_n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL hex_encode len=%zu soff=%zu doff=%zu\n", len, soff, doff);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Full 0x00..0xFF byte sweep at unaligned +1 input/output offsets. */
    for (int b = 0; b < 256; b++) {
        in[1 + b] = (uint8_t)b;
    }
    memset(ref, 0xAA, 514);
    memset(got, 0xAA, 514);
    kn_hex_encode_scalar(ref + 1, in + 1, 256);
    kn_asm_hex_encode(got + 1, in + 1, 256);
    if ((uint8_t)got[0] != 0xAAu || (uint8_t)got[513] != 0xAAu || memcmp(ref + 1, got + 1, 512) != 0) {
        if (printed < 8) {
            fprintf(stderr, "FAIL hex_encode 0x00..0xFF sweep\n");
            printed++;
        }
        mismatches++;
    }

    /* 64 KiB parity with sentinels. */
    ref[0] = got[0] = (char)0x5A;
    ref[65536 * 2 + 1] = got[65536 * 2 + 1] = (char)0xA5;
    kn_hex_encode_scalar(ref + 1, in, 65536);
    kn_asm_hex_encode(got + 1, in, 65536);
    if ((uint8_t)got[0] != 0x5Au || (uint8_t)got[65536 * 2 + 1] != 0xA5u ||
        memcmp(ref + 1, got + 1, 65536 * 2) != 0) {
        mismatches++;
    }

    free(in);
    free(ref);
    free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_hex_decode(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_bytes = 65536;
    const size_t max_hex = max_bytes * 2;
    uint8_t *orig = (uint8_t *)malloc(max_bytes + 64);
    char *hx = (char *)malloc(max_hex + 64);
    uint8_t *ref = (uint8_t *)malloc(max_bytes + 64);
    uint8_t *got = (uint8_t *)malloc(max_bytes + 64);
    if (!orig || !hx || !ref || !got) {
        free(orig); free(hx); free(ref); free(got);
        return 1;
    }
    for (size_t i = 0; i < max_bytes + 32; i++) {
        orig[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL, zero-length, and odd-length guards. */
    got[0] = 0xCCu;
    if (kn_asm_hex_decode(NULL, NULL, 0) != 0 || kn_hex_decode_scalar(NULL, NULL, 0) != 0) mismatches++;
    if (kn_asm_hex_decode(got, NULL, 2) != -1 || kn_asm_hex_decode(NULL, hx, 2) != -1) mismatches++;
    if (kn_asm_hex_decode(got, "abc", 3) != -1 || kn_asm_hex_decode(got, "a", 1) != -1) mismatches++;
    if (kn_asm_hex_decode(got, "0123456789abcdef0123456789abcdef0", 33) != -1) mismatches++;
    if (got[0] != 0xCCu) mismatches++;

    /* Exhaustive byte counts 0..131 (hex lengths 0..262), mixed case, unaligned +1 offsets, sentinels. */
    static const char hex_lo[] = "0123456789abcdef";
    static const char hex_hi[] = "0123456789ABCDEF";
    for (size_t n = 0; n <= 131; n++) {
        size_t hlen = n * 2;
        for (size_t soff = 0; soff < 4; soff++) {
            size_t doff = ((n + soff) & 3u) + 1u;
            for (size_t i = 0; i < n; i++) {
                const char *lut = ((i + soff) & 1u) ? hex_hi : hex_lo;
                hx[soff + 2 * i] = lut[orig[i] >> 4];
                hx[soff + 2 * i + 1] = lut[orig[i] & 15u];
            }
            memset(ref + doff - 1, 0xCC, n + 2);
            memset(got + doff - 1, 0xCC, n + 2);
            int r = kn_hex_decode_scalar(ref + doff, hx + soff, hlen);
            int g = kn_asm_hex_decode(got + doff, hx + soff, hlen);
            if (r != (int)n || g != (int)n ||
                got[doff - 1] != 0xCCu || got[doff + n] != 0xCCu ||
                memcmp(ref + doff, got + doff, n) != 0 ||
                memcmp(orig, got + doff, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL hex_decode n=%zu soff=%zu doff=%zu r=%d g=%d\n",
                            n, soff, doff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Full 0x00..0xFF single-byte validity check at every position across chunk sizes. */
    const size_t test_hlens[] = {2, 30, 32, 34, 62, 64, 66, 96, 128, 130};
    for (size_t li = 0; li < sizeof(test_hlens) / sizeof(test_hlens[0]); li++) {
        size_t hlen = test_hlens[li];
        memset(hx + 1, 'a', hlen);
        for (int b = 0; b < 256; b++) {
            int expect_ok = (b >= '0' && b <= '9') || (b >= 'a' && b <= 'f') || (b >= 'A' && b <= 'F');
            size_t pos = ((size_t)b * 7u) % hlen;
            hx[1 + pos] = (char)(uint8_t)b;
            int r = kn_hex_decode_scalar(ref + 1, hx + 1, hlen);
            int g = kn_asm_hex_decode(got + 1, hx + 1, hlen);
            int exp = expect_ok ? (int)(hlen / 2) : -1;
            if (r != exp || g != exp || (expect_ok && memcmp(ref + 1, got + 1, hlen / 2) != 0)) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL hex_decode char=0x%02x hlen=%zu pos=%zu r=%d g=%d exp=%d\n",
                            b, hlen, pos, r, g, exp);
                    printed++;
                }
                mismatches++;
            }
            hx[1 + pos] = 'a';
        }
    }

    /* Invalid char at every position in a 130-char hex string. */
    memset(hx + 1, '5', 130);
    for (size_t pos = 0; pos < 130; pos++) {
        hx[1 + pos] = 'G';
        if (kn_asm_hex_decode(got + 1, hx + 1, 130) != -1) {
            if (printed < 8) {
                fprintf(stderr, "FAIL hex_decode invalid 'G' at pos=%zu\n", pos);
                printed++;
            }
            mismatches++;
        }
        hx[1 + pos] = '5';
    }

    /* 64 KiB roundtrip with sentinels. */
    kn_asm_hex_encode(hx + 1, orig, max_bytes);
    ref[0] = got[0] = 0x5Au;
    ref[max_bytes + 1] = got[max_bytes + 1] = 0xA5u;
    int r64 = kn_hex_decode_scalar(ref + 1, hx + 1, max_hex);
    int g64 = kn_asm_hex_decode(got + 1, hx + 1, max_hex);
    if (r64 != (int)max_bytes || g64 != (int)max_bytes ||
        got[0] != 0x5Au || got[max_bytes + 1] != 0xA5u ||
        memcmp(ref + 1, got + 1, max_bytes) != 0) {
        mismatches++;
    }

    free(orig); free(hx); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_base64_encode(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *in = (uint8_t *)malloc(cap);
    char *ref = (char *)malloc(((cap + 2) / 3) * 4 + 16);
    char *got = (char *)malloc(((cap + 2) / 3) * 4 + 16);
    if (!in || !ref || !got) {
        free(in); free(ref); free(got);
        return 1;
    }
    for (size_t i = 0; i < cap; i++) {
        in[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL and zero-length guards. */
    got[0] = (char)0xCC;
    kn_asm_base64_encode(NULL, in, 16);
    kn_asm_base64_encode(got, NULL, 16);
    kn_asm_base64_encode(got, in, 0);
    if ((uint8_t)got[0] != 0xCCu) {
        mismatches++;
    }

    /* RFC 4648 section 10 test vectors. */
    static const char *rfc_in[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    static const char *rfc_out[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    for (size_t i = 0; i < sizeof(rfc_in) / sizeof(rfc_in[0]); i++) {
        size_t n = strlen(rfc_in[i]);
        size_t en = strlen(rfc_out[i]);
        memset(got, 0xCC, en + 2);
        kn_asm_base64_encode(got + 1, (const uint8_t *)rfc_in[i], n);
        if ((uint8_t)got[0] != 0xCCu || (uint8_t)got[1 + en] != 0xCCu ||
            memcmp(got + 1, rfc_out[i], en) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL base64_encode RFC vector %zu\n", i);
                printed++;
            }
            mismatches++;
        }
    }

    /* Exhaustive lengths 0..131 (all mod-3, 12B, 24B, 28B, 48B, 52B boundaries), unaligned +1 offsets, sentinels. */
    for (size_t len = 0; len <= 131; len++) {
        size_t out_n = ((len + 2) / 3) * 4;
        for (size_t soff = 0; soff < 4; soff++) {
            size_t doff = ((len + soff) & 3u) + 1u;
            memset(ref + doff - 1, 0xCC, out_n + 2);
            memset(got + doff - 1, 0xCC, out_n + 2);
            kn_base64_encode_scalar(ref + doff, in + soff, len);
            kn_asm_base64_encode(got + doff, in + soff, len);
            if ((uint8_t)got[doff - 1] != 0xCCu || (uint8_t)got[doff + out_n] != 0xCCu ||
                memcmp(ref + doff, got + doff, out_n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64_encode len=%zu soff=%zu doff=%zu\n", len, soff, doff);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* 64 KiB parity with sentinels (and 65535 mod 3 == 0, 65534 mod 3 == 2, 65536 mod 3 == 1). */
    const size_t big_lens[3] = {65534, 65535, 65536};
    for (size_t bi = 0; bi < 3; bi++) {
        size_t n = big_lens[bi];
        size_t out_n = ((n + 2) / 3) * 4;
        ref[0] = got[0] = (char)0x5A;
        ref[out_n + 1] = got[out_n + 1] = (char)0xA5;
        kn_base64_encode_scalar(ref + 1, in + 1, n);
        kn_asm_base64_encode(got + 1, in + 1, n);
        if ((uint8_t)got[0] != 0x5Au || (uint8_t)got[out_n + 1] != 0xA5u ||
            memcmp(ref + 1, got + 1, out_n) != 0) {
            mismatches++;
        }
    }

    free(in); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_base64_decode(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_bytes = 65536;
    const size_t max_b64 = ((max_bytes + 2) / 3) * 4;
    uint8_t *orig = (uint8_t *)malloc(max_bytes + 64);
    char *b64 = (char *)malloc(max_b64 + 64);
    uint8_t *ref = (uint8_t *)malloc(max_bytes + 64);
    uint8_t *got = (uint8_t *)malloc(max_bytes + 64);
    if (!orig || !b64 || !ref || !got) {
        free(orig); free(b64); free(ref); free(got);
        return 1;
    }
    for (size_t i = 0; i < max_bytes + 32; i++) {
        orig[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL and zero-length guards. */
    got[0] = 0xCCu;
    if (kn_asm_base64_decode(NULL, NULL, 0) != 0 || kn_base64_decode_scalar(NULL, NULL, 0) != 0) mismatches++;
    if (kn_asm_base64_decode(got, NULL, 4) != -1 || kn_asm_base64_decode(NULL, "AAAA", 4) != -1) mismatches++;
    if (got[0] != 0xCCu) mismatches++;

    /* RFC 4648 section 10 vectors (padded and unpadded). */
    static const char *rfc_in[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    static const char *rfc_pad[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    static const char *rfc_unp[] = {"", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy"};
    for (size_t i = 0; i < sizeof(rfc_in) / sizeof(rfc_in[0]); i++) {
        size_t en = strlen(rfc_in[i]);
        size_t pn = strlen(rfc_pad[i]);
        size_t un = strlen(rfc_unp[i]);
        memset(got, 0xCC, en + 2);
        int g1 = kn_asm_base64_decode(got + 1, rfc_pad[i], pn);
        if (g1 != (int)en || got[0] != 0xCCu || got[1 + en] != 0xCCu || memcmp(got + 1, rfc_in[i], en) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL base64_decode RFC pad vec=%zu g=%d exp=%zu\n", i, g1, en);
                printed++;
            }
            mismatches++;
        }
        memset(got, 0xCC, en + 2);
        int g2 = kn_asm_base64_decode(got + 1, rfc_unp[i], un);
        if (g2 != (int)en || got[0] != 0xCCu || got[1 + en] != 0xCCu || memcmp(got + 1, rfc_in[i], en) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL base64_decode RFC unpad vec=%zu g=%d exp=%zu\n", i, g2, en);
                printed++;
            }
            mismatches++;
        }
    }

    /* Invalid padding, mod-4 == 1, non-canonical trailing bits, URL-safe rejection. */
    static const char *bad_vecs[] = {
        "=", "==", "===", "====", "A===", "Z===", "AA=", "A=", "Zg=",
        "Zg=x", "Z", "Zh", "Zi", "Zj", "Zm9", "Zm9=", "Zm==",
        "A===", "AAAA=", "AAAA==", "AAAA===", "AAAAZ",
        "-__-", "AA-A", "AA_A", "AA A", "AA\nA", "AAAA\n",
        "AAAAAAAAAAAAAAAAZ", "AAAAAAAAAAAAAAAAZg=", "AAAAAAAAAAAAAAAAZg=x",
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=AAA",
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAZ==="
    };
    for (size_t i = 0; i < sizeof(bad_vecs) / sizeof(bad_vecs[0]); i++) {
        size_t n = strlen(bad_vecs[i]);
        int r = kn_base64_decode_scalar(ref + 1, bad_vecs[i], n);
        int g = kn_asm_base64_decode(got + 1, bad_vecs[i], n);
        if (r != -1 || g != -1) {
            if (printed < 8) {
                fprintf(stderr, "FAIL base64_decode bad vec=%zu '%s' r=%d g=%d\n", i, bad_vecs[i], r, g);
                printed++;
            }
            mismatches++;
        }
    }

    /* Exhaustive lengths 0..131 (padded and unpadded), unaligned +1 offsets, sentinels. */
    for (size_t n = 0; n <= 131; n++) {
        size_t plen = ((n + 2) / 3) * 4;
        size_t ulen = plen;
        for (size_t soff = 0; soff < 4; soff++) {
            size_t doff = ((n + soff) & 3u) + 1u;
            kn_base64_encode_scalar(b64 + soff, orig, n);
            ulen = plen;
            while (ulen > 0 && b64[soff + ulen - 1] == '=') ulen--;

            /* Padded */
            memset(ref + doff - 1, 0xCC, n + 2);
            memset(got + doff - 1, 0xCC, n + 2);
            int r = kn_base64_decode_scalar(ref + doff, b64 + soff, plen);
            int g = kn_asm_base64_decode(got + doff, b64 + soff, plen);
            if (r != (int)n || g != (int)n ||
                got[doff - 1] != 0xCCu || got[doff + n] != 0xCCu ||
                memcmp(ref + doff, got + doff, n) != 0 ||
                memcmp(orig, got + doff, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64_decode pad n=%zu soff=%zu doff=%zu r=%d g=%d\n",
                            n, soff, doff, r, g);
                    printed++;
                }
                mismatches++;
            }

            /* Unpadded */
            memset(ref + doff - 1, 0xCC, n + 2);
            memset(got + doff - 1, 0xCC, n + 2);
            r = kn_base64_decode_scalar(ref + doff, b64 + soff, ulen);
            g = kn_asm_base64_decode(got + doff, b64 + soff, ulen);
            if (r != (int)n || g != (int)n ||
                got[doff - 1] != 0xCCu || got[doff + n] != 0xCCu ||
                memcmp(ref + doff, got + doff, n) != 0 ||
                memcmp(orig, got + doff, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64_decode unp n=%zu soff=%zu doff=%zu r=%d g=%d\n",
                            n, soff, doff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Full 0x00..0xFF byte validity sweep across SIMD chunk sizes. */
    const size_t test_lens[] = {4, 16, 20, 32, 36, 64, 68, 96, 128, 132};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t slen = test_lens[li];
        size_t out_n = (slen / 4) * 3;
        memset(b64 + 1, 'A', slen);
        for (int b = 0; b < 256; b++) {
            int expect_ok = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ||
                            (b >= '0' && b <= '9') || b == '+' || b == '/';
            size_t pos = ((size_t)b * 7u) % slen;
            int exp = expect_ok ? (int)out_n : -1;
            if (b == '=' && pos == slen - 1) {
                /* "AAAA...AAA=" is valid padded base64 (canonical zero trailing bits). */
                expect_ok = 1;
                exp = (int)(out_n - 1);
            }
            b64[1 + pos] = (char)(uint8_t)b;
            int r = kn_base64_decode_scalar(ref + 1, b64 + 1, slen);
            int g = kn_asm_base64_decode(got + 1, b64 + 1, slen);
            size_t cmp_n = (exp > 0) ? (size_t)exp : 0;
            if (r != exp || g != exp || (expect_ok && memcmp(ref + 1, got + 1, cmp_n) != 0)) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64_decode char=0x%02x slen=%zu pos=%zu r=%d g=%d exp=%d\n",
                            b, slen, pos, r, g, exp);
                    printed++;
                }
                mismatches++;
            }
            b64[1 + pos] = 'A';
        }
    }

    /* 64 KiB roundtrip (all mod-3 remainders) with unaligned offsets and sentinels. */
    const size_t big_lens[3] = {65534, 65535, 65536};
    for (size_t bi = 0; bi < 3; bi++) {
        size_t n = big_lens[bi];
        size_t plen = ((n + 2) / 3) * 4;
        size_t ulen = plen;
        kn_base64_encode_scalar(b64 + 1, orig + 1, n);
        while (ulen > 0 && b64[1 + ulen - 1] == '=') ulen--;
        for (int unp = 0; unp < 2; unp++) {
            size_t slen = unp ? ulen : plen;
            ref[0] = got[0] = 0x5Au;
            ref[n + 1] = got[n + 1] = 0xA5u;
            int r = kn_base64_decode_scalar(ref + 1, b64 + 1, slen);
            int g = kn_asm_base64_decode(got + 1, b64 + 1, slen);
            if (r != (int)n || g != (int)n ||
                got[0] != 0x5Au || got[n + 1] != 0xA5u ||
                memcmp(ref + 1, got + 1, n) != 0 ||
                memcmp(orig + 1, got + 1, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64_decode 64KiB n=%zu unp=%d r=%d g=%d\n",
                            n, unp, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    free(orig); free(b64); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static void std_to_url_b64(char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+') s[i] = '-';
        else if (s[i] == '/') s[i] = '_';
    }
}

static int test_base64url_decode(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_bytes = 65536;
    const size_t max_b64 = ((max_bytes + 2) / 3) * 4;
    uint8_t *orig = (uint8_t *)malloc(max_bytes + 64);
    char *b64 = (char *)malloc(max_b64 + 64);
    uint8_t *ref = (uint8_t *)malloc(max_bytes + 64);
    uint8_t *got = (uint8_t *)malloc(max_bytes + 64);
    if (!orig || !b64 || !ref || !got) {
        free(orig); free(b64); free(ref); free(got);
        return 1;
    }
    for (size_t i = 0; i < max_bytes + 32; i++) {
        orig[i] = (uint8_t)(rng_next() & 0xffu);
    }

    /* NULL and zero-length guards. */
    got[0] = 0xCCu;
    if (kn_asm_base64url_decode(NULL, NULL, 0) != 0 || kn_base64url_decode_scalar(NULL, NULL, 0) != 0) mismatches++;
    if (kn_asm_base64url_decode(got, NULL, 4) != -1 || kn_asm_base64url_decode(NULL, "AAAA", 4) != -1) mismatches++;
    if (got[0] != 0xCCu) mismatches++;

    /* RFC 4648 URL-safe vectors including '-' (62) and '_' (63). */
    {
        const uint8_t ubytes[3] = {0xfbu, 0xffu, 0xfeu};
        memset(got, 0xCC, 5);
        int g = kn_asm_base64url_decode(got + 1, "-__-", 4);
        int r = kn_base64url_decode_scalar(ref + 1, "-__-", 4);
        if (r != 3 || g != 3 || got[0] != 0xCCu || got[4] != 0xCCu || memcmp(got + 1, ubytes, 3) != 0) {
            mismatches++;
        }
        /* Reject standard '+' and '/' across scalar, XMM, and YMM sizes. */
        static const char *bad_vecs[] = {
            "=", "==", "===", "====", "A===", "Z===", "AA=", "A=", "Zg=",
            "Zg=x", "Z", "Zh", "Zi", "Zj", "Zm9", "Zm9=", "Zm==",
            "AAAA=", "AAAA==", "AAAA===", "AAAAZ",
            "+//+", "AA+A", "AA/A", "AA A", "AA\nA", "AAAA\n",
            "AAAAAAAAAAAAAAAAZ", "AAAAAAAAAAAAAAAAZg=", "AAAAAAAAAAAAAAAAZg=x",
            "AAAAAAAAAAAAAAA+", "AAAAAAAAAAAAAAA/",
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA+", "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA/",
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=AAA",
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAZ==="
        };
        for (size_t i = 0; i < sizeof(bad_vecs) / sizeof(bad_vecs[0]); i++) {
            size_t n = strlen(bad_vecs[i]);
            int rv = kn_base64url_decode_scalar(ref + 1, bad_vecs[i], n);
            int gv = kn_asm_base64url_decode(got + 1, bad_vecs[i], n);
            if (rv != -1 || gv != -1) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64url_decode bad vec=%zu '%s' r=%d g=%d\n", i, bad_vecs[i], rv, gv);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Exhaustive lengths 0..131 (padded and unpadded), unaligned +1 offsets, sentinels. */
    for (size_t n = 0; n <= 131; n++) {
        size_t plen = ((n + 2) / 3) * 4;
        for (size_t soff = 0; soff < 4; soff++) {
            size_t doff = ((n + soff) & 3u) + 1u;
            kn_base64_encode_scalar(b64 + soff, orig, n);
            std_to_url_b64(b64 + soff, plen);
            size_t ulen = plen;
            while (ulen > 0 && b64[soff + ulen - 1] == '=') ulen--;

            /* Padded */
            memset(ref + doff - 1, 0xCC, n + 2);
            memset(got + doff - 1, 0xCC, n + 2);
            int r = kn_base64url_decode_scalar(ref + doff, b64 + soff, plen);
            int g = kn_asm_base64url_decode(got + doff, b64 + soff, plen);
            if (r != (int)n || g != (int)n ||
                got[doff - 1] != 0xCCu || got[doff + n] != 0xCCu ||
                memcmp(ref + doff, got + doff, n) != 0 ||
                memcmp(orig, got + doff, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64url_decode pad n=%zu soff=%zu doff=%zu r=%d g=%d\n",
                            n, soff, doff, r, g);
                    printed++;
                }
                mismatches++;
            }

            /* Unpadded */
            memset(ref + doff - 1, 0xCC, n + 2);
            memset(got + doff - 1, 0xCC, n + 2);
            r = kn_base64url_decode_scalar(ref + doff, b64 + soff, ulen);
            g = kn_asm_base64url_decode(got + doff, b64 + soff, ulen);
            if (r != (int)n || g != (int)n ||
                got[doff - 1] != 0xCCu || got[doff + n] != 0xCCu ||
                memcmp(ref + doff, got + doff, n) != 0 ||
                memcmp(orig, got + doff, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64url_decode unp n=%zu soff=%zu doff=%zu r=%d g=%d\n",
                            n, soff, doff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Full 0x00..0xFF byte validity sweep across SIMD chunk sizes. */
    const size_t test_lens[] = {4, 16, 20, 32, 36, 64, 68, 96, 128, 132};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t slen = test_lens[li];
        size_t out_n = (slen / 4) * 3;
        memset(b64 + 1, 'A', slen);
        for (int b = 0; b < 256; b++) {
            int expect_ok = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ||
                            (b >= '0' && b <= '9') || b == '-' || b == '_';
            size_t pos = ((size_t)b * 7u) % slen;
            int exp = expect_ok ? (int)out_n : -1;
            if (b == '=' && pos == slen - 1) {
                expect_ok = 1;
                exp = (int)(out_n - 1);
            }
            b64[1 + pos] = (char)(uint8_t)b;
            int r = kn_base64url_decode_scalar(ref + 1, b64 + 1, slen);
            int g = kn_asm_base64url_decode(got + 1, b64 + 1, slen);
            size_t cmp_n = (exp > 0) ? (size_t)exp : 0;
            if (r != exp || g != exp || (expect_ok && memcmp(ref + 1, got + 1, cmp_n) != 0)) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64url_decode char=0x%02x slen=%zu pos=%zu r=%d g=%d exp=%d\n",
                            b, slen, pos, r, g, exp);
                    printed++;
                }
                mismatches++;
            }
            b64[1 + pos] = 'A';
        }
    }

    /* 64 KiB roundtrip (all mod-3 remainders, padded and unpadded) with unaligned offsets and sentinels. */
    const size_t big_lens[3] = {65534, 65535, 65536};
    for (size_t bi = 0; bi < 3; bi++) {
        size_t n = big_lens[bi];
        size_t plen = ((n + 2) / 3) * 4;
        kn_base64_encode_scalar(b64 + 1, orig + 1, n);
        std_to_url_b64(b64 + 1, plen);
        size_t ulen = plen;
        while (ulen > 0 && b64[1 + ulen - 1] == '=') ulen--;
        for (int unp = 0; unp < 2; unp++) {
            size_t slen = unp ? ulen : plen;
            ref[0] = got[0] = 0x5Au;
            ref[n + 1] = got[n + 1] = 0xA5u;
            int r = kn_base64url_decode_scalar(ref + 1, b64 + 1, slen);
            int g = kn_asm_base64url_decode(got + 1, b64 + 1, slen);
            if (r != (int)n || g != (int)n ||
                got[0] != 0x5Au || got[n + 1] != 0xA5u ||
                memcmp(ref + 1, got + 1, n) != 0 ||
                memcmp(orig + 1, got + 1, n) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL base64url_decode 64KiB n=%zu unp=%d r=%d g=%d\n",
                            n, unp, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    free(orig); free(b64); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_json_escape_scan(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL and zero-length guards. */
    if (kn_asm_json_escape_scan(NULL, 0) != 0 || kn_json_escape_scan_scalar(NULL, 0) != 0) mismatches++;
    if (kn_asm_json_escape_scan(NULL, 64) != 0 || kn_json_escape_scan_scalar(NULL, 64) != 0) mismatches++;

    /* Clean buffers (all lengths 0..131, unaligned +1 offsets, escape sentinels outside bounds). */
    for (size_t i = 0; i < 256; i++) {
        buf[i] = (char)('a' + (i % 26));
    }
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            char saved_l = buf[off];
            char saved_r = buf[off + 1 + len];
            buf[off] = '"';
            buf[off + 1 + len] = '\n';
            size_t r = kn_json_escape_scan_scalar(buf + off + 1, len);
            size_t g = kn_asm_json_escape_scan(buf + off + 1, len);
            if (r != len || g != len) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL json_escape_scan clean len=%zu off=%zu r=%zu g=%zu\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[off] = saved_l;
            buf[off + 1 + len] = saved_r;
        }
    }

    /* Exhaustive byte classification 0x00..0xFF at every position across chunk sizes. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'x', len);
        buf[0] = '\\';
        buf[1 + len] = '\0';
        for (int b = 0; b < 256; b++) {
            int need_esc = (b < 0x20 || b == '"' || b == '\\');
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(uint8_t)b;
            size_t r = kn_json_escape_scan_scalar(buf + 1, len);
            size_t g = kn_asm_json_escape_scan(buf + 1, len);
            size_t exp = need_esc ? pos : len;
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL json_escape_scan byte=0x%02x len=%zu pos=%zu r=%zu g=%zu exp=%zu\n",
                            b, len, pos, r, g, exp);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'x';
        }
    }

    /* Single escape byte at every position in 0..131 (testing unaligned +1 and multiple hits). */
    const char esc_chars[5] = {0x00, 0x0a, 0x1f, '"', '\\'};
    memset(buf + 1, 'A', 135);
    for (size_t pos = 0; pos < 131; pos++) {
        for (int ei = 0; ei < 5; ei++) {
            buf[1 + pos] = esc_chars[ei];
            buf[1 + 131] = '"';
            size_t r = kn_json_escape_scan_scalar(buf + 1, 132);
            size_t g = kn_asm_json_escape_scan(buf + 1, 132);
            if (r != pos || g != pos) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL json_escape_scan pos=%zu ei=%d r=%zu g=%zu\n", pos, ei, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'A';
        }
    }

    /* 64 KiB clean, high-byte UTF-8 clean, and late escape hit. */
    for (size_t i = 0; i < 65536; i++) {
        uint8_t c = (uint8_t)(0x20u + (i % 224u));
        if (c == '"' || c == '\\') c = 'z';
        buf[1 + i] = (char)c;
    }
    buf[0] = '"';
    buf[65537] = '\0';
    if (kn_json_escape_scan_scalar(buf + 1, 65536) != 65536 ||
        kn_asm_json_escape_scan(buf + 1, 65536) != 65536) {
        mismatches++;
    }
    buf[1 + 65500] = '\\';
    buf[1 + 65510] = '"';
    if (kn_json_escape_scan_scalar(buf + 1, 65536) != 65500 ||
        kn_asm_json_escape_scan(buf + 1, 65536) != 65500) {
        mismatches++;
    }

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_tolower(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *src = (char *)malloc(cap);
    char *ref = (char *)malloc(cap);
    char *got = (char *)malloc(cap);
    char *inp = (char *)malloc(cap);
    if (!src || !ref || !got || !inp) {
        free(src); free(ref); free(got); free(inp);
        return 1;
    }

    /* NULL and zero-length guards. */
    memset(got, 0xA5, 32);
    kn_ascii_tolower_scalar(NULL, src, 16);
    kn_asm_ascii_tolower(NULL, src, 16);
    kn_ascii_tolower_scalar(got, NULL, 16);
    kn_asm_ascii_tolower(got, NULL, 16);
    kn_ascii_tolower_scalar(got, src, 0);
    kn_asm_ascii_tolower(got, src, 0);
    for (size_t i = 0; i < 32; i++) {
        if ((unsigned char)got[i] != 0xA5u) mismatches++;
    }

    /* Exhaustive 0x00..0xFF sweep (256 bytes, including boundary chars '@','A','Z','['). */
    for (size_t off = 0; off < 4; off++) {
        for (size_t i = 0; i < 256; i++) {
            src[off + 1 + i] = (char)(uint8_t)i;
            inp[off + 1 + i] = (char)(uint8_t)i;
        }
        ref[off] = (char)0x5Au;
        ref[off + 1 + 256] = (char)0xC3u;
        got[off] = (char)0x5Au;
        got[off + 1 + 256] = (char)0xC3u;
        inp[off] = (char)0x5Au;
        inp[off + 1 + 256] = (char)0xC3u;

        kn_ascii_tolower_scalar(ref + off + 1, src + off + 1, 256);
        kn_asm_ascii_tolower(got + off + 1, src + off + 1, 256);
        kn_asm_ascii_tolower(inp + off + 1, inp + off + 1, 256);

        if ((unsigned char)ref[off] != 0x5Au || (unsigned char)ref[off + 1 + 256] != 0xC3u ||
            (unsigned char)got[off] != 0x5Au || (unsigned char)got[off + 1 + 256] != 0xC3u ||
            (unsigned char)inp[off] != 0x5Au || (unsigned char)inp[off + 1 + 256] != 0xC3u) {
            if (printed < 8) {
                fprintf(stderr, "FAIL ascii_tolower sweep sentinel off=%zu\n", off);
                printed++;
            }
            mismatches++;
        }
        for (size_t i = 0; i < 256; i++) {
            unsigned char exp = (i >= 'A' && i <= 'Z') ? (unsigned char)(i + 0x20u) : (unsigned char)i;
            unsigned char r = (unsigned char)ref[off + 1 + i];
            unsigned char g = (unsigned char)got[off + 1 + i];
            unsigned char p = (unsigned char)inp[off + 1 + i];
            if (r != exp || g != exp || p != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_tolower sweep off=%zu byte=0x%02zx exp=0x%02x r=0x%02x g=0x%02x p=0x%02x\n",
                            off, i, exp, r, g, p);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Lengths 0..131, unaligned +1 offsets, sentinels, and in-place aliasing. */
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            for (size_t i = 0; i < len; i++) {
                uint8_t c = (uint8_t)((i * 37u + len * 13u + off * 7u) & 0xFFu);
                src[off + 1 + i] = (char)c;
                inp[off + 1 + i] = (char)c;
            }
            ref[off] = (char)0x5Au;
            ref[off + 1 + len] = (char)0xA5u;
            got[off] = (char)0x5Au;
            got[off + 1 + len] = (char)0xA5u;
            inp[off] = (char)0x5Au;
            inp[off + 1 + len] = (char)0xA5u;

            kn_ascii_tolower_scalar(ref + off + 1, src + off + 1, len);
            kn_asm_ascii_tolower(got + off + 1, src + off + 1, len);
            kn_asm_ascii_tolower(inp + off + 1, inp + off + 1, len);

            if ((unsigned char)ref[off] != 0x5Au || (unsigned char)ref[off + 1 + len] != 0xA5u ||
                (unsigned char)got[off] != 0x5Au || (unsigned char)got[off + 1 + len] != 0xA5u ||
                (unsigned char)inp[off] != 0x5Au || (unsigned char)inp[off + 1 + len] != 0xA5u) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_tolower sentinel len=%zu off=%zu\n", len, off);
                    printed++;
                }
                mismatches++;
            }
            if (len > 0 &&
                (memcmp(ref + off + 1, got + off + 1, len) != 0 ||
                 memcmp(ref + off + 1, inp + off + 1, len) != 0)) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_tolower mismatch len=%zu off=%zu\n", len, off);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* 64 KiB mixed ASCII + high bytes (out-of-place and in-place). */
    for (size_t i = 0; i < 65536; i++) {
        uint8_t c = (uint8_t)((i * 29u + 17u) & 0xFFu);
        src[1 + i] = (char)c;
        inp[1 + i] = (char)c;
    }
    ref[0] = got[0] = inp[0] = (char)0x5Au;
    ref[65537] = got[65537] = inp[65537] = (char)0xC3u;
    kn_ascii_tolower_scalar(ref + 1, src + 1, 65536);
    kn_asm_ascii_tolower(got + 1, src + 1, 65536);
    kn_asm_ascii_tolower(inp + 1, inp + 1, 65536);
    if ((unsigned char)ref[0] != 0x5Au || (unsigned char)ref[65537] != 0xC3u ||
        (unsigned char)got[0] != 0x5Au || (unsigned char)got[65537] != 0xC3u ||
        (unsigned char)inp[0] != 0x5Au || (unsigned char)inp[65537] != 0xC3u ||
        memcmp(ref + 1, got + 1, 65536) != 0 ||
        memcmp(ref + 1, inp + 1, 65536) != 0) {
        if (printed < 8) {
            fprintf(stderr, "FAIL ascii_tolower 64K\n");
            printed++;
        }
        mismatches++;
    }

    free(src);
    free(ref);
    free(got);
    free(inp);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_toupper(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *src = (char *)malloc(cap);
    char *ref = (char *)malloc(cap);
    char *got = (char *)malloc(cap);
    char *inp = (char *)malloc(cap);
    if (!src || !ref || !got || !inp) {
        free(src); free(ref); free(got); free(inp);
        return 1;
    }

    /* NULL and zero-length guards. */
    memset(got, 0xA5, 32);
    kn_ascii_toupper_scalar(NULL, src, 16);
    kn_asm_ascii_toupper(NULL, src, 16);
    kn_ascii_toupper_scalar(got, NULL, 16);
    kn_asm_ascii_toupper(got, NULL, 16);
    kn_ascii_toupper_scalar(got, src, 0);
    kn_asm_ascii_toupper(got, src, 0);
    for (size_t i = 0; i < 32; i++) {
        if ((unsigned char)got[i] != 0xA5u) mismatches++;
    }

    /* Exhaustive 0x00..0xFF sweep (256 bytes, including boundary chars '`','a','z','{'). */
    for (size_t off = 0; off < 4; off++) {
        for (size_t i = 0; i < 256; i++) {
            src[off + 1 + i] = (char)(uint8_t)i;
            inp[off + 1 + i] = (char)(uint8_t)i;
        }
        ref[off] = (char)0x5Au;
        ref[off + 1 + 256] = (char)0xC3u;
        got[off] = (char)0x5Au;
        got[off + 1 + 256] = (char)0xC3u;
        inp[off] = (char)0x5Au;
        inp[off + 1 + 256] = (char)0xC3u;

        kn_ascii_toupper_scalar(ref + off + 1, src + off + 1, 256);
        kn_asm_ascii_toupper(got + off + 1, src + off + 1, 256);
        kn_asm_ascii_toupper(inp + off + 1, inp + off + 1, 256);

        if ((unsigned char)ref[off] != 0x5Au || (unsigned char)ref[off + 1 + 256] != 0xC3u ||
            (unsigned char)got[off] != 0x5Au || (unsigned char)got[off + 1 + 256] != 0xC3u ||
            (unsigned char)inp[off] != 0x5Au || (unsigned char)inp[off + 1 + 256] != 0xC3u) {
            if (printed < 8) {
                fprintf(stderr, "FAIL ascii_toupper sweep sentinel off=%zu\n", off);
                printed++;
            }
            mismatches++;
        }
        for (size_t i = 0; i < 256; i++) {
            unsigned char exp = (i >= 'a' && i <= 'z') ? (unsigned char)(i - 0x20u) : (unsigned char)i;
            unsigned char r = (unsigned char)ref[off + 1 + i];
            unsigned char g = (unsigned char)got[off + 1 + i];
            unsigned char p = (unsigned char)inp[off + 1 + i];
            if (r != exp || g != exp || p != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_toupper sweep off=%zu byte=0x%02zx exp=0x%02x r=0x%02x g=0x%02x p=0x%02x\n",
                            off, i, exp, r, g, p);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Lengths 0..131, unaligned +1 offsets, sentinels, and in-place aliasing. */
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            for (size_t i = 0; i < len; i++) {
                uint8_t c = (uint8_t)((i * 37u + len * 13u + off * 7u) & 0xFFu);
                src[off + 1 + i] = (char)c;
                inp[off + 1 + i] = (char)c;
            }
            ref[off] = (char)0x5Au;
            ref[off + 1 + len] = (char)0xA5u;
            got[off] = (char)0x5Au;
            got[off + 1 + len] = (char)0xA5u;
            inp[off] = (char)0x5Au;
            inp[off + 1 + len] = (char)0xA5u;

            kn_ascii_toupper_scalar(ref + off + 1, src + off + 1, len);
            kn_asm_ascii_toupper(got + off + 1, src + off + 1, len);
            kn_asm_ascii_toupper(inp + off + 1, inp + off + 1, len);

            if ((unsigned char)ref[off] != 0x5Au || (unsigned char)ref[off + 1 + len] != 0xA5u ||
                (unsigned char)got[off] != 0x5Au || (unsigned char)got[off + 1 + len] != 0xA5u ||
                (unsigned char)inp[off] != 0x5Au || (unsigned char)inp[off + 1 + len] != 0xA5u) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_toupper sentinel len=%zu off=%zu\n", len, off);
                    printed++;
                }
                mismatches++;
            }
            if (len > 0 &&
                (memcmp(ref + off + 1, got + off + 1, len) != 0 ||
                 memcmp(ref + off + 1, inp + off + 1, len) != 0)) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_toupper mismatch len=%zu off=%zu\n", len, off);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* 64 KiB mixed ASCII + high bytes (out-of-place and in-place). */
    for (size_t i = 0; i < 65536; i++) {
        uint8_t c = (uint8_t)((i * 29u + 17u) & 0xFFu);
        src[1 + i] = (char)c;
        inp[1 + i] = (char)c;
    }
    ref[0] = got[0] = inp[0] = (char)0x5Au;
    ref[65537] = got[65537] = inp[65537] = (char)0xC3u;
    kn_ascii_toupper_scalar(ref + 1, src + 1, 65536);
    kn_asm_ascii_toupper(got + 1, src + 1, 65536);
    kn_asm_ascii_toupper(inp + 1, inp + 1, 65536);
    if ((unsigned char)ref[0] != 0x5Au || (unsigned char)ref[65537] != 0xC3u ||
        (unsigned char)got[0] != 0x5Au || (unsigned char)got[65537] != 0xC3u ||
        (unsigned char)inp[0] != 0x5Au || (unsigned char)inp[65537] != 0xC3u ||
        memcmp(ref + 1, got + 1, 65536) != 0 ||
        memcmp(ref + 1, inp + 1, 65536) != 0) {
        if (printed < 8) {
            fprintf(stderr, "FAIL ascii_toupper 64K\n");
            printed++;
        }
        mismatches++;
    }

    free(src);
    free(ref);
    free(got);
    free(inp);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_memchr2(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL and zero-length guards. */
    if (kn_memchr2_scalar(NULL, 0, 'a', 'b') != 0 ||
        kn_asm_memchr2(NULL, 0, 'a', 'b') != 0 ||
        kn_memchr2_scalar(NULL, 16, 'a', 'b') != 0 ||
        kn_asm_memchr2(NULL, 16, 'a', 'b') != 0 ||
        kn_memchr2_scalar(buf, 0, 'a', 'b') != 0 ||
        kn_asm_memchr2(buf, 0, 'a', 'b') != 0) {
        mismatches++;
    }

    /* Clean buffers (lengths 0..131, unaligned +1 offsets, sentinel hits outside range). */
    memset(buf, 'X', 200);
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            uint8_t saved_l = buf[off];
            uint8_t saved_r = buf[off + 1 + len];
            buf[off] = '\r';
            buf[off + 1 + len] = '\n';
            size_t r = kn_memchr2_scalar(buf + off + 1, len, '\r', '\n');
            size_t g = kn_asm_memchr2(buf + off + 1, len, '\r', '\n');
            if (r != len || g != len) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr2 clean len=%zu off=%zu r=%zu g=%zu\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[off] = saved_l;
            buf[off + 1 + len] = saved_r;
        }
    }

    /* Exhaustive 0x00..0xFF target sweep across lengths 1..131 (testing both a and b and a == b). */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        uint8_t fill = 0x55u;
        memset(buf + 1, fill, len);
        buf[0] = 0x00u;
        buf[1 + len] = 0xFFu;
        for (int b = 0; b < 256; b++) {
            uint8_t target = (uint8_t)b;
            uint8_t other = (uint8_t)((b + 127) & 0xFFu);
            if (other == fill) other = 0x56u;
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = target;
            size_t r1 = kn_memchr2_scalar(buf + 1, len, target, other);
            size_t g1 = kn_asm_memchr2(buf + 1, len, target, other);
            size_t r2 = kn_memchr2_scalar(buf + 1, len, other, target);
            size_t g2 = kn_asm_memchr2(buf + 1, len, other, target);
            size_t r3 = kn_memchr2_scalar(buf + 1, len, target, target);
            size_t g3 = kn_asm_memchr2(buf + 1, len, target, target);
            size_t exp = (target == fill) ? 0u : pos;
            if (r1 != exp || g1 != exp || r2 != exp || g2 != exp || r3 != exp || g3 != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr2 sweep byte=0x%02x len=%zu pos=%zu exp=%zu got=%zu/%zu/%zu\n",
                            b, len, pos, exp, g1, g2, g3);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = fill;
        }
    }

    /* Single and double match at every position 0..131 (first match wins, unaligned +1). */
    memset(buf + 1, 'A', 135);
    buf[0] = '\n';
    buf[1 + 132] = '\r';
    for (size_t pos = 0; pos <= 131; pos++) {
        buf[1 + pos] = '\n';
        if (pos + 1 <= 131) buf[1 + pos + 1] = '\r';
        size_t r = kn_memchr2_scalar(buf + 1, 132, '\r', '\n');
        size_t g = kn_asm_memchr2(buf + 1, 132, '\r', '\n');
        if (r != pos || g != pos) {
            if (printed < 8) {
                fprintf(stderr, "FAIL memchr2 first pos=%zu r=%zu g=%zu\n", pos, r, g);
                printed++;
            }
            mismatches++;
        }
        buf[1 + pos] = 'A';
        if (pos + 1 <= 131) buf[1 + pos + 1] = 'A';
    }

    /* 64 KiB miss and late hit (with unaligned +1 offset and sentinel). */
    memset(buf + 1, 'Z', 65536);
    buf[0] = ':';
    buf[65537] = ';';
    if (kn_memchr2_scalar(buf + 1, 65536, ':', ';') != 65536 ||
        kn_asm_memchr2(buf + 1, 65536, ':', ';') != 65536) {
        mismatches++;
    }
    buf[1 + 65500] = ';';
    buf[1 + 65510] = ':';
    if (kn_memchr2_scalar(buf + 1, 65536, ':', ';') != 65500 ||
        kn_asm_memchr2(buf + 1, 65536, ':', ';') != 65500) {
        mismatches++;
    }

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_memchr1(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL and zero-length guards. */
    if (kn_memchr1_scalar(NULL, 0, 'a') != 0 ||
        kn_asm_memchr1(NULL, 0, 'a') != 0 ||
        kn_memchr1_scalar(NULL, 16, 'a') != 0 ||
        kn_asm_memchr1(NULL, 16, 'a') != 0 ||
        kn_memchr1_scalar(buf, 0, 'a') != 0 ||
        kn_asm_memchr1(buf, 0, 'a') != 0) {
        mismatches++;
    }

    /* Clean buffers (lengths 0..131, unaligned +1 offsets, sentinel hits outside range). */
    memset(buf, 'X', 200);
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            uint8_t saved_l = buf[off];
            uint8_t saved_r = buf[off + 1 + len];
            buf[off] = '\n';
            buf[off + 1 + len] = '\n';
            size_t r = kn_memchr1_scalar(buf + off + 1, len, '\n');
            size_t g = kn_asm_memchr1(buf + off + 1, len, '\n');
            if (r != len || g != len) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr1 clean len=%zu off=%zu r=%zu g=%zu\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[off] = saved_l;
            buf[off + 1 + len] = saved_r;
        }
    }

    /* Exhaustive 0x00..0xFF target sweep across lengths 1..131 (unaligned +1). */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        uint8_t fill = 0x55u;
        memset(buf + 1, fill, len);
        buf[0] = 0x00u;
        buf[1 + len] = 0xFFu;
        for (int b = 0; b < 256; b++) {
            uint8_t target = (uint8_t)b;
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = target;
            size_t r = kn_memchr1_scalar(buf + 1, len, target);
            size_t g = kn_asm_memchr1(buf + 1, len, target);
            size_t exp = (target == fill) ? 0u : pos;
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr1 sweep byte=0x%02x len=%zu pos=%zu exp=%zu r=%zu g=%zu\n",
                            b, len, pos, exp, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = fill;
        }
    }

    /* First-match position sweep 0..131 with trailing duplicate (unaligned +1). */
    memset(buf + 1, 'A', 135);
    buf[0] = '\n';
    buf[1 + 132] = '\n';
    for (size_t pos = 0; pos <= 131; pos++) {
        buf[1 + pos] = '\n';
        if (pos + 1 <= 131) buf[1 + pos + 1] = '\n';
        size_t r = kn_memchr1_scalar(buf + 1, 132, '\n');
        size_t g = kn_asm_memchr1(buf + 1, 132, '\n');
        if (r != pos || g != pos) {
            if (printed < 8) {
                fprintf(stderr, "FAIL memchr1 first pos=%zu r=%zu g=%zu\n", pos, r, g);
                printed++;
            }
            mismatches++;
        }
        buf[1 + pos] = 'A';
        if (pos + 1 <= 131) buf[1 + pos + 1] = 'A';
    }

    /* 64 KiB miss and late hit (unaligned +1 offset and outside sentinels). */
    memset(buf + 1, 'Z', 65536);
    buf[0] = ':';
    buf[65537] = ':';
    if (kn_memchr1_scalar(buf + 1, 65536, ':') != 65536 ||
        kn_asm_memchr1(buf + 1, 65536, ':') != 65536) {
        mismatches++;
    }
    buf[1 + 65500] = ':';
    buf[1 + 65510] = ':';
    if (kn_memchr1_scalar(buf + 1, 65536, ':') != 65500 ||
        kn_asm_memchr1(buf + 1, 65536, ':') != 65500) {
        mismatches++;
    }

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_eq_ci(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *a = (char *)malloc(cap);
    char *b = (char *)malloc(cap);
    if (!a || !b) {
        free(a);
        free(b);
        return 1;
    }

    /* NULL and zero-length guards. */
    if (kn_ascii_eq_ci_scalar(NULL, NULL, 0) != 1 ||
        kn_asm_ascii_eq_ci(NULL, NULL, 0) != 1 ||
        kn_ascii_eq_ci_scalar(NULL, b, 0) != 1 ||
        kn_asm_ascii_eq_ci(NULL, b, 0) != 1 ||
        kn_ascii_eq_ci_scalar(a, NULL, 0) != 1 ||
        kn_asm_ascii_eq_ci(a, NULL, 0) != 1 ||
        kn_ascii_eq_ci_scalar(NULL, b, 1) != 0 ||
        kn_asm_ascii_eq_ci(NULL, b, 1) != 0 ||
        kn_ascii_eq_ci_scalar(a, NULL, 32) != 0 ||
        kn_asm_ascii_eq_ci(a, NULL, 32) != 0) {
        mismatches++;
    }

    /* Exhaustive 0x00..0xFF x 0x00..0xFF single-byte pair sweep at lengths 1, 16, 17, 32, 33. */
    {
        const size_t lens[] = {1, 16, 17, 32, 33};
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t len = lens[li];
            memset(a + 1, 'm', len);
            memset(b + 1, 'M', len);
            a[0] = 'X'; b[0] = 'Y';
            a[1 + len] = 'X'; b[1 + len] = 'Y';
            size_t pos = len - 1;
            for (int x = 0; x < 256; x++) {
                for (int y = 0; y < 256; y++) {
                    a[1 + pos] = (char)(uint8_t)x;
                    b[1 + pos] = (char)(uint8_t)y;
                    int r = kn_ascii_eq_ci_scalar(a + 1, b + 1, len);
                    int g = kn_asm_ascii_eq_ci(a + 1, b + 1, len);
                    int cx = (x >= 'A' && x <= 'Z') ? (x | 0x20) : x;
                    int cy = (y >= 'A' && y <= 'Z') ? (y | 0x20) : y;
                    int exp = (cx == cy) ? 1 : 0;
                    if (r != exp || g != exp) {
                        if (printed < 8) {
                            fprintf(stderr, "FAIL ascii_eq_ci pair len=%zu x=0x%02x y=0x%02x exp=%d r=%d g=%d\n",
                                    len, x, y, exp, r, g);
                            printed++;
                        }
                        mismatches++;
                    }
                }
            }
        }
    }

    /* Length sweep 0..131 with unaligned +1 offsets, embedded NUL, and outside mismatch sentinels. */
    for (size_t len = 0; len <= 131; len++) {
        for (size_t off = 0; off < 4; off++) {
            for (size_t i = 0; i < len; i++) {
                uint8_t c = (uint8_t)((i * 37u + 13u) & 0xFFu);
                if (i == len / 2) c = 0; /* embedded NUL must be compared, not terminate */
                a[off + 1 + i] = (char)c;
                if (c >= 'A' && c <= 'Z') c |= 0x20u;
                else if (c >= 'a' && c <= 'z') c &= (uint8_t)~0x20u;
                b[off + 1 + i] = (char)c;
            }
            a[off] = 0x01; b[off] = 0x02;
            a[off + 1 + len] = 0x03; b[off + 1 + len] = 0x04;
            int r = kn_ascii_eq_ci_scalar(a + off + 1, b + off + 1, len);
            int g = kn_asm_ascii_eq_ci(a + off + 1, b + off + 1, len);
            if (r != 1 || g != 1) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_eq_ci eq len=%zu off=%zu r=%d g=%d\n", len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
            if (len > 0) {
                size_t mp = (len * 3u) / 4u;
                uint8_t orig = (uint8_t)b[off + 1 + mp];
                b[off + 1 + mp] = (char)(uint8_t)(orig ^ 0x01u);
                int r2 = kn_ascii_eq_ci_scalar(a + off + 1, b + off + 1, len);
                int g2 = kn_asm_ascii_eq_ci(a + off + 1, b + off + 1, len);
                if (r2 != 0 || g2 != 0) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL ascii_eq_ci neq len=%zu off=%zu mp=%zu r=%d g=%d\n",
                                len, off, mp, r2, g2);
                        printed++;
                    }
                    mismatches++;
                }
                b[off + 1 + mp] = (char)orig;
            }
        }
    }

    /* Position-by-position mismatch sweep 0..131 (unaligned +1, incl. '@' vs '`' and '[' vs '{'). */
    for (size_t i = 0; i < 132; i++) {
        uint8_t c = (uint8_t)('A' + (i % 26u));
        a[1 + i] = (char)c;
        b[1 + i] = (char)(c | 0x20u);
    }
    a[0] = '!'; b[0] = '?';
    a[133] = '!'; b[133] = '?';
    for (size_t pos = 0; pos < 132; pos++) {
        char sa = a[1 + pos], sb = b[1 + pos];
        a[1 + pos] = '@';
        b[1 + pos] = '`';
        if (kn_ascii_eq_ci_scalar(a + 1, b + 1, 132) != 0 ||
            kn_asm_ascii_eq_ci(a + 1, b + 1, 132) != 0) {
            mismatches++;
        }
        a[1 + pos] = '[';
        b[1 + pos] = '{';
        if (kn_ascii_eq_ci_scalar(a + 1, b + 1, 132) != 0 ||
            kn_asm_ascii_eq_ci(a + 1, b + 1, 132) != 0) {
            mismatches++;
        }
        a[1 + pos] = sa;
        b[1 + pos] = sb;
    }

    /* Same-pointer aliasing check. */
    if (kn_asm_ascii_eq_ci(a + 1, a + 1, 132) != 1) {
        mismatches++;
    }

    /* 64 KiB equal (mixed case) and late mismatch (unaligned +1). */
    for (size_t i = 0; i < 65536; i++) {
        uint8_t c = (uint8_t)(0x20u + (i % 95u));
        a[1 + i] = (char)c;
        b[1 + i] = (char)((c >= 'A' && c <= 'Z') ? (c | 0x20u) : c);
    }
    a[0] = 0x11; b[0] = 0x22;
    a[65537] = 0x33; b[65537] = 0x44;
    if (kn_ascii_eq_ci_scalar(a + 1, b + 1, 65536) != 1 ||
        kn_asm_ascii_eq_ci(a + 1, b + 1, 65536) != 1) {
        mismatches++;
    }
    b[1 + 65535] = (char)(uint8_t)(b[1 + 65535] ^ 0x01u);
    if (kn_ascii_eq_ci_scalar(a + 1, b + 1, 65536) != 0 ||
        kn_asm_ascii_eq_ci(a + 1, b + 1, 65536) != 0) {
        mismatches++;
    }

    free(a);
    free(b);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_memcmp_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    uint8_t *a = (uint8_t *)malloc(65536 + 64);
    uint8_t *b = (uint8_t *)malloc(65536 + 64);
    if (!a || !b) {
        free(a);
        free(b);
        return 1;
    }

    /* NULL / len == 0 edge cases. */
    if (kn_memcmp_eq_scalar(NULL, NULL, 0) != 1 || kn_asm_memcmp_eq(NULL, NULL, 0) != 1) {
        mismatches++;
    }
    if (kn_memcmp_eq_scalar(NULL, b, 0) != 1 || kn_asm_memcmp_eq(NULL, b, 0) != 1) {
        mismatches++;
    }
    if (kn_memcmp_eq_scalar(a, NULL, 0) != 1 || kn_asm_memcmp_eq(a, NULL, 0) != 1) {
        mismatches++;
    }
    if (kn_memcmp_eq_scalar(NULL, b, 1) != 0 || kn_asm_memcmp_eq(NULL, b, 1) != 0) {
        mismatches++;
    }
    if (kn_memcmp_eq_scalar(a, NULL, 1) != 0 || kn_asm_memcmp_eq(a, NULL, 1) != 0) {
        mismatches++;
    }
    if (kn_memcmp_eq_scalar(NULL, NULL, 32) != 0 || kn_asm_memcmp_eq(NULL, NULL, 32) != 0) {
        mismatches++;
    }

    /* Equal buffers across lengths 0..131, unaligned +1 offsets, differing sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                uint8_t c = (i % 17u == 0u) ? 0x00u : (uint8_t)((i * 37u + off * 13u + 5u) & 0xFFu);
                a[off + 1 + i] = c;
                b[off + 1 + i] = c;
            }
            /* Outside sentinels must be ignored even when unequal. */
            a[off] = 0xAA; b[off] = 0x55;
            a[off + 1 + len] = 0xCC; b[off + 1 + len] = 0x33;

            int r_eq = kn_memcmp_eq_scalar(a + off + 1, b + off + 1, len);
            int g_eq = kn_asm_memcmp_eq(a + off + 1, b + off + 1, len);
            if (r_eq != 1 || g_eq != 1) {
                mismatches++;
            }

            /* Same-pointer alias. */
            if (kn_asm_memcmp_eq(a + off + 1, a + off + 1, len) != 1) {
                mismatches++;
            }

            /* Mismatch at every single position 0..len-1 (covers 0..130). */
            for (size_t pos = 0; pos < len; pos++) {
                uint8_t orig = b[off + 1 + pos];
                b[off + 1 + pos] = (uint8_t)(orig ^ 0x01u);
                int r_ne = kn_memcmp_eq_scalar(a + off + 1, b + off + 1, len);
                int g_ne = kn_asm_memcmp_eq(a + off + 1, b + off + 1, len);
                if (r_ne != 0 || g_ne != 0) {
                    mismatches++;
                }
                b[off + 1 + pos] = orig;
            }
        }
    }

    /* High-bit mismatch check (0x7F vs 0xFF, 0x00 vs 0x80) at len 1/15/16/17/31/32/33/131. */
    {
        const size_t hlens[] = {1, 15, 16, 17, 31, 32, 33, 131};
        for (size_t li = 0; li < sizeof(hlens) / sizeof(hlens[0]); li++) {
            size_t len = hlens[li];
            memset(a + 1, 0x7F, len);
            memset(b + 1, 0x7F, len);
            b[1 + len - 1] = 0xFF;
            if (kn_memcmp_eq_scalar(a + 1, b + 1, len) != 0 ||
                kn_asm_memcmp_eq(a + 1, b + 1, len) != 0) {
                mismatches++;
            }
            memset(a + 1, 0x00, len);
            memset(b + 1, 0x00, len);
            b[1] = 0x80;
            if (kn_memcmp_eq_scalar(a + 1, b + 1, len) != 0 ||
                kn_asm_memcmp_eq(a + 1, b + 1, len) != 0) {
                mismatches++;
            }
        }
    }

    /* Cross-alignment mismatch: a at +1, b at +2 for len 0..131. */
    for (size_t len = 0; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            uint8_t c = (uint8_t)((i * 53u + 11u) & 0xFFu);
            a[1 + i] = c;
            b[2 + i] = c;
        }
        a[0] = 0x12; b[1] = 0x34;
        a[1 + len] = 0x56; b[2 + len] = 0x78;
        if (kn_asm_memcmp_eq(a + 1, b + 2, len) != 1) {
            mismatches++;
        }
        if (len > 0) {
            b[2 + len / 2] ^= 0x40u;
            if (kn_asm_memcmp_eq(a + 1, b + 2, len) != 0) {
                mismatches++;
            }
        }
    }

    /* 64 KiB equal and late mismatch (unaligned +1). */
    for (size_t i = 0; i < 65536; i++) {
        uint8_t c = (uint8_t)((i * 29u + 7u) & 0xFFu);
        a[1 + i] = c;
        b[1 + i] = c;
    }
    a[0] = 0x11; b[0] = 0x22;
    a[65537] = 0x33; b[65537] = 0x44;
    if (kn_memcmp_eq_scalar(a + 1, b + 1, 65536) != 1 ||
        kn_asm_memcmp_eq(a + 1, b + 1, 65536) != 1) {
        mismatches++;
    }
    b[1 + 65535] ^= 0x01u;
    if (kn_memcmp_eq_scalar(a + 1, b + 1, 65536) != 0 ||
        kn_asm_memcmp_eq(a + 1, b + 1, 65536) != 0) {
        mismatches++;
    }

    free(a);
    free(b);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_count(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL and zero-length guards. */
    if (kn_byte_count_scalar(NULL, 0, 0x41u) != 0 ||
        kn_asm_byte_count(NULL, 0, 0x41u) != 0 ||
        kn_byte_count_scalar(NULL, 16, 0x41u) != 0 ||
        kn_asm_byte_count(NULL, 16, 0x41u) != 0 ||
        kn_byte_count_scalar(buf, 0, 0x41u) != 0 ||
        kn_asm_byte_count(buf, 0, 0x41u) != 0) {
        mismatches++;
    }

    /* Lengths 0..131, unaligned +1 offsets, matching sentinels outside range. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (uint8_t)((i * 31u + off * 7u) & 0x0Fu);
            }
            buf[off] = 0x05u;
            buf[off + 1 + len] = 0x05u;
            size_t r = kn_byte_count_scalar(buf + off + 1, len, 0x05u);
            size_t g = kn_asm_byte_count(buf + off + 1, len, 0x05u);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL byte_count len=%zu off=%zu r=%zu g=%zu\n", len, off, r, g);
                    printed++;
                }
                mismatches++;
            }

            /* All-match and no-match checks. */
            memset(buf + off + 1, 0xABu, len);
            buf[off] = 0xABu;
            buf[off + 1 + len] = 0xABu;
            if (kn_asm_byte_count(buf + off + 1, len, 0xABu) != len) mismatches++;
            buf[off] = 0xCDu;
            buf[off + 1 + len] = 0xCDu;
            if (kn_asm_byte_count(buf + off + 1, len, 0xCDu) != 0) mismatches++;
        }
    }

    /* Exhaustive 0x00..0xFF sweep across representative lengths (unaligned +1). */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (uint8_t)((i * 17u + 3u) & 0xFFu);
        }
        for (int b = 0; b < 256; b++) {
            uint8_t needle = (uint8_t)b;
            buf[0] = needle;
            buf[1 + len] = needle;
            size_t r = kn_byte_count_scalar(buf + 1, len, needle);
            size_t g = kn_asm_byte_count(buf + 1, len, needle);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL byte_count sweep byte=0x%02x len=%zu r=%zu g=%zu\n",
                            b, len, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* 64 KiB unaligned +1 parity with sentinels. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (uint8_t)(rng_next() & 0xFFu);
    }
    buf[0] = 0x7Eu;
    buf[1 + 65536] = 0x7Eu;
    if (kn_byte_count_scalar(buf + 1, 65536, 0x7Eu) !=
        kn_asm_byte_count(buf + 1, 65536, 0x7Eu)) {
        mismatches++;
    }
    memset(buf + 1, 0xFFu, 65536);
    buf[0] = 0x00u;
    buf[1 + 65536] = 0x00u;
    if (kn_asm_byte_count(buf + 1, 65536, 0xFFu) != 65536u) {
        mismatches++;
    }

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_memchr_not(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL and zero-length guards. */
    if (kn_memchr_not_scalar(NULL, 0, 0x00u) != 0 ||
        kn_asm_memchr_not(NULL, 0, 0x00u) != 0 ||
        kn_memchr_not_scalar(NULL, 16, 0x00u) != 0 ||
        kn_asm_memchr_not(NULL, 16, 0x00u) != 0 ||
        kn_memchr_not_scalar(buf, 0, 0x00u) != 0 ||
        kn_asm_memchr_not(buf, 0, 0x00u) != 0) {
        mismatches++;
    }

    /* All-equal buffers across 0..131, unaligned +1 offsets, mismatching sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            uint8_t needle = (uint8_t)(0x40u + off * 17u);
            memset(buf + off + 1, needle, len);
            buf[off] = (uint8_t)(needle ^ 0xFFu);
            buf[off + 1 + len] = (uint8_t)(needle ^ 0xFFu);
            size_t r = kn_memchr_not_scalar(buf + off + 1, len, needle);
            size_t g = kn_asm_memchr_not(buf + off + 1, len, needle);
            if (r != len || g != len) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr_not all-eq len=%zu off=%zu r=%zu g=%zu\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Exhaustive 0x00..0xFF needle sweep across representative lengths (unaligned +1). */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        for (int b = 0; b < 256; b++) {
            uint8_t needle = (uint8_t)b;
            uint8_t other = (uint8_t)(b ^ 0x80u);
            size_t pos = ((size_t)b * 19u) % len;
            memset(buf + 1, needle, len);
            buf[0] = other;
            buf[1 + len] = other;
            buf[1 + pos] = other;
            size_t r = kn_memchr_not_scalar(buf + 1, len, needle);
            size_t g = kn_asm_memchr_not(buf + 1, len, needle);
            if (r != pos || g != pos) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL memchr_not sweep byte=0x%02x len=%zu pos=%zu r=%zu g=%zu\n",
                            b, len, pos, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* First-mismatch position sweep 0..131 with trailing duplicate (unaligned +1). */
    memset(buf + 1, 'Z', 135);
    buf[0] = '!';
    buf[1 + 132] = '!';
    for (size_t pos = 0; pos <= 131; pos++) {
        buf[1 + pos] = '!';
        if (pos + 1 <= 131) buf[1 + pos + 1] = '?';
        size_t r = kn_memchr_not_scalar(buf + 1, 132, 'Z');
        size_t g = kn_asm_memchr_not(buf + 1, 132, 'Z');
        if (r != pos || g != pos) {
            if (printed < 8) {
                fprintf(stderr, "FAIL memchr_not pos=%zu r=%zu g=%zu\n", pos, r, g);
                printed++;
            }
            mismatches++;
        }
        buf[1 + pos] = 'Z';
        if (pos + 1 <= 131) buf[1 + pos + 1] = 'Z';
    }

    /* 64 KiB unaligned +1 parity with sentinels. */
    memset(buf + 1, 0xAAu, 65536);
    buf[0] = 0x55u;
    buf[1 + 65536] = 0x55u;
    if (kn_asm_memchr_not(buf + 1, 65536, 0xAAu) != 65536u) mismatches++;
    buf[1 + 65535] = 0xABu;
    if (kn_asm_memchr_not(buf + 1, 65536, 0xAAu) != 65535u) mismatches++;
    buf[1 + 32768] = 0x00u;
    if (kn_asm_memchr_not(buf + 1, 65536, 0xAAu) != 32768u) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_xor_key_stream(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *a = (uint8_t *)malloc(cap);
    uint8_t *b = (uint8_t *)malloc(cap);
    uint8_t *ref = (uint8_t *)malloc(cap);
    uint8_t *got = (uint8_t *)malloc(cap);
    if (!a || !b || !ref || !got) {
        free(a); free(b); free(ref); free(got);
        return 1;
    }

    for (size_t i = 0; i < cap; i++) {
        a[i] = (uint8_t)(rng_next() & 0xFFu);
        b[i] = (uint8_t)(rng_next() & 0xFFu);
    }

    /* NULL / len == 0 guards. */
    got[0] = 0x7Eu;
    kn_asm_xor_key_stream(NULL, a, b, 16);
    kn_asm_xor_key_stream(got, NULL, b, 16);
    kn_asm_xor_key_stream(got, a, NULL, 16);
    kn_asm_xor_key_stream(got, a, b, 0);
    if (got[0] != 0x7Eu) mismatches++;

    /* Lengths 0..131, unaligned +1 offsets, sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            size_t ao = off + 1;
            size_t bo = ((off + len) & 3u) + 1;
            size_t oo = ((off * 3u + len) & 3u) + 1;
            memset(ref + oo - 1, 0xCC, len + 2);
            memset(got + oo - 1, 0xCC, len + 2);
            kn_xor_key_stream_scalar(ref + oo, a + ao, b + bo, len);
            kn_asm_xor_key_stream(got + oo, a + ao, b + bo, len);
            if (got[oo - 1] != 0xCC || got[oo + len] != 0xCC ||
                memcmp(ref + oo, got + oo, len) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL xor_key_stream len=%zu off=%zu\n", len, off);
                    printed++;
                }
                mismatches++;
            }

            /* Roundtrip: (a ^ b) ^ b == a. */
            kn_asm_xor_key_stream(got + oo, got + oo, b + bo, len);
            if (got[oo - 1] != 0xCC || got[oo + len] != 0xCC ||
                memcmp(got + oo, a + ao, len) != 0) {
                mismatches++;
            }

            /* Aliasing: out == a, out == b, a == b, out == a == b. */
            memcpy(ref + oo, a + ao, len);
            memcpy(got + oo, a + ao, len);
            ref[oo - 1] = got[oo - 1] = 0xAA;
            ref[oo + len] = got[oo + len] = 0x55;
            kn_xor_key_stream_scalar(ref + oo, ref + oo, b + bo, len);
            kn_asm_xor_key_stream(got + oo, got + oo, b + bo, len);
            if (got[oo - 1] != 0xAA || got[oo + len] != 0x55 ||
                memcmp(ref + oo, got + oo, len) != 0) {
                mismatches++;
            }

            memcpy(ref + oo, b + bo, len);
            memcpy(got + oo, b + bo, len);
            kn_xor_key_stream_scalar(ref + oo, a + ao, ref + oo, len);
            kn_asm_xor_key_stream(got + oo, a + ao, got + oo, len);
            if (got[oo - 1] != 0xAA || got[oo + len] != 0x55 ||
                memcmp(ref + oo, got + oo, len) != 0) {
                mismatches++;
            }

            kn_asm_xor_key_stream(got + oo, a + ao, a + ao, len);
            for (size_t i = 0; i < len; i++) {
                if (got[oo + i] != 0u) {
                    mismatches++;
                    break;
                }
            }

            memcpy(got + oo, a + ao, len);
            kn_asm_xor_key_stream(got + oo, got + oo, got + oo, len);
            for (size_t i = 0; i < len; i++) {
                if (got[oo + i] != 0u) {
                    mismatches++;
                    break;
                }
            }
        }
    }

    /* Full 0x00..0xFF byte sweep. */
    for (int i = 0; i < 256; i++) {
        a[1 + i] = (uint8_t)i;
        b[1 + i] = (uint8_t)(i ^ 0xA5u);
    }
    got[0] = 0x11;
    got[257] = 0x22;
    kn_xor_key_stream_scalar(ref + 1, a + 1, b + 1, 256);
    kn_asm_xor_key_stream(got + 1, a + 1, b + 1, 256);
    if (got[0] != 0x11 || got[257] != 0x22 || memcmp(ref + 1, got + 1, 256) != 0) {
        mismatches++;
    }

    /* 64 KiB unaligned +1 parity + aliasing. */
    got[0] = 0x33;
    got[1 + 65536] = 0x44;
    kn_xor_key_stream_scalar(ref + 1, a + 1, b + 1, 65536);
    kn_asm_xor_key_stream(got + 1, a + 1, b + 1, 65536);
    if (got[0] != 0x33 || got[1 + 65536] != 0x44 || memcmp(ref + 1, got + 1, 65536) != 0) {
        mismatches++;
    }
    memcpy(got + 1, a + 1, 65536);
    kn_asm_xor_key_stream(got + 1, got + 1, b + 1, 65536);
    if (memcmp(ref + 1, got + 1, 65536) != 0) mismatches++;
    kn_asm_xor_key_stream(got + 1, got + 1, got + 1, 65536);
    for (size_t i = 0; i < 65536; i++) {
        if (got[1 + i] != 0u) {
            mismatches++;
            break;
        }
    }

    free(a); free(b); free(ref); free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_minmax(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards leave outputs untouched. */
    uint8_t mn_r = 0x33u, mx_r = 0x44u, mn_g = 0x33u, mx_g = 0x44u;
    if (kn_byte_minmax_scalar(NULL, 0, &mn_r, &mx_r) != 0 ||
        kn_asm_byte_minmax(NULL, 0, &mn_g, &mx_g) != 0 ||
        kn_byte_minmax_scalar(NULL, 16, &mn_r, &mx_r) != 0 ||
        kn_asm_byte_minmax(NULL, 16, &mn_g, &mx_g) != 0 ||
        kn_byte_minmax_scalar(buf, 0, &mn_r, &mx_r) != 0 ||
        kn_asm_byte_minmax(buf, 0, &mn_g, &mx_g) != 0 ||
        mn_r != 0x33u || mx_r != 0x44u || mn_g != 0x33u || mx_g != 0x44u) {
        mismatches++;
    }

    /* Random lengths 1..131, unaligned +1 offsets, extreme sentinels outside bounds. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 1; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (uint8_t)(0x10u + (rng_next() % 0xE0u));
            }
            buf[off] = 0x00u;
            buf[off + 1 + len] = 0xFFu;
            mn_r = mx_r = 0x5Au;
            mn_g = mx_g = 0x5Au;
            int rr = kn_byte_minmax_scalar(buf + off + 1, len, &mn_r, &mx_r);
            int rg = kn_asm_byte_minmax(buf + off + 1, len, &mn_g, &mx_g);
            if (rr != 1 || rg != 1 || mn_r != mn_g || mx_r != mx_g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL byte_minmax len=%zu off=%zu r=%d(%u,%u) g=%d(%u,%u)\n",
                            len, off, rr, mn_r, mx_r, rg, mn_g, mx_g);
                    printed++;
                }
                mismatches++;
            }
            /* Reverse sentinels. */
            buf[off] = 0xFFu;
            buf[off + 1 + len] = 0x00u;
            rg = kn_asm_byte_minmax(buf + off + 1, len, &mn_g, &mx_g);
            if (rg != 1 || mn_r != mn_g || mx_r != mx_g) {
                mismatches++;
            }
        }
    }

    /* NULL out_min, NULL out_max, both NULL, and aliased out_min == out_max. */
    for (size_t i = 0; i < 67; i++) {
        buf[1 + i] = (uint8_t)(20u + i * 2u);
    }
    buf[0] = 0x00u;
    buf[68] = 0xFFu;
    uint8_t tmp_mn = 0x99u, tmp_mx = 0x88u, alias_r = 0x77u, alias_g = 0x77u;
    if (kn_asm_byte_minmax(buf + 1, 67, &tmp_mn, NULL) != 1 || tmp_mn != 20u) mismatches++;
    if (kn_asm_byte_minmax(buf + 1, 67, NULL, &tmp_mx) != 1 || tmp_mx != 152u) mismatches++;
    if (kn_asm_byte_minmax(buf + 1, 67, NULL, NULL) != 1) mismatches++;
    int ra = kn_byte_minmax_scalar(buf + 1, 67, &alias_r, &alias_r);
    int ga = kn_asm_byte_minmax(buf + 1, 67, &alias_g, &alias_g);
    if (ra != 1 || ga != 1 || alias_r != alias_g) mismatches++;

    /* Single extreme byte at every position in 0..131 (unaligned +1). */
    memset(buf + 1, 0x7Fu, 132);
    buf[0] = 0x00u;
    buf[133] = 0xFFu;
    for (size_t pos = 0; pos <= 131; pos++) {
        buf[1 + pos] = 0x00u;
        mn_g = mx_g = 0x5Au;
        if (kn_asm_byte_minmax(buf + 1, 132, &mn_g, &mx_g) != 1 || mn_g != 0x00u || mx_g != 0x7Fu) {
            if (printed < 8) {
                fprintf(stderr, "FAIL byte_minmax min pos=%zu got=(%u,%u)\n", pos, mn_g, mx_g);
                printed++;
            }
            mismatches++;
        }
        buf[1 + pos] = 0xFFu;
        mn_g = mx_g = 0x5Au;
        if (kn_asm_byte_minmax(buf + 1, 132, &mn_g, &mx_g) != 1 || mn_g != 0x7Fu || mx_g != 0xFFu) {
            if (printed < 8) {
                fprintf(stderr, "FAIL byte_minmax max pos=%zu got=(%u,%u)\n", pos, mn_g, mx_g);
                printed++;
            }
            mismatches++;
        }
        buf[1 + pos] = 0x7Fu;
    }

    /* Full 0x00..0xFF byte value sweep (single-value buffers and full permutation). */
    for (int b = 0; b < 256; b++) {
        memset(buf + 1, (uint8_t)b, 73);
        buf[0] = (uint8_t)(b ^ 0xFF);
        buf[74] = (uint8_t)(b ^ 0xFF);
        if (kn_asm_byte_minmax(buf + 1, 73, &mn_g, &mx_g) != 1 ||
            mn_g != (uint8_t)b || mx_g != (uint8_t)b) {
            mismatches++;
        }
    }
    for (int i = 0; i < 256; i++) {
        buf[1 + i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
    }
    if (kn_asm_byte_minmax(buf + 1, 256, &mn_g, &mx_g) != 1 || mn_g != 0x00u || mx_g != 0xFFu) {
        mismatches++;
    }

    /* 64 KiB unaligned +1 with sentinels. */
    memset(buf + 1, 0x80u, 65536);
    buf[0] = 0x00u;
    buf[65537] = 0xFFu;
    if (kn_asm_byte_minmax(buf + 1, 65536, &mn_g, &mx_g) != 1 || mn_g != 0x80u || mx_g != 0x80u) {
        mismatches++;
    }
    buf[1 + 65535] = 0x03u;
    buf[1 + 40961] = 0xFCu;
    if (kn_asm_byte_minmax(buf + 1, 65536, &mn_g, &mx_g) != 1 || mn_g != 0x03u || mx_g != 0xFCu) {
        mismatches++;
    }

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_mem_is_zero(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_mem_is_zero_scalar(NULL, 0) != 1 ||
        kn_asm_mem_is_zero(NULL, 0) != 1 ||
        kn_mem_is_zero_scalar(NULL, 16) != 0 ||
        kn_asm_mem_is_zero(NULL, 16) != 0 ||
        kn_mem_is_zero_scalar(buf, 0) != 1 ||
        kn_asm_mem_is_zero(buf, 0) != 1) {
        mismatches++;
    }

    /* All-zero buffers across 0..131, unaligned +1 offsets, non-zero sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            memset(buf + off + 1, 0, len);
            buf[off] = 0xFFu;
            buf[off + 1 + len] = 0x01u;
            int r = kn_mem_is_zero_scalar(buf + off + 1, len);
            int g = kn_asm_mem_is_zero(buf + off + 1, len);
            if (r != 1 || g != 1) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL mem_is_zero all-zero len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single non-zero byte at every position across lengths 1..131 (unaligned +1). */
    for (size_t len = 1; len <= 131; len++) {
        memset(buf + 1, 0, len);
        buf[0] = 0xAAu;
        buf[1 + len] = 0x55u;
        for (size_t pos = 0; pos < len; pos++) {
            uint8_t val = (uint8_t)(1u + ((pos * 37u + len) % 255u));
            buf[1 + pos] = val;
            int r = kn_mem_is_zero_scalar(buf + 1, len);
            int g = kn_asm_mem_is_zero(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL mem_is_zero len=%zu pos=%zu val=0x%02x r=%d g=%d\n",
                            len, pos, val, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 0;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 0, len);
        buf[0] = 0xFFu;
        buf[1 + len] = 0xFFu;
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 17u) % len;
            buf[1 + pos] = (uint8_t)b;
            int exp = (b == 0) ? 1 : 0;
            int r = kn_mem_is_zero_scalar(buf + 1, len);
            int g = kn_asm_mem_is_zero(buf + 1, len);
            if (r != exp || g != exp) {
                mismatches++;
            }
            buf[1 + pos] = 0;
        }
    }

    /* 64 KiB unaligned +1: all-zero, early/mid/last non-zero. */
    memset(buf + 1, 0, 65536);
    buf[0] = 0x01u;
    buf[65537] = 0x80u;
    if (kn_asm_mem_is_zero(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = 0x01u;
    if (kn_asm_mem_is_zero(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = 0;
    buf[1 + 32768] = 0x80u;
    if (kn_asm_mem_is_zero(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 0;
    buf[1 + 65535] = 0x02u;
    if (kn_asm_mem_is_zero(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_digits(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_digits_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_digits(NULL, 0) != 0 ||
        kn_ascii_all_digits_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_digits(NULL, 16) != 0 ||
        kn_ascii_all_digits_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_digits(buf, 0) != 0) {
        mismatches++;
    }

    /* All-digit buffers across 0..131, unaligned +1 offsets, non-digit sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (char)('0' + (int)((i * 7u + len + off) % 10u));
            }
            buf[off] = '/';
            buf[off + 1 + len] = ':';
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_digits_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_digits(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_digits valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single non-digit byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {0x00u, '/', ':', 'A', 'a', ' ', 0x7Fu, 0x80u, 0xB0u, 0xFFu};
    for (size_t len = 1; len <= 131; len++) {
        memset(buf + 1, '5', len);
        buf[0] = 'X';
        buf[1 + len] = 'Y';
        for (size_t pos = 0; pos < len; pos++) {
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_digits_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_digits(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_digits len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '5';
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, '0', len);
        buf[0] = 0xFFu;
        buf[1 + len] = 0x00u;
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = (b >= '0' && b <= '9') ? 1 : 0;
            int r = kn_ascii_all_digits_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_digits(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_digits sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '9';
        }
    }

    /* 64 KiB unaligned +1: all-digit, early/mid/last non-digit. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)('0' + (int)(i % 10u));
    }
    buf[0] = ':';
    buf[65537] = '/';
    if (kn_asm_ascii_all_digits(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = '/';
    if (kn_asm_ascii_all_digits(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = '0';
    buf[1 + 32768] = ':';
    if (kn_asm_ascii_all_digits(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = '8';
    buf[1 + 65535] = 0x80u;
    if (kn_asm_ascii_all_digits(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_sum(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 16384;
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint32_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards. */
    if (kn_u32_sum_scalar(NULL, 0) != 0u ||
        kn_asm_u32_sum(NULL, 0) != 0u ||
        kn_u32_sum_scalar(NULL, 16) != 0u ||
        kn_asm_u32_sum(NULL, 16) != 0u ||
        kn_u32_sum_scalar((const uint32_t *)raw, 0) != 0u ||
        kn_asm_u32_sum((const uint32_t *)raw, 0) != 0u) {
        mismatches++;
    }

    /* Counts 0..33 across byte offsets 0..3 (incl. +1 unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 33; n++) {
            uint8_t *base = raw + boff + 4;
            uint32_t s_lo = 0xDEADBEEFu, s_hi = 0xCAFEBABEu;
            memcpy(base - 4, &s_lo, 4);
            memcpy(base + n * 4, &s_hi, 4);
            for (size_t i = 0; i < n; i++) {
                uint32_t v = (uint32_t)rng_next();
                memcpy(base + i * 4, &v, 4);
            }
            uint32_t r = kn_u32_sum_scalar((const uint32_t *)base, n);
            uint32_t g = kn_asm_u32_sum((const uint32_t *)base, n);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u32_sum n=%zu boff=%zu r=0x%08x g=0x%08x\n",
                            n, boff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* UINT32_MAX overflow wraparound and byte-pattern sweep. */
    for (size_t n = 1; n <= 33; n++) {
        uint8_t *base = raw + 1 + 4;
        uint32_t s_lo = 0x12345678u, s_hi = 0x87654321u;
        memcpy(base - 4, &s_lo, 4);
        memcpy(base + n * 4, &s_hi, 4);
        for (size_t i = 0; i < n; i++) {
            uint32_t v = (i & 1u) ? 0xFFFFFFFFu : 0x80000001u;
            memcpy(base + i * 4, &v, 4);
        }
        uint32_t r = kn_u32_sum_scalar((const uint32_t *)base, n);
        uint32_t g = kn_asm_u32_sum((const uint32_t *)base, n);
        if (r != g) {
            if (printed < 8) {
                fprintf(stderr, "FAIL u32_sum wrap n=%zu r=0x%08x g=0x%08x\n", n, r, g);
                printed++;
            }
            mismatches++;
        }
    }

    /* 0x00..0xFF byte pattern replicated across lanes + single UINT32_MAX. */
    for (int b = 0; b < 256; b++) {
        uint32_t v = (uint32_t)(unsigned char)b * 0x01010101u;
        memcpy(raw + 5 + (size_t)b * 4, &v, 4);
    }
    uint32_t r256 = kn_u32_sum_scalar((const uint32_t *)(raw + 5), 256);
    uint32_t g256 = kn_asm_u32_sum((const uint32_t *)(raw + 5), 256);
    if (r256 != g256) mismatches++;

    /* 64 KiB (16384 uint32_t) unaligned +1 with wraparound. */
    uint8_t *big = raw + 1 + 4;
    uint32_t s_lo = 0xFFFFFFFFu, s_hi = 0xFFFFFFFFu;
    memcpy(big - 4, &s_lo, 4);
    memcpy(big + max_n * 4, &s_hi, 4);
    for (size_t i = 0; i < max_n; i++) {
        uint32_t v = (uint32_t)rng_next();
        if ((i & 7u) == 0u) v = 0xFFFFFFFFu;
        memcpy(big + i * 4, &v, 4);
    }
    uint32_t rb = kn_u32_sum_scalar((const uint32_t *)big, max_n);
    uint32_t gb = kn_asm_u32_sum((const uint32_t *)big, max_n);
    if (rb != gb) mismatches++;

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_hex(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    static const char hex_chars[] = "0123456789abcdefABCDEF";
    const size_t nhex = sizeof(hex_chars) - 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_hex_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_hex(NULL, 0) != 0 ||
        kn_ascii_all_hex_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_hex(NULL, 16) != 0 ||
        kn_ascii_all_hex_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_hex(buf, 0) != 0) {
        mismatches++;
    }

    /* All-hex buffers across 0..131, unaligned +1 offsets, non-hex sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = hex_chars[(i * 7u + len + off) % nhex];
            }
            buf[off] = 'G';
            buf[off + 1 + len] = 'g';
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_hex_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_hex(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_hex valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single non-hex byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {
        0x00u, '/', ':', '@', 'G', '`', 'g', ' ', 0x20u, 0x7Fu, 0x80u, 0xB0u, 0xE1u, 0xFFu
    };
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = hex_chars[(i * 3u + len) % nhex];
        }
        buf[0] = 'z';
        buf[1 + len] = 'Z';
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_hex_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_hex(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_hex len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'A', len);
        buf[0] = 0xFFu;
        buf[1 + len] = 0x00u;
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'f') || (b >= 'A' && b <= 'F')) ? 1 : 0;
            int r = kn_ascii_all_hex_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_hex(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_hex sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'f';
        }
    }

    /* 64 KiB unaligned +1: all-hex, early/mid/last non-hex. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = hex_chars[i % nhex];
    }
    buf[0] = ':';
    buf[65537] = '@';
    if (kn_asm_ascii_all_hex(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = 'g';
    if (kn_asm_ascii_all_hex(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = '0';
    buf[1 + 32768] = 'G';
    if (kn_asm_ascii_all_hex(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 'F';
    buf[1 + 65535] = 0x80u;
    if (kn_asm_ascii_all_hex(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_minmax(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 16384;
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint32_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards leave outputs untouched. */
    uint32_t mn = 0x11223344u, mx = 0x55667788u;
    if (kn_u32_minmax_scalar(NULL, 0, &mn, &mx) != 0 ||
        kn_asm_u32_minmax(NULL, 0, &mn, &mx) != 0 ||
        kn_u32_minmax_scalar(NULL, 16, &mn, &mx) != 0 ||
        kn_asm_u32_minmax(NULL, 16, &mn, &mx) != 0 ||
        kn_u32_minmax_scalar((const uint32_t *)raw, 0, &mn, &mx) != 0 ||
        kn_asm_u32_minmax((const uint32_t *)raw, 0, &mn, &mx) != 0 ||
        mn != 0x11223344u || mx != 0x55667788u) {
        mismatches++;
    }

    /* Counts 0..33 across byte offsets 0..3 (incl. +1 unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 33; n++) {
            uint8_t *base = raw + boff + 4;
            uint32_t s_lo = 0x00000000u, s_hi = 0xFFFFFFFFu;
            memcpy(base - 4, &s_lo, 4);
            memcpy(base + n * 4, &s_hi, 4);
            for (size_t i = 0; i < n; i++) {
                uint32_t v = 0x10000000u + (uint32_t)(rng_next() & 0x7FFFFFFFu);
                memcpy(base + i * 4, &v, 4);
            }
            uint32_t rmn = 0xAAAAAAAAu, rmx = 0xBBBBBBBBu;
            uint32_t gmn = 0xAAAAAAAAu, gmx = 0xBBBBBBBBu;
            int r = kn_u32_minmax_scalar((const uint32_t *)base, n, &rmn, &rmx);
            int g = kn_asm_u32_minmax((const uint32_t *)base, n, &gmn, &gmx);
            if (r != g || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u32_minmax n=%zu boff=%zu r=%d(%08x,%08x) g=%d(%08x,%08x)\n",
                            n, boff, r, rmn, rmx, g, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            if (n > 0) {
                uint32_t only = 0;
                if (kn_asm_u32_minmax((const uint32_t *)base, n, &only, NULL) != 1 || only != rmn) mismatches++;
                only = 0;
                if (kn_asm_u32_minmax((const uint32_t *)base, n, NULL, &only) != 1 || only != rmx) mismatches++;
                if (kn_asm_u32_minmax((const uint32_t *)base, n, NULL, NULL) != 1) mismatches++;
                /* out_min == out_max writes max last, matching scalar. */
                uint32_t rsame = 0, gsame = 0;
                kn_u32_minmax_scalar((const uint32_t *)base, n, &rsame, &rsame);
                kn_asm_u32_minmax((const uint32_t *)base, n, &gsame, &gsame);
                if (rsame != gsame || gsame != rmx) mismatches++;
            }
        }
    }

    /* 0 / UINT32_MAX / 0x7FFFFFFF / 0x80000000 boundaries at every position. */
    const uint32_t extremes[4] = {0x00000000u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
    for (size_t n = 1; n <= 33; n++) {
        uint8_t *base = raw + 1 + 4;
        uint32_t s_lo = 0xFFFFFFFFu, s_hi = 0x00000000u;
        memcpy(base - 4, &s_lo, 4);
        memcpy(base + n * 4, &s_hi, 4);
        for (size_t i = 0; i < n; i++) {
            uint32_t mid = 0x55555555u;
            memcpy(base + i * 4, &mid, 4);
        }
        for (size_t pos = 0; pos < n; pos++) {
            uint32_t ev = extremes[(pos + n) & 3u];
            memcpy(base + pos * 4, &ev, 4);
            uint32_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
            int r = kn_u32_minmax_scalar((const uint32_t *)base, n, &rmn, &rmx);
            int g = kn_asm_u32_minmax((const uint32_t *)base, n, &gmn, &gmx);
            if (r != 1 || g != 1 || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u32_minmax extreme n=%zu pos=%zu ev=%08x r=(%08x,%08x) g=(%08x,%08x)\n",
                            n, pos, ev, rmn, rmx, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            uint32_t mid = 0x55555555u;
            memcpy(base + pos * 4, &mid, 4);
        }
    }

    /* 64 KiB (16384 uint32_t) unaligned +1 with extremes at start/mid/end. */
    uint8_t *big = raw + 1 + 4;
    uint32_t s_lo = 0x00000000u, s_hi = 0xFFFFFFFFu;
    memcpy(big - 4, &s_lo, 4);
    memcpy(big + max_n * 4, &s_hi, 4);
    for (size_t i = 0; i < max_n; i++) {
        uint32_t v = 0x01000000u + (uint32_t)(rng_next() & 0xFDFFFFFFu);
        memcpy(big + i * 4, &v, 4);
    }
    uint32_t v0 = 0x00000000u, vmax = 0xFFFFFFFFu;
    memcpy(big + 0 * 4, &v0, 4);
    memcpy(big + (max_n - 1) * 4, &vmax, 4);
    uint32_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
    if (kn_u32_minmax_scalar((const uint32_t *)big, max_n, &rmn, &rmx) != 1 ||
        kn_asm_u32_minmax((const uint32_t *)big, max_n, &gmn, &gmx) != 1 ||
        rmn != gmn || rmx != gmx || gmn != 0u || gmx != 0xFFFFFFFFu) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_printable(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_printable_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_printable(NULL, 0) != 0 ||
        kn_ascii_all_printable_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_printable(NULL, 16) != 0 ||
        kn_ascii_all_printable_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_printable(buf, 0) != 0) {
        mismatches++;
    }

    /* Valid printable ASCII across 0..131, unaligned offsets 0..3, non-printable sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (char)(0x20u + (unsigned int)((i * 7u + len + off) % 95u));
            }
            buf[off] = 0x1Fu;
            buf[off + 1 + len] = 0x7Fu;
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_printable_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_printable(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_printable valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single non-printable byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {
        0x00u, 0x09u, 0x0Au, 0x0Du, 0x1Fu, 0x7Fu, 0x80u, 0xA0u, 0xDEu, 0xFFu
    };
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (char)(0x20u + (unsigned int)((i * 11u + len) % 95u));
        }
        buf[0] = 0x00u;
        buf[1 + len] = (char)0xFFu;
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_printable_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_printable(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_printable len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, ' ', len);
        buf[0] = 0x7Fu;
        buf[1 + len] = 0x1Fu;
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = (b >= 0x20 && b <= 0x7E) ? 1 : 0;
            int r = kn_ascii_all_printable_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_printable(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_printable sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '~';
        }
    }

    /* 64 KiB unaligned +1: all-printable, early/mid/last non-printable. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)(0x20u + (unsigned int)(i % 95u));
    }
    buf[0] = 0x1Fu;
    buf[65537] = 0x7Fu;
    if (kn_asm_ascii_all_printable(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = 0x1Fu;
    if (kn_asm_ascii_all_printable(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = ' ';
    buf[1 + 32768] = 0x7Fu;
    if (kn_asm_ascii_all_printable(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = '~';
    buf[1 + 65535] = (char)0x80u;
    if (kn_asm_ascii_all_printable(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_eq_count(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 16384;
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint32_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards. */
    if (kn_u32_eq_count_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_u32_eq_count(NULL, 0, 0u) != 0u ||
        kn_u32_eq_count_scalar(NULL, 16, 0x12345678u) != 0u ||
        kn_asm_u32_eq_count(NULL, 16, 0x12345678u) != 0u ||
        kn_u32_eq_count_scalar((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u ||
        kn_asm_u32_eq_count((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u) {
        mismatches++;
    }

    const uint32_t needles[] = {0x00000000u, 0xFFFFFFFFu, 0x80000000u, 0x12345678u};
    const size_t nneedles = sizeof(needles) / sizeof(needles[0]);

    /* Counts 0..33 across byte offsets 0..3 (incl. +1 unaligned) with matching sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 33; n++) {
            uint32_t needle = needles[(n + boff) % nneedles];
            uint8_t *base = raw + boff + 4;
            memcpy(base - 4, &needle, 4);
            memcpy(base + n * 4, &needle, 4);
            for (size_t i = 0; i < n; i++) {
                uint32_t v = ((i + n + boff) % 3u == 0u) ? needle : (needle ^ 0x00010001u ^ (uint32_t)i);
                memcpy(base + i * 4, &v, 4);
            }
            size_t r = kn_u32_eq_count_scalar((const uint32_t *)base, n, needle);
            size_t g = kn_asm_u32_eq_count((const uint32_t *)base, n, needle);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u32_eq_count n=%zu boff=%zu needle=%08x r=%zu g=%zu\n",
                            n, boff, needle, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single match at every position + all-match + zero-match across 1..33 (+1 unaligned). */
    for (size_t n = 1; n <= 33; n++) {
        uint32_t needle = 0xCAFEBABEu;
        uint32_t other = 0xCAFEBABFu;
        uint8_t *base = raw + 1 + 4;
        memcpy(base - 4, &needle, 4);
        memcpy(base + n * 4, &needle, 4);

        for (size_t i = 0; i < n; i++) memcpy(base + i * 4, &other, 4);
        if (kn_asm_u32_eq_count((const uint32_t *)base, n, needle) != 0u) mismatches++;

        for (size_t pos = 0; pos < n; pos++) {
            memcpy(base + pos * 4, &needle, 4);
            size_t r = kn_u32_eq_count_scalar((const uint32_t *)base, n, needle);
            size_t g = kn_asm_u32_eq_count((const uint32_t *)base, n, needle);
            if (r != 1u || g != 1u) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u32_eq_count single n=%zu pos=%zu r=%zu g=%zu\n",
                            n, pos, r, g);
                    printed++;
                }
                mismatches++;
            }
            memcpy(base + pos * 4, &other, 4);
        }

        for (size_t i = 0; i < n; i++) memcpy(base + i * 4, &needle, 4);
        if (kn_asm_u32_eq_count((const uint32_t *)base, n, needle) != n) mismatches++;
    }

    /* 0x00..0xFF byte pattern check (single-byte diff must not match). */
    for (int b = 0; b < 256; b++) {
        uint32_t v = (uint32_t)(unsigned char)b * 0x01010101u;
        memcpy(raw + 5 + (size_t)b * 4, &v, 4);
    }
    for (int b = 0; b < 256; b++) {
        uint32_t needle = (uint32_t)(unsigned char)b * 0x01010101u;
        if (kn_asm_u32_eq_count((const uint32_t *)(raw + 5), 256, needle) != 1u) mismatches++;
    }

    /* 64 KiB (16384 uint32_t) unaligned +1 with 0 and UINT32_MAX matches. */
    uint8_t *big = raw + 1 + 4;
    uint32_t n0 = 0u, nmax = 0xFFFFFFFFu;
    memcpy(big - 4, &nmax, 4);
    memcpy(big + max_n * 4, &nmax, 4);
    for (size_t i = 0; i < max_n; i++) {
        uint32_t v = (i % 13u == 0u) ? nmax : ((i % 17u == 0u) ? n0 : (uint32_t)(i * 2654435761u + 3u));
        memcpy(big + i * 4, &v, 4);
    }
    if (kn_asm_u32_eq_count((const uint32_t *)big, max_n, nmax) !=
        kn_u32_eq_count_scalar((const uint32_t *)big, max_n, nmax)) {
        mismatches++;
    }
    if (kn_asm_u32_eq_count((const uint32_t *)big, max_n, n0) !=
        kn_u32_eq_count_scalar((const uint32_t *)big, max_n, n0)) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_alpha(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_alpha_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_alpha(NULL, 0) != 0 ||
        kn_ascii_all_alpha_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_alpha(NULL, 16) != 0 ||
        kn_ascii_all_alpha_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_alpha(buf, 0) != 0) {
        mismatches++;
    }

    /* Valid mixed-case ASCII letters across 0..131, unaligned offsets 0..3, non-alpha sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                uint32_t k = (uint32_t)((i * 7u + len + off) % 52u);
                buf[off + 1 + i] = (char)(k < 26u ? ('A' + k) : ('a' + (k - 26u)));
            }
            buf[off] = '@';
            buf[off + 1 + len] = '[';
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_alpha_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_alpha(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_alpha valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single non-alpha byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {
        0x00u, 0x20u, '0', '9', '@', '[', '`', '{', 0x7Fu, 0x80u, 0xC1u, 0xE1u, 0xFFu
    };
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            uint32_t k = (uint32_t)((i * 11u + len) % 52u);
            buf[1 + i] = (char)(k < 26u ? ('A' + k) : ('a' + (k - 26u)));
        }
        buf[0] = 0x00u;
        buf[1 + len] = (char)0xFFu;
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_alpha_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_alpha(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_alpha len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'A', len);
        buf[0] = '`';
        buf[1 + len] = '{';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')) ? 1 : 0;
            int r = kn_ascii_all_alpha_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_alpha(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_alpha sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'z';
        }
    }

    /* 64 KiB unaligned +1: all-alpha, early/mid/last non-alpha. */
    for (size_t i = 0; i < 65536; i++) {
        uint32_t k = (uint32_t)(i % 52u);
        buf[1 + i] = (char)(k < 26u ? ('A' + k) : ('a' + (k - 26u)));
    }
    buf[0] = '0';
    buf[65537] = '{';
    if (kn_asm_ascii_all_alpha(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = '@';
    if (kn_asm_ascii_all_alpha(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = 'a';
    buf[1 + 32768] = '[';
    if (kn_asm_ascii_all_alpha(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 'Z';
    buf[1 + 65535] = (char)0xE1u;
    if (kn_asm_ascii_all_alpha(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_upper(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_upper_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_upper(NULL, 0) != 0 ||
        kn_ascii_all_upper_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_upper(NULL, 16) != 0 ||
        kn_ascii_all_upper_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_upper(buf, 0) != 0) {
        mismatches++;
    }

    /* Valid uppercase ASCII letters across 0..131, unaligned offsets 0..3, invalid sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (char)('A' + (unsigned int)((i * 7u + len + off) % 26u));
            }
            buf[off] = '@';
            buf[off + 1 + len] = '[';
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_upper_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_upper(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_upper valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single invalid byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {
        0x00u, 0x20u, '0', '9', '@', '[', '`', 'a', 'z', '{', 0x7Fu, 0x80u, 0xC1u, 0xE1u, 0xFFu
    };
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (char)('A' + (unsigned int)((i * 11u + len) % 26u));
        }
        buf[0] = 'a';
        buf[1 + len] = 'z';
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_upper_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_upper(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_upper len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'A', len);
        buf[0] = '@';
        buf[1 + len] = '[';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = (b >= 'A' && b <= 'Z') ? 1 : 0;
            int r = kn_ascii_all_upper_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_upper(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_upper sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'Z';
        }
    }

    /* 64 KiB unaligned +1: all-upper, early/mid/last invalid. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)('A' + (unsigned int)(i % 26u));
    }
    buf[0] = 'a';
    buf[65537] = '[';
    if (kn_asm_ascii_all_upper(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = '@';
    if (kn_asm_ascii_all_upper(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = 'A';
    buf[1 + 32768] = 'a';
    if (kn_asm_ascii_all_upper(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 'Z';
    buf[1 + 65535] = (char)0xC1u;
    if (kn_asm_ascii_all_upper(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_lower(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL / len == 0 guards. */
    if (kn_ascii_all_lower_scalar(NULL, 0) != 0 ||
        kn_asm_ascii_all_lower(NULL, 0) != 0 ||
        kn_ascii_all_lower_scalar(NULL, 16) != 0 ||
        kn_asm_ascii_all_lower(NULL, 16) != 0 ||
        kn_ascii_all_lower_scalar(buf, 0) != 0 ||
        kn_asm_ascii_all_lower(buf, 0) != 0) {
        mismatches++;
    }

    /* Valid lowercase ASCII letters across 0..131, unaligned offsets 0..3, invalid sentinels. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (char)('a' + (unsigned int)((i * 7u + len + off) % 26u));
            }
            buf[off] = '`';
            buf[off + 1 + len] = '{';
            int exp = (len > 0) ? 1 : 0;
            int r = kn_ascii_all_lower_scalar(buf + off + 1, len);
            int g = kn_asm_ascii_all_lower(buf + off + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_lower valid len=%zu off=%zu r=%d g=%d\n",
                            len, off, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single invalid byte at every position across lengths 1..131 (unaligned +1). */
    const unsigned char bad_chars[] = {
        0x00u, 0x20u, '0', '9', '@', 'A', 'Z', '[', '`', '{', 0x7Fu, 0x80u, 0xC1u, 0xE1u, 0xFFu
    };
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (char)('a' + (unsigned int)((i * 11u + len) % 26u));
        }
        buf[0] = 'A';
        buf[1 + len] = 'Z';
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % (sizeof(bad_chars) / sizeof(bad_chars[0]))];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_lower_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_lower(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_lower len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'a', len);
        buf[0] = '`';
        buf[1 + len] = '{';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = (b >= 'a' && b <= 'z') ? 1 : 0;
            int r = kn_ascii_all_lower_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_lower(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_lower sweep len=%zu b=0x%02x r=%d g=%d\n",
                            len, b, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = 'z';
        }
    }

    /* 64 KiB unaligned +1: all-lower, early/mid/last invalid. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)('a' + (unsigned int)(i % 26u));
    }
    buf[0] = 'A';
    buf[65537] = '{';
    if (kn_asm_ascii_all_lower(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = '`';
    if (kn_asm_ascii_all_lower(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = 'a';
    buf[1 + 32768] = 'A';
    if (kn_asm_ascii_all_lower(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 'z';
    buf[1 + 65535] = (char)0xE1u;
    if (kn_asm_ascii_all_lower(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_replace(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    uint8_t *src = (uint8_t *)malloc(cap);
    uint8_t *ref = (uint8_t *)malloc(cap);
    uint8_t *got = (uint8_t *)malloc(cap);
    if (!src || !ref || !got) {
        free(src);
        free(ref);
        free(got);
        return 1;
    }

    for (size_t i = 0; i < cap; i++) {
        src[i] = (uint8_t)(rng_next() & 0xFFu);
    }

    /* NULL / len == 0 guards. */
    kn_asm_byte_replace(NULL, src, 16, 'a', 'b');
    kn_asm_byte_replace(got, NULL, 16, 'a', 'b');
    got[0] = 0x5Au;
    kn_asm_byte_replace(got, src, 0, 0x5Au, 0xA5u);
    if (got[0] != 0x5Au) mismatches++;

    /* Lengths 0..131 across unaligned src/dst offsets with sentinels. */
    const uint8_t from_vals[] = {0x00u, 0x20u, 'a', 0x7Fu, 0x80u, 0xFFu};
    const uint8_t to_vals[] = {0xFFu, '_', 'Z', 0x00u, 0x7Eu, 0x42u};
    for (size_t len = 0; len <= 131; len++) {
        size_t soff = (len & 3u) + 1;
        size_t doff = ((len * 3u) & 3u) + 1;
        uint8_t f = from_vals[len % (sizeof(from_vals) / sizeof(from_vals[0]))];
        uint8_t t = to_vals[len % (sizeof(to_vals) / sizeof(to_vals[0]))];
        /* Guarantee hits and misses exist. */
        for (size_t i = 0; i < len; i++) {
            src[soff + i] = ((i + len) % 5u == 0u) ? f : (uint8_t)((i * 19u + 3u) & 0xFFu);
        }
        src[soff - 1] = f;
        src[soff + len] = f;
        memset(ref + doff - 1, 0xCC, len + 2);
        memset(got + doff - 1, 0xCC, len + 2);
        kn_byte_replace_scalar(ref + doff, src + soff, len, f, t);
        kn_asm_byte_replace(got + doff, src + soff, len, f, t);
        if (got[doff - 1] != 0xCC || got[doff + len] != 0xCC ||
            memcmp(ref + doff, got + doff, len) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL byte_replace oop len=%zu soff=%zu doff=%zu f=0x%02x t=0x%02x\n",
                        len, soff, doff, f, t);
                printed++;
            }
            mismatches++;
        }

        /* In-place dst == src aliasing. */
        memcpy(ref + doff, src + soff, len);
        memcpy(got + doff, src + soff, len);
        ref[doff - 1] = got[doff - 1] = f;
        ref[doff + len] = got[doff + len] = f;
        kn_byte_replace_scalar(ref + doff, ref + doff, len, f, t);
        kn_asm_byte_replace(got + doff, got + doff, len, f, t);
        if (got[doff - 1] != f || got[doff + len] != f ||
            memcmp(ref + doff, got + doff, len) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL byte_replace inplace len=%zu doff=%zu f=0x%02x t=0x%02x\n",
                        len, doff, f, t);
                printed++;
            }
            mismatches++;
        }
    }

    /* Full 0x00..0xFF sweep for from/to across lengths 1, 15, 16, 17, 31, 32, 33, 65. */
    const size_t sweep_lens[] = {1, 15, 16, 17, 31, 32, 33, 65};
    for (int b = 0; b < 256; b++) {
        src[1 + (size_t)b] = (uint8_t)b;
    }
    for (size_t li = 0; li < sizeof(sweep_lens) / sizeof(sweep_lens[0]); li++) {
        size_t len = sweep_lens[li];
        for (int b = 0; b < 256; b++) {
            uint8_t f = (uint8_t)b;
            uint8_t t = (uint8_t)(255 - b);
            size_t start = ((size_t)b * 7u) % (256u - len);
            memset(ref, 0xA5, len + 2);
            memset(got, 0xA5, len + 2);
            kn_byte_replace_scalar(ref + 1, src + 1 + start, len, f, t);
            kn_asm_byte_replace(got + 1, src + 1 + start, len, f, t);
            if (got[0] != 0xA5 || got[len + 1] != 0xA5 ||
                memcmp(ref + 1, got + 1, len) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL byte_replace sweep len=%zu f=0x%02x t=0x%02x\n",
                            len, f, t);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* from == to (out-of-place copy and in-place no-op). */
    for (size_t i = 0; i < 131; i++) {
        src[1 + i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
    }
    memset(got, 0xEE, 133);
    kn_asm_byte_replace(got + 1, src + 1, 131, 0x42u, 0x42u);
    if (got[0] != 0xEE || got[132] != 0xEE || memcmp(src + 1, got + 1, 131) != 0) mismatches++;
    memcpy(ref + 1, src + 1, 131);
    kn_asm_byte_replace(got + 1, got + 1, 131, 0x42u, 0x42u);
    if (memcmp(ref + 1, got + 1, 131) != 0) mismatches++;

    /* 64 KiB unaligned +1 out-of-place and in-place. */
    for (size_t i = 0; i < 65536; i++) {
        src[1 + i] = (i % 7u == 0u) ? 0x20u : (uint8_t)((i * 29u + 5u) & 0xFFu);
    }
    ref[0] = got[0] = 0xAAu;
    ref[65537] = got[65537] = 0x55u;
    kn_byte_replace_scalar(ref + 1, src + 1, 65536, 0x20u, '_');
    kn_asm_byte_replace(got + 1, src + 1, 65536, 0x20u, '_');
    if (got[0] != 0xAAu || got[65537] != 0x55u || memcmp(ref + 1, got + 1, 65536) != 0) mismatches++;
    kn_byte_replace_scalar(ref + 1, ref + 1, 65536, '_', 0xFFu);
    kn_asm_byte_replace(got + 1, got + 1, 65536, '_', 0xFFu);
    if (got[0] != 0xAAu || got[65537] != 0x55u || memcmp(ref + 1, got + 1, 65536) != 0) mismatches++;

    free(src);
    free(ref);
    free(got);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_all_alnum(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL and len == 0 guards. */
    if (kn_ascii_all_alnum_scalar(NULL, 0) != 0 || kn_asm_ascii_all_alnum(NULL, 0) != 0) mismatches++;
    if (kn_ascii_all_alnum_scalar(NULL, 16) != 0 || kn_asm_ascii_all_alnum(NULL, 16) != 0) mismatches++;
    buf[0] = 'a';
    if (kn_ascii_all_alnum_scalar(buf, 0) != 0 || kn_asm_ascii_all_alnum(buf, 0) != 0) mismatches++;

    /* Lengths 1..131 unaligned +1 with non-alnum sentinels and single non-alnum at every position. */
    const unsigned char bad_chars[] = {
        0x00u, 0x09u, 0x20u, '/', ':', '@', '[', '_', '`', '{', 0x7Fu, 0x80u, 0xC1u, 0xFFu
    };
    const size_t nbad = sizeof(bad_chars) / sizeof(bad_chars[0]);
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            uint32_t k = (uint32_t)((i + len) % 62u);
            buf[1 + i] = (char)(k < 10u ? ('0' + k) : (k < 36u ? ('A' + (k - 10u)) : ('a' + (k - 36u))));
        }
        buf[0] = '/';
        buf[1 + len] = ':';
        int r_ok = kn_ascii_all_alnum_scalar(buf + 1, len);
        int g_ok = kn_asm_ascii_all_alnum(buf + 1, len);
        if (r_ok != 1 || g_ok != 1) {
            if (printed < 8) {
                fprintf(stderr, "FAIL ascii_all_alnum valid len=%zu r=%d g=%d\n", len, r_ok, g_ok);
                printed++;
            }
            mismatches++;
        }
        buf[0] = 0x00u;
        buf[1 + len] = (char)0xFFu;
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char bc = bad_chars[(pos + len) % nbad];
            buf[1 + pos] = (char)bc;
            int r = kn_ascii_all_alnum_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_alnum(buf + 1, len);
            if (r != 0 || g != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_alnum len=%zu pos=%zu byte=0x%02x r=%d g=%d\n",
                            len, pos, bc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, 'A', len);
        buf[0] = '@';
        buf[1 + len] = '[';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int exp = ((b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')) ? 1 : 0;
            int r = kn_ascii_all_alnum_scalar(buf + 1, len);
            int g = kn_asm_ascii_all_alnum(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_all_alnum sweep len=%zu b=0x%02x exp=%d r=%d g=%d\n",
                            len, b, exp, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '9';
        }
    }

    /* 64 KiB unaligned +1: all-alnum, early/mid/last non-alnum. */
    for (size_t i = 0; i < 65536; i++) {
        uint32_t k = (uint32_t)(i % 62u);
        buf[1 + i] = (char)(k < 10u ? ('0' + k) : (k < 36u ? ('A' + (k - 10u)) : ('a' + (k - 36u))));
    }
    buf[0] = '_';
    buf[65537] = '{';
    if (kn_asm_ascii_all_alnum(buf + 1, 65536) != 1) mismatches++;
    buf[1 + 0] = '/';
    if (kn_asm_ascii_all_alnum(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = '0';
    buf[1 + 32768] = ':';
    if (kn_asm_ascii_all_alnum(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 32768] = 'z';
    buf[1 + 65535] = (char)0xE1u;
    if (kn_asm_ascii_all_alnum(buf + 1, 65536) != 0) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_trim_left(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL and len == 0 guards. */
    if (kn_ascii_trim_left_scalar(NULL, 0) != 0 || kn_asm_ascii_trim_left(NULL, 0) != 0) mismatches++;
    if (kn_ascii_trim_left_scalar(NULL, 16) != 0 || kn_asm_ascii_trim_left(NULL, 16) != 0) mismatches++;
    buf[0] = ' ';
    if (kn_ascii_trim_left_scalar(buf, 0) != 0 || kn_asm_ascii_trim_left(buf, 0) != 0) mismatches++;

    /* Lengths 1..131 unaligned +1 with non-WS sentinels and single non-WS at every position. */
    const unsigned char ws_chars[4] = {' ', '\t', '\n', '\r'};
    const unsigned char stop_chars[] = {
        0x00u, 0x08u, 0x0Bu, 0x0Cu, 0x0Eu, 0x10u, 0x19u, 0x1Au, 0x1Du, 0x1Fu,
        '!', '0', 'A', 'a', 0x7Fu, 0x80u, 0x89u, 0x8Au, 0x8Du, 0xA0u, 0xFFu
    };
    const size_t nstop = sizeof(stop_chars) / sizeof(stop_chars[0]);
    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (char)ws_chars[(i + len) & 3u];
        }
        buf[0] = 'X';
        buf[1 + len] = 'Y';
        size_t r_all = kn_ascii_trim_left_scalar(buf + 1, len);
        size_t g_all = kn_asm_ascii_trim_left(buf + 1, len);
        if (r_all != len || g_all != len) {
            if (printed < 8) {
                fprintf(stderr, "FAIL ascii_trim_left all-ws len=%zu r=%zu g=%zu\n", len, r_all, g_all);
                printed++;
            }
            mismatches++;
        }
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char sc = stop_chars[(pos + len) % nstop];
            buf[1 + pos] = (char)sc;
            size_t r = kn_ascii_trim_left_scalar(buf + 1, len);
            size_t g = kn_asm_ascii_trim_left(buf + 1, len);
            if (r != pos || g != pos) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_trim_left len=%zu pos=%zu byte=0x%02x r=%zu g=%zu\n",
                            len, pos, sc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, ' ', len);
        buf[0] = '#';
        buf[1 + len] = '#';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int is_ws = (b == ' ' || b == '\t' || b == '\n' || b == '\r');
            size_t exp = is_ws ? len : pos;
            size_t r = kn_ascii_trim_left_scalar(buf + 1, len);
            size_t g = kn_asm_ascii_trim_left(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_trim_left sweep len=%zu b=0x%02x exp=%zu r=%zu g=%zu\n",
                            len, b, exp, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '\t';
        }
    }

    /* 64 KiB unaligned +1: all-ws, early/mid/last non-ws. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)ws_chars[i & 3u];
    }
    buf[0] = 'Z';
    buf[65537] = 'Z';
    if (kn_asm_ascii_trim_left(buf + 1, 65536) != 65536) mismatches++;
    buf[1 + 0] = '!';
    if (kn_asm_ascii_trim_left(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 0] = '\n';
    buf[1 + 32768] = 0x0Cu;
    if (kn_asm_ascii_trim_left(buf + 1, 65536) != 32768) mismatches++;
    buf[1 + 32768] = '\r';
    buf[1 + 65535] = (char)0xA0u;
    if (kn_asm_ascii_trim_left(buf + 1, 65536) != 65535) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_ascii_trim_right(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t cap = 65536 + 64;
    char *buf = (char *)malloc(cap);
    if (!buf) return 1;

    /* NULL and len == 0 guards. */
    if (kn_ascii_trim_right_scalar(NULL, 0) != 0 || kn_asm_ascii_trim_right(NULL, 0) != 0) mismatches++;
    if (kn_ascii_trim_right_scalar(NULL, 16) != 0 || kn_asm_ascii_trim_right(NULL, 16) != 0) mismatches++;
    buf[0] = ' ';
    if (kn_ascii_trim_right_scalar(buf, 0) != 0 || kn_asm_ascii_trim_right(buf, 0) != 0) mismatches++;

    /* Lengths 0..131 unaligned +1 with non-WS sentinels and single non-WS at every position. */
    const unsigned char ws_chars[4] = {' ', '\t', '\n', '\r'};
    const unsigned char stop_chars[] = {
        0x00u, 0x08u, 0x0Bu, 0x0Cu, 0x0Eu, 0x10u, 0x19u, 0x1Au, 0x1Du, 0x1Fu,
        '!', '0', 'A', 'a', 0x7Fu, 0x80u, 0x89u, 0x8Au, 0x8Du, 0xA0u, 0xFFu
    };
    const size_t nstop = sizeof(stop_chars) / sizeof(stop_chars[0]);
    for (size_t off = 0; off < 4; off++) {
        for (size_t len = 0; len <= 131; len++) {
            for (size_t i = 0; i < len; i++) {
                buf[off + 1 + i] = (char)ws_chars[(i + len + off) & 3u];
            }
            buf[off] = 'X';
            buf[off + 1 + len] = 'Y';
            size_t r_all = kn_ascii_trim_right_scalar(buf + off + 1, len);
            size_t g_all = kn_asm_ascii_trim_right(buf + off + 1, len);
            if (r_all != 0 || g_all != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_trim_right all-ws off=%zu len=%zu r=%zu g=%zu\n",
                            off, len, r_all, g_all);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    for (size_t len = 1; len <= 131; len++) {
        for (size_t i = 0; i < len; i++) {
            buf[1 + i] = (char)ws_chars[(i + len) & 3u];
        }
        buf[0] = 'X';
        buf[1 + len] = 'Y';
        for (size_t pos = 0; pos < len; pos++) {
            char orig = buf[1 + pos];
            unsigned char sc = stop_chars[(pos + len) % nstop];
            buf[1 + pos] = (char)sc;
            size_t r = kn_ascii_trim_right_scalar(buf + 1, len);
            size_t g = kn_asm_ascii_trim_right(buf + 1, len);
            if (r != pos + 1 || g != pos + 1) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_trim_right len=%zu pos=%zu byte=0x%02x r=%zu g=%zu\n",
                            len, pos, sc, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = orig;
        }
    }

    /* Full 0x00..0xFF byte value sweep across representative lengths. */
    const size_t test_lens[] = {1, 15, 16, 17, 31, 32, 33, 47, 48, 49, 64, 65, 131};
    for (size_t li = 0; li < sizeof(test_lens) / sizeof(test_lens[0]); li++) {
        size_t len = test_lens[li];
        memset(buf + 1, ' ', len);
        buf[0] = '#';
        buf[1 + len] = '#';
        for (int b = 0; b < 256; b++) {
            size_t pos = ((size_t)b * 13u) % len;
            buf[1 + pos] = (char)(unsigned char)b;
            int is_ws = (b == ' ' || b == '\t' || b == '\n' || b == '\r');
            size_t exp = is_ws ? 0 : (pos + 1);
            size_t r = kn_ascii_trim_right_scalar(buf + 1, len);
            size_t g = kn_asm_ascii_trim_right(buf + 1, len);
            if (r != exp || g != exp) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL ascii_trim_right sweep len=%zu b=0x%02x exp=%zu r=%zu g=%zu\n",
                            len, b, exp, r, g);
                    printed++;
                }
                mismatches++;
            }
            buf[1 + pos] = '\t';
        }
    }

    /* 64 KiB unaligned +1: all-ws, last/mid/first non-ws. */
    for (size_t i = 0; i < 65536; i++) {
        buf[1 + i] = (char)ws_chars[i & 3u];
    }
    buf[0] = 'Z';
    buf[65537] = 'Z';
    if (kn_asm_ascii_trim_right(buf + 1, 65536) != 0) mismatches++;
    buf[1 + 65535] = (char)0xA0u;
    if (kn_asm_ascii_trim_right(buf + 1, 65536) != 65536) mismatches++;
    buf[1 + 65535] = '\r';
    buf[1 + 32768] = 0x0Cu;
    if (kn_asm_ascii_trim_right(buf + 1, 65536) != 32769) mismatches++;
    buf[1 + 32768] = '\n';
    buf[1 + 0] = '!';
    if (kn_asm_ascii_trim_right(buf + 1, 65536) != 1) mismatches++;

    free(buf);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_minmax(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 32768; /* 64 KiB of uint16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint16_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards leave outputs untouched. */
    uint16_t mn = 0x1234u, mx = 0x5678u;
    if (kn_u16_minmax_scalar(NULL, 0, &mn, &mx) != 0 ||
        kn_asm_u16_minmax(NULL, 0, &mn, &mx) != 0 ||
        kn_u16_minmax_scalar(NULL, 16, &mn, &mx) != 0 ||
        kn_asm_u16_minmax(NULL, 16, &mn, &mx) != 0 ||
        kn_u16_minmax_scalar((const uint16_t *)raw, 0, &mn, &mx) != 0 ||
        kn_asm_u16_minmax((const uint16_t *)raw, 0, &mn, &mx) != 0 ||
        mn != 0x1234u || mx != 0x5678u) {
        mismatches++;
    }

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            uint16_t s_lo = 0x0000u, s_hi = 0xFFFFu;
            memcpy(base - 2, &s_lo, 2);
            memcpy(base + n * 2, &s_hi, 2);
            for (size_t i = 0; i < n; i++) {
                uint16_t v = (uint16_t)(0x1000u + (rng_next() & 0x7FFFu));
                memcpy(base + i * 2, &v, 2);
            }
            uint16_t rmn = 0xAAAAu, rmx = 0xBBBBu;
            uint16_t gmn = 0xAAAAu, gmx = 0xBBBBu;
            int r = kn_u16_minmax_scalar((const uint16_t *)base, n, &rmn, &rmx);
            int g = kn_asm_u16_minmax((const uint16_t *)base, n, &gmn, &gmx);
            if (r != g || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_minmax n=%zu boff=%zu r=%d(%04x,%04x) g=%d(%04x,%04x)\n",
                            n, boff, r, rmn, rmx, g, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            if (n > 0) {
                uint16_t only = 0;
                if (kn_asm_u16_minmax((const uint16_t *)base, n, &only, NULL) != 1 || only != rmn) mismatches++;
                only = 0;
                if (kn_asm_u16_minmax((const uint16_t *)base, n, NULL, &only) != 1 || only != rmx) mismatches++;
                if (kn_asm_u16_minmax((const uint16_t *)base, n, NULL, NULL) != 1) mismatches++;
                /* out_min == out_max writes max last, matching scalar. */
                uint16_t rsame = 0, gsame = 0;
                kn_u16_minmax_scalar((const uint16_t *)base, n, &rsame, &rsame);
                kn_asm_u16_minmax((const uint16_t *)base, n, &gsame, &gsame);
                if (rsame != gsame || gsame != rmx) mismatches++;
            }
        }
    }

    /* 0 / 0x7FFF / 0x8000 / 0xFFFF boundaries at every position for counts 1..65. */
    const uint16_t extremes[4] = {0x0000u, 0x7FFFu, 0x8000u, 0xFFFFu};
    for (size_t n = 1; n <= 65; n++) {
        uint8_t *base = raw + 1 + 2;
        uint16_t s_lo = 0xFFFFu, s_hi = 0x0000u;
        memcpy(base - 2, &s_lo, 2);
        memcpy(base + n * 2, &s_hi, 2);
        uint16_t mid = 0x5555u;
        for (size_t i = 0; i < n; i++) {
            memcpy(base + i * 2, &mid, 2);
        }
        for (size_t pos = 0; pos < n; pos++) {
            uint16_t ev = extremes[(pos + n) & 3u];
            memcpy(base + pos * 2, &ev, 2);
            uint16_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
            int r = kn_u16_minmax_scalar((const uint16_t *)base, n, &rmn, &rmx);
            int g = kn_asm_u16_minmax((const uint16_t *)base, n, &gmn, &gmx);
            if (r != 1 || g != 1 || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_minmax extreme n=%zu pos=%zu ev=%04x r=(%04x,%04x) g=(%04x,%04x)\n",
                            n, pos, ev, rmn, rmx, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            memcpy(base + pos * 2, &mid, 2);
        }
    }

    /* Full 0..65535 sweep across 65536 u16 values (unaligned +1) with sentinels. */
    uint8_t *sweep = (uint8_t *)malloc(65536 * sizeof(uint16_t) + 8);
    if (!sweep) {
        free(raw);
        return 1;
    }
    uint8_t *sb = sweep + 1 + 2;
    uint16_t s_lo = 0xFFFFu, s_hi = 0x0000u;
    memcpy(sb - 2, &s_lo, 2);
    memcpy(sb + 65536 * 2, &s_hi, 2);
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t v = (uint16_t)((i * 25173u + 13849u) & 0xFFFFu);
        memcpy(sb + (size_t)i * 2, &v, 2);
    }
    uint16_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
    if (kn_u16_minmax_scalar((const uint16_t *)sb, 65536, &rmn, &rmx) != 1 ||
        kn_asm_u16_minmax((const uint16_t *)sb, 65536, &gmn, &gmx) != 1 ||
        rmn != gmn || rmx != gmx || gmn != 0u || gmx != 0xFFFFu) {
        mismatches++;
    }
    free(sweep);

    /* 64 KiB (32768 uint16_t) unaligned +1 with extremes at start/mid/end. */
    uint8_t *big = raw + 1 + 2;
    s_lo = 0x0000u;
    s_hi = 0xFFFFu;
    memcpy(big - 2, &s_lo, 2);
    memcpy(big + max_n * 2, &s_hi, 2);
    for (size_t i = 0; i < max_n; i++) {
        uint16_t v = (uint16_t)(0x0100u + (rng_next() % 0xFDFFu));
        memcpy(big + i * 2, &v, 2);
    }
    uint16_t v0 = 0x0000u, vmax = 0xFFFFu;
    memcpy(big + 0 * 2, &v0, 2);
    memcpy(big + (max_n - 1) * 2, &vmax, 2);
    rmn = rmx = gmn = gmx = 0;
    if (kn_u16_minmax_scalar((const uint16_t *)big, max_n, &rmn, &rmx) != 1 ||
        kn_asm_u16_minmax((const uint16_t *)big, max_n, &gmn, &gmx) != 1 ||
        rmn != gmn || rmx != gmx || gmn != 0u || gmx != 0xFFFFu) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_minmax(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 32768; /* 64 KiB of int16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(int16_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards leave outputs untouched. */
    int16_t mn = -1234, mx = 5678;
    if (kn_i16_minmax_scalar(NULL, 0, &mn, &mx) != 0 ||
        kn_asm_i16_minmax(NULL, 0, &mn, &mx) != 0 ||
        kn_i16_minmax_scalar(NULL, 16, &mn, &mx) != 0 ||
        kn_asm_i16_minmax(NULL, 16, &mn, &mx) != 0 ||
        kn_i16_minmax_scalar((const int16_t *)raw, 0, &mn, &mx) != 0 ||
        kn_asm_i16_minmax((const int16_t *)raw, 0, &mn, &mx) != 0 ||
        mn != -1234 || mx != 5678) {
        mismatches++;
    }

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            int16_t s_lo = -32768, s_hi = 32767;
            memcpy(base - 2, &s_lo, 2);
            memcpy(base + n * 2, &s_hi, 2);
            for (size_t i = 0; i < n; i++) {
                int16_t v = (int16_t)((int32_t)(rng_next() & 0xFFFFu) - 32768);
                memcpy(base + i * 2, &v, 2);
            }
            int16_t rmn = -1111, rmx = 2222;
            int16_t gmn = -1111, gmx = 2222;
            int r = kn_i16_minmax_scalar((const int16_t *)base, n, &rmn, &rmx);
            int g = kn_asm_i16_minmax((const int16_t *)base, n, &gmn, &gmx);
            if (r != g || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i16_minmax n=%zu boff=%zu r=%d(%d,%d) g=%d(%d,%d)\n",
                            n, boff, r, (int)rmn, (int)rmx, g, (int)gmn, (int)gmx);
                    printed++;
                }
                mismatches++;
            }
            if (n > 0) {
                int16_t only = 0;
                if (kn_asm_i16_minmax((const int16_t *)base, n, &only, NULL) != 1 || only != rmn) mismatches++;
                only = 0;
                if (kn_asm_i16_minmax((const int16_t *)base, n, NULL, &only) != 1 || only != rmx) mismatches++;
                if (kn_asm_i16_minmax((const int16_t *)base, n, NULL, NULL) != 1) mismatches++;
                /* out_min == out_max writes max last, matching scalar. */
                int16_t rsame = 0, gsame = 0;
                kn_i16_minmax_scalar((const int16_t *)base, n, &rsame, &rsame);
                kn_asm_i16_minmax((const int16_t *)base, n, &gsame, &gsame);
                if (rsame != gsame || gsame != rmx) mismatches++;
            }
        }
    }

    /* INT16_MIN / -1 / 0 / +1 / INT16_MAX boundaries at every position for counts 1..65. */
    const int16_t extremes[5] = {-32768, -1, 0, 1, 32767};
    for (size_t n = 1; n <= 65; n++) {
        uint8_t *base = raw + 1 + 2;
        int16_t s_lo = 32767, s_hi = -32768;
        memcpy(base - 2, &s_lo, 2);
        memcpy(base + n * 2, &s_hi, 2);
        int16_t mid = -100;
        for (size_t i = 0; i < n; i++) {
            memcpy(base + i * 2, &mid, 2);
        }
        for (size_t pos = 0; pos < n; pos++) {
            int16_t ev = extremes[(pos + n) % 5u];
            memcpy(base + pos * 2, &ev, 2);
            int16_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
            int r = kn_i16_minmax_scalar((const int16_t *)base, n, &rmn, &rmx);
            int g = kn_asm_i16_minmax((const int16_t *)base, n, &gmn, &gmx);
            if (r != 1 || g != 1 || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i16_minmax extreme n=%zu pos=%zu ev=%d r=(%d,%d) g=(%d,%d)\n",
                            n, pos, (int)ev, (int)rmn, (int)rmx, (int)gmn, (int)gmx);
                    printed++;
                }
                mismatches++;
            }
            memcpy(base + pos * 2, &mid, 2);
        }
    }

    /* 64 KiB (32768 int16_t) unaligned +1 with INT16_MIN/INT16_MAX at start/end. */
    uint8_t *big = raw + 1 + 2;
    int16_t s_lo = -32768, s_hi = 32767;
    memcpy(big - 2, &s_lo, 2);
    memcpy(big + max_n * 2, &s_hi, 2);
    for (size_t i = 0; i < max_n; i++) {
        int16_t v = (int16_t)((int32_t)(rng_next() % 65000u) - 32500);
        memcpy(big + i * 2, &v, 2);
    }
    int16_t vmin = -32768, vmax = 32767;
    memcpy(big + 0 * 2, &vmin, 2);
    memcpy(big + (max_n - 1) * 2, &vmax, 2);
    int16_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
    if (kn_i16_minmax_scalar((const int16_t *)big, max_n, &rmn, &rmx) != 1 ||
        kn_asm_i16_minmax((const int16_t *)big, max_n, &gmn, &gmx) != 1 ||
        rmn != gmn || rmx != gmx || gmn != -32768 || gmx != 32767) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_abs_max(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 32768; /* 64 KiB of int16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(int16_t) + 16);
    if (!raw) return 1;

    /* NULL / count == 0 guards return 0. */
    if (kn_i16_abs_max_scalar(NULL, 0) != 0 ||
        kn_asm_i16_abs_max(NULL, 0) != 0 ||
        kn_i16_abs_max_scalar(NULL, 16) != 0 ||
        kn_asm_i16_abs_max(NULL, 16) != 0 ||
        kn_i16_abs_max_scalar((const int16_t *)raw, 0) != 0 ||
        kn_asm_i16_abs_max((const int16_t *)raw, 0) != 0) {
        mismatches++;
    }

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 unaligned) with INT16_MIN sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            int16_t s_val = -32768;
            memcpy(base - 2, &s_val, 2);
            memcpy(base + n * 2, &s_val, 2);
            for (size_t i = 0; i < n; i++) {
                int16_t v = (int16_t)((int32_t)(rng_next() % 60000u) - 30000);
                memcpy(base + i * 2, &v, 2);
            }
            uint16_t r = kn_i16_abs_max_scalar((const int16_t *)base, n);
            uint16_t g = kn_asm_i16_abs_max((const int16_t *)base, n);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i16_abs_max n=%zu boff=%zu r=%u g=%u\n",
                            n, boff, (unsigned)r, (unsigned)g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* INT16_MIN / -1 / 0 / +1 / INT16_MAX boundaries at every position for counts 1..65. */
    const int16_t extremes[5] = {-32768, -1, 0, 1, 32767};
    for (size_t n = 1; n <= 65; n++) {
        uint8_t *base = raw + 1 + 2;
        int16_t s_val = -32768;
        memcpy(base - 2, &s_val, 2);
        memcpy(base + n * 2, &s_val, 2);
        int16_t zero = 0;
        for (size_t i = 0; i < n; i++) {
            memcpy(base + i * 2, &zero, 2);
        }
        for (size_t pos = 0; pos < n; pos++) {
            for (size_t ei = 0; ei < 5; ei++) {
                int16_t ev = extremes[ei];
                memcpy(base + pos * 2, &ev, 2);
                uint16_t r = kn_i16_abs_max_scalar((const int16_t *)base, n);
                uint16_t g = kn_asm_i16_abs_max((const int16_t *)base, n);
                uint16_t want = (ev == -32768) ? 32768u : (uint16_t)(ev < 0 ? -ev : ev);
                if (r != g || g != want) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL i16_abs_max extreme n=%zu pos=%zu ev=%d want=%u r=%u g=%u\n",
                                n, pos, (int)ev, (unsigned)want, (unsigned)r, (unsigned)g);
                        printed++;
                    }
                    mismatches++;
                }
            }
            memcpy(base + pos * 2, &zero, 2);
        }
    }

    /* Full 65536 int16_t sweep covering every value [-32768, 32767] unaligned +1. */
    uint8_t *sweep = (uint8_t *)malloc(65536 * sizeof(int16_t) + 8);
    if (!sweep) {
        free(raw);
        return 1;
    }
    uint8_t *sb = sweep + 1 + 2;
    int16_t s_lo = 0, s_hi = 0;
    memcpy(sb - 2, &s_lo, 2);
    memcpy(sb + 65536 * 2, &s_hi, 2);
    for (uint32_t i = 0; i < 65536; i++) {
        int16_t v = (int16_t)((i * 25173u + 13849u) & 0xFFFFu);
        memcpy(sb + (size_t)i * 2, &v, 2);
    }
    if (kn_i16_abs_max_scalar((const int16_t *)sb, 65536) != 32768u ||
        kn_asm_i16_abs_max((const int16_t *)sb, 65536) != 32768u) {
        mismatches++;
    }
    free(sweep);

    /* 64 KiB (32768 int16_t) unaligned +1 with INT16_MIN at start and INT16_MAX at end. */
    uint8_t *big = raw + 1 + 2;
    int16_t s_zero = 0;
    memcpy(big - 2, &s_zero, 2);
    memcpy(big + max_n * 2, &s_zero, 2);
    for (size_t i = 0; i < max_n; i++) {
        int16_t v = (int16_t)((int32_t)(rng_next() % 65000u) - 32500);
        memcpy(big + i * 2, &v, 2);
    }
    int16_t vmin = -32768, vmax = 32767;
    memcpy(big + 0 * 2, &vmin, 2);
    memcpy(big + (max_n - 1) * 2, &vmax, 2);
    if (kn_i16_abs_max_scalar((const int16_t *)big, max_n) != 32768u ||
        kn_asm_i16_abs_max((const int16_t *)big, max_n) != 32768u) {
        mismatches++;
    }
    /* Replace INT16_MIN with 0 -> must now return 32767. */
    memcpy(big + 0 * 2, &s_zero, 2);
    if (kn_i16_abs_max_scalar((const int16_t *)big, max_n) != 32767u ||
        kn_asm_i16_abs_max((const int16_t *)big, max_n) != 32767u) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_minmax(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 16384; /* 64 KiB of int32_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(int32_t) + 32);
    if (!raw) return 1;

    /* NULL / count == 0 guards leave outputs untouched. */
    int32_t mn = -123456789, mx = 987654321;
    if (kn_i32_minmax_scalar(NULL, 0, &mn, &mx) != 0 ||
        kn_asm_i32_minmax(NULL, 0, &mn, &mx) != 0 ||
        kn_i32_minmax_scalar(NULL, 16, &mn, &mx) != 0 ||
        kn_asm_i32_minmax(NULL, 16, &mn, &mx) != 0 ||
        kn_i32_minmax_scalar((const int32_t *)raw, 0, &mn, &mx) != 0 ||
        kn_asm_i32_minmax((const int32_t *)raw, 0, &mn, &mx) != 0 ||
        mn != -123456789 || mx != 987654321) {
        mismatches++;
    }

    /* Counts 0..33 across byte offsets 0..7 (incl. +1 byte and +1 int32_t unaligned) with sentinels. */
    for (size_t boff = 0; boff < 8; boff++) {
        for (size_t n = 0; n <= 33; n++) {
            uint8_t *base = raw + boff + 4;
            int32_t s_lo = INT32_MIN, s_hi = INT32_MAX;
            memcpy(base - 4, &s_lo, 4);
            memcpy(base + n * 4, &s_hi, 4);
            for (size_t i = 0; i < n; i++) {
                int32_t v = (int32_t)rng_next();
                memcpy(base + i * 4, &v, 4);
            }
            int32_t rmn = -111111, rmx = 222222;
            int32_t gmn = -111111, gmx = 222222;
            int r = kn_i32_minmax_scalar((const int32_t *)base, n, &rmn, &rmx);
            int g = kn_asm_i32_minmax((const int32_t *)base, n, &gmn, &gmx);
            if (r != g || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i32_minmax n=%zu boff=%zu r=%d(%d,%d) g=%d(%d,%d)\n",
                            n, boff, r, rmn, rmx, g, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            if (n > 0) {
                int32_t only = 0;
                if (kn_asm_i32_minmax((const int32_t *)base, n, &only, NULL) != 1 || only != rmn) mismatches++;
                only = 0;
                if (kn_asm_i32_minmax((const int32_t *)base, n, NULL, &only) != 1 || only != rmx) mismatches++;
                if (kn_asm_i32_minmax((const int32_t *)base, n, NULL, NULL) != 1) mismatches++;
                /* out_min == out_max writes max last, matching scalar. */
                int32_t rsame = 0, gsame = 0;
                kn_i32_minmax_scalar((const int32_t *)base, n, &rsame, &rsame);
                kn_asm_i32_minmax((const int32_t *)base, n, &gsame, &gsame);
                if (rsame != gsame || gsame != rmx) mismatches++;
            }
        }
    }

    /* INT32_MIN / -1 / 0 / +1 / INT32_MAX boundaries at every position for counts 1..33. */
    const int32_t extremes[5] = {INT32_MIN, -1, 0, 1, INT32_MAX};
    for (size_t n = 1; n <= 33; n++) {
        uint8_t *base = raw + 1 + 4;
        int32_t s_lo = INT32_MAX, s_hi = INT32_MIN;
        memcpy(base - 4, &s_lo, 4);
        memcpy(base + n * 4, &s_hi, 4);
        int32_t mid = -100;
        for (size_t i = 0; i < n; i++) {
            memcpy(base + i * 4, &mid, 4);
        }
        for (size_t pos = 0; pos < n; pos++) {
            int32_t ev = extremes[(pos + n) % 5u];
            memcpy(base + pos * 4, &ev, 4);
            int32_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
            int r = kn_i32_minmax_scalar((const int32_t *)base, n, &rmn, &rmx);
            int g = kn_asm_i32_minmax((const int32_t *)base, n, &gmn, &gmx);
            if (r != 1 || g != 1 || rmn != gmn || rmx != gmx) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i32_minmax extreme n=%zu pos=%zu ev=%d r=(%d,%d) g=(%d,%d)\n",
                            n, pos, ev, rmn, rmx, gmn, gmx);
                    printed++;
                }
                mismatches++;
            }
            memcpy(base + pos * 4, &mid, 4);
        }
    }

    /* 64 KiB (16384 int32_t) unaligned +1 int32_t offset with INT32_MIN/INT32_MAX at start/end. */
    uint8_t *big = raw + 4 + 4;
    int32_t s_lo = INT32_MIN, s_hi = INT32_MAX;
    memcpy(big - 4, &s_lo, 4);
    memcpy(big + max_n * 4, &s_hi, 4);
    for (size_t i = 0; i < max_n; i++) {
        int32_t v = (int32_t)(rng_next() % 4000000000u) - 2000000000;
        memcpy(big + i * 4, &v, 4);
    }
    int32_t vmin = INT32_MIN, vmax = INT32_MAX;
    memcpy(big + 0 * 4, &vmin, 4);
    memcpy(big + (max_n - 1) * 4, &vmax, 4);
    int32_t rmn = 0, rmx = 0, gmn = 0, gmx = 0;
    if (kn_i32_minmax_scalar((const int32_t *)big, max_n, &rmn, &rmx) != 1 ||
        kn_asm_i32_minmax((const int32_t *)big, max_n, &gmn, &gmx) != 1 ||
        rmn != gmn || rmx != gmx || gmn != INT32_MIN || gmx != INT32_MAX) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_abs_max(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 16384; /* 64 KiB of int32_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(int32_t) + 32);
    if (!raw) return 1;

    /* NULL / count == 0 guards return 0. */
    if (kn_i32_abs_max_scalar(NULL, 0) != 0 ||
        kn_asm_i32_abs_max(NULL, 0) != 0 ||
        kn_i32_abs_max_scalar(NULL, 16) != 0 ||
        kn_asm_i32_abs_max(NULL, 16) != 0 ||
        kn_i32_abs_max_scalar((const int32_t *)raw, 0) != 0 ||
        kn_asm_i32_abs_max((const int32_t *)raw, 0) != 0) {
        mismatches++;
    }

    /* Counts 0..33 across byte offsets 0..7 (incl. +1 byte and +1 int32_t unaligned) with INT32_MIN sentinels. */
    for (size_t boff = 0; boff < 8; boff++) {
        for (size_t n = 0; n <= 33; n++) {
            uint8_t *base = raw + boff + 4;
            int32_t s_val = INT32_MIN;
            memcpy(base - 4, &s_val, 4);
            memcpy(base + n * 4, &s_val, 4);
            for (size_t i = 0; i < n; i++) {
                int32_t v = (int32_t)(rng_next() % 4000000000u) - 2000000000;
                memcpy(base + i * 4, &v, 4);
            }
            uint32_t r = kn_i32_abs_max_scalar((const int32_t *)base, n);
            uint32_t g = kn_asm_i32_abs_max((const int32_t *)base, n);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i32_abs_max n=%zu boff=%zu r=%u g=%u\n",
                            n, boff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* INT32_MIN / -1 / 0 / +1 / INT32_MAX boundaries at every position for counts 1..33. */
    const int32_t extremes[5] = {INT32_MIN, -1, 0, 1, INT32_MAX};
    for (size_t n = 1; n <= 33; n++) {
        uint8_t *base = raw + 4 + 4;
        int32_t s_val = INT32_MIN;
        memcpy(base - 4, &s_val, 4);
        memcpy(base + n * 4, &s_val, 4);
        int32_t zero = 0;
        for (size_t i = 0; i < n; i++) {
            memcpy(base + i * 4, &zero, 4);
        }
        for (size_t pos = 0; pos < n; pos++) {
            for (size_t ei = 0; ei < 5; ei++) {
                int32_t ev = extremes[ei];
                memcpy(base + pos * 4, &ev, 4);
                uint32_t r = kn_i32_abs_max_scalar((const int32_t *)base, n);
                uint32_t g = kn_asm_i32_abs_max((const int32_t *)base, n);
                uint32_t want = (ev == INT32_MIN) ? 2147483648u : (uint32_t)(ev < 0 ? -ev : ev);
                if (r != g || g != want) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL i32_abs_max extreme n=%zu pos=%zu ev=%d want=%u r=%u g=%u\n",
                                n, pos, ev, want, r, g);
                        printed++;
                    }
                    mismatches++;
                }
            }
            memcpy(base + pos * 4, &zero, 4);
        }
    }

    /* 64 KiB (16384 int32_t) unaligned +1 int32_t offset with INT32_MIN at start and INT32_MAX at end. */
    uint8_t *big = raw + 4 + 4;
    int32_t s_zero = 0;
    memcpy(big - 4, &s_zero, 4);
    memcpy(big + max_n * 4, &s_zero, 4);
    for (size_t i = 0; i < max_n; i++) {
        int32_t v = (int32_t)(rng_next() % 4000000000u) - 2000000000;
        memcpy(big + i * 4, &v, 4);
    }
    int32_t vmin = INT32_MIN, vmax = INT32_MAX;
    memcpy(big + 0 * 4, &vmin, 4);
    memcpy(big + (max_n - 1) * 4, &vmax, 4);
    if (kn_i32_abs_max_scalar((const int32_t *)big, max_n) != 2147483648u ||
        kn_asm_i32_abs_max((const int32_t *)big, max_n) != 2147483648u) {
        mismatches++;
    }
    /* Replace INT32_MIN with 0 -> must now return INT32_MAX (2147483647u). */
    memcpy(big + 0 * 4, &s_zero, 4);
    if (kn_i32_abs_max_scalar((const int32_t *)big, max_n) != 2147483647u ||
        kn_asm_i32_abs_max((const int32_t *)big, max_n) != 2147483647u) {
        mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_sum_u32(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 32768; /* 64 KiB of uint16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint16_t) + 32);
    if (!raw) return 1;

    /* NULL / count == 0 guards return 0. */
    if (kn_u16_sum_u32_scalar(NULL, 0) != 0u ||
        kn_asm_u16_sum_u32(NULL, 0) != 0u ||
        kn_u16_sum_u32_scalar(NULL, 16) != 0u ||
        kn_asm_u16_sum_u32(NULL, 16) != 0u ||
        kn_u16_sum_u32_scalar((const uint16_t *)raw, 0) != 0u ||
        kn_asm_u16_sum_u32((const uint16_t *)raw, 0) != 0u) {
        mismatches++;
    }

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 byte and +1 uint16_t unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            uint16_t s_lo = 0xFFFFu, s_hi = 0xABCDu;
            memcpy(base - 2, &s_lo, 2);
            memcpy(base + n * 2, &s_hi, 2);
            for (size_t i = 0; i < n; i++) {
                uint16_t v = (uint16_t)(rng_next() & 0xFFFFu);
                memcpy(base + i * 2, &v, 2);
            }
            uint32_t r = kn_u16_sum_u32_scalar((const uint16_t *)base, n);
            uint32_t g = kn_asm_u16_sum_u32((const uint16_t *)base, n);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_sum_u32 n=%zu boff=%zu r=%u g=%u\n",
                            n, boff, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* 0 / 0x7FFF / 0x8000 / 0xFFFF boundaries across counts 1..65 (+1 byte unaligned). */
    const uint16_t extremes[4] = {0x0000u, 0x7FFFu, 0x8000u, 0xFFFFu};
    for (size_t n = 1; n <= 65; n++) {
        uint8_t *base = raw + 1 + 2;
        uint16_t s_val = 0xFFFFu;
        memcpy(base - 2, &s_val, 2);
        memcpy(base + n * 2, &s_val, 2);
        for (size_t ei = 0; ei < 4; ei++) {
            uint16_t ev = extremes[ei];
            for (size_t i = 0; i < n; i++) {
                memcpy(base + i * 2, &ev, 2);
            }
            uint32_t r = kn_u16_sum_u32_scalar((const uint16_t *)base, n);
            uint32_t g = kn_asm_u16_sum_u32((const uint16_t *)base, n);
            uint32_t want = (uint32_t)ev * (uint32_t)n;
            if (r != g || g != want) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_sum_u32 extreme n=%zu ev=0x%04x want=%u r=%u g=%u\n",
                            n, ev, want, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
        /* Alternating 0x0000 / 0xFFFF stress for signed bias trick. */
        for (size_t i = 0; i < n; i++) {
            uint16_t ev = (i & 1u) ? 0xFFFFu : 0x0000u;
            memcpy(base + i * 2, &ev, 2);
        }
        if (kn_u16_sum_u32_scalar((const uint16_t *)base, n) !=
            kn_asm_u16_sum_u32((const uint16_t *)base, n)) {
            mismatches++;
        }
    }

    /* 64 KiB (32768 uint16_t) unaligned +1 byte and +1 uint16_t with sentinels. */
    const size_t offs[2] = {1, 2};
    for (size_t oi = 0; oi < 2; oi++) {
        uint8_t *big = raw + offs[oi] + 2;
        uint16_t s_lo = 0xFFFFu, s_hi = 0xFFFFu;
        memcpy(big - 2, &s_lo, 2);
        memcpy(big + max_n * 2, &s_hi, 2);
        for (size_t i = 0; i < max_n; i++) {
            uint16_t v = (i & 7u) == 0u ? 0xFFFFu : (uint16_t)(rng_next() & 0xFFFFu);
            memcpy(big + i * 2, &v, 2);
        }
        uint32_t rb = kn_u16_sum_u32_scalar((const uint16_t *)big, max_n);
        uint32_t gb = kn_asm_u16_sum_u32((const uint16_t *)big, max_n);
        if (rb != gb) {
            if (printed < 8) {
                fprintf(stderr, "FAIL u16_sum_u32 64KiB off=%zu r=%u g=%u\n", offs[oi], rb, gb);
                printed++;
            }
            mismatches++;
        }
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_eq_count(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 32768; /* 64 KiB of uint16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(uint16_t) + 32);
    if (!raw) return 1;

    /* NULL / count == 0 guards return 0. */
    if (kn_u16_eq_count_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_u16_eq_count(NULL, 0, 0u) != 0u ||
        kn_u16_eq_count_scalar(NULL, 16, 0x1234u) != 0u ||
        kn_asm_u16_eq_count(NULL, 16, 0x1234u) != 0u ||
        kn_u16_eq_count_scalar((const uint16_t *)raw, 0, 0xFFFFu) != 0u ||
        kn_asm_u16_eq_count((const uint16_t *)raw, 0, 0xFFFFu) != 0u) {
        mismatches++;
    }

    const uint16_t needles[] = {0x0000u, 0xFFFFu, 0x8000u, 0x1234u};
    const size_t nneedles = sizeof(needles) / sizeof(needles[0]);

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 byte and +1 uint16_t unaligned) with matching sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint16_t needle = needles[(n + boff) % nneedles];
            uint8_t *base = raw + boff + 2;
            memcpy(base - 2, &needle, 2);
            memcpy(base + n * 2, &needle, 2);
            for (size_t i = 0; i < n; i++) {
                uint16_t v = ((i + n + boff) % 3u == 0u) ? needle : (uint16_t)(needle ^ 0x0101u ^ (uint16_t)i);
                memcpy(base + i * 2, &v, 2);
            }
            size_t r = kn_u16_eq_count_scalar((const uint16_t *)base, n, needle);
            size_t g = kn_asm_u16_eq_count((const uint16_t *)base, n, needle);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_eq_count n=%zu boff=%zu needle=0x%04x r=%zu g=%zu\n",
                            n, boff, needle, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
    }

    /* Single match at every position + zero-match + all-match across 1..65 (+1 byte unaligned). */
    for (size_t n = 1; n <= 65; n++) {
        uint16_t needle = 0xBEEFu;
        uint16_t other_lo = 0xBEEEu;
        uint16_t other_hi = 0xBEEFu ^ 0x0100u;
        uint8_t *base = raw + 1 + 2;
        memcpy(base - 2, &needle, 2);
        memcpy(base + n * 2, &needle, 2);

        for (size_t i = 0; i < n; i++) {
            uint16_t v = (i & 1u) ? other_hi : other_lo;
            memcpy(base + i * 2, &v, 2);
        }
        if (kn_asm_u16_eq_count((const uint16_t *)base, n, needle) != 0u) mismatches++;

        for (size_t pos = 0; pos < n; pos++) {
            memcpy(base + pos * 2, &needle, 2);
            size_t r = kn_u16_eq_count_scalar((const uint16_t *)base, n, needle);
            size_t g = kn_asm_u16_eq_count((const uint16_t *)base, n, needle);
            if (r != 1u || g != 1u) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL u16_eq_count single n=%zu pos=%zu r=%zu g=%zu\n",
                            n, pos, r, g);
                    printed++;
                }
                mismatches++;
            }
            uint16_t v = (pos & 1u) ? other_hi : other_lo;
            memcpy(base + pos * 2, &v, 2);
        }

        for (size_t i = 0; i < n; i++) memcpy(base + i * 2, &needle, 2);
        if (kn_asm_u16_eq_count((const uint16_t *)base, n, needle) != n) mismatches++;
    }

    /* 64 KiB (32768 uint16_t) unaligned +1 byte and +1 uint16_t with 0 and UINT16_MAX needles. */
    const size_t offs[2] = {1, 2};
    for (size_t oi = 0; oi < 2; oi++) {
        uint8_t *big = raw + offs[oi] + 2;
        uint16_t n0 = 0x0000u, nmax = 0xFFFFu;
        memcpy(big - 2, &nmax, 2);
        memcpy(big + max_n * 2, &nmax, 2);
        for (size_t i = 0; i < max_n; i++) {
            uint16_t v = (i % 13u == 0u) ? nmax : ((i % 17u == 0u) ? n0 : (uint16_t)(i * 25173u + 3u));
            memcpy(big + i * 2, &v, 2);
        }
        if (kn_asm_u16_eq_count((const uint16_t *)big, max_n, nmax) !=
            kn_u16_eq_count_scalar((const uint16_t *)big, max_n, nmax)) {
            mismatches++;
        }
        if (kn_asm_u16_eq_count((const uint16_t *)big, max_n, n0) !=
            kn_u16_eq_count_scalar((const uint16_t *)big, max_n, n0)) {
            mismatches++;
        }
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_sum_i32(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 131072; /* 256 KiB of int16_t */
    const size_t cap = max_n + 8;
    uint8_t *raw = (uint8_t *)malloc(cap * sizeof(int16_t) + 32);
    if (!raw) return 1;

    /* NULL / count == 0 guards return 0. */
    if (kn_i16_sum_i32_scalar(NULL, 0) != 0 ||
        kn_asm_i16_sum_i32(NULL, 0) != 0 ||
        kn_i16_sum_i32_scalar(NULL, 16) != 0 ||
        kn_asm_i16_sum_i32(NULL, 16) != 0 ||
        kn_i16_sum_i32_scalar((const int16_t *)raw, 0) != 0 ||
        kn_asm_i16_sum_i32((const int16_t *)raw, 0) != 0) {
        mismatches++;
    }

    /* Counts 0..65 across byte offsets 0..3 (incl. +1 byte unaligned) with sentinels. */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            int16_t s_lo = -32768, s_hi = 32767;
            memcpy(base - 2, &s_lo, 2);
            memcpy(base + n * 2, &s_hi, 2);
            for (size_t i = 0; i < n; i++) {
                int16_t v = (int16_t)(rng_next() & 0xFFFFu);
                memcpy(base + i * 2, &v, 2);
            }
            int32_t r = kn_i16_sum_i32_scalar((const int16_t *)base, n);
            int32_t g = kn_asm_i16_sum_i32((const int16_t *)base, n);
            if (r != g) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i16_sum_i32 n=%zu boff=%zu r=%d g=%d\n",
                            n, boff, r, g);
                    printed++;
                }
                mismatches++;
            }
            int16_t chk_lo = 0, chk_hi = 0;
            memcpy(&chk_lo, base - 2, 2);
            memcpy(&chk_hi, base + n * 2, 2);
            if (chk_lo != s_lo || chk_hi != s_hi) mismatches++;
        }
    }

    /* INT16_MIN / -1 / 0 / 1 / INT16_MAX boundaries across counts 1..65 (+1 byte unaligned). */
    const int16_t extremes[5] = {-32768, -1, 0, 1, 32767};
    for (size_t n = 1; n <= 65; n++) {
        uint8_t *base = raw + 1 + 2;
        int16_t s_lo = 32767, s_hi = -32768;
        memcpy(base - 2, &s_lo, 2);
        memcpy(base + n * 2, &s_hi, 2);
        for (size_t ei = 0; ei < 5; ei++) {
            int16_t ev = extremes[ei];
            for (size_t i = 0; i < n; i++) {
                memcpy(base + i * 2, &ev, 2);
            }
            int32_t r = kn_i16_sum_i32_scalar((const int16_t *)base, n);
            int32_t g = kn_asm_i16_sum_i32((const int16_t *)base, n);
            int32_t want = (int32_t)((uint32_t)(int32_t)ev * (uint32_t)n);
            if (r != g || g != want) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL i16_sum_i32 extreme n=%zu ev=%d want=%d r=%d g=%d\n",
                            n, (int)ev, want, r, g);
                    printed++;
                }
                mismatches++;
            }
        }
        /* Alternating INT16_MIN / INT16_MAX stress. */
        for (size_t i = 0; i < n; i++) {
            int16_t ev = (i & 1u) ? 32767 : -32768;
            memcpy(base + i * 2, &ev, 2);
        }
        if (kn_i16_sum_i32_scalar((const int16_t *)base, n) !=
            kn_asm_i16_sum_i32((const int16_t *)base, n)) {
            mismatches++;
        }
    }

    /* INT32 wrapping stress (>65536 elements of INT16_MIN / INT16_MAX) at +1 and +2 byte offsets. */
    const size_t offs[2] = {1, 2};
    for (size_t oi = 0; oi < 2; oi++) {
        uint8_t *big = raw + offs[oi] + 2;
        int16_t s_lo = -32768, s_hi = 32767;
        memcpy(big - 2, &s_lo, 2);
        memcpy(big + max_n * 2, &s_hi, 2);
        for (size_t i = 0; i < max_n; i++) {
            int16_t v = (i & 3u) == 0u ? -32768 : ((i & 3u) == 1u ? 32767 : (int16_t)(rng_next() & 0xFFFFu));
            memcpy(big + i * 2, &v, 2);
        }
        int32_t rb = kn_i16_sum_i32_scalar((const int16_t *)big, max_n);
        int32_t gb = kn_asm_i16_sum_i32((const int16_t *)big, max_n);
        if (rb != gb) {
            if (printed < 8) {
                fprintf(stderr, "FAIL i16_sum_i32 256KiB off=%zu r=%d g=%d\n", offs[oi], rb, gb);
                printed++;
            }
            mismatches++;
        }
        /* All INT16_MIN across 131072 elements: -32768 * 131072 = -4294967296 == 0 mod 2^32. */
        int16_t vmin = -32768;
        for (size_t i = 0; i < max_n; i++) memcpy(big + i * 2, &vmin, 2);
        if (kn_asm_i16_sum_i32((const int16_t *)big, max_n) !=
            kn_i16_sum_i32_scalar((const int16_t *)big, max_n)) {
            mismatches++;
        }
        /* All INT16_MAX across 131072 elements (wraps int32). */
        int16_t vmax = 32767;
        for (size_t i = 0; i < max_n; i++) memcpy(big + i * 2, &vmax, 2);
        if (kn_asm_i16_sum_i32((const int16_t *)big, max_n) !=
            kn_i16_sum_i32_scalar((const int16_t *)big, max_n)) {
            mismatches++;
        }
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_find_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 262144; /* 256 KiB */
    uint8_t *raw = (uint8_t *)malloc(max_n + 64);
    if (!raw) return 1;

    /* NULL / n == 0 guards return n. */
    if (kn_byte_find_gt_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_byte_find_gt(NULL, 0, 0u) != 0u ||
        kn_byte_find_gt_scalar(NULL, 37, 0u) != 37u ||
        kn_asm_byte_find_gt(NULL, 37, 0u) != 37u ||
        kn_byte_find_gt_scalar(raw, 0, 0u) != 0u ||
        kn_asm_byte_find_gt(raw, 0, 0u) != 0u ||
        kn_byte_find_gt_scalar(raw, 0, 255u) != 0u ||
        kn_asm_byte_find_gt(raw, 0, 255u) != 0u) {
        mismatches++;
    }

    const uint8_t thrs[6] = {0u, 1u, 127u, 128u, 254u, 255u};

    /* Exhaustive lengths 0..65 across offsets 0..3 (incl. +1 unaligned) and all thresholds. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + off + 4;
            memset(base - 4, 0xFF, 4);
            memset(base + n, 0xFF, 4);
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t thr = thrs[ti];
                /* Fill strictly <= thr so default result is n (guard sentinels are 0xFF). */
                memset(base, thr, n);
                size_t r0 = kn_byte_find_gt_scalar(base, n, thr);
                size_t g0 = kn_asm_byte_find_gt(base, n, thr);
                if (r0 != n || g0 != n) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL byte_find_gt miss n=%zu off=%zu thr=%u r=%zu g=%zu\n",
                                n, off, (unsigned)thr, r0, g0);
                        printed++;
                    }
                    mismatches++;
                }
                if (thr < 255u) {
                    /* Single hit at every position (both thr+1 and 255). */
                    for (size_t pos = 0; pos < n; pos++) {
                        base[pos] = (uint8_t)(thr + 1u);
                        size_t r = kn_byte_find_gt_scalar(base, n, thr);
                        size_t g = kn_asm_byte_find_gt(base, n, thr);
                        if (r != pos || g != pos) {
                            if (printed < 8) {
                                fprintf(stderr, "FAIL byte_find_gt hit1 n=%zu off=%zu thr=%u pos=%zu r=%zu g=%zu\n",
                                        n, off, (unsigned)thr, pos, r, g);
                                printed++;
                            }
                            mismatches++;
                        }
                        base[pos] = 255u;
                        r = kn_byte_find_gt_scalar(base, n, thr);
                        g = kn_asm_byte_find_gt(base, n, thr);
                        if (r != pos || g != pos) {
                            mismatches++;
                        }
                        base[pos] = thr;
                    }
                }
            }
            /* Random bytes across all thresholds. */
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xFFu);
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t thr = thrs[ti];
                if (kn_byte_find_gt_scalar(base, n, thr) !=
                    kn_asm_byte_find_gt(base, n, thr)) {
                    mismatches++;
                }
            }
        }
    }

    /* 256 KiB unaligned +1 scan tests with sentinels 0xFF. */
    uint8_t *big = raw + 1 + 4;
    memset(big - 4, 0xFF, 4);
    memset(big + max_n, 0xFF, 4);
    for (size_t ti = 0; ti < 6; ti++) {
        uint8_t thr = thrs[ti];
        memset(big, thr, max_n);
        if (kn_asm_byte_find_gt(big, max_n, thr) != max_n) mismatches++;
        if (thr < 255u) {
            big[max_n - 1] = (uint8_t)(thr + 1u);
            if (kn_asm_byte_find_gt(big, max_n, thr) != max_n - 1) mismatches++;
            big[max_n - 17] = 255u;
            if (kn_asm_byte_find_gt(big, max_n, thr) != max_n - 17) mismatches++;
            big[max_n / 2 + 3] = (uint8_t)(thr + 1u);
            if (kn_asm_byte_find_gt(big, max_n, thr) != max_n / 2 + 3) mismatches++;
        }
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_find_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 262144; /* 256 KiB */
    uint8_t *raw = (uint8_t *)malloc(max_n + 64);
    if (!raw) return 1;

    /* NULL / n == 0 guards return n. */
    if (kn_byte_find_lt_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_byte_find_lt(NULL, 0, 0u) != 0u ||
        kn_byte_find_lt_scalar(NULL, 37, 255u) != 37u ||
        kn_asm_byte_find_lt(NULL, 37, 255u) != 37u ||
        kn_byte_find_lt_scalar(raw, 0, 0u) != 0u ||
        kn_asm_byte_find_lt(raw, 0, 0u) != 0u ||
        kn_byte_find_lt_scalar(raw, 0, 255u) != 0u ||
        kn_asm_byte_find_lt(raw, 0, 255u) != 0u) {
        mismatches++;
    }

    const uint8_t thrs[6] = {0u, 1u, 127u, 128u, 254u, 255u};

    /* Exhaustive lengths 0..65 across offsets 0..3 (incl. +1 unaligned) and all thresholds. */
    for (size_t off = 0; off < 4; off++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + off + 4;
            memset(base - 4, 0x00, 4);
            memset(base + n, 0x00, 4);
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t thr = thrs[ti];
                /* Fill >= thr so default result is n (guard sentinels are 0x00). */
                memset(base, thr, n);
                size_t r0 = kn_byte_find_lt_scalar(base, n, thr);
                size_t g0 = kn_asm_byte_find_lt(base, n, thr);
                if (r0 != n || g0 != n) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL byte_find_lt miss n=%zu off=%zu thr=%u r=%zu g=%zu\n",
                                n, off, (unsigned)thr, r0, g0);
                        printed++;
                    }
                    mismatches++;
                }
                if (thr > 0u) {
                    /* Single hit at every position (both thr-1 and 0). */
                    for (size_t pos = 0; pos < n; pos++) {
                        base[pos] = (uint8_t)(thr - 1u);
                        size_t r = kn_byte_find_lt_scalar(base, n, thr);
                        size_t g = kn_asm_byte_find_lt(base, n, thr);
                        if (r != pos || g != pos) {
                            if (printed < 8) {
                                fprintf(stderr, "FAIL byte_find_lt hit1 n=%zu off=%zu thr=%u pos=%zu r=%zu g=%zu\n",
                                        n, off, (unsigned)thr, pos, r, g);
                                printed++;
                            }
                            mismatches++;
                        }
                        base[pos] = 0u;
                        r = kn_byte_find_lt_scalar(base, n, thr);
                        g = kn_asm_byte_find_lt(base, n, thr);
                        if (r != pos || g != pos) {
                            mismatches++;
                        }
                        base[pos] = thr;
                    }
                }
            }
            /* Random bytes across all thresholds. */
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xFFu);
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t thr = thrs[ti];
                if (kn_byte_find_lt_scalar(base, n, thr) !=
                    kn_asm_byte_find_lt(base, n, thr)) {
                    mismatches++;
                }
            }
        }
    }

    /* 256 KiB unaligned +1 scan tests with sentinels 0x00. */
    uint8_t *big = raw + 1 + 4;
    memset(big - 4, 0x00, 4);
    memset(big + max_n, 0x00, 4);
    for (size_t ti = 0; ti < 6; ti++) {
        uint8_t thr = thrs[ti];
        memset(big, thr, max_n);
        if (kn_asm_byte_find_lt(big, max_n, thr) != max_n) mismatches++;
        if (thr > 0u) {
            big[max_n - 1] = (uint8_t)(thr - 1u);
            if (kn_asm_byte_find_lt(big, max_n, thr) != max_n - 1) mismatches++;
            big[max_n - 17] = 0u;
            if (kn_asm_byte_find_lt(big, max_n, thr) != max_n - 17) mismatches++;
            big[max_n / 2 + 3] = (uint8_t)(thr - 1u);
            if (kn_asm_byte_find_lt(big, max_n, thr) != max_n / 2 + 3) mismatches++;
        }
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_find_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 65536; /* 256 KiB of uint32_t */
    uint8_t *raw = (uint8_t *)malloc(max_n * 4u + 64u);
    if (!raw) return 1;

    /* NULL / n == 0 guards return n. */
    if (kn_u32_find_eq_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_u32_find_eq(NULL, 0, 0u) != 0u ||
        kn_u32_find_eq_scalar(NULL, 19, 0xFFFFFFFFu) != 19u ||
        kn_asm_u32_find_eq(NULL, 19, 0xFFFFFFFFu) != 19u ||
        kn_u32_find_eq_scalar((const uint32_t *)raw, 0, 0u) != 0u ||
        kn_asm_u32_find_eq((const uint32_t *)raw, 0, 0u) != 0u ||
        kn_u32_find_eq_scalar((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u ||
        kn_asm_u32_find_eq((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u) {
        mismatches++;
    }

    const uint32_t needles[5] = {0u, 0xFFFFFFFFu, 0x80000000u, 0x12345678u, 0xCAFEBABEu};

    /* Exhaustive lengths 0..65 across byte offsets 0..3 (incl. +1 unaligned). */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 4;
            for (size_t ni = 0; ni < 5; ni++) {
                uint32_t needle = needles[ni];
                uint32_t other = needle ^ 1u;
                memcpy(base - 4, &needle, 4);
                memcpy(base + n * 4u, &needle, 4);
                for (size_t i = 0; i < n; i++) {
                    memcpy(base + i * 4u, &other, 4);
                }
                size_t r0 = kn_u32_find_eq_scalar((const uint32_t *)base, n, needle);
                size_t g0 = kn_asm_u32_find_eq((const uint32_t *)base, n, needle);
                if (r0 != n || g0 != n) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL u32_find_eq miss n=%zu boff=%zu needle=%08x r=%zu g=%zu\n",
                                n, boff, needle, r0, g0);
                        printed++;
                    }
                    mismatches++;
                }
                /* Single match at every position. */
                for (size_t pos = 0; pos < n; pos++) {
                    memcpy(base + pos * 4u, &needle, 4);
                    size_t r = kn_u32_find_eq_scalar((const uint32_t *)base, n, needle);
                    size_t g = kn_asm_u32_find_eq((const uint32_t *)base, n, needle);
                    if (r != pos || g != pos) {
                        if (printed < 8) {
                            fprintf(stderr, "FAIL u32_find_eq hit1 n=%zu boff=%zu needle=%08x pos=%zu r=%zu g=%zu\n",
                                    n, boff, needle, pos, r, g);
                            printed++;
                        }
                        mismatches++;
                    }
                    memcpy(base + pos * 4u, &other, 4);
                }
                /* Single-byte mismatches in every byte lane must not match. */
                if (n > 0) {
                    for (int lane = 0; lane < 4; lane++) {
                        uint32_t bad = needle ^ (0x01u << (lane * 8));
                        memcpy(base + (n - 1) * 4u, &bad, 4);
                        if (kn_asm_u32_find_eq((const uint32_t *)base, n, needle) != n) {
                            mismatches++;
                        }
                    }
                }
            }
            /* Random data parity. */
            for (size_t i = 0; i < n; i++) {
                uint32_t v = (rng_next() & 7u) == 0u ? needles[rng_next() % 5u] : rng_next();
                memcpy(base + i * 4u, &v, 4);
            }
            for (size_t ni = 0; ni < 5; ni++) {
                uint32_t needle = needles[ni];
                if (kn_u32_find_eq_scalar((const uint32_t *)base, n, needle) !=
                    kn_asm_u32_find_eq((const uint32_t *)base, n, needle)) {
                    mismatches++;
                }
            }
        }
    }

    /* 256 KiB unaligned +1 scan tests with sentinels equal to needle. */
    uint8_t *big = raw + 1 + 4;
    for (size_t ni = 0; ni < 5; ni++) {
        uint32_t needle = needles[ni];
        uint32_t other = needle ^ 0x01010101u;
        memcpy(big - 4, &needle, 4);
        memcpy(big + max_n * 4u, &needle, 4);
        for (size_t i = 0; i < max_n; i++) {
            memcpy(big + i * 4u, &other, 4);
        }
        if (kn_asm_u32_find_eq((const uint32_t *)big, max_n, needle) != max_n) mismatches++;
        memcpy(big + (max_n - 1) * 4u, &needle, 4);
        if (kn_asm_u32_find_eq((const uint32_t *)big, max_n, needle) != max_n - 1) mismatches++;
        memcpy(big + (max_n - 5) * 4u, &needle, 4);
        if (kn_asm_u32_find_eq((const uint32_t *)big, max_n, needle) != max_n - 5) mismatches++;
        memcpy(big + (max_n / 2 + 3) * 4u, &needle, 4);
        if (kn_asm_u32_find_eq((const uint32_t *)big, max_n, needle) != max_n / 2 + 3) mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_find_ne(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 65536; /* 256 KiB of uint32_t */
    uint8_t *raw = (uint8_t *)malloc(max_n * 4u + 64u);
    if (!raw) return 1;

    /* NULL / n == 0 guards return n. */
    if (kn_u32_find_ne_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_u32_find_ne(NULL, 0, 0u) != 0u ||
        kn_u32_find_ne_scalar(NULL, 19, 0xFFFFFFFFu) != 19u ||
        kn_asm_u32_find_ne(NULL, 19, 0xFFFFFFFFu) != 19u ||
        kn_u32_find_ne_scalar((const uint32_t *)raw, 0, 0u) != 0u ||
        kn_asm_u32_find_ne((const uint32_t *)raw, 0, 0u) != 0u ||
        kn_u32_find_ne_scalar((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u ||
        kn_asm_u32_find_ne((const uint32_t *)raw, 0, 0xFFFFFFFFu) != 0u) {
        mismatches++;
    }

    const uint32_t needles[5] = {0u, 0xFFFFFFFFu, 0x80000000u, 0x12345678u, 0xCAFEBABEu};

    /* Exhaustive lengths 0..65 across byte offsets 0..3 (incl. +1 unaligned). */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 4;
            for (size_t ni = 0; ni < 5; ni++) {
                uint32_t needle = needles[ni];
                uint32_t other = needle ^ 1u;
                /* Sentinels != needle must never be read. */
                memcpy(base - 4, &other, 4);
                memcpy(base + n * 4u, &other, 4);
                for (size_t i = 0; i < n; i++) {
                    memcpy(base + i * 4u, &needle, 4);
                }
                size_t r0 = kn_u32_find_ne_scalar((const uint32_t *)base, n, needle);
                size_t g0 = kn_asm_u32_find_ne((const uint32_t *)base, n, needle);
                if (r0 != n || g0 != n) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL u32_find_ne all_eq n=%zu boff=%zu needle=%08x r=%zu g=%zu\n",
                                n, boff, needle, r0, g0);
                        printed++;
                    }
                    mismatches++;
                }
                /* Single mismatch at every position. */
                for (size_t pos = 0; pos < n; pos++) {
                    memcpy(base + pos * 4u, &other, 4);
                    size_t r = kn_u32_find_ne_scalar((const uint32_t *)base, n, needle);
                    size_t g = kn_asm_u32_find_ne((const uint32_t *)base, n, needle);
                    if (r != pos || g != pos) {
                        if (printed < 8) {
                            fprintf(stderr, "FAIL u32_find_ne hit1 n=%zu boff=%zu needle=%08x pos=%zu r=%zu g=%zu\n",
                                    n, boff, needle, pos, r, g);
                            printed++;
                        }
                        mismatches++;
                    }
                    memcpy(base + pos * 4u, &needle, 4);
                }
                /* Single-byte mismatch in every byte lane must be detected. */
                if (n > 0) {
                    for (int lane = 0; lane < 4; lane++) {
                        uint32_t bad = needle ^ (0x01u << (lane * 8));
                        memcpy(base + (n - 1) * 4u, &bad, 4);
                        if (kn_asm_u32_find_ne((const uint32_t *)base, n, needle) != n - 1) {
                            mismatches++;
                        }
                    }
                    memcpy(base + (n - 1) * 4u, &needle, 4);
                }
            }
            /* Random data parity. */
            for (size_t i = 0; i < n; i++) {
                uint32_t v = (rng_next() & 7u) == 0u ? rng_next() : needles[0];
                memcpy(base + i * 4u, &v, 4);
            }
            for (size_t ni = 0; ni < 5; ni++) {
                uint32_t needle = needles[ni];
                if (kn_u32_find_ne_scalar((const uint32_t *)base, n, needle) !=
                    kn_asm_u32_find_ne((const uint32_t *)base, n, needle)) {
                    mismatches++;
                }
            }
        }
    }

    /* 256 KiB unaligned +1 scan tests with sentinels != needle. */
    uint8_t *big = raw + 1 + 4;
    for (size_t ni = 0; ni < 5; ni++) {
        uint32_t needle = needles[ni];
        uint32_t other = needle ^ 0x01010101u;
        memcpy(big - 4, &other, 4);
        memcpy(big + max_n * 4u, &other, 4);
        for (size_t i = 0; i < max_n; i++) {
            memcpy(big + i * 4u, &needle, 4);
        }
        if (kn_asm_u32_find_ne((const uint32_t *)big, max_n, needle) != max_n) mismatches++;
        memcpy(big + (max_n - 1) * 4u, &other, 4);
        if (kn_asm_u32_find_ne((const uint32_t *)big, max_n, needle) != max_n - 1) mismatches++;
        memcpy(big + (max_n - 5) * 4u, &other, 4);
        if (kn_asm_u32_find_ne((const uint32_t *)big, max_n, needle) != max_n - 5) mismatches++;
        memcpy(big + (max_n / 2 + 3) * 4u, &other, 4);
        if (kn_asm_u32_find_ne((const uint32_t *)big, max_n, needle) != max_n / 2 + 3) mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_find_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    int printed = 0;
    const size_t max_n = 131072; /* 256 KiB of uint16_t */
    uint8_t *raw = (uint8_t *)malloc(max_n * 2u + 64u);
    if (!raw) return 1;

    /* NULL / n == 0 guards return n. */
    if (kn_u16_find_eq_scalar(NULL, 0, 0u) != 0u ||
        kn_asm_u16_find_eq(NULL, 0, 0u) != 0u ||
        kn_u16_find_eq_scalar(NULL, 19, 0xFFFFu) != 19u ||
        kn_asm_u16_find_eq(NULL, 19, 0xFFFFu) != 19u ||
        kn_u16_find_eq_scalar((const uint16_t *)raw, 0, 0u) != 0u ||
        kn_asm_u16_find_eq((const uint16_t *)raw, 0, 0u) != 0u ||
        kn_u16_find_eq_scalar((const uint16_t *)raw, 0, 0xFFFFu) != 0u ||
        kn_asm_u16_find_eq((const uint16_t *)raw, 0, 0xFFFFu) != 0u) {
        mismatches++;
    }

    const uint16_t needles[5] = {0u, 0xFFFFu, 0x8000u, 0x1234u, 0xBEEFu};

    /* Exhaustive lengths 0..65 across byte offsets 0..3 (incl. +1 unaligned). */
    for (size_t boff = 0; boff < 4; boff++) {
        for (size_t n = 0; n <= 65; n++) {
            uint8_t *base = raw + boff + 2;
            for (size_t ni = 0; ni < 5; ni++) {
                uint16_t needle = needles[ni];
                uint16_t other = (uint16_t)(needle ^ 1u);
                /* Sentinels == needle must never be read. */
                memcpy(base - 2, &needle, 2);
                memcpy(base + n * 2u, &needle, 2);
                for (size_t i = 0; i < n; i++) {
                    memcpy(base + i * 2u, &other, 2);
                }
                size_t r0 = kn_u16_find_eq_scalar((const uint16_t *)base, n, needle);
                size_t g0 = kn_asm_u16_find_eq((const uint16_t *)base, n, needle);
                if (r0 != n || g0 != n) {
                    if (printed < 8) {
                        fprintf(stderr, "FAIL u16_find_eq miss n=%zu boff=%zu needle=%04x r=%zu g=%zu\n",
                                n, boff, needle, r0, g0);
                        printed++;
                    }
                    mismatches++;
                }
                /* Single match at every position. */
                for (size_t pos = 0; pos < n; pos++) {
                    memcpy(base + pos * 2u, &needle, 2);
                    size_t r = kn_u16_find_eq_scalar((const uint16_t *)base, n, needle);
                    size_t g = kn_asm_u16_find_eq((const uint16_t *)base, n, needle);
                    if (r != pos || g != pos) {
                        if (printed < 8) {
                            fprintf(stderr, "FAIL u16_find_eq hit1 n=%zu boff=%zu needle=%04x pos=%zu r=%zu g=%zu\n",
                                    n, boff, needle, pos, r, g);
                            printed++;
                        }
                        mismatches++;
                    }
                    memcpy(base + pos * 2u, &other, 2);
                }
                /* Single-byte mismatches in both byte lanes must not match. */
                if (n > 0) {
                    for (int lane = 0; lane < 2; lane++) {
                        uint16_t bad = (uint16_t)(needle ^ (0x01u << (lane * 8)));
                        memcpy(base + (n - 1) * 2u, &bad, 2);
                        if (kn_asm_u16_find_eq((const uint16_t *)base, n, needle) != n) {
                            mismatches++;
                        }
                    }
                }
            }
            /* Random data parity. */
            for (size_t i = 0; i < n; i++) {
                uint16_t v = (rng_next() & 7u) == 0u ? needles[rng_next() % 5u] : (uint16_t)rng_next();
                memcpy(base + i * 2u, &v, 2);
            }
            for (size_t ni = 0; ni < 5; ni++) {
                uint16_t needle = needles[ni];
                if (kn_u16_find_eq_scalar((const uint16_t *)base, n, needle) !=
                    kn_asm_u16_find_eq((const uint16_t *)base, n, needle)) {
                    mismatches++;
                }
            }
        }
    }

    /* 256 KiB unaligned +1 scan tests with sentinels equal to needle. */
    uint8_t *big = raw + 1 + 2;
    for (size_t ni = 0; ni < 5; ni++) {
        uint16_t needle = needles[ni];
        uint16_t other = (uint16_t)(needle ^ 0x0101u);
        memcpy(big - 2, &needle, 2);
        memcpy(big + max_n * 2u, &needle, 2);
        for (size_t i = 0; i < max_n; i++) {
            memcpy(big + i * 2u, &other, 2);
        }
        if (kn_asm_u16_find_eq((const uint16_t *)big, max_n, needle) != max_n) mismatches++;
        memcpy(big + (max_n - 1) * 2u, &needle, 2);
        if (kn_asm_u16_find_eq((const uint16_t *)big, max_n, needle) != max_n - 1) mismatches++;
        memcpy(big + (max_n - 9) * 2u, &needle, 2);
        if (kn_asm_u16_find_eq((const uint16_t *)big, max_n, needle) != max_n - 9) mismatches++;
        memcpy(big + (max_n / 2 + 5) * 2u, &needle, 2);
        if (kn_asm_u16_find_eq((const uint16_t *)big, max_n, needle) != max_n / 2 + 5) mismatches++;
    }

    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_find_ne(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    uint8_t *raw = (uint8_t *)malloc(max_n * 2u + 64u);
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint16_t needles[5] = {0u, 1u, 0x7FFFu, 0x8000u, 0xFFFFu};

    if (kn_asm_u16_find_ne(NULL, 0, 0u) != 0u ||
        kn_asm_u16_find_ne(NULL, 19, 0xFFFFu) != 19u ||
        kn_asm_u16_find_ne((const uint16_t *)raw, 0, 0x8000u) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint8_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t ni = 0; ni < 5; ni++) {
                uint16_t needle = needles[ni];
                uint16_t other = (uint16_t)(needle ^ 0x0101u);
                memcpy(base - 2, &other, 2);
                memcpy(base + n * 2u, &other, 2);
                for (size_t i = 0; i < n; i++) memcpy(base + i * 2u, &needle, 2);
                if (kn_asm_u16_find_ne((const uint16_t *)base, n, needle) != n) mismatches++;
                if (kn_u16_find_ne_scalar((const uint16_t *)base, n, needle) != n) mismatches++;
                if (n > 0) {
                    for (size_t pos = 0; pos < n; pos++) {
                        memcpy(base + pos * 2u, &other, 2);
                        if (kn_asm_u16_find_ne((const uint16_t *)base, n, needle) != pos) mismatches++;
                        memcpy(base + pos * 2u, &needle, 2);
                    }
                }
            }
        }
    }
    uint8_t *big = raw + 3;
    for (size_t ni = 0; ni < 5; ni++) {
        uint16_t needle = needles[ni];
        uint16_t other = (uint16_t)(needle ^ 0x0202u);
        memcpy(big - 2, &other, 2);
        memcpy(big + max_n * 2u, &other, 2);
        for (size_t i = 0; i < max_n; i++) memcpy(big + i * 2u, &needle, 2);
        if (kn_asm_u16_find_ne((const uint16_t *)big, max_n, needle) != max_n) mismatches++;
        memcpy(big + (max_n - 1) * 2u, &other, 2);
        if (kn_asm_u16_find_ne((const uint16_t *)big, max_n, needle) != max_n - 1) mismatches++;
        memcpy(big + (max_n / 2 + 7) * 2u, &other, 2);
        if (kn_asm_u16_find_ne((const uint16_t *)big, max_n, needle) != max_n / 2 + 7) mismatches++;
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_count_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 262144u;
    uint8_t *raw = (uint8_t *)malloc(max_n + 64u);
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint8_t threshs[6] = {0u, 1u, 127u, 128u, 254u, 255u};

    if (kn_asm_byte_count_gt(NULL, 0, 0u) != 0u ||
        kn_asm_byte_count_gt(NULL, 19, 10u) != 0u ||
        kn_asm_byte_count_gt(raw, 0, 127u) != 0u ||
        kn_asm_byte_count_gt(raw, 100, 255u) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint8_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xFFu);
            base[-1] = 255u;
            base[n] = 255u;
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t th = threshs[ti];
                if (kn_byte_count_gt_scalar(base, n, th) != kn_asm_byte_count_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint8_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (uint8_t)(rng_next() & 0xFFu);
    for (size_t ti = 0; ti < 6; ti++) {
        uint8_t th = threshs[ti];
        if (kn_byte_count_gt_scalar(big, max_n, th) != kn_asm_byte_count_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_count_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 262144u;
    uint8_t *raw = (uint8_t *)malloc(max_n + 64u);
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint8_t threshs[6] = {0u, 1u, 127u, 128u, 254u, 255u};

    if (kn_asm_byte_count_lt(NULL, 0, 0u) != 0u ||
        kn_asm_byte_count_lt(NULL, 19, 10u) != 0u ||
        kn_asm_byte_count_lt(raw, 0, 127u) != 0u ||
        kn_asm_byte_count_lt(raw, 100, 0u) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint8_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xFFu);
            base[-1] = 0u;
            base[n] = 0u;
            for (size_t ti = 0; ti < 6; ti++) {
                uint8_t th = threshs[ti];
                if (kn_byte_count_lt_scalar(base, n, th) != kn_asm_byte_count_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint8_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (uint8_t)(rng_next() & 0xFFu);
    for (size_t ti = 0; ti < 6; ti++) {
        uint8_t th = threshs[ti];
        if (kn_byte_count_lt_scalar(big, max_n, th) != kn_asm_byte_count_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_count_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    uint32_t *raw = (uint32_t *)malloc((max_n + 16u) * sizeof(uint32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint32_t threshs[6] = {
        0u, 1u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu
    };

    if (kn_asm_u32_count_gt(NULL, 0, 0u) != 0u ||
        kn_asm_u32_count_gt(NULL, 19, 10u) != 0u ||
        kn_asm_u32_count_gt(raw, 0, 127u) != 0u ||
        kn_asm_u32_count_gt(raw, 100, 0xffffffffu) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint32_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = rng_next();
            base[-1] = 0xffffffffu;
            base[n] = 0xffffffffu;
            for (size_t ti = 0; ti < 6; ti++) {
                uint32_t th = threshs[ti];
                if (kn_u32_count_gt_scalar(base, n, th) != kn_asm_u32_count_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = rng_next();
    for (size_t ti = 0; ti < 6; ti++) {
        uint32_t th = threshs[ti];
        if (kn_u32_count_gt_scalar(big, max_n, th) != kn_asm_u32_count_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_count_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    uint32_t *raw = (uint32_t *)malloc((max_n + 16u) * sizeof(uint32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint32_t threshs[6] = {
        0u, 1u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu
    };

    if (kn_asm_u32_count_lt(NULL, 0, 0u) != 0u ||
        kn_asm_u32_count_lt(NULL, 19, 10u) != 0u ||
        kn_asm_u32_count_lt(raw, 0, 127u) != 0u ||
        kn_asm_u32_count_lt(raw, 100, 0u) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint32_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = rng_next();
            base[-1] = 0u;
            base[n] = 0u;
            for (size_t ti = 0; ti < 6; ti++) {
                uint32_t th = threshs[ti];
                if (kn_u32_count_lt_scalar(base, n, th) != kn_asm_u32_count_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = rng_next();
    for (size_t ti = 0; ti < 6; ti++) {
        uint32_t th = threshs[ti];
        if (kn_u32_count_lt_scalar(big, max_n, th) != kn_asm_u32_count_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_count_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    uint16_t *raw = (uint16_t *)malloc((max_n + 32u) * sizeof(uint16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint16_t threshs[6] = {
        0u, 1u, 0x7fffu, 0x8000u, 0xfffeu, 0xffffu
    };

    if (kn_asm_u16_count_gt(NULL, 0, 0u) != 0u ||
        kn_asm_u16_count_gt(NULL, 19, 10u) != 0u ||
        kn_asm_u16_count_gt(raw, 0, 127u) != 0u ||
        kn_asm_u16_count_gt(raw, 100, 0xffffu) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (uint16_t)(rng_next() & 0xffffu);
            base[-1] = 0xffffu;
            base[n] = 0xffffu;
            for (size_t ti = 0; ti < 6; ti++) {
                uint16_t th = threshs[ti];
                if (kn_u16_count_gt_scalar(base, n, th) != kn_asm_u16_count_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (uint16_t)(rng_next() & 0xffffu);
    for (size_t ti = 0; ti < 6; ti++) {
        uint16_t th = threshs[ti];
        if (kn_u16_count_gt_scalar(big, max_n, th) != kn_asm_u16_count_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_count_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    uint16_t *raw = (uint16_t *)malloc((max_n + 32u) * sizeof(uint16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint16_t threshs[6] = {
        0u, 1u, 0x7fffu, 0x8000u, 0xfffeu, 0xffffu
    };

    if (kn_asm_u16_count_lt(NULL, 0, 0u) != 0u ||
        kn_asm_u16_count_lt(NULL, 19, 10u) != 0u ||
        kn_asm_u16_count_lt(raw, 0, 127u) != 0u ||
        kn_asm_u16_count_lt(raw, 100, 0u) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (uint16_t)(rng_next() & 0xffffu);
            base[-1] = 0u;
            base[n] = 0u;
            for (size_t ti = 0; ti < 6; ti++) {
                uint16_t th = threshs[ti];
                if (kn_u16_count_lt_scalar(base, n, th) != kn_asm_u16_count_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    uint16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (uint16_t)(rng_next() & 0xffffu);
    for (size_t ti = 0; ti < 6; ti++) {
        uint16_t th = threshs[ti];
        if (kn_u16_count_lt_scalar(big, max_n, th) != kn_asm_u16_count_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_find_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    uint32_t *raw = (uint32_t *)malloc((max_n + 16u) * sizeof(uint32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint32_t threshs[6] = {
        0u, 1u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu
    };

    if (kn_asm_u32_find_gt(NULL, 0, 0u) != 0u ||
        kn_asm_u32_find_gt(NULL, 19, 10u) != 19u ||
        kn_asm_u32_find_gt(raw, 0, 127u) != 0u ||
        kn_asm_u32_find_gt(raw, 100, 0xffffffffu) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint32_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t ti = 0; ti < 6; ti++) {
                uint32_t th = threshs[ti];
                for (size_t i = 0; i < n; i++) base[i] = th;
                base[-1] = 0xffffffffu;
                base[n] = 0xffffffffu;
                if (kn_asm_u32_find_gt(base, n, th) != n) mismatches++;
                if (n > 0 && th < 0xffffffffu) {
                    size_t hit = n > 1 ? (n / 2) : 0;
                    base[hit] = th + 1u;
                    if (kn_u32_find_gt_scalar(base, n, th) != kn_asm_u32_find_gt(base, n, th)) {
                        mismatches++;
                    }
                    base[0] = 0xffffffffu;
                    if (kn_asm_u32_find_gt(base, n, th) != 0u) mismatches++;
                }
            }
        }
    }
    uint32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 0x7fffffffu;
    big[max_n - 3u] = 0x80000000u;
    if (kn_asm_u32_find_gt(big, max_n, 0x7fffffffu) != max_n - 3u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u32_find_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    uint32_t *raw = (uint32_t *)malloc((max_n + 16u) * sizeof(uint32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint32_t threshs[6] = {
        0u, 1u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu
    };

    if (kn_asm_u32_find_lt(NULL, 0, 0u) != 0u ||
        kn_asm_u32_find_lt(NULL, 19, 10u) != 19u ||
        kn_asm_u32_find_lt(raw, 0, 127u) != 0u ||
        kn_asm_u32_find_lt(raw, 100, 0u) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint32_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t ti = 0; ti < 6; ti++) {
                uint32_t th = threshs[ti];
                for (size_t i = 0; i < n; i++) base[i] = th;
                base[-1] = 0u;
                base[n] = 0u;
                if (kn_asm_u32_find_lt(base, n, th) != n) mismatches++;
                if (n > 0 && th > 0u) {
                    size_t hit = n > 1 ? (n / 2) : 0;
                    base[hit] = th - 1u;
                    if (kn_u32_find_lt_scalar(base, n, th) != kn_asm_u32_find_lt(base, n, th)) {
                        mismatches++;
                    }
                    base[0] = 0u;
                    if (kn_asm_u32_find_lt(base, n, th) != 0u) mismatches++;
                }
            }
        }
    }
    uint32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 0x80000000u;
    big[max_n - 3u] = 0x7fffffffu;
    if (kn_asm_u32_find_lt(big, max_n, 0x80000000u) != max_n - 3u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_find_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    uint16_t *raw = (uint16_t *)malloc((max_n + 32u) * sizeof(uint16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint16_t threshs[6] = {
        0u, 1u, 0x7fffu, 0x8000u, 0xfffeu, 0xffffu
    };

    if (kn_asm_u16_find_gt(NULL, 0, 0u) != 0u ||
        kn_asm_u16_find_gt(NULL, 19, 10u) != 19u ||
        kn_asm_u16_find_gt(raw, 0, 127u) != 0u ||
        kn_asm_u16_find_gt(raw, 100, 0xffffu) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t ti = 0; ti < 6; ti++) {
                uint16_t th = threshs[ti];
                for (size_t i = 0; i < n; i++) base[i] = th;
                base[-1] = 0xffffu;
                base[n] = 0xffffu;
                if (kn_asm_u16_find_gt(base, n, th) != n) mismatches++;
                if (n > 0 && th < 0xffffu) {
                    size_t hit = n > 1 ? (n / 2) : 0;
                    base[hit] = (uint16_t)(th + 1u);
                    if (kn_u16_find_gt_scalar(base, n, th) != kn_asm_u16_find_gt(base, n, th)) {
                        mismatches++;
                    }
                    base[0] = 0xffffu;
                    if (kn_asm_u16_find_gt(base, n, th) != 0u) mismatches++;
                }
            }
        }
    }
    uint16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 0x7fffu;
    big[max_n - 5u] = 0x8000u;
    if (kn_asm_u16_find_gt(big, max_n, 0x7fffu) != max_n - 5u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_find_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    uint16_t *raw = (uint16_t *)malloc((max_n + 32u) * sizeof(uint16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const uint16_t threshs[6] = {
        0u, 1u, 0x7fffu, 0x8000u, 0xfffeu, 0xffffu
    };

    if (kn_asm_u16_find_lt(NULL, 0, 0u) != 0u ||
        kn_asm_u16_find_lt(NULL, 19, 10u) != 19u ||
        kn_asm_u16_find_lt(raw, 0, 127u) != 0u ||
        kn_asm_u16_find_lt(raw, 100, 0u) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        uint16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t ti = 0; ti < 6; ti++) {
                uint16_t th = threshs[ti];
                for (size_t i = 0; i < n; i++) base[i] = th;
                base[-1] = 0u;
                base[n] = 0u;
                if (kn_asm_u16_find_lt(base, n, th) != n) mismatches++;
                if (n > 0 && th > 0u) {
                    size_t hit = n > 1 ? (n / 2) : 0;
                    base[hit] = (uint16_t)(th - 1u);
                    if (kn_u16_find_lt_scalar(base, n, th) != kn_asm_u16_find_lt(base, n, th)) {
                        mismatches++;
                    }
                    base[0] = 0u;
                    if (kn_asm_u16_find_lt(base, n, th) != 0u) mismatches++;
                }
            }
        }
    }
    uint16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 0x8000u;
    big[max_n - 1u] = 0x7fffu;
    if (kn_asm_u16_find_lt(big, max_n, 0x8000u) != max_n - 1u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_count_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    int16_t *raw = (int16_t *)malloc((max_n + 32u) * sizeof(int16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int16_t threshs[6] = {
        -32768, -32767, -1, 0, 32766, 32767
    };

    if (kn_asm_i16_count_gt(NULL, 0, 0) != 0u ||
        kn_asm_i16_count_gt(NULL, 19, -10) != 0u ||
        kn_asm_i16_count_gt(raw, 0, 0) != 0u ||
        kn_asm_i16_count_gt(raw, 100, 32767) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)(rng_next() & 0xffffu);
            base[-1] = 32767;
            base[n] = 32767;
            for (size_t ti = 0; ti < 6; ti++) {
                int16_t th = threshs[ti];
                if (kn_i16_count_gt_scalar(base, n, th) != kn_asm_i16_count_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (int16_t)(rng_next() & 0xffffu);
    for (size_t ti = 0; ti < 6; ti++) {
        int16_t th = threshs[ti];
        if (kn_i16_count_gt_scalar(big, max_n, th) != kn_asm_i16_count_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_count_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    int16_t *raw = (int16_t *)malloc((max_n + 16u) * sizeof(int16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int16_t threshs[6] = {
        -32768, -32767, -1, 0, 32766, 32767
    };

    if (kn_asm_i16_count_lt(NULL, 0, 0) != 0u ||
        kn_asm_i16_count_lt(NULL, 19, -10) != 0u ||
        kn_asm_i16_count_lt(raw, 0, 0) != 0u ||
        kn_asm_i16_count_lt(raw, 100, -32768) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)(rng_next() & 0xffffu);
            base[-1] = -32768;
            base[n] = -32768;
            for (size_t ti = 0; ti < 6; ti++) {
                int16_t th = threshs[ti];
                if (kn_i16_count_lt_scalar(base, n, th) != kn_asm_i16_count_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (int16_t)(rng_next() & 0xffffu);
    for (size_t ti = 0; ti < 6; ti++) {
        int16_t th = threshs[ti];
        if (kn_i16_count_lt_scalar(big, max_n, th) != kn_asm_i16_count_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_find_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    int16_t *raw = (int16_t *)malloc((max_n + 16u) * sizeof(int16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int16_t threshs[6] = {
        -32768, -32767, -1, 0, 32766, 32767
    };

    if (kn_asm_i16_find_gt(NULL, 0, 0) != 0u ||
        kn_asm_i16_find_gt(NULL, 19, -10) != 19u ||
        kn_asm_i16_find_gt(raw, 0, 0) != 0u ||
        kn_asm_i16_find_gt(raw, 100, 32767) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = -32768;
            base[-1] = 32767;
            base[n] = 32767;
            if (kn_asm_i16_find_gt(base, n, -32768) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 123;
                if (kn_i16_find_gt_scalar(base, n, 122) != pos ||
                    kn_asm_i16_find_gt(base, n, 122) != pos) {
                    mismatches++;
                }
                base[pos] = -32768;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)(rng_next() & 0xffffu);
            for (size_t ti = 0; ti < 6; ti++) {
                int16_t th = threshs[ti];
                if (kn_i16_find_gt_scalar(base, n, th) != kn_asm_i16_find_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = -100;
    big[max_n - 1u] = 1;
    if (kn_asm_i16_find_gt(big, max_n, 0) != max_n - 1u) mismatches++;
    big[999u] = 32767;
    if (kn_asm_i16_find_gt(big, max_n, 100) != 999u) mismatches++;
    for (size_t ti = 0; ti < 6; ti++) {
        int16_t th = threshs[ti];
        if (kn_i16_find_gt_scalar(big, max_n, th) != kn_asm_i16_find_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_find_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 131072u;
    int16_t *raw = (int16_t *)malloc((max_n + 16u) * sizeof(int16_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int16_t threshs[6] = {
        -32768, -32767, -1, 0, 32766, 32767
    };

    if (kn_asm_i16_find_lt(NULL, 0, 0) != 0u ||
        kn_asm_i16_find_lt(NULL, 19, -10) != 19u ||
        kn_asm_i16_find_lt(raw, 0, 0) != 0u ||
        kn_asm_i16_find_lt(raw, 100, -32768) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int16_t *base = raw + off + 4;
        for (size_t n = 0; n <= 65; n++) {
            for (size_t i = 0; i < n; i++) base[i] = 32767;
            base[-1] = -32768;
            base[n] = -32768;
            if (kn_asm_i16_find_lt(base, n, 32767) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = -123;
                if (kn_i16_find_lt_scalar(base, n, -122) != pos ||
                    kn_asm_i16_find_lt(base, n, -122) != pos) {
                    mismatches++;
                }
                base[pos] = 32767;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)(rng_next() & 0xffffu);
            for (size_t ti = 0; ti < 6; ti++) {
                int16_t th = threshs[ti];
                if (kn_i16_find_lt_scalar(base, n, th) != kn_asm_i16_find_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 100;
    big[max_n - 1u] = -1;
    if (kn_asm_i16_find_lt(big, max_n, 0) != max_n - 1u) mismatches++;
    big[999u] = -32768;
    if (kn_asm_i16_find_lt(big, max_n, -100) != 999u) mismatches++;
    for (size_t ti = 0; ti < 6; ti++) {
        int16_t th = threshs[ti];
        if (kn_i16_find_lt_scalar(big, max_n, th) != kn_asm_i16_find_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_count_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int32_t threshs[6] = {
        INT32_MIN, INT32_MIN + 1, -1, 0, INT32_MAX - 1, INT32_MAX
    };

    if (kn_asm_i32_count_gt(NULL, 0, 0) != 0u ||
        kn_asm_i32_count_gt(NULL, 19, -10) != 0u ||
        kn_asm_i32_count_gt(raw, 0, 0) != 0u ||
        kn_asm_i32_count_gt(raw, 100, INT32_MAX) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int32_t *base = (int32_t *)((uint8_t *)raw + off + 16u);
        for (size_t n = 0; n <= 33; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            int32_t s = INT32_MAX;
            memcpy((uint8_t *)base - 4, &s, 4);
            memcpy(base + n, &s, 4);
            for (size_t ti = 0; ti < 6; ti++) {
                int32_t th = threshs[ti];
                if (kn_i32_count_gt_scalar(base, n, th) != kn_asm_i32_count_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (int32_t)rng_next();
    for (size_t ti = 0; ti < 6; ti++) {
        int32_t th = threshs[ti];
        if (kn_i32_count_gt_scalar(big, max_n, th) != kn_asm_i32_count_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_count_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int32_t threshs[6] = {
        INT32_MIN, INT32_MIN + 1, -1, 0, INT32_MAX - 1, INT32_MAX
    };

    if (kn_asm_i32_count_lt(NULL, 0, 0) != 0u ||
        kn_asm_i32_count_lt(NULL, 19, -10) != 0u ||
        kn_asm_i32_count_lt(raw, 0, 0) != 0u ||
        kn_asm_i32_count_lt(raw, 100, INT32_MIN) != 0u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int32_t *base = (int32_t *)((uint8_t *)raw + off + 16u);
        for (size_t n = 0; n <= 33; n++) {
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            int32_t s = INT32_MIN;
            memcpy((uint8_t *)base - 4, &s, 4);
            memcpy(base + n, &s, 4);
            for (size_t ti = 0; ti < 6; ti++) {
                int32_t th = threshs[ti];
                if (kn_i32_count_lt_scalar(base, n, th) != kn_asm_i32_count_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (int32_t)rng_next();
    for (size_t ti = 0; ti < 6; ti++) {
        int32_t th = threshs[ti];
        if (kn_i32_count_lt_scalar(big, max_n, th) != kn_asm_i32_count_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_find_gt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 65536u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) { *out_mismatches = 1; return 1; }
    static const int32_t threshs[6] = {
        INT32_MIN, INT32_MIN + 1, -1, 0, INT32_MAX - 1, INT32_MAX
    };

    if (kn_asm_i32_find_gt(NULL, 0, 0) != 0u ||
        kn_asm_i32_find_gt(NULL, 19, -10) != 19u ||
        kn_asm_i32_find_gt(raw, 0, 0) != 0u ||
        kn_asm_i32_find_gt(raw, 100, INT32_MAX) != 100u) {
        mismatches++;
    }
    for (size_t off = 0; off < 4; off++) {
        int32_t *base = (int32_t *)((uint8_t *)raw + off + 16u);
        for (size_t n = 0; n <= 33; n++) {
            for (size_t i = 0; i < n; i++) base[i] = INT32_MIN;
            int32_t s = INT32_MAX;
            memcpy((uint8_t *)base - 4, &s, 4);
            memcpy(base + n, &s, 4);
            if (kn_asm_i32_find_gt(base, n, INT32_MIN) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 777;
                if (kn_i32_find_gt_scalar(base, n, 776) != pos ||
                    kn_asm_i32_find_gt(base, n, 776) != pos) {
                    mismatches++;
                }
                base[pos] = INT32_MIN;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            for (size_t ti = 0; ti < 6; ti++) {
                int32_t th = threshs[ti];
                if (kn_i32_find_gt_scalar(base, n, th) != kn_asm_i32_find_gt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = -100;
    big[max_n - 1u] = 1;
    if (kn_asm_i32_find_gt(big, max_n, 0) != max_n - 1u) mismatches++;
    big[999u] = INT32_MAX;
    if (kn_asm_i32_find_gt(big, max_n, 100) != 999u) mismatches++;
    for (size_t ti = 0; ti < 6; ti++) {
        int32_t th = threshs[ti];
        if (kn_i32_find_gt_scalar(big, max_n, th) != kn_asm_i32_find_gt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_find_lt(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i32_find_lt(NULL, 0, 0) != 0u ||
        kn_asm_i32_find_lt(NULL, 19, -10) != 19u ||
        kn_asm_i32_find_lt(raw, 0, 0) != 0u ||
        kn_asm_i32_find_lt(raw, 100, INT32_MIN) != 100u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int32_t threshs[] = {INT32_MIN, INT32_MIN + 1, -777, 0, 777, INT32_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int32_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 777;
            if (kn_asm_i32_find_lt(base, n, INT32_MIN) != n) mismatches++;
            if (kn_asm_i32_find_lt(base, n, 777) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 776;
                if (kn_i32_find_lt_scalar(base, n, 777) != pos ||
                    kn_asm_i32_find_lt(base, n, 777) != pos) {
                    mismatches++;
                }
                base[pos] = 777;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            for (size_t ti = 0; ti < 6; ti++) {
                int32_t th = threshs[ti];
                if (kn_i32_find_lt_scalar(base, n, th) != kn_asm_i32_find_lt(base, n, th)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 100;
    big[max_n - 1u] = -1;
    if (kn_asm_i32_find_lt(big, max_n, 0) != max_n - 1u) mismatches++;
    big[999u] = INT32_MIN;
    if (kn_asm_i32_find_lt(big, max_n, -100) != 999u) mismatches++;
    for (size_t ti = 0; ti < 6; ti++) {
        int32_t th = threshs[ti];
        if (kn_i32_find_lt_scalar(big, max_n, th) != kn_asm_i32_find_lt(big, max_n, th)) {
            mismatches++;
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_sum(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i32_sum(NULL, 0) != 0 ||
        kn_asm_i32_sum(NULL, 19) != 0 ||
        kn_asm_i32_sum(raw, 0) != 0) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    for (size_t off = 0; off < 4u; off++) {
        int32_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = INT32_MAX;
            int64_t expected_max = (int64_t)n * (int64_t)INT32_MAX;
            if (kn_i32_sum_scalar(base, n) != expected_max ||
                kn_asm_i32_sum(base, n) != expected_max) {
                mismatches++;
            }
            for (size_t i = 0; i < n; i++) base[i] = INT32_MIN;
            int64_t expected_min = (int64_t)n * (int64_t)INT32_MIN;
            if (kn_i32_sum_scalar(base, n) != expected_min ||
                kn_asm_i32_sum(base, n) != expected_min) {
                mismatches++;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            if (kn_i32_sum_scalar(base, n) != kn_asm_i32_sum(base, n)) {
                mismatches++;
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (i & 1u) ? -1000000000 : 1000000000;
    if (kn_asm_i32_sum(big, max_n) != 0) mismatches++;
    big[999u] = INT32_MAX;
    if (kn_i32_sum_scalar(big, max_n) != kn_asm_i32_sum(big, max_n)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_eq_count(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i32_eq_count(NULL, 0, 0) != 0u ||
        kn_asm_i32_eq_count(NULL, 19, -10) != 0u ||
        kn_asm_i32_eq_count(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int32_t vals[] = {INT32_MIN, -777, 0, 777, INT32_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int32_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = (i % 3u == 0u) ? -777 : 123;
            for (size_t vi = 0; vi < 5; vi++) {
                int32_t v = vals[vi];
                if (kn_i32_eq_count_scalar(base, n, v) != kn_asm_i32_eq_count(base, n, v)) {
                    mismatches++;
                }
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int32_t v = vals[vi];
                if (kn_i32_eq_count_scalar(base, n, v) != kn_asm_i32_eq_count(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (i & 3u) == 1u ? INT32_MIN : 7;
    if (kn_asm_i32_eq_count(big, max_n, INT32_MIN) != max_n / 4u) mismatches++;
    if (kn_i32_eq_count_scalar(big, max_n, 7) != kn_asm_i32_eq_count(big, max_n, 7)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_find_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i32_find_eq(NULL, 0, 0) != 0u ||
        kn_asm_i32_find_eq(NULL, 19, -10) != 19u ||
        kn_asm_i32_find_eq(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int32_t vals[] = {INT32_MIN, -777, 0, 777, INT32_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int32_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 123;
            if (kn_asm_i32_find_eq(base, n, -777) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = -777;
                if (kn_i32_find_eq_scalar(base, n, -777) != pos ||
                    kn_asm_i32_find_eq(base, n, -777) != pos) {
                    mismatches++;
                }
                base[pos] = 123;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int32_t v = vals[vi];
                if (kn_i32_find_eq_scalar(base, n, v) != kn_asm_i32_find_eq(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 100;
    big[max_n - 1u] = INT32_MIN;
    if (kn_asm_i32_find_eq(big, max_n, INT32_MIN) != max_n - 1u) mismatches++;
    big[999u] = -42;
    if (kn_asm_i32_find_eq(big, max_n, -42) != 999u) mismatches++;
    if (kn_i32_find_eq_scalar(big, max_n, 777) != kn_asm_i32_find_eq(big, max_n, 777)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i32_find_ne(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int32_t *raw = (int32_t *)malloc((max_n + 16u) * sizeof(int32_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i32_find_ne(NULL, 0, 0) != 0u ||
        kn_asm_i32_find_ne(NULL, 19, -10) != 19u ||
        kn_asm_i32_find_ne(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int32_t vals[] = {INT32_MIN, -777, 0, 777, INT32_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int32_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = -777;
            if (kn_asm_i32_find_ne(base, n, -777) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 123;
                if (kn_i32_find_ne_scalar(base, n, -777) != pos ||
                    kn_asm_i32_find_ne(base, n, -777) != pos) {
                    mismatches++;
                }
                base[pos] = -777;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int32_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int32_t v = vals[vi];
                if (kn_i32_find_ne_scalar(base, n, v) != kn_asm_i32_find_ne(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int32_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = INT32_MIN;
    if (kn_asm_i32_find_ne(big, max_n, INT32_MIN) != max_n) mismatches++;
    big[max_n - 1u] = 5;
    if (kn_asm_i32_find_ne(big, max_n, INT32_MIN) != max_n - 1u) mismatches++;
    big[999u] = -42;
    if (kn_asm_i32_find_ne(big, max_n, INT32_MIN) != 999u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_eq_count(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int16_t *raw = (int16_t *)malloc((max_n + 32u) * sizeof(int16_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i16_eq_count(NULL, 0, 0) != 0u ||
        kn_asm_i16_eq_count(NULL, 19, -10) != 0u ||
        kn_asm_i16_eq_count(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int16_t vals[] = {INT16_MIN, -777, 0, 777, INT16_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int16_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = (i % 3u == 0u) ? (int16_t)-777 : (int16_t)123;
            for (size_t vi = 0; vi < 5; vi++) {
                int16_t v = vals[vi];
                if (kn_i16_eq_count_scalar(base, n, v) != kn_asm_i16_eq_count(base, n, v)) {
                    mismatches++;
                }
            }
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int16_t v = vals[vi];
                if (kn_i16_eq_count_scalar(base, n, v) != kn_asm_i16_eq_count(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = (i & 3u) == 1u ? INT16_MIN : 7;
    if (kn_asm_i16_eq_count(big, max_n, INT16_MIN) != max_n / 4u) mismatches++;
    if (kn_i16_eq_count_scalar(big, max_n, 7) != kn_asm_i16_eq_count(big, max_n, 7)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_find_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int16_t *raw = (int16_t *)malloc((max_n + 32u) * sizeof(int16_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i16_find_eq(NULL, 0, 0) != 0u ||
        kn_asm_i16_find_eq(NULL, 19, -10) != 19u ||
        kn_asm_i16_find_eq(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int16_t vals[] = {INT16_MIN, -777, 0, 777, INT16_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int16_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 123;
            if (kn_asm_i16_find_eq(base, n, -777) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = -777;
                if (kn_i16_find_eq_scalar(base, n, -777) != pos ||
                    kn_asm_i16_find_eq(base, n, -777) != pos) {
                    mismatches++;
                }
                base[pos] = 123;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int16_t v = vals[vi];
                if (kn_i16_find_eq_scalar(base, n, v) != kn_asm_i16_find_eq(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = 100;
    big[max_n - 1u] = INT16_MIN;
    if (kn_asm_i16_find_eq(big, max_n, INT16_MIN) != max_n - 1u) mismatches++;
    big[999u] = -42;
    if (kn_asm_i16_find_eq(big, max_n, -42) != 999u) mismatches++;
    if (kn_i16_find_eq_scalar(big, max_n, 777) != kn_asm_i16_find_eq(big, max_n, 777)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_i16_find_ne(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    int16_t *raw = (int16_t *)malloc((max_n + 32u) * sizeof(int16_t));
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_i16_find_ne(NULL, 0, 0) != 0u ||
        kn_asm_i16_find_ne(NULL, 19, -10) != 19u ||
        kn_asm_i16_find_ne(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 127, 257};
    static const int16_t vals[] = {INT16_MIN, -777, 0, 777, INT16_MAX};
    for (size_t off = 0; off < 4u; off++) {
        int16_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = -777;
            if (kn_asm_i16_find_ne(base, n, -777) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 123;
                if (kn_i16_find_ne_scalar(base, n, -777) != pos ||
                    kn_asm_i16_find_ne(base, n, -777) != pos) {
                    mismatches++;
                }
                base[pos] = -777;
            }
            for (size_t i = 0; i < n; i++) base[i] = (int16_t)rng_next();
            for (size_t vi = 0; vi < 5; vi++) {
                int16_t v = vals[vi];
                if (kn_i16_find_ne_scalar(base, n, v) != kn_asm_i16_find_ne(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    int16_t *big = raw + 5;
    for (size_t i = 0; i < max_n; i++) big[i] = INT16_MIN;
    if (kn_asm_i16_find_ne(big, max_n, INT16_MIN) != max_n) mismatches++;
    big[max_n - 1u] = 5;
    if (kn_asm_i16_find_ne(big, max_n, INT16_MIN) != max_n - 1u) mismatches++;
    big[999u] = -42;
    if (kn_asm_i16_find_ne(big, max_n, INT16_MIN) != 999u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_find_ne(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    uint8_t *raw = (uint8_t *)malloc(max_n + 64u);
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_byte_find_ne(NULL, 0, 0) != 0u ||
        kn_asm_byte_find_ne(NULL, 19, 0x5au) != 19u ||
        kn_asm_byte_find_ne(raw, 0, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 7, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 127, 257};
    static const uint8_t vals[] = {0x00u, 0x5au, 0x80u, 0xffu};
    for (size_t off = 0; off < 16u; off++) {
        uint8_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 0x5au;
            if (kn_asm_byte_find_ne(base, n, 0x5au) != n) mismatches++;
            for (size_t pos = 0; pos < n; pos++) {
                base[pos] = 0xa5u;
                if (kn_byte_find_ne_scalar(base, n, 0x5au) != pos ||
                    kn_asm_byte_find_ne(base, n, 0x5au) != pos) {
                    mismatches++;
                }
                base[pos] = 0x5au;
            }
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xffu);
            for (size_t vi = 0; vi < 4; vi++) {
                uint8_t v = vals[vi];
                if (kn_byte_find_ne_scalar(base, n, v) != kn_asm_byte_find_ne(base, n, v)) {
                    mismatches++;
                }
            }
        }
    }
    uint8_t *big = raw + 7;
    for (size_t i = 0; i < max_n; i++) big[i] = 0xeeu;
    if (kn_asm_byte_find_ne(big, max_n, 0xeeu) != max_n) mismatches++;
    big[max_n - 1u] = 0x01u;
    if (kn_asm_byte_find_ne(big, max_n, 0xeeu) != max_n - 1u) mismatches++;
    big[999u] = 0x00u;
    if (kn_asm_byte_find_ne(big, max_n, 0xeeu) != 999u) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_sum_u64(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    uint8_t *raw = (uint8_t *)malloc(max_n + 64u);
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_byte_sum_u64(NULL, 0) != 0u ||
        kn_asm_byte_sum_u64(NULL, 19) != 0u ||
        kn_asm_byte_sum_u64(raw, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 3, 7, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 127, 257};
    for (size_t off = 0; off < 16u; off++) {
        uint8_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 255u;
            uint64_t expected = (uint64_t)n * 255u;
            if (kn_byte_sum_u64_scalar(base, n) != expected ||
                kn_asm_byte_sum_u64(base, n) != expected) {
                mismatches++;
            }
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xffu);
            if (kn_byte_sum_u64_scalar(base, n) != kn_asm_byte_sum_u64(base, n)) {
                mismatches++;
            }
        }
    }
    uint8_t *big = raw + 7;
    for (size_t i = 0; i < max_n; i++) big[i] = (uint8_t)(i & 0xffu);
    if (kn_byte_sum_u64_scalar(big, max_n) != kn_asm_byte_sum_u64(big, max_n)) mismatches++;
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_byte_find_eq(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    uint8_t *raw = (uint8_t *)malloc(max_n + 64u);
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_byte_find_eq(NULL, 0, 0x5au) != 0u ||
        kn_asm_byte_find_eq(NULL, 10, 0x5au) != 10u ||
        kn_asm_byte_find_eq(raw, 0, 0x5au) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 7, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, 256, 257, 1024};
    for (size_t off = 0; off < 16u; off += 3u) {
        uint8_t *base = raw + off;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            const size_t n = lens[li];
            memset(base, 0x33, n);
            if (kn_asm_byte_find_eq(base, n, 0xa5u) != n ||
                kn_byte_find_eq_scalar(base, n, 0xa5u) != n) {
                mismatches++;
            }
            const size_t hit_positions[4] = {0u, n / 2u, n - 1u, (n > 17u) ? 17u : 0u};
            for (int hi = 0; hi < 4; hi++) {
                const size_t pos = hit_positions[hi];
                memset(base, 0x33, n);
                base[pos] = 0xa5u;
                if (kn_byte_find_eq_scalar(base, n, 0xa5u) != pos ||
                    kn_asm_byte_find_eq(base, n, 0xa5u) != pos) {
                    mismatches++;
                }
            }
            for (size_t i = 0; i < n; i++) base[i] = (uint8_t)(rng_next() & 0xffu);
            const uint8_t needle = (uint8_t)(rng_next() & 0xffu);
            if (kn_byte_find_eq_scalar(base, n, needle) != kn_asm_byte_find_eq(base, n, needle)) {
                mismatches++;
            }
        }
    }
    free(raw);
    *out_mismatches = mismatches;
    return mismatches != 0 ? 1 : 0;
}

static int test_u16_sum_u64(uint32_t *out_mismatches) {
    uint32_t mismatches = 0;
    const size_t max_n = 4096u;
    uint8_t *raw = (uint8_t *)malloc(max_n * 2u + 64u);
    if (!raw) {
        *out_mismatches = 1;
        return 1;
    }
    if (kn_asm_u16_sum_u64(NULL, 0) != 0u ||
        kn_asm_u16_sum_u64(NULL, 10) != 0u ||
        kn_asm_u16_sum_u64((const uint16_t *)raw, 0) != 0u) {
        mismatches++;
    }
    static const size_t lens[] = {1, 2, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, 256, 257, 1024};
    for (size_t off = 0; off < 16u; off += 3u) {
        uint16_t *base = (uint16_t *)(raw + off);
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            const size_t n = lens[li];
            for (size_t i = 0; i < n; i++) base[i] = 0xffffu;
            const uint64_t exp_max = (uint64_t)n * 65535u;
            if (kn_u16_sum_u64_scalar(base, n) != exp_max ||
                kn_asm_u16_sum_u64(base, n) != exp_max) {
                mismatches++;
            }
            for (size_t i = 0; i < n; i++) base[i] = 0x8000u;
            const uint64_t exp_hb = (uint64_t)n * 32768u;
            if (kn_u16_sum_u64_scalar(base, n) != exp_hb ||
                kn_asm_u16_sum_u64(base, n) != exp_hb) {
                mismatches++;
            }
            for (size_t i = 0; i < n; i++) base[i] = (uint16_t)(rng_next() & 0xffffu);
            if (kn_u16_sum_u64_scalar(base, n) != kn_asm_u16_sum_u64(base, n)) {
                mismatches++;
            }
        }
    }
    uint16_t *big = (uint16_t *)(raw + 6u);
    for (size_t i = 0; i < max_n; i++) big[i] = (uint16_t)(0x8000u + (i & 0x7fffu));
    if (kn_u16_sum_u64_scalar(big, max_n) != kn_asm_u16_sum_u64(big, max_n)) mismatches++;
    free(raw);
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

    /* 4b. ws_mask_copy (4 KiB and 64 KiB) */
    {
        uint8_t *src = (uint8_t *)malloc(65536);
        uint8_t *dst = (uint8_t *)malloc(65536);
        if (src && dst) {
            for (size_t i = 0; i < 65536; i++) src[i] = (uint8_t)(rng_next() & 0xffu);
            for (int s = 0; s < 2; s++) {
                size_t sz = sizes[s];
                int iters = ws_iters[s];
                uint32_t mask = 0x13579bdfu;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_ws_mask_copy_scalar(dst, src, sz, mask + (uint32_t)i);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= dst[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_ws_mask_copy(dst, src, sz, mask + (uint32_t)i);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= dst[0];
                printf("BENCH ws_mask_copy_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(src);
        free(dst);
    }

    /* 5. aabb_overlap4 */
    {
        float qmin[3] = {0.5f, 0.0f, -1.5f};
        float qmax[3] = {2.5f, 11.0f, 1.5f};
        float minx[4] = {1.0f, 5.0f, -4.0f, 0.0f};
        float maxx[4] = {3.0f, 7.0f, -2.0f, 1.0f};
        float miny[4] = {-1.0f, 0.0f, 0.0f, 12.0f};
        float maxy[4] = {5.0f, 10.0f, 10.0f, 15.0f};
        float minz[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
        float maxz[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        uint32_t acc = 0;
        const int iters = 4000000;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            qmin[0] = (float)(i & 7) * 0.25f;
            acc ^= kn_aabb_overlap4_scalar(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;

        acc = 0;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            qmin[0] = (float)(i & 7) * 0.25f;
            acc ^= kn_asm_aabb_overlap4(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        printf("BENCH aabb_overlap4: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 6. vec3_dist_sq4 */
    {
        float p[3] = {1.0f, 2.0f, -3.0f};
        float px[4] = {4.0f, 12.0f, -2.0f, 50.0f};
        float py[4] = {5.0f, 2.0f, 1.0f, 10.0f};
        float pz[4] = {-1.0f, -3.0f, -5.0f, 20.0f};
        float d2[4];
        uint32_t acc = 0;
        const int iters = 4000000;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            p[0] = (float)(i & 7) * 0.5f;
            acc ^= kn_vec3_dist_sq4_scalar(p, px, py, pz, 100.0f, d2);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += d2[0];

        acc = 0;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            p[0] = (float)(i & 7) * 0.5f;
            acc ^= kn_asm_vec3_dist_sq4(p, px, py, pz, 100.0f, d2);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += d2[0];
        printf("BENCH vec3_dist_sq4: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 7. vel_integrate_batch (4096 entities) */
    {
        const size_t n = 4096;
        float *vbuf = (float *)malloc(n * 6 * sizeof(float));
        if (vbuf) {
            float *px = vbuf + 0 * n, *py = vbuf + 1 * n, *pz = vbuf + 2 * n;
            float *vx = vbuf + 3 * n, *vy = vbuf + 4 * n, *vz = vbuf + 5 * n;
            for (size_t i = 0; i < n * 6; i++) vbuf[i] = rng_f32(-5.0f, 5.0f);
            const int iters = 20000;
            double t0 = now_ns();
            for (int i = 0; i < iters; i++) {
                kn_vel_integrate_batch_scalar(px, py, pz, vx, vy, vz, n, 1.0f / 60.0f, -9.81f, 0.99f);
            }
            double t_scalar = (now_ns() - t0) / (double)iters;
            g_sink_f32 += py[0];

            for (size_t i = 0; i < n * 6; i++) vbuf[i] = rng_f32(-5.0f, 5.0f);
            t0 = now_ns();
            for (int i = 0; i < iters; i++) {
                kn_asm_vel_integrate_batch(px, py, pz, vx, vy, vz, n, 1.0f / 60.0f, -9.81f, 0.99f);
            }
            double t_asm = (now_ns() - t0) / (double)iters;
            g_sink_f32 += py[0];
            printf("BENCH vel_integrate_4096: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
                   t_scalar, t_asm, t_scalar / t_asm);
            free(vbuf);
        }
    }

    /* 8. quat_mul4 */
    {
        float ax[4] = {0.1f, -0.3f, 0.5f, 0.2f}, ay[4] = {0.4f, 0.2f, -0.1f, -0.6f};
        float az[4] = {-0.2f, 0.5f, 0.3f, 0.1f}, aw[4] = {0.8f, 0.7f, 0.6f, 0.9f};
        float bx[4] = {-0.2f, 0.4f, 0.1f, -0.3f}, by[4] = {0.3f, -0.5f, 0.2f, 0.4f};
        float bz[4] = {0.5f, 0.1f, -0.4f, 0.2f}, bw[4] = {0.7f, 0.8f, 0.9f, 0.6f};
        float ox[4], oy[4], oz[4], ow[4];
        const int iters = 4000000;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_quat_mul4_scalar(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
            ax[0] = ox[0] * 0.5f;
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_f32 += ow[0];

        ax[0] = 0.1f;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_asm_quat_mul4(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
            ax[0] = ox[0] * 0.5f;
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_f32 += ow[0];
        printf("BENCH quat_mul4:   scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 9. pcm_mix_clamp (4096 and 16384 floats) */
    {
        const size_t psizes[2] = {4096, 16384};
        const int piters[2] = {50000, 10000};
        float *dst = (float *)malloc(16384 * sizeof(float));
        float *src = (float *)malloc(16384 * sizeof(float));
        if (dst && src) {
            for (size_t i = 0; i < 16384; i++) {
                dst[i] = rng_f32(-0.8f, 0.8f);
                src[i] = rng_f32(-0.8f, 0.8f);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = psizes[s];
                int iters = piters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_pcm_mix_clamp_scalar(dst, src, sz, 0.5f);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_f32 += dst[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_pcm_mix_clamp(dst, src, sz, 0.5f);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_f32 += dst[0];
                printf("BENCH pcm_mix_clamp_%zu: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
                       sz, t_scalar, t_asm, t_scalar / t_asm);
            }
        }
        free(dst); free(src);
    }

    /* 10. delta_xor (4 KiB and 64 KiB) */
    {
        const size_t xsizes[2] = {4096, 65536};
        const int xiters[2] = {50000, 5000};
        uint8_t *cur = (uint8_t *)malloc(65536);
        uint8_t *prev = (uint8_t *)malloc(65536);
        uint8_t *dst = (uint8_t *)malloc(65536);
        if (cur && prev && dst) {
            for (size_t i = 0; i < 65536; i++) {
                cur[i] = (uint8_t)(rng_next() & 0xffu);
                prev[i] = (uint8_t)(rng_next() & 0xffu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = xsizes[s];
                int iters = xiters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_delta_xor_scalar(dst, cur, prev, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= dst[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_delta_xor(dst, cur, prev, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= dst[0];
                printf("BENCH delta_xor_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(cur); free(prev); free(dst);
    }

    /* 11. pcm_f32_to_s16 (1024 and 16384 floats) */
    {
        const size_t fsizes[2] = {1024, 16384};
        const int fiters[2] = {100000, 10000};
        float *src = (float *)malloc(16384 * sizeof(float));
        int16_t *dst = (int16_t *)malloc(16384 * sizeof(int16_t));
        if (src && dst) {
            for (size_t i = 0; i < 16384; i++) {
                src[i] = rng_f32(-1.2f, 1.2f);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = fsizes[s];
                int iters = fiters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_pcm_f32_to_s16_scalar(dst, src, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint16_t)dst[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_pcm_f32_to_s16(dst, src, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint16_t)dst[0];
                printf("BENCH pcm_f32_to_s16_%zu: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
                       sz, t_scalar, t_asm, t_scalar / t_asm);
            }
        }
        free(src); free(dst);
    }

    /* 12. vec3_dot_norm4 */
    {
        float ax[4] = {1.2f, -3.4f, 0.0f, 5.1f};
        float ay[4] = {-2.3f, 4.1f, 0.0f, -1.7f};
        float az[4] = {3.7f, 0.5f, 0.0f, 2.9f};
        float bx[4] = {0.4f, 2.2f, -1.0f, 0.8f};
        float by[4] = {1.5f, -0.7f, 2.0f, 3.3f};
        float bz[4] = {-0.9f, 1.3f, 0.5f, -2.1f};
        float dot[4], nx[4], ny[4], nz[4];
        uint32_t acc = 0;
        const int iters = 4000000;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            ax[0] = (float)((i & 7) + 1) * 0.5f;
            acc ^= kn_vec3_dot_norm4_scalar(ax, ay, az, bx, by, bz, dot, nx, ny, nz);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += dot[0] + nx[0];

        acc = 0;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            ax[0] = (float)((i & 7) + 1) * 0.5f;
            acc ^= kn_asm_vec3_dot_norm4(ax, ay, az, bx, by, bz, dot, nx, ny, nz);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += dot[0] + nx[0];
        printf("BENCH vec3_dot_norm4: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 13. mat4_invert */
    {
        float m[16] = {
            0.8660254f, -0.5f, 0.0f, 12.5f,
            0.5f,  0.8660254f, 0.0f, -4.25f,
            0.0f,  0.0f,       1.0f, 33.0f,
            0.0f,  0.0f,       0.0f,  1.0f
        };
        float out[16];
        const int iters = 2000000;
        int acc = 0;
        for (int i = 0; i < 10000; i++) {
            acc += kn_mat4_invert_scalar(out, m);
            m[3] = 12.5f + out[0] * 1e-4f;
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc += kn_mat4_invert_scalar(out, m);
            m[3] = 12.5f + out[0] * 1e-4f;
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= (uint32_t)acc;
        g_sink_f32 += out[15];

        m[3] = 12.5f;
        acc = 0;
        for (int i = 0; i < 10000; i++) {
            acc += kn_asm_mat4_invert(out, m);
            m[3] = 12.5f + out[0] * 1e-4f;
        }
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            acc += kn_asm_mat4_invert(out, m);
            m[3] = 12.5f + out[0] * 1e-4f;
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= (uint32_t)acc;
        g_sink_f32 += out[15];
        printf("BENCH mat4_invert: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 14. vec3_lerp_batch (1024 and 4096 vec3s) */
    {
        const size_t lsizes[2] = {1024, 4096};
        const int liters[2] = {100000, 20000};
        const size_t max_n = 4096 * 3;
        float *a = (float *)malloc(max_n * sizeof(float));
        float *b = (float *)malloc(max_n * sizeof(float));
        float *out = (float *)malloc(max_n * sizeof(float));
        if (a && b && out) {
            for (size_t i = 0; i < max_n; i++) {
                a[i] = rng_f32(-10.0f, 10.0f);
                b[i] = rng_f32(-10.0f, 10.0f);
            }
            for (int s = 0; s < 2; s++) {
                size_t cnt = lsizes[s];
                int iters = liters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_vec3_lerp_batch_scalar(out, a, b, 0.35f, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_f32 += out[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_vec3_lerp_batch(out, a, b, 0.35f, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_f32 += out[0];
                printf("BENCH vec3_lerp_%zu: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
                       cnt, t_scalar, t_asm, t_scalar / t_asm);
            }
        }
        free(a); free(b); free(out);
    }

    /* 15. ray_obb4 */
    {
        KnObb4Soa boxes;
        float angles[4] = {0.0f, 0.78539816f, -0.52359878f, 1.2f};
        for (int i = 0; i < 4; i++) {
            boxes.center_x[i] = 6.0f + (float)i * 2.0f;
            boxes.center_z[i] = (float)(i - 1) * 0.5f;
            boxes.cos_y[i] = cosf(angles[i]);
            boxes.sin_y[i] = sinf(angles[i]);
            boxes.half_x[i] = 1.5f;
            boxes.half_z[i] = 1.0f;
            boxes.min_y[i] = -1.0f;
            boxes.max_y[i] = 2.0f;
        }
        float origin[3] = {0.0f, 0.5f, 0.0f};
        float dir[3] = {0.98f, 0.1f, 0.15f};
        float t_out[4];
        const int iters = 2000000;
        uint32_t acc = 0;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            origin[1] = 0.5f + (float)(i & 3) * 0.01f;
            acc ^= kn_ray_obb4_scalar(origin, dir, &boxes, 100.0f, t_out);
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += t_out[0];

        acc = 0;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            origin[1] = 0.5f + (float)(i & 3) * 0.01f;
            acc ^= kn_asm_ray_obb4(origin, dir, &boxes, 100.0f, t_out);
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_u32 ^= acc;
        g_sink_f32 += t_out[0];
        printf("BENCH ray_obb4:    scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 16. aabb_sweep_batch (1024 and 4096 boxes) */
    {
        const size_t ssizes[2] = {1024, 4096};
        const int siters[2] = {50000, 10000};
        const size_t max_n = 4096;
        float *buf = (float *)malloc(max_n * 6 * sizeof(float));
        uint8_t *hits = (uint8_t *)malloc(max_n);
        if (buf && hits) {
            float *minx = buf + 0 * max_n, *miny = buf + 1 * max_n, *minz = buf + 2 * max_n;
            float *maxx = buf + 3 * max_n, *maxy = buf + 4 * max_n, *maxz = buf + 5 * max_n;
            for (size_t i = 0; i < max_n; i++) {
                float cx = rng_f32(-60.0f, 60.0f), cy = rng_f32(-20.0f, 20.0f), cz = rng_f32(-60.0f, 60.0f);
                float hx = rng_f32(0.5f, 3.0f), hy = rng_f32(0.5f, 3.0f), hz = rng_f32(0.5f, 3.0f);
                minx[i] = cx - hx; maxx[i] = cx + hx;
                miny[i] = cy - hy; maxy[i] = cy + hy;
                minz[i] = cz - hz; maxz[i] = cz + hz;
            }
            float qmin[3] = {-0.5f, -0.5f, -0.5f};
            float qmax[3] = { 0.5f,  0.5f,  0.5f};
            float delta[3] = {12.0f, -1.5f, 8.0f};
            for (int s = 0; s < 2; s++) {
                size_t cnt = ssizes[s];
                int iters = siters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_aabb_sweep_batch_scalar(qmin, qmax, delta, minx, miny, minz, maxx, maxy, maxz, cnt, hits);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ hits[0];

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_aabb_sweep_batch(qmin, qmax, delta, minx, miny, minz, maxx, maxy, maxz, cnt, hits);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ hits[0];
                printf("BENCH aabb_sweep_%zu: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
                       cnt, t_scalar, t_asm, t_scalar / t_asm);
            }
        }
        free(buf); free(hits);
    }

    /* 17. quat_slerp4 */
    {
        float ax[4] = {0.1f, -0.3f, 0.5f, 0.2f}, ay[4] = {0.4f, 0.2f, -0.1f, -0.6f};
        float az[4] = {-0.2f, 0.5f, 0.3f, 0.1f}, aw[4] = {0.8f, 0.7f, 0.6f, 0.9f};
        float bx[4] = {-0.2f, 0.4f, 0.1f, -0.3f}, by[4] = {0.3f, -0.5f, 0.2f, 0.4f};
        float bz[4] = {0.5f, 0.1f, -0.4f, 0.2f}, bw[4] = {0.7f, -0.8f, 0.9f, 0.6f};
        float ox[4], oy[4], oz[4], ow[4];
        const int iters = 1000000;
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            float t = (float)(i & 15) * (1.0f / 16.0f);
            kn_quat_slerp4_scalar(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw, t);
            ax[0] = ox[0];
        }
        double t_scalar = (now_ns() - t0) / (double)iters;
        g_sink_f32 += ow[0];

        ax[0] = 0.1f;
        t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            float t = (float)(i & 15) * (1.0f / 16.0f);
            kn_asm_quat_slerp4(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw, t);
            ax[0] = ox[0];
        }
        double t_asm = (now_ns() - t0) / (double)iters;
        g_sink_f32 += ow[0];
        printf("BENCH quat_slerp4: scalar=%.2f ns/op  asm=%.2f ns/op  speedup=%.2fx\n",
               t_scalar, t_asm, t_scalar / t_asm);
    }

    /* 18. utf8_valid (4 KiB and 64 KiB, pure ASCII and mixed UTF-8) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint8_t *ubuf_ascii = (uint8_t *)malloc(65536);
        uint8_t *ubuf_mixed = (uint8_t *)malloc(65536);
        if (ubuf_ascii && ubuf_mixed) {
            for (size_t i = 0; i < 65536; i++) {
                ubuf_ascii[i] = (uint8_t)(0x20u + (i % 95u));
            }
            static const uint8_t sample[] =
                "hello world \xC3\xA9\xC3\xB1 \xE2\x82\xAC \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x98\x80 ";
            size_t slen = sizeof(sample) - 1;
            size_t p = 0;
            while (p + slen <= 65536) {
                memcpy(ubuf_mixed + p, sample, slen);
                p += slen;
            }
            while (p < 65536) ubuf_mixed[p++] = 'a';

            for (int kind = 0; kind < 2; kind++) {
                const uint8_t *buf = kind == 0 ? ubuf_ascii : ubuf_mixed;
                const char *label = kind == 0 ? "ascii" : "mixed";
                for (int s = 0; s < 2; s++) {
                    size_t sz = usizes[s];
                    int iters = uiters[s];
                    uint32_t acc = 0;
                    double t0 = now_ns();
                    for (int i = 0; i < iters; i++) {
                        acc += (uint32_t)kn_utf8_valid_scalar(buf, sz);
                    }
                    double t_scalar = (now_ns() - t0) / (double)iters;
                    g_sink_u32 ^= acc;

                    acc = 0;
                    t0 = now_ns();
                    for (int i = 0; i < iters; i++) {
                        acc += (uint32_t)kn_asm_utf8_valid(buf, sz);
                    }
                    double t_asm = (now_ns() - t0) / (double)iters;
                    g_sink_u32 ^= acc;
                    printf("BENCH utf8_valid_%s_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                           label, sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
                }
            }
        }
        free(ubuf_ascii);
        free(ubuf_mixed);
    }

    /* 19. hex_encode (4 KiB and 64 KiB) */
    {
        const size_t hsizes[2] = {4096, 65536};
        const int hiters[2] = {50000, 5000};
        uint8_t *hin = (uint8_t *)malloc(65536);
        char *hout = (char *)malloc(65536 * 2);
        if (hin && hout) {
            for (size_t i = 0; i < 65536; i++) {
                hin[i] = (uint8_t)(rng_next() & 0xffu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = hsizes[s];
                int iters = hiters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_hex_encode_scalar(hout, hin, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint8_t)hout[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_hex_encode(hout, hin, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint8_t)hout[0];
                printf("BENCH hex_encode_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(hin);
        free(hout);
    }

    /* 20. hex_decode (4 KiB and 64 KiB output bytes; 8 KiB / 128 KiB ASCII hex input) */
    {
        const size_t hsizes[2] = {4096, 65536};
        const int hiters[2] = {50000, 5000};
        uint8_t *raw = (uint8_t *)malloc(65536);
        char *hx = (char *)malloc(65536 * 2);
        uint8_t *out = (uint8_t *)malloc(65536);
        if (raw && hx && out) {
            for (size_t i = 0; i < 65536; i++) {
                raw[i] = (uint8_t)(rng_next() & 0xffu);
            }
            kn_asm_hex_encode(hx, raw, 65536);
            for (int s = 0; s < 2; s++) {
                size_t sz = hsizes[s];
                size_t hlen = sz * 2;
                int iters = hiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_hex_decode_scalar(out, hx, hlen);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_hex_decode(out, hx, hlen);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];
                printf("BENCH hex_decode_%zu: scalar=%.2f ns/op (%.2f GB/s in)  asm=%.2f ns/op (%.2f GB/s in)  speedup=%.2fx\n",
                       sz, t_scalar, (double)hlen / t_scalar, t_asm, (double)hlen / t_asm, t_scalar / t_asm);
            }
        }
        free(raw); free(hx); free(out);
    }

    /* 21. base64_encode (4 KiB and 64 KiB) */
    {
        const size_t bsizes[2] = {4096, 65536};
        const int biters[2] = {50000, 5000};
        uint8_t *bin = (uint8_t *)malloc(65536);
        char *bout = (char *)malloc(((65536 + 2) / 3) * 4);
        if (bin && bout) {
            for (size_t i = 0; i < 65536; i++) {
                bin[i] = (uint8_t)(rng_next() & 0xffu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = bsizes[s];
                int iters = biters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_base64_encode_scalar(bout, bin, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint8_t)bout[0];

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_base64_encode(bout, bin, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(uint8_t)bout[0];
                printf("BENCH base64_encode_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(bin); free(bout);
    }

    /* 22. base64_decode (4 KiB and 64 KiB decoded bytes) */
    {
        const size_t bsizes[2] = {4096, 65536};
        const int biters[2] = {50000, 5000};
        uint8_t *orig = (uint8_t *)malloc(65536);
        char *b64 = (char *)malloc(((65536 + 2) / 3) * 4);
        uint8_t *out = (uint8_t *)malloc(65536);
        if (orig && b64 && out) {
            for (size_t i = 0; i < 65536; i++) {
                orig[i] = (uint8_t)(rng_next() & 0xffu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = bsizes[s];
                size_t slen = ((sz + 2) / 3) * 4;
                int iters = biters[s];
                kn_asm_base64_encode(b64, orig, sz);
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_base64_decode_scalar(out, b64, slen);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_base64_decode(out, b64, slen);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];
                printf("BENCH base64_decode_%zu: scalar=%.2f ns/op (%.2f GB/s in)  asm=%.2f ns/op (%.2f GB/s in)  speedup=%.2fx\n",
                       sz, t_scalar, (double)slen / t_scalar, t_asm, (double)slen / t_asm, t_scalar / t_asm);
            }
        }
        free(orig); free(b64); free(out);
    }

    /* 23. base64url_decode (4 KiB and 64 KiB decoded bytes) */
    {
        const size_t bsizes[2] = {4096, 65536};
        const int biters[2] = {50000, 5000};
        uint8_t *orig = (uint8_t *)malloc(65536);
        char *b64 = (char *)malloc(((65536 + 2) / 3) * 4);
        uint8_t *out = (uint8_t *)malloc(65536);
        if (orig && b64 && out) {
            for (size_t i = 0; i < 65536; i++) {
                orig[i] = (uint8_t)(rng_next() & 0xffu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = bsizes[s];
                size_t slen = ((sz + 2) / 3) * 4;
                int iters = biters[s];
                kn_asm_base64_encode(b64, orig, sz);
                std_to_url_b64(b64, slen);
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_base64url_decode_scalar(out, b64, slen);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_base64url_decode(out, b64, slen);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc ^ out[0];
                printf("BENCH base64url_decode_%zu: scalar=%.2f ns/op (%.2f GB/s in)  asm=%.2f ns/op (%.2f GB/s in)  speedup=%.2fx\n",
                       sz, t_scalar, (double)slen / t_scalar, t_asm, (double)slen / t_asm, t_scalar / t_asm);
            }
        }
        free(orig); free(b64); free(out);
    }

    /* 24. json_escape_scan (4 KiB and 64 KiB clean strings) */
    {
        const size_t jsizes[2] = {4096, 65536};
        const int jiters[2] = {100000, 10000};
        char *jbuf = (char *)malloc(65536);
        if (jbuf) {
            for (size_t i = 0; i < 65536; i++) {
                uint8_t c = (uint8_t)(0x20u + (i % 95u));
                if (c == '"' || c == '\\') c = 'z';
                jbuf[i] = (char)c;
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = jsizes[s];
                int iters = jiters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_json_escape_scan_scalar(jbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_json_escape_scan(jbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH json_escape_scan_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(jbuf);
    }

    /* 25. ascii_tolower (4 KiB and 64 KiB mixed bytes) */
    {
        const size_t tsizes[2] = {4096, 65536};
        const int titems[2] = {100000, 10000};
        char *tsrc = (char *)malloc(65536);
        char *tdst = (char *)malloc(65536);
        if (tsrc && tdst) {
            for (size_t i = 0; i < 65536; i++) {
                tsrc[i] = (char)(uint8_t)((i * 29u + 17u) & 0xFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = tsizes[s];
                int iters = titems[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_ascii_tolower_scalar(tdst, tsrc, sz);
                    g_sink_u32 ^= (uint8_t)tdst[(size_t)i & (sz - 1u)];
                }
                double t_scalar = (now_ns() - t0) / (double)iters;

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_ascii_tolower(tdst, tsrc, sz);
                    g_sink_u32 ^= (uint8_t)tdst[(size_t)i & (sz - 1u)];
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                printf("BENCH ascii_tolower_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(tsrc);
        free(tdst);
    }

    /* 26. ascii_toupper (4 KiB and 64 KiB mixed bytes) */
    {
        const size_t tsizes[2] = {4096, 65536};
        const int titems[2] = {100000, 10000};
        char *tsrc = (char *)malloc(65536);
        char *tdst = (char *)malloc(65536);
        if (tsrc && tdst) {
            for (size_t i = 0; i < 65536; i++) {
                tsrc[i] = (char)(uint8_t)((i * 29u + 17u) & 0xFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = tsizes[s];
                int iters = titems[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_ascii_toupper_scalar(tdst, tsrc, sz);
                    g_sink_u32 ^= (uint8_t)tdst[(size_t)i & (sz - 1u)];
                }
                double t_scalar = (now_ns() - t0) / (double)iters;

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_ascii_toupper(tdst, tsrc, sz);
                    g_sink_u32 ^= (uint8_t)tdst[(size_t)i & (sz - 1u)];
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                printf("BENCH ascii_toupper_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(tsrc);
        free(tdst);
    }

    /* 27. memchr2 (4 KiB and 64 KiB miss scan) */
    {
        const size_t msizes[2] = {4096, 65536};
        const int miters[2] = {100000, 10000};
        uint8_t *mbuf = (uint8_t *)malloc(65536);
        if (mbuf) {
            for (size_t i = 0; i < 65536; i++) {
                uint8_t c = (uint8_t)(0x20u + (i % 95u));
                if (c == ':' || c == ';') c = 'z';
                mbuf[i] = c;
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = msizes[s];
                int iters = miters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_memchr2_scalar(mbuf, sz, ':', ';');
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_memchr2(mbuf, sz, ':', ';');
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH memchr2_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(mbuf);
    }

    /* 28. memchr1 (4 KiB and 64 KiB miss scan) */
    {
        const size_t msizes[2] = {4096, 65536};
        const int miters[2] = {100000, 10000};
        uint8_t *mbuf = (uint8_t *)malloc(65536);
        if (mbuf) {
            for (size_t i = 0; i < 65536; i++) {
                uint8_t c = (uint8_t)(0x20u + (i % 95u));
                if (c == '\n') c = 'z';
                mbuf[i] = c;
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = msizes[s];
                int iters = miters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_memchr1_scalar(mbuf, sz, '\n');
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_memchr1(mbuf, sz, '\n');
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH memchr1_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(mbuf);
    }

    /* 29. ascii_eq_ci (4 KiB and 64 KiB mixed-case equal compare) */
    {
        const size_t esizes[2] = {4096, 65536};
        const int eiters[2] = {100000, 10000};
        char *ea = (char *)malloc(65536);
        char *eb = (char *)malloc(65536);
        if (ea && eb) {
            for (size_t i = 0; i < 65536; i++) {
                uint8_t c = (uint8_t)(0x20u + (i % 95u));
                ea[i] = (char)c;
                eb[i] = (char)((c >= 'A' && c <= 'Z') ? (c | 0x20u) : c);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = esizes[s];
                int iters = eiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_eq_ci_scalar(ea, eb, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_eq_ci(ea, eb, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_eq_ci_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ea);
        free(eb);
    }

    /* 30. memcmp_eq (4 KiB and 64 KiB equal compare) */
    {
        const size_t msizes[2] = {4096, 65536};
        const int miters[2] = {100000, 10000};
        uint8_t *ma = (uint8_t *)malloc(65536);
        uint8_t *mb = (uint8_t *)malloc(65536);
        if (ma && mb) {
            for (size_t i = 0; i < 65536; i++) {
                uint8_t c = (uint8_t)((i * 29u + 7u) & 0xFFu);
                ma[i] = c;
                mb[i] = c;
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = msizes[s];
                int iters = miters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_memcmp_eq_scalar(ma, mb, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_memcmp_eq(ma, mb, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH memcmp_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ma);
        free(mb);
    }

    /* 31. byte_count (4 KiB and 64 KiB) */
    {
        const size_t bsizes[2] = {4096, 65536};
        const int biters[2] = {100000, 10000};
        uint8_t *bbuf = (uint8_t *)malloc(65536);
        if (bbuf) {
            for (size_t i = 0; i < 65536; i++) {
                bbuf[i] = (uint8_t)((i * 29u + 7u) & 0x0Fu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = bsizes[s];
                int iters = biters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_byte_count_scalar(bbuf, sz, 0x05u);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_byte_count(bbuf, sz, 0x05u);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH byte_count_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(bbuf);
    }

    /* 32. memchr_not (4 KiB and 64 KiB full scan) */
    {
        const size_t msizes[2] = {4096, 65536};
        const int miters[2] = {100000, 10000};
        uint8_t *mbuf = (uint8_t *)malloc(65536);
        if (mbuf) {
            memset(mbuf, 0x20, 65536);
            for (int s = 0; s < 2; s++) {
                size_t sz = msizes[s];
                int iters = miters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_memchr_not_scalar(mbuf, sz, 0x20);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_memchr_not(mbuf, sz, 0x20);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH memchr_not_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(mbuf);
    }

    /* 33. xor_key_stream (4 KiB and 64 KiB) */
    {
        const size_t xsizes[2] = {4096, 65536};
        const int xiters[2] = {100000, 10000};
        uint8_t *xa = (uint8_t *)malloc(65536);
        uint8_t *xb = (uint8_t *)malloc(65536);
        uint8_t *xo = (uint8_t *)malloc(65536);
        if (xa && xb && xo) {
            for (size_t i = 0; i < 65536; i++) {
                xa[i] = (uint8_t)((i * 37u + 3u) & 0xFFu);
                xb[i] = (uint8_t)((i * 53u + 19u) & 0xFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = xsizes[s];
                int iters = xiters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_xor_key_stream_scalar(xo, xa, xb, sz);
                    g_sink_u32 ^= xo[(size_t)i & (sz - 1u)];
                }
                double t_scalar = (now_ns() - t0) / (double)iters;

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_xor_key_stream(xo, xa, xb, sz);
                    g_sink_u32 ^= xo[(size_t)i & (sz - 1u)];
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                printf("BENCH xor_key_stream_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(xa);
        free(xb);
        free(xo);
    }

    /* 34. byte_minmax (4 KiB and 64 KiB) */
    {
        const size_t bsizes[2] = {4096, 65536};
        const int biters[2] = {100000, 10000};
        uint8_t *bbuf = (uint8_t *)malloc(65536);
        if (bbuf) {
            for (size_t i = 0; i < 65536; i++) {
                bbuf[i] = (uint8_t)(0x10u + ((i * 29u + 7u) % 0xE0u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = bsizes[s];
                int iters = biters[s];
                uint8_t mn = 0, mx = 0;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_byte_minmax_scalar(bbuf, sz, &mn, &mx);
                    acc ^= (uint32_t)(mn + mx);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_byte_minmax(bbuf, sz, &mn, &mx);
                    acc ^= (uint32_t)(mn + mx);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH byte_minmax_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(bbuf);
    }

    /* 35. mem_is_zero (4 KiB and 64 KiB all-zero full scan) */
    {
        const size_t zsizes[2] = {4096, 65536};
        const int ziters[2] = {100000, 10000};
        uint8_t *zbuf = (uint8_t *)calloc(65536, 1);
        if (zbuf) {
            for (int s = 0; s < 2; s++) {
                size_t sz = zsizes[s];
                int iters = ziters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_mem_is_zero_scalar(zbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_mem_is_zero(zbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH mem_is_zero_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(zbuf);
    }

    /* 36. ascii_all_digits (4 KiB and 64 KiB all-digit full scan) */
    {
        const size_t dsizes[2] = {4096, 65536};
        const int diters[2] = {100000, 10000};
        char *dbuf = (char *)malloc(65536);
        if (dbuf) {
            for (size_t i = 0; i < 65536; i++) {
                dbuf[i] = (char)('0' + (int)(i % 10u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = dsizes[s];
                int iters = diters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_digits_scalar(dbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_digits(dbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_digits_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(dbuf);
    }

    /* 37. u32_sum (4 KiB = 1024 u32 and 64 KiB = 16384 u32) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint32_t *ubuf = (uint32_t *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536 / 4; i++) {
                ubuf[i] = (uint32_t)(i * 2654435761u + 17u);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 4;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_u32_sum_scalar(ubuf, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_asm_u32_sum(ubuf, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u32_sum_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 38. ascii_all_hex (4 KiB and 64 KiB all-hex full scan) */
    {
        static const char hex_chars[] = "0123456789abcdefABCDEF";
        const size_t nhex = sizeof(hex_chars) - 1;
        const size_t hsizes[2] = {4096, 65536};
        const int hiters[2] = {100000, 10000};
        char *hbuf = (char *)malloc(65536);
        if (hbuf) {
            for (size_t i = 0; i < 65536; i++) {
                hbuf[i] = hex_chars[i % nhex];
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = hsizes[s];
                int iters = hiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_hex_scalar(hbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_hex(hbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_hex_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(hbuf);
    }

    /* 39. u32_minmax (4 KiB = 1024 u32 and 64 KiB = 16384 u32) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint32_t *ubuf = (uint32_t *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536 / 4; i++) {
                ubuf[i] = (uint32_t)(i * 2654435761u + 17u);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 4;
                int iters = uiters[s];
                uint32_t mn = 0, mx = 0, acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_u32_minmax_scalar(ubuf, cnt, &mn, &mx);
                    acc ^= mn ^ mx;
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_u32_minmax(ubuf, cnt, &mn, &mx);
                    acc ^= mn ^ mx;
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u32_minmax_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 40. ascii_all_printable (4 KiB and 64 KiB all-printable full scan) */
    {
        const size_t psizes[2] = {4096, 65536};
        const int piters[2] = {100000, 10000};
        char *pbuf = (char *)malloc(65536);
        if (pbuf) {
            for (size_t i = 0; i < 65536; i++) {
                pbuf[i] = (char)(0x20u + (unsigned int)(i % 95u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = psizes[s];
                int iters = piters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_printable_scalar(pbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_printable(pbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_printable_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(pbuf);
    }

    /* 41. u32_eq_count (4 KiB = 1024 u32 and 64 KiB = 16384 u32) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint32_t *ubuf = (uint32_t *)malloc(65536);
        if (ubuf) {
            const uint32_t needle = 0x13579BDFu;
            for (size_t i = 0; i < 65536 / 4; i++) {
                ubuf[i] = (i % 7u == 0u) ? needle : (uint32_t)(i * 2654435761u + 17u);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 4;
                int iters = uiters[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_u32_eq_count_scalar(ubuf, cnt, needle);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_u32_eq_count(ubuf, cnt, needle);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH u32_eq_count_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 42. ascii_all_alpha (4 KiB and 64 KiB all-alpha full scan) */
    {
        const size_t asizes[2] = {4096, 65536};
        const int aiters[2] = {100000, 10000};
        char *abuf = (char *)malloc(65536);
        if (abuf) {
            for (size_t i = 0; i < 65536; i++) {
                uint32_t k = (uint32_t)(i % 52u);
                abuf[i] = (char)(k < 26u ? ('A' + k) : ('a' + (k - 26u)));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = asizes[s];
                int iters = aiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_alpha_scalar(abuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_alpha(abuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_alpha_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(abuf);
    }

    /* 43. byte_replace (4 KiB and 64 KiB) */
    {
        const size_t rsizes[2] = {4096, 65536};
        const int riters[2] = {100000, 10000};
        uint8_t *rsrc = (uint8_t *)malloc(65536);
        uint8_t *rdst = (uint8_t *)malloc(65536);
        if (rsrc && rdst) {
            for (size_t i = 0; i < 65536; i++) {
                rsrc[i] = (i % 7u == 0u) ? 0x20u : (uint8_t)(0x41u + (i % 26u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = rsizes[s];
                int iters = riters[s];
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_byte_replace_scalar(rdst, rsrc, sz, 0x20u, '_');
                    g_sink_u32 ^= rdst[(size_t)i & (sz - 1u)];
                }
                double t_scalar = (now_ns() - t0) / (double)iters;

                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_byte_replace(rdst, rsrc, sz, 0x20u, '_');
                    g_sink_u32 ^= rdst[(size_t)i & (sz - 1u)];
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                printf("BENCH byte_replace_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(rsrc);
        free(rdst);
    }

    /* 44. ascii_all_alnum (4 KiB and 64 KiB all-alnum full scan) */
    {
        const size_t asizes[2] = {4096, 65536};
        const int aiters[2] = {100000, 10000};
        char *abuf = (char *)malloc(65536);
        if (abuf) {
            for (size_t i = 0; i < 65536; i++) {
                uint32_t k = (uint32_t)(i % 62u);
                abuf[i] = (char)(k < 10u ? ('0' + k) : (k < 36u ? ('A' + (k - 10u)) : ('a' + (k - 36u))));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = asizes[s];
                int iters = aiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_alnum_scalar(abuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_alnum(abuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_alnum_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(abuf);
    }

    /* 45. ascii_trim_left (4 KiB and 64 KiB all-whitespace full scan) */
    {
        const size_t wsizes[2] = {4096, 65536};
        const int witers[2] = {100000, 10000};
        const char wschars[4] = {' ', '\t', '\n', '\r'};
        char *wbuf = (char *)malloc(65536);
        if (wbuf) {
            for (size_t i = 0; i < 65536; i++) {
                wbuf[i] = wschars[i & 3u];
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = wsizes[s];
                int iters = witers[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_trim_left_scalar(wbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_trim_left(wbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_trim_left_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(wbuf);
    }

    /* 46. ascii_trim_right (4 KiB and 64 KiB all-whitespace full backward scan) */
    {
        const size_t wsizes[2] = {4096, 65536};
        const int witers[2] = {100000, 10000};
        const char wschars[4] = {' ', '\t', '\n', '\r'};
        char *wbuf = (char *)malloc(65536);
        if (wbuf) {
            for (size_t i = 0; i < 65536; i++) {
                wbuf[i] = wschars[i & 3u];
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = wsizes[s];
                int iters = witers[s];
                size_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_trim_right_scalar(wbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_trim_right(wbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_trim_right_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(wbuf);
    }

    /* 47. u16_minmax (4 KiB = 2048 u16 and 64 KiB = 32768 u16) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint16_t *ubuf = (uint16_t *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536 / 2; i++) {
                ubuf[i] = (uint16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 2;
                int iters = uiters[s];
                uint16_t mn = 0, mx = 0;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_u16_minmax_scalar(ubuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)mn ^ ((uint32_t)mx << 16);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_u16_minmax(ubuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)mn ^ ((uint32_t)mx << 16);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u16_minmax_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 48. i16_minmax (4 KiB = 2048 i16 and 64 KiB = 32768 i16) */
    {
        const size_t isizes[2] = {4096, 65536};
        const int iiters[2] = {100000, 10000};
        int16_t *ibuf = (int16_t *)malloc(65536);
        if (ibuf) {
            for (size_t i = 0; i < 65536 / 2; i++) {
                ibuf[i] = (int16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = isizes[s];
                size_t cnt = sz / 2;
                int iters = iiters[s];
                int16_t mn = 0, mx = 0;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_i16_minmax_scalar(ibuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)(uint16_t)mn ^ ((uint32_t)(uint16_t)mx << 16);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_i16_minmax(ibuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)(uint16_t)mn ^ ((uint32_t)(uint16_t)mx << 16);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH i16_minmax_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ibuf);
    }

    /* 49. i16_abs_max (4 KiB = 2048 i16 and 64 KiB = 32768 i16) */
    {
        const size_t isizes[2] = {4096, 65536};
        const int iiters[2] = {100000, 10000};
        int16_t *ibuf = (int16_t *)malloc(65536);
        if (ibuf) {
            for (size_t i = 0; i < 65536 / 2; i++) {
                ibuf[i] = (int16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = isizes[s];
                size_t cnt = sz / 2;
                int iters = iiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_i16_abs_max_scalar(ibuf, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_i16_abs_max(ibuf, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH i16_abs_max_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ibuf);
    }

    /* 50. ascii_all_upper (4 KiB and 64 KiB all-upper full scan) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        char *ubuf = (char *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536; i++) {
                ubuf[i] = (char)('A' + (unsigned int)(i % 26u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                int iters = uiters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_upper_scalar(ubuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_upper(ubuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_upper_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 51. ascii_all_lower (4 KiB and 64 KiB all-lower full scan) */
    {
        const size_t lsizes[2] = {4096, 65536};
        const int liters[2] = {100000, 10000};
        char *lbuf = (char *)malloc(65536);
        if (lbuf) {
            for (size_t i = 0; i < 65536; i++) {
                lbuf[i] = (char)('a' + (unsigned int)(i % 26u));
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = lsizes[s];
                int iters = liters[s];
                int acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_ascii_all_lower_scalar(lbuf, sz);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc += kn_asm_ascii_all_lower(lbuf, sz);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)acc;
                printf("BENCH ascii_all_lower_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(lbuf);
    }

    /* 52. i32_minmax (4 KiB = 1024 i32 and 64 KiB = 16384 i32) */
    {
        const size_t isizes[2] = {4096, 65536};
        const int iiters[2] = {100000, 10000};
        int32_t *ibuf = (int32_t *)malloc(65536);
        if (ibuf) {
            for (size_t i = 0; i < 65536 / 4; i++) {
                ibuf[i] = (int32_t)rng_next();
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = isizes[s];
                size_t cnt = sz / 4;
                int iters = iiters[s];
                int32_t mn = 0, mx = 0;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_i32_minmax_scalar(ibuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)mn ^ (uint32_t)mx;
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    kn_asm_i32_minmax(ibuf, cnt, &mn, &mx);
                    acc ^= (uint32_t)mn ^ (uint32_t)mx;
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH i32_minmax_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ibuf);
    }

    /* 53. i32_abs_max (4 KiB = 1024 i32 and 64 KiB = 16384 i32) */
    {
        const size_t isizes[2] = {4096, 65536};
        const int iiters[2] = {100000, 10000};
        int32_t *ibuf = (int32_t *)malloc(65536);
        if (ibuf) {
            for (size_t i = 0; i < 65536 / 4; i++) {
                ibuf[i] = (int32_t)rng_next();
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = isizes[s];
                size_t cnt = sz / 4;
                int iters = iiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_i32_abs_max_scalar(ibuf, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_asm_i32_abs_max(ibuf, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH i32_abs_max_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ibuf);
    }

    /* 54. u16_sum_u32 (4 KiB = 2048 u16 and 64 KiB = 32768 u16) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint16_t *ubuf = (uint16_t *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536 / 2; i++) {
                ubuf[i] = (uint16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 2;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_u16_sum_u32_scalar(ubuf, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= kn_asm_u16_sum_u32(ubuf, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u16_sum_u32_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 55. u16_eq_count (4 KiB = 2048 u16 and 64 KiB = 32768 u16) */
    {
        const size_t usizes[2] = {4096, 65536};
        const int uiters[2] = {100000, 10000};
        uint16_t *ubuf = (uint16_t *)malloc(65536);
        if (ubuf) {
            for (size_t i = 0; i < 65536 / 2; i++) {
                ubuf[i] = (i % 13u == 0u) ? 0xBEEFu : (uint16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 2; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 2;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_u16_eq_count_scalar(ubuf, cnt, 0xBEEFu);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_u16_eq_count(ubuf, cnt, 0xBEEFu);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u16_eq_count_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 56. i16_sum_i32 (4 KiB, 64 KiB, 256 KiB) */
    {
        const size_t isizes[3] = {4096, 65536, 262144};
        const int iiters[3] = {100000, 10000, 2000};
        int16_t *ibuf = (int16_t *)malloc(262144);
        if (ibuf) {
            for (size_t i = 0; i < 262144 / 2; i++) {
                ibuf[i] = (int16_t)((i * 25173u + 13849u) & 0xFFFFu);
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = isizes[s];
                size_t cnt = sz / 2;
                int iters = iiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_i16_sum_i32_scalar(ibuf, cnt);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_i16_sum_i32(ibuf, cnt);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH i16_sum_i32_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ibuf);
    }

    /* 57. byte_find_gt (4 KiB, 64 KiB, 256 KiB full scan, threshold=128) */
    {
        const size_t bsizes[3] = {4096, 65536, 262144};
        const int biters[3] = {100000, 10000, 2000};
        uint8_t *bbuf = (uint8_t *)malloc(262144);
        if (bbuf) {
            for (size_t i = 0; i < 262144; i++) {
                bbuf[i] = (uint8_t)(i & 0x7Fu);
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = bsizes[s];
                int iters = biters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_byte_find_gt_scalar(bbuf, sz, 128u);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_byte_find_gt(bbuf, sz, 128u);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH byte_find_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(bbuf);
    }

    /* 58. byte_find_lt (4 KiB, 64 KiB, 256 KiB full scan, threshold=128) */
    {
        const size_t bsizes[3] = {4096, 65536, 262144};
        const int biters[3] = {100000, 10000, 2000};
        uint8_t *bbuf = (uint8_t *)malloc(262144);
        if (bbuf) {
            for (size_t i = 0; i < 262144; i++) {
                bbuf[i] = (uint8_t)(128u + (i & 0x7Fu));
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = bsizes[s];
                int iters = biters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_byte_find_lt_scalar(bbuf, sz, 128u);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_byte_find_lt(bbuf, sz, 128u);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH byte_find_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(bbuf);
    }

    /* 59. u32_find_eq (4 KiB, 64 KiB, 256 KiB full scan, needle=0xDEADBEEFu) */
    {
        const size_t usizes[3] = {4096, 65536, 262144};
        const int uiters[3] = {100000, 10000, 2000};
        uint32_t *ubuf = (uint32_t *)malloc(262144);
        if (ubuf) {
            for (size_t i = 0; i < 262144 / 4u; i++) {
                ubuf[i] = (uint32_t)(i * 2654435761u) & 0x7FFFFFFFu;
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 4u;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_u32_find_eq_scalar(ubuf, cnt, 0xDEADBEEFu);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_u32_find_eq(ubuf, cnt, 0xDEADBEEFu);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u32_find_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 60. u32_find_ne (4 KiB, 64 KiB, 256 KiB full scan, needle=0xDEADBEEFu) */
    {
        const size_t usizes[3] = {4096, 65536, 262144};
        const int uiters[3] = {100000, 10000, 2000};
        uint32_t *ubuf = (uint32_t *)malloc(262144);
        if (ubuf) {
            for (size_t i = 0; i < 262144 / 4u; i++) {
                ubuf[i] = 0xDEADBEEFu;
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 4u;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_u32_find_ne_scalar(ubuf, cnt, 0xDEADBEEFu);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_u32_find_ne(ubuf, cnt, 0xDEADBEEFu);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u32_find_ne_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        free(ubuf);
    }

    /* 61. u16_find_eq (4 KiB, 64 KiB, 256 KiB full scan, needle=0xBEEFu) */
    {
        const size_t usizes[3] = {4096, 65536, 262144};
        const int uiters[3] = {100000, 10000, 2000};
        uint16_t *hbuf = (uint16_t *)malloc(262144);
        if (hbuf) {
            for (size_t i = 0; i < 262144 / 2u; i++) {
                hbuf[i] = (uint16_t)((i * 40503u) & 0x7FFFu);
            }
            for (int s = 0; s < 3; s++) {
                size_t sz = usizes[s];
                size_t cnt = sz / 2u;
                int iters = uiters[s];
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_u16_find_eq_scalar(hbuf, cnt, 0xBEEFu);
                }
                double t_scalar = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;

                acc = 0;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) {
                    acc ^= (uint32_t)kn_asm_u16_find_eq(hbuf, cnt, 0xBEEFu);
                }
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u16_find_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
        }
        /* u16_find_ne */
        for (size_t bi = 0; bi < 3; bi++) {
            size_t sz = usizes[bi];
            size_t cnt = sz / 2u;
            int iters = (sz <= 4096) ? 200000 : (sz <= 65536) ? 20000 : 5000;
            for (size_t k = 0; k < cnt; k++) hbuf[k] = 0x5A5Au;
            uint32_t acc = 0;
            double t0 = now_ns();
            for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u16_find_ne_scalar(hbuf, cnt, 0x5A5Au);
            double t_scalar = (now_ns() - t0) / (double)iters;
            t0 = now_ns();
            for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u16_find_ne(hbuf, cnt, 0x5A5Au);
            double t_asm = (now_ns() - t0) / (double)iters;
            g_sink_u32 ^= acc;
            printf("BENCH u16_find_ne_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                   sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
        }
        free(hbuf);
    }
    {
        static const size_t sizes[3] = {4096u, 65536u, 262144u};
        uint8_t *bbuf = (uint8_t *)malloc(262144u);
        if (bbuf) {
            for (size_t k = 0; k < 262144u; k++) bbuf[k] = (uint8_t)(k * 37u + 13u);
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = sizes[bi];
                int iters = (sz <= 4096) ? 200000 : (sz <= 65536) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_byte_count_gt_scalar(bbuf, sz, 127u);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_byte_count_gt(bbuf, sz, 127u);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH byte_count_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_byte_count_lt_scalar(bbuf, sz, 127u);
                t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_byte_count_lt(bbuf, sz, 127u);
                t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH byte_count_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, (double)sz / t_scalar, t_asm, (double)sz / t_asm, t_scalar / t_asm);
            }
            free(bbuf);
        }
    }
    {
        static const size_t usizes[3] = {1024u, 16384u, 65536u};
        uint32_t *ubuf = (uint32_t *)malloc(65536u * sizeof(uint32_t));
        if (ubuf) {
            for (size_t k = 0; k < 65536u; k++) ubuf[k] = (uint32_t)(k * 2654435761u + 17u);
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = usizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u32_count_gt_scalar(ubuf, sz, 0x80000000u);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u32_count_gt(ubuf, sz, 0x80000000u);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH u32_count_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u32_count_lt_scalar(ubuf, sz, 0x80000000u);
                t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u32_count_lt(ubuf, sz, 0x80000000u);
                t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u32_count_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            free(ubuf);
        }
    }
    {
        static const size_t hsizes[3] = {2048u, 32768u, 131072u};
        uint16_t *hbuf = (uint16_t *)malloc(131072u * sizeof(uint16_t));
        if (hbuf) {
            for (size_t k = 0; k < 131072u; k++) hbuf[k] = (uint16_t)(k * 40503u + 19u);
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = hsizes[bi];
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u16_count_gt_scalar(hbuf, sz, 0x8000u);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u16_count_gt(hbuf, sz, 0x8000u);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 2u);
                printf("BENCH u16_count_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u16_count_lt_scalar(hbuf, sz, 0x8000u);
                t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u16_count_lt(hbuf, sz, 0x8000u);
                t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                printf("BENCH u16_count_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            free(hbuf);
        }
    }
    {
        static const size_t usizes[3] = {1024u, 16384u, 65536u};
        uint32_t *ubuf = (uint32_t *)malloc(65536u * sizeof(uint32_t));
        if (ubuf) {
            for (size_t k = 0; k < 65536u; k++) ubuf[k] = 100u;
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = usizes[bi];
                ubuf[sz - 1u] = 200u;
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u32_find_gt_scalar(ubuf, sz, 150u);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u32_find_gt(ubuf, sz, 150u);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                ubuf[sz - 1u] = 100u;
                double bytes = (double)(sz * 4u);
                printf("BENCH u32_find_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                ubuf[sz - 1u] = 50u;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u32_find_lt_scalar(ubuf, sz, 75u);
                t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u32_find_lt(ubuf, sz, 75u);
                t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                ubuf[sz - 1u] = 100u;
                printf("BENCH u32_find_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            free(ubuf);
        }
    }
    {
        static const size_t hsizes[3] = {2048u, 32768u, 131072u};
        uint16_t *hbuf = (uint16_t *)malloc(131072u * sizeof(uint16_t));
        if (hbuf) {
            for (size_t k = 0; k < 131072u; k++) hbuf[k] = 100u;
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = hsizes[bi];
                hbuf[sz - 1u] = 200u;
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u16_find_gt_scalar(hbuf, sz, 150u);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u16_find_gt(hbuf, sz, 150u);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                hbuf[sz - 1u] = 100u;
                double bytes = (double)(sz * 2u);
                printf("BENCH u16_find_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                hbuf[sz - 1u] = 50u;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_u16_find_lt_scalar(hbuf, sz, 75u);
                t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_u16_find_lt(hbuf, sz, 75u);
                t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                hbuf[sz - 1u] = 100u;
                printf("BENCH u16_find_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            free(hbuf);
        }
    }
    {
        static const size_t isizes[3] = {2048u, 32768u, 131072u};
        int16_t *ibuf = (int16_t *)malloc(131072u * sizeof(int16_t));
        if (ibuf) {
            for (size_t k = 0; k < 131072u; k++) ibuf[k] = (int16_t)(k * 40503u + 19u);
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = isizes[bi];
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_count_gt_scalar(ibuf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_count_gt(ibuf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 2u);
                printf("BENCH i16_count_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = isizes[bi];
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_count_lt_scalar(ibuf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_count_lt(ibuf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 2u);
                printf("BENCH i16_count_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t k = 0; k < 131072u; k++) ibuf[k] = -100;
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = isizes[bi];
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                ibuf[sz - 1u] = 100;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_find_gt_scalar(ibuf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_find_gt(ibuf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                ibuf[sz - 1u] = -100;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 2u);
                printf("BENCH i16_find_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t k = 0; k < 131072u; k++) ibuf[k] = 100;
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = isizes[bi];
                int iters = (sz <= 2048) ? 200000 : (sz <= 32768) ? 20000 : 5000;
                ibuf[sz - 1u] = -100;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_find_lt_scalar(ibuf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_find_lt(ibuf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                ibuf[sz - 1u] = 100;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 2u);
                printf("BENCH i16_find_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            free(ibuf);
        }
        int32_t *i32buf = (int32_t *)malloc(65536u * sizeof(int32_t));
        if (i32buf) {
            static const size_t i32sizes[3] = {1024u, 16384u, 65536u};
            for (size_t k = 0; k < 65536u; k++) i32buf[k] = (int32_t)(k * 2654435761u + 17u);
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_count_gt_scalar(i32buf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_count_gt(i32buf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_count_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_count_lt_scalar(i32buf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_count_lt(i32buf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_count_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t k = 0; k < 65536u; k++) i32buf[k] = -100;
            for (size_t bi = 0; bi < 3; bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                i32buf[sz - 1u] = 100;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_find_gt_scalar(i32buf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_find_gt(i32buf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                i32buf[sz - 1u] = -100;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_find_gt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                for (size_t i = 0; i < sz; i++) i32buf[i] = 100;
                i32buf[sz - 1u] = -100;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_find_lt_scalar(i32buf, sz, 0);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_find_lt(i32buf, sz, 0);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_find_lt_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                uint64_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint64_t)kn_i32_sum_scalar(i32buf, sz);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint64_t)kn_asm_i32_sum(i32buf, sz);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= (uint32_t)(acc ^ (acc >> 32));
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_sum_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                for (size_t i = 0; i < sz; i++) i32buf[i] = (i & 3u) == 1u ? -42 : 100;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_eq_count_scalar(i32buf, sz, -42);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_eq_count(i32buf, sz, -42);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_eq_count_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                for (size_t i = 0; i < sz; i++) i32buf[i] = 100;
                i32buf[sz - 1u] = -42;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_find_eq_scalar(i32buf, sz, -42);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_find_eq(i32buf, sz, -42);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_find_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                size_t sz = i32sizes[bi];
                int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                for (size_t i = 0; i < sz; i++) i32buf[i] = 100;
                i32buf[sz - 1u] = -42;
                uint32_t acc = 0;
                double t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i32_find_ne_scalar(i32buf, sz, 100);
                double t_scalar = (now_ns() - t0) / (double)iters;
                t0 = now_ns();
                for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i32_find_ne(i32buf, sz, 100);
                double t_asm = (now_ns() - t0) / (double)iters;
                g_sink_u32 ^= acc;
                double bytes = (double)(sz * 4u);
                printf("BENCH i32_find_ne_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                       sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
            }
            {
                int16_t *i16buf = (int16_t *)i32buf;
                for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                    size_t sz = i32sizes[bi];
                    int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                    for (size_t i = 0; i < sz; i++) i16buf[i] = (i & 3u) == 1u ? (int16_t)-42 : (int16_t)100;
                    uint32_t acc = 0;
                    double t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_eq_count_scalar(i16buf, sz, -42);
                    double t_scalar = (now_ns() - t0) / (double)iters;
                    t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_eq_count(i16buf, sz, -42);
                    double t_asm = (now_ns() - t0) / (double)iters;
                    g_sink_u32 ^= acc;
                    double bytes = (double)(sz * 2u);
                    printf("BENCH i16_eq_count_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                           sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                }
                for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                    size_t sz = i32sizes[bi];
                    int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                    for (size_t i = 0; i < sz; i++) i16buf[i] = 100;
                    i16buf[sz - 1u] = -42;
                    uint32_t acc = 0;
                    double t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_find_eq_scalar(i16buf, sz, -42);
                    double t_scalar = (now_ns() - t0) / (double)iters;
                    t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_find_eq(i16buf, sz, -42);
                    double t_asm = (now_ns() - t0) / (double)iters;
                    g_sink_u32 ^= acc;
                    double bytes = (double)(sz * 2u);
                    printf("BENCH i16_find_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                           sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                }
                for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                    size_t sz = i32sizes[bi];
                    int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                    for (size_t i = 0; i < sz; i++) i16buf[i] = 100;
                    i16buf[sz - 1u] = -42;
                    uint32_t acc = 0;
                    double t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_i16_find_ne_scalar(i16buf, sz, 100);
                    double t_scalar = (now_ns() - t0) / (double)iters;
                    t0 = now_ns();
                    for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_i16_find_ne(i16buf, sz, 100);
                    double t_asm = (now_ns() - t0) / (double)iters;
                    g_sink_u32 ^= acc;
                    double bytes = (double)(sz * 2u);
                    printf("BENCH i16_find_ne_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                           sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                }
                {
                    uint8_t *u8buf = (uint8_t *)i32buf;
                    for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                        size_t sz = i32sizes[bi];
                        int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                        for (size_t i = 0; i < sz; i++) u8buf[i] = 0x5au;
                        u8buf[sz - 1u] = 0xa5u;
                        uint32_t acc = 0;
                        double t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_byte_find_ne_scalar(u8buf, sz, 0x5au);
                        double t_scalar = (now_ns() - t0) / (double)iters;
                        t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= (uint32_t)kn_asm_byte_find_ne(u8buf, sz, 0x5au);
                        double t_asm = (now_ns() - t0) / (double)iters;
                        g_sink_u32 ^= acc;
                        double bytes = (double)sz;
                        printf("BENCH byte_find_ne_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                               sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                    }
                    for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                        size_t sz = i32sizes[bi];
                        int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                        for (size_t i = 0; i < sz; i++) u8buf[i] = (uint8_t)(i & 0xffu);
                        uint64_t acc = 0;
                        double t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= kn_byte_sum_u64_scalar(u8buf, sz);
                        double t_scalar = (now_ns() - t0) / (double)iters;
                        t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= kn_asm_byte_sum_u64(u8buf, sz);
                        double t_asm = (now_ns() - t0) / (double)iters;
                        g_sink_u32 ^= (uint32_t)(acc ^ (acc >> 32));
                        double bytes = (double)sz;
                        printf("BENCH byte_sum_u64_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                               sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                    }
                    for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                        size_t sz = i32sizes[bi];
                        int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                        memset(u8buf, 0x33, sz);
                        u8buf[sz - 1] = 0xa5u;
                        size_t acc = 0;
                        double t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= kn_byte_find_eq_scalar(u8buf, sz, 0xa5u);
                        double t_scalar = (now_ns() - t0) / (double)iters;
                        t0 = now_ns();
                        for (int i = 0; i < iters; i++) acc ^= kn_asm_byte_find_eq(u8buf, sz, 0xa5u);
                        double t_asm = (now_ns() - t0) / (double)iters;
                        g_sink_u32 ^= (uint32_t)acc;
                        double bytes = (double)sz;
                        printf("BENCH byte_find_eq_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                               sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                    }
                    {
                        uint16_t *u16buf = (uint16_t *)i32buf;
                        for (size_t bi = 0; bi < sizeof(i32sizes) / sizeof(i32sizes[0]); bi++) {
                            size_t sz = i32sizes[bi];
                            int iters = (sz <= 1024) ? 200000 : (sz <= 16384) ? 20000 : 5000;
                            for (size_t i = 0; i < sz; i++) u16buf[i] = (uint16_t)(0x8000u + (i & 0x7fffu));
                            uint64_t acc = 0;
                            double t0 = now_ns();
                            for (int i = 0; i < iters; i++) acc ^= kn_u16_sum_u64_scalar(u16buf, sz);
                            double t_scalar = (now_ns() - t0) / (double)iters;
                            t0 = now_ns();
                            for (int i = 0; i < iters; i++) acc ^= kn_asm_u16_sum_u64(u16buf, sz);
                            double t_asm = (now_ns() - t0) / (double)iters;
                            g_sink_u32 ^= (uint32_t)(acc ^ (acc >> 32));
                            double bytes = (double)(sz * sizeof(uint16_t));
                            printf("BENCH u16_sum_u64_%zu: scalar=%.2f ns/op (%.2f GB/s)  asm=%.2f ns/op (%.2f GB/s)  speedup=%.2fx\n",
                                   sz, t_scalar, bytes / t_scalar, t_asm, bytes / t_asm, t_scalar / t_asm);
                        }
                    }
                }
            }
            free(i32buf);
        }
    }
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

    uint32_t wsmc_mm = 0;
    int rc_wsmc = test_ws_mask_copy(&wsmc_mm);
    printf("PARITY ws_mask_copy: mismatches=%u  status=%s\n", wsmc_mm, rc_wsmc == 0 ? "PASS" : "FAIL");

    uint32_t utf8_mm = 0;
    int rc_utf8 = test_utf8_valid(&utf8_mm);
    printf("PARITY utf8_valid: mismatches=%u  status=%s\n", utf8_mm, rc_utf8 == 0 ? "PASS" : "FAIL");

    uint32_t hex_mm = 0;
    int rc_hex = test_hex_encode(&hex_mm);
    printf("PARITY hex_encode: mismatches=%u  status=%s\n", hex_mm, rc_hex == 0 ? "PASS" : "FAIL");

    uint32_t hdec_mm = 0;
    int rc_hdec = test_hex_decode(&hdec_mm);
    printf("PARITY hex_decode: mismatches=%u  status=%s\n", hdec_mm, rc_hdec == 0 ? "PASS" : "FAIL");

    uint32_t b64_mm = 0;
    int rc_b64 = test_base64_encode(&b64_mm);
    printf("PARITY base64_encode: mismatches=%u  status=%s\n", b64_mm, rc_b64 == 0 ? "PASS" : "FAIL");

    uint32_t b64d_mm = 0;
    int rc_b64d = test_base64_decode(&b64d_mm);
    printf("PARITY base64_decode: mismatches=%u  status=%s\n", b64d_mm, rc_b64d == 0 ? "PASS" : "FAIL");

    uint32_t b64ud_mm = 0;
    int rc_b64ud = test_base64url_decode(&b64ud_mm);
    printf("PARITY base64url_decode: mismatches=%u  status=%s\n", b64ud_mm, rc_b64ud == 0 ? "PASS" : "FAIL");

    uint32_t jes_mm = 0;
    int rc_jes = test_json_escape_scan(&jes_mm);
    printf("PARITY json_escape_scan: mismatches=%u  status=%s\n", jes_mm, rc_jes == 0 ? "PASS" : "FAIL");

    uint32_t tl_mm = 0;
    int rc_tl = test_ascii_tolower(&tl_mm);
    printf("PARITY ascii_tolower: mismatches=%u  status=%s\n", tl_mm, rc_tl == 0 ? "PASS" : "FAIL");

    uint32_t tu_mm = 0;
    int rc_tu = test_ascii_toupper(&tu_mm);
    printf("PARITY ascii_toupper: mismatches=%u  status=%s\n", tu_mm, rc_tu == 0 ? "PASS" : "FAIL");

    uint32_t mc2_mm = 0;
    int rc_mc2 = test_memchr2(&mc2_mm);
    printf("PARITY memchr2:    mismatches=%u  status=%s\n", mc2_mm, rc_mc2 == 0 ? "PASS" : "FAIL");

    uint32_t mc1_mm = 0;
    int rc_mc1 = test_memchr1(&mc1_mm);
    printf("PARITY memchr1:    mismatches=%u  status=%s\n", mc1_mm, rc_mc1 == 0 ? "PASS" : "FAIL");

    uint32_t aec_mm = 0;
    int rc_aec = test_ascii_eq_ci(&aec_mm);
    printf("PARITY ascii_eq_ci: mismatches=%u  status=%s\n", aec_mm, rc_aec == 0 ? "PASS" : "FAIL");

    uint32_t meq_mm = 0;
    int rc_meq = test_memcmp_eq(&meq_mm);
    printf("PARITY memcmp_eq:  mismatches=%u  status=%s\n", meq_mm, rc_meq == 0 ? "PASS" : "FAIL");

    uint32_t bc_mm = 0;
    int rc_bc = test_byte_count(&bc_mm);
    printf("PARITY byte_count: mismatches=%u  status=%s\n", bc_mm, rc_bc == 0 ? "PASS" : "FAIL");

    uint32_t mcn_mm = 0;
    int rc_mcn = test_memchr_not(&mcn_mm);
    printf("PARITY memchr_not: mismatches=%u  status=%s\n", mcn_mm, rc_mcn == 0 ? "PASS" : "FAIL");

    uint32_t xks_mm = 0;
    int rc_xks = test_xor_key_stream(&xks_mm);
    printf("PARITY xor_key_stream: mismatches=%u  status=%s\n", xks_mm, rc_xks == 0 ? "PASS" : "FAIL");

    uint32_t bmm_mm = 0;
    int rc_bmm = test_byte_minmax(&bmm_mm);
    printf("PARITY byte_minmax: mismatches=%u  status=%s\n", bmm_mm, rc_bmm == 0 ? "PASS" : "FAIL");

    uint32_t miz_mm = 0;
    int rc_miz = test_mem_is_zero(&miz_mm);
    printf("PARITY mem_is_zero: mismatches=%u  status=%s\n", miz_mm, rc_miz == 0 ? "PASS" : "FAIL");

    uint32_t dig_mm = 0;
    int rc_dig = test_ascii_all_digits(&dig_mm);
    printf("PARITY ascii_all_digits: mismatches=%u  status=%s\n", dig_mm, rc_dig == 0 ? "PASS" : "FAIL");

    uint32_t u32s_mm = 0;
    int rc_u32s = test_u32_sum(&u32s_mm);
    printf("PARITY u32_sum:    mismatches=%u  status=%s\n", u32s_mm, rc_u32s == 0 ? "PASS" : "FAIL");

    uint32_t ahex_mm = 0;
    int rc_ahex = test_ascii_all_hex(&ahex_mm);
    printf("PARITY ascii_all_hex: mismatches=%u  status=%s\n", ahex_mm, rc_ahex == 0 ? "PASS" : "FAIL");

    uint32_t u32mm_mm = 0;
    int rc_u32mm = test_u32_minmax(&u32mm_mm);
    printf("PARITY u32_minmax: mismatches=%u  status=%s\n", u32mm_mm, rc_u32mm == 0 ? "PASS" : "FAIL");

    uint32_t aprn_mm = 0;
    int rc_aprn = test_ascii_all_printable(&aprn_mm);
    printf("PARITY ascii_all_printable: mismatches=%u  status=%s\n", aprn_mm, rc_aprn == 0 ? "PASS" : "FAIL");

    uint32_t u32eq_mm = 0;
    int rc_u32eq = test_u32_eq_count(&u32eq_mm);
    printf("PARITY u32_eq_count: mismatches=%u  status=%s\n", u32eq_mm, rc_u32eq == 0 ? "PASS" : "FAIL");

    uint32_t aalp_mm = 0;
    int rc_aalp = test_ascii_all_alpha(&aalp_mm);
    printf("PARITY ascii_all_alpha: mismatches=%u  status=%s\n", aalp_mm, rc_aalp == 0 ? "PASS" : "FAIL");

    uint32_t brep_mm = 0;
    int rc_brep = test_byte_replace(&brep_mm);
    printf("PARITY byte_replace: mismatches=%u  status=%s\n", brep_mm, rc_brep == 0 ? "PASS" : "FAIL");

    uint32_t aaln_mm = 0;
    int rc_aaln = test_ascii_all_alnum(&aaln_mm);
    printf("PARITY ascii_all_alnum: mismatches=%u  status=%s\n", aaln_mm, rc_aaln == 0 ? "PASS" : "FAIL");

    uint32_t atrm_mm = 0;
    int rc_atrm = test_ascii_trim_left(&atrm_mm);
    printf("PARITY ascii_trim_left: mismatches=%u  status=%s\n", atrm_mm, rc_atrm == 0 ? "PASS" : "FAIL");

    uint32_t atrr_mm = 0;
    int rc_atrr = test_ascii_trim_right(&atrr_mm);
    printf("PARITY ascii_trim_right: mismatches=%u  status=%s\n", atrr_mm, rc_atrr == 0 ? "PASS" : "FAIL");

    uint32_t u16mm_mm = 0;
    int rc_u16mm = test_u16_minmax(&u16mm_mm);
    printf("PARITY u16_minmax: mismatches=%u  status=%s\n", u16mm_mm, rc_u16mm == 0 ? "PASS" : "FAIL");

    uint32_t i16mm_mm = 0;
    int rc_i16mm = test_i16_minmax(&i16mm_mm);
    printf("PARITY i16_minmax: mismatches=%u  status=%s\n", i16mm_mm, rc_i16mm == 0 ? "PASS" : "FAIL");

    uint32_t i16am_mm = 0;
    int rc_i16am = test_i16_abs_max(&i16am_mm);
    printf("PARITY i16_abs_max: mismatches=%u  status=%s\n", i16am_mm, rc_i16am == 0 ? "PASS" : "FAIL");

    uint32_t aupp_mm = 0;
    int rc_aupp = test_ascii_all_upper(&aupp_mm);
    printf("PARITY ascii_all_upper: mismatches=%u  status=%s\n", aupp_mm, rc_aupp == 0 ? "PASS" : "FAIL");

    uint32_t alow_mm = 0;
    int rc_alow = test_ascii_all_lower(&alow_mm);
    printf("PARITY ascii_all_lower: mismatches=%u  status=%s\n", alow_mm, rc_alow == 0 ? "PASS" : "FAIL");

    uint32_t i32mm_mm = 0;
    int rc_i32mm = test_i32_minmax(&i32mm_mm);
    printf("PARITY i32_minmax: mismatches=%u  status=%s\n", i32mm_mm, rc_i32mm == 0 ? "PASS" : "FAIL");

    uint32_t i32am_mm = 0;
    int rc_i32am = test_i32_abs_max(&i32am_mm);
    printf("PARITY i32_abs_max: mismatches=%u  status=%s\n", i32am_mm, rc_i32am == 0 ? "PASS" : "FAIL");

    uint32_t u16s_mm = 0;
    int rc_u16s = test_u16_sum_u32(&u16s_mm);
    printf("PARITY u16_sum_u32: mismatches=%u  status=%s\n", u16s_mm, rc_u16s == 0 ? "PASS" : "FAIL");

    uint32_t u16eq_mm = 0;
    int rc_u16eq = test_u16_eq_count(&u16eq_mm);
    printf("PARITY u16_eq_count: mismatches=%u  status=%s\n", u16eq_mm, rc_u16eq == 0 ? "PASS" : "FAIL");

    uint32_t i16s_mm = 0;
    int rc_i16s = test_i16_sum_i32(&i16s_mm);
    printf("PARITY i16_sum_i32: mismatches=%u  status=%s\n", i16s_mm, rc_i16s == 0 ? "PASS" : "FAIL");

    uint32_t bfg_mm = 0;
    int rc_bfg = test_byte_find_gt(&bfg_mm);
    printf("PARITY byte_find_gt: mismatches=%u  status=%s\n", bfg_mm, rc_bfg == 0 ? "PASS" : "FAIL");

    uint32_t bfl_mm = 0;
    int rc_bfl = test_byte_find_lt(&bfl_mm);
    printf("PARITY byte_find_lt: mismatches=%u  status=%s\n", bfl_mm, rc_bfl == 0 ? "PASS" : "FAIL");

    uint32_t u32fe_mm = 0;
    int rc_u32fe = test_u32_find_eq(&u32fe_mm);
    printf("PARITY u32_find_eq: mismatches=%u  status=%s\n", u32fe_mm, rc_u32fe == 0 ? "PASS" : "FAIL");

    uint32_t u32fne_mm = 0;
    int rc_u32fne = test_u32_find_ne(&u32fne_mm);
    printf("PARITY u32_find_ne: mismatches=%u  status=%s\n", u32fne_mm, rc_u32fne == 0 ? "PASS" : "FAIL");

    uint32_t u16fe_mm = 0;
    int rc_u16fe = test_u16_find_eq(&u16fe_mm);
    printf("PARITY u16_find_eq: mismatches=%u  status=%s\n", u16fe_mm, rc_u16fe == 0 ? "PASS" : "FAIL");

    uint32_t u16fne_mm = 0;
    int rc_u16fne = test_u16_find_ne(&u16fne_mm);
    printf("PARITY u16_find_ne: mismatches=%u  status=%s\n", u16fne_mm, rc_u16fne == 0 ? "PASS" : "FAIL");

    uint32_t bcg_mm = 0;
    int rc_bcg = test_byte_count_gt(&bcg_mm);
    printf("PARITY byte_count_gt: mismatches=%u  status=%s\n", bcg_mm, rc_bcg == 0 ? "PASS" : "FAIL");

    uint32_t bcl_mm = 0;
    int rc_bcl = test_byte_count_lt(&bcl_mm);
    printf("PARITY byte_count_lt: mismatches=%u  status=%s\n", bcl_mm, rc_bcl == 0 ? "PASS" : "FAIL");

    uint32_t u32cg_mm = 0;
    int rc_u32cg = test_u32_count_gt(&u32cg_mm);
    printf("PARITY u32_count_gt: mismatches=%u  status=%s\n", u32cg_mm, rc_u32cg == 0 ? "PASS" : "FAIL");

    uint32_t u32cl_mm = 0;
    int rc_u32cl = test_u32_count_lt(&u32cl_mm);
    printf("PARITY u32_count_lt: mismatches=%u  status=%s\n", u32cl_mm, rc_u32cl == 0 ? "PASS" : "FAIL");

    uint32_t u16cg_mm = 0;
    int rc_u16cg = test_u16_count_gt(&u16cg_mm);
    printf("PARITY u16_count_gt: mismatches=%u  status=%s\n", u16cg_mm, rc_u16cg == 0 ? "PASS" : "FAIL");

    uint32_t u16cl_mm = 0;
    int rc_u16cl = test_u16_count_lt(&u16cl_mm);
    printf("PARITY u16_count_lt: mismatches=%u  status=%s\n", u16cl_mm, rc_u16cl == 0 ? "PASS" : "FAIL");

    uint32_t u32fg_mm = 0;
    int rc_u32fg = test_u32_find_gt(&u32fg_mm);
    printf("PARITY u32_find_gt: mismatches=%u  status=%s\n", u32fg_mm, rc_u32fg == 0 ? "PASS" : "FAIL");

    uint32_t u32fl_mm = 0;
    int rc_u32fl = test_u32_find_lt(&u32fl_mm);
    printf("PARITY u32_find_lt: mismatches=%u  status=%s\n", u32fl_mm, rc_u32fl == 0 ? "PASS" : "FAIL");

    uint32_t u16fg_mm = 0;
    int rc_u16fg = test_u16_find_gt(&u16fg_mm);
    printf("PARITY u16_find_gt: mismatches=%u  status=%s\n", u16fg_mm, rc_u16fg == 0 ? "PASS" : "FAIL");

    uint32_t u16fl_mm = 0;
    int rc_u16fl = test_u16_find_lt(&u16fl_mm);
    printf("PARITY u16_find_lt: mismatches=%u  status=%s\n", u16fl_mm, rc_u16fl == 0 ? "PASS" : "FAIL");

    uint32_t i16cg_mm = 0;
    int rc_i16cg = test_i16_count_gt(&i16cg_mm);
    printf("PARITY i16_count_gt: mismatches=%u  status=%s\n", i16cg_mm, rc_i16cg == 0 ? "PASS" : "FAIL");

    uint32_t i16cl_mm = 0;
    int rc_i16cl = test_i16_count_lt(&i16cl_mm);
    printf("PARITY i16_count_lt: mismatches=%u  status=%s\n", i16cl_mm, rc_i16cl == 0 ? "PASS" : "FAIL");

    uint32_t i16fg_mm = 0;
    int rc_i16fg = test_i16_find_gt(&i16fg_mm);
    printf("PARITY i16_find_gt: mismatches=%u  status=%s\n", i16fg_mm, rc_i16fg == 0 ? "PASS" : "FAIL");

    uint32_t i16fl_mm = 0;
    int rc_i16fl = test_i16_find_lt(&i16fl_mm);
    printf("PARITY i16_find_lt: mismatches=%u  status=%s\n", i16fl_mm, rc_i16fl == 0 ? "PASS" : "FAIL");

    uint32_t i32cg_mm = 0;
    int rc_i32cg = test_i32_count_gt(&i32cg_mm);
    printf("PARITY i32_count_gt: mismatches=%u  status=%s\n", i32cg_mm, rc_i32cg == 0 ? "PASS" : "FAIL");

    uint32_t i32cl_mm = 0;
    int rc_i32cl = test_i32_count_lt(&i32cl_mm);
    printf("PARITY i32_count_lt: mismatches=%u  status=%s\n", i32cl_mm, rc_i32cl == 0 ? "PASS" : "FAIL");

    uint32_t i32fg_mm = 0;
    int rc_i32fg = test_i32_find_gt(&i32fg_mm);
    printf("PARITY i32_find_gt: mismatches=%u  status=%s\n", i32fg_mm, rc_i32fg == 0 ? "PASS" : "FAIL");

    uint32_t i32fl_mm = 0;
    int rc_i32fl = test_i32_find_lt(&i32fl_mm);
    printf("PARITY i32_find_lt: mismatches=%u  status=%s\n", i32fl_mm, rc_i32fl == 0 ? "PASS" : "FAIL");

    uint32_t i32sm_mm = 0;
    int rc_i32sm = test_i32_sum(&i32sm_mm);
    printf("PARITY i32_sum: mismatches=%u  status=%s\n", i32sm_mm, rc_i32sm == 0 ? "PASS" : "FAIL");

    uint32_t i32eq_mm = 0;
    int rc_i32eq = test_i32_eq_count(&i32eq_mm);
    printf("PARITY i32_eq_count: mismatches=%u  status=%s\n", i32eq_mm, rc_i32eq == 0 ? "PASS" : "FAIL");

    uint32_t i32fe_mm = 0;
    int rc_i32fe = test_i32_find_eq(&i32fe_mm);
    printf("PARITY i32_find_eq: mismatches=%u  status=%s\n", i32fe_mm, rc_i32fe == 0 ? "PASS" : "FAIL");

    uint32_t i32fn_mm = 0;
    int rc_i32fn = test_i32_find_ne(&i32fn_mm);
    printf("PARITY i32_find_ne: mismatches=%u  status=%s\n", i32fn_mm, rc_i32fn == 0 ? "PASS" : "FAIL");

    uint32_t i16eq_mm = 0;
    int rc_i16eq = test_i16_eq_count(&i16eq_mm);
    printf("PARITY i16_eq_count: mismatches=%u  status=%s\n", i16eq_mm, rc_i16eq == 0 ? "PASS" : "FAIL");

    uint32_t i16fe_mm = 0;
    int rc_i16fe = test_i16_find_eq(&i16fe_mm);
    printf("PARITY i16_find_eq: mismatches=%u  status=%s\n", i16fe_mm, rc_i16fe == 0 ? "PASS" : "FAIL");

    uint32_t i16fn_mm = 0;
    int rc_i16fn = test_i16_find_ne(&i16fn_mm);
    printf("PARITY i16_find_ne: mismatches=%u  status=%s\n", i16fn_mm, rc_i16fn == 0 ? "PASS" : "FAIL");

    uint32_t bfn_mm = 0;
    int rc_bfn = test_byte_find_ne(&bfn_mm);
    printf("PARITY byte_find_ne: mismatches=%u  status=%s\n", bfn_mm, rc_bfn == 0 ? "PASS" : "FAIL");

    uint32_t bsum_mm = 0;
    int rc_bsum = test_byte_sum_u64(&bsum_mm);
    printf("PARITY byte_sum_u64: mismatches=%u  status=%s\n", bsum_mm, rc_bsum == 0 ? "PASS" : "FAIL");

    uint32_t bfe_mm = 0;
    int rc_bfe = test_byte_find_eq(&bfe_mm);
    printf("PARITY byte_find_eq: mismatches=%u  status=%s\n", bfe_mm, rc_bfe == 0 ? "PASS" : "FAIL");

    uint32_t u16s64_mm = 0;
    int rc_u16s64 = test_u16_sum_u64(&u16s64_mm);
    printf("PARITY u16_sum_u64: mismatches=%u  status=%s\n", u16s64_mm, rc_u16s64 == 0 ? "PASS" : "FAIL");

    uint32_t aabb_mm = 0;
    int rc_aabb = test_aabb_overlap4(&aabb_mm);
    printf("PARITY aabb_overlap4: mismatches=%u  status=%s\n", aabb_mm, rc_aabb == 0 ? "PASS" : "FAIL");

    float dist_err = 0.0f;
    uint32_t dist_mm = 0;
    int rc_dist = test_vec3_dist_sq4(&dist_err, &dist_mm);
    printf("PARITY vec3_dist_sq4: err=%.8g  mask_mismatches=%u  status=%s\n",
           (double)dist_err, dist_mm, rc_dist == 0 ? "PASS" : "FAIL");

    float vel_err = 0.0f;
    int rc_vel = test_vel_integrate_batch(&vel_err);
    printf("PARITY vel_integrate_batch: err=%.8g  status=%s\n",
           (double)vel_err, rc_vel == 0 ? "PASS" : "FAIL");

    float quat_err = 0.0f;
    int rc_quat = test_quat_mul4(&quat_err);
    printf("PARITY quat_mul4:  err=%.8g  status=%s\n",
           (double)quat_err, rc_quat == 0 ? "PASS" : "FAIL");

    float mix_err = 0.0f;
    uint32_t mix_nan = 0;
    int rc_mix = test_pcm_mix_clamp(&mix_err, &mix_nan);
    printf("PARITY pcm_mix_clamp: err=%.8g  nan_mismatches=%u  status=%s\n",
           (double)mix_err, mix_nan, rc_mix == 0 ? "PASS" : "FAIL");

    uint32_t dxor_mm = 0;
    int rc_dxor = test_delta_xor(&dxor_mm);
    printf("PARITY delta_xor:  mismatches=%u  status=%s\n", dxor_mm, rc_dxor == 0 ? "PASS" : "FAIL");

    uint32_t f2s_mm = 0;
    int rc_f2s = test_pcm_f32_to_s16(&f2s_mm);
    printf("PARITY pcm_f32_to_s16: mismatches=%u  status=%s\n", f2s_mm, rc_f2s == 0 ? "PASS" : "FAIL");

    float dn_dot_err = 0.0f, dn_norm_err = 0.0f;
    uint32_t dn_mm = 0;
    int rc_dn = test_vec3_dot_norm4(&dn_dot_err, &dn_norm_err, &dn_mm);
    printf("PARITY vec3_dot_norm4: dot_err=%.8g  norm_err=%.8g  mismatches=%u  status=%s\n",
           (double)dn_dot_err, (double)dn_norm_err, dn_mm, rc_dn == 0 ? "PASS" : "FAIL");

    float inv_err = 0.0f;
    uint32_t inv_mm = 0;
    int rc_inv = test_mat4_invert(&inv_err, &inv_mm);
    printf("PARITY mat4_invert: err=%.8g  mismatches=%u  status=%s\n",
           (double)inv_err, inv_mm, rc_inv == 0 ? "PASS" : "FAIL");

    float lerp_err = 0.0f;
    uint32_t lerp_mm = 0;
    int rc_lerp = test_vec3_lerp_batch(&lerp_err, &lerp_mm);
    printf("PARITY vec3_lerp_batch: err=%.8g  mismatches=%u  status=%s\n",
           (double)lerp_err, lerp_mm, rc_lerp == 0 ? "PASS" : "FAIL");

    float obb_err = 0.0f;
    uint32_t obb_mm = 0;
    int rc_obb = test_ray_obb4(&obb_err, &obb_mm);
    printf("PARITY ray_obb4:   err=%.8g  mask_mismatches=%u  status=%s\n",
           (double)obb_err, obb_mm, rc_obb == 0 ? "PASS" : "FAIL");

    uint32_t sw_mm = 0;
    int rc_sw = test_aabb_sweep_batch(&sw_mm);
    printf("PARITY aabb_sweep_batch: mismatches=%u  status=%s\n", sw_mm, rc_sw == 0 ? "PASS" : "FAIL");

    float slerp_err = 0.0f;
    uint32_t slerp_mm = 0;
    int rc_slerp = test_quat_slerp4(&slerp_err, &slerp_mm);
    printf("PARITY quat_slerp4: err=%.8g  mismatches=%u  status=%s\n",
           (double)slerp_err, slerp_mm, rc_slerp == 0 ? "PASS" : "FAIL");

    /* Integration check: map_spatial_ray_obb4 vs map_spatial_ray_box on MapShootableBox (rotated + unrotated). */
    uint32_t ms_obb_mm = 0;
    {
        MapShootableBox boxes[4];
        memset(boxes, 0, sizeof(boxes));
        const float angles[4] = {0.0f, 0.55f, -1.1f, 0.78539816f};
        for (int i = 0; i < 4; i++) {
            const float cx = (float)(i * 8 - 12);
            const float cz = (float)(i * 3 - 4);
            const float hx = 2.0f + (float)i * 0.5f;
            const float hz = 3.0f;
            boxes[i].center_x = cx;
            boxes[i].center_z = cz;
            boxes[i].half_x = hx;
            boxes[i].half_z = hz;
            boxes[i].min_y = 0.0f;
            boxes[i].max_y = 10.0f;
            boxes[i].min_x = cx - hx;
            boxes[i].max_x = cx + hx;
            boxes[i].min_z = cz - hz;
            boxes[i].max_z = cz + hz;
            boxes[i].rotated = (uint8_t)(i > 0);
            boxes[i].cos_y = cosf(angles[i]);
            boxes[i].sin_y = sinf(angles[i]);
            boxes[i].object_index = i;
        }
        const MapShootableBox *ptrs[4] = {&boxes[0], &boxes[1], &boxes[2], &boxes[3]};
        const MapShootableBox *ptrs_hole[4] = {&boxes[0], NULL, &boxes[2], NULL};
        const vec3 origins[3] = {{-20.0f, 5.0f, -10.0f}, {-12.0f, 5.0f, -4.0f}, {0.0f, 20.0f, 0.0f}};
        const vec3 dirs[3] = {{45.0f, 0.0f, 18.0f}, {20.0f, 0.0f, 0.0f}, {0.0f, -40.0f, 0.0f}};
        for (int r = 0; r < 3; r++) {
            float got_t[4] = {0};
            uint32_t mask = map_spatial_ray_obb4(ptrs, 4, origins[r], dirs[r], 1.0f, got_t);
            for (int i = 0; i < 4; i++) {
                float ref_t = map_spatial_ray_box(origins[r], dirs[r], &boxes[i]);
                int ref_hit = (ref_t > 0.0f && ref_t <= 1.0f);
                int got_hit = ((mask & (1u << i)) != 0);
                if (ref_hit != got_hit) ms_obb_mm++;
                else if (ref_hit && fabsf(got_t[i] - ref_t) > 1e-4f) ms_obb_mm++;
                else if (!ref_hit && got_t[i] != -1.0f) ms_obb_mm++;
            }
        }
        float hole_t[4] = {0};
        uint32_t hole_mask = map_spatial_ray_obb4(ptrs_hole, 4, origins[0], dirs[0], 1.0f, hole_t);
        if ((hole_mask & ((1u << 1) | (1u << 3))) != 0 || hole_t[1] != -1.0f || hole_t[3] != -1.0f) ms_obb_mm++;
        if (map_spatial_ray_obb4(ptrs, 0, origins[0], dirs[0], 1.0f, hole_t) != 0) ms_obb_mm++;
    }
    int rc_ms_obb = (ms_obb_mm != 0);
    printf("PARITY map_spatial_ray_obb4: mismatches=%u  status=%s\n",
           ms_obb_mm, rc_ms_obb == 0 ? "PASS" : "FAIL");

    if (rc_mat4 || rc_ray || rc_crc || rc_ws || rc_wsmc || rc_utf8 || rc_hex || rc_hdec || rc_b64 || rc_b64d || rc_b64ud || rc_jes || rc_tl || rc_tu || rc_mc2 || rc_mc1 || rc_aec || rc_meq || rc_bc || rc_mcn || rc_xks || rc_bmm || rc_miz || rc_dig || rc_u32s || rc_ahex || rc_u32mm || rc_aprn || rc_u32eq || rc_aalp || rc_brep || rc_aaln || rc_atrm || rc_atrr || rc_u16mm || rc_i16mm || rc_i16am || rc_aupp || rc_alow || rc_i32mm || rc_i32am || rc_u16s || rc_u16eq || rc_aabb || rc_dist || rc_vel ||
        rc_quat || rc_mix || rc_dxor || rc_f2s || rc_dn || rc_inv || rc_lerp ||
        rc_obb || rc_sw || rc_slerp || rc_ms_obb || rc_i16s || rc_bfg || rc_bfl || rc_u32fe || rc_u32fne || rc_u16fe || rc_u16fne || rc_bcg || rc_bcl || rc_u32cg || rc_u32cl || rc_u16cg || rc_u16cl || rc_u32fg || rc_u32fl || rc_u16fg || rc_u16fl || rc_i16cg || rc_i16cl || rc_i16fg || rc_i16fl || rc_i32cg || rc_i32cl || rc_i32fg || rc_bfe || rc_u16s64) {
        return 1;
    }

    bench_all();
    return 0;
}
