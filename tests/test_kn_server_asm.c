#define _POSIX_C_SOURCE 200809L
#include <kn_asm.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__x86_64__) || defined(_M_X64)
extern void kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale);
#endif

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

__attribute__((noinline))
static void ref_quantize_pos4(int16_t out[4], const float pos[4], float scale) {
    for (int i = 0; i < 4; i++) {
        float v = pos[i] * scale;
        long r = lrintf(v);
        if (r > 32767) r = 32767;
        if (r < -32768) r = -32768;
        out[i] = (int16_t)r;
    }
}

static void dispatch_quantize_pos4(int16_t out[4], const float pos[4], float scale) {
#if defined(__x86_64__) || defined(_M_X64)
    if (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2) {
        kn_srv_quantize_pos4_avx2(out, pos, scale);
        return;
    }
#endif
    ref_quantize_pos4(out, pos, scale);
}

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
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
    };
    const float scales[] = {1.0f, 10.0f, 32.0f, 100.0f, 0.5f};

    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for (size_t si = 0; si < sizeof(scales) / sizeof(scales[0]); si++) {
            int16_t got[4] = {0}, exp[4] = {0};
            dispatch_quantize_pos4(got, cases[ci], scales[si]);
            ref_quantize_pos4(exp, cases[ci], scales[si]);
            if (memcmp(got, exp, sizeof(got)) != 0) {
                fprintf(stderr, "FAIL quantize_pos4 case=%zu scale=%g got=[%d,%d,%d,%d] exp=[%d,%d,%d,%d]\n",
                        ci, scales[si], got[0], got[1], got[2], got[3], exp[0], exp[1], exp[2], exp[3]);
                return 1;
            }
        }
    }
    printf("PASS kn_srv_quantize_pos4_avx2 (4 vectors x 5 scales including saturation, caps=0x%x)\n",
           kn_asm_cpu_caps());
    return 0;
}

static void bench_quantize(void) {
    const int q_iters = 5000000;
    float pos[4] = {12.34f, -56.78f, 90.12f, 0.5f};
    int16_t out[4] = {0};
    volatile int64_t sink_q = 0;

    double t0 = now_sec();
    for (int i = 0; i < q_iters; i++) {
        pos[0] = (float)(i & 1023) * 0.25f;
        ref_quantize_pos4(out, pos, 16.0f);
        sink_q += out[0] + out[1];
    }
    double t_ref = now_sec() - t0;

    t0 = now_sec();
    for (int i = 0; i < q_iters; i++) {
        pos[0] = (float)(i & 1023) * 0.25f;
        dispatch_quantize_pos4(out, pos, 16.0f);
        sink_q += out[0] + out[1];
    }
    double t_asm = now_sec() - t0;
    printf("BENCH quantize4 (4 floats x %d): ref=%.4fs asm=%.4fs speedup=%.2fx (sink=%lld)\n",
           q_iters, t_ref, t_asm, t_ref / (t_asm > 0.0 ? t_asm : 1e-9), (long long)sink_q);
}

int main(void) {
    int fails = 0;
    fails += test_shared_crc32c();
    fails += test_shared_ws_unmask();
    fails += test_quantize_pos4();
    if (fails) return 1;
    bench_quantize();
    return 0;
}
