#define _POSIX_C_SOURCE 200809L
#include <kn_asm.h>
#include <kn_server_asm.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* CMakeLists.txt does not list kn_server_asm_dispatch.c on test_kn_server_asm. */
#include "../server/src/asm/kn_server_asm_dispatch.c"

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static float rng_f32(uint32_t *s, float lo, float hi) {
    uint32_t u = xorshift32(s) >> 8;
    float t = (float)u * (1.0f / 16777216.0f);
    return lo + (hi - lo) * t;
}

static int test_shared_crc32c(void) {
    const char *vec = "123456789";
    uint32_t rfc = kn_asm_crc32c(0u, (const uint8_t *)vec, 9);
    if (rfc != 0xe3069283u) {
        fprintf(stderr, "FAIL shared kn_asm_crc32c RFC3720: got 0x%08x expected 0xe3069283\n", rfc);
        return 1;
    }
    uint8_t buf[1024];
    uint32_t rng = 0x13572468u;
    for (size_t i = 0; i < sizeof(buf); i++) buf[i] = (uint8_t)xorshift32(&rng);

    uint32_t whole = kn_asm_crc32c(0u, buf, sizeof(buf));
    uint32_t part = kn_asm_crc32c(0u, buf, 333);
    part = kn_asm_crc32c(part, buf + 333, sizeof(buf) - 333);
    uint32_t exp = kn_crc32c_scalar(0u, buf, sizeof(buf));
    if (whole != exp || part != exp) {
        fprintf(stderr, "FAIL shared kn_asm_crc32c parity: whole=0x%08x part=0x%08x exp=0x%08x\n", whole, part, exp);
        return 1;
    }
    printf("PASS shared kn_asm_crc32c (backend=%s RFC3720=0x%08x)\n", kn_asm_backend_name(), rfc);
    return 0;
}

static int test_shared_ws_unmask(void) {
    uint8_t src[1024], a[1024], b[1024];
    uint32_t rng = 0xabcdef01u;
    for (size_t i = 0; i < sizeof(src); i++) src[i] = (uint8_t)xorshift32(&rng);

    const size_t lengths[] = {0, 1, 3, 4, 7, 31, 32, 33, 67, 1024};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t len = lengths[i];
        uint32_t mask = 0xa1b2c3d4u ^ (uint32_t)(len * 131);
        memcpy(a, src, sizeof(src));
        memcpy(b, src, sizeof(src));
        kn_asm_ws_unmask(a, len, mask);
        kn_ws_unmask_scalar(b, len, mask);
        if (memcmp(a, b, sizeof(src)) != 0) {
            fprintf(stderr, "FAIL shared kn_asm_ws_unmask len=%zu\n", len);
            return 1;
        }
        kn_asm_ws_unmask(a, len, mask);
        if (memcmp(a, src, sizeof(src)) != 0) {
            fprintf(stderr, "FAIL shared kn_asm_ws_unmask roundtrip len=%zu\n", len);
            return 1;
        }
    }
    printf("PASS shared kn_asm_ws_unmask (10 lengths + roundtrip)\n");
    return 0;
}

