#ifdef KN_CLIENT_ASM_TEST

#define _POSIX_C_SOURCE 200809L

#include "kn_client_asm.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

static uint32_t rng_u32(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return (uint32_t)((x * 0x2545f4914f6cdd1dULL) >> 32);
}

static float rng_f32(float lo, float hi) {
    const float t = (float)(rng_u32() & 0x00ffffffu) * (1.0f / 16777216.0f);
    return lo + (hi - lo) * t;
}

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

/* Gribb/Hartmann row-major VP -> 6 normalized planes matching client/src/scene.c. */
static void make_perspective_frustum(float planes[24]) {
    const float fov = 70.0f * (3.14159265358979323846f / 180.0f);
    const float aspect = 16.0f / 9.0f;
    const float znear = 0.1f;
    const float zfar = 2000.0f;
    const float f = 1.0f / tanf(fov * 0.5f);
    float vp[16] = {0};
    vp[0] = f / aspect;
    vp[5] = f;
    vp[10] = -(zfar + znear) / (zfar - znear);
    vp[11] = -(2.0f * zfar * znear) / (zfar - znear);
    vp[14] = -1.0f;

    for (int i = 0; i < 6; i++) {
        const int row = i / 2;
        const float sign = (i % 2) ? -1.0f : 1.0f;
        float len2 = 0.0f;
        for (int j = 0; j < 4; j++) {
            planes[i * 4 + j] = vp[12 + j] + sign * vp[row * 4 + j];
            if (j < 3) len2 += planes[i * 4 + j] * planes[i * 4 + j];
        }
        const float inv = 1.0f / sqrtf(len2);
        for (int j = 0; j < 4; j++) planes[i * 4 + j] *= inv;
    }
}

static void make_random_planes(float planes[24]) {
    for (int i = 0; i < 6; i++) {
        float nx = rng_f32(-1.0f, 1.0f);
        float ny = rng_f32(-1.0f, 1.0f);
        float nz = rng_f32(-1.0f, 1.0f);
        float len = sqrtf(nx * nx + ny * ny + nz * nz);
        if (len < 1e-4f) {
            nx = 1.0f;
            ny = 0.0f;
            nz = 0.0f;
            len = 1.0f;
        }
        planes[i * 4 + 0] = nx / len;
        planes[i * 4 + 1] = ny / len;
        planes[i * 4 + 2] = nz / len;
        planes[i * 4 + 3] = rng_f32(-50.0f, 50.0f);
    }
}

static void fill_box_batch(float minx[4], float miny[4], float minz[4],
                           float maxx[4], float maxy[4], float maxz[4],
                           int mode) {
    for (int k = 0; k < 4; k++) {
        float cx, cy, cz, ex, ey, ez;
        if (mode == 0) {
            /* Mix inside, straddling, and outside relative to perspective frustum. */
            cx = rng_f32(-120.0f, 120.0f);
            cy = rng_f32(-80.0f, 80.0f);
            cz = rng_f32(-2200.0f, 100.0f);
            ex = rng_f32(0.0f, 20.0f);
            ey = rng_f32(0.0f, 20.0f);
            ez = rng_f32(0.0f, 20.0f);
        } else if (mode == 1) {
            /* Random planes, tight range with frequent sign flips. */
            cx = rng_f32(-80.0f, 80.0f);
            cy = rng_f32(-80.0f, 80.0f);
            cz = rng_f32(-80.0f, 80.0f);
            ex = rng_f32(0.0f, 30.0f);
            ey = rng_f32(0.0f, 30.0f);
            ez = rng_f32(0.0f, 30.0f);
        } else {
            /* Degenerate point AABBs. */
            cx = rng_f32(-40.0f, 40.0f);
            cy = rng_f32(-40.0f, 40.0f);
            cz = rng_f32(-100.0f, 20.0f);
            ex = 0.0f;
            ey = 0.0f;
            ez = 0.0f;
        }
        minx[k] = cx - ex; maxx[k] = cx + ex;
        miny[k] = cy - ey; maxy[k] = cy + ey;
        minz[k] = cz - ez; maxz[k] = cz + ez;
    }
}