static int test_quantize_pos4(void) {
    const float cases[][4] = {
        {0.0f, 1.0f, -1.0f, 123.45f},
        {5000.0f, -5000.0f, 0.25f, -0.75f},
        {32767.4f, -32768.4f, 100.5f, -100.5f},
        {12.3456f, -98.7654f, 0.001f, 327.67f},
        {-2040.0f, 2040.0f, -2048.0f, 2048.0f},
    };
    const float scales[] = {1.0f, 10.0f, 16.0f, 32.0f, 100.0f, 0.5f};

    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for (size_t si = 0; si < sizeof(scales) / sizeof(scales[0]); si++) {
            int16_t got[4] = {0}, exp[4] = {0};
            kn_asm_srv_quantize_pos4(got, cases[ci], scales[si]);
            kn_srv_quantize_pos4_scalar(exp, cases[ci], scales[si]);
            if (memcmp(got, exp, sizeof(got)) != 0) {
                fprintf(stderr, "FAIL quantize_pos4 case=%zu scale=%g got=[%d,%d,%d,%d] exp=[%d,%d,%d,%d]\n",
                        ci, scales[si], got[0], got[1], got[2], got[3], exp[0], exp[1], exp[2], exp[3]);
                return 1;
            }
        }
    }

    /* Unaligned (+1 float / +1 int16) with sentinels (N+2). */
    float raw_pos[6] = {999.0f, -12.5f, 34.75f, -56.125f, 78.875f, -999.0f};
    int16_t raw_got[6] = {-22222, 0, 0, 0, 0, 22222};
    int16_t raw_exp[6] = {-22222, 0, 0, 0, 0, 22222};
    kn_asm_srv_quantize_pos4(raw_got + 1, raw_pos + 1, 16.0f);
    kn_srv_quantize_pos4_scalar(raw_exp + 1, raw_pos + 1, 16.0f);
    if (raw_got[0] != -22222 || raw_got[5] != 22222 || memcmp(raw_got + 1, raw_exp + 1, 8) != 0) {
        fprintf(stderr, "FAIL quantize_pos4 unaligned/sentinel\n");
        return 1;
    }

    printf("PASS kn_srv_quantize_pos4_avx2 (5 vectors x 6 scales + unaligned, caps=0x%x)\n",
           kn_asm_cpu_caps());
    return 0;
}

static int test_unquantize_pos4(void) {
    const int16_t cases[][4] = {
        {0, 1, -1, 16},
        {32767, -32768, 12345, -12345},
        {-32640, 32640, -512, 512},
        {1, -1, 32766, -32767},
    };
    const float inv_scales[] = {1.0f, 0.5f, 1.0f / 16.0f, 1.0f / 64.0f, 1.0f / 100.0f};
    float max_err = 0.0f;

    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for (size_t si = 0; si < sizeof(inv_scales) / sizeof(inv_scales[0]); si++) {
            float got[4] = {0}, exp[4] = {0};
            kn_asm_srv_unquantize_pos4(got, cases[ci], inv_scales[si]);
            kn_srv_unquantize_pos4_scalar(exp, cases[ci], inv_scales[si]);
            for (int i = 0; i < 4; i++) {
                float e = fabsf(got[i] - exp[i]);
                if (e > max_err) max_err = e;
                if (got[i] != exp[i]) {
                    fprintf(stderr, "FAIL unquantize_pos4 case=%zu si=%zu i=%d got=%g exp=%g\n",
                            ci, si, i, got[i], exp[i]);
                    return 1;
                }
            }
        }
    }

    /* Unaligned (+1 int16 / +1 float) with sentinels (N+2). */
    int16_t raw_q[6] = {-11111, -32768, -100, 100, 32767, 11111};
    float raw_got[6] = {-777.5f, 0, 0, 0, 0, 777.5f};
    float raw_exp[6] = {-777.5f, 0, 0, 0, 0, 777.5f};
    kn_asm_srv_unquantize_pos4(raw_got + 1, raw_q + 1, 1.0f / 16.0f);
    kn_srv_unquantize_pos4_scalar(raw_exp + 1, raw_q + 1, 1.0f / 16.0f);
    if (raw_got[0] != -777.5f || raw_got[5] != 777.5f ||
        memcmp(raw_got + 1, raw_exp + 1, 16) != 0) {
        fprintf(stderr, "FAIL unquantize_pos4 unaligned/sentinel\n");
        return 1;
    }

    /* Roundtrip quantize -> unquantize error bound on 50,000 random vectors in [-2000, 2000]. */
    uint32_t rng = 0x2468ace0u;
    const float scale = 16.0f;
    const float inv_scale = 1.0f / scale;
    float max_rt_err = 0.0f;
    for (int iter = 0; iter < 50000; iter++) {
        float pos[4], rt[4];
        int16_t q[4];
        for (int i = 0; i < 4; i++) pos[i] = rng_f32(&rng, -2000.0f, 2000.0f);
        kn_asm_srv_quantize_pos4(q, pos, scale);
        kn_asm_srv_unquantize_pos4(rt, q, inv_scale);
        for (int i = 0; i < 4; i++) {
            float e = fabsf(rt[i] - pos[i]);
            if (e > max_rt_err) max_rt_err = e;
        }
    }
    if (max_rt_err > 0.5f * inv_scale + 1e-5f) {
        fprintf(stderr, "FAIL unquantize_pos4 roundtrip max_rt_err=%.8g\n", (double)max_rt_err);
        return 1;
    }

    printf("PASS kn_srv_unquantize_pos4_avx2 (parity_err=%.8g roundtrip_max_err=%.8g <= %.6g)\n",
           (double)max_err, (double)max_rt_err, (double)(0.5f * inv_scale));
    return 0;
}

static int16_t ref_sd_quant_i16(float v, float scale) {
    if (!isfinite(v)) return 0;
    float s = roundf(v * scale);
    if (s <= -32767.0f) return -32767;
    if (s >= 32767.0f) return 32767;
    return (int16_t)s;
}

static int test_quantize_i16_sym4(void) {
    const float pi = 3.14159265358979323846f;
    const float ang_scale = 32767.0f / pi;
    const float vals_cases[][4] = {
        {0.0f, -0.0f, 0.5f, -0.5f},
        {0.49999997f, -0.49999997f, 1.5f, -1.5f},
        {2.5f, -2.5f, 32766.5f, -32766.5f},
        {32767.4f, -32767.4f, 32768.0f, -32768.0f},
        {1e38f, -1e38f, NAN, INFINITY},
        {-INFINITY, 123.5f / 16.0f, -123.5f / 16.0f, 2040.0f},
    };
    const float scales_cases[][4] = {
        {1.0f, 1.0f, 1.0f, 1.0f},
        {16.0f, 16.0f, 16.0f, 4.0f},
        {64.0f, 64.0f, 64.0f, 256.0f},
        {ang_scale, ang_scale, ang_scale, ang_scale},
    };
    int fails = 0;
    int printed = 0;
    for (size_t ci = 0; ci < sizeof(vals_cases) / sizeof(vals_cases[0]); ci++) {
        for (size_t si = 0; si < sizeof(scales_cases) / sizeof(scales_cases[0]); si++) {
            int16_t got[4] = {0}, exp[4] = {0}, ref[4] = {0};
            kn_asm_srv_quantize_i16_sym4(got, vals_cases[ci], scales_cases[si]);
            kn_srv_quantize_i16_sym4_scalar(exp, vals_cases[ci], scales_cases[si]);
            for (int k = 0; k < 4; k++) ref[k] = ref_sd_quant_i16(vals_cases[ci][k], scales_cases[si][k]);
            if (memcmp(got, exp, sizeof(got)) != 0 || memcmp(got, ref, sizeof(got)) != 0) {
                if (printed < 8) {
                    fprintf(stderr, "FAIL quantize_i16_sym4 ci=%zu si=%zu got=[%d,%d,%d,%d] exp=[%d,%d,%d,%d]\n",
                            ci, si, got[0], got[1], got[2], got[3], exp[0], exp[1], exp[2], exp[3]);
                    printed++;
                }
                fails++;
            }
        }
    }

    /* Unaligned (+1 float / +1 int16) with sentinels (N+2). */
    float raw_v[6] = {999.0f, 0.5f, -0.5f, 12.25f, -12.25f, -999.0f};
    float raw_s[6] = {1.0f, 1.0f, 1.0f, 16.0f, 64.0f, 1.0f};
    int16_t raw_got[6] = {-21111, 0, 0, 0, 0, 21111};
    int16_t raw_exp[6] = {-21111, 0, 0, 0, 0, 21111};
    kn_asm_srv_quantize_i16_sym4(raw_got + 1, raw_v + 1, raw_s + 1);
    kn_srv_quantize_i16_sym4_scalar(raw_exp + 1, raw_v + 1, raw_s + 1);
    if (raw_got[0] != -21111 || raw_got[5] != 21111 || memcmp(raw_got + 1, raw_exp + 1, 8) != 0) {
        fprintf(stderr, "FAIL quantize_i16_sym4 unaligned/sentinel\n");
        fails++;
    }

    /* 100,000 random floats including half-integers and wire overflow. */
    uint32_t rng = 0x9e3779b9u;
    const float wire_scales[4] = {16.0f, 64.0f, 4.0f, 256.0f};
    for (int iter = 0; iter < 100000; iter++) {
        float v[4];
        for (int i = 0; i < 4; i++) {
            v[i] = (iter & 7) == 0 ? rng_f32(&rng, -3000.0f, 3000.0f)
                 : (float)((int32_t)(xorshift32(&rng) % 2001u) - 1000) * 0.5f / wire_scales[i];
        }
        int16_t got[4], exp[4];
        kn_asm_srv_quantize_i16_sym4(got, v, wire_scales);
        kn_srv_quantize_i16_sym4_scalar(exp, v, wire_scales);
        if (memcmp(got, exp, sizeof(got)) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL quantize_i16_sym4 rand iter=%d got=[%d,%d,%d,%d] exp=[%d,%d,%d,%d]\n",
                        iter, got[0], got[1], got[2], got[3], exp[0], exp[1], exp[2], exp[3]);
                printed++;
            }
            fails++;
        }
    }
    if (fails) return 1;
    printf("PASS kn_srv_quantize_i16_sym4_avx2 (roundf/finite/sym-clamp/unaligned + 100k random, mismatches=0)\n");
    return 0;
}