static int test_frustum_cull(int *out_errors) {
    float persp[24];
    make_perspective_frustum(persp);

    /* Unaligned backing arrays (+1 float offset) verify vmovups/vbroadcastf128 safety. */
    float raw_planes[25];
    float raw_minx[5], raw_miny[5], raw_minz[5];
    float raw_maxx[5], raw_maxy[5], raw_maxz[5];
    float *planes = raw_planes + 1;
    float *minx = raw_minx + 1, *miny = raw_miny + 1, *minz = raw_minz + 1;
    float *maxx = raw_maxx + 1, *maxy = raw_maxy + 1, *maxz = raw_maxz + 1;

    int errors = 0;
    const int batches = 100000;
    int visible_hist[16] = {0};

    /* Deterministic hand-checked cases: box0 inside, box1 behind near, box2 past far, box3 right outside. */
    memcpy(planes, persp, sizeof(persp));
    minx[0] = -1.0f; maxx[0] = 1.0f; miny[0] = -1.0f; maxy[0] = 1.0f; minz[0] = -20.0f; maxz[0] = -10.0f;
    minx[1] = -1.0f; maxx[1] = 1.0f; miny[1] = -1.0f; maxy[1] = 1.0f; minz[1] = 5.0f;   maxz[1] = 10.0f;
    minx[2] = -1.0f; maxx[2] = 1.0f; miny[2] = -1.0f; maxy[2] = 1.0f; minz[2] = -2500.0f; maxz[2] = -2100.0f;
    minx[3] = 500.0f; maxx[3] = 600.0f; miny[3] = -1.0f; maxy[3] = 1.0f; minz[3] = -20.0f; maxz[3] = -10.0f;

    uint32_t m_ref = kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
    uint32_t m_got = kn_frustum_cull_aabb4(planes, minx, miny, minz, maxx, maxy, maxz);
    if (m_ref != 0x1u || m_got != m_ref) {
        fprintf(stderr, "FAIL deterministic frustum mask: expected 0x1 scalar=0x%x got=0x%x\n", m_ref, m_got);
        errors++;
    }

    for (int i = 0; i < batches; i++) {
        if ((i % 3) == 0) {
            memcpy(planes, persp, sizeof(persp));
            fill_box_batch(minx, miny, minz, maxx, maxy, maxz, 0);
        } else if ((i % 3) == 1) {
            make_random_planes(planes);
            fill_box_batch(minx, miny, minz, maxx, maxy, maxz, 1);
        } else {
            memcpy(planes, persp, sizeof(persp));
            fill_box_batch(minx, miny, minz, maxx, maxy, maxz, 2);
        }

        uint32_t r = kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
        uint32_t g = kn_frustum_cull_aabb4(planes, minx, miny, minz, maxx, maxy, maxz);
        visible_hist[r & 0x0fu]++;
        if (g != r) {
            /* Ignore rare exact 1-ULP boundary tie between FMA and non-FMA rounding. */
            int real_mismatch = 0;
            for (int k = 0; k < 4; k++) {
                uint32_t bit = 1u << (unsigned)k;
                if ((g & bit) != (r & bit)) {
                    float min_dist = 1e30f;
                    for (int p = 0; p < 6; p++) {
                        float a = planes[p * 4 + 0], b = planes[p * 4 + 1];
                        float c = planes[p * 4 + 2], d = planes[p * 4 + 3];
                        float px = (a >= 0.0f) ? maxx[k] : minx[k];
                        float py = (b >= 0.0f) ? maxy[k] : miny[k];
                        float pz = (c >= 0.0f) ? maxz[k] : minz[k];
                        float dist = a * px + b * py + c * pz + d;
                        if (fabsf(dist) < min_dist) min_dist = fabsf(dist);
                    }
                    if (min_dist > 1e-4f) real_mismatch = 1;
                }
            }
            if (real_mismatch) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL frustum batch %d: scalar=0x%x got=0x%x\n", i, r, g);
                }
                errors++;
            }
        }
    }

    int nonzero_buckets = 0;
    for (int m = 0; m < 16; m++) {
        if (visible_hist[m] > 0) nonzero_buckets++;
    }
    printf("frustum_cull_aabb4: backend=%s batches=%d mask_buckets=%d/16 parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, nonzero_buckets, errors);
    *out_errors += errors;
    return errors == 0 ? 0 : 1;
}