static int test_quantize_dir4(void) {
    const float pi = 3.14159265358979323846f;
    const float yaw_cases[][4] = {
        {0.0f, pi, -pi, 0.5f * pi},
        {2.0f * pi, -2.0f * pi, 3.0f * pi, -3.0f * pi},
        {7.5f * pi, -7.5f * pi, 100.0f, -100.0f},
        {NAN, INFINITY, -INFINITY, -0.0f},
        {1000.123f, -1000.456f, 0.0001f, -0.0001f},
    };
    const float pitch_cases[][4] = {
        {0.0f, 0.5f * pi, -0.5f * pi, 0.25f * pi},
        {pi, -pi, 10.0f, -10.0f},
        {0.5f * pi + 0.001f, -0.5f * pi - 0.001f, 1.57f, -1.57f},
        {NAN, INFINITY, -INFINITY, -0.0f},
        {0.1f, -0.2f, 1.2345f, -1.2345f},
    };

    int printed = 0;
    int fails = 0;
    for (size_t ci = 0; ci < sizeof(yaw_cases) / sizeof(yaw_cases[0]); ci++) {
        int16_t got[8] = {0}, exp[8] = {0};
        kn_asm_srv_quantize_dir4(got, yaw_cases[ci], pitch_cases[ci]);
        kn_srv_quantize_dir4_scalar(exp, yaw_cases[ci], pitch_cases[ci]);
        if (memcmp(got, exp, sizeof(got)) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL quantize_dir4 case=%zu got=[%d,%d,%d,%d,%d,%d,%d,%d] exp=[%d,%d,%d,%d,%d,%d,%d,%d]\n",
                        ci,
                        got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7],
                        exp[0], exp[1], exp[2], exp[3], exp[4], exp[5], exp[6], exp[7]);
                printed++;
            }
            fails++;
        }
        /* Non-finite lane check: case 3 lanes 0..2 must be exact 0. */
        if (ci == 3) {
            for (int k = 0; k < 6; k++) {
                if (got[k] != 0) {
                    fprintf(stderr, "FAIL quantize_dir4 non-finite lane %d got=%d\n", k, got[k]);
                    fails++;
                }
            }
        }
    }

    /* Unaligned (+1 float / +1 int16) with sentinels (N+2). */
    float raw_y[6] = {123.0f, 3.5f * pi, -3.5f * pi, 0.75f, -1.25f, -123.0f};
    float raw_p[6] = {456.0f, 2.0f, -2.0f, 0.3f, -0.4f, -456.0f};
    int16_t raw_got[10] = {-30001, 0, 0, 0, 0, 0, 0, 0, 0, 30001};
    int16_t raw_exp[10] = {-30001, 0, 0, 0, 0, 0, 0, 0, 0, 30001};
    kn_asm_srv_quantize_dir4(raw_got + 1, raw_y + 1, raw_p + 1);
    kn_srv_quantize_dir4_scalar(raw_exp + 1, raw_y + 1, raw_p + 1);
    if (raw_got[0] != -30001 || raw_got[9] != 30001 ||
        memcmp(raw_got + 1, raw_exp + 1, 16) != 0) {
        fprintf(stderr, "FAIL quantize_dir4 unaligned/sentinel\n");
        fails++;
    }

    /* 50,000 random angle pairs including wrap-around and clamped pitch. */
    uint32_t rng = 0x55aa33ccu;
    int max_lsb_diff = 0;
    for (int iter = 0; iter < 50000; iter++) {
        float y[4], p[4];
        for (int i = 0; i < 4; i++) {
            y[i] = rng_f32(&rng, -50.0f, 50.0f);
            p[i] = rng_f32(&rng, -4.0f, 4.0f);
        }
        int16_t got[8], exp[8];
        kn_asm_srv_quantize_dir4(got, y, p);
        kn_srv_quantize_dir4_scalar(exp, y, p);
        for (int k = 0; k < 8; k++) {
            int d = abs((int)got[k] - (int)exp[k]);
            if (d > max_lsb_diff) max_lsb_diff = d;
            if (got[k] < -32767 || got[k] > 32767) fails++;
        }
    }
    if (max_lsb_diff > 0) {
        fprintf(stderr, "FAIL quantize_dir4 random max_lsb_diff=%d\n", max_lsb_diff);
        fails++;
    }
    if (fails) return 1;
    printf("PASS kn_srv_quantize_dir4_avx2 (wrap/clamp/non-finite/unaligned + 50k random, max_lsb_diff=%d)\n",
           max_lsb_diff);
    return 0;
}

static int test_diff_u32_mask(void) {
    uint32_t rng = 0xdeadc0deu;
    const size_t max_n = 4099 + 16;
    const size_t max_m = (max_n + 7) / 8 + 4;
    uint32_t *cur = (uint32_t *)malloc(max_n * sizeof(uint32_t));
    uint32_t *prev = (uint32_t *)malloc(max_n * sizeof(uint32_t));
    uint8_t *m_got = (uint8_t *)malloc(max_m);
    uint8_t *m_exp = (uint8_t *)malloc(max_m);
    if (!cur || !prev || !m_got || !m_exp) {
        free(cur); free(prev); free(m_got); free(m_exp);
        return 1;
    }

    /* NULL / zero guards. */
    if (kn_asm_srv_diff_u32_mask(NULL, prev, 16, m_got) != 0 ||
        kn_asm_srv_diff_u32_mask(cur, NULL, 16, m_got) != 0 ||
        kn_asm_srv_diff_u32_mask(cur, prev, 0, m_got) != 0) {
        fprintf(stderr, "FAIL diff_u32_mask null/zero guard\n");
        free(cur); free(prev); free(m_got); free(m_exp);
        return 1;
    }

    int fails = 0;
    int printed = 0;

    /* Sweep every length 0..65 plus larger boundaries. */
    size_t lengths[73];
    size_t nl = 0;
    for (size_t n = 0; n <= 65; n++) lengths[nl++] = n;
    lengths[nl++] = 95;
    lengths[nl++] = 96;
    lengths[nl++] = 97;
    lengths[nl++] = 127;
    lengths[nl++] = 128;
    lengths[nl++] = 129;
    lengths[nl++] = 4099;

    for (size_t li = 0; li < nl; li++) {
        size_t n = lengths[li];
        size_t off = li & 7u; /* unaligned offsets */
        size_t mbytes = (n + 7) / 8;

        for (size_t i = 0; i < n; i++) {
            uint32_t v = xorshift32(&rng);
            cur[off + i] = v;
            prev[off + i] = (xorshift32(&rng) & 3u) == 0 ? (v ^ (1u << (i & 31))) : v;
        }

        /* Sentinel guards around output mask (N+2 bytes). */
        memset(m_got, 0xA5, max_m);
        memset(m_exp, 0xA5, max_m);

        /* Pattern 0: random sparse diffs */
        size_t c_got = kn_asm_srv_diff_u32_mask(cur + off, prev + off, n, m_got + 1);
        size_t c_exp = kn_srv_diff_u32_mask_scalar(cur + off, prev + off, n, m_exp + 1);
        size_t c_nomask = kn_asm_srv_diff_u32_mask(cur + off, prev + off, n, NULL);
        if (c_got != c_exp || c_nomask != c_exp ||
            m_got[0] != 0xA5 || m_got[mbytes + 1] != 0xA5 ||
            memcmp(m_got + 1, m_exp + 1, mbytes) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL diff_u32_mask random n=%zu off=%zu got=%zu exp=%zu nomask=%zu\n",
                        n, off, c_got, c_exp, c_nomask);
                printed++;
            }
            fails++;
        }

        /* Pattern 1: all equal */
        memset(m_got, 0x5A, max_m);
        c_got = kn_asm_srv_diff_u32_mask(cur + off, cur + off, n, m_got + 1);
        if (c_got != 0 || m_got[0] != 0x5A || m_got[mbytes + 1] != 0x5A) {
            if (printed < 8) {
                fprintf(stderr, "FAIL diff_u32_mask all-eq n=%zu got=%zu\n", n, c_got);
                printed++;
            }
            fails++;
        }
        for (size_t b = 0; b < mbytes; b++) {
            if (m_got[1 + b] != 0) fails++;
        }

        /* Pattern 2: all different */
        for (size_t i = 0; i < n; i++) prev[off + i] = cur[off + i] ^ 0xffffffffu;
        memset(m_got, 0x5A, max_m);
        memset(m_exp, 0x5A, max_m);
        c_got = kn_asm_srv_diff_u32_mask(cur + off, prev + off, n, m_got + 1);
        c_exp = kn_srv_diff_u32_mask_scalar(cur + off, prev + off, n, m_exp + 1);
        if (c_got != n || c_exp != n ||
            m_got[0] != 0x5A || m_got[mbytes + 1] != 0x5A ||
            memcmp(m_got + 1, m_exp + 1, mbytes) != 0) {
            if (printed < 8) {
                fprintf(stderr, "FAIL diff_u32_mask all-diff n=%zu got=%zu exp=%zu\n", n, c_got, c_exp);
                printed++;
            }
            fails++;
        }
    }

    free(cur); free(prev); free(m_got); free(m_exp);
    if (fails) return 1;
    printf("PASS kn_srv_diff_u32_mask_avx2 (73 lengths 0..4099, all-eq/all-diff/sparse/NULL/unaligned/sentinels)\n");
    return 0;
}