static int test_xform_vec4(int *out_errors, float *out_max_err) {
    static const size_t counts[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 1024, 1025, 4096};
    const size_t max_count = 4096;
    float *in_buf = (float *)malloc((max_count * 4 + 4) * sizeof(float));
    float *ref_buf = (float *)malloc((max_count * 4 + 4) * sizeof(float));
    float *got_buf = (float *)malloc((max_count * 4 + 4) * sizeof(float));
    float *aliased_buf = (float *)malloc((max_count * 4 + 4) * sizeof(float));
    if (!in_buf || !ref_buf || !got_buf || !aliased_buf) {
        fprintf(stderr, "FAIL OOM in test_xform_vec4\n");
        free(in_buf); free(ref_buf); free(got_buf); free(aliased_buf);
        *out_errors += 1;
        return 1;
    }

    /* +1 float offset tests unaligned loads/stores. */
    float *in_p = in_buf + 1;
    float *ref_p = ref_buf + 1;
    float *got_p = got_buf + 1;
    float *ali_p = aliased_buf + 1;

    float mat[16];
    for (int i = 0; i < 16; i++) mat[i] = rng_f32(-4.0f, 4.0f);
    for (size_t i = 0; i < max_count * 4; i++) in_p[i] = rng_f32(-100.0f, 100.0f);

    int errors = 0;
    float max_abs_err = 0.0f;
    float max_rel_err = 0.0f;

    for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {
        size_t n = counts[c];
        memset(ref_p, 0xaa, (n * 4 + 1) * sizeof(float));
        memset(got_p, 0xbb, (n * 4 + 1) * sizeof(float));
        memcpy(ali_p, in_p, n * 4 * sizeof(float));

        kn_xform_vec4_batch_scalar(ref_p, mat, in_p, n);
        kn_xform_vec4_batch(got_p, mat, in_p, n);
        kn_xform_vec4_batch(ali_p, mat, ali_p, n);

        /* Sentinel check to ensure no past-the-end writes. */
        float sent_ref = ref_p[n * 4];
        float sent_got = got_p[n * 4];
        if (memcmp(&sent_ref, "\xaa\xaa\xaa\xaa", 4) != 0 ||
            memcmp(&sent_got, "\xbb\xbb\xbb\xbb", 4) != 0) {
            fprintf(stderr, "FAIL sentinel overwrite for count=%zu\n", n);
            errors++;
        }

        for (size_t i = 0; i < n * 4; i++) {
            const size_t v = i >> 2;
            const size_t row = i & 3u;
            const float x = in_p[v * 4 + 0];
            const float y = in_p[v * 4 + 1];
            const float z = in_p[v * 4 + 2];
            const float w = in_p[v * 4 + 3];
            const float term_sum = fabsf(mat[row + 0] * x) + fabsf(mat[row + 4] * y) +
                                   fabsf(mat[row + 8] * z) + fabsf(mat[row + 12] * w);
            float err = fabsf(got_p[i] - ref_p[i]);
            float denom = fmaxf(1.0f, term_sum);
            float rel = err / denom;
            if (err > max_abs_err) max_abs_err = err;
            if (rel > max_rel_err) max_rel_err = rel;
            if (rel > 1e-5f) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL xform count=%zu idx=%zu ref=%g got=%g term_sum=%g rel=%g\n",
                            n, i, ref_p[i], got_p[i], term_sum, rel);
                }
                errors++;
            }
            if (got_p[i] != ali_p[i]) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL xform aliasing count=%zu idx=%zu out=%g ali=%g\n",
                            n, i, got_p[i], ali_p[i]);
                }
                errors++;
            }
        }
    }

    printf("xform_vec4_batch: backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs_err, max_rel_err, errors);
    *out_errors += errors;
    *out_max_err = max_abs_err;

    free(in_buf);
    free(ref_buf);
    free(got_buf);
    free(aliased_buf);
    return errors == 0 ? 0 : 1;
}