__attribute__((noinline))
static void bench_ref_quantize_pos4(int16_t out[4], const float pos[4], float scale) {
    kn_srv_quantize_pos4_scalar(out, pos, scale);
}

__attribute__((noinline))
static void bench_ref_unquantize_pos4(float out[4], const int16_t in_q[4], float inv_scale) {
    kn_srv_unquantize_pos4_scalar(out, in_q, inv_scale);
}

__attribute__((noinline))
static void bench_ref_quantize_dir4(int16_t out_q[8], const float yaw[4], const float pitch[4]) {
    kn_srv_quantize_dir4_scalar(out_q, yaw, pitch);
}

__attribute__((noinline))
static void bench_ref_quantize_i16_sym4(int16_t out[4], const float vals[4], const float scales[4]) {
    kn_srv_quantize_i16_sym4_scalar(out, vals, scales);
}

static void bench_all(void) {
    volatile int64_t sink_i = 0;
    volatile float sink_f = 0.0f;

    /* 1. quantize_pos4 */
    {
        const int iters = 5000000;
        float pos[4] = {12.34f, -56.78f, 90.12f, 0.5f};
        int16_t out[4] = {0};
        double t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            pos[0] = (float)(i & 1023) * 0.25f;
            bench_ref_quantize_pos4(out, pos, 16.0f);
            sink_i += out[0] + out[1] + out[2] + out[3];
        }
        double t_ref = now_sec() - t0;

        t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            pos[0] = (float)(i & 1023) * 0.25f;
            kn_asm_srv_quantize_pos4(out, pos, 16.0f);
            sink_i += out[0] + out[1] + out[2] + out[3];
        }
        double t_asm = now_sec() - t0;
        printf("BENCH quantize_pos4 (%d ops): ref=%.4fs asm=%.4fs speedup=%.2fx\n",
               iters, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9));
    }

    /* 2. unquantize_pos4 */
    {
        const int iters = 5000000;
        int16_t q[4] = {1234, -5678, 9012, -345};
        float out[4] = {0};
        double t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            q[0] = (int16_t)(i & 1023);
            bench_ref_unquantize_pos4(out, q, 1.0f / 16.0f);
            sink_f += out[0] + out[1] + out[2] + out[3];
        }
        double t_ref = now_sec() - t0;

        t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            q[0] = (int16_t)(i & 1023);
            kn_asm_srv_unquantize_pos4(out, q, 1.0f / 16.0f);
            sink_f += out[0] + out[1] + out[2] + out[3];
        }
        double t_asm = now_sec() - t0;
        printf("BENCH unquantize_pos4 (%d ops): ref=%.4fs asm=%.4fs speedup=%.2fx\n",
               iters, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9));
    }

    /* 3. quantize_dir4 */
    {
        const int iters = 5000000;
        float yaw[4] = {0.5f, 3.9f, -7.2f, 12.1f};
        float pitch[4] = {0.25f, -0.75f, 1.8f, -1.9f};
        int16_t out[8] = {0};
        double t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            yaw[0] = (float)(i & 255) * 0.05f;
            bench_ref_quantize_dir4(out, yaw, pitch);
            sink_i += out[0] + out[1];
        }
        double t_ref = now_sec() - t0;

        t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            yaw[0] = (float)(i & 255) * 0.05f;
            kn_asm_srv_quantize_dir4(out, yaw, pitch);
            sink_i += out[0] + out[1];
        }
        double t_asm = now_sec() - t0;
        printf("BENCH quantize_dir4 (%d ops): ref=%.4fs asm=%.4fs speedup=%.2fx\n",
               iters, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9));
    }

    /* 3b. quantize_i16_sym4 */
    {
        const int iters = 5000000;
        float vals[4] = {12.34f, -56.78f, 90.12f, 100.5f};
        const float scales[4] = {16.0f, 16.0f, 16.0f, 4.0f};
        int16_t out[4] = {0};
        double t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            vals[0] = (float)(i & 1023) * 0.25f;
            bench_ref_quantize_i16_sym4(out, vals, scales);
            sink_i += out[0] + out[1] + out[2] + out[3];
        }
        double t_ref = now_sec() - t0;

        t0 = now_sec();
        for (int i = 0; i < iters; i++) {
            vals[0] = (float)(i & 1023) * 0.25f;
            kn_asm_srv_quantize_i16_sym4(out, vals, scales);
            sink_i += out[0] + out[1] + out[2] + out[3];
        }
        double t_asm = now_sec() - t0;
        printf("BENCH quantize_i16_sym4 (%d ops): ref=%.4fs asm=%.4fs speedup=%.2fx\n",
               iters, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9));
    }

    /* 4. diff_u32_mask (256 and 1024 fields) */
    {
        const size_t sizes[2] = {256, 1024};
        const int iters[2] = {500000, 200000};
        uint32_t *a = (uint32_t *)malloc(1024 * sizeof(uint32_t));
        uint32_t *b = (uint32_t *)malloc(1024 * sizeof(uint32_t));
        uint8_t *m = (uint8_t *)malloc(128);
        uint32_t rng = 0x12345678u;
        for (size_t i = 0; i < 1024; i++) {
            a[i] = xorshift32(&rng);
            b[i] = (i & 15) == 0 ? (a[i] ^ 1u) : a[i];
        }
        for (int s = 0; s < 2; s++) {
            size_t n = sizes[s];
            int it = iters[s];
            double t0 = now_sec();
            for (int i = 0; i < it; i++) {
                sink_i += (int64_t)kn_srv_diff_u32_mask_scalar(a, b, n, m);
            }
            double t_ref = now_sec() - t0;

            t0 = now_sec();
            for (int i = 0; i < it; i++) {
                sink_i += (int64_t)kn_asm_srv_diff_u32_mask(a, b, n, m);
            }
            double t_asm = now_sec() - t0;
            printf("BENCH diff_u32_mask_%zu (%d ops): ref=%.4fs asm=%.4fs speedup=%.2fx\n",
                   n, it, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9));
        }
        free(a); free(b); free(m);
    }

    (void)sink_i;
    (void)sink_f;
}

int main(void) {
    int fails = 0;
    fails += test_shared_crc32c();
    fails += test_shared_ws_unmask();
    fails += test_quantize_pos4();
    fails += test_unquantize_pos4();
    fails += test_quantize_i16_sym4();
    fails += test_quantize_dir4();
    fails += test_diff_u32_mask();
    if (fails) return 1;
    bench_all();
    return 0;
}