static void bench_kernels(void) {
    /* Frustum culling benchmark: 200,000 calls * 4 boxes = 800,000 boxes. */
    float planes[24];
    make_perspective_frustum(planes);
    float minx[4], miny[4], minz[4], maxx[4], maxy[4], maxz[4];
    fill_box_batch(minx, miny, minz, maxx, maxy, maxz, 0);

    const int cull_iters = 500000;
    volatile uint32_t sink = 0;

    for (int i = 0; i < 10000; i++) {
        sink ^= kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
        sink ^= kn_frustum_cull_aabb4(planes, minx, miny, minz, maxx, maxy, maxz);
    }

    double t0 = now_ns();
    for (int i = 0; i < cull_iters; i++) {
        sink ^= kn_frustum_cull_aabb4_scalar(planes, minx, miny, minz, maxx, maxy, maxz);
    }
    double t1 = now_ns();
    for (int i = 0; i < cull_iters; i++) {
        sink ^= kn_frustum_cull_aabb4(planes, minx, miny, minz, maxx, maxy, maxz);
    }
    double t2 = now_ns();

    double cull_scalar_ns = (t1 - t0) / (double)cull_iters;
    double cull_simd_ns = (t2 - t1) / (double)cull_iters;
    printf("bench frustum_cull_aabb4: scalar=%.2f ns/call (%.2f ns/box) simd=%.2f ns/call (%.2f ns/box) speedup=%.2fx sink=%u\n",
           cull_scalar_ns, cull_scalar_ns * 0.25,
           cull_simd_ns, cull_simd_ns * 0.25,
           cull_scalar_ns / cull_simd_ns, (unsigned)sink);

    /* Batch vec4 transform benchmark: 4096 vertices * 5000 iterations. */
    const size_t nverts = 4096;
    const int xform_iters = 5000;
    float *in_v = (float *)malloc(nverts * 4 * sizeof(float));
    float *out_v = (float *)malloc(nverts * 4 * sizeof(float));
    float mat[16];
    for (int i = 0; i < 16; i++) mat[i] = rng_f32(-2.0f, 2.0f);
    for (size_t i = 0; i < nverts * 4; i++) in_v[i] = rng_f32(-10.0f, 10.0f);

    volatile float fsink = 0.0f;
    for (int i = 0; i < 200; i++) {
        kn_xform_vec4_batch_scalar(out_v, mat, in_v, nverts);
        kn_xform_vec4_batch(out_v, mat, in_v, nverts);
    }

    double x0 = now_ns();
    for (int i = 0; i < xform_iters; i++) {
        kn_xform_vec4_batch_scalar(out_v, mat, in_v, nverts);
        fsink += out_v[i & 15];
    }
    double x1 = now_ns();
    for (int i = 0; i < xform_iters; i++) {
        kn_xform_vec4_batch(out_v, mat, in_v, nverts);
        fsink += out_v[i & 15];
    }
    double x2 = now_ns();

    double xform_scalar_ns = (x1 - x0) / ((double)xform_iters * (double)nverts);
    double xform_simd_ns = (x2 - x1) / ((double)xform_iters * (double)nverts);
    printf("bench xform_vec4_batch:   scalar=%.3f ns/vec4 simd=%.3f ns/vec4 speedup=%.2fx sink=%g\n",
           xform_scalar_ns, xform_simd_ns, xform_scalar_ns / xform_simd_ns, (double)fsink);

    free(in_v);
    free(out_v);
}

int main(void) {
    printf("kn_client_asm_test: backend=%s avx2_fma=%d\n",
           kn_client_asm_backend_name(), kn_client_asm_has_avx2_fma());

    int errors = 0;
    float max_err = 0.0f;
    test_frustum_cull(&errors);
    test_xform_vec4(&errors, &max_err);
    bench_kernels();

    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test PASSED (parity_errors=0 max_abs_err=%g)\n", max_err);
    return 0;
}

#else
typedef int kn_client_asm_test_unused_tu_t;
#endif
