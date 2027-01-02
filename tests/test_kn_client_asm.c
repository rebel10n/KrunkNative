#ifdef KN_CLIENT_ASM_TEST

#define _POSIX_C_SOURCE 200809L

#include "kn_client_asm.h"

#include <float.h>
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

static int test_frustum_cull_sphere(int *out_errors) {
    float persp[24];
    make_perspective_frustum(persp);

    /* Unaligned backing arrays (+1 float offset) verify vbroadcastf128 safety. */
    float raw_planes[25];
    float raw_cx[5], raw_cy[5], raw_cz[5], raw_r[5];
    float *planes = raw_planes + 1;
    float *cx = raw_cx + 1, *cy = raw_cy + 1, *cz = raw_cz + 1, *r = raw_r + 1;

    int errors = 0;
    const int batches = 100000;
    int visible_hist[16] = {0};

    /* Deterministic cases: 0 inside, 1 behind near, 2 past far, 3 far right. */
    memcpy(planes, persp, sizeof(persp));
    cx[0] = 0.0f;   cy[0] = 0.0f; cz[0] = -15.0f;   r[0] = 1.0f;
    cx[1] = 0.0f;   cy[1] = 0.0f; cz[1] = 8.0f;     r[1] = 2.0f;
    cx[2] = 0.0f;   cy[2] = 0.0f; cz[2] = -2200.0f; r[2] = 5.0f;
    cx[3] = 500.0f; cy[3] = 0.0f; cz[3] = -15.0f;   r[3] = 1.0f;

    uint32_t m_ref = kn_frustum_cull_sphere4_scalar(planes, cx, cy, cz, r);
    uint32_t m_got = kn_frustum_cull_sphere4(planes, cx, cy, cz, r);
    if (m_ref != 0x1u || m_got != m_ref) {
        fprintf(stderr, "FAIL deterministic sphere frustum mask: expected 0x1 scalar=0x%x got=0x%x\n", m_ref, m_got);
        errors++;
    }

    for (int i = 0; i < batches; i++) {
        if ((i % 2) == 0) {
            memcpy(planes, persp, sizeof(persp));
            for (int k = 0; k < 4; k++) {
                cx[k] = rng_f32(-120.0f, 120.0f);
                cy[k] = rng_f32(-80.0f, 80.0f);
                cz[k] = rng_f32(-2200.0f, 100.0f);
                r[k] = rng_f32(0.0f, 30.0f);
            }
        } else {
            make_random_planes(planes);
            for (int k = 0; k < 4; k++) {
                cx[k] = rng_f32(-80.0f, 80.0f);
                cy[k] = rng_f32(-80.0f, 80.0f);
                cz[k] = rng_f32(-80.0f, 80.0f);
                r[k] = rng_f32(0.0f, 40.0f);
            }
        }

        uint32_t ref = kn_frustum_cull_sphere4_scalar(planes, cx, cy, cz, r);
        uint32_t got = kn_frustum_cull_sphere4(planes, cx, cy, cz, r);
        visible_hist[ref & 0x0fu]++;
        if (got != ref) {
            int real_mismatch = 0;
            for (int k = 0; k < 4; k++) {
                uint32_t bit = 1u << (unsigned)k;
                if ((got & bit) != (ref & bit)) {
                    float min_margin = 1e30f;
                    for (int p = 0; p < 6; p++) {
                        float d = planes[p * 4 + 0] * cx[k] + planes[p * 4 + 1] * cy[k] +
                                  planes[p * 4 + 2] * cz[k] + planes[p * 4 + 3] + r[k];
                        if (fabsf(d) < min_margin) min_margin = fabsf(d);
                    }
                    if (min_margin > 1e-4f) real_mismatch = 1;
                }
            }
            if (real_mismatch) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL sphere frustum batch %d: scalar=0x%x got=0x%x\n", i, ref, got);
                }
                errors++;
            }
        }
    }

    int nonzero_buckets = 0;
    for (int m = 0; m < 16; m++) {
        if (visible_hist[m] > 0) nonzero_buckets++;
    }
    printf("frustum_cull_sphere4: backend=%s batches=%d mask_buckets=%d/16 parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, nonzero_buckets, errors);
    *out_errors += errors;
    return errors == 0 ? 0 : 1;
}

static void reference_aabb_8corner(const float m[16], const float lmin[3], const float lmax[3],
                                   float wmin[3], float wmax[3]) {
    for (int k = 0; k < 3; k++) { wmin[k] = 1e30f; wmax[k] = -1e30f; }
    for (int c = 0; c < 8; c++) {
        const float px = (c & 1) ? lmax[0] : lmin[0];
        const float py = (c & 2) ? lmax[1] : lmin[1];
        const float pz = (c & 4) ? lmax[2] : lmin[2];
        for (int row = 0; row < 3; row++) {
            const float w = m[row * 4 + 0] * px + m[row * 4 + 1] * py + m[row * 4 + 2] * pz + m[row * 4 + 3];
            if (w < wmin[row]) wmin[row] = w;
            if (w > wmax[row]) wmax[row] = w;
        }
    }
}

static int test_aabb_transform(int *out_errors, float *out_max_err) {
    static const size_t counts[] = {0, 1, 2, 3, 4, 5, 7, 16, 17, 255, 1024};
    const size_t max_count = 1024;
    float *mats_buf = (float *)malloc((max_count * 16 + 4) * sizeof(float));
    float *lmin_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *lmax_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *ref_min_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *ref_max_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *got_min_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *got_max_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *ali_min_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    float *ali_max_buf = (float *)malloc((max_count * 3 + 4) * sizeof(float));
    if (!mats_buf || !lmin_buf || !lmax_buf || !ref_min_buf || !ref_max_buf ||
        !got_min_buf || !got_max_buf || !ali_min_buf || !ali_max_buf) {
        fprintf(stderr, "FAIL OOM in test_aabb_transform\n");
        free(mats_buf); free(lmin_buf); free(lmax_buf);
        free(ref_min_buf); free(ref_max_buf);
        free(got_min_buf); free(got_max_buf);
        free(ali_min_buf); free(ali_max_buf);
        *out_errors += 1;
        return 1;
    }

    float *mats = mats_buf + 1;
    float *lmin = lmin_buf + 1;
    float *lmax = lmax_buf + 1;
    float *ref_min = ref_min_buf + 1;
    float *ref_max = ref_max_buf + 1;
    float *got_min = got_min_buf + 1;
    float *got_max = got_max_buf + 1;
    float *ali_min = ali_min_buf + 1;
    float *ali_max = ali_max_buf + 1;

    for (size_t i = 0; i < max_count; i++) {
        float *m = mats + i * 16;
        for (int j = 0; j < 12; j++) m[j] = rng_f32(-5.0f, 5.0f);
        m[3] = rng_f32(-200.0f, 200.0f);
        m[7] = rng_f32(-200.0f, 200.0f);
        m[11] = rng_f32(-200.0f, 200.0f);
        m[12] = 0.0f; m[13] = 0.0f; m[14] = 0.0f; m[15] = 1.0f;
        for (int k = 0; k < 3; k++) {
            float a = rng_f32(-10.0f, 10.0f);
            float b = rng_f32(-10.0f, 10.0f);
            lmin[i * 3 + k] = fminf(a, b);
            lmax[i * 3 + k] = fmaxf(a, b);
        }
    }

    int errors = 0;
    float max_abs_err = 0.0f;
    float max_corner_err = 0.0f;
    for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
        const size_t n = counts[ci];
        memset(ref_min, 0xaa, (n * 3 + 1) * sizeof(float));
        memset(ref_max, 0xaa, (n * 3 + 1) * sizeof(float));
        memset(got_min, 0xbb, (n * 3 + 1) * sizeof(float));
        memset(got_max, 0xbb, (n * 3 + 1) * sizeof(float));
        memcpy(ali_min, lmin, n * 3 * sizeof(float));
        memcpy(ali_max, lmax, n * 3 * sizeof(float));

        kn_aabb_transform_batch_scalar(ref_min, ref_max, mats, lmin, lmax, n);
        kn_aabb_transform_batch(got_min, got_max, mats, lmin, lmax, n);
        kn_aabb_transform_batch(ali_min, ali_max, mats, ali_min, ali_max, n);

        if (memcmp(&ref_min[n * 3], "\xaa\xaa\xaa\xaa", 4) != 0 ||
            memcmp(&ref_max[n * 3], "\xaa\xaa\xaa\xaa", 4) != 0 ||
            memcmp(&got_min[n * 3], "\xbb\xbb\xbb\xbb", 4) != 0 ||
            memcmp(&got_max[n * 3], "\xbb\xbb\xbb\xbb", 4) != 0) {
            fprintf(stderr, "FAIL aabb_transform sentinel overwrite for count=%zu\n", n);
            errors++;
        }

        for (size_t i = 0; i < n; i++) {
            float cmin[3], cmax[3];
            reference_aabb_8corner(mats + i * 16, lmin + i * 3, lmax + i * 3, cmin, cmax);
            for (int k = 0; k < 3; k++) {
                const size_t idx = i * 3 + (size_t)k;
                float e_min = fabsf(got_min[idx] - ref_min[idx]);
                float e_max = fabsf(got_max[idx] - ref_max[idx]);
                float ec_min = fabsf(got_min[idx] - cmin[k]);
                float ec_max = fabsf(got_max[idx] - cmax[k]);
                float denom = fmaxf(1.0f, fmaxf(fabsf(ref_min[idx]), fabsf(ref_max[idx])));
                if (e_min > max_abs_err) max_abs_err = e_min;
                if (e_max > max_abs_err) max_abs_err = e_max;
                if (ec_min > max_corner_err) max_corner_err = ec_min;
                if (ec_max > max_corner_err) max_corner_err = ec_max;
                if (e_min / denom > 1e-5f || e_max / denom > 1e-5f ||
                    ec_min / denom > 1e-4f || ec_max / denom > 1e-4f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL aabb_transform n=%zu i=%zu k=%d ref=[%g,%g] got=[%g,%g] 8c=[%g,%g]\n",
                                n, i, k, ref_min[idx], ref_max[idx], got_min[idx], got_max[idx], cmin[k], cmax[k]);
                    }
                    errors++;
                }
                if (got_min[idx] != ali_min[idx] || got_max[idx] != ali_max[idx]) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL aabb_transform aliasing n=%zu i=%zu k=%d\n", n, i, k);
                    }
                    errors++;
                }
            }
        }
    }

    printf("aabb_transform_batch: backend=%s max_abs_err=%g max_8corner_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs_err, max_corner_err, errors);
    *out_errors += errors;
    *out_max_err = max_abs_err;

    free(mats_buf); free(lmin_buf); free(lmax_buf);
    free(ref_min_buf); free(ref_max_buf);
    free(got_min_buf); free(got_max_buf);
    free(ali_min_buf); free(ali_max_buf);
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

    /* Sphere frustum culling benchmark: 500,000 calls * 4 spheres = 2,000,000 spheres. */
    float scx[4], scy[4], scz[4], sr[4];
    for (int k = 0; k < 4; k++) {
        scx[k] = rng_f32(-120.0f, 120.0f);
        scy[k] = rng_f32(-80.0f, 80.0f);
        scz[k] = rng_f32(-2200.0f, 100.0f);
        sr[k] = rng_f32(1.0f, 20.0f);
    }
    volatile uint32_t ssink = 0;
    for (int i = 0; i < 10000; i++) {
        ssink ^= kn_frustum_cull_sphere4_scalar(planes, scx, scy, scz, sr);
        ssink ^= kn_frustum_cull_sphere4(planes, scx, scy, scz, sr);
    }
    double s0 = now_ns();
    for (int i = 0; i < cull_iters; i++) {
        ssink ^= kn_frustum_cull_sphere4_scalar(planes, scx, scy, scz, sr);
    }
    double s1 = now_ns();
    for (int i = 0; i < cull_iters; i++) {
        ssink ^= kn_frustum_cull_sphere4(planes, scx, scy, scz, sr);
    }
    double s2 = now_ns();
    double sph_scalar_ns = (s1 - s0) / (double)cull_iters;
    double sph_simd_ns = (s2 - s1) / (double)cull_iters;
    printf("bench frustum_cull_sph4:  scalar=%.2f ns/call (%.2f ns/sph) simd=%.2f ns/call (%.2f ns/sph) speedup=%.2fx sink=%u\n",
           sph_scalar_ns, sph_scalar_ns * 0.25,
           sph_simd_ns, sph_simd_ns * 0.25,
           sph_scalar_ns / sph_simd_ns, (unsigned)ssink);

    /* AABB transform batch benchmark: 1536 boxes * 5000 iterations. */
    const size_t nboxes = 1536;
    const int aabb_iters = 5000;
    float *bmats = (float *)malloc(nboxes * 16 * sizeof(float));
    float *blmin = (float *)malloc(nboxes * 3 * sizeof(float));
    float *blmax = (float *)malloc(nboxes * 3 * sizeof(float));
    float *bwmin = (float *)malloc(nboxes * 3 * sizeof(float));
    float *bwmax = (float *)malloc(nboxes * 3 * sizeof(float));
    for (size_t i = 0; i < nboxes; i++) {
        for (int j = 0; j < 12; j++) bmats[i * 16 + j] = rng_f32(-4.0f, 4.0f);
        bmats[i * 16 + 12] = 0.0f; bmats[i * 16 + 13] = 0.0f;
        bmats[i * 16 + 14] = 0.0f; bmats[i * 16 + 15] = 1.0f;
        for (int k = 0; k < 3; k++) {
            blmin[i * 3 + k] = -0.5f;
            blmax[i * 3 + k] = 0.5f;
        }
    }
    volatile float asink = 0.0f;
    for (int i = 0; i < 200; i++) {
        kn_aabb_transform_batch_scalar(bwmin, bwmax, bmats, blmin, blmax, nboxes);
        kn_aabb_transform_batch(bwmin, bwmax, bmats, blmin, blmax, nboxes);
    }
    double a0 = now_ns();
    for (int i = 0; i < aabb_iters; i++) {
        kn_aabb_transform_batch_scalar(bwmin, bwmax, bmats, blmin, blmax, nboxes);
        asink += bwmin[i & 7];
    }
    double a1 = now_ns();
    for (int i = 0; i < aabb_iters; i++) {
        kn_aabb_transform_batch(bwmin, bwmax, bmats, blmin, blmax, nboxes);
        asink += bwmin[i & 7];
    }
    double a2 = now_ns();
    double aabb_scalar_ns = (a1 - a0) / ((double)aabb_iters * (double)nboxes);
    double aabb_simd_ns = (a2 - a1) / ((double)aabb_iters * (double)nboxes);
    printf("bench aabb_xform_batch:   scalar=%.3f ns/box simd=%.3f ns/box speedup=%.2fx sink=%g\n",
           aabb_scalar_ns, aabb_simd_ns, aabb_scalar_ns / aabb_simd_ns, (double)asink);

    free(bmats); free(blmin); free(blmax); free(bwmin); free(bwmax);
}

static int test_bvh_ray_slab4(int *out_errors, float *out_max_err) {
    /* Unaligned backing buffers (+1 float offset) verify unaligned load/store safety. */
    float raw_orig[4], raw_inv[4];
    float raw_minx[5], raw_miny[5], raw_minz[5];
    float raw_maxx[5], raw_maxy[5], raw_maxz[5];
    float raw_tref[5], raw_tgot[5];
    float *orig = raw_orig + 1;
    float *inv = raw_inv + 1;
    float *minx = raw_minx + 1, *miny = raw_miny + 1, *minz = raw_minz + 1;
    float *maxx = raw_maxx + 1, *maxy = raw_maxy + 1, *maxz = raw_maxz + 1;
    float *tref = raw_tref + 1, *tgot = raw_tgot + 1;

    int errors = 0;
    float max_err = 0.0f;
    const int batches = 100000;
    int hit_hist[16] = {0};

    /* Deterministic cases:
     *   box 0: origin inside -> hit, tmin < 0
     *   box 1: directly ahead within t_max -> hit, tmin > 0
     *   box 2: directly ahead beyond t_max -> miss
     *   box 3: behind origin -> miss */
    orig[0] = 0.0f; orig[1] = 0.0f; orig[2] = 0.0f;
    inv[0] = 1e30f; inv[1] = 1e30f; inv[2] = -1.0f;
    minx[0] = -1.0f; maxx[0] = 1.0f; miny[0] = -1.0f; maxy[0] = 1.0f; minz[0] = -2.0f;  maxz[0] = 2.0f;
    minx[1] = -1.0f; maxx[1] = 1.0f; miny[1] = -1.0f; maxy[1] = 1.0f; minz[1] = -10.0f; maxz[1] = -5.0f;
    minx[2] = -1.0f; maxx[2] = 1.0f; miny[2] = -1.0f; maxy[2] = 1.0f; minz[2] = -50.0f; maxz[2] = -40.0f;
    minx[3] = -1.0f; maxx[3] = 1.0f; miny[3] = -1.0f; maxy[3] = 1.0f; minz[3] = 5.0f;   maxz[3] = 10.0f;

    uint32_t m_ref = kn_bvh_ray_slab4_scalar(orig, inv, 25.0f, minx, miny, minz, maxx, maxy, maxz, tref);
    uint32_t m_got = kn_bvh_ray_slab4(orig, inv, 25.0f, minx, miny, minz, maxx, maxy, maxz, tgot);
    if (m_ref != 0x3u || m_got != m_ref || !(tgot[0] < 0.0f) || fabsf(tgot[1] - 5.0f) > 1e-5f) {
        fprintf(stderr, "FAIL deterministic bvh_ray_slab4: expected 0x3 scalar=0x%x got=0x%x t=[%g,%g,%g,%g]\n",
                m_ref, m_got, tgot[0], tgot[1], tgot[2], tgot[3]);
        errors++;
    }
    /* Verify NULL out_tmin path matches. */
    if (kn_bvh_ray_slab4(orig, inv, 25.0f, minx, miny, minz, maxx, maxy, maxz, NULL) != m_ref) {
        fprintf(stderr, "FAIL deterministic bvh_ray_slab4 NULL out_tmin\n");
        errors++;
    }

    for (int i = 0; i < batches; i++) {
        orig[0] = rng_f32(-50.0f, 50.0f);
        orig[1] = rng_f32(-50.0f, 50.0f);
        orig[2] = rng_f32(-50.0f, 50.0f);
        float dx = rng_f32(-1.0f, 1.0f);
        float dy = rng_f32(-1.0f, 1.0f);
        float dz = rng_f32(-1.0f, 1.0f);
        /* Periodically test axis-aligned rays using rt_scene.c's 1e30f clamp convention. */
        if ((i & 31) == 0) dx = 0.0f;
        if ((i & 63) == 0) dy = 0.0f;
        if (dx == 0.0f && dy == 0.0f && dz == 0.0f) dz = 1.0f;
        float d[3] = {dx, dy, dz};
        for (int a = 0; a < 3; a++) {
            inv[a] = fabsf(d[a]) > 1e-20f ? 1.0f / d[a] : (d[a] < 0.0f ? -1e30f : 1e30f);
        }
        float t_max = rng_f32(10.0f, 120.0f);
        for (int k = 0; k < 4; k++) {
            float cx = rng_f32(-80.0f, 80.0f);
            float cy = rng_f32(-80.0f, 80.0f);
            float cz = rng_f32(-80.0f, 80.0f);
            float ex = rng_f32(0.1f, 25.0f);
            float ey = rng_f32(0.1f, 25.0f);
            float ez = rng_f32(0.1f, 25.0f);
            minx[k] = cx - ex; maxx[k] = cx + ex;
            miny[k] = cy - ey; maxy[k] = cy + ey;
            minz[k] = cz - ez; maxz[k] = cz + ez;
        }
        memset(tref, 0xaa, 4 * sizeof(float));
        memset(tgot, 0xbb, 4 * sizeof(float));
        uint32_t r = kn_bvh_ray_slab4_scalar(orig, inv, t_max, minx, miny, minz, maxx, maxy, maxz, tref);
        uint32_t g = kn_bvh_ray_slab4(orig, inv, t_max, minx, miny, minz, maxx, maxy, maxz, tgot);
        hit_hist[r & 0x0fu]++;
        if (g != r) {
            if (errors < 8) {
                fprintf(stderr, "FAIL bvh_ray_slab4 batch %d: scalar=0x%x got=0x%x\n", i, r, g);
            }
            errors++;
        }
        for (int k = 0; k < 4; k++) {
            float e = fabsf(tgot[k] - tref[k]);
            if (e > max_err) max_err = e;
            if (e > 0.0f) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL bvh_ray_slab4 tmin batch %d k=%d ref=%g got=%g\n", i, k, tref[k], tgot[k]);
                }
                errors++;
            }
        }
    }

    int nonzero_buckets = 0;
    for (int m = 0; m < 16; m++) {
        if (hit_hist[m] > 0) nonzero_buckets++;
    }
    printf("bvh_ray_slab4: backend=%s batches=%d mask_buckets=%d/16 max_abs_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, nonzero_buckets, max_err, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_bvh_ray_slab4(void) {
    float orig[3] = {1.0f, 2.0f, 3.0f};
    float d[3] = {0.5f, -0.25f, -0.8f};
    float inv[3] = {1.0f / d[0], 1.0f / d[1], 1.0f / d[2]};
    float minx[4] = {-5.0f, 2.0f, 10.0f, -20.0f};
    float maxx[4] = {5.0f, 6.0f, 15.0f, -15.0f};
    float miny[4] = {-5.0f, 0.0f, -2.0f, 0.0f};
    float maxy[4] = {5.0f, 4.0f, 3.0f, 4.0f};
    float minz[4] = {-10.0f, -20.0f, -15.0f, -30.0f};
    float maxz[4] = {10.0f, -8.0f, -5.0f, -25.0f};
    float tmin[4];
    const int iters = 500000;
    volatile uint32_t sink = 0;
    volatile float tsink = 0.0f;

    for (int i = 0; i < 10000; i++) {
        sink ^= kn_bvh_ray_slab4_scalar(orig, inv, 100.0f, minx, miny, minz, maxx, maxy, maxz, tmin);
        sink ^= kn_bvh_ray_slab4(orig, inv, 100.0f, minx, miny, minz, maxx, maxy, maxz, tmin);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        sink ^= kn_bvh_ray_slab4_scalar(orig, inv, 100.0f, minx, miny, minz, maxx, maxy, maxz, tmin);
        tsink += tmin[i & 3];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        sink ^= kn_bvh_ray_slab4(orig, inv, 100.0f, minx, miny, minz, maxx, maxy, maxz, tmin);
        tsink += tmin[i & 3];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)iters;
    double simd_ns = (t2 - t1) / (double)iters;
    printf("bench bvh_ray_slab4:      scalar=%.2f ns/call (%.2f ns/box) simd=%.2f ns/call (%.2f ns/box) speedup=%.2fx sink=%u/%g\n",
           scalar_ns, scalar_ns * 0.25,
           simd_ns, simd_ns * 0.25,
           scalar_ns / simd_ns, (unsigned)sink, (double)tsink);
}

static int test_skin_mat4_blend4(int *out_errors, float *out_max_err) {
    /* +1 float offset verifies unaligned loads/stores on every buffer. */
    float raw_m0[18], raw_m1[18], raw_m2[18], raw_m3[18];
    float raw_w[6], raw_ref[18], raw_got[18], raw_ali[18];
    float *m0 = raw_m0 + 1, *m1 = raw_m1 + 1, *m2 = raw_m2 + 1, *m3 = raw_m3 + 1;
    float *w = raw_w + 1, *ref = raw_ref + 1, *got = raw_got + 1, *ali = raw_ali + 1;

    int errors = 0;
    float max_err = 0.0f;
    float max_rel = 0.0f;
    const int batches = 100000;

    /* Deterministic blend check. */
    for (int i = 0; i < 16; i++) {
        m0[i] = (float)(i + 1);
        m1[i] = (float)(i + 17);
        m2[i] = (float)(-(i + 1));
        m3[i] = (float)(2 * i);
    }
    w[0] = 0.5f; w[1] = 0.25f; w[2] = 0.125f; w[3] = 0.125f;
    kn_skin_mat4_blend4_scalar(ref, m0, m1, m2, m3, w);
    kn_skin_mat4_blend4(got, m0, m1, m2, m3, w);
    for (int i = 0; i < 16; i++) {
        if (fabsf(got[i] - ref[i]) > 1e-6f) {
            fprintf(stderr, "FAIL deterministic skin_mat4_blend4 i=%d ref=%g got=%g\n", i, ref[i], got[i]);
            errors++;
        }
    }

    /* Aliasing checks: out == m0/m1/m2/m3 and out overlapping weights. */
    for (int target = 0; target < 4; target++) {
        float *srcs[4] = {m0, m1, m2, m3};
        memcpy(ali, srcs[target], 16 * sizeof(float));
        const float *a0 = (target == 0) ? ali : m0;
        const float *a1 = (target == 1) ? ali : m1;
        const float *a2 = (target == 2) ? ali : m2;
        const float *a3 = (target == 3) ? ali : m3;
        kn_skin_mat4_blend4(ali, a0, a1, a2, a3, w);
        for (int i = 0; i < 16; i++) {
            if (fabsf(ali[i] - ref[i]) > 1e-6f) {
                fprintf(stderr, "FAIL alias target=%d skin_mat4_blend4 i=%d ref=%g got=%g\n", target, i, ref[i], ali[i]);
                errors++;
            }
        }
    }
    memcpy(ali, w, 4 * sizeof(float));
    kn_skin_mat4_blend4(ali, m0, m1, m2, m3, ali);
    for (int i = 0; i < 16; i++) {
        if (fabsf(ali[i] - ref[i]) > 1e-6f) {
            fprintf(stderr, "FAIL alias weights skin_mat4_blend4 i=%d ref=%g got=%g\n", i, ref[i], ali[i]);
            errors++;
        }
    }

    for (int b = 0; b < batches; b++) {
        for (int i = 0; i < 16; i++) {
            m0[i] = rng_f32(-50.0f, 50.0f);
            m1[i] = rng_f32(-50.0f, 50.0f);
            m2[i] = rng_f32(-50.0f, 50.0f);
            m3[i] = rng_f32(-50.0f, 50.0f);
        }
        if ((b & 15) == 0) {
            w[0] = 0.0f; w[1] = 1.0f; w[2] = 0.0f; w[3] = 0.0f;
        } else if ((b & 15) == 1) {
            w[0] = rng_f32(-2.0f, 2.0f);
            w[1] = rng_f32(-2.0f, 2.0f);
            w[2] = rng_f32(-2.0f, 2.0f);
            w[3] = rng_f32(-2.0f, 2.0f);
        } else {
            float a = rng_f32(0.0f, 1.0f), c = rng_f32(0.0f, 1.0f);
            float d = rng_f32(0.0f, 1.0f), e = rng_f32(0.0f, 1.0f);
            float inv = 1.0f / fmaxf(1e-6f, a + c + d + e);
            w[0] = a * inv; w[1] = c * inv; w[2] = d * inv; w[3] = e * inv;
        }
        memset(ref, 0xaa, 16 * sizeof(float));
        memset(got, 0xbb, 16 * sizeof(float));
        raw_ref[0] = 1234.5f;
        raw_ref[17] = 1234.5f;
        raw_got[0] = 1234.5f;
        raw_got[17] = 1234.5f;
        kn_skin_mat4_blend4_scalar(ref, m0, m1, m2, m3, w);
        kn_skin_mat4_blend4(got, m0, m1, m2, m3, w);
        if (raw_ref[0] != 1234.5f || raw_ref[17] != 1234.5f ||
            raw_got[0] != 1234.5f || raw_got[17] != 1234.5f) {
            if (errors < 8) {
                fprintf(stderr, "FAIL sentinel overwrite in skin_mat4_blend4 batch %d\n", b);
            }
            errors++;
        }
        for (int i = 0; i < 16; i++) {
            float term_sum = fabsf(w[0] * m0[i]) + fabsf(w[1] * m1[i]) +
                             fabsf(w[2] * m2[i]) + fabsf(w[3] * m3[i]);
            float err = fabsf(got[i] - ref[i]);
            float rel = err / fmaxf(1.0f, term_sum);
            if (err > max_err) max_err = err;
            if (rel > max_rel) max_rel = rel;
            if (rel > 1e-5f) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL skin_mat4_blend4 batch %d i=%d ref=%g got=%g rel=%g\n",
                            b, i, ref[i], got[i], rel);
                }
                errors++;
            }
        }
    }

    printf("skin_mat4_blend4: backend=%s batches=%d max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, max_err, max_rel, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_skin_mat4_blend4(void) {
    float m0[16], m1[16], m2[16], m3[16], out[16];
    float w[4] = {0.4f, 0.3f, 0.2f, 0.1f};
    for (int i = 0; i < 16; i++) {
        m0[i] = rng_f32(-4.0f, 4.0f);
        m1[i] = rng_f32(-4.0f, 4.0f);
        m2[i] = rng_f32(-4.0f, 4.0f);
        m3[i] = rng_f32(-4.0f, 4.0f);
    }
    const int iters = 2000000;
    volatile float sink = 0.0f;
    for (int i = 0; i < 10000; i++) {
        kn_skin_mat4_blend4_scalar(out, m0, m1, m2, m3, w);
        kn_skin_mat4_blend4(out, m0, m1, m2, m3, w);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_skin_mat4_blend4_scalar(out, m0, m1, m2, m3, w);
        sink += out[i & 15];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_skin_mat4_blend4(out, m0, m1, m2, m3, w);
        sink += out[i & 15];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)iters;
    double simd_ns = (t2 - t1) / (double)iters;
    printf("bench skin_mat4_blend4:   scalar=%.2f ns/call simd=%.2f ns/call speedup=%.2fx sink=%g\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (double)sink);
}

static int test_vfx_step_batch(int *out_errors, float *out_max_err) {
    static const size_t counts[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 255, 1024};
    const size_t max_count = 1024;
    const size_t alloc_n = max_count + 2;

    float *px_r = (float *)malloc(alloc_n * sizeof(float));
    float *py_r = (float *)malloc(alloc_n * sizeof(float));
    float *pz_r = (float *)malloc(alloc_n * sizeof(float));
    float *vx_r = (float *)malloc(alloc_n * sizeof(float));
    float *vy_r = (float *)malloc(alloc_n * sizeof(float));
    float *vz_r = (float *)malloc(alloc_n * sizeof(float));
    float *gr_r = (float *)malloc(alloc_n * sizeof(float));
    float *lf_r = (float *)malloc(alloc_n * sizeof(float));

    float *px_g = (float *)malloc(alloc_n * sizeof(float));
    float *py_g = (float *)malloc(alloc_n * sizeof(float));
    float *pz_g = (float *)malloc(alloc_n * sizeof(float));
    float *vy_g = (float *)malloc(alloc_n * sizeof(float));
    float *lf_g = (float *)malloc(alloc_n * sizeof(float));

    float *px_init = (float *)malloc(max_count * sizeof(float));
    float *py_init = (float *)malloc(max_count * sizeof(float));
    float *pz_init = (float *)malloc(max_count * sizeof(float));
    float *vy_init = (float *)malloc(max_count * sizeof(float));
    float *lf_init = (float *)malloc(max_count * sizeof(float));

    if (!px_r || !py_r || !pz_r || !vx_r || !vy_r || !vz_r || !gr_r || !lf_r ||
        !px_g || !py_g || !pz_g || !vy_g || !lf_g ||
        !px_init || !py_init || !pz_init || !vy_init || !lf_init) {
        fprintf(stderr, "FAIL OOM in test_vfx_step_batch\n");
        *out_errors += 1;
        return 1;
    }

    float *vx = vx_r + 1, *vz = vz_r + 1, *gr = gr_r + 1;
    for (size_t i = 0; i < max_count; i++) {
        px_init[i] = rng_f32(-200.0f, 200.0f);
        py_init[i] = rng_f32(-200.0f, 200.0f);
        pz_init[i] = rng_f32(-200.0f, 200.0f);
        vx[i]      = rng_f32(-2.0f, 2.0f);
        vy_init[i] = rng_f32(-2.0f, 2.0f);
        vz[i]      = rng_f32(-2.0f, 2.0f);
        gr[i]      = rng_f32(-0.001f, 0.002f);
        lf_init[i] = rng_f32(10.0f, 5000.0f);
    }

    int errors = 0;
    float max_abs_err = 0.0f;
    float max_rel_err = 0.0f;
    const float dt = 16.666666f;
    const float sent = 7654.25f;

    for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
        const size_t n = counts[ci];
        float *pxr = px_r + 1, *pyr = py_r + 1, *pzr = pz_r + 1, *vyr = vy_r + 1, *lfr = lf_r + 1;
        float *pxg = px_g + 1, *pyg = py_g + 1, *pzg = pz_g + 1, *vyg = vy_g + 1, *lfg = lf_g + 1;

        if (n > 0) {
            memcpy(pxr, px_init, n * sizeof(float));
            memcpy(pyr, py_init, n * sizeof(float));
            memcpy(pzr, pz_init, n * sizeof(float));
            memcpy(vyr, vy_init, n * sizeof(float));
            memcpy(lfr, lf_init, n * sizeof(float));
            memcpy(pxg, px_init, n * sizeof(float));
            memcpy(pyg, py_init, n * sizeof(float));
            memcpy(pzg, pz_init, n * sizeof(float));
            memcpy(vyg, vy_init, n * sizeof(float));
            memcpy(lfg, lf_init, n * sizeof(float));
        }

        px_r[0] = py_r[0] = pz_r[0] = vy_r[0] = lf_r[0] = sent;
        px_g[0] = py_g[0] = pz_g[0] = vy_g[0] = lf_g[0] = sent;
        pxr[n] = pyr[n] = pzr[n] = vyr[n] = lfr[n] = sent;
        pxg[n] = pyg[n] = pzg[n] = vyg[n] = lfg[n] = sent;

        kn_vfx_step_batch_scalar(pxr, pyr, pzr, vx, vyr, vz, gr, lfr, dt, n);
        kn_vfx_step_batch(pxg, pyg, pzg, vx, vyg, vz, gr, lfg, dt, n);

        if (px_r[0] != sent || py_r[0] != sent || pz_r[0] != sent || vy_r[0] != sent || lf_r[0] != sent ||
            px_g[0] != sent || py_g[0] != sent || pz_g[0] != sent || vy_g[0] != sent || lf_g[0] != sent ||
            pxr[n] != sent || pyr[n] != sent || pzr[n] != sent || vyr[n] != sent || lfr[n] != sent ||
            pxg[n] != sent || pyg[n] != sent || pzg[n] != sent || vyg[n] != sent || lfg[n] != sent) {
            if (errors < 8) {
                fprintf(stderr, "FAIL vfx_step_batch sentinel overwrite for count=%zu\n", n);
            }
            errors++;
        }

        for (size_t i = 0; i < n; i++) {
            const float refs[5] = {pxr[i], pyr[i], pzr[i], vyr[i], lfr[i]};
            const float gots[5] = {pxg[i], pyg[i], pzg[i], vyg[i], lfg[i]};
            for (int f = 0; f < 5; f++) {
                float e = fabsf(gots[f] - refs[f]);
                float rel = e / fmaxf(1.0f, fabsf(refs[f]));
                if (e > max_abs_err) max_abs_err = e;
                if (rel > max_rel_err) max_rel_err = rel;
                if (rel > 1e-6f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vfx_step_batch n=%zu i=%zu field=%d ref=%g got=%g rel=%g\n",
                                n, i, f, refs[f], gots[f], rel);
                    }
                    errors++;
                }
            }
        }
    }

    printf("vfx_step_batch: backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs_err, max_rel_err, errors);
    *out_errors += errors;
    *out_max_err = max_abs_err;

    free(px_r); free(py_r); free(pz_r); free(vx_r); free(vy_r); free(vz_r); free(gr_r); free(lf_r);
    free(px_g); free(py_g); free(pz_g); free(vy_g); free(lf_g);
    free(px_init); free(py_init); free(pz_init); free(vy_init); free(lf_init);
    return errors == 0 ? 0 : 1;
}

static void bench_vfx_step_batch(void) {
    const size_t n = 1024;
    const int iters = 20000;
    float *px = (float *)malloc(n * sizeof(float));
    float *py = (float *)malloc(n * sizeof(float));
    float *pz = (float *)malloc(n * sizeof(float));
    float *vx = (float *)malloc(n * sizeof(float));
    float *vy = (float *)malloc(n * sizeof(float));
    float *vz = (float *)malloc(n * sizeof(float));
    float *gr = (float *)malloc(n * sizeof(float));
    float *lf = (float *)malloc(n * sizeof(float));
    for (size_t i = 0; i < n; i++) {
        px[i] = rng_f32(-50.0f, 50.0f);
        py[i] = rng_f32(-50.0f, 50.0f);
        pz[i] = rng_f32(-50.0f, 50.0f);
        vx[i] = rng_f32(-0.5f, 0.5f);
        vy[i] = rng_f32(-0.5f, 0.5f);
        vz[i] = rng_f32(-0.5f, 0.5f);
        gr[i] = 0.0003f;
        lf[i] = 1000.0f;
    }
    const float dt = 16.666666f;
    volatile float sink = 0.0f;

    for (int i = 0; i < 500; i++) {
        kn_vfx_step_batch_scalar(px, py, pz, vx, vy, vz, gr, lf, dt, n);
        kn_vfx_step_batch(px, py, pz, vx, vy, vz, gr, lf, dt, n);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_vfx_step_batch_scalar(px, py, pz, vx, vy, vz, gr, lf, dt, n);
        sink += px[i & 15];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_vfx_step_batch(px, py, pz, vx, vy, vz, gr, lf, dt, n);
        sink += px[i & 15];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / ((double)iters * (double)n);
    double simd_ns = (t2 - t1) / ((double)iters * (double)n);
    printf("bench vfx_step_batch:     scalar=%.3f ns/part simd=%.3f ns/part speedup=%.2fx sink=%g\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (double)sink);

    free(px); free(py); free(pz); free(vx); free(vy); free(vz); free(gr); free(lf);
}

static int test_gltf_skin_verts(int *out_errors, float *out_max_err) {
    static const size_t counts[] = {0, 1, 2, 3, 7, 16, 255, 1024};
    const size_t max_count = 1024;
    const size_t joint_count = 32;
    const size_t stride_floats = 5; /* matches sizeof(vertex) == 20 bytes */
    const size_t stride_bytes = stride_floats * sizeof(float);

    float *jmats = (float *)malloc((joint_count * 16 + 2) * sizeof(float));
    uint16_t *joints = (uint16_t *)malloc((max_count * 4 + 2) * sizeof(uint16_t));
    float *weights = (float *)malloc((max_count * 4 + 2) * sizeof(float));
    float *in_v = (float *)malloc((max_count * stride_floats + 2) * sizeof(float));
    float *ref_v = (float *)malloc((max_count * stride_floats + 2) * sizeof(float));
    float *got_v = (float *)malloc((max_count * stride_floats + 2) * sizeof(float));
    float *ali_v = (float *)malloc((max_count * stride_floats + 2) * sizeof(float));
    float *in_n = (float *)malloc((max_count * 3 + 2) * sizeof(float));
    float *ref_n = (float *)malloc((max_count * 3 + 2) * sizeof(float));
    float *got_n = (float *)malloc((max_count * 3 + 2) * sizeof(float));
    float *ali_n = (float *)malloc((max_count * 3 + 2) * sizeof(float));

    if (!jmats || !joints || !weights || !in_v || !ref_v || !got_v || !ali_v ||
        !in_n || !ref_n || !got_n || !ali_n) {
        fprintf(stderr, "FAIL OOM in test_gltf_skin_verts\n");
        *out_errors += 1;
        return 1;
    }

    float *jm = jmats + 1;
    uint16_t *jptr = joints + 1;
    float *wptr = weights + 1;
    float *iv = in_v + 1, *rv = ref_v + 1, *gv = got_v + 1, *av = ali_v + 1;
    float *in = in_n + 1, *rn = ref_n + 1, *gn = got_n + 1, *an = ali_n + 1;

    /* Build realistic row-major affine joint matrices (rotation/scale + translation). */
    for (size_t j = 0; j < joint_count; j++) {
        float *m = jm + j * 16;
        for (int k = 0; k < 12; k++) m[k] = rng_f32(-2.0f, 2.0f);
        m[3] = rng_f32(-50.0f, 50.0f);
        m[7] = rng_f32(-50.0f, 50.0f);
        m[11] = rng_f32(-50.0f, 50.0f);
        m[12] = 0.0f; m[13] = 0.0f; m[14] = 0.0f; m[15] = 1.0f;
    }
    /* Joint 0 is zero matrix to exercise degenerate normal fallback (0, 1, 0). */
    memset(jm, 0, 16 * sizeof(float));
    jm[15] = 1.0f;

    for (size_t i = 0; i < max_count; i++) {
        iv[i * stride_floats + 0] = rng_f32(-10.0f, 10.0f);
        iv[i * stride_floats + 1] = rng_f32(-10.0f, 10.0f);
        iv[i * stride_floats + 2] = rng_f32(-10.0f, 10.0f);
        iv[i * stride_floats + 3] = rng_f32(0.0f, 1.0f); /* tex_coord.u */
        iv[i * stride_floats + 4] = rng_f32(0.0f, 1.0f); /* tex_coord.v */

        float nx = rng_f32(-1.0f, 1.0f);
        float ny = rng_f32(-1.0f, 1.0f);
        float nz = rng_f32(-1.0f, 1.0f);
        float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nlen < 1e-4f) { nx = 0.0f; ny = 1.0f; nz = 0.0f; nlen = 1.0f; }
        in[i * 3 + 0] = nx / nlen;
        in[i * 3 + 1] = ny / nlen;
        in[i * 3 + 2] = nz / nlen;

        if ((i & 31) == 0) {
            /* Zero total weight case. */
            for (int k = 0; k < 4; k++) { jptr[i * 4 + k] = 1; wptr[i * 4 + k] = 0.0f; }
        } else if ((i & 31) == 1) {
            /* Out-of-bounds joint indices mixed with valid joint. */
            jptr[i * 4 + 0] = (uint16_t)(joint_count + 5); wptr[i * 4 + 0] = 0.5f;
            jptr[i * 4 + 1] = 3;                           wptr[i * 4 + 1] = 0.5f;
            jptr[i * 4 + 2] = 65535;                       wptr[i * 4 + 2] = 0.25f;
            jptr[i * 4 + 3] = 0;                           wptr[i * 4 + 3] = 0.0f;
        } else if ((i & 31) == 2) {
            /* Degenerate zero-length transformed normal -> fallback (0, 1, 0). */
            jptr[i * 4 + 0] = 0; wptr[i * 4 + 0] = 1.0f;
            for (int k = 1; k < 4; k++) { jptr[i * 4 + k] = 0; wptr[i * 4 + k] = 0.0f; }
        } else {
            for (int k = 0; k < 4; k++) {
                jptr[i * 4 + k] = (uint16_t)(1u + (rng_u32() % (uint32_t)(joint_count - 1)));
                wptr[i * 4 + k] = ((rng_u32() & 7u) == 0u) ? 0.0f : rng_f32(0.05f, 1.0f);
            }
        }
    }

    int errors = 0;
    float max_pos_err = 0.0f;
    float max_norm_err = 0.0f;
    const float sent = 4321.5f;

    for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
        const size_t n = counts[ci];
        for (int with_normals = 0; with_normals <= 1; with_normals++) {
            if (n > 0) {
                memcpy(rv, iv, n * stride_bytes);
                memcpy(gv, iv, n * stride_bytes);
                memcpy(av, iv, n * stride_bytes);
                memcpy(an, in, n * 3 * sizeof(float));
            }
            ref_v[0] = got_v[0] = ali_v[0] = sent;
            rv[n * stride_floats] = gv[n * stride_floats] = av[n * stride_floats] = sent;
            ref_n[0] = got_n[0] = ali_n[0] = sent;
            rn[n * 3] = gn[n * 3] = an[n * 3] = sent;

            kn_gltf_skin_verts_scalar(rv, stride_bytes, with_normals ? rn : NULL,
                                      iv, stride_bytes, with_normals ? in : NULL,
                                      jptr, wptr, jm, joint_count, n);
            kn_gltf_skin_verts(gv, stride_bytes, with_normals ? gn : NULL,
                               iv, stride_bytes, with_normals ? in : NULL,
                               jptr, wptr, jm, joint_count, n);
            kn_gltf_skin_verts(av, stride_bytes, with_normals ? an : NULL,
                               av, stride_bytes, with_normals ? an : NULL,
                               jptr, wptr, jm, joint_count, n);

            if (ref_v[0] != sent || got_v[0] != sent || ali_v[0] != sent ||
                rv[n * stride_floats] != sent || gv[n * stride_floats] != sent || av[n * stride_floats] != sent ||
                ref_n[0] != sent || got_n[0] != sent || ali_n[0] != sent ||
                rn[n * 3] != sent || gn[n * 3] != sent || an[n * 3] != sent) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL gltf_skin_verts sentinel overwrite n=%zu norm=%d\n", n, with_normals);
                }
                errors++;
            }

            for (size_t i = 0; i < n; i++) {
                /* Verify tex_coord floats [3..4] were never overwritten. */
                if (gv[i * stride_floats + 3] != iv[i * stride_floats + 3] ||
                    gv[i * stride_floats + 4] != iv[i * stride_floats + 4] ||
                    av[i * stride_floats + 3] != iv[i * stride_floats + 3] ||
                    av[i * stride_floats + 4] != iv[i * stride_floats + 4]) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL gltf_skin_verts clobbered tex_coord n=%zu i=%zu\n", n, i);
                    }
                    errors++;
                }
                for (int c = 0; c < 3; c++) {
                    const size_t idx = i * stride_floats + (size_t)c;
                    float ep = fabsf(gv[idx] - rv[idx]);
                    float denom = fmaxf(1.0f, fabsf(rv[idx]));
                    if (ep > max_pos_err) max_pos_err = ep;
                    if (ep / denom > 1e-5f || gv[idx] != av[idx]) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL gltf_skin_verts pos n=%zu i=%zu c=%d ref=%g got=%g ali=%g\n",
                                    n, i, c, rv[idx], gv[idx], av[idx]);
                        }
                        errors++;
                    }
                }
                if (with_normals) {
                    for (int c = 0; c < 3; c++) {
                        const size_t idx = i * 3 + (size_t)c;
                        float en = fabsf(gn[idx] - rn[idx]);
                        if (en > max_norm_err) max_norm_err = en;
                        if (en > 1e-5f || gn[idx] != an[idx]) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL gltf_skin_verts norm n=%zu i=%zu c=%d ref=%g got=%g ali=%g\n",
                                        n, i, c, rn[idx], gn[idx], an[idx]);
                            }
                            errors++;
                        }
                    }
                }
            }
        }
    }

    printf("gltf_skin_verts: backend=%s max_pos_err=%g max_norm_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_pos_err, max_norm_err, errors);
    *out_errors += errors;
    *out_max_err = fmaxf(max_pos_err, max_norm_err);

    free(jmats); free(joints); free(weights);
    free(in_v); free(ref_v); free(got_v); free(ali_v);
    free(in_n); free(ref_n); free(got_n); free(ali_n);
    return errors == 0 ? 0 : 1;
}

static void bench_gltf_skin_verts(void) {
    const size_t n = 1024;
    const size_t joint_count = 32;
    const size_t stride_floats = 5;
    const size_t stride_bytes = stride_floats * sizeof(float);
    const int iters = 3000;

    float *jm = (float *)malloc(joint_count * 16 * sizeof(float));
    uint16_t *jptr = (uint16_t *)malloc(n * 4 * sizeof(uint16_t));
    float *wptr = (float *)malloc(n * 4 * sizeof(float));
    float *in_v = (float *)malloc(n * stride_floats * sizeof(float));
    float *out_v = (float *)malloc(n * stride_floats * sizeof(float));
    float *in_n = (float *)malloc(n * 3 * sizeof(float));
    float *out_n = (float *)malloc(n * 3 * sizeof(float));

    for (size_t j = 0; j < joint_count; j++) {
        for (int k = 0; k < 12; k++) jm[j * 16 + k] = rng_f32(-1.5f, 1.5f);
        jm[j * 16 + 12] = 0.0f; jm[j * 16 + 13] = 0.0f; jm[j * 16 + 14] = 0.0f; jm[j * 16 + 15] = 1.0f;
    }
    for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < 5; c++) in_v[i * stride_floats + c] = rng_f32(-5.0f, 5.0f);
        in_n[i * 3 + 0] = 0.0f; in_n[i * 3 + 1] = 1.0f; in_n[i * 3 + 2] = 0.0f;
        for (int k = 0; k < 4; k++) {
            jptr[i * 4 + k] = (uint16_t)(rng_u32() % (uint32_t)joint_count);
            wptr[i * 4 + k] = 0.25f;
        }
    }

    volatile float sink = 0.0f;
    for (int i = 0; i < 100; i++) {
        kn_gltf_skin_verts_scalar(out_v, stride_bytes, out_n, in_v, stride_bytes, in_n, jptr, wptr, jm, joint_count, n);
        kn_gltf_skin_verts(out_v, stride_bytes, out_n, in_v, stride_bytes, in_n, jptr, wptr, jm, joint_count, n);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_gltf_skin_verts_scalar(out_v, stride_bytes, out_n, in_v, stride_bytes, in_n, jptr, wptr, jm, joint_count, n);
        sink += out_v[i & 15] + out_n[i & 15];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_gltf_skin_verts(out_v, stride_bytes, out_n, in_v, stride_bytes, in_n, jptr, wptr, jm, joint_count, n);
        sink += out_v[i & 15] + out_n[i & 15];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / ((double)iters * (double)n);
    double simd_ns = (t2 - t1) / ((double)iters * (double)n);
    printf("bench gltf_skin_verts:    scalar=%.2f ns/vert simd=%.2f ns/vert speedup=%.2fx sink=%g\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (double)sink);

    free(jm); free(jptr); free(wptr); free(in_v); free(out_v); free(in_n); free(out_n);
}

static void set_tri(float *tris, size_t k,
                    float x0, float y0, float z0,
                    float x1, float y1, float z1,
                    float x2, float y2, float z2) {
    float *v = tris + k * 9;
    v[0] = x0; v[1] = y0; v[2] = z0;
    v[3] = x1; v[4] = y1; v[5] = z1;
    v[6] = x2; v[7] = y2; v[8] = z2;
}

static int test_bvh_ray_tri4(int *out_errors, float *out_max_err) {
    /* +1 float offset verifies unaligned loads/stores on every buffer. */
    float raw_orig[5], raw_dir[5], raw_tris[38];
    float raw_nref[5], raw_ngot[5];
    float *orig = raw_orig + 1;
    float *dir = raw_dir + 1;
    float *tris = raw_tris + 1;
    float *nref = raw_nref + 1;
    float *ngot = raw_ngot + 1;

    int errors = 0;
    float max_err = 0.0f;
    float tref = 0, uref = 0, wref = 0, tgot = 0, ugot = 0, wgot = 0;
    int iref = -1, igot = -1;

    /* Edge case 0: tri_count == 0 returns 0 and leaves outputs untouched. */
    orig[0] = 0.0f; orig[1] = 0.0f; orig[2] = 0.0f;
    dir[0] = 0.0f; dir[1] = 0.0f; dir[2] = -1.0f;
    tgot = -9.0f; igot = -7;
    if (kn_bvh_ray_tri4(orig, dir, 100.0f, 1, tris, 0, &tgot, &ugot, &wgot, ngot, &igot) != 0u ||
        tgot != -9.0f || igot != -7) {
        fprintf(stderr, "FAIL bvh_ray_tri4 tri_count=0\n");
        errors++;
    }

    /* Deterministic set of 4 triangles along -Z:
     *   tri 0: CCW front-facing at z=-5 (normal +Z), hit at t=5
     *   tri 1: CW back-facing at z=-3 (normal -Z), hit only when double_sided=1 at t=3
     *   tri 2: behind origin at z=+4 -> miss
     *   tri 3: front-facing at z=-20 (beyond t_max=10) -> miss */
    set_tri(tris, 0, -2.0f, -2.0f, -5.0f,  2.0f, -2.0f, -5.0f,  0.0f, 2.0f, -5.0f);
    set_tri(tris, 1, -2.0f, -2.0f, -3.0f,  0.0f,  2.0f, -3.0f,  2.0f, -2.0f, -3.0f);
    set_tri(tris, 2, -2.0f, -2.0f,  4.0f,  2.0f, -2.0f,  4.0f,  0.0f, 2.0f,  4.0f);
    set_tri(tris, 3, -2.0f, -2.0f, -20.0f, 2.0f, -2.0f, -20.0f, 0.0f, 2.0f, -20.0f);

    uint32_t mr = kn_bvh_ray_tri4_scalar(orig, dir, 10.0f, 0, tris, 4, &tref, &uref, &wref, nref, &iref);
    uint32_t mg = kn_bvh_ray_tri4(orig, dir, 10.0f, 0, tris, 4, &tgot, &ugot, &wgot, ngot, &igot);
    if (mr != 0x1u || mg != mr || igot != 0 || fabsf(tgot - 5.0f) > 1e-5f) {
        fprintf(stderr, "FAIL bvh_ray_tri4 single-sided det: ref=0x%x/%d/%g got=0x%x/%d/%g\n",
                mr, iref, tref, mg, igot, tgot);
        errors++;
    }
    mr = kn_bvh_ray_tri4_scalar(orig, dir, 10.0f, 1, tris, 4, &tref, &uref, &wref, nref, &iref);
    mg = kn_bvh_ray_tri4(orig, dir, 10.0f, 1, tris, 4, &tgot, &ugot, &wgot, ngot, &igot);
    if (mr != 0x3u || mg != mr || igot != 1 || fabsf(tgot - 3.0f) > 1e-5f) {
        fprintf(stderr, "FAIL bvh_ray_tri4 double-sided det: ref=0x%x/%d/%g got=0x%x/%d/%g\n",
                mr, iref, tref, mg, igot, tgot);
        errors++;
    }
    /* NULL output pointers must succeed cleanly. */
    if (kn_bvh_ray_tri4(orig, dir, 10.0f, 1, tris, 4, NULL, NULL, NULL, NULL, NULL) != 0x3u) {
        fprintf(stderr, "FAIL bvh_ray_tri4 NULL outputs\n");
        errors++;
    }
    /* Parallel ray (dir = +X against XY-plane triangles) must miss in both modes. */
    dir[0] = 1.0f; dir[1] = 0.0f; dir[2] = 0.0f;
    if (kn_bvh_ray_tri4(orig, dir, 100.0f, 0, tris, 4, &tgot, NULL, NULL, ngot, &igot) != 0u ||
        kn_bvh_ray_tri4(orig, dir, 100.0f, 1, tris, 4, &tgot, NULL, NULL, ngot, &igot) != 0u) {
        fprintf(stderr, "FAIL bvh_ray_tri4 parallel ray\n");
        errors++;
    }
    /* Coplanar tie: two identical front-facing triangles pick lower index (0). */
    set_tri(tris, 0, -1.0f, -1.0f, -4.0f, 1.0f, -1.0f, -4.0f, 0.0f, 1.0f, -4.0f);
    set_tri(tris, 1, -1.0f, -1.0f, -4.0f, 1.0f, -1.0f, -4.0f, 0.0f, 1.0f, -4.0f);
    dir[0] = 0.0f; dir[1] = 0.0f; dir[2] = -1.0f;
    mr = kn_bvh_ray_tri4_scalar(orig, dir, 10.0f, 0, tris, 2, &tref, &uref, &wref, nref, &iref);
    mg = kn_bvh_ray_tri4(orig, dir, 10.0f, 0, tris, 2, &tgot, &ugot, &wgot, ngot, &igot);
    if (mr != 0x3u || mg != 0x3u || iref != 0 || igot != 0) {
        fprintf(stderr, "FAIL bvh_ray_tri4 coplanar tie: ref=0x%x/%d got=0x%x/%d\n", mr, iref, mg, igot);
        errors++;
    }
    /* Grazing barycentrics: exact vertices and edges of unit triangle. */
    set_tri(tris, 0, 0.0f, 0.0f, -2.0f, 1.0f, 0.0f, -2.0f, 0.0f, 1.0f, -2.0f);
    static const float graze_pts[6][2] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f},
        {0.5f, 0.5f}, {0.5f, 0.0f}, {0.0f, 0.5f}
    };
    for (int p = 0; p < 6; p++) {
        orig[0] = graze_pts[p][0]; orig[1] = graze_pts[p][1]; orig[2] = 0.0f;
        mr = kn_bvh_ray_tri4_scalar(orig, dir, 10.0f, 0, tris, 1, &tref, &uref, &wref, nref, &iref);
        mg = kn_bvh_ray_tri4(orig, dir, 10.0f, 0, tris, 1, &tgot, &ugot, &wgot, ngot, &igot);
        if (mr != mg) {
            fprintf(stderr, "FAIL bvh_ray_tri4 grazing p=%d: ref=0x%x got=0x%x\n", p, mr, mg);
            errors++;
        }
    }

    /* Randomized fuzz across tri_count = 1..4 and both culling modes. */
    const int batches = 100000;
    int hit_hist[16] = {0};
    int boundary_skips = 0;
    for (int i = 0; i < batches; i++) {
        const size_t tc = (size_t)(1u + (rng_u32() & 3u));
        const int ds = (int)(rng_u32() & 1u);
        orig[0] = rng_f32(-5.0f, 5.0f);
        orig[1] = rng_f32(-5.0f, 5.0f);
        orig[2] = rng_f32(-5.0f, 5.0f);
        float dx = rng_f32(-1.0f, 1.0f);
        float dy = rng_f32(-1.0f, 1.0f);
        float dz = rng_f32(-1.0f, 1.0f);
        float dlen = sqrtf(dx * dx + dy * dy + dz * dz);
        if (dlen < 1e-4f) { dx = 0.0f; dy = 0.0f; dz = -1.0f; dlen = 1.0f; }
        dir[0] = dx / dlen; dir[1] = dy / dlen; dir[2] = dz / dlen;
        const float t_max = rng_f32(1.0f, 30.0f);

        for (size_t k = 0; k < tc; k++) {
            float cx = rng_f32(-8.0f, 8.0f);
            float cy = rng_f32(-8.0f, 8.0f);
            float cz = rng_f32(-8.0f, 8.0f);
            set_tri(tris, k,
                    cx + rng_f32(-4.0f, 4.0f), cy + rng_f32(-4.0f, 4.0f), cz + rng_f32(-4.0f, 4.0f),
                    cx + rng_f32(-4.0f, 4.0f), cy + rng_f32(-4.0f, 4.0f), cz + rng_f32(-4.0f, 4.0f),
                    cx + rng_f32(-4.0f, 4.0f), cy + rng_f32(-4.0f, 4.0f), cz + rng_f32(-4.0f, 4.0f));
        }
        /* Sentinel float right after the active triangles guarantees no over-read/write. */
        tris[tc * 9] = 9999.0f;

        mr = kn_bvh_ray_tri4_scalar(orig, dir, t_max, ds, tris, tc, &tref, &uref, &wref, nref, &iref);
        mg = kn_bvh_ray_tri4(orig, dir, t_max, ds, tris, tc, &tgot, &ugot, &wgot, ngot, &igot);
        hit_hist[mr & 0x0fu]++;

        if (mg != mr) {
            /* Allow rare 1-ULP edge tie between FMA and non-FMA rounding. */
            uint32_t diff = mg ^ mr;
            int real_bad = 0;
            for (size_t k = 0; k < tc; k++) {
                if (!(diff & (1u << (unsigned)k))) continue;
                const float *v = tris + k * 9;
                float e1x = v[3] - v[0], e1y = v[4] - v[1], e1z = v[5] - v[2];
                float e2x = v[6] - v[0], e2y = v[7] - v[1], e2z = v[8] - v[2];
                float px = dir[1] * e2z - dir[2] * e2y;
                float py = dir[2] * e2x - dir[0] * e2z;
                float pz = dir[0] * e2y - dir[1] * e2x;
                float det = e1x * px + e1y * py + e1z * pz;
                if (fabsf(det) < 1e-5f) continue;
                float inv = 1.0f / det;
                float tvx = orig[0] - v[0], tvy = orig[1] - v[1], tvz = orig[2] - v[2];
                float u = (tvx * px + tvy * py + tvz * pz) * inv;
                float qx = tvy * e1z - tvz * e1y;
                float qy = tvz * e1x - tvx * e1z;
                float qz = tvx * e1y - tvy * e1x;
                float w = (dir[0] * qx + dir[1] * qy + dir[2] * qz) * inv;
                float t = (e2x * qx + e2y * qy + e2z * qz) * inv;
                int near_edge = fabsf(u) < 1e-5f || fabsf(u - 1.0f) < 1e-5f ||
                                fabsf(w) < 1e-5f || fabsf(u + w - 1.0f) < 1e-5f ||
                                fabsf(t - 1e-7f) < 1e-5f || fabsf(t - t_max) < 1e-5f;
                if (!near_edge) real_bad = 1;
            }
            if (real_bad) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL bvh_ray_tri4 batch %d tc=%zu ds=%d ref=0x%x got=0x%x\n",
                            i, tc, ds, mr, mg);
                }
                errors++;
            } else {
                boundary_skips++;
            }
            continue;
        }
        if (mr != 0u) {
            if (igot != iref) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL bvh_ray_tri4 index batch %d ref=%d (t=%g) got=%d (t=%g)\n",
                            i, iref, tref, igot, tgot);
                }
                errors++;
            } else {
                float et = fabsf(tgot - tref);
                float eu = fabsf(ugot - uref);
                float ew = fabsf(wgot - wref);
                float en = fmaxf(fabsf(ngot[0] - nref[0]),
                                 fmaxf(fabsf(ngot[1] - nref[1]), fabsf(ngot[2] - nref[2])));
                float em = fmaxf(fmaxf(et, eu), fmaxf(ew, en));
                if (em > max_err) max_err = em;
                float denom = fmaxf(1.0f, fmaxf(fabsf(tref), fmaxf(fabsf(nref[0]), fmaxf(fabsf(nref[1]), fabsf(nref[2])))));
                if (et / fmaxf(1.0f, fabsf(tref)) > 1e-5f || eu > 1e-4f || ew > 1e-4f || en / denom > 1e-5f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL bvh_ray_tri4 values batch %d et=%g eu=%g ew=%g en=%g\n",
                                i, et, eu, ew, en);
                    }
                    errors++;
                }
            }
        }
    }

    int nonzero_buckets = 0;
    for (int m = 0; m < 16; m++) if (hit_hist[m] > 0) nonzero_buckets++;
    printf("bvh_ray_tri4: backend=%s batches=%d mask_buckets=%d/16 boundary_ties=%d max_abs_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, nonzero_buckets, boundary_skips, max_err, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_bvh_ray_tri4(void) {
    float orig[3] = {0.2f, 0.3f, 5.0f};
    float dir[3] = {-0.04f, -0.06f, -0.997f};
    float tris[36];
    set_tri(tris, 0, -3.0f, -3.0f, -1.0f, 3.0f, -3.0f, -1.0f, 0.0f, 3.0f, -1.0f);
    set_tri(tris, 1, -4.0f, -2.0f, -3.0f, 2.0f, -3.0f, -2.5f, 1.0f, 4.0f, -3.5f);
    set_tri(tris, 2,  5.0f,  5.0f, -2.0f, 8.0f,  5.0f, -2.0f, 6.0f, 8.0f, -2.0f);
    set_tri(tris, 3, -2.0f, -2.0f, -6.0f, 2.0f, -2.0f, -6.0f, 0.0f, 2.0f, -6.0f);
    float t, u, w, n[3];
    int idx;
    const int iters = 500000;
    volatile uint32_t sink = 0;
    volatile float fsink = 0.0f;

    for (int i = 0; i < 10000; i++) {
        sink ^= kn_bvh_ray_tri4_scalar(orig, dir, 50.0f, 1, tris, 4, &t, &u, &w, n, &idx);
        sink ^= kn_bvh_ray_tri4(orig, dir, 50.0f, 1, tris, 4, &t, &u, &w, n, &idx);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        sink ^= kn_bvh_ray_tri4_scalar(orig, dir, 50.0f, 1, tris, 4, &t, &u, &w, n, &idx);
        fsink += t;
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        sink ^= kn_bvh_ray_tri4(orig, dir, 50.0f, 1, tris, 4, &t, &u, &w, n, &idx);
        fsink += t;
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)iters;
    double simd_ns = (t2 - t1) / (double)iters;
    printf("bench bvh_ray_tri4:       scalar=%.2f ns/call (%.2f ns/tri) simd=%.2f ns/call (%.2f ns/tri) speedup=%.2fx sink=%u/%g\n",
           scalar_ns, scalar_ns * 0.25, simd_ns, simd_ns * 0.25, scalar_ns / simd_ns, (unsigned)sink, (double)fsink);
}

static int test_mat34_xform_pts4(int *out_errors, float *out_max_err) {
    /* +1 float offset verifies unaligned loads/stores on every buffer. */
    float raw_m[14], raw_in[14], raw_ref[14], raw_got[14], raw_ali[14];
    float *m = raw_m + 1, *in = raw_in + 1, *ref = raw_ref + 1, *got = raw_got + 1, *ali = raw_ali + 1;
    int errors = 0;
    float max_err = 0.0f;
    float max_rel = 0.0f;
    const int batches = 100000;
    const float sent = 8765.25f;

    for (int b = 0; b < batches; b++) {
        for (int i = 0; i < 12; i++) m[i] = rng_f32(-10.0f, 10.0f);
        m[3] = rng_f32(-200.0f, 200.0f);
        m[7] = rng_f32(-200.0f, 200.0f);
        m[11] = rng_f32(-200.0f, 200.0f);
        for (int i = 0; i < 12; i++) in[i] = rng_f32(-50.0f, 50.0f);
        memcpy(ali, in, 12 * sizeof(float));

        raw_ref[0] = raw_ref[13] = sent;
        raw_got[0] = raw_got[13] = sent;
        raw_ali[0] = raw_ali[13] = sent;

        kn_mat34_xform_pts4_scalar(ref, m, in);
        kn_mat34_xform_pts4(got, m, in);
        kn_mat34_xform_pts4(ali, m, ali);

        if (raw_ref[0] != sent || raw_ref[13] != sent ||
            raw_got[0] != sent || raw_got[13] != sent ||
            raw_ali[0] != sent || raw_ali[13] != sent) {
            if (errors < 8) fprintf(stderr, "FAIL mat34_xform_pts4 sentinel batch %d\n", b);
            errors++;
        }
        for (int k = 0; k < 4; k++) {
            const float x = in[k * 3 + 0], y = in[k * 3 + 1], z = in[k * 3 + 2];
            for (int r = 0; r < 3; r++) {
                const int idx = k * 3 + r;
                const float term_sum = fabsf(m[r * 4 + 0] * x) + fabsf(m[r * 4 + 1] * y) +
                                       fabsf(m[r * 4 + 2] * z) + fabsf(m[r * 4 + 3]);
                const float e = fabsf(got[idx] - ref[idx]);
                const float rel = e / fmaxf(1.0f, term_sum);
                if (e > max_err) max_err = e;
                if (rel > max_rel) max_rel = rel;
                if (rel > 1e-5f || got[idx] != ali[idx]) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL mat34_xform_pts4 batch %d idx=%d ref=%g got=%g ali=%g rel=%g\n",
                                b, idx, ref[idx], got[idx], ali[idx], rel);
                    }
                    errors++;
                }
            }
        }
    }

    printf("mat34_xform_pts4: backend=%s batches=%d max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), batches, max_err, max_rel, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_mat34_xform_pts4(void) {
    float m[12], in[12], out[12];
    for (int i = 0; i < 12; i++) {
        m[i] = rng_f32(-4.0f, 4.0f);
        in[i] = rng_f32(-20.0f, 20.0f);
    }
    const int iters = 2000000;
    volatile float sink = 0.0f;
    for (int i = 0; i < 10000; i++) {
        kn_mat34_xform_pts4_scalar(out, m, in);
        kn_mat34_xform_pts4(out, m, in);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_mat34_xform_pts4_scalar(out, m, in);
        sink += out[i & 7];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_mat34_xform_pts4(out, m, in);
        sink += out[i & 7];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)iters;
    double simd_ns = (t2 - t1) / (double)iters;
    printf("bench mat34_xform_pts4:   scalar=%.2f ns/call (%.2f ns/pt) simd=%.2f ns/call (%.2f ns/pt) speedup=%.2fx sink=%g\n",
           scalar_ns, scalar_ns * 0.25, simd_ns, simd_ns * 0.25, scalar_ns / simd_ns, (double)sink);
}

static int test_pcm_gain_pan_s16(int *out_errors, int *out_max_lsb_err) {
    static const float gains[] = {0.0f, 0.25f, 1.0f, 1.75f, 2.5f, -1.5f, 1e6f, -1e6f};
    static const float pans[] = {-2.0f, -1.0f, -0.35f, 0.0f, 0.35f, 1.0f, 2.0f};
    int errors = 0;
    int max_err = 0;
    int checks = 0;

    /* Allocate +2 sentinel int16 slots on each side; unaligned odd byte shift (+1 byte). */
    enum { MAX_FRAMES = 64, SENT_BYTES = 8 };
    uint8_t raw_in[MAX_FRAMES * 4 + SENT_BYTES * 2];
    uint8_t raw_ref[MAX_FRAMES * 4 + SENT_BYTES * 2];
    uint8_t raw_got[MAX_FRAMES * 4 + SENT_BYTES * 2];
    uint8_t raw_ali[MAX_FRAMES * 4 + SENT_BYTES * 2];
    const uint8_t sent = 0xA5u;

    for (size_t n = 0; n <= 33; n++) {
        for (size_t gi = 0; gi < sizeof(gains) / sizeof(gains[0]); gi++) {
            for (size_t pi = 0; pi < sizeof(pans) / sizeof(pans[0]); pi++) {
                const float gain = gains[gi];
                const float pan = pans[pi];
                const size_t align_off = (n & 1u) ? 5u : 4u;
                const size_t nbytes = n * 4u;

                int16_t *in_p = (int16_t *)(raw_in + align_off);
                int16_t *ref_p = (int16_t *)(raw_ref + align_off);
                int16_t *got_p = (int16_t *)(raw_got + align_off);
                int16_t *ali_p = (int16_t *)(raw_ali + align_off);

                memset(raw_in, sent, sizeof(raw_in));
                memset(raw_ref, sent, sizeof(raw_ref));
                memset(raw_got, sent, sizeof(raw_got));
                memset(raw_ali, sent, sizeof(raw_ali));

                for (size_t i = 0; i < n * 2u; i++) {
                    int16_t v;
                    if (i == 0) v = -32768;
                    else if (i == 1) v = 32767;
                    else if (i == 2) v = -32767;
                    else if (i == 3) v = 0;
                    else v = (int16_t)((int32_t)(rng_u32() & 0xffffu) - 32768);
                    int16_t base = (int16_t)((int32_t)(rng_u32() & 0xffffu) - 32768);
                    memcpy((uint8_t *)in_p + i * 2u, &v, 2);
                    memcpy((uint8_t *)ref_p + i * 2u, &base, 2);
                    memcpy((uint8_t *)got_p + i * 2u, &base, 2);
                    memcpy((uint8_t *)ali_p + i * 2u, &v, 2);
                }

                for (int mix = 0; mix <= 1; mix++) {
                    if (mix == 0) {
                        for (size_t i = 0; i < n * 2u; i++) {
                            int16_t v;
                            memcpy(&v, (uint8_t *)in_p + i * 2u, 2);
                            memcpy((uint8_t *)ali_p + i * 2u, &v, 2);
                        }
                    } else {
                        for (size_t i = 0; i < n * 2u; i++) {
                            int16_t v;
                            memcpy(&v, (uint8_t *)in_p + i * 2u, 2);
                            memcpy((uint8_t *)ref_p + i * 2u, &v, 2);
                            memcpy((uint8_t *)got_p + i * 2u, &v, 2);
                            memcpy((uint8_t *)ali_p + i * 2u, &v, 2);
                        }
                    }
                    kn_pcm_gain_pan_s16_scalar(ref_p, in_p, n, gain, pan, mix);
                    kn_pcm_gain_pan_s16(got_p, in_p, n, gain, pan, mix);
                    kn_pcm_gain_pan_s16(ali_p, ali_p, n, gain, pan, mix);
                    checks++;

                    for (size_t b = 0; b < align_off; b++) {
                        if (raw_ref[b] != sent || raw_got[b] != sent || raw_ali[b] != sent) {
                            if (errors < 8) fprintf(stderr, "FAIL pcm_gain_pan pre-sentinel n=%zu mix=%d b=%zu\n", n, mix, b);
                            errors++;
                        }
                    }
                    for (size_t b = align_off + nbytes; b < sizeof(raw_got); b++) {
                        if (raw_ref[b] != sent || raw_got[b] != sent || raw_ali[b] != sent) {
                            if (errors < 8) fprintf(stderr, "FAIL pcm_gain_pan post-sentinel n=%zu mix=%d b=%zu\n", n, mix, b);
                            errors++;
                        }
                    }
                    for (size_t i = 0; i < n * 2u; i++) {
                        int16_t vr, vg, va;
                        memcpy(&vr, (uint8_t *)ref_p + i * 2u, 2);
                        memcpy(&vg, (uint8_t *)got_p + i * 2u, 2);
                        memcpy(&va, (uint8_t *)ali_p + i * 2u, 2);
                        int diff = abs((int)vg - (int)vr);
                        if (diff > max_err) max_err = diff;
                        if (vg != vr || va != vr) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL pcm_gain_pan n=%zu g=%g p=%g mix=%d i=%zu ref=%d got=%d ali=%d\n",
                                        n, gain, pan, mix, i, (int)vr, (int)vg, (int)va);
                            }
                            errors++;
                        }
                    }
                }
            }
        }
    }

    printf("pcm_gain_pan_s16: backend=%s checks=%d max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), checks, max_err, errors);
    *out_errors += errors;
    *out_max_lsb_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_pcm_gain_pan_s16(void) {
    enum { FRAMES = 4096 };
    int16_t *in = (int16_t *)malloc(FRAMES * 2 * sizeof(int16_t));
    int16_t *out = (int16_t *)malloc(FRAMES * 2 * sizeof(int16_t));
    if (!in || !out) { free(in); free(out); return; }
    for (size_t i = 0; i < FRAMES * 2; i++) {
        in[i] = (int16_t)((int32_t)(rng_u32() & 0xffffu) - 32768);
        out[i] = (int16_t)((int32_t)(rng_u32() & 0x3fffu) - 8192);
    }
    const int iters = 20000;
    volatile int32_t sink = 0;

    for (int i = 0; i < 500; i++) {
        kn_pcm_gain_pan_s16_scalar(out, in, FRAMES, 0.75f, -0.25f, 0);
        kn_pcm_gain_pan_s16(out, in, FRAMES, 0.75f, -0.25f, 0);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_pcm_gain_pan_s16_scalar(out, in, FRAMES, 0.75f, -0.25f, 0);
        sink += out[i & 255];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_pcm_gain_pan_s16(out, in, FRAMES, 0.75f, -0.25f, 0);
        sink += out[i & 255];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)(iters * (double)FRAMES);
    double simd_ns = (t2 - t1) / (double)(iters * (double)FRAMES);
    printf("bench pcm_gain_pan_s16:   scalar=%.3f ns/frame simd=%.3f ns/frame speedup=%.2fx (mix=0) sink=%d\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (int)sink);

    t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_pcm_gain_pan_s16_scalar(out, in, FRAMES, 0.5f, 0.3f, 1);
        sink += out[i & 255];
    }
    t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_pcm_gain_pan_s16(out, in, FRAMES, 0.5f, 0.3f, 1);
        sink += out[i & 255];
    }
    t2 = now_ns();
    scalar_ns = (t1 - t0) / (double)(iters * (double)FRAMES);
    simd_ns = (t2 - t1) / (double)(iters * (double)FRAMES);
    printf("bench pcm_gain_pan_s16:   scalar=%.3f ns/frame simd=%.3f ns/frame speedup=%.2fx (mix=1) sink=%d\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (int)sink);

    free(in);
    free(out);
}

static int test_rgba_premul_tonemap(int *out_errors, int *out_max_lsb_err) {
    static const float gains[] = {0.0f, 0.5f, 1.0f, 1.75f, 100.0f, -2.0f};
    static const uint8_t alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_err = 0;
    int checks = 0;

    enum { MAX_PX = 64, SENT_BYTES = 8 };
    uint8_t raw_in[MAX_PX * 4 + SENT_BYTES * 2];
    uint8_t raw_ref[MAX_PX * 4 + SENT_BYTES * 2];
    uint8_t raw_got[MAX_PX * 4 + SENT_BYTES * 2];
    uint8_t raw_ali[MAX_PX * 4 + SENT_BYTES * 2];
    const uint8_t sent = 0x5Au;

    for (size_t n = 0; n <= 33; n++) {
        for (int mode = 0; mode <= 2; mode++) {
            for (size_t gi = 0; gi < sizeof(gains) / sizeof(gains[0]); gi++) {
                const float gain = gains[gi];
                const size_t align_off = (n & 1u) ? 5u : 4u;
                const size_t nbytes = n * 4u;
                uint8_t *in_p = raw_in + align_off;
                uint8_t *ref_p = raw_ref + align_off;
                uint8_t *got_p = raw_got + align_off;
                uint8_t *ali_p = raw_ali + align_off;

                memset(raw_in, sent, sizeof(raw_in));
                memset(raw_ref, sent, sizeof(raw_ref));
                memset(raw_got, sent, sizeof(raw_got));
                memset(raw_ali, sent, sizeof(raw_ali));

                for (size_t i = 0; i < n; i++) {
                    in_p[i * 4 + 0] = (uint8_t)(rng_u32() & 0xffu);
                    in_p[i * 4 + 1] = (uint8_t)(rng_u32() & 0xffu);
                    in_p[i * 4 + 2] = (uint8_t)(rng_u32() & 0xffu);
                    in_p[i * 4 + 3] = (i < 6) ? alphas[i] : (uint8_t)(rng_u32() & 0xffu);
                }
                if (n > 0) memcpy(ali_p, in_p, nbytes);

                kn_rgba_premul_tonemap_scalar(ref_p, in_p, n, gain, mode);
                kn_rgba_premul_tonemap(got_p, in_p, n, gain, mode);
                kn_rgba_premul_tonemap(ali_p, ali_p, n, gain, mode);
                checks++;

                for (size_t b = 0; b < align_off; b++) {
                    if (raw_ref[b] != sent || raw_got[b] != sent || raw_ali[b] != sent) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_premul_tonemap pre-sentinel n=%zu mode=%d b=%zu\n", n, mode, b);
                        errors++;
                    }
                }
                for (size_t b = align_off + nbytes; b < sizeof(raw_got); b++) {
                    if (raw_ref[b] != sent || raw_got[b] != sent || raw_ali[b] != sent) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_premul_tonemap post-sentinel n=%zu mode=%d b=%zu\n", n, mode, b);
                        errors++;
                    }
                }
                for (size_t i = 0; i < nbytes; i++) {
                    int diff = abs((int)got_p[i] - (int)ref_p[i]);
                    if (diff > max_err) max_err = diff;
                    if (got_p[i] != ref_p[i] || ali_p[i] != ref_p[i]) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_premul_tonemap n=%zu mode=%d g=%g byte=%zu ref=%u got=%u ali=%u\n",
                                    n, mode, gain, i, ref_p[i], got_p[i], ali_p[i]);
                        }
                        errors++;
                    }
                    if ((i & 3u) == 3u && got_p[i] != in_p[i]) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_premul_tonemap alpha modified n=%zu mode=%d i=%zu\n", n, mode, i);
                        errors++;
                    }
                }
            }
        }
    }

    printf("rgba_premul_tonemap: backend=%s checks=%d max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), checks, max_err, errors);
    *out_errors += errors;
    *out_max_lsb_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_rgba_premul_tonemap(void) {
    enum { PIXELS = 16384 };
    uint8_t *in = (uint8_t *)malloc(PIXELS * 4);
    uint8_t *out = (uint8_t *)malloc(PIXELS * 4);
    if (!in || !out) { free(in); free(out); return; }
    for (size_t i = 0; i < PIXELS * 4; i++) in[i] = (uint8_t)(rng_u32() & 0xffu);
    const int iters = 4000;
    volatile uint32_t sink = 0;

    for (int mode = 0; mode <= 2; mode++) {
        for (int i = 0; i < 200; i++) {
            kn_rgba_premul_tonemap_scalar(out, in, PIXELS, 1.25f, mode);
            kn_rgba_premul_tonemap(out, in, PIXELS, 1.25f, mode);
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_rgba_premul_tonemap_scalar(out, in, PIXELS, 1.25f, mode);
            sink += out[i & 1023];
        }
        double t1 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_rgba_premul_tonemap(out, in, PIXELS, 1.25f, mode);
            sink += out[i & 1023];
        }
        double t2 = now_ns();
        double scalar_ns = (t1 - t0) / (double)(iters * (double)PIXELS);
        double simd_ns = (t2 - t1) / (double)(iters * (double)PIXELS);
        printf("bench rgba_premul_tm[%d]:  scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               mode, scalar_ns, simd_ns, scalar_ns / simd_ns, (unsigned)sink);
    }

    free(in);
    free(out);
}

static int test_rgba_box_downsample2x(int *out_errors, int *out_max_lsb_err) {
    static const size_t widths[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 15, 16, 17, 33};
    static const size_t heights[] = {0, 1, 2, 3, 5, 7, 8, 11, 19};
    int errors = 0;
    int max_err = 0;
    int checks = 0;
    const uint8_t sent = 0xC3u;

    for (size_t wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
        for (size_t hi = 0; hi < sizeof(heights) / sizeof(heights[0]); hi++) {
            const size_t iw = widths[wi];
            const size_t ih = heights[hi];
            const size_t ow = iw >> 1;
            const size_t oh = ih >> 1;
            for (int pad = 0; pad <= 1; pad++) {
                const size_t in_stride = iw * 4u + (pad ? 13u : 0u);
                const size_t out_stride = ow * 4u + (pad ? 9u : 0u);
                const size_t align_off = pad ? 3u : 0u;
                const size_t in_total = ih * in_stride + 32u;
                const size_t out_total = oh * out_stride + 32u;
                uint8_t *raw_in = (uint8_t *)malloc(in_total);
                uint8_t *raw_ref = (uint8_t *)malloc(out_total);
                uint8_t *raw_got = (uint8_t *)malloc(out_total);
                if (!raw_in || !raw_ref || !raw_got) {
                    free(raw_in); free(raw_ref); free(raw_got);
                    errors++;
                    continue;
                }
                memset(raw_in, sent, in_total);
                memset(raw_ref, sent, out_total);
                memset(raw_got, sent, out_total);

                uint8_t *in_p = raw_in + align_off;
                uint8_t *ref_p = raw_ref + align_off;
                uint8_t *got_p = raw_got + align_off;
                for (size_t y = 0; y < ih; y++) {
                    for (size_t x = 0; x < iw * 4u; x++) {
                        in_p[y * in_stride + x] = (uint8_t)(rng_u32() & 0xffu);
                    }
                }
                /* Force exact rounding edge cases (sum+2)%4 == 0,1,2,3 on first 2x2 block. */
                if (iw >= 2 && ih >= 2) {
                    in_p[0] = 0; in_p[4] = 0; in_p[in_stride + 0] = 0; in_p[in_stride + 4] = 1;
                    in_p[1] = 0; in_p[5] = 0; in_p[in_stride + 1] = 1; in_p[in_stride + 5] = 1;
                    in_p[2] = 0; in_p[6] = 1; in_p[in_stride + 2] = 1; in_p[in_stride + 6] = 1;
                    in_p[3] = 255; in_p[7] = 255; in_p[in_stride + 3] = 255; in_p[in_stride + 7] = 255;
                }

                kn_rgba_box_downsample2x_scalar(ref_p, out_stride, in_p, in_stride, iw, ih);
                kn_rgba_box_downsample2x(got_p, out_stride, in_p, in_stride, iw, ih);
                checks++;

                if (memcmp(raw_ref, raw_got, out_total) != 0) {
                    for (size_t b = 0; b < out_total; b++) {
                        int diff = abs((int)raw_got[b] - (int)raw_ref[b]);
                        if (diff > max_err) max_err = diff;
                        if (raw_got[b] != raw_ref[b] && errors < 8) {
                            fprintf(stderr, "FAIL rgba_box_ds2x iw=%zu ih=%zu pad=%d byte=%zu ref=%u got=%u\n",
                                    iw, ih, pad, b, raw_ref[b], raw_got[b]);
                        }
                    }
                    errors++;
                }

                free(raw_in);
                free(raw_ref);
                free(raw_got);
            }
        }
    }

    printf("rgba_box_ds2x:    backend=%s checks=%d max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), checks, max_err, errors);
    *out_errors += errors;
    *out_max_lsb_err = max_err;
    return errors == 0 ? 0 : 1;
}

static void bench_rgba_box_downsample2x(void) {
    enum { IW = 512, IH = 512, OW = IW / 2, OH = IH / 2 };
    uint8_t *in = (uint8_t *)malloc(IW * IH * 4);
    uint8_t *out = (uint8_t *)malloc(OW * OH * 4);
    if (!in || !out) { free(in); free(out); return; }
    for (size_t i = 0; i < (size_t)IW * IH * 4; i++) in[i] = (uint8_t)(rng_u32() & 0xffu);
    const int iters = 1000;
    volatile uint32_t sink = 0;

    for (int i = 0; i < 50; i++) {
        kn_rgba_box_downsample2x_scalar(out, OW * 4, in, IW * 4, IW, IH);
        kn_rgba_box_downsample2x(out, OW * 4, in, IW * 4, IW, IH);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_rgba_box_downsample2x_scalar(out, OW * 4, in, IW * 4, IW, IH);
        sink += out[i & 1023];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters; i++) {
        kn_rgba_box_downsample2x(out, OW * 4, in, IW * 4, IW, IH);
        sink += out[i & 1023];
    }
    double t2 = now_ns();
    double scalar_ns = (t1 - t0) / (double)(iters * (double)(OW * OH));
    double simd_ns = (t2 - t1) / (double)(iters * (double)(OW * OH));
    printf("bench rgba_box_ds2x:      scalar=%.3f ns/outpx simd=%.3f ns/outpx speedup=%.2fx sink=%u\n",
           scalar_ns, simd_ns, scalar_ns / simd_ns, (unsigned)sink);

    free(in);
    free(out);
}

static void test_image_premul_exact_65536(int *out_errors, int *out_max_lsb_err) {
    enum { N = 65536 };
    uint8_t *in = (uint8_t *)malloc((size_t)N * 4u);
    uint8_t *got = (uint8_t *)malloc((size_t)N * 4u);
    if (!in || !got) {
        free(in);
        free(got);
        (*out_errors)++;
        return;
    }
    for (int a = 0; a < 256; a++) {
        for (int c = 0; c < 256; c++) {
            const size_t idx = (size_t)(a * 256 + c) * 4u;
            in[idx + 0] = (uint8_t)c;
            in[idx + 1] = (uint8_t)c;
            in[idx + 2] = (uint8_t)c;
            in[idx + 3] = (uint8_t)a;
        }
    }
    kn_rgba_premul_tonemap(got, in, N, 1.0f, KN_RGBA_MODE_PREMUL);
    int errors = 0;
    int max_err = 0;
    for (int a = 0; a < 256; a++) {
        for (int c = 0; c < 256; c++) {
            const size_t idx = (size_t)(a * 256 + c) * 4u;
            uint8_t exp_rgb;
            if (a == 255) {
                exp_rgb = (uint8_t)c;
            } else if (a == 0) {
                exp_rgb = 0;
            } else {
                const unsigned t = (unsigned)c * (unsigned)a + 128u;
                exp_rgb = (uint8_t)((t + (t >> 8)) >> 8);
            }
            for (int k = 0; k < 3; k++) {
                int diff = abs((int)got[idx + k] - (int)exp_rgb);
                if (diff > max_err) max_err = diff;
                if (diff != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "image_premul65k diff c=%d a=%d ch=%d got=%u exp=%u\n",
                                c, a, k, (unsigned)got[idx + k], (unsigned)exp_rgb);
                    }
                    errors++;
                }
            }
            if (got[idx + 3] != (uint8_t)a) {
                errors++;
            }
        }
    }
    printf("image_premul_65k: backend=%s checks=%d max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), N, max_err, errors);
    *out_errors += errors;
    *out_max_lsb_err = max_err;
    free(in);
    free(got);
}

static int test_rgba_flip_y(int *out_errors) {
    int errors = 0;
    int checks = 0;
    const uint8_t SENT = 0xA5u;
    for (size_t w = 0; w <= 33; w++) {
        for (size_t h = 0; h <= 17; h++) {
            const size_t bytes = w * h * 4u;
            const size_t alloc = bytes + 3u;
            uint8_t *in_raw = (uint8_t *)malloc(alloc);
            uint8_t *ref_raw = (uint8_t *)malloc(alloc);
            uint8_t *got_raw = (uint8_t *)malloc(alloc);
            uint8_t *ip_raw = (uint8_t *)malloc(alloc);
            if (!in_raw || !ref_raw || !got_raw || !ip_raw) {
                free(in_raw); free(ref_raw); free(got_raw); free(ip_raw);
                *out_errors += 1;
                return 1;
            }
            for (int off = 0; off <= 1; off++) {
                uint8_t *in_p = in_raw + off;
                uint8_t *ref_p = ref_raw + off;
                uint8_t *got_p = got_raw + off;
                uint8_t *ip_p = ip_raw + off;
                memset(ref_raw, SENT, alloc);
                memset(got_raw, SENT, alloc);
                memset(ip_raw, SENT, alloc);
                for (size_t i = 0; i < bytes; i++) {
                    const uint8_t v = (uint8_t)(rng_u32() & 0xffu);
                    in_p[i] = v;
                    ip_p[i] = v;
                }
                if (off == 1) {
                    in_raw[0] = SENT;
                    in_raw[1 + bytes] = SENT;
                }
                kn_rgba_flip_y_scalar(ref_p, in_p, w, h);
                kn_rgba_flip_y(got_p, in_p, w, h);
                kn_rgba_flip_y(ip_p, ip_p, w, h);
                if (bytes > 0 && (memcmp(ref_p, got_p, bytes) != 0 || memcmp(ref_p, ip_p, bytes) != 0)) {
                    if (errors < 8) {
                        fprintf(stderr, "rgba_flip_y mismatch w=%zu h=%zu off=%d\n", w, h, off);
                    }
                    errors++;
                }
                if (off == 1) {
                    if (got_raw[0] != SENT || got_raw[1 + bytes] != SENT ||
                        ip_raw[0] != SENT || ip_raw[1 + bytes] != SENT ||
                        ref_raw[0] != SENT || ref_raw[1 + bytes] != SENT) {
                        if (errors < 8) {
                            fprintf(stderr, "rgba_flip_y sentinel overwrite w=%zu h=%zu\n", w, h);
                        }
                        errors++;
                    }
                }
                checks++;
            }
            free(in_raw);
            free(ref_raw);
            free(got_raw);
            free(ip_raw);
        }
    }
    printf("rgba_flip_y:      backend=%s checks=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), checks, errors);
    *out_errors += errors;
    return errors == 0 ? 0 : 1;
}

static void bench_rgba_flip_y(void) {
    enum { FW = 1280, FH = 720, TW = 512, TH = 512 };
    const size_t fbytes = (size_t)FW * FH * 4u;
    const size_t tbytes = (size_t)TW * TH * 4u;
    uint8_t *in_f = (uint8_t *)malloc(fbytes);
    uint8_t *out_f = (uint8_t *)malloc(fbytes);
    uint8_t *ip_t = (uint8_t *)malloc(tbytes);
    if (!in_f || !out_f || !ip_t) { free(in_f); free(out_f); free(ip_t); return; }
    for (size_t i = 0; i < fbytes; i++) in_f[i] = (uint8_t)(rng_u32() & 0xffu);
    for (size_t i = 0; i < tbytes; i++) ip_t[i] = (uint8_t)(rng_u32() & 0xffu);
    const int iters_f = 200;
    const int iters_t = 400;
    volatile uint32_t sink = 0;

    for (int i = 0; i < 20; i++) {
        kn_rgba_flip_y_scalar(out_f, in_f, FW, FH);
        kn_rgba_flip_y(out_f, in_f, FW, FH);
    }
    double t0 = now_ns();
    for (int i = 0; i < iters_f; i++) {
        kn_rgba_flip_y_scalar(out_f, in_f, FW, FH);
        sink += out_f[i & 1023];
    }
    double t1 = now_ns();
    for (int i = 0; i < iters_f; i++) {
        kn_rgba_flip_y(out_f, in_f, FW, FH);
        sink += out_f[i & 1023];
    }
    double t2 = now_ns();
    double f_scalar_ns = (t1 - t0) / (double)iters_f;
    double f_simd_ns = (t2 - t1) / (double)iters_f;
    printf("bench rgba_flip_y oop 1280x720: scalar=%.1f us simd=%.1f us speedup=%.2fx sink=%u\n",
           f_scalar_ns / 1000.0, f_simd_ns / 1000.0, f_scalar_ns / f_simd_ns, (unsigned)sink);

    for (int i = 0; i < 20; i++) {
        kn_rgba_flip_y_scalar(ip_t, ip_t, TW, TH);
        kn_rgba_flip_y(ip_t, ip_t, TW, TH);
    }
    double t3 = now_ns();
    for (int i = 0; i < iters_t; i++) {
        kn_rgba_flip_y_scalar(ip_t, ip_t, TW, TH);
        sink += ip_t[i & 1023];
    }
    double t4 = now_ns();
    for (int i = 0; i < iters_t; i++) {
        kn_rgba_flip_y(ip_t, ip_t, TW, TH);
        sink += ip_t[i & 1023];
    }
    double t5 = now_ns();
    double t_scalar_ns = (t4 - t3) / (double)iters_t;
    double t_simd_ns = (t5 - t4) / (double)iters_t;
    printf("bench rgba_flip_y ip  512x512:  scalar=%.1f us simd=%.1f us speedup=%.2fx sink=%u\n",
           t_scalar_ns / 1000.0, t_simd_ns / 1000.0, t_scalar_ns / t_simd_ns, (unsigned)sink);

    free(in_f);
    free(out_f);
    free(ip_t);
}

static int test_aabb_bounds_pts(int *out_errors, float *out_max_err) {
    int errors = 0;
    float max_err = 0.0f;
    static const size_t strides[] = {12u, 20u, 32u};
    const uint32_t SENT_U32 = 0xDEADBEEFu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    for (size_t si = 0; si < sizeof(strides) / sizeof(strides[0]); si++) {
        const size_t stride = strides[si];
        const size_t step = stride / sizeof(float);
        for (size_t n = 0; n <= 17; n++) {
            for (int off = 0; off <= 1; off++) {
                const size_t pts_floats = (n ? n * step : 4u) + 4u;
                float *raw_pts = (float *)malloc(pts_floats * sizeof(float));
                float raw_rmin[5], raw_rmax[5], raw_gmin[5], raw_gmax[5];
                if (!raw_pts) { *out_errors += 1; return 1; }
                float *pts = raw_pts + off;
                float *rmin = raw_rmin + off, *rmax = raw_rmax + off;
                float *gmin = raw_gmin + off, *gmax = raw_gmax + off;
                for (size_t i = 0; i < 5; i++) {
                    raw_rmin[i] = sent; raw_rmax[i] = sent;
                    raw_gmin[i] = sent; raw_gmax[i] = sent;
                }
                for (size_t i = 0; i < n; i++) {
                    for (size_t f = 0; f < step; f++) pts[i * step + f] = rng_f32(-500.0f, 500.0f);
                }
                if (n >= 5) {
                    pts[2 * step + 0] = NAN;
                    pts[4 * step + 1] = NAN;
                }
                kn_aabb_bounds_pts_scalar(rmin, rmax, pts, stride, n);
                kn_aabb_bounds_pts(gmin, gmax, pts, stride, n);

                for (int k = 0; k < 3; k++) {
                    float emn = fabsf(gmin[k] - rmin[k]);
                    float emx = fabsf(gmax[k] - rmax[k]);
                    if (emn > max_err) max_err = emn;
                    if (emx > max_err) max_err = emx;
                    if (gmin[k] != rmin[k] || gmax[k] != rmax[k]) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL aabb_bounds stride=%zu n=%zu off=%d k=%d ref=[%g,%g] got=[%g,%g]\n",
                                    stride, n, off, k, rmin[k], rmax[k], gmin[k], gmax[k]);
                        }
                        errors++;
                    }
                }
                if (off == 1) {
                    if (memcmp(&raw_gmin[0], &sent, 4) != 0 || memcmp(&raw_gmin[4], &sent, 4) != 0 ||
                        memcmp(&raw_gmax[0], &sent, 4) != 0 || memcmp(&raw_gmax[4], &sent, 4) != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL aabb_bounds sentinel stride=%zu n=%zu\n", stride, n);
                        }
                        errors++;
                    }
                }
                free(raw_pts);
            }
        }
    }

    /* All-NaN case must keep FLT_MAX / -FLT_MAX matching scalar. */
    {
        float nan_pts[9] = {NAN, NAN, NAN, NAN, NAN, NAN, NAN, NAN, NAN};
        float rmin[3], rmax[3], gmin[3], gmax[3];
        kn_aabb_bounds_pts_scalar(rmin, rmax, nan_pts, 12u, 3u);
        kn_aabb_bounds_pts(gmin, gmax, nan_pts, 12u, 3u);
        if (memcmp(rmin, gmin, sizeof(rmin)) != 0 || memcmp(rmax, gmax, sizeof(rmax)) != 0) {
            fprintf(stderr, "FAIL aabb_bounds all-NaN\n");
            errors++;
        }
    }

    /* Random larger batch (count=1027). */
    {
        const size_t n = 1027u;
        float *pts = (float *)malloc(n * 3u * sizeof(float));
        if (!pts) { *out_errors += 1; return 1; }
        for (size_t i = 0; i < n * 3u; i++) pts[i] = rng_f32(-1e4f, 1e4f);
        pts[13] = NAN; pts[777] = NAN;
        float rmin[3], rmax[3], gmin[3], gmax[3];
        kn_aabb_bounds_pts_scalar(rmin, rmax, pts, 12u, n);
        kn_aabb_bounds_pts(gmin, gmax, pts, 12u, n);
        if (memcmp(rmin, gmin, sizeof(rmin)) != 0 || memcmp(rmax, gmax, sizeof(rmax)) != 0) {
            fprintf(stderr, "FAIL aabb_bounds large n=%zu\n", n);
            errors++;
        }
        free(pts);
    }

    printf("aabb_bounds_pts:  backend=%s max_abs_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_err, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_normalize_batch(int *out_errors, float *out_max_err) {
    int errors = 0;
    float max_err = 0.0f;
    const uint32_t SENT_U32 = 0xCAFEBABEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    for (size_t n = 0; n <= 17; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t nf = n * 3u;
            const size_t alloc = nf + 4u;
            float *raw_in = (float *)malloc(alloc * sizeof(float));
            float *raw_ref = (float *)malloc(alloc * sizeof(float));
            float *raw_got = (float *)malloc(alloc * sizeof(float));
            float *raw_ip = (float *)malloc(alloc * sizeof(float));
            if (!raw_in || !raw_ref || !raw_got || !raw_ip) {
                free(raw_in); free(raw_ref); free(raw_got); free(raw_ip);
                *out_errors += 1;
                return 1;
            }
            for (size_t i = 0; i < alloc; i++) {
                raw_in[i] = sent; raw_ref[i] = sent;
                raw_got[i] = sent; raw_ip[i] = sent;
            }
            float *in_p = raw_in + off;
            float *ref_p = raw_ref + off;
            float *got_p = raw_got + off;
            float *ip_p = raw_ip + off;
            for (size_t i = 0; i < n; i++) {
                if (i == 0) {
                    in_p[i * 3 + 0] = 0.0f; in_p[i * 3 + 1] = 0.0f; in_p[i * 3 + 2] = 0.0f;
                } else if (i == 3) {
                    in_p[i * 3 + 0] = 1e-30f; in_p[i * 3 + 1] = 0.0f; in_p[i * 3 + 2] = 0.0f;
                } else if (i == 5) {
                    in_p[i * 3 + 0] = NAN; in_p[i * 3 + 1] = 1.0f; in_p[i * 3 + 2] = 2.0f;
                } else {
                    in_p[i * 3 + 0] = rng_f32(-100.0f, 100.0f);
                    in_p[i * 3 + 1] = rng_f32(-100.0f, 100.0f);
                    in_p[i * 3 + 2] = rng_f32(-100.0f, 100.0f);
                }
                ip_p[i * 3 + 0] = in_p[i * 3 + 0];
                ip_p[i * 3 + 1] = in_p[i * 3 + 1];
                ip_p[i * 3 + 2] = in_p[i * 3 + 2];
            }
            kn_vec3_normalize_batch_scalar(ref_p, in_p, n);
            kn_vec3_normalize_batch(got_p, in_p, n);
            kn_vec3_normalize_batch(ip_p, ip_p, n);

            for (size_t i = 0; i < nf; i++) {
                if (isnan(ref_p[i]) && isnan(got_p[i]) && isnan(ip_p[i])) continue;
                float e = fabsf(got_p[i] - ref_p[i]);
                if (e > max_err) max_err = e;
                if (e > 1e-6f || got_p[i] != ip_p[i]) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_norm n=%zu off=%d i=%zu ref=%g got=%g ip=%g e=%g\n",
                                n, off, i, ref_p[i], got_p[i], ip_p[i], e);
                    }
                    errors++;
                }
            }
            if (off == 1) {
                if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + nf], &sent, 4) != 0 ||
                    memcmp(&raw_ip[0], &sent, 4) != 0 || memcmp(&raw_ip[1 + nf], &sent, 4) != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_norm sentinel n=%zu\n", n);
                    }
                    errors++;
                }
            }
            free(raw_in); free(raw_ref); free(raw_got); free(raw_ip);
        }
    }

    printf("vec3_norm_batch:  backend=%s max_abs_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_err, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static int test_mat4_mul_batch(int *out_errors, float *out_max_err) {
    int errors = 0;
    float max_err = 0.0f;
    float max_rel = 0.0f;
    const uint32_t SENT_U32 = 0xBADC0DE0u;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    for (int bcast = 0; bcast <= 1; bcast++) {
        for (size_t n = 0; n <= 17; n++) {
            for (int off = 0; off <= 1; off++) {
                const size_t na = (bcast ? 1u : (n ? n : 1u)) * 16u;
                const size_t nb = n * 16u;
                const size_t a_alloc = na + 4u;
                const size_t b_alloc = nb + 4u;
                float *raw_a = (float *)malloc(a_alloc * sizeof(float));
                float *raw_b = (float *)malloc(b_alloc * sizeof(float));
                float *raw_ref = (float *)malloc(b_alloc * sizeof(float));
                float *raw_got = (float *)malloc(b_alloc * sizeof(float));
                float *raw_ab = (float *)malloc(b_alloc * sizeof(float));
                float *raw_aa = (float *)malloc(a_alloc * sizeof(float));
                if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_ab || !raw_aa) {
                    free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_ab); free(raw_aa);
                    *out_errors += 1;
                    return 1;
                }
                for (size_t i = 0; i < a_alloc; i++) { raw_a[i] = sent; raw_aa[i] = sent; }
                for (size_t i = 0; i < b_alloc; i++) {
                    raw_b[i] = sent; raw_ref[i] = sent; raw_got[i] = sent; raw_ab[i] = sent;
                }
                float *pa = raw_a + off, *pb = raw_b + off;
                float *pref = raw_ref + off, *pgot = raw_got + off;
                float *pab = raw_ab + off, *paa = raw_aa + off;
                for (size_t i = 0; i < na; i++) { pa[i] = rng_f32(-4.0f, 4.0f); paa[i] = pa[i]; }
                for (size_t i = 0; i < nb; i++) { pb[i] = rng_f32(-4.0f, 4.0f); pab[i] = pb[i]; }

                kn_mat4_mul_batch_scalar(pref, pa, pb, n, bcast);
                kn_mat4_mul_batch(pgot, pa, pb, n, bcast);
                kn_mat4_mul_batch(pab, pa, pab, n, bcast);
                if (!bcast) kn_mat4_mul_batch(paa, paa, pb, n, 0);

                for (size_t i = 0; i < nb; i++) {
                    const size_t m = i >> 4;
                    const size_t rem = i & 15u;
                    const size_t row = rem >> 2;
                    const size_t col = rem & 3u;
                    const float *ma = bcast ? pa : (pa + m * 16u);
                    const float *mb = pb + m * 16u;
                    const float tsum = fabsf(ma[row * 4 + 0] * mb[col]) +
                                       fabsf(ma[row * 4 + 1] * mb[4 + col]) +
                                       fabsf(ma[row * 4 + 2] * mb[8 + col]) +
                                       fabsf(ma[row * 4 + 3] * mb[12 + col]);
                    const float e = fabsf(pgot[i] - pref[i]);
                    const float rel = e / fmaxf(1.0f, tsum);
                    if (e > max_err) max_err = e;
                    if (rel > max_rel) max_rel = rel;
                    if (rel > 1e-5f || pgot[i] != pab[i] || (!bcast && pgot[i] != paa[i])) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL mat4_mul bcast=%d n=%zu off=%d i=%zu ref=%g got=%g ab=%g rel=%g\n",
                                    bcast, n, off, i, pref[i], pgot[i], pab[i], rel);
                        }
                        errors++;
                    }
                }
                if (off == 1) {
                    if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + nb], &sent, 4) != 0 ||
                        memcmp(&raw_ab[0], &sent, 4) != 0 || memcmp(&raw_ab[1 + nb], &sent, 4) != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL mat4_mul sentinel bcast=%d n=%zu\n", bcast, n);
                        }
                        errors++;
                    }
                }
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_ab); free(raw_aa);
            }
        }
    }

    printf("mat4_mul_batch:   backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_err, max_rel, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_cross_batch(int *out_errors, float *out_max_err) {
    int errors = 0;
    float max_err = 0.0f;
    float max_rel = 0.0f;
    const uint32_t SENT_U32 = 0xDEADC0DEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    static const size_t counts[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 15, 16, 17, 1027};
    for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
        const size_t n = counts[ci];
        for (int off = 0; off <= 1; off++) {
            const size_t nf = n * 3u;
            const size_t alloc = nf + 4u;
            float *raw_a = (float *)malloc(alloc * sizeof(float));
            float *raw_b = (float *)malloc(alloc * sizeof(float));
            float *raw_ref = (float *)malloc(alloc * sizeof(float));
            float *raw_got = (float *)malloc(alloc * sizeof(float));
            float *raw_oa = (float *)malloc(alloc * sizeof(float));
            float *raw_ob = (float *)malloc(alloc * sizeof(float));
            float *raw_aa = (float *)malloc(alloc * sizeof(float));
            if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_oa || !raw_ob || !raw_aa) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_oa); free(raw_ob); free(raw_aa);
                *out_errors += 1;
                return 1;
            }
            for (size_t i = 0; i < alloc; i++) {
                raw_a[i] = sent; raw_b[i] = sent; raw_ref[i] = sent; raw_got[i] = sent;
                raw_oa[i] = sent; raw_ob[i] = sent; raw_aa[i] = sent;
            }
            float *pa = raw_a + off, *pb = raw_b + off;
            float *pref = raw_ref + off, *pgot = raw_got + off;
            float *poa = raw_oa + off, *pob = raw_ob + off, *paa = raw_aa + off;
            for (size_t i = 0; i < n; i++) {
                if (i == 0) {
                    pa[0] = 1.0f; pa[1] = 0.0f; pa[2] = 0.0f;
                    pb[0] = 0.0f; pb[1] = 1.0f; pb[2] = 0.0f;
                } else if (i == 1) {
                    pa[i * 3 + 0] = 0.0f; pa[i * 3 + 1] = 0.0f; pa[i * 3 + 2] = 0.0f;
                    pb[i * 3 + 0] = 3.0f; pb[i * 3 + 1] = -4.0f; pb[i * 3 + 2] = 5.0f;
                } else if (i == 2) {
                    pa[i * 3 + 0] = 2.0f; pa[i * 3 + 1] = -3.0f; pa[i * 3 + 2] = 4.0f;
                    pb[i * 3 + 0] = -4.0f; pb[i * 3 + 1] = 6.0f; pb[i * 3 + 2] = -8.0f;
                } else if (i == 5) {
                    pa[i * 3 + 0] = NAN; pa[i * 3 + 1] = 1.0f; pa[i * 3 + 2] = 2.0f;
                    pb[i * 3 + 0] = 3.0f; pb[i * 3 + 1] = 4.0f; pb[i * 3 + 2] = 5.0f;
                } else {
                    pa[i * 3 + 0] = rng_f32(-50.0f, 50.0f);
                    pa[i * 3 + 1] = rng_f32(-50.0f, 50.0f);
                    pa[i * 3 + 2] = rng_f32(-50.0f, 50.0f);
                    pb[i * 3 + 0] = rng_f32(-50.0f, 50.0f);
                    pb[i * 3 + 1] = rng_f32(-50.0f, 50.0f);
                    pb[i * 3 + 2] = rng_f32(-50.0f, 50.0f);
                }
                poa[i * 3 + 0] = pa[i * 3 + 0]; poa[i * 3 + 1] = pa[i * 3 + 1]; poa[i * 3 + 2] = pa[i * 3 + 2];
                pob[i * 3 + 0] = pb[i * 3 + 0]; pob[i * 3 + 1] = pb[i * 3 + 1]; pob[i * 3 + 2] = pb[i * 3 + 2];
                paa[i * 3 + 0] = pa[i * 3 + 0]; paa[i * 3 + 1] = pa[i * 3 + 1]; paa[i * 3 + 2] = pa[i * 3 + 2];
            }

            kn_vec3_cross_batch_scalar(pref, pa, pb, n);
            kn_vec3_cross_batch(pgot, pa, pb, n);
            kn_vec3_cross_batch(poa, poa, pb, n);
            kn_vec3_cross_batch(pob, pa, pob, n);
            kn_vec3_cross_batch(paa, paa, paa, n);

            for (size_t i = 0; i < nf; i++) {
                if (isnan(pref[i]) && isnan(pgot[i]) && isnan(poa[i]) && isnan(pob[i])) continue;
                const size_t v = i / 3u;
                const size_t c = i % 3u;
                const float *av = pa + v * 3u;
                const float *bv = pb + v * 3u;
                float tsum = 0.0f;
                if (c == 0) tsum = fabsf(av[1] * bv[2]) + fabsf(av[2] * bv[1]);
                else if (c == 1) tsum = fabsf(av[2] * bv[0]) + fabsf(av[0] * bv[2]);
                else tsum = fabsf(av[0] * bv[1]) + fabsf(av[1] * bv[0]);
                const float e = fabsf(pgot[i] - pref[i]);
                const float rel = e / fmaxf(1.0f, tsum);
                if (e > max_err) max_err = e;
                if (rel > max_rel) max_rel = rel;
                const float tsum_aa = (c == 0) ? (2.0f * fabsf(av[1] * av[2]))
                                    : (c == 1) ? (2.0f * fabsf(av[2] * av[0]))
                                               : (2.0f * fabsf(av[0] * av[1]));
                const int aa_bad = !isnan(pa[i]) && (fabsf(paa[i]) / fmaxf(1.0f, tsum_aa) > 1e-6f);
                if (rel > 1e-6f || pgot[i] != poa[i] || pgot[i] != pob[i] || aa_bad) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_cross n=%zu off=%d i=%zu ref=%g got=%g oa=%g ob=%g aa=%g rel=%g\n",
                                n, off, i, pref[i], pgot[i], poa[i], pob[i], paa[i], rel);
                    }
                    errors++;
                }
            }
            if (off == 1) {
                if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + nf], &sent, 4) != 0 ||
                    memcmp(&raw_oa[0], &sent, 4) != 0 || memcmp(&raw_oa[1 + nf], &sent, 4) != 0 ||
                    memcmp(&raw_ob[0], &sent, 4) != 0 || memcmp(&raw_ob[1 + nf], &sent, 4) != 0 ||
                    memcmp(&raw_aa[0], &sent, 4) != 0 || memcmp(&raw_aa[1 + nf], &sent, 4) != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_cross sentinel n=%zu\n", n);
                    }
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
            free(raw_oa); free(raw_ob); free(raw_aa);
        }
    }

    printf("vec3_cross_batch: backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_err, max_rel, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static int test_mat4_transpose4(int *out_errors) {
    int errors = 0;
    const uint32_t SENT_U32 = 0xFEEDFACEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    /* Deterministic bit-exact check with unaligned +1 float offset and sentinels. */
    for (int off = 0; off <= 1; off++) {
        float raw_in[66], raw_ref[66], raw_got[66], raw_ip[66];
        for (int i = 0; i < 66; i++) {
            raw_in[i] = sent; raw_ref[i] = sent; raw_got[i] = sent; raw_ip[i] = sent;
        }
        float *in_p = raw_in + off, *ref_p = raw_ref + off, *got_p = raw_got + off, *ip_p = raw_ip + off;
        for (int i = 0; i < 64; i++) {
            in_p[i] = (float)(i + 1);
            ip_p[i] = in_p[i];
        }
        kn_mat4_transpose4_scalar(ref_p, in_p);
        kn_mat4_transpose4(got_p, in_p);
        kn_mat4_transpose4(ip_p, ip_p);
        if (memcmp(ref_p, got_p, 64 * sizeof(float)) != 0 ||
            memcmp(ref_p, ip_p, 64 * sizeof(float)) != 0) {
            fprintf(stderr, "FAIL mat4_transpose4 deterministic off=%d\n", off);
            errors++;
        }
        if (off == 1) {
            if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[65], &sent, 4) != 0 ||
                memcmp(&raw_ip[0], &sent, 4) != 0 || memcmp(&raw_ip[65], &sent, 4) != 0) {
                fprintf(stderr, "FAIL mat4_transpose4 sentinel off=%d\n", off);
                errors++;
            }
        }
    }

    /* Overlapping shift (+16 and -16 floats) and edge values (NaN, -0.0, Inf). */
    {
        float ov_ref[80], ov_got[80];
        for (int i = 0; i < 80; i++) {
            ov_ref[i] = rng_f32(-1000.0f, 1000.0f);
        }
        ov_ref[3] = -0.0f;
        ov_ref[19] = INFINITY;
        ov_ref[35] = -INFINITY;
        uint32_t nan_bits = 0x7fc01234u;
        memcpy(&ov_ref[51], &nan_bits, sizeof(float));
        memcpy(ov_got, ov_ref, sizeof(ov_ref));

        kn_mat4_transpose4_scalar(ov_ref + 16, ov_ref);
        kn_mat4_transpose4(ov_got + 16, ov_got);
        if (memcmp(ov_ref, ov_got, sizeof(ov_ref)) != 0) {
            fprintf(stderr, "FAIL mat4_transpose4 overlap +16\n");
            errors++;
        }
        kn_mat4_transpose4_scalar(ov_ref, ov_ref + 16);
        kn_mat4_transpose4(ov_got, ov_got + 16);
        if (memcmp(ov_ref, ov_got, sizeof(ov_ref)) != 0) {
            fprintf(stderr, "FAIL mat4_transpose4 overlap -16\n");
            errors++;
        }
    }

    /* Randomized 100,000 batches (exact bit parity). */
    const int batches = 100000;
    for (int b = 0; b < batches; b++) {
        float in_m[64], ref_m[64], got_m[64];
        for (int i = 0; i < 64; i++) in_m[i] = rng_f32(-100.0f, 100.0f);
        kn_mat4_transpose4_scalar(ref_m, in_m);
        kn_mat4_transpose4(got_m, in_m);
        if (memcmp(ref_m, got_m, sizeof(ref_m)) != 0) {
            if (errors < 8) fprintf(stderr, "FAIL mat4_transpose4 batch %d\n", b);
            errors++;
        }
    }

    printf("mat4_transpose4:  backend=%s batches=%d bit_exact_errors=%d\n",
           kn_client_asm_backend_name(), batches, errors);
    *out_errors += errors;
    return errors == 0 ? 0 : 1;
}

static void bench_w11_geom(void) {
    enum { NPTS = 8192, NVEC = 8192, NMAT = 1024 };
    float *pts = (float *)malloc((size_t)NPTS * 3u * sizeof(float));
    float *vecs = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *vout = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *ma = (float *)malloc((size_t)NMAT * 16u * sizeof(float));
    float *mb = (float *)malloc((size_t)NMAT * 16u * sizeof(float));
    float *mo = (float *)malloc((size_t)NMAT * 16u * sizeof(float));
    if (!pts || !vecs || !vout || !ma || !mb || !mo) {
        free(pts); free(vecs); free(vout); free(ma); free(mb); free(mo);
        return;
    }
    for (size_t i = 0; i < (size_t)NPTS * 3u; i++) pts[i] = rng_f32(-100.0f, 100.0f);
    for (size_t i = 0; i < (size_t)NVEC * 3u; i++) vecs[i] = rng_f32(-10.0f, 10.0f);
    for (size_t i = 0; i < (size_t)NMAT * 16u; i++) {
        ma[i] = rng_f32(-2.0f, 2.0f);
        mb[i] = rng_f32(-2.0f, 2.0f);
    }

    volatile float sink = 0.0f;
    float mn[3], mx[3];
    const int p_iters = 5000;
    for (int i = 0; i < 100; i++) {
        kn_aabb_bounds_pts_scalar(mn, mx, pts, 12u, NPTS);
        kn_aabb_bounds_pts(mn, mx, pts, 12u, NPTS);
    }
    double t0 = now_ns();
    for (int i = 0; i < p_iters; i++) {
        kn_aabb_bounds_pts_scalar(mn, mx, pts, 12u, NPTS);
        sink += mn[0] + mx[2];
    }
    double t1 = now_ns();
    for (int i = 0; i < p_iters; i++) {
        kn_aabb_bounds_pts(mn, mx, pts, 12u, NPTS);
        sink += mn[0] + mx[2];
    }
    double t2 = now_ns();
    printf("bench aabb_bounds_pts:    scalar=%.3f ns/pt simd=%.3f ns/pt speedup=%.2fx sink=%g\n",
           (t1 - t0) / ((double)p_iters * NPTS), (t2 - t1) / ((double)p_iters * NPTS),
           (t1 - t0) / (t2 - t1), (double)sink);

    const int v_iters = 2000;
    for (int i = 0; i < 100; i++) {
        kn_vec3_normalize_batch_scalar(vout, vecs, NVEC);
        kn_vec3_normalize_batch(vout, vecs, NVEC);
    }
    t0 = now_ns();
    for (int i = 0; i < v_iters; i++) {
        kn_vec3_normalize_batch_scalar(vout, vecs, NVEC);
        sink += vout[i & 15];
    }
    t1 = now_ns();
    for (int i = 0; i < v_iters; i++) {
        kn_vec3_normalize_batch(vout, vecs, NVEC);
        sink += vout[i & 15];
    }
    t2 = now_ns();
    printf("bench vec3_norm_batch:    scalar=%.3f ns/vec simd=%.3f ns/vec speedup=%.2fx sink=%g\n",
           (t1 - t0) / ((double)v_iters * NVEC), (t2 - t1) / ((double)v_iters * NVEC),
           (t1 - t0) / (t2 - t1), (double)sink);

    const int m_iters = 5000;
    for (int bcast = 0; bcast <= 1; bcast++) {
        for (int i = 0; i < 100; i++) {
            kn_mat4_mul_batch_scalar(mo, ma, mb, NMAT, bcast);
            kn_mat4_mul_batch(mo, ma, mb, NMAT, bcast);
        }
        t0 = now_ns();
        for (int i = 0; i < m_iters; i++) {
            kn_mat4_mul_batch_scalar(mo, ma, mb, NMAT, bcast);
            sink += mo[i & 15];
        }
        t1 = now_ns();
        for (int i = 0; i < m_iters; i++) {
            kn_mat4_mul_batch(mo, ma, mb, NMAT, bcast);
            sink += mo[i & 15];
        }
        t2 = now_ns();
        printf("bench mat4_mul_batch[%d]:  scalar=%.3f ns/mat simd=%.3f ns/mat speedup=%.2fx sink=%g\n",
               bcast, (t1 - t0) / ((double)m_iters * NMAT), (t2 - t1) / ((double)m_iters * NMAT),
               (t1 - t0) / (t2 - t1), (double)sink);
    }

    free(pts); free(vecs); free(vout); free(ma); free(mb); free(mo);
}

static void bench_w12_geom(void) {
    enum { NVEC = 8192 };
    float *va = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *vb = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *vo = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    if (va && vb && vo) {
        for (size_t i = 0; i < (size_t)NVEC * 3u; i++) {
            va[i] = rng_f32(-10.0f, 10.0f);
            vb[i] = rng_f32(-10.0f, 10.0f);
        }
        volatile float sink = 0.0f;
        const int v_iters = 2000;
        for (int i = 0; i < 100; i++) {
            kn_vec3_cross_batch_scalar(vo, va, vb, NVEC);
            kn_vec3_cross_batch(vo, va, vb, NVEC);
        }
        double t0 = now_ns();
        for (int i = 0; i < v_iters; i++) {
            kn_vec3_cross_batch_scalar(vo, va, vb, NVEC);
            sink += vo[i & 15];
        }
        double t1 = now_ns();
        for (int i = 0; i < v_iters; i++) {
            kn_vec3_cross_batch(vo, va, vb, NVEC);
            sink += vo[i & 15];
        }
        double t2 = now_ns();
        printf("bench vec3_cross_batch:   scalar=%.3f ns/vec simd=%.3f ns/vec speedup=%.2fx sink=%g\n",
               (t1 - t0) / ((double)v_iters * NVEC), (t2 - t1) / ((double)v_iters * NVEC),
               (t1 - t0) / (t2 - t1), (double)sink);
    }
    free(va); free(vb); free(vo);

    float in_m[64], out_m[64];
    for (int i = 0; i < 64; i++) in_m[i] = rng_f32(-10.0f, 10.0f);
    volatile float msink = 0.0f;
    const int m_iters = 500000;
    for (int i = 0; i < 10000; i++) {
        kn_mat4_transpose4_scalar(out_m, in_m);
        kn_mat4_transpose4(out_m, in_m);
    }
    double m0 = now_ns();
    for (int i = 0; i < m_iters; i++) {
        kn_mat4_transpose4_scalar(out_m, in_m);
        msink += out_m[i & 63];
    }
    double m1 = now_ns();
    for (int i = 0; i < m_iters; i++) {
        kn_mat4_transpose4(out_m, in_m);
        msink += out_m[i & 63];
    }
    double m2 = now_ns();
    printf("bench mat4_transpose4:    scalar=%.2f ns/call (%.2f ns/mat) simd=%.2f ns/call (%.2f ns/mat) speedup=%.2fx sink=%g\n",
           (m1 - m0) / (double)m_iters, (m1 - m0) / ((double)m_iters * 4.0),
           (m2 - m1) / (double)m_iters, (m2 - m1) / ((double)m_iters * 4.0),
           (m1 - m0) / (m2 - m1), (double)msink);
}

static void gltf_ref_trs_euler(float m[16], const float t[3], const float q[4], const float s[3]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float m11 = 1.0f - 2.0f * (y * y + z * z);
    const float m12 = 2.0f * (x * y - w * z);
    const float m13 = 2.0f * (x * z + w * y);
    const float m22 = 1.0f - 2.0f * (x * x + z * z);
    const float m23 = 2.0f * (y * z - w * x);
    const float m32 = 2.0f * (y * z + w * x);
    const float m33 = 1.0f - 2.0f * (x * x + y * y);
    const float ey = asinf(m13 < -1.0f ? -1.0f : (m13 > 1.0f ? 1.0f : m13));
    float ex, ez;
    if (fabsf(m13) < 0.9999999f) {
        ex = atan2f(-m23, m33);
        ez = atan2f(-m12, m11);
    } else {
        ex = atan2f(m32, m22);
        ez = 0.0f;
    }
    const float cx = cosf(ex), sx = sinf(ex);
    const float cy = cosf(ey), sy = sinf(ey);
    const float cz = cosf(ez), sz = sinf(ez);
    const float r[9] = {
        cy * cz, -cy * sz, sy,
        cx * sz + sx * sy * cz, cx * cz - sx * sy * sz, -sx * cy,
        sx * sz - cx * sy * cz, sx * cz + cx * sy * sz, cx * cy,
    };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m[i * 4 + j] = r[i * 3 + j] * s[j];
    }
    m[3] = t[0]; m[7] = t[1]; m[11] = t[2];
    m[12] = m[13] = m[14] = 0.0f; m[15] = 1.0f;
}

static int test_mat4_trs_batch(int *out_errors, float *out_max_err) {
    int errors = 0;
    float max_err = 0.0f;
    float max_euler_err = 0.0f;
    const uint32_t SENT_U32 = 0xFEEDFACEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    static const size_t counts[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 257
    };
    const size_t ncounts = sizeof(counts) / sizeof(counts[0]);

    for (size_t ci = 0; ci < ncounts; ci++) {
        const size_t n = counts[ci];
        for (int off = 0; off <= 1; off++) {
            const size_t nt = n * 3u;
            const size_t nq = n * 4u;
            const size_t nm = n * 16u;
            float *raw_t = (float *)malloc((nt + 2u) * sizeof(float));
            float *raw_q = (float *)malloc((nq + 2u) * sizeof(float));
            float *raw_s = (float *)malloc((nt + 2u) * sizeof(float));
            float *raw_ref = (float *)malloc((nm + 2u) * sizeof(float));
            float *raw_got = (float *)malloc((nm + 2u) * sizeof(float));
            if (!raw_t || !raw_q || !raw_s || !raw_ref || !raw_got) {
                free(raw_t); free(raw_q); free(raw_s); free(raw_ref); free(raw_got);
                errors++;
                continue;
            }
            raw_t[0] = raw_t[1 + nt] = sent;
            raw_q[0] = raw_q[1 + nq] = sent;
            raw_s[0] = raw_s[1 + nt] = sent;
            raw_ref[0] = raw_ref[1 + nm] = sent;
            raw_got[0] = raw_got[1 + nm] = sent;
            float *tp = raw_t + off;
            float *qp = raw_q + off;
            float *sp = raw_s + off;
            float *rp = raw_ref + off;
            float *gp = raw_got + off;

            for (size_t i = 0; i < n; i++) {
                tp[i * 3u + 0] = rng_f32(-50.0f, 50.0f);
                tp[i * 3u + 1] = rng_f32(-50.0f, 50.0f);
                tp[i * 3u + 2] = rng_f32(-50.0f, 50.0f);
                float qx = rng_f32(-1.0f, 1.0f);
                float qy = rng_f32(-1.0f, 1.0f);
                float qz = rng_f32(-1.0f, 1.0f);
                float qw = rng_f32(-1.0f, 1.0f);
                if (i == 0) {
                    /* Identity quaternion. */
                    qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = 1.0f;
                } else if (i == 1) {
                    /* Negated identity quaternion. */
                    qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = -1.0f;
                } else if (i == 2) {
                    /* Non-unit quaternion. */
                    qx = 1.2f; qy = -0.8f; qz = 0.5f; qw = 2.3f;
                } else if (i == 3) {
                    /* Zero quaternion. */
                    qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = 0.0f;
                } else if ((i % 7u) == 0u) {
                    /* Normalized random quaternion, cross-checked against gltf.c Euler path. */
                    float l = sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
                    if (l > 0.0f) { qx /= l; qy /= l; qz /= l; qw /= l; }
                    else { qx = qy = qz = 0.0f; qw = 1.0f; }
                } else if ((i % 5u) == 0u) {
                    /* Negative-sign normalized quaternion. */
                    float l = sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
                    if (l > 0.0f) { qx = -qx / l; qy = -qy / l; qz = -qz / l; qw = -qw / l; }
                }
                qp[i * 4u + 0] = qx;
                qp[i * 4u + 1] = qy;
                qp[i * 4u + 2] = qz;
                qp[i * 4u + 3] = qw;

                sp[i * 3u + 0] = rng_f32(-4.0f, 4.0f);
                sp[i * 3u + 1] = rng_f32(-4.0f, 4.0f);
                sp[i * 3u + 2] = rng_f32(-4.0f, 4.0f);
                if (i == 1) {
                    /* Zero scale on all axes. */
                    sp[i * 3u + 0] = sp[i * 3u + 1] = sp[i * 3u + 2] = 0.0f;
                } else if (i == 2) {
                    /* Mixed zero and negative scales. */
                    sp[i * 3u + 0] = -2.5f; sp[i * 3u + 1] = 0.0f; sp[i * 3u + 2] = -0.5f;
                }
            }

            if (off == 0 && n == 19) {
                /* Inject NaN into one quaternion component to verify exact NaN parity. */
                uint32_t nan_bits = 0x7fc00123u;
                memcpy(&qp[11u * 4u + 2], &nan_bits, sizeof(float));
            }

            kn_mat4_trs_batch_scalar(rp, tp, qp, sp, n);
            kn_mat4_trs_batch(gp, tp, qp, sp, n);

            for (size_t i = 0; i < nm; i++) {
                const int rn = isnan(rp[i]);
                const int gn = isnan(gp[i]);
                if (rn || gn) {
                    if (rn != gn) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL mat4_trs NaN n=%zu off=%d i=%zu ref=%g got=%g\n",
                                    n, off, i, rp[i], gp[i]);
                        }
                        errors++;
                    }
                    continue;
                }
                const float err = fabsf(rp[i] - gp[i]);
                if (err > max_err) max_err = err;
                if (err != 0.0f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL mat4_trs n=%zu off=%d i=%zu ref=%.9g got=%.9g err=%g\n",
                                n, off, i, rp[i], gp[i], err);
                    }
                    errors++;
                }
            }

            /* Cross-check normalized quaternions against gltf.c Euler XYZ formula. */
            if (off == 0 && n == 257) {
                for (size_t i = 0; i < n; i++) {
                    const float *q = qp + i * 4u;
                    const float len2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
                    if (fabsf(len2 - 1.0f) > 1e-4f) continue;
                    float em[16];
                    gltf_ref_trs_euler(em, tp + i * 3u, q, sp + i * 3u);
                    for (int k = 0; k < 16; k++) {
                        const float e = fabsf(gp[i * 16u + (size_t)k] - em[k]);
                        if (e > max_euler_err) max_euler_err = e;
                        if (e > 5e-5f) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL mat4_trs euler parity i=%zu k=%d got=%g euler=%g err=%g\n",
                                        i, k, gp[i * 16u + (size_t)k], em[k], e);
                            }
                            errors++;
                        }
                    }
                }
            }

            if (off == 1) {
                if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + nm], &sent, 4) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL mat4_trs sentinel n=%zu\n", n);
                    errors++;
                }
            }

            free(raw_t); free(raw_q); free(raw_s); free(raw_ref); free(raw_got);
        }
    }

    /* Verify q and -q produce identical matrices, plus count==1 aliasing. */
    {
        float t[3] = {3.0f, -4.5f, 9.25f};
        float q_pos[4] = {0.2f, -0.4f, 0.6f, 0.663325f};
        float q_neg[4] = {-q_pos[0], -q_pos[1], -q_pos[2], -q_pos[3]};
        float s[3] = {1.5f, -2.0f, 0.75f};
        float m_pos[16], m_neg[16];
        kn_mat4_trs_batch(m_pos, t, q_pos, s, 1u);
        kn_mat4_trs_batch(m_neg, t, q_neg, s, 1u);
        for (int k = 0; k < 16; k++) {
            const float e = fabsf(m_pos[k] - m_neg[k]);
            if (e > 1e-6f) {
                fprintf(stderr, "FAIL mat4_trs neg-quat k=%d pos=%g neg=%g\n", k, m_pos[k], m_neg[k]);
                errors++;
            }
        }

        float alias_t[16], alias_q[16], alias_s[16];
        memcpy(alias_t, t, sizeof(t));
        memcpy(alias_q, q_pos, sizeof(q_pos));
        memcpy(alias_s, s, sizeof(s));
        kn_mat4_trs_batch(alias_t, alias_t, q_pos, s, 1u);
        kn_mat4_trs_batch(alias_q, t, alias_q, s, 1u);
        kn_mat4_trs_batch(alias_s, t, q_pos, alias_s, 1u);
        if (memcmp(m_pos, alias_t, sizeof(m_pos)) != 0 ||
            memcmp(m_pos, alias_q, sizeof(m_pos)) != 0 ||
            memcmp(m_pos, alias_s, sizeof(m_pos)) != 0) {
            fprintf(stderr, "FAIL mat4_trs count=1 aliasing\n");
            errors++;
        }
    }

    printf("mat4_trs_batch:   backend=%s max_abs_err=%g euler_max_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_err, max_euler_err, errors);
    *out_errors += errors;
    *out_max_err = max_err;
    return errors == 0 ? 0 : 1;
}

static int test_aabb_merge_batch(int *out_errors) {
    int errors = 0;
    const uint32_t SENT_U32 = 0xFEEDFACEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    static const size_t counts[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 1027
    };
    static const size_t strides[] = {24u, 32u, 40u, 64u};
    const size_t ncounts = sizeof(counts) / sizeof(counts[0]);
    const size_t nstrides = sizeof(strides) / sizeof(strides[0]);

    for (size_t si = 0; si < nstrides; si++) {
        const size_t stride = strides[si];
        const size_t sf = stride / sizeof(float);
        for (size_t ci = 0; ci < ncounts; ci++) {
            const size_t n = counts[ci];
            for (int off = 0; off <= 1; off++) {
                const size_t nf = n * sf;
                float *raw = (float *)malloc((nf + 2u) * sizeof(float));
                if (!raw) { errors++; continue; }
                for (size_t i = 0; i < nf + 2u; i++) raw[i] = sent;
                float *bp = raw + off;
                for (size_t i = 0; i < n; i++) {
                    float *b = bp + i * sf;
                    b[0] = rng_f32(-500.0f, 500.0f);
                    b[1] = rng_f32(-500.0f, 500.0f);
                    b[2] = rng_f32(-500.0f, 500.0f);
                    b[3] = b[0] + rng_f32(0.0f, 50.0f);
                    b[4] = b[1] + rng_f32(0.0f, 50.0f);
                    b[5] = b[2] + rng_f32(0.0f, 50.0f);
                }

                float raw_rmin[5], raw_rmax[5], raw_gmin[5], raw_gmax[5];
                for (int k = 0; k < 5; k++) {
                    raw_rmin[k] = raw_rmax[k] = raw_gmin[k] = raw_gmax[k] = sent;
                }
                kn_aabb_merge_batch_scalar(raw_rmin + off, raw_rmax + off, bp, stride, n);
                kn_aabb_merge_batch(raw_gmin + off, raw_gmax + off, bp, stride, n);

                if (memcmp(raw_rmin + off, raw_gmin + off, 3 * sizeof(float)) != 0 ||
                    memcmp(raw_rmax + off, raw_gmax + off, 3 * sizeof(float)) != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL aabb_merge stride=%zu n=%zu off=%d min=(%g,%g,%g vs %g,%g,%g) max=(%g,%g,%g vs %g,%g,%g)\n",
                                stride, n, off,
                                raw_rmin[off + 0], raw_rmin[off + 1], raw_rmin[off + 2],
                                raw_gmin[off + 0], raw_gmin[off + 1], raw_gmin[off + 2],
                                raw_rmax[off + 0], raw_rmax[off + 1], raw_rmax[off + 2],
                                raw_gmax[off + 0], raw_gmax[off + 1], raw_gmax[off + 2]);
                    }
                    errors++;
                }
                if (off == 1) {
                    if (memcmp(&raw_gmin[0], &sent, 4) != 0 || memcmp(&raw_gmin[4], &sent, 4) != 0 ||
                        memcmp(&raw_gmax[0], &sent, 4) != 0 || memcmp(&raw_gmax[4], &sent, 4) != 0) {
                        if (errors < 8) fprintf(stderr, "FAIL aabb_merge sentinel stride=%zu n=%zu\n", stride, n);
                        errors++;
                    }
                }
                free(raw);
            }
        }
    }

    /* Empty (count=0) exact FLT_MAX / -FLT_MAX check. */
    {
        float mn[3] = {0}, mx[3] = {0};
        kn_aabb_merge_batch(mn, mx, NULL, 24u, 0u);
        if (mn[0] != FLT_MAX || mn[1] != FLT_MAX || mn[2] != FLT_MAX ||
            mx[0] != -FLT_MAX || mx[1] != -FLT_MAX || mx[2] != -FLT_MAX) {
            fprintf(stderr, "FAIL aabb_merge empty\n");
            errors++;
        }
    }

    /* All-NaN boxes (counts 1..11) must return FLT_MAX / -FLT_MAX. */
    {
        uint32_t nan_bits = 0x7fc00001u;
        float nan_f;
        memcpy(&nan_f, &nan_bits, sizeof(nan_f));
        float boxes[11 * 6];
        for (int i = 0; i < 11 * 6; i++) boxes[i] = nan_f;
        for (size_t n = 1; n <= 11; n++) {
            float rmin[3], rmax[3], gmin[3], gmax[3];
            kn_aabb_merge_batch_scalar(rmin, rmax, boxes, 24u, n);
            kn_aabb_merge_batch(gmin, gmax, boxes, 24u, n);
            if (memcmp(rmin, gmin, sizeof(rmin)) != 0 || memcmp(rmax, gmax, sizeof(rmax)) != 0 ||
                gmin[0] != FLT_MAX || gmin[1] != FLT_MAX || gmin[2] != FLT_MAX ||
                gmax[0] != -FLT_MAX || gmax[1] != -FLT_MAX || gmax[2] != -FLT_MAX) {
                fprintf(stderr, "FAIL aabb_merge all-NaN n=%zu\n", n);
                errors++;
            }
        }
    }

    /* Mixed NaN lanes, -0.0, +/-Inf, and inverted boxes across all phase positions. */
    {
        uint32_t nan_bits = 0x7fc0abcdu;
        float nan_f;
        memcpy(&nan_f, &nan_bits, sizeof(nan_f));
        for (int pos = 0; pos < 11 * 6; pos++) {
            float boxes[11 * 6];
            for (int i = 0; i < 11 * 6; i++) boxes[i] = rng_f32(-100.0f, 100.0f);
            boxes[pos] = nan_f;
            if (pos == 0) boxes[1] = -0.0f;
            if (pos == 1) boxes[2] = INFINITY;
            if (pos == 2) boxes[3] = -INFINITY;
            float rmin[3], rmax[3], gmin[3], gmax[3];
            kn_aabb_merge_batch_scalar(rmin, rmax, boxes, 24u, 11u);
            kn_aabb_merge_batch(gmin, gmax, boxes, 24u, 11u);
            if (memcmp(rmin, gmin, sizeof(rmin)) != 0 || memcmp(rmax, gmax, sizeof(rmax)) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL aabb_merge mixed-NaN pos=%d\n", pos);
                errors++;
            }
        }
    }

    printf("aabb_merge_batch: backend=%s bit_exact_errors=%d\n",
           kn_client_asm_backend_name(), errors);
    *out_errors += errors;
    return errors == 0 ? 0 : 1;
}

static void bench_w13_trs_aabb(void) {
    enum { NTRS = 1024, NBOX = 4096 };
    float *ts = (float *)malloc((size_t)NTRS * 3u * sizeof(float));
    float *qs = (float *)malloc((size_t)NTRS * 4u * sizeof(float));
    float *ss = (float *)malloc((size_t)NTRS * 3u * sizeof(float));
    float *mo = (float *)malloc((size_t)NTRS * 16u * sizeof(float));
    if (ts && qs && ss && mo) {
        for (size_t i = 0; i < (size_t)NTRS; i++) {
            ts[i * 3u + 0] = rng_f32(-10.0f, 10.0f);
            ts[i * 3u + 1] = rng_f32(-10.0f, 10.0f);
            ts[i * 3u + 2] = rng_f32(-10.0f, 10.0f);
            float x = rng_f32(-1.0f, 1.0f), y = rng_f32(-1.0f, 1.0f);
            float z = rng_f32(-1.0f, 1.0f), w = rng_f32(-1.0f, 1.0f);
            float l = sqrtf(x * x + y * y + z * z + w * w);
            if (l > 0.0f) { x /= l; y /= l; z /= l; w /= l; }
            qs[i * 4u + 0] = x; qs[i * 4u + 1] = y; qs[i * 4u + 2] = z; qs[i * 4u + 3] = w;
            ss[i * 3u + 0] = rng_f32(0.1f, 3.0f);
            ss[i * 3u + 1] = rng_f32(0.1f, 3.0f);
            ss[i * 3u + 2] = rng_f32(0.1f, 3.0f);
        }
        volatile float sink = 0.0f;
        const int iters = 5000;
        for (int i = 0; i < 100; i++) {
            kn_mat4_trs_batch_scalar(mo, ts, qs, ss, NTRS);
            kn_mat4_trs_batch(mo, ts, qs, ss, NTRS);
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_mat4_trs_batch_scalar(mo, ts, qs, ss, NTRS);
            sink += mo[i & 15];
        }
        double t1 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_mat4_trs_batch(mo, ts, qs, ss, NTRS);
            sink += mo[i & 15];
        }
        double t2 = now_ns();
        printf("bench mat4_trs_batch:     scalar=%.3f ns/mat simd=%.3f ns/mat speedup=%.2fx sink=%g\n",
               (t1 - t0) / ((double)iters * NTRS), (t2 - t1) / ((double)iters * NTRS),
               (t1 - t0) / (t2 - t1), (double)sink);
    }
    free(ts); free(qs); free(ss); free(mo);

    float *boxes = (float *)malloc((size_t)NBOX * 6u * sizeof(float));
    if (boxes) {
        for (size_t i = 0; i < (size_t)NBOX; i++) {
            boxes[i * 6u + 0] = rng_f32(-100.0f, 100.0f);
            boxes[i * 6u + 1] = rng_f32(-100.0f, 100.0f);
            boxes[i * 6u + 2] = rng_f32(-100.0f, 100.0f);
            boxes[i * 6u + 3] = boxes[i * 6u + 0] + rng_f32(0.0f, 10.0f);
            boxes[i * 6u + 4] = boxes[i * 6u + 1] + rng_f32(0.0f, 10.0f);
            boxes[i * 6u + 5] = boxes[i * 6u + 2] + rng_f32(0.0f, 10.0f);
        }
        float mn[3], mx[3];
        volatile float sink = 0.0f;
        const int iters = 10000;
        for (int i = 0; i < 100; i++) {
            kn_aabb_merge_batch_scalar(mn, mx, boxes, 24u, NBOX);
            kn_aabb_merge_batch(mn, mx, boxes, 24u, NBOX);
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_aabb_merge_batch_scalar(mn, mx, boxes, 24u, NBOX);
            sink += mn[0] + mx[2];
        }
        double t1 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_aabb_merge_batch(mn, mx, boxes, 24u, NBOX);
            sink += mn[0] + mx[2];
        }
        double t2 = now_ns();
        printf("bench aabb_merge_batch:   scalar=%.3f ns/box simd=%.3f ns/box speedup=%.2fx sink=%g\n",
               (t1 - t0) / ((double)iters * NBOX), (t2 - t1) / ((double)iters * NBOX),
               (t1 - t0) / (t2 - t1), (double)sink);
    }
    free(boxes);
}

static int test_vec4_dot_batch(int *out_errors, float *out_max_rel) {
    int errors = 0;
    float max_abs = 0.0f;
    float max_rel = 0.0f;
    const uint32_t SENT_U32 = 0xFEEDFACEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    static const size_t counts[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 1027
    };
    const size_t ncounts = sizeof(counts) / sizeof(counts[0]);

    for (int bcast = 0; bcast <= 1; bcast++) {
        for (size_t ci = 0; ci < ncounts; ci++) {
            const size_t n = counts[ci];
            for (int off = 0; off <= 1; off++) {
                const size_t na = n * 4u;
                const size_t nb = (bcast ? 1u : (n ? n : 1u)) * 4u;
                float *raw_a = (float *)malloc((na + 2u) * sizeof(float));
                float *raw_b = (float *)malloc((nb + 2u) * sizeof(float));
                float *raw_ref = (float *)malloc((n + 2u) * sizeof(float));
                float *raw_got = (float *)malloc((n + 2u) * sizeof(float));
                float *raw_oa = (float *)malloc((na + 2u) * sizeof(float));
                float *raw_ob = (float *)malloc((nb + 2u) * sizeof(float));
                if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_oa || !raw_ob) {
                    free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                    free(raw_oa); free(raw_ob);
                    errors++;
                    continue;
                }
                raw_a[0] = raw_a[1 + na] = sent;
                raw_b[0] = raw_b[1 + nb] = sent;
                raw_ref[0] = raw_ref[1 + n] = sent;
                raw_got[0] = raw_got[1 + n] = sent;
                raw_oa[0] = raw_oa[1 + na] = sent;
                raw_ob[0] = raw_ob[1 + nb] = sent;
                float *pa = raw_a + off;
                float *pb = raw_b + off;
                float *pref = raw_ref + off;
                float *pgot = raw_got + off;
                float *poa = raw_oa + off;
                float *pob = raw_ob + off;

                for (size_t i = 0; i < na; i++) {
                    pa[i] = rng_f32(-50.0f, 50.0f);
                    poa[i] = pa[i];
                }
                for (size_t i = 0; i < nb; i++) {
                    pb[i] = rng_f32(-50.0f, 50.0f);
                    pob[i] = pb[i];
                }
                if (n > 0) {
                    pa[0] = 0.0f; pa[1] = -0.0f; pa[2] = 0.0f; pa[3] = 0.0f;
                    poa[0] = 0.0f; poa[1] = -0.0f; poa[2] = 0.0f; poa[3] = 0.0f;
                }
                if (n == 19 && off == 0) {
                    uint32_t nan_bits = 0x7fc00123u;
                    memcpy(&pa[3u * 4u + 1], &nan_bits, sizeof(float));
                    memcpy(&poa[3u * 4u + 1], &nan_bits, sizeof(float));
                    pa[7u * 4u + 2] = INFINITY;
                    poa[7u * 4u + 2] = INFINITY;
                    pa[11u * 4u + 0] = -INFINITY;
                    poa[11u * 4u + 0] = -INFINITY;
                    if (!bcast) {
                        pb[7u * 4u + 2] = 1.0f;
                        pob[7u * 4u + 2] = 1.0f;
                        pb[11u * 4u + 0] = 2.0f;
                        pob[11u * 4u + 0] = 2.0f;
                    } else {
                        pb[0] = 2.0f; pb[1] = -1.5f; pb[2] = 1.0f; pb[3] = 0.5f;
                        pob[0] = 2.0f; pob[1] = -1.5f; pob[2] = 1.0f; pob[3] = 0.5f;
                    }
                }

                kn_vec4_dot_batch_scalar(pref, pa, pb, n, bcast);
                kn_vec4_dot_batch(pgot, pa, pb, n, bcast);
                kn_vec4_dot_batch(poa, poa, pb, n, bcast);
                if (!bcast || n <= 1u) {
                    kn_vec4_dot_batch(pob, pa, pob, n, bcast);
                }

                for (size_t i = 0; i < n; i++) {
                    const int rn = isnan(pref[i]);
                    const int gn = isnan(pgot[i]);
                    if (rn || gn) {
                        if (rn != gn || isnan(poa[i]) != rn || ((!bcast || n <= 1u) && isnan(pob[i]) != rn)) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL vec4_dot NaN bcast=%d n=%zu off=%d i=%zu ref=%g got=%g\n",
                                        bcast, n, off, i, pref[i], pgot[i]);
                            }
                            errors++;
                        }
                        continue;
                    }
                    if (isinf(pref[i]) || isinf(pgot[i])) {
                        if (pref[i] != pgot[i] || poa[i] != pref[i] || ((!bcast || n <= 1u) && pob[i] != pref[i])) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL vec4_dot Inf bcast=%d n=%zu off=%d i=%zu ref=%g got=%g\n",
                                        bcast, n, off, i, pref[i], pgot[i]);
                            }
                            errors++;
                        }
                        continue;
                    }
                    const float *va = pa + i * 4u;
                    const float *vb = bcast ? pb : (pb + i * 4u);
                    const float tsum = fabsf(va[0] * vb[0]) + fabsf(va[1] * vb[1]) +
                                       fabsf(va[2] * vb[2]) + fabsf(va[3] * vb[3]);
                    const float err = fabsf(pgot[i] - pref[i]);
                    const float rel = err / fmaxf(1.0f, tsum);
                    if (err > max_abs) max_abs = err;
                    if (rel > max_rel) max_rel = rel;
                    if (rel > 1e-6f || pgot[i] != poa[i] || ((!bcast || n <= 1u) && pgot[i] != pob[i])) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL vec4_dot bcast=%d n=%zu off=%d i=%zu ref=%.9g got=%.9g rel=%g\n",
                                    bcast, n, off, i, pref[i], pgot[i], rel);
                        }
                        errors++;
                    }
                }
                if (off == 1) {
                    if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + n], &sent, 4) != 0 ||
                        memcmp(&raw_oa[0], &sent, 4) != 0 || memcmp(&raw_oa[1 + na], &sent, 4) != 0 ||
                        ((!bcast || n <= 1u) && (memcmp(&raw_ob[0], &sent, 4) != 0 || memcmp(&raw_ob[1 + nb], &sent, 4) != 0))) {
                        if (errors < 8) fprintf(stderr, "FAIL vec4_dot sentinel bcast=%d n=%zu\n", bcast, n);
                        errors++;
                    }
                }

                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_oa); free(raw_ob);
            }
        }
    }

    printf("vec4_dot_batch:   backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs, max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_scale_add_batch(int *out_errors, float *out_max_rel) {
    int errors = 0;
    float max_abs = 0.0f;
    float max_rel = 0.0f;
    const uint32_t SENT_U32 = 0xFEEDFACEu;
    float sent;
    memcpy(&sent, &SENT_U32, sizeof(sent));

    static const size_t counts[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 1027
    };
    static const float scales[] = {0.0f, 1.0f, -2.5f, 0.33333334f};
    const size_t ncounts = sizeof(counts) / sizeof(counts[0]);
    const size_t nscales = sizeof(scales) / sizeof(scales[0]);

    for (size_t si = 0; si < nscales; si++) {
        const float s = scales[si];
        for (size_t ci = 0; ci < ncounts; ci++) {
            const size_t n = counts[ci];
            const size_t nf = n * 3u;
            for (int off = 0; off <= 1; off++) {
                float *raw_a = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_b = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_ref = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_got = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_oa = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_ob = (float *)malloc((nf + 2u) * sizeof(float));
                float *raw_aa = (float *)malloc((nf + 2u) * sizeof(float));
                if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_oa || !raw_ob || !raw_aa) {
                    free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                    free(raw_oa); free(raw_ob); free(raw_aa);
                    errors++;
                    continue;
                }
                raw_a[0] = raw_a[1 + nf] = sent;
                raw_b[0] = raw_b[1 + nf] = sent;
                raw_ref[0] = raw_ref[1 + nf] = sent;
                raw_got[0] = raw_got[1 + nf] = sent;
                raw_oa[0] = raw_oa[1 + nf] = sent;
                raw_ob[0] = raw_ob[1 + nf] = sent;
                raw_aa[0] = raw_aa[1 + nf] = sent;
                float *pa = raw_a + off;
                float *pb = raw_b + off;
                float *pref = raw_ref + off;
                float *pgot = raw_got + off;
                float *poa = raw_oa + off;
                float *pob = raw_ob + off;
                float *paa = raw_aa + off;

                for (size_t i = 0; i < nf; i++) {
                    pa[i] = rng_f32(-100.0f, 100.0f);
                    pb[i] = rng_f32(-100.0f, 100.0f);
                    poa[i] = pa[i];
                    pob[i] = pb[i];
                    paa[i] = pa[i];
                }
                if (n == 19 && off == 0) {
                    uint32_t nan_bits = 0x7fc00123u;
                    memcpy(&pa[5], &nan_bits, sizeof(float));
                    memcpy(&poa[5], &nan_bits, sizeof(float));
                    memcpy(&paa[5], &nan_bits, sizeof(float));
                    pb[11] = INFINITY;
                    pob[11] = INFINITY;
                    pa[14] = -INFINITY;
                    poa[14] = -INFINITY;
                    paa[14] = -INFINITY;
                    pa[17] = -0.0f;
                    poa[17] = -0.0f;
                    paa[17] = -0.0f;
                    pb[17] = 0.0f;
                    pob[17] = 0.0f;
                }

                kn_vec3_scale_add_batch_scalar(pref, pa, pb, s, n);
                kn_vec3_scale_add_batch(pgot, pa, pb, s, n);
                kn_vec3_scale_add_batch(poa, poa, pb, s, n);
                kn_vec3_scale_add_batch(pob, pa, pob, s, n);
                kn_vec3_scale_add_batch(paa, paa, paa, s, n);

                for (size_t i = 0; i < nf; i++) {
                    const int rn = isnan(pref[i]);
                    const int gn = isnan(pgot[i]);
                    if (rn || gn) {
                        if (rn != gn || isnan(poa[i]) != rn || isnan(pob[i]) != rn) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL vec3_scale_add NaN s=%g n=%zu off=%d i=%zu\n", s, n, off, i);
                            }
                            errors++;
                        }
                    } else if (isinf(pref[i]) || isinf(pgot[i])) {
                        if (pref[i] != pgot[i] || poa[i] != pref[i] || pob[i] != pref[i]) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL vec3_scale_add Inf s=%g n=%zu off=%d i=%zu\n", s, n, off, i);
                            }
                            errors++;
                        }
                    } else {
                        const float tsum = fabsf(pa[i]) + fabsf(s * pb[i]);
                        const float err = fabsf(pgot[i] - pref[i]);
                        const float rel = err / fmaxf(1.0f, tsum);
                        if (err > max_abs) max_abs = err;
                        if (rel > max_rel) max_rel = rel;
                        if (rel > 1e-6f || pgot[i] != poa[i] || pgot[i] != pob[i]) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL vec3_scale_add s=%g n=%zu off=%d i=%zu ref=%g got=%g rel=%g\n",
                                        s, n, off, i, pref[i], pgot[i], rel);
                            }
                            errors++;
                        }
                    }
                    const float ref_aa = pa[i] + s * pa[i];
                    if (isnan(ref_aa)) {
                        if (!isnan(paa[i])) {
                            if (errors < 8) fprintf(stderr, "FAIL vec3_scale_add alias-aa NaN s=%g n=%zu i=%zu\n", s, n, i);
                            errors++;
                        }
                    } else if (isinf(ref_aa)) {
                        if (paa[i] != ref_aa) {
                            if (errors < 8) fprintf(stderr, "FAIL vec3_scale_add alias-aa Inf s=%g n=%zu i=%zu\n", s, n, i);
                            errors++;
                        }
                    } else {
                        const float rel_aa = fabsf(paa[i] - ref_aa) / fmaxf(1.0f, fabsf(pa[i]) + fabsf(s * pa[i]));
                        if (rel_aa > 1e-6f) {
                            if (errors < 8) fprintf(stderr, "FAIL vec3_scale_add alias-aa s=%g n=%zu i=%zu rel=%g\n", s, n, i, rel_aa);
                            errors++;
                        }
                    }
                }
                if (off == 1) {
                    if (memcmp(&raw_got[0], &sent, 4) != 0 || memcmp(&raw_got[1 + nf], &sent, 4) != 0 ||
                        memcmp(&raw_oa[0], &sent, 4) != 0 || memcmp(&raw_oa[1 + nf], &sent, 4) != 0 ||
                        memcmp(&raw_ob[0], &sent, 4) != 0 || memcmp(&raw_ob[1 + nf], &sent, 4) != 0 ||
                        memcmp(&raw_aa[0], &sent, 4) != 0 || memcmp(&raw_aa[1 + nf], &sent, 4) != 0) {
                        if (errors < 8) fprintf(stderr, "FAIL vec3_scale_add sentinel s=%g n=%zu\n", s, n);
                        errors++;
                    }
                }

                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_oa); free(raw_ob); free(raw_aa);
            }
        }
    }

    printf("vec3_scale_add:   backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs, max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w14_rt2(void) {
    enum { NDOT = 4096, NVEC = 8192 };
    float *a4 = (float *)malloc((size_t)NDOT * 4u * sizeof(float));
    float *b4 = (float *)malloc((size_t)NDOT * 4u * sizeof(float));
    float *o4 = (float *)malloc((size_t)NDOT * sizeof(float));
    if (a4 && b4 && o4) {
        for (size_t i = 0; i < (size_t)NDOT * 4u; i++) {
            a4[i] = rng_f32(-10.0f, 10.0f);
            b4[i] = rng_f32(-10.0f, 10.0f);
        }
        volatile float sink = 0.0f;
        const int iters = 10000;
        for (int bcast = 0; bcast <= 1; bcast++) {
            for (int i = 0; i < 100; i++) {
                kn_vec4_dot_batch_scalar(o4, a4, b4, NDOT, bcast);
                kn_vec4_dot_batch(o4, a4, b4, NDOT, bcast);
            }
            double t0 = now_ns();
            for (int i = 0; i < iters; i++) {
                kn_vec4_dot_batch_scalar(o4, a4, b4, NDOT, bcast);
                sink += o4[i & 15];
            }
            double t1 = now_ns();
            for (int i = 0; i < iters; i++) {
                kn_vec4_dot_batch(o4, a4, b4, NDOT, bcast);
                sink += o4[i & 15];
            }
            double t2 = now_ns();
            printf("bench vec4_dot_batch[%d]:  scalar=%.3f ns/dot simd=%.3f ns/dot speedup=%.2fx sink=%g\n",
                   bcast, (t1 - t0) / ((double)iters * NDOT), (t2 - t1) / ((double)iters * NDOT),
                   (t1 - t0) / (t2 - t1), (double)sink);
        }
    }
    free(a4); free(b4); free(o4);

    float *va = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *vb = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    float *vo = (float *)malloc((size_t)NVEC * 3u * sizeof(float));
    if (va && vb && vo) {
        for (size_t i = 0; i < (size_t)NVEC * 3u; i++) {
            va[i] = rng_f32(-10.0f, 10.0f);
            vb[i] = rng_f32(-10.0f, 10.0f);
        }
        volatile float sink = 0.0f;
        const int iters = 5000;
        const float s = 0.01666667f;
        for (int i = 0; i < 100; i++) {
            kn_vec3_scale_add_batch_scalar(vo, va, vb, s, NVEC);
            kn_vec3_scale_add_batch(vo, va, vb, s, NVEC);
        }
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_vec3_scale_add_batch_scalar(vo, va, vb, s, NVEC);
            sink += vo[i & 15];
        }
        double t1 = now_ns();
        for (int i = 0; i < iters; i++) {
            kn_vec3_scale_add_batch(vo, va, vb, s, NVEC);
            sink += vo[i & 15];
        }
        double t2 = now_ns();
        printf("bench vec3_scale_add:     scalar=%.3f ns/vec simd=%.3f ns/vec speedup=%.2fx sink=%g\n",
               (t1 - t0) / ((double)iters * NVEC), (t2 - t1) / ((double)iters * NVEC),
               (t1 - t0) / (t2 - t1), (double)sink);
    }
    free(va); free(vb); free(vo);
}

static int test_ray_sphere4(int *out_errors, float *out_max_rel) {
    int errors = 0;
    float max_abs = 0.0f;
    float max_rel = 0.0f;

    /* Targeted edge cases: origin-inside, tangent, behind-origin, t_max,
     * zero-radius, negative-radius, zero-dir, NaN, out_t == NULL. */
    struct {
        const char *name;
        float orig[3];
        float dir[3];
        float t_max;
        float cx[4], cy[4], cz[4], r[4];
    } cases[] = {
        {
            "origin_inside_tangent_behind_miss",
            {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f,
            {0.0f, 5.0f, -5.0f, 5.0f},
            {0.0f, 1.0f,  0.0f, 3.0f},
            {0.0f, 0.0f,  0.0f, 0.0f},
            {2.0f, 1.0f,  1.0f, 1.0f}
        },
        {
            "zero_neg_radius_and_tmax_boundary",
            {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 4.0f,
            {0.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {5.0f, 5.0f, 5.0f, 6.0f},
            {0.0f, -2.0f, 1.0f, 1.0f}
        },
        {
            "zero_dir",
            {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 100.0f,
            {0.0f, 1.0f, 2.0f, 3.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {1.0f, 1.0f, 1.0f, 1.0f}
        },
        {
            "origin_on_surface_exiting",
            {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 10.0f,
            {0.0f, 2.0f, -2.0f, 0.0f},
            {0.0f, 0.0f,  0.0f, 0.0f},
            {0.0f, 0.0f,  0.0f, 0.0f},
            {1.0f, 1.0f,  1.0f, 2.0f}
        },
        {
            "non_unit_dir_and_far_tmax",
            {1.0f, -2.0f, 3.0f}, {2.0f, 0.0f, 0.0f}, 1.5f,
            {3.0f, 7.0f, 5.0f, -5.0f},
            {-2.0f, -2.0f, -2.0f, -2.0f},
            {3.0f, 3.0f, 3.0f, 3.0f},
            {1.0f, 1.0f, 1.0f, 1.0f}
        },
        {
            "nan_and_inf_lanes",
            {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 50.0f,
            {NAN, 10.0f, INFINITY, 10.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {1.0f, 2.0f, 1.0f, NAN}
        },
        {
            "negative_tmax",
            {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, -1.0f,
            {5.0f, 0.0f, 10.0f, 2.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f},
            {1.0f, 3.0f, 1.0f, 1.0f}
        }
    };

    const uint32_t sent_bits = 0x7fc12345u;
    float sent = 0.0f;
    memcpy(&sent, &sent_bits, 4);

    for (int off = 0; off <= 1; off++) {
        for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
            float raw_cx[6], raw_cy[6], raw_cz[6], raw_r[6], raw_tref[6], raw_tgot[6];
            raw_tref[0] = raw_tref[5] = sent;
            raw_tgot[0] = raw_tgot[5] = sent;
            float *cx = raw_cx + off, *cy = raw_cy + off, *cz = raw_cz + off, *r = raw_r + off;
            float *tref = raw_tref + off, *tgot = raw_tgot + off;
            memcpy(cx, cases[ci].cx, 4 * sizeof(float));
            memcpy(cy, cases[ci].cy, 4 * sizeof(float));
            memcpy(cz, cases[ci].cz, 4 * sizeof(float));
            memcpy(r,  cases[ci].r,  4 * sizeof(float));

            const uint32_t mref = kn_ray_sphere4_scalar(cases[ci].orig, cases[ci].dir, cases[ci].t_max, cx, cy, cz, r, tref);
            const uint32_t mgot = kn_ray_sphere4(cases[ci].orig, cases[ci].dir, cases[ci].t_max, cx, cy, cz, r, tgot);
            const uint32_t mnull = kn_ray_sphere4(cases[ci].orig, cases[ci].dir, cases[ci].t_max, cx, cy, cz, r, NULL);
            if (mref != mgot || mref != mnull) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL ray_sphere4 case=%s off=%d mask ref=%u got=%u null=%u\n",
                            cases[ci].name, off, mref, mgot, mnull);
                }
                errors++;
            }
            for (int k = 0; k < 4; k++) {
                if ((mref & (1u << k)) != 0u) {
                    const float err = fabsf(tgot[k] - tref[k]);
                    const float rel = err / fmaxf(1.0f, fabsf(tref[k]));
                    if (err > max_abs) max_abs = err;
                    if (rel > max_rel) max_rel = rel;
                    if (rel > 1e-5f) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL ray_sphere4 case=%s off=%d lane=%d ref=%g got=%g rel=%g\n",
                                    cases[ci].name, off, k, tref[k], tgot[k], rel);
                        }
                        errors++;
                    }
                } else if (tgot[k] != FLT_MAX) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL ray_sphere4 case=%s off=%d lane=%d miss_t=%g\n",
                                cases[ci].name, off, k, tgot[k]);
                    }
                    errors++;
                }
            }
            if (off == 1) {
                if (memcmp(&raw_tgot[0], &sent, 4) != 0 || memcmp(&raw_tgot[5], &sent, 4) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL ray_sphere4 sentinel case=%s\n", cases[ci].name);
                    errors++;
                }
            }
        }
    }

    /* Randomized stress test across 20000 4-wide rays (aligned + unaligned +1). */
    for (int it = 0; it < 20000; it++) {
        const int off = it & 1;
        float orig[3] = {rng_f32(-10.0f, 10.0f), rng_f32(-10.0f, 10.0f), rng_f32(-10.0f, 10.0f)};
        float dir[3]  = {rng_f32(-2.0f, 2.0f), rng_f32(-2.0f, 2.0f), rng_f32(-2.0f, 2.0f)};
        if (fabsf(dir[0]) + fabsf(dir[1]) + fabsf(dir[2]) < 1e-3f) dir[0] = 1.0f;
        const float t_max = (it % 11 == 0) ? rng_f32(0.1f, 5.0f) : rng_f32(1.0f, 50.0f);

        float raw_cx[6], raw_cy[6], raw_cz[6], raw_r[6], raw_tref[6], raw_tgot[6];
        raw_tref[0] = raw_tref[5] = sent;
        raw_tgot[0] = raw_tgot[5] = sent;
        float *cx = raw_cx + off, *cy = raw_cy + off, *cz = raw_cz + off, *r = raw_r + off;
        float *tref = raw_tref + off, *tgot = raw_tgot + off;
        for (int k = 0; k < 4; k++) {
            cx[k] = rng_f32(-12.0f, 12.0f);
            cy[k] = rng_f32(-12.0f, 12.0f);
            cz[k] = rng_f32(-12.0f, 12.0f);
            r[k]  = (it % 17 == 0 && k == 2) ? 0.0f : rng_f32(0.05f, 8.0f);
        }

        const uint32_t mref = kn_ray_sphere4_scalar(orig, dir, t_max, cx, cy, cz, r, tref);
        const uint32_t mgot = kn_ray_sphere4(orig, dir, t_max, cx, cy, cz, r, tgot);
        if (mref != mgot) {
            /* Allow rare FMA discriminant boundary flip only when |disc| is tiny. */
            int boundary_ok = 1;
            const float a = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
            for (int k = 0; k < 4; k++) {
                if (((mref ^ mgot) & (1u << k)) == 0u) continue;
                const float ocx = orig[0] - cx[k], ocy = orig[1] - cy[k], ocz = orig[2] - cz[k];
                const float b = ocx * dir[0] + ocy * dir[1] + ocz * dir[2];
                const float c = ocx * ocx + ocy * ocy + ocz * ocz - r[k] * r[k];
                const float disc = b * b - a * c;
                const float scale = fmaxf(1.0f, fabsf(b * b) + fabsf(a * c));
                if (fabsf(disc) / scale > 1e-5f) {
                    boundary_ok = 0;
                    if (errors < 8) {
                        fprintf(stderr, "FAIL ray_sphere4 rnd it=%d lane=%d mref=%u mgot=%u disc=%g\n",
                                it, k, mref, mgot, disc);
                    }
                    errors++;
                }
            }
            if (!boundary_ok) continue;
        }
        const uint32_t both = mref & mgot;
        for (int k = 0; k < 4; k++) {
            if ((both & (1u << k)) != 0u) {
                const float err = fabsf(tgot[k] - tref[k]);
                const float rel = err / fmaxf(1.0f, fabsf(tref[k]));
                if (err > max_abs) max_abs = err;
                if (rel > max_rel) max_rel = rel;
                if (rel > 1e-4f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL ray_sphere4 rnd it=%d lane=%d ref=%g got=%g rel=%g\n",
                                it, k, tref[k], tgot[k], rel);
                    }
                    errors++;
                }
            } else if (((mref | mgot) & (1u << k)) == 0u && tgot[k] != FLT_MAX) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL ray_sphere4 rnd it=%d lane=%d miss_t=%g\n", it, k, tgot[k]);
                }
                errors++;
            }
        }
        if (off == 1 && (memcmp(&raw_tgot[0], &sent, 4) != 0 || memcmp(&raw_tgot[5], &sent, 4) != 0)) {
            if (errors < 8) fprintf(stderr, "FAIL ray_sphere4 rnd sentinel it=%d\n", it);
            errors++;
        }
    }

    printf("ray_sphere4:      backend=%s max_abs_err=%g max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_abs, max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_over(int *out_errors, int *out_max_lsb) {
    int errors = 0;
    int max_lsb = 0;
    const uint8_t sent[4] = {0xA5u, 0x5Au, 0x3Cu, 0xC3u};
    const uint8_t key_alphas[] = {0u, 1u, 127u, 254u, 255u};

    /* Exhaustive alpha grid: every key alpha src x dst x sample RGB values. */
    {
        const size_t n = 256u;
        uint8_t *src = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        if (src && dref && dgot) {
            for (size_t i = 0; i < n; i++) {
                const uint8_t sa = key_alphas[i % 5u];
                const uint8_t da = key_alphas[(i / 5u) % 5u];
                src[i * 4u + 0] = (uint8_t)((i * 37u) & 255u);
                src[i * 4u + 1] = (uint8_t)((i * 73u + 13u) & 255u);
                src[i * 4u + 2] = (uint8_t)((i * 151u + 29u) & 255u);
                src[i * 4u + 3] = sa;
                dref[i * 4u + 0] = (uint8_t)((i * 53u + 7u) & 255u);
                dref[i * 4u + 1] = (uint8_t)((i * 97u + 19u) & 255u);
                dref[i * 4u + 2] = (uint8_t)((i * 193u + 41u) & 255u);
                dref[i * 4u + 3] = da;
            }
            memcpy(dgot, dref, n * 4u);
            kn_rgba_blend_over_scalar(dref, src, n);
            kn_rgba_blend_over(dgot, src, n);
            for (size_t i = 0; i < n * 4u; i++) {
                const int d = abs((int)dgot[i] - (int)dref[i]);
                if (d > max_lsb) max_lsb = d;
                if (d != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_over grid idx=%zu ref=%u got=%u sa=%u\n",
                                i, dref[i], dgot[i], src[(i / 4u) * 4u + 3u]);
                    }
                    errors++;
                }
            }
        }
        free(src); free(dref); free(dgot);
    }

    /* Full 256x256 (v, sa) verification against exact scalar formula. */
    {
        const size_t n = 65536u;
        uint8_t *src = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        if (src && dref && dgot) {
            for (size_t i = 0; i < n; i++) {
                const uint8_t v = (uint8_t)(i & 255u);
                const uint8_t a = (uint8_t)((i >> 8) & 255u);
                src[i * 4u + 0] = v;
                src[i * 4u + 1] = (uint8_t)(255u - v);
                src[i * 4u + 2] = (uint8_t)((v * 3u) & 255u);
                src[i * 4u + 3] = a;
                dref[i * 4u + 0] = (uint8_t)((v * 5u + 17u) & 255u);
                dref[i * 4u + 1] = a;
                dref[i * 4u + 2] = (uint8_t)(255u - a);
                dref[i * 4u + 3] = (uint8_t)((v + a) & 255u);
            }
            memcpy(dgot, dref, n * 4u);
            kn_rgba_blend_over_scalar(dref, src, n);
            kn_rgba_blend_over(dgot, src, n);
            for (size_t i = 0; i < n * 4u; i++) {
                const int d = abs((int)dgot[i] - (int)dref[i]);
                if (d > max_lsb) max_lsb = d;
                if (d != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_over full65k idx=%zu ref=%u got=%u\n",
                                i, dref[i], dgot[i]);
                    }
                    errors++;
                }
            }
        }
        free(src); free(dref); free(dgot);
    }

    /* Counts 0..33, unaligned +1 byte offsets, sentinels, and dst == src aliasing. */
    for (size_t n = 0; n <= 33; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_aref = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_aref || !raw_agot) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
                errors++;
                continue;
            }
            memcpy(raw_dgot, sent, 4);
            memcpy(raw_dgot + 4 + bytes, sent, 4);
            memcpy(raw_agot, sent, 4);
            memcpy(raw_agot + 4 + bytes, sent, 4);

            uint8_t *src  = raw_src + (off ? 1 : 0);
            uint8_t *dref = raw_dref + (off ? 1 : 0);
            uint8_t *dgot = raw_dgot + (off ? 4 : 0);
            uint8_t *aref = raw_aref + (off ? 1 : 0);
            uint8_t *agot = raw_agot + (off ? 4 : 0);

            for (size_t i = 0; i < n; i++) {
                const uint8_t sa = (i < 5u) ? key_alphas[i] : (uint8_t)(rng_u32() & 255u);
                const uint8_t da = (i < 5u) ? key_alphas[4u - i] : (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 0] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 1] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 2] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 3] = sa;
                dref[i * 4u + 0] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 1] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 2] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 3] = da;
            }
            if (bytes > 0) {
                memcpy(dgot, dref, bytes);
                memcpy(aref, src, bytes);
                memcpy(agot, src, bytes);
            }
            if (off) {
                memcpy(raw_dgot, sent, 4);
                memcpy(raw_dgot + 4 + bytes, sent, 4);
                memcpy(raw_agot, sent, 4);
                memcpy(raw_agot + 4 + bytes, sent, 4);
            }

            kn_rgba_blend_over_scalar(dref, src, n);
            kn_rgba_blend_over(dgot, src, n);
            kn_rgba_blend_over_scalar(aref, aref, n);
            kn_rgba_blend_over(agot, agot, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)aref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_over n=%zu off=%d idx=%zu d1=%d d2=%d\n",
                                n, off, i, d1, d2);
                    }
                    errors++;
                }
            }
            if (off) {
                if (memcmp(raw_dgot, sent, 4) != 0 || memcmp(raw_dgot + 4 + bytes, sent, 4) != 0 ||
                    memcmp(raw_agot, sent, 4) != 0 || memcmp(raw_agot + 4 + bytes, sent, 4) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_over sentinel n=%zu\n", n);
                    errors++;
                }
            }

            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
        }
    }

    printf("rgba_blend_over:  backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w15_sphere_over(void) {
    enum { NSPH = 1024, NPX = 65536 };
    float *cx = (float *)malloc((size_t)NSPH * 4u * sizeof(float));
    float *cy = (float *)malloc((size_t)NSPH * 4u * sizeof(float));
    float *cz = (float *)malloc((size_t)NSPH * 4u * sizeof(float));
    float *cr = (float *)malloc((size_t)NSPH * 4u * sizeof(float));
    if (cx && cy && cz && cr) {
        for (size_t i = 0; i < (size_t)NSPH * 4u; i++) {
            cx[i] = rng_f32(-20.0f, 20.0f);
            cy[i] = rng_f32(-20.0f, 20.0f);
            cz[i] = rng_f32(-20.0f, 20.0f);
            cr[i] = rng_f32(0.5f, 6.0f);
        }
        const float orig[3] = {0.0f, 0.0f, 0.0f};
        const float dir[3]  = {0.57735027f, 0.57735027f, 0.57735027f};
        float out_t[4];
        volatile uint32_t sink = 0;
        const int iters = 2000;
        for (int i = 0; i < 50; i++) {
            sink += kn_ray_sphere4_scalar(orig, dir, 100.0f, cx, cy, cz, cr, out_t);
            sink += kn_ray_sphere4(orig, dir, 100.0f, cx, cy, cz, cr, out_t);
        }
        double t0 = now_ns();
        for (int it = 0; it < iters; it++) {
            for (size_t k = 0; k < NSPH; k++) {
                sink += kn_ray_sphere4_scalar(orig, dir, 100.0f, cx + k * 4u, cy + k * 4u, cz + k * 4u, cr + k * 4u, out_t);
            }
        }
        double t1 = now_ns();
        for (int it = 0; it < iters; it++) {
            for (size_t k = 0; k < NSPH; k++) {
                sink += kn_ray_sphere4(orig, dir, 100.0f, cx + k * 4u, cy + k * 4u, cz + k * 4u, cr + k * 4u, out_t);
            }
        }
        double t2 = now_ns();
        printf("bench ray_sphere4:        scalar=%.3f ns/4sph simd=%.3f ns/4sph speedup=%.2fx sink=%u\n",
               (t1 - t0) / ((double)iters * NSPH), (t2 - t1) / ((double)iters * NSPH),
               (t1 - t0) / (t2 - t1), (unsigned)sink);
    }
    free(cx); free(cy); free(cz); free(cr);

    uint8_t *src = (uint8_t *)malloc((size_t)NPX * 4u);
    uint8_t *dst = (uint8_t *)malloc((size_t)NPX * 4u);
    if (src && dst) {
        for (size_t i = 0; i < (size_t)NPX * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }
        volatile uint32_t sink = 0;
        const int iters = 1000;
        for (int i = 0; i < 20; i++) {
            kn_rgba_blend_over_scalar(dst, src, NPX);
            kn_rgba_blend_over(dst, src, NPX);
        }
        double t0 = now_ns();
        for (int it = 0; it < iters; it++) {
            kn_rgba_blend_over_scalar(dst, src, NPX);
            sink += dst[it & 255];
        }
        double t1 = now_ns();
        for (int it = 0; it < iters; it++) {
            kn_rgba_blend_over(dst, src, NPX);
            sink += dst[it & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_over:    scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               (t1 - t0) / ((double)iters * NPX), (t2 - t1) / ((double)iters * NPX),
               (t1 - t0) / (t2 - t1), (unsigned)sink);
    }
    free(src); free(dst);
}

static int test_rgba_swizzle_bgra(int *out_errors, int *out_max_lsb) {
    int errors = 0;
    int max_lsb = 0;
    const uint8_t sent[4] = {0xA5u, 0x5Au, 0x3Cu, 0xC3u};

    /* Full 0x00..0xFF byte sweep across all 4 channel roles plus round-trip. */
    {
        const size_t n = 256u;
        uint8_t *src = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *dinv = (uint8_t *)malloc(n * 4u);
        if (!src || !dref || !dgot || !dinv) {
            free(src); free(dref); free(dgot); free(dinv);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t v = (uint8_t)i;
            src[i * 4u + 0] = v;
            src[i * 4u + 1] = (uint8_t)(v ^ 0x55u);
            src[i * 4u + 2] = (uint8_t)(255u - v);
            src[i * 4u + 3] = (uint8_t)((v * 7u) & 255u);
        }
        kn_rgba_swizzle_bgra_scalar(dref, src, n);
        kn_rgba_swizzle_bgra(dgot, src, n);
        kn_rgba_swizzle_bgra(dinv, dgot, n);
        for (size_t i = 0; i < n * 4u; i++) {
            const int d = abs((int)dgot[i] - (int)dref[i]);
            const int r = abs((int)dinv[i] - (int)src[i]);
            if (d > max_lsb) max_lsb = d;
            if (r > max_lsb) max_lsb = r;
            if (d != 0 || r != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_swizzle_bgra sweep idx=%zu ref=%u got=%u inv=%u src=%u\n",
                            i, dref[i], dgot[i], dinv[i], src[i]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(dinv);
    }

    /* Counts 0..33, unaligned +1 byte offsets, sentinels, and dst == src aliasing. */
    for (size_t n = 0; n <= 33; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_aref = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_aref || !raw_agot) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
                errors++;
                continue;
            }
            const size_t so = off ? 1u : 0u;
            const size_t d_off = 4u;
            uint8_t *src  = raw_src + so;
            uint8_t *dref = raw_dref + d_off;
            uint8_t *dgot = raw_dgot + d_off + (off ? 1u : 0u);
            uint8_t *aref = raw_aref + d_off;
            uint8_t *agot = raw_agot + d_off + (off ? 1u : 0u);

            memcpy(raw_dgot + (off ? 1u : 0u), sent, 4);
            memcpy(raw_dgot + (off ? 1u : 0u) + 4u + bytes, sent, 4);
            memcpy(raw_agot + (off ? 1u : 0u), sent, 4);
            memcpy(raw_agot + (off ? 1u : 0u) + 4u + bytes, sent, 4);
            memset(dref, 0xCC, bytes);
            memset(dgot, 0xDD, bytes);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0) {
                memcpy(aref, src, bytes);
                memcpy(agot, src, bytes);
            }

            kn_rgba_swizzle_bgra_scalar(dref, src, n);
            kn_rgba_swizzle_bgra(dgot, src, n);
            kn_rgba_swizzle_bgra_scalar(aref, aref, n);
            kn_rgba_swizzle_bgra(agot, agot, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)aref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_swizzle_bgra n=%zu off=%d idx=%zu d1=%d d2=%d\n",
                                n, off, i, d1, d2);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dgot + (off ? 1u : 0u), sent, 4) != 0 ||
                memcmp(raw_dgot + (off ? 1u : 0u) + 4u + bytes, sent, 4) != 0 ||
                memcmp(raw_agot + (off ? 1u : 0u), sent, 4) != 0 ||
                memcmp(raw_agot + (off ? 1u : 0u) + 4u + bytes, sent, 4) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_swizzle_bgra sentinel n=%zu off=%d\n", n, off);
                errors++;
            }

            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
        }
    }

    printf("rgba_swizzle_bgra: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w16_swizzle_bgra(void) {
    static const size_t sizes[] = {1024u, 4096u, 16384u, 65536u};
    static const int iters[] = {20000, 10000, 2500, 1000};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const int it = iters[s];
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }
        volatile uint32_t sink = 0;
        for (int i = 0; i < 20; i++) {
            kn_rgba_swizzle_bgra_scalar(dst, src, npx);
            kn_rgba_swizzle_bgra(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_swizzle_bgra_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_swizzle_bgra(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_swizzle_bgra %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, (npx * 4u) / 1024u,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);
        free(src); free(dst);
    }
}

static int test_rgba_fill_u32(int *out_errors, int *out_max_lsb) {
    static const uint32_t patterns[] = {
        0x00000000u, 0xffffffffu, 0x11223344u, 0xdeadbeefu, 0x00ff8040u
    };
    const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    for (size_t pi = 0; pi < sizeof(patterns) / sizeof(patterns[0]); pi++) {
        const uint32_t pat = patterns[pi];
        for (size_t n = 0; n <= 33; n++) {
            for (int off = 0; off <= 1; off++) {
                const size_t bytes = n * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_ref = (uint8_t *)malloc(alloc);
                uint8_t *raw_got = (uint8_t *)malloc(alloc);
                if (!raw_ref || !raw_got) {
                    free(raw_ref); free(raw_got);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *dref = raw_ref + base + 4u;
                uint8_t *dgot = raw_got + base + 4u;

                memcpy(raw_ref + base, sent, 4u);
                memcpy(raw_ref + base + 4u + bytes, sent, 4u);
                memcpy(raw_got + base, sent, 4u);
                memcpy(raw_got + base + 4u + bytes, sent, 4u);
                if (bytes > 0u) {
                    memset(dref, 0x55, bytes);
                    memset(dgot, 0xaa, bytes);
                }

                kn_rgba_fill_u32_scalar(dref, pat, n);
                kn_rgba_fill_u32(dgot, pat, n);

                for (size_t i = 0; i < bytes; i++) {
                    const int d = abs((int)dgot[i] - (int)dref[i]);
                    if (d > max_lsb) max_lsb = d;
                    if (d != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_fill_u32 pat=0x%08x n=%zu off=%d idx=%zu ref=%u got=%u\n",
                                    pat, n, off, i, dref[i], dgot[i]);
                        }
                        errors++;
                    }
                }
                if (memcmp(raw_ref + base, sent, 4u) != 0 ||
                    memcmp(raw_ref + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_got + base, sent, 4u) != 0 ||
                    memcmp(raw_got + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_fill_u32 sentinel pat=0x%08x n=%zu off=%d\n", pat, n, off);
                    }
                    errors++;
                }
                free(raw_ref); free(raw_got);
            }
        }
    }

    printf("rgba_fill_u32:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void svg_unpremultiply_ref(uint8_t *px, size_t pixels) {
    for (size_t i = 0; i < pixels; i++, px += 4u) {
        const unsigned a = px[3];
        if (!a || a == 255u) continue;
        for (int c = 0; c < 3; c++) {
            const unsigned v = ((unsigned)px[c] * 255u + a / 2u) / a;
            px[c] = (uint8_t)(v > 255u ? 255u : v);
        }
    }
}

static int test_rgba_unpremul(int *out_errors, int *out_max_lsb) {
    int errors = 0;
    int max_lsb = 0;
    const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};

    /* Exhaustive 65,536 (c, a) sweep matching svg_unpremultiply() exactly, incl. a==0 and a==255. */
    {
        const size_t n = 65536u;
        uint8_t *src = (uint8_t *)malloc(n * 4u);
        uint8_t *dsvg = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *dali = (uint8_t *)malloc(n * 4u);
        if (!src || !dsvg || !dref || !dgot || !dali) {
            free(src); free(dsvg); free(dref); free(dgot); free(dali);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t c = (uint8_t)(i & 255u);
            const uint8_t a = (uint8_t)((i >> 8) & 255u);
            src[i * 4u + 0] = c;
            src[i * 4u + 1] = (uint8_t)(255u - c);
            src[i * 4u + 2] = (uint8_t)((c * 3u + a) & 255u);
            src[i * 4u + 3] = a;
        }
        memcpy(dsvg, src, n * 4u);
        memcpy(dali, src, n * 4u);
        svg_unpremultiply_ref(dsvg, n);
        kn_rgba_unpremul_scalar(dref, src, n);
        kn_rgba_unpremul(dgot, src, n);
        kn_rgba_unpremul(dali, dali, n);

        for (size_t i = 0; i < n * 4u; i++) {
            const int d1 = abs((int)dgot[i] - (int)dref[i]);
            const int d2 = abs((int)dgot[i] - (int)dsvg[i]);
            const int d3 = abs((int)dali[i] - (int)dsvg[i]);
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d1 != 0 || d2 != 0 || d3 != 0) {
                if (errors < 8) {
                    const size_t px = i >> 2;
                    fprintf(stderr, "FAIL rgba_unpremul sweep px=%zu ch=%zu src=(%u,%u,%u,%u) svg=%u ref=%u got=%u ali=%u\n",
                            px, i & 3u,
                            src[px * 4u + 0], src[px * 4u + 1], src[px * 4u + 2], src[px * 4u + 3],
                            dsvg[i], dref[i], dgot[i], dali[i]);
                }
                errors++;
            }
        }
        free(src); free(dsvg); free(dref); free(dgot); free(dali);
    }

    /* Lengths 0..33, unaligned +1 offsets, sentinels, and dst == src aliasing. */
    for (size_t n = 0; n <= 33; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_agot) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *agot = raw_agot + base + 4u;

            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_agot + base, sent, 4u);
            memcpy(raw_agot + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < n; i++) {
                const uint8_t a = (i == 0u) ? 0u : (i == 1u) ? 1u : (i == 2u) ? 255u : (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 0] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 1] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 2] = (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 3] = a;
            }
            if (bytes > 0u) {
                memcpy(agot, src, bytes);
                memset(dref, 0x33, bytes);
                memset(dgot, 0xcc, bytes);
            }

            kn_rgba_unpremul_scalar(dref, src, n);
            kn_rgba_unpremul(dgot, src, n);
            kn_rgba_unpremul(agot, agot, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)dref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_unpremul n=%zu off=%d idx=%zu d1=%d d2=%d\n",
                                n, off, i, d1, d2);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_agot + base, sent, 4u) != 0 ||
                memcmp(raw_agot + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_unpremul sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot);
        }
    }

    printf("rgba_unpremul:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_bilinear_row(int *out_errors, int *out_max_lsb) {
    static const size_t src_widths[] = {0u, 1u, 2u, 3u, 4u, 7u, 17u, 64u};
    static const uint32_t starts[] = {0u, 0x00000080u, 0x00008000u, 0x0000ffffu, 0x00038000u, 0x00500000u};
    static const uint32_t steps[] = {0u, 0x00004000u, 0x00008000u, 0x00010000u, 0x00015555u, 0x00028000u};
    const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    for (size_t si = 0; si < sizeof(src_widths) / sizeof(src_widths[0]); si++) {
        const size_t sw = src_widths[si];
        const size_t sbytes = sw * 4u;
        uint8_t *raw_src = (uint8_t *)malloc(sbytes + 12u);
        if (!raw_src) { errors++; continue; }
        for (size_t i = 0; i < sbytes; i++) {
            raw_src[i] = (uint8_t)(rng_u32() & 255u);
        }
        /* Ensure extreme 0/255 values appear at endpoints to stress overflow. */
        if (sw >= 2u) {
            raw_src[0] = 0u; raw_src[1] = 255u; raw_src[2] = 0u; raw_src[3] = 255u;
            raw_src[4] = 255u; raw_src[5] = 0u; raw_src[6] = 255u; raw_src[7] = 0u;
        }

        for (size_t n = 0; n <= 33; n++) {
            const uint32_t u0 = starts[(si + n) % (sizeof(starts) / sizeof(starts[0]))];
            const uint32_t du = steps[(si * 3u + n) % (sizeof(steps) / sizeof(steps[0]))];
            for (int off = 0; off <= 1; off++) {
                const size_t dbytes = n * 4u;
                const size_t dalloc = dbytes + 12u;
                uint8_t *raw_dref = (uint8_t *)malloc(dalloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(dalloc);
                uint8_t *raw_so = (uint8_t *)malloc(sbytes + 12u);
                if (!raw_dref || !raw_dgot || !raw_so) {
                    free(raw_dref); free(raw_dgot); free(raw_so);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *src = raw_so + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;

                memcpy(raw_so + base, sent, 4u);
                memcpy(raw_so + base + 4u + sbytes, sent, 4u);
                if (sbytes > 0u) memcpy(src, raw_src, sbytes);

                memcpy(raw_dref + base, sent, 4u);
                memcpy(raw_dref + base + 4u + dbytes, sent, 4u);
                memcpy(raw_dgot + base, sent, 4u);
                memcpy(raw_dgot + base + 4u + dbytes, sent, 4u);
                if (dbytes > 0u) {
                    memset(dref, 0x44, dbytes);
                    memset(dgot, 0xbb, dbytes);
                }

                kn_rgba_bilinear_row_scalar(dref, src, n, sw, u0, du);
                kn_rgba_bilinear_row(dgot, src, n, sw, u0, du);

                if (sw == 0u) {
                    for (size_t i = 0; i < dbytes; i++) {
                        if (dref[i] != 0x44u || dgot[i] != 0xbbu) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL rgba_bilinear_row sw=0 modified dst dw=%zu off=%d idx=%zu ref=%u got=%u\n",
                                        n, off, i, dref[i], dgot[i]);
                            }
                            errors++;
                        }
                    }
                } else {
                    for (size_t i = 0; i < dbytes; i++) {
                        const int d = abs((int)dgot[i] - (int)dref[i]);
                        if (d > max_lsb) max_lsb = d;
                        if (d != 0) {
                            if (errors < 8) {
                                fprintf(stderr, "FAIL rgba_bilinear_row sw=%zu dw=%zu u0=0x%x du=0x%x off=%d idx=%zu ref=%u got=%u\n",
                                        sw, n, u0, du, off, i, dref[i], dgot[i]);
                            }
                            errors++;
                        }
                    }
                }
                if (memcmp(raw_dgot + base, sent, 4u) != 0 ||
                    memcmp(raw_dgot + base + 4u + dbytes, sent, 4u) != 0 ||
                    memcmp(raw_dref + base, sent, 4u) != 0 ||
                    memcmp(raw_dref + base + 4u + dbytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_bilinear_row sentinel sw=%zu dw=%zu off=%d\n", sw, n, off);
                    errors++;
                }
                free(raw_dref); free(raw_dgot); free(raw_so);
            }
        }
        free(raw_src);
    }

    /* Dedicated exact rounding test: w=0, w=128, w=256 on (0,255) and (255,0). */
    {
        const uint8_t src[8] = {0u, 255u, 100u, 200u, 255u, 0u, 101u, 199u};
        uint8_t dref[20], dgot[20];
        kn_rgba_bilinear_row_scalar(dref, src, 5u, 2u, 0x00000000u, 0x00008000u);
        kn_rgba_bilinear_row(dgot, src, 5u, 2u, 0x00000000u, 0x00008000u);
        for (size_t i = 0; i < 20u; i++) {
            const int d = abs((int)dgot[i] - (int)dref[i]);
            if (d > max_lsb) max_lsb = d;
            if (d != 0) errors++;
        }
    }

    printf("rgba_bilinear_row: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w17_rgba_u8(void) {
    static const size_t sizes[] = {1024u, 16384u, 65536u};
    static const int iters[] = {20000, 2000, 500};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const int it = iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_fill_u32_scalar(dst, 0x11223344u, npx);
            kn_rgba_fill_u32(dst, 0x11223344u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_fill_u32_scalar(dst, 0x11223344u ^ (uint32_t)i, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_fill_u32(dst, 0x11223344u ^ (uint32_t)i, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_fill_u32     %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        for (int i = 0; i < 10; i++) {
            kn_rgba_unpremul_scalar(dst, src, npx);
            kn_rgba_unpremul(dst, src, npx);
        }
        t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_unpremul_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_unpremul(dst, src, npx);
            sink += dst[i & 255];
        }
        t2 = now_ns();
        printf("bench rgba_unpremul     %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        const uint32_t du = 0x0000c000u; /* 0.75x step across source */
        for (int i = 0; i < 10; i++) {
            kn_rgba_bilinear_row_scalar(dst, src, npx, npx, 0x00004000u, du);
            kn_rgba_bilinear_row(dst, src, npx, npx, 0x00004000u, du);
        }
        t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_bilinear_row_scalar(dst, src, npx, npx, 0x00004000u, du);
            sink += dst[i & 255];
        }
        t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_bilinear_row(dst, src, npx, npx, 0x00004000u, du);
            sink += dst[i & 255];
        }
        t2 = now_ns();
        printf("bench rgba_bilinear_row %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static void svg_over_premul_ref(uint8_t *dst, const uint8_t *src, size_t pixels) {
    for (size_t i = 0; i < pixels; i++, dst += 4u, src += 4u) {
        const unsigned sa = src[3];
        if (!sa) continue;
        const unsigned inv = 255u - sa;
        for (int c = 0; c < 3; c++) {
            dst[c] = (uint8_t)((unsigned)src[c] + ((unsigned)dst[c] * inv + 127u) / 255u);
        }
        dst[3] = (uint8_t)(sa + ((unsigned)dst[3] * inv + 127u) / 255u);
    }
}

static int test_rgba_blend_over_premul(int *out_errors, int *out_max_lsb) {
    static const uint8_t key_alphas[5] = {0u, 1u, 127u, 128u, 255u};
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 65,536 (v, a) sweep: includes sa==0 with non-zero RGB, valid premul (v<=a) vs svg_over, and saturating v>a. */
    {
        const size_t n = 65536u;
        uint8_t *src = (uint8_t *)malloc(n * 4u);
        uint8_t *src_valid = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *dsvg = (uint8_t *)malloc(n * 4u);
        uint8_t *dvgot = (uint8_t *)malloc(n * 4u);
        if (!src || !src_valid || !dref || !dgot || !dsvg || !dvgot) {
            free(src); free(src_valid); free(dref); free(dgot); free(dsvg); free(dvgot);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t v = (uint8_t)(i & 255u);
            const uint8_t a = (uint8_t)((i >> 8) & 255u);
            src[i * 4u + 0] = v;
            src[i * 4u + 1] = (uint8_t)(255u - v);
            src[i * 4u + 2] = (uint8_t)((v * 3u + a) & 255u);
            src[i * 4u + 3] = a;

            src_valid[i * 4u + 0] = (uint8_t)(v <= a ? v : a);
            src_valid[i * 4u + 1] = (uint8_t)((255u - v) <= a ? (255u - v) : a);
            src_valid[i * 4u + 2] = (uint8_t)(((v * 3u) % (a + 1u)));
            src_valid[i * 4u + 3] = a;

            dref[i * 4u + 0] = (uint8_t)((v * 5u + 17u) & 255u);
            dref[i * 4u + 1] = a;
            dref[i * 4u + 2] = (uint8_t)(255u - a);
            dref[i * 4u + 3] = (uint8_t)((v + a) & 255u);
        }
        memcpy(dgot, dref, n * 4u);
        memcpy(dsvg, dref, n * 4u);
        memcpy(dvgot, dref, n * 4u);

        kn_rgba_blend_over_premul_scalar(dref, src, n);
        kn_rgba_blend_over_premul(dgot, src, n);
        svg_over_premul_ref(dsvg, src_valid, n);
        kn_rgba_blend_over_premul(dvgot, src_valid, n);

        for (size_t i = 0; i < n * 4u; i++) {
            const int d1 = abs((int)dgot[i] - (int)dref[i]);
            const int d2 = abs((int)dvgot[i] - (int)dsvg[i]);
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d1 != 0 || d2 != 0) {
                if (errors < 8) {
                    const size_t px = i >> 2;
                    fprintf(stderr, "FAIL rgba_blend_over_premul sweep px=%zu ch=%zu a=%u d1=%d d2=%d ref=%u got=%u svg=%u vgot=%u\n",
                            px, i & 3u, src[px * 4u + 3], d1, d2, dref[i], dgot[i], dsvg[i], dvgot[i]);
                }
                errors++;
            }
        }
        free(src); free(src_valid); free(dref); free(dgot); free(dsvg); free(dvgot);
    }

    /* Counts 0..33, unaligned +1 offsets, 4-byte sentinels, and dst == src aliasing. */
    for (size_t n = 0; n <= 33; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_aref = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_aref || !raw_agot) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *aref = raw_aref + base + 4u;
            uint8_t *agot = raw_agot + base + 4u;

            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_agot + base, sent, 4u);
            memcpy(raw_agot + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < n; i++) {
                const uint8_t sa = (i < 5u) ? key_alphas[i] : (uint8_t)(rng_u32() & 255u);
                const uint8_t da = (i < 5u) ? key_alphas[4u - i] : (uint8_t)(rng_u32() & 255u);
                /* Include non-zero RGB when sa == 0 to verify mask guard. */
                src[i * 4u + 0] = (sa == 0u) ? 200u : (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 1] = (sa == 0u) ? 100u : (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 2] = (sa == 0u) ? 50u  : (uint8_t)(rng_u32() & 255u);
                src[i * 4u + 3] = sa;
                dref[i * 4u + 0] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 1] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 2] = (uint8_t)(rng_u32() & 255u);
                dref[i * 4u + 3] = da;
            }
            if (bytes > 0u) {
                memcpy(dgot, dref, bytes);
                memcpy(aref, src, bytes);
                memcpy(agot, src, bytes);
            }

            kn_rgba_blend_over_premul_scalar(dref, src, n);
            kn_rgba_blend_over_premul(dgot, src, n);
            kn_rgba_blend_over_premul_scalar(aref, aref, n);
            kn_rgba_blend_over_premul(agot, agot, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)aref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_over_premul n=%zu off=%d idx=%zu d1=%d d2=%d\n",
                                n, off, i, d1, d2);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_agot + base, sent, 4u) != 0 ||
                memcmp(raw_agot + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_blend_over_premul sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_aref); free(raw_agot);
        }
    }

    printf("rgba_blend_over_pm: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w18_over_premul(void) {
    static const size_t sizes[] = {1024u, 16384u, 65536u};
    static const int iters[] = {20000, 2000, 500};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const int it = iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx; i++) {
            const uint8_t sa = (uint8_t)(rng_u32() & 255u);
            src[i * 4u + 0] = (uint8_t)((rng_u32() % (sa + 1u)));
            src[i * 4u + 1] = (uint8_t)((rng_u32() % (sa + 1u)));
            src[i * 4u + 2] = (uint8_t)((rng_u32() % (sa + 1u)));
            src[i * 4u + 3] = sa;
            dst[i * 4u + 0] = (uint8_t)(rng_u32() & 255u);
            dst[i * 4u + 1] = (uint8_t)(rng_u32() & 255u);
            dst[i * 4u + 2] = (uint8_t)(rng_u32() & 255u);
            dst[i * 4u + 3] = (uint8_t)(rng_u32() & 255u);
        }
        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_over_premul_scalar(dst, src, npx);
            kn_rgba_blend_over_premul(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_over_premul_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_over_premul(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_over_premul  %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);
        free(src); free(dst);
    }
}

static int test_rgba_blur_h3(int *out_errors, int *out_max_lsb) {
    static const size_t heights[] = {0u, 1u, 2u, 3u, 5u};
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Exhaustive width 0..33 across heights 0,1,2,3,5, unaligned +1 offsets, sentinels. */
    for (size_t hi = 0; hi < sizeof(heights) / sizeof(heights[0]); hi++) {
        const size_t h = heights[hi];
        for (size_t w = 0u; w <= 33u; w++) {
            for (int off = 0; off <= 1; off++) {
                const size_t bytes = w * h * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_src  = (uint8_t *)malloc(alloc);
                uint8_t *raw_dref = (uint8_t *)malloc(alloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
                if (!raw_src || !raw_dref || !raw_dgot) {
                    free(raw_src); free(raw_dref); free(raw_dgot);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *src  = raw_src + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;

                memcpy(raw_src + base, sent, 4u);
                memcpy(raw_src + base + 4u + bytes, sent, 4u);
                memcpy(raw_dref + base, sent, 4u);
                memcpy(raw_dref + base + 4u + bytes, sent, 4u);
                memcpy(raw_dgot + base, sent, 4u);
                memcpy(raw_dgot + base + 4u + bytes, sent, 4u);

                for (size_t i = 0; i < bytes; i++) {
                    src[i] = (uint8_t)((i < 16u) ? ((i & 1u) ? 255u : 0u) : (rng_u32() & 255u));
                }
                if (bytes > 0u) {
                    memset(dref, 0x44, bytes);
                    memset(dgot, 0xbb, bytes);
                }

                kn_rgba_blur_h3_scalar(dref, src, w, h);
                kn_rgba_blur_h3(dgot, src, w, h);

                for (size_t i = 0; i < bytes; i++) {
                    const int d = abs((int)dgot[i] - (int)dref[i]);
                    if (d > max_lsb) max_lsb = d;
                    if (d != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blur_h3 w=%zu h=%zu off=%d idx=%zu ref=%u got=%u\n",
                                    w, h, off, i, dref[i], dgot[i]);
                        }
                        errors++;
                    }
                }
                if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                    memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_dgot + base, sent, 4u) != 0 ||
                    memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blur_h3 sentinel w=%zu h=%zu off=%d\n", w, h, off);
                    errors++;
                }
                free(raw_src); free(raw_dref); free(raw_dgot);
            }
        }
    }

    /* Full 0x00..0xFF channel sweep on a 256x1 impulse/ramp row plus all-255 and checkerboard. */
    {
        const size_t w = 256u;
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        for (size_t x = 0; x < w; x++) {
            src[x * 4u + 0] = (uint8_t)x;
            src[x * 4u + 1] = (uint8_t)(255u - x);
            src[x * 4u + 2] = (uint8_t)((x & 1u) ? 255u : 0u);
            src[x * 4u + 3] = 255u;
        }
        kn_rgba_blur_h3_scalar(dref, src, w, 1u);
        kn_rgba_blur_h3(dgot, src, w, 1u);
        for (size_t i = 0; i < w * 4u; i++) {
            const int d = abs((int)dgot[i] - (int)dref[i]);
            if (d > max_lsb) max_lsb = d;
            if (d != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_blur_h3 sweep idx=%zu ref=%u got=%u\n", i, dref[i], dgot[i]);
                }
                errors++;
            }
        }
        /* All 0xFF must stay 0xFF with exact (+2)>>2 rounding. */
        memset(src, 0xff, sizeof(src));
        kn_rgba_blur_h3(dgot, src, w, 1u);
        for (size_t i = 0; i < w * 4u; i++) {
            if (dgot[i] != 0xffu) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_blur_h3 all255 idx=%zu got=%u\n", i, dgot[i]);
                errors++;
            }
        }
    }

    printf("rgba_blur_h3:     backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_gray_luma(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* 0x00..0xFF sweep across R, G, B, and A with 65,536 combinations. */
    {
        const size_t n = 65536u;
        uint8_t *src  = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *agot = (uint8_t *)malloc(n * 4u);
        if (!src || !dref || !dgot || !agot) {
            free(src); free(dref); free(dgot); free(agot);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t lo = (uint8_t)(i & 255u);
            const uint8_t hi = (uint8_t)((i >> 8) & 255u);
            src[i * 4u + 0] = lo;
            src[i * 4u + 1] = hi;
            src[i * 4u + 2] = (uint8_t)((lo * 7u + hi * 13u) & 255u);
            src[i * 4u + 3] = (uint8_t)(hi ^ lo);
        }
        memcpy(agot, src, n * 4u);
        kn_rgba_gray_luma_scalar(dref, src, n);
        kn_rgba_gray_luma(dgot, src, n);
        kn_rgba_gray_luma(agot, agot, n);

        for (size_t i = 0; i < n * 4u; i++) {
            const int d1 = abs((int)dgot[i] - (int)dref[i]);
            const int d2 = abs((int)agot[i] - (int)dref[i]);
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d1 != 0 || d2 != 0) {
                if (errors < 8) {
                    const size_t px = i >> 2;
                    fprintf(stderr, "FAIL rgba_gray_luma sweep px=%zu ch=%zu rgba=(%u,%u,%u,%u) ref=%u got=%u ali=%u\n",
                            px, i & 3u, src[px * 4u], src[px * 4u + 1], src[px * 4u + 2], src[px * 4u + 3],
                            dref[i], dgot[i], agot[i]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(agot);
    }

    /* Pixel counts 0..33, unaligned +1 offsets, 4-byte sentinels, in-place dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_agot) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *agot = raw_agot + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_agot + base, sent, 4u);
            memcpy(raw_agot + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(agot, src, bytes);
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
            }

            kn_rgba_gray_luma_scalar(dref, src, n);
            kn_rgba_gray_luma(dgot, src, n);
            kn_rgba_gray_luma(agot, agot, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)dref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_gray_luma n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], agot[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_agot + base, sent, 4u) != 0 ||
                memcmp(raw_agot + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_gray_luma sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot);
        }
    }

    /* Check exact endpoints (0,0,0,a)->(0,0,0,a) and (255,255,255,a)->(255,255,255,a). */
    {
        const uint8_t ep[8] = {0u, 0u, 0u, 17u, 255u, 255u, 255u, 213u};
        uint8_t out[8];
        kn_rgba_gray_luma(out, ep, 2u);
        if (memcmp(out, ep, 8u) != 0) {
            fprintf(stderr, "FAIL rgba_gray_luma endpoints\n");
            errors++;
        }
    }

    printf("rgba_gray_luma:   backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w19_img(void) {
    static const size_t sizes[] = {1024u, 16384u, 65536u};
    static const size_t widths[] = {64u, 128u, 256u};
    static const size_t heights[] = {16u, 128u, 256u};
    static const int iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const size_t w = widths[s];
        const size_t h = heights[s];
        const int it = iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blur_h3_scalar(dst, src, w, h);
            kn_rgba_blur_h3(dst, src, w, h);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blur_h3_scalar(dst, src, w, h);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blur_h3(dst, src, w, h);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blur_h3      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        for (int i = 0; i < 10; i++) {
            kn_rgba_gray_luma_scalar(dst, src, npx);
            kn_rgba_gray_luma(dst, src, npx);
        }
        t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_gray_luma_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_gray_luma(dst, src, npx);
            sink += dst[i & 255];
        }
        t2 = now_ns();
        printf("bench rgba_gray_luma    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_gamma_lut(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Multiple LUT shapes: nonlinear gamma, bijection, inverted, constant, extremes. */
    uint8_t luts[5][256];
    for (int i = 0; i < 256; i++) {
        const double x = (double)i / 255.0;
        const int g = (int)(pow(x, 1.0 / 2.2) * 255.0 + 0.5);
        luts[0][i] = (uint8_t)(g < 0 ? 0 : (g > 255 ? 255 : g));
        luts[1][i] = (uint8_t)((i * 197 + 13) & 255);
        luts[2][i] = (uint8_t)(255 - i);
        luts[3][i] = (uint8_t)((i & 1) ? 255 : 0);
        luts[4][i] = (uint8_t)i;
    }

    /* Full 0x00..0xFF sweep across R, G, B, A with every LUT shape (incl. in-place). */
    for (size_t li = 0; li < 5u; li++) {
        const size_t n = 256u;
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t agot[256u * 4u];
        for (size_t i = 0; i < n; i++) {
            src[i * 4u + 0] = (uint8_t)i;
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 37u + 11u) & 255u);
            src[i * 4u + 3] = (uint8_t)((i * 91u + 5u) & 255u);
        }
        memcpy(agot, src, sizeof(src));
        kn_rgba_gamma_lut_scalar(dref, src, n, luts[li]);
        kn_rgba_gamma_lut(dgot, src, n, luts[li]);
        kn_rgba_gamma_lut(agot, agot, n, luts[li]);
        for (size_t i = 0; i < sizeof(src); i++) {
            const int d1 = abs((int)dgot[i] - (int)dref[i]);
            const int d2 = abs((int)agot[i] - (int)dref[i]);
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d1 != 0 || d2 != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_gamma_lut sweep lut=%zu idx=%zu ref=%u got=%u ali=%u\n",
                            li, i, dref[i], dgot[i], agot[i]);
                }
                errors++;
            }
        }
    }

    /* Counts 0..33, unaligned +1 offsets (src/dst and lut), 4-byte sentinels, in-place. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_agot = (uint8_t *)malloc(alloc);
            uint8_t *raw_lut  = (uint8_t *)malloc(256u + 12u);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_agot || !raw_lut) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot); free(raw_lut);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *agot = raw_agot + base + 4u;
            uint8_t *lut  = raw_lut + base + 4u;

            memcpy(raw_lut + base, sent, 4u);
            memcpy(raw_lut + base + 4u + 256u, sent, 4u);
            memcpy(lut, luts[(n + (size_t)off) % 5u], 256u);

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_agot + base, sent, 4u);
            memcpy(raw_agot + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(agot, src, bytes);
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
            }

            kn_rgba_gamma_lut_scalar(dref, src, n, lut);
            kn_rgba_gamma_lut(dgot, src, n, lut);
            kn_rgba_gamma_lut(agot, agot, n, lut);

            for (size_t i = 0; i < bytes; i++) {
                const int d1 = abs((int)dgot[i] - (int)dref[i]);
                const int d2 = abs((int)agot[i] - (int)dref[i]);
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_gamma_lut n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], agot[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_agot + base, sent, 4u) != 0 ||
                memcmp(raw_agot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_lut + base, sent, 4u) != 0 ||
                memcmp(raw_lut + base + 4u + 256u, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_gamma_lut sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_agot); free(raw_lut);
        }
    }

    printf("rgba_gamma_lut:   backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blur_v3(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Widths 0..33, unaligned +1 offsets, sentinels, and edge-clamp aliasing modes. */
    for (size_t w = 0u; w <= 33u; w++) {
        for (int off = 0; off <= 1; off++) {
            for (int mode = 0; mode < 4; mode++) {
                const size_t bytes = w * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_p    = (uint8_t *)malloc(alloc);
                uint8_t *raw_c    = (uint8_t *)malloc(alloc);
                uint8_t *raw_n    = (uint8_t *)malloc(alloc);
                uint8_t *raw_dref = (uint8_t *)malloc(alloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
                if (!raw_p || !raw_c || !raw_n || !raw_dref || !raw_dgot) {
                    free(raw_p); free(raw_c); free(raw_n); free(raw_dref); free(raw_dgot);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *rp   = raw_p + base + 4u;
                uint8_t *rc   = raw_c + base + 4u;
                uint8_t *rn   = raw_n + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;

                memcpy(raw_dref + base, sent, 4u);
                memcpy(raw_dref + base + 4u + bytes, sent, 4u);
                memcpy(raw_dgot + base, sent, 4u);
                memcpy(raw_dgot + base + 4u + bytes, sent, 4u);

                for (size_t i = 0; i < bytes; i++) {
                    rp[i] = (uint8_t)(rng_u32() & 255u);
                    rc[i] = (uint8_t)(rng_u32() & 255u);
                    rn[i] = (uint8_t)(rng_u32() & 255u);
                }
                if (bytes > 0u) {
                    memset(dref, 0x44, bytes);
                    memset(dgot, 0xbb, bytes);
                }

                /* mode 0: distinct rows; 1: row_prev==row_curr; 2: row_next==row_curr; 3: all==row_curr */
                const uint8_t *ap = (mode == 1 || mode == 3) ? rc : rp;
                const uint8_t *an = (mode == 2 || mode == 3) ? rc : rn;

                kn_rgba_blur_v3_scalar(dref, ap, rc, an, w);
                kn_rgba_blur_v3(dgot, ap, rc, an, w);

                for (size_t i = 0; i < bytes; i++) {
                    const int d = abs((int)dgot[i] - (int)dref[i]);
                    if (d > max_lsb) max_lsb = d;
                    if (d != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blur_v3 w=%zu off=%d mode=%d idx=%zu ref=%u got=%u\n",
                                    w, off, mode, i, dref[i], dgot[i]);
                        }
                        errors++;
                    }
                }
                if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                    memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_dgot + base, sent, 4u) != 0 ||
                    memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blur_v3 sentinel w=%zu off=%d mode=%d\n", w, off, mode);
                    errors++;
                }

                /* In-place dst == row_curr check when mode == 1 (row_prev == row_curr == dst). */
                if (mode == 1) {
                    uint8_t *raw_ali = (uint8_t *)malloc(alloc);
                    if (raw_ali) {
                        uint8_t *ali = raw_ali + base + 4u;
                        memcpy(raw_ali + base, sent, 4u);
                        memcpy(raw_ali + base + 4u + bytes, sent, 4u);
                        if (bytes > 0u) memcpy(ali, rc, bytes);
                        kn_rgba_blur_v3(ali, ali, ali, rn, w);
                        for (size_t i = 0; i < bytes; i++) {
                            const int d = abs((int)ali[i] - (int)dref[i]);
                            if (d > max_lsb) max_lsb = d;
                            if (d != 0) {
                                if (errors < 8) {
                                    fprintf(stderr, "FAIL rgba_blur_v3 inplace w=%zu off=%d idx=%zu ref=%u got=%u\n",
                                            w, off, i, dref[i], ali[i]);
                                }
                                errors++;
                            }
                        }
                        if (memcmp(raw_ali + base, sent, 4u) != 0 ||
                            memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                            if (errors < 8) fprintf(stderr, "FAIL rgba_blur_v3 inplace sentinel w=%zu off=%d\n", w, off);
                            errors++;
                        }
                        free(raw_ali);
                    }
                }

                free(raw_p); free(raw_c); free(raw_n); free(raw_dref); free(raw_dgot);
            }
        }
    }

    /* Full 0x00..0xFF sweep + rounding boundary check (+2)>>2 and all-0xFF stability. */
    {
        const size_t w = 256u;
        uint8_t rp[256u * 4u];
        uint8_t rc[256u * 4u];
        uint8_t rn[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        for (size_t x = 0; x < w; x++) {
            rp[x * 4u + 0] = (uint8_t)x;
            rp[x * 4u + 1] = (uint8_t)(255u - x);
            rp[x * 4u + 2] = (uint8_t)((x & 1u) ? 255u : 0u);
            rp[x * 4u + 3] = 255u;

            rc[x * 4u + 0] = (uint8_t)((x * 3u + 1u) & 255u);
            rc[x * 4u + 1] = (uint8_t)x;
            rc[x * 4u + 2] = (uint8_t)(x & 3u);
            rc[x * 4u + 3] = (uint8_t)(255u - (x & 1u));

            rn[x * 4u + 0] = (uint8_t)(255u - x);
            rn[x * 4u + 1] = (uint8_t)((x * 5u + 2u) & 255u);
            rn[x * 4u + 2] = (uint8_t)((x >> 1) & 255u);
            rn[x * 4u + 3] = 0u;
        }
        kn_rgba_blur_v3_scalar(dref, rp, rc, rn, w);
        kn_rgba_blur_v3(dgot, rp, rc, rn, w);
        for (size_t i = 0; i < w * 4u; i++) {
            const int d = abs((int)dgot[i] - (int)dref[i]);
            if (d > max_lsb) max_lsb = d;
            if (d != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_blur_v3 sweep idx=%zu ref=%u got=%u\n", i, dref[i], dgot[i]);
                }
                errors++;
            }
        }
        memset(rp, 0xff, sizeof(rp));
        memset(rc, 0xff, sizeof(rc));
        memset(rn, 0xff, sizeof(rn));
        kn_rgba_blur_v3(dgot, rp, rc, rn, w);
        for (size_t i = 0; i < w * 4u; i++) {
            if (dgot[i] != 0xffu) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_blur_v3 all255 idx=%zu got=%u\n", i, dgot[i]);
                errors++;
            }
        }
    }

    printf("rgba_blur_v3:     backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w20_post(void) {
    static const size_t sizes[] = {1024u, 16384u, 65536u};
    static const int iters[] = {20000, 2000, 500};
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) {
        lut[i] = (uint8_t)(pow((double)i / 255.0, 1.0 / 2.2) * 255.0 + 0.5);
    }

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const int it = iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *rp = (uint8_t *)malloc(npx * 4u);
        uint8_t *rc = (uint8_t *)malloc(npx * 4u);
        uint8_t *rn = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!rp || !rc || !rn || !dst) {
            free(rp); free(rc); free(rn); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            rp[i] = (uint8_t)(rng_u32() & 255u);
            rc[i] = (uint8_t)(rng_u32() & 255u);
            rn[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_gamma_lut_scalar(dst, rc, npx, lut);
            kn_rgba_gamma_lut(dst, rc, npx, lut);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_gamma_lut_scalar(dst, rc, npx, lut);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_gamma_lut(dst, rc, npx, lut);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_gamma_lut    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        for (int i = 0; i < 10; i++) {
            kn_rgba_blur_v3_scalar(dst, rp, rc, rn, npx);
            kn_rgba_blur_v3(dst, rp, rc, rn, npx);
        }
        t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blur_v3_scalar(dst, rp, rc, rn, npx);
            sink += dst[i & 255];
        }
        t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blur_v3(dst, rp, rc, rn, npx);
            sink += dst[i & 255];
        }
        t2 = now_ns();
        printf("bench rgba_blur_v3      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(rp); free(rc); free(rn); free(dst);
    }
}

static int test_rgba_add_sat(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing (dst==a, dst==b, dst==a==b). */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali1 = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali2 = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ali1 || !raw_ali2) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot); free(raw_ali1); free(raw_ali2);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali1 = raw_ali1 + base + 4u;
            uint8_t *ali2 = raw_ali2 + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali1 + base, sent, 4u);
            memcpy(raw_ali1 + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali2 + base, sent, 4u);
            memcpy(raw_ali2 + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali1, a, bytes);
                memcpy(ali2, b, bytes);
            }

            kn_rgba_add_sat_scalar(dref, a, b, n);
            kn_rgba_add_sat(dgot, a, b, n);
            kn_rgba_add_sat(ali1, ali1, b, n);
            kn_rgba_add_sat(ali2, a, ali2, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali1[i] - (int)dref[i]);
                const int d2 = abs((int)ali2[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d0 != 0 || d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_add_sat n=%zu off=%d idx=%zu ref=%u got=%u a1=%u a2=%u\n",
                                n, off, i, dref[i], dgot[i], ali1[i], ali2[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali1 + base, sent, 4u) != 0 ||
                memcmp(raw_ali1 + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali2 + base, sent, 4u) != 0 ||
                memcmp(raw_ali2 + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_add_sat sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot); free(raw_ali1); free(raw_ali2);
        }
    }

    /* Full 0x00..0xFF sweep across saturation boundaries plus dst==a==b. */
    {
        const size_t n = 256u;
        uint8_t a[256u * 4u];
        uint8_t b[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t self_ref[256u * 4u];
        uint8_t self_got[256u * 4u];
        for (size_t i = 0; i < n; i++) {
            a[i * 4u + 0] = (uint8_t)i;
            a[i * 4u + 1] = (uint8_t)(255u - i);
            a[i * 4u + 2] = 0x80u;
            a[i * 4u + 3] = (uint8_t)((i * 17u) & 255u);
            b[i * 4u + 0] = (uint8_t)(255u - i);
            b[i * 4u + 1] = (uint8_t)i;
            b[i * 4u + 2] = (uint8_t)i;
            b[i * 4u + 3] = 0xffu;
        }
        kn_rgba_add_sat_scalar(dref, a, b, n);
        kn_rgba_add_sat(dgot, a, b, n);
        memcpy(self_ref, a, sizeof(a));
        memcpy(self_got, a, sizeof(a));
        kn_rgba_add_sat_scalar(self_ref, self_ref, self_ref, n);
        kn_rgba_add_sat(self_got, self_got, self_got, n);
        for (size_t i = 0; i < n * 4u; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)self_got[i] - (int)self_ref[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_add_sat sweep idx=%zu ref=%u got=%u sref=%u sgot=%u\n",
                            i, dref[i], dgot[i], self_ref[i], self_got[i]);
                }
                errors++;
            }
        }
        /* Check saturation ceiling: 255 + x == 255, 0 + x == x. */
        memset(a, 0xff, sizeof(a));
        kn_rgba_add_sat(dgot, a, b, n);
        for (size_t i = 0; i < n * 4u; i++) {
            if (dgot[i] != 0xffu) { errors++; break; }
        }
        memset(a, 0x00, sizeof(a));
        kn_rgba_add_sat(dgot, a, b, n);
        if (memcmp(dgot, b, sizeof(b)) != 0) errors++;
    }

    printf("rgba_add_sat:     backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_lerp_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t t_sweep[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF sweep over (a, b) for t = 0, 1, 127, 128, 254, 255 plus div255 check. */
    {
        const size_t n = 256u;
        uint8_t a[256u * 4u];
        uint8_t b[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali1[256u * 4u];
        uint8_t ali2[256u * 4u];
        for (size_t i = 0; i < n; i++) {
            a[i * 4u + 0] = (uint8_t)i;
            a[i * 4u + 1] = (uint8_t)(255u - i);
            a[i * 4u + 2] = 0u;
            a[i * 4u + 3] = 255u;
            b[i * 4u + 0] = (uint8_t)(255u - i);
            b[i * 4u + 1] = (uint8_t)i;
            b[i * 4u + 2] = (uint8_t)i;
            b[i * 4u + 3] = (uint8_t)(255u - i);
        }
        for (size_t ti = 0; ti < sizeof(t_sweep) / sizeof(t_sweep[0]); ti++) {
            const uint8_t t = t_sweep[ti];
            memcpy(ali1, a, sizeof(a));
            memcpy(ali2, b, sizeof(b));
            kn_rgba_lerp_u8_scalar(dref, a, b, t, n);
            kn_rgba_lerp_u8(dgot, a, b, t, n);
            kn_rgba_lerp_u8(ali1, ali1, b, t, n);
            kn_rgba_lerp_u8(ali2, a, ali2, t, n);
            for (size_t i = 0; i < n * 4u; i++) {
                const unsigned x = (unsigned)a[i] * (255u - (unsigned)t) + (unsigned)b[i] * (unsigned)t;
                const uint8_t exact = (uint8_t)((x + 128u + ((x + 128u) >> 8)) >> 8);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali1[i] - (int)dref[i]);
                const int d2 = abs((int)ali2[i] - (int)dref[i]);
                const int de = abs((int)dgot[i] - (int)exact);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (de > max_lsb) max_lsb = de;
                if (d0 != 0 || d1 != 0 || d2 != 0 || de != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_lerp_u8 sweep t=%u idx=%zu ref=%u exact=%u got=%u a1=%u a2=%u\n",
                                (unsigned)t, i, dref[i], exact, dgot[i], ali1[i], ali2[i]);
                    }
                    errors++;
                }
            }
            if (t == 0u && memcmp(dgot, a, sizeof(a)) != 0) errors++;
            if (t == 255u && memcmp(dgot, b, sizeof(b)) != 0) errors++;
        }
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing (dst==a, dst==b). */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t t = t_sweep[(n + (size_t)off) % (sizeof(t_sweep) / sizeof(t_sweep[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali1 = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali2 = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ali1 || !raw_ali2) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot); free(raw_ali1); free(raw_ali2);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali1 = raw_ali1 + base + 4u;
            uint8_t *ali2 = raw_ali2 + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali1 + base, sent, 4u);
            memcpy(raw_ali1 + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali2 + base, sent, 4u);
            memcpy(raw_ali2 + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali1, a, bytes);
                memcpy(ali2, b, bytes);
            }

            kn_rgba_lerp_u8_scalar(dref, a, b, t, n);
            kn_rgba_lerp_u8(dgot, a, b, t, n);
            kn_rgba_lerp_u8(ali1, ali1, b, t, n);
            kn_rgba_lerp_u8(ali2, a, ali2, t, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali1[i] - (int)dref[i]);
                const int d2 = abs((int)ali2[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d0 != 0 || d1 != 0 || d2 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_lerp_u8 n=%zu off=%d t=%u idx=%zu ref=%u got=%u a1=%u a2=%u\n",
                                n, off, (unsigned)t, i, dref[i], dgot[i], ali1[i], ali2[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali1 + base, sent, 4u) != 0 ||
                memcmp(raw_ali1 + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali2 + base, sent, 4u) != 0 ||
                memcmp(raw_ali2 + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_lerp_u8 sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot); free(raw_ali1); free(raw_ali2);
        }
    }

    printf("rgba_lerp_u8:     backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w21_blend(void) {
    static const size_t sizes[] = {1024u, 16384u, 65536u};
    static const int iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const size_t npx = sizes[s];
        const int it = iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a = (uint8_t *)malloc(npx * 4u);
        uint8_t *b = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_add_sat_scalar(dst, a, b, npx);
            kn_rgba_add_sat(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_add_sat_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_add_sat(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_add_sat      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        for (int i = 0; i < 10; i++) {
            kn_rgba_lerp_u8_scalar(dst, a, b, 128u, npx);
            kn_rgba_lerp_u8(dst, a, b, 128u, npx);
        }
        t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_u8_scalar(dst, a, b, 128u, npx);
            sink += dst[i & 255];
        }
        t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_u8(dst, a, b, 128u, npx);
            sink += dst[i & 255];
        }
        t2 = now_ns();
        printf("bench rgba_lerp_u8      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static int test_rgba_mul_tint(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t tint_vals[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF sweep across representative uniform tints plus mixed RGBA tints. */
    {
        const size_t n = 256u;
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < n; i++) {
            src[i * 4u + 0] = (uint8_t)i;
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 37u) & 255u);
            src[i * 4u + 3] = (uint8_t)((i ^ 0x5au) & 255u);
        }
        static const uint8_t extra_tints[][4] = {
            {0u, 127u, 254u, 255u},
            {1u, 128u, 255u, 0u},
            {255u, 0u, 128u, 127u}
        };
        const size_t num_uniform = sizeof(tint_vals) / sizeof(tint_vals[0]);
        const size_t num_extra = sizeof(extra_tints) / sizeof(extra_tints[0]);
        for (size_t ti = 0; ti < num_uniform + num_extra; ti++) {
            uint8_t tint[4];
            if (ti < num_uniform) {
                tint[0] = tint[1] = tint[2] = tint[3] = tint_vals[ti];
            } else {
                memcpy(tint, extra_tints[ti - num_uniform], 4u);
            }
            memcpy(ali, src, sizeof(src));
            kn_rgba_mul_tint_scalar(dref, src, tint, n);
            kn_rgba_mul_tint(dgot, src, tint, n);
            kn_rgba_mul_tint(ali, ali, tint, n);
            for (size_t i = 0; i < n * 4u; i++) {
                const unsigned x = (unsigned)src[i] * (unsigned)tint[i & 3u] + 128u;
                const uint8_t exact = (uint8_t)((x + (x >> 8)) >> 8);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                const int de = abs((int)dgot[i] - (int)exact);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (de > max_lsb) max_lsb = de;
                if (d0 != 0 || d1 != 0 || de != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_mul_tint sweep ti=%zu idx=%zu ref=%u exact=%u got=%u ali=%u\n",
                                ti, i, dref[i], exact, dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (ti < num_uniform && tint_vals[ti] == 0u) {
                for (size_t i = 0; i < n * 4u; i++) {
                    if (dgot[i] != 0u) { errors++; break; }
                }
            }
            if (ti < num_uniform && tint_vals[ti] == 255u) {
                if (memcmp(dgot, src, sizeof(src)) != 0) errors++;
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            uint8_t raw_tint[6];
            raw_tint[0] = 0xa5u;
            uint8_t *tint = raw_tint + 1u + (size_t)off;
            tint[0] = tint_vals[(n + (size_t)off) % 6u];
            tint[1] = tint_vals[(n + 1u) % 6u];
            tint[2] = tint_vals[(n + 3u) % 6u];
            tint[3] = tint_vals[(n + 5u) % 6u];

            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_mul_tint_scalar(dref, src, tint, n);
            kn_rgba_mul_tint(dgot, src, tint, n);
            kn_rgba_mul_tint(ali, ali, tint, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_mul_tint n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_mul_tint sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_mul_tint:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec2_dot_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 pairs, unaligned +1 float offsets (4-byte aligned, non-16/32B aligned),
     * 4-byte sentinels, aliasing (out==a, out==b). */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t max_off = 4u;
            const size_t in_bytes = n * 2u * sizeof(float);
            const size_t out_bytes = n * sizeof(float);
            const size_t in_alloc = in_bytes + max_off + 8u;
            const size_t out_alloc = out_bytes + max_off + 8u;
            uint8_t *raw_a    = (uint8_t *)malloc(in_alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(in_alloc);
            uint8_t *raw_ref  = (uint8_t *)malloc(out_alloc);
            uint8_t *raw_got  = (uint8_t *)malloc(out_alloc);
            uint8_t *raw_alia = (uint8_t *)malloc(in_alloc);
            uint8_t *raw_alib = (uint8_t *)malloc(in_alloc);
            if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_alia || !raw_alib) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_alia); free(raw_alib);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *a    = (float *)(raw_a + base + 4u);
            float *b    = (float *)(raw_b + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *alia = (float *)(raw_alia + base + 4u);
            float *alib = (float *)(raw_alib + base + 4u);

            memcpy(raw_ref + base, sent, 4u);
            memcpy(raw_ref + base + 4u + out_bytes, sent, 4u);
            memcpy(raw_got + base, sent, 4u);
            memcpy(raw_got + base + 4u + out_bytes, sent, 4u);
            memcpy(raw_alia + base, sent, 4u);
            memcpy(raw_alia + base + 4u + in_bytes, sent, 4u);
            memcpy(raw_alib + base, sent, 4u);
            memcpy(raw_alib + base + 4u + in_bytes, sent, 4u);

            for (size_t i = 0; i < n * 2u; i++) {
                a[i] = rng_f32(-50.0f, 50.0f);
                b[i] = rng_f32(-50.0f, 50.0f);
            }
            if (n > 0u) {
                memset(dref, 0x44, out_bytes);
                memset(dgot, 0xbb, out_bytes);
                memcpy(alia, a, in_bytes);
                memcpy(alib, b, in_bytes);
            }

            kn_vec2_dot_batch_scalar(dref, a, b, n);
            kn_vec2_dot_batch(dgot, a, b, n);
            kn_vec2_dot_batch(alia, alia, b, n);
            kn_vec2_dot_batch(alib, a, alib, n);

            for (size_t i = 0; i < n; i++) {
                const float term_sum = fabsf(a[i * 2u + 0] * b[i * 2u + 0]) +
                                       fabsf(a[i * 2u + 1] * b[i * 2u + 1]);
                const float denom = fmaxf(1.0f, term_sum);
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(alia[i] - dref[i]) / denom;
                const float rel2 = fabsf(alib[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (rel2 > max_rel) max_rel = rel2;
                if (rel0 > 0.0f || rel1 > 0.0f || rel2 > 0.0f) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_dot_batch n=%zu off=%d i=%zu ref=%g got=%g alia=%g alib=%g\n",
                                n, off, i, dref[i], dgot[i], alia[i], alib[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_ref + base, sent, 4u) != 0 ||
                memcmp(raw_ref + base + 4u + out_bytes, sent, 4u) != 0 ||
                memcmp(raw_got + base, sent, 4u) != 0 ||
                memcmp(raw_got + base + 4u + out_bytes, sent, 4u) != 0 ||
                memcmp(raw_alia + base, sent, 4u) != 0 ||
                memcmp(raw_alia + base + 4u + in_bytes, sent, 4u) != 0 ||
                memcmp(raw_alib + base, sent, 4u) != 0 ||
                memcmp(raw_alib + base + 4u + in_bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL vec2_dot_batch sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_alia); free(raw_alib);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, +0.0, -0.0, Inf-Inf, Inf*0. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const size_t n = 19u;
        float a[19u * 2u] = {
            nz,   nz,     /* 0: (-0)*0 + (-0)*0 = -0 */
            pz,   nz,     /* 1: (+0)*0 + (-0)*0 = +0 */
            nz,   pz,     /* 2: (-0)*0 + (+0)*0 = +0 */
            qnan, 1.0f,   /* 3: NaN */
            1.0f, qnan,   /* 4: NaN */
            pinf, 1.0f,   /* 5: +Inf */
            ninf, 1.0f,   /* 6: -Inf */
            pinf, ninf,   /* 7: Inf + (-Inf) = NaN */
            pinf, 0.0f,   /* 8: Inf * 0 = NaN */
            1e30f, 1e30f, /* 9: overflow to +Inf */
            -1e30f, 1e30f,/* 10: overflow to -Inf */
            1e-25f, 1e-25f,/* 11: subnormal/tiny product */
            nz,   1.0f,   /* 12: (-0)*(-1) + 1*0 = +0 */
            nz,   nz,     /* 13: (-0)*1 + (-0)*1 = -0 */
            3.0f, 4.0f,   /* 14: 25 */
            -3.0f, 4.0f,  /* 15: 7 */
            qnan, pinf,   /* 16: NaN */
            ninf, ninf,   /* 17: +Inf */
            pz,   pz      /* 18: +0 */
        };
        float b[19u * 2u] = {
            pz,   pz,
            pz,   pz,
            pz,   pz,
            2.0f, 3.0f,
            2.0f, 3.0f,
            2.0f, 3.0f,
            2.0f, 3.0f,
            1.0f, 1.0f,
            0.0f, 1.0f,
            1e20f, 1e20f,
            1e20f, 1e20f,
            1e-25f, 1e-25f,
            -1.0f, 0.0f,
            1.0f, 1.0f,
            3.0f, 4.0f,
            3.0f, 4.0f,
            1.0f, 1.0f,
            ninf, 1.0f,
            nz,   nz
        };
        float dref[19], dgot[19], alia[19 * 2], alib[19 * 2];
        memcpy(alia, a, sizeof(a));
        memcpy(alib, b, sizeof(b));
        kn_vec2_dot_batch_scalar(dref, a, b, n);
        kn_vec2_dot_batch(dgot, a, b, n);
        kn_vec2_dot_batch(alia, alia, b, n);
        kn_vec2_dot_batch(alib, a, alib, n);

        for (size_t i = 0; i < n; i++) {
            int bad = 0;
            if (isnan(dref[i])) {
                bad = (!isnan(dgot[i]) || !isnan(alia[i]) || !isnan(alib[i]));
            } else {
                uint32_t br, bg, b1, b2;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&b1, &alia[i], 4u);
                memcpy(&b2, &alib[i], 4u);
                bad = (br != bg || br != b1 || br != b2);
            }
            if (bad) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec2_dot_batch special i=%zu ref=%g got=%g alia=%g alib=%g\n",
                            i, dref[i], dgot[i], alia[i], alib[i]);
                }
                errors++;
            }
        }
    }

    printf("vec2_dot_batch:   backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w22(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};
    static const uint8_t tint[4] = {200u, 150u, 100u, 255u};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_mul_tint_scalar(dst, src, tint, npx);
            kn_rgba_mul_tint(dst, src, tint, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_mul_tint_scalar(dst, src, tint, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_mul_tint(dst, src, tint, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_mul_tint     %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t pair_sizes[] = {256u, 4096u, 16384u};
    static const int pair_iters[] = {40000, 4000, 1000};
    for (size_t s = 0; s < sizeof(pair_sizes) / sizeof(pair_sizes[0]); s++) {
        const size_t n = pair_sizes[s];
        const int it = pair_iters[s];
        float *a = (float *)malloc(n * 2u * sizeof(float));
        float *b = (float *)malloc(n * 2u * sizeof(float));
        float *out = (float *)malloc(n * sizeof(float));
        if (!a || !b || !out) {
            free(a); free(b); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 2u; i++) {
            a[i] = rng_f32(-10.0f, 10.0f);
            b[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec2_dot_batch_scalar(out, a, b, n);
            kn_vec2_dot_batch(out, a, b, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_dot_batch_scalar(out, a, b, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_dot_batch(out, a, b, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec2_dot_batch  %5zu pairs:         scalar=%.3f ns/pr simd=%.3f ns/pr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(a); free(b); free(out);
    }
}

static int test_rgba_alpha_scale(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t scales[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Exhaustive 0x00..0xFF alpha sweep across scale=0/1/127/128/254/255. */
    {
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < 256u; i++) {
            src[i * 4u + 0] = (uint8_t)((i * 7u + 13u) & 255u);
            src[i * 4u + 1] = (uint8_t)((i * 11u + 29u) & 255u);
            src[i * 4u + 2] = (uint8_t)((i * 17u + 53u) & 255u);
            src[i * 4u + 3] = (uint8_t)i;
        }
        for (size_t si = 0; si < sizeof(scales) / sizeof(scales[0]); si++) {
            const uint8_t sc = scales[si];
            memset(dref, 0x44, sizeof(dref));
            memset(dgot, 0xbb, sizeof(dgot));
            memcpy(ali, src, sizeof(src));
            kn_rgba_alpha_scale_scalar(dref, src, sc, 256u);
            kn_rgba_alpha_scale(dgot, src, sc, 256u);
            kn_rgba_alpha_scale(ali, ali, sc, 256u);
            for (size_t i = 0; i < 256u; i++) {
                const size_t off = i * 4u;
                const unsigned exp_a = ((unsigned)i * (unsigned)sc + 128u);
                const uint8_t exp_a8 = (uint8_t)((exp_a + (exp_a >> 8)) >> 8);
                if (dref[off + 3] != exp_a8 ||
                    dgot[off + 0] != src[off + 0] || dgot[off + 1] != src[off + 1] ||
                    dgot[off + 2] != src[off + 2] || dgot[off + 3] != exp_a8 ||
                    ali[off + 0] != src[off + 0] || ali[off + 1] != src[off + 1] ||
                    ali[off + 2] != src[off + 2] || ali[off + 3] != exp_a8) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_alpha_scale sweep sc=%u a=%zu exp=%u ref=%u got=%u ali=%u\n",
                                (unsigned)sc, i, (unsigned)exp_a8, dref[off + 3], dgot[off + 3], ali[off + 3]);
                    }
                    errors++;
                }
                for (size_t c = 0; c < 4u; c++) {
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)ali[off + c] - (int)dref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                }
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t sc = scales[(n + (size_t)off) % (sizeof(scales) / sizeof(scales[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_alpha_scale_scalar(dref, src, sc, n);
            kn_rgba_alpha_scale(dgot, src, sc, n);
            kn_rgba_alpha_scale(ali, ali, sc, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_alpha_scale n=%zu off=%d sc=%u idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, (unsigned)sc, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_alpha_scale sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_alpha_scale: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec2_len_sq_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 pairs, unaligned +1 float offsets, 4-byte sentinels, aliasing out==v. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t max_off = 4u;
            const size_t in_bytes = n * 2u * sizeof(float);
            const size_t out_bytes = n * sizeof(float);
            const size_t in_alloc = in_bytes + max_off + 8u;
            const size_t out_alloc = out_bytes + max_off + 8u;
            uint8_t *raw_v   = (uint8_t *)malloc(in_alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(out_alloc);
            uint8_t *raw_got = (uint8_t *)malloc(out_alloc);
            uint8_t *raw_ali = (uint8_t *)malloc(in_alloc);
            if (!raw_v || !raw_ref || !raw_got || !raw_ali) {
                free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *v    = (float *)(raw_v + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *ali  = (float *)(raw_ali + base + 4u);

            memcpy(raw_ref + base, sent, 4u);
            memcpy(raw_ref + base + 4u + out_bytes, sent, 4u);
            memcpy(raw_got + base, sent, 4u);
            memcpy(raw_got + base + 4u + out_bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + in_bytes, sent, 4u);

            for (size_t i = 0; i < n * 2u; i++) {
                v[i] = rng_f32(-50.0f, 50.0f);
            }
            if (n > 0u) {
                memset(dref, 0x44, out_bytes);
                memset(dgot, 0xbb, out_bytes);
                memcpy(ali, v, in_bytes);
            }

            kn_vec2_len_sq_batch_scalar(dref, v, n);
            kn_vec2_len_sq_batch(dgot, v, n);
            kn_vec2_len_sq_batch(ali, ali, n);

            for (size_t i = 0; i < n; i++) {
                uint32_t br, bg, ba;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ali[i], 4u);
                const float term_sum = v[i * 2u + 0] * v[i * 2u + 0] +
                                       v[i * 2u + 1] * v[i * 2u + 1];
                const float denom = fmaxf(1.0f, term_sum);
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(ali[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (br != bg || br != ba) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_len_sq_batch n=%zu off=%d i=%zu ref=%g got=%g ali=%g\n",
                                n, off, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_ref + base, sent, 4u) != 0 ||
                memcmp(raw_ref + base + 4u + out_bytes, sent, 4u) != 0 ||
                memcmp(raw_got + base, sent, 4u) != 0 ||
                memcmp(raw_got + base + 4u + out_bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + in_bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL vec2_len_sq_batch sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, +0.0, -0.0, subnormals, overflow. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 17u;
        float v[17u * 2u] = {
            pz,    pz,      /* 0: +0 */
            nz,    nz,      /* 1: (-0)^2 + (-0)^2 = +0 */
            nz,    pz,      /* 2: +0 */
            pz,    nz,      /* 3: +0 */
            qnan,  1.0f,    /* 4: NaN */
            1.0f,  qnan,    /* 5: NaN */
            qnan,  pinf,    /* 6: NaN */
            pinf,  qnan,    /* 7: NaN */
            pinf,  0.0f,    /* 8: +Inf */
            ninf,  0.0f,    /* 9: +Inf */
            pinf,  ninf,    /* 10: +Inf */
            1e20f, 1e20f,   /* 11: overflow to +Inf */
            -1e20f, 1e19f,  /* 12: overflow to +Inf */
            sub,   sub,     /* 13: subnormal square underflows to +0 */
            1e-20f, 1e-20f, /* 14: tiny subnormal sum */
            3.0f,  4.0f,    /* 15: 25 */
            -3.0f, -4.0f    /* 16: 25 */
        };
        float dref[17], dgot[17], ali[17 * 2];
        memcpy(ali, v, sizeof(v));
        kn_vec2_len_sq_batch_scalar(dref, v, n);
        kn_vec2_len_sq_batch(dgot, v, n);
        kn_vec2_len_sq_batch(ali, ali, n);

        for (size_t i = 0; i < n; i++) {
            uint32_t br, bg, ba;
            memcpy(&br, &dref[i], 4u);
            memcpy(&bg, &dgot[i], 4u);
            memcpy(&ba, &ali[i], 4u);
            if (isnan(dref[i])) {
                if (!isnan(dgot[i]) || !isnan(ali[i])) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_len_sq_batch NaN i=%zu ref=%g got=%g ali=%g\n",
                                i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            } else if (br != bg || br != ba) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec2_len_sq_batch special i=%zu ref=0x%08x got=0x%08x ali=0x%08x\n",
                            i, br, bg, ba);
                }
                errors++;
            }
        }
    }

    printf("vec2_len_sq_batch:backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w23(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};
    const uint8_t scale = 180u;

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_alpha_scale_scalar(dst, src, scale, npx);
            kn_rgba_alpha_scale(dst, src, scale, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_alpha_scale_scalar(dst, src, scale, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_alpha_scale(dst, src, scale, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_alpha_scale  %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t pair_sizes[] = {256u, 4096u, 16384u};
    static const int pair_iters[] = {40000, 4000, 1000};
    for (size_t s = 0; s < sizeof(pair_sizes) / sizeof(pair_sizes[0]); s++) {
        const size_t n = pair_sizes[s];
        const int it = pair_iters[s];
        float *v = (float *)malloc(n * 2u * sizeof(float));
        float *out = (float *)malloc(n * sizeof(float));
        if (!v || !out) {
            free(v); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 2u; i++) {
            v[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec2_len_sq_batch_scalar(out, v, n);
            kn_vec2_len_sq_batch(out, v, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_len_sq_batch_scalar(out, v, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_len_sq_batch(out, v, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec2_len_sq_batch %5zu pairs:       scalar=%.3f ns/pr simd=%.3f ns/pr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(v); free(out);
    }
}

static int test_rgba_invert_rgb(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF channel sweep across all 4 bytes. */
    {
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < 256u; i++) {
            src[i * 4u + 0] = (uint8_t)i;
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 73u + 19u) & 255u);
            src[i * 4u + 3] = (uint8_t)((i * 131u + 7u) & 255u);
        }
        memset(dref, 0x44, sizeof(dref));
        memset(dgot, 0xbb, sizeof(dgot));
        memcpy(ali, src, sizeof(src));
        kn_rgba_invert_rgb_scalar(dref, src, 256u);
        kn_rgba_invert_rgb(dgot, src, 256u);
        kn_rgba_invert_rgb(ali, ali, 256u);
        for (size_t i = 0; i < 256u; i++) {
            const size_t off = i * 4u;
            const uint8_t er = (uint8_t)(src[off + 0] ^ 0xffu);
            const uint8_t eg = (uint8_t)(src[off + 1] ^ 0xffu);
            const uint8_t eb = (uint8_t)(src[off + 2] ^ 0xffu);
            const uint8_t ea = src[off + 3];
            if (dref[off + 0] != er || dref[off + 1] != eg || dref[off + 2] != eb || dref[off + 3] != ea ||
                dgot[off + 0] != er || dgot[off + 1] != eg || dgot[off + 2] != eb || dgot[off + 3] != ea ||
                ali[off + 0] != er  || ali[off + 1] != eg  || ali[off + 2] != eb  || ali[off + 3] != ea) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_invert_rgb sweep i=%zu exp=%u,%u,%u,%u got=%u,%u,%u,%u ali=%u,%u,%u,%u\n",
                            i, er, eg, eb, ea,
                            dgot[off + 0], dgot[off + 1], dgot[off + 2], dgot[off + 3],
                            ali[off + 0], ali[off + 1], ali[off + 2], ali[off + 3]);
                }
                errors++;
            }
            for (size_t c = 0; c < 4u; c++) {
                const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                const int d1 = abs((int)ali[off + c] - (int)dref[off + c]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_invert_rgb_scalar(dref, src, n);
            kn_rgba_invert_rgb(dgot, src, n);
            kn_rgba_invert_rgb(ali, ali, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_invert_rgb n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_invert_rgb sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_invert_rgb:  backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec2_norm_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 pairs, unaligned +1 float offsets, 4-byte sentinels, aliasing out==v. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t max_off = 4u;
            const size_t bytes = n * 2u * sizeof(float);
            const size_t alloc = bytes + max_off + 8u;
            uint8_t *raw_v   = (uint8_t *)malloc(alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(alloc);
            uint8_t *raw_got = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali = (uint8_t *)malloc(alloc);
            if (!raw_v || !raw_ref || !raw_got || !raw_ali) {
                free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *v    = (float *)(raw_v + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *ali  = (float *)(raw_ali + base + 4u);

            memcpy(raw_ref + base, sent, 4u);
            memcpy(raw_ref + base + 4u + bytes, sent, 4u);
            memcpy(raw_got + base, sent, 4u);
            memcpy(raw_got + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < n * 2u; i++) {
                v[i] = rng_f32(-50.0f, 50.0f);
            }
            if (n >= 2u) {
                v[0] = 0.0f; v[1] = 0.0f;
                v[2] = -0.0f; v[3] = 0.0f;
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, v, bytes);
            }

            kn_vec2_norm_batch_scalar(dref, v, n);
            kn_vec2_norm_batch(dgot, v, n);
            kn_vec2_norm_batch(ali, ali, n);

            for (size_t i = 0; i < n * 2u; i++) {
                uint32_t br, bg, ba;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ali[i], 4u);
                if (isnan(dref[i])) {
                    if (!isnan(dgot[i]) || !isnan(ali[i])) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL vec2_norm_batch NaN n=%zu off=%d i=%zu ref=%g got=%g ali=%g\n",
                                    n, off, i, dref[i], dgot[i], ali[i]);
                        }
                        errors++;
                    }
                    continue;
                }
                const float denom = fmaxf(1.0f, fabsf(dref[i]));
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(ali[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (br != bg || br != ba) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_norm_batch n=%zu off=%d i=%zu ref=0x%08x(%g) got=0x%08x(%g) ali=0x%08x(%g)\n",
                                n, off, i, br, dref[i], bg, dgot[i], ba, ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_ref + base, sent, 4u) != 0 ||
                memcmp(raw_ref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_got + base, sent, 4u) != 0 ||
                memcmp(raw_got + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL vec2_norm_batch sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
        }
    }

    /* Special IEEE-754 cases: zero, -0.0, tiny, subnormal, huge, Inf, NaN. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 19u;
        float v[19u * 2u] = {
            pz,     pz,       /* 0: {+0, +0} */
            nz,     nz,       /* 1: {+0, +0} */
            nz,     pz,       /* 2: {+0, +0} */
            pz,     nz,       /* 3: {+0, +0} */
            sub,    sub,      /* 4: underflows to 0 -> {+0, +0} */
            1e-25f, 1e-25f,   /* 5: underflows to 0 -> {+0, +0} */
            1e-20f, 1e-20f,   /* 6: tiny subnormal sum > 0 */
            1e-18f, 0.0f,     /* 7: {1, 0} */
            1e20f,  1e20f,    /* 8: overflow lsq -> +Inf -> {0, 0} */
            -1e20f, 1e19f,    /* 9: overflow lsq -> +Inf -> {-0, 0} */
            pinf,   0.0f,     /* 10: {NaN, 0} */
            ninf,   1.0f,     /* 11: {NaN, 0} */
            pinf,   ninf,     /* 12: {NaN, NaN} */
            qnan,   1.0f,     /* 13: lsq=NaN -> {+0, +0} */
            1.0f,   qnan,     /* 14: lsq=NaN -> {+0, +0} */
            qnan,   pinf,     /* 15: lsq=NaN -> {+0, +0} */
            3.0f,   4.0f,     /* 16: {0.6, 0.8} */
            -3.0f,  4.0f,     /* 17: {-0.6, 0.8} */
            nz,     5.0f      /* 18: {-0.0, 1.0} */
        };
        float dref[19 * 2], dgot[19 * 2], ali[19 * 2];
        memcpy(ali, v, sizeof(v));
        kn_vec2_norm_batch_scalar(dref, v, n);
        kn_vec2_norm_batch(dgot, v, n);
        kn_vec2_norm_batch(ali, ali, n);

        for (size_t i = 0; i < n * 2u; i++) {
            uint32_t br, bg, ba;
            memcpy(&br, &dref[i], 4u);
            memcpy(&bg, &dgot[i], 4u);
            memcpy(&ba, &ali[i], 4u);
            if (isnan(dref[i])) {
                if (!isnan(dgot[i]) || !isnan(ali[i])) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_norm_batch special NaN i=%zu ref=%g got=%g ali=%g\n",
                                i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            } else if (br != bg || br != ba) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec2_norm_batch special i=%zu ref=0x%08x got=0x%08x ali=0x%08x\n",
                            i, br, bg, ba);
                }
                errors++;
            }
        }
    }

    printf("vec2_norm_batch:  backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w24(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_invert_rgb_scalar(dst, src, npx);
            kn_rgba_invert_rgb(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_invert_rgb_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_invert_rgb(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_invert_rgb   %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t pair_sizes[] = {256u, 4096u, 16384u};
    static const int pair_iters[] = {40000, 4000, 1000};
    for (size_t s = 0; s < sizeof(pair_sizes) / sizeof(pair_sizes[0]); s++) {
        const size_t n = pair_sizes[s];
        const int it = pair_iters[s];
        float *v = (float *)malloc(n * 2u * sizeof(float));
        float *out = (float *)malloc(n * 2u * sizeof(float));
        if (!v || !out) {
            free(v); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 2u; i++) {
            v[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec2_norm_batch_scalar(out, v, n);
            kn_vec2_norm_batch(out, v, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_norm_batch_scalar(out, v, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_norm_batch(out, v, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec2_norm_batch   %5zu pairs:       scalar=%.3f ns/pr simd=%.3f ns/pr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(v); free(out);
    }
}

static int test_rgba_threshold_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t thresh_vals[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF alpha sweep across thresh = 0/1/127/128/254/255. */
    for (size_t ti = 0; ti < sizeof(thresh_vals) / sizeof(thresh_vals[0]); ti++) {
        const uint8_t thresh = thresh_vals[ti];
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < 256u; i++) {
            src[i * 4u + 0] = (uint8_t)((i * 73u + 19u) & 255u);
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 131u + 7u) & 255u);
            src[i * 4u + 3] = (uint8_t)i;
        }
        memset(dref, 0x44, sizeof(dref));
        memset(dgot, 0xbb, sizeof(dgot));
        memcpy(ali, src, sizeof(src));
        kn_rgba_threshold_alpha_scalar(dref, src, thresh, 256u);
        kn_rgba_threshold_alpha(dgot, src, thresh, 256u);
        kn_rgba_threshold_alpha(ali, ali, thresh, 256u);
        for (size_t i = 0; i < 256u; i++) {
            const size_t off = i * 4u;
            const uint8_t ea = (src[off + 3] >= thresh) ? 255u : 0u;
            if (dref[off + 0] != src[off + 0] || dref[off + 1] != src[off + 1] ||
                dref[off + 2] != src[off + 2] || dref[off + 3] != ea ||
                dgot[off + 0] != src[off + 0] || dgot[off + 1] != src[off + 1] ||
                dgot[off + 2] != src[off + 2] || dgot[off + 3] != ea ||
                ali[off + 0]  != src[off + 0] || ali[off + 1]  != src[off + 1] ||
                ali[off + 2]  != src[off + 2] || ali[off + 3]  != ea) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_threshold_alpha sweep th=%u a=%zu ref=%u got=%u ali=%u\n",
                            (unsigned)thresh, i, dref[off + 3], dgot[off + 3], ali[off + 3]);
                }
                errors++;
            }
            for (size_t c = 0; c < 4u; c++) {
                const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                const int d1 = abs((int)ali[off + c] - (int)dref[off + c]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t thresh = thresh_vals[(n + (size_t)off) % (sizeof(thresh_vals) / sizeof(thresh_vals[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_threshold_alpha_scalar(dref, src, thresh, n);
            kn_rgba_threshold_alpha(dgot, src, thresh, n);
            kn_rgba_threshold_alpha(ali, ali, thresh, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_threshold_alpha n=%zu off=%d th=%u idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, (unsigned)thresh, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_threshold_alpha sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_threshold_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec2_lerp_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const float t_vals[] = {0.0f, 0.25f, 0.5f, 1.0f};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 pairs, unaligned +1 float offsets, 4-byte sentinels, aliasing out==a, out==b, out==a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const float t = t_vals[(n + (size_t)off) % (sizeof(t_vals) / sizeof(t_vals[0]))];
            const size_t max_off = 4u;
            const size_t bytes = n * 2u * sizeof(float);
            const size_t alloc = bytes + max_off + 8u;
            uint8_t *raw_a   = (uint8_t *)malloc(alloc);
            uint8_t *raw_b   = (uint8_t *)malloc(alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(alloc);
            uint8_t *raw_got = (uint8_t *)malloc(alloc);
            uint8_t *raw_aa  = (uint8_t *)malloc(alloc);
            uint8_t *raw_ab  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aab = (uint8_t *)malloc(alloc);
            uint8_t *raw_rs  = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_aa || !raw_ab || !raw_aab || !raw_rs) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_aa); free(raw_ab); free(raw_aab); free(raw_rs);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *a    = (float *)(raw_a + base + 4u);
            float *b    = (float *)(raw_b + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *aa   = (float *)(raw_aa + base + 4u);
            float *ab   = (float *)(raw_ab + base + 4u);
            float *aab  = (float *)(raw_aab + base + 4u);
            float *rs   = (float *)(raw_rs + base + 4u);

            uint8_t *sent_bufs[6] = {raw_ref, raw_got, raw_aa, raw_ab, raw_aab, raw_rs};
            for (int k = 0; k < 6; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < n * 2u; i++) {
                a[i] = rng_f32(-50.0f, 50.0f);
                b[i] = rng_f32(-50.0f, 50.0f);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(aa, a, bytes);
                memcpy(ab, b, bytes);
                memcpy(aab, a, bytes);
                memset(rs, 0x77, bytes);
            }

            kn_vec2_lerp_batch_scalar(dref, a, b, t, n);
            kn_vec2_lerp_batch(dgot, a, b, t, n);
            kn_vec2_lerp_batch(aa, aa, b, t, n);
            kn_vec2_lerp_batch(ab, a, ab, t, n);
            kn_vec2_lerp_batch_scalar(rs, a, a, t, n);
            kn_vec2_lerp_batch(aab, aab, aab, t, n);

            for (size_t i = 0; i < n * 2u; i++) {
                uint32_t br, bg, baa, bab, brs, baab;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&baa, &aa[i], 4u);
                memcpy(&bab, &ab[i], 4u);
                memcpy(&brs, &rs[i], 4u);
                memcpy(&baab, &aab[i], 4u);
                const float denom = fmaxf(1.0f, fabsf(dref[i]));
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(aa[i] - dref[i]) / denom;
                const float rel2 = fabsf(ab[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (rel2 > max_rel) max_rel = rel2;
                if (br != bg || br != baa || br != bab || brs != baab) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_lerp_batch n=%zu off=%d t=%g i=%zu ref=0x%08x got=0x%08x aa=0x%08x ab=0x%08x rs=0x%08x aab=0x%08x\n",
                                n, off, t, i, br, bg, baa, bab, brs, baab);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 6; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL vec2_lerp_batch sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
            free(raw_aa); free(raw_ab); free(raw_aab); free(raw_rs);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, subnormals, -0.0/+0.0 across t=0/0.25/0.5/1.0. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 10u;
        float a[10u * 2u] = {
            pz,    nz,
            nz,    pz,
            qnan,  1.0f,
            1.0f,  qnan,
            pinf,  ninf,
            pinf,  pinf,
            sub,   -sub,
            1e38f, -1e38f,
            -3.5f, 7.25f,
            0.0f,  -0.0f
        };
        float b[10u * 2u] = {
            nz,    nz,
            pz,    pz,
            1.0f,  qnan,
            qnan,  1.0f,
            ninf,  pinf,
            pinf,  ninf,
            -sub,  sub,
            -1e38f, 1e38f,
            4.5f,  -2.75f,
            sub,   -sub
        };
        for (size_t ti = 0; ti < sizeof(t_vals) / sizeof(t_vals[0]); ti++) {
            const float t = t_vals[ti];
            float dref[20], dgot[20], aa[20], ab[20];
            memcpy(aa, a, sizeof(a));
            memcpy(ab, b, sizeof(b));
            kn_vec2_lerp_batch_scalar(dref, a, b, t, n);
            kn_vec2_lerp_batch(dgot, a, b, t, n);
            kn_vec2_lerp_batch(aa, aa, b, t, n);
            kn_vec2_lerp_batch(ab, a, ab, t, n);
            for (size_t i = 0; i < n * 2u; i++) {
                uint32_t br, bg, baa, bab;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&baa, &aa[i], 4u);
                memcpy(&bab, &ab[i], 4u);
                if (isnan(dref[i])) {
                    if (!isnan(dgot[i]) || !isnan(aa[i]) || !isnan(ab[i])) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL vec2_lerp_batch special NaN t=%g i=%zu ref=%g got=%g aa=%g ab=%g\n",
                                    t, i, dref[i], dgot[i], aa[i], ab[i]);
                        }
                        errors++;
                    }
                } else if (br != bg || br != baa || br != bab) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec2_lerp_batch special t=%g i=%zu ref=0x%08x got=0x%08x aa=0x%08x ab=0x%08x\n",
                                t, i, br, bg, baa, bab);
                    }
                    errors++;
                }
            }
        }
    }

    printf("vec2_lerp_batch:      backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w25(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};
    const uint8_t thresh = 128u;

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_threshold_alpha_scalar(dst, src, thresh, npx);
            kn_rgba_threshold_alpha(dst, src, thresh, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_threshold_alpha_scalar(dst, src, thresh, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_threshold_alpha(dst, src, thresh, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_threshold_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t pair_sizes[] = {256u, 4096u, 16384u};
    static const int pair_iters[] = {40000, 4000, 1000};
    const float t = 0.37f;
    for (size_t s = 0; s < sizeof(pair_sizes) / sizeof(pair_sizes[0]); s++) {
        const size_t n = pair_sizes[s];
        const int it = pair_iters[s];
        float *a = (float *)malloc(n * 2u * sizeof(float));
        float *b = (float *)malloc(n * 2u * sizeof(float));
        float *out = (float *)malloc(n * 2u * sizeof(float));
        if (!a || !b || !out) {
            free(a); free(b); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 2u; i++) {
            a[i] = rng_f32(-10.0f, 10.0f);
            b[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec2_lerp_batch_scalar(out, a, b, t, n);
            kn_vec2_lerp_batch(out, a, b, t, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_lerp_batch_scalar(out, a, b, t, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec2_lerp_batch(out, a, b, t, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec2_lerp_batch      %5zu pairs:       scalar=%.3f ns/pr simd=%.3f ns/pr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(a); free(b); free(out);
    }
}

static int test_rgba_set_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t alpha_vals[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Alpha sweep across 0/1/127/128/254/255 with varying input RGB and A. */
    for (size_t ai = 0; ai < sizeof(alpha_vals) / sizeof(alpha_vals[0]); ai++) {
        const uint8_t alpha = alpha_vals[ai];
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < 256u; i++) {
            src[i * 4u + 0] = (uint8_t)((i * 73u + 19u) & 255u);
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 131u + 7u) & 255u);
            src[i * 4u + 3] = (uint8_t)i;
        }
        memset(dref, 0x44, sizeof(dref));
        memset(dgot, 0xbb, sizeof(dgot));
        memcpy(ali, src, sizeof(src));
        kn_rgba_set_alpha_scalar(dref, src, alpha, 256u);
        kn_rgba_set_alpha(dgot, src, alpha, 256u);
        kn_rgba_set_alpha(ali, ali, alpha, 256u);
        for (size_t i = 0; i < 256u; i++) {
            const size_t off = i * 4u;
            if (dref[off + 0] != src[off + 0] || dref[off + 1] != src[off + 1] ||
                dref[off + 2] != src[off + 2] || dref[off + 3] != alpha ||
                dgot[off + 0] != src[off + 0] || dgot[off + 1] != src[off + 1] ||
                dgot[off + 2] != src[off + 2] || dgot[off + 3] != alpha ||
                ali[off + 0]  != src[off + 0] || ali[off + 1]  != src[off + 1] ||
                ali[off + 2]  != src[off + 2] || ali[off + 3]  != alpha) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_set_alpha sweep a=%u i=%zu ref=%u got=%u ali=%u\n",
                            (unsigned)alpha, i, dref[off + 3], dgot[off + 3], ali[off + 3]);
                }
                errors++;
            }
            for (size_t c = 0; c < 4u; c++) {
                const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                const int d1 = abs((int)ali[off + c] - (int)dref[off + c]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t alpha = alpha_vals[(n + (size_t)off) % (sizeof(alpha_vals) / sizeof(alpha_vals[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_set_alpha_scalar(dref, src, alpha, n);
            kn_rgba_set_alpha(dgot, src, alpha, n);
            kn_rgba_set_alpha(ali, ali, alpha, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_set_alpha n=%zu off=%d a=%u idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, (unsigned)alpha, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_set_alpha sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_set_alpha:       backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_scale_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const float s_vals[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 3.25f};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 triples, unaligned +1 float offsets, 4-byte sentinels, aliasing out==v. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const float s = s_vals[(n + (size_t)off) % (sizeof(s_vals) / sizeof(s_vals[0]))];
            const size_t nf = n * 3u;
            const size_t bytes = nf * sizeof(float);
            const size_t alloc = bytes + 4u + 8u;
            uint8_t *raw_v   = (uint8_t *)malloc(alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(alloc);
            uint8_t *raw_got = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali = (uint8_t *)malloc(alloc);
            if (!raw_v || !raw_ref || !raw_got || !raw_ali) {
                free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *v    = (float *)(raw_v + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *ali  = (float *)(raw_ali + base + 4u);

            uint8_t *sent_bufs[3] = {raw_ref, raw_got, raw_ali};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < nf; i++) {
                v[i] = rng_f32(-50.0f, 50.0f);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, v, bytes);
            }

            kn_vec3_scale_batch_scalar(dref, v, s, n);
            kn_vec3_scale_batch(dgot, v, s, n);
            kn_vec3_scale_batch(ali, ali, s, n);

            for (size_t i = 0; i < nf; i++) {
                uint32_t br, bg, ba;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ali[i], 4u);
                const float denom = fmaxf(1.0f, fabsf(dref[i]));
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(ali[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (br != bg || br != ba) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_scale_batch n=%zu off=%d s=%g i=%zu ref=0x%08x got=0x%08x ali=0x%08x\n",
                                n, off, s, i, br, bg, ba);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL vec3_scale_batch sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_v); free(raw_ref); free(raw_got); free(raw_ali);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, subnormals, -0.0/+0.0, overflow. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 6u;
        float v[6u * 3u] = {
            pz,     nz,     sub,
            -sub,   pinf,   ninf,
            qnan,   1.0f,   -1.0f,
            FLT_MAX, -FLT_MAX, 1e38f,
            -1e38f, 1e-38f, -1e-38f,
            3.5f,   -7.25f, 0.25f
        };
        static const float sp_s[] = {0.0f, -0.0f, 1.0f, -1.0f, 2.0f, 0.5f, INFINITY, -INFINITY, NAN, FLT_MAX, FLT_TRUE_MIN};
        for (size_t si = 0; si < sizeof(sp_s) / sizeof(sp_s[0]); si++) {
            const float s = sp_s[si];
            float dref[18], dgot[18], ali[18];
            memcpy(ali, v, sizeof(v));
            kn_vec3_scale_batch_scalar(dref, v, s, n);
            kn_vec3_scale_batch(dgot, v, s, n);
            kn_vec3_scale_batch(ali, ali, s, n);
            for (size_t i = 0; i < n * 3u; i++) {
                uint32_t br, bg, ba;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ali[i], 4u);
                if (isnan(dref[i])) {
                    if (!isnan(dgot[i]) || !isnan(ali[i])) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL vec3_scale_batch special NaN s=%g i=%zu ref=%g got=%g ali=%g\n",
                                    s, i, dref[i], dgot[i], ali[i]);
                        }
                        errors++;
                    }
                } else if (br != bg || br != ba) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_scale_batch special s=%g i=%zu ref=0x%08x got=0x%08x ali=0x%08x\n",
                                s, i, br, bg, ba);
                    }
                    errors++;
                }
            }
        }
    }

    printf("vec3_scale_batch:     backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w26(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};
    const uint8_t alpha = 200u;

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_set_alpha_scalar(dst, src, alpha, npx);
            kn_rgba_set_alpha(dst, src, alpha, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_set_alpha_scalar(dst, src, alpha, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_set_alpha(dst, src, alpha, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_set_alpha       %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t tri_sizes[] = {256u, 4096u, 16384u};
    static const int tri_iters[] = {40000, 4000, 1000};
    const float sc = 1.37f;
    for (size_t s = 0; s < sizeof(tri_sizes) / sizeof(tri_sizes[0]); s++) {
        const size_t n = tri_sizes[s];
        const int it = tri_iters[s];
        float *v = (float *)malloc(n * 3u * sizeof(float));
        float *out = (float *)malloc(n * 3u * sizeof(float));
        if (!v || !out) {
            free(v); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 3u; i++) {
            v[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec3_scale_batch_scalar(out, v, sc, n);
            kn_vec3_scale_batch(out, v, sc, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_scale_batch_scalar(out, v, sc, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_scale_batch(out, v, sc, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec3_scale_batch     %5zu triples:     scalar=%.3f ns/tr simd=%.3f ns/tr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(v); free(out);
    }
}

static int test_rgba_brightness_bias(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const int deltas[] = {-255, -128, -1, 0, 1, 127, 255};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF byte sweep across delta=-255/-128/-1/0/1/127/255. */
    for (size_t di = 0; di < sizeof(deltas) / sizeof(deltas[0]); di++) {
        const int delta = deltas[di];
        uint8_t src[256u * 4u];
        uint8_t dref[256u * 4u];
        uint8_t dgot[256u * 4u];
        uint8_t ali[256u * 4u];
        for (size_t i = 0; i < 256u; i++) {
            src[i * 4u + 0] = (uint8_t)i;
            src[i * 4u + 1] = (uint8_t)(255u - i);
            src[i * 4u + 2] = (uint8_t)((i * 73u + 19u) & 255u);
            src[i * 4u + 3] = (uint8_t)((i * 131u + 7u) & 255u);
        }
        memset(dref, 0x44, sizeof(dref));
        memset(dgot, 0xbb, sizeof(dgot));
        memcpy(ali, src, sizeof(src));
        kn_rgba_brightness_bias_scalar(dref, src, delta, 256u);
        kn_rgba_brightness_bias(dgot, src, delta, 256u);
        kn_rgba_brightness_bias(ali, ali, delta, 256u);
        for (size_t i = 0; i < 256u; i++) {
            const size_t off = i * 4u;
            if (dref[off + 3] != src[off + 3] ||
                dgot[off + 3] != src[off + 3] ||
                ali[off + 3]  != src[off + 3]) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_brightness_bias alpha delta=%d i=%zu src=%u ref=%u got=%u ali=%u\n",
                            delta, i, src[off + 3], dref[off + 3], dgot[off + 3], ali[off + 3]);
                }
                errors++;
            }
            for (size_t c = 0; c < 4u; c++) {
                const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                const int d1 = abs((int)ali[off + c] - (int)dref[off + c]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_brightness_bias sweep delta=%d i=%zu c=%zu ref=%u got=%u ali=%u\n",
                                delta, i, c, dref[off + c], dgot[off + c], ali[off + c]);
                    }
                    errors++;
                }
            }
        }
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const int delta = deltas[(n + (size_t)off) % (sizeof(deltas) / sizeof(deltas[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_brightness_bias_scalar(dref, src, delta, n);
            kn_rgba_brightness_bias(dgot, src, delta, n);
            kn_rgba_brightness_bias(ali, ali, delta, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_brightness_bias n=%zu off=%d delta=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, delta, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_brightness_bias sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_brightness_bias: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_add_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 triples, unaligned +1 float offsets, 4-byte sentinels, aliasing out==a, out==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t nf = n * 3u;
            const size_t bytes = nf * sizeof(float);
            const size_t alloc = bytes + 4u + 8u;
            uint8_t *raw_a   = (uint8_t *)malloc(alloc);
            uint8_t *raw_b   = (uint8_t *)malloc(alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(alloc);
            uint8_t *raw_got = (uint8_t *)malloc(alloc);
            uint8_t *raw_aa  = (uint8_t *)malloc(alloc);
            uint8_t *raw_ab  = (uint8_t *)malloc(alloc);
            uint8_t *raw_eab = (uint8_t *)malloc(alloc);
            uint8_t *raw_er  = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_aa || !raw_ab || !raw_eab || !raw_er) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_aa); free(raw_ab); free(raw_eab); free(raw_er);
                errors++;
                continue;
            }
            const size_t base = (size_t)off * 4u;
            float *a    = (float *)(raw_a + base + 4u);
            float *b    = (float *)(raw_b + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *ala  = (float *)(raw_aa + base + 4u);
            float *alb  = (float *)(raw_ab + base + 4u);
            float *aeab = (float *)(raw_eab + base + 4u);
            float *aer  = (float *)(raw_er + base + 4u);

            uint8_t *sent_bufs[6] = {raw_ref, raw_got, raw_aa, raw_ab, raw_eab, raw_er};
            for (int k = 0; k < 6; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < nf; i++) {
                a[i] = rng_f32(-50.0f, 50.0f);
                b[i] = rng_f32(-50.0f, 50.0f);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
                memset(aer, 0x88, bytes);
            }

            kn_vec3_add_batch_scalar(dref, a, b, n);
            kn_vec3_add_batch(dgot, a, b, n);
            kn_vec3_add_batch(ala, ala, b, n);
            kn_vec3_add_batch(alb, a, alb, n);
            kn_vec3_add_batch_scalar(aer, a, a, n);
            kn_vec3_add_batch(aeab, a, a, n);

            for (size_t i = 0; i < nf; i++) {
                uint32_t br, bg, ba, bb, be, ber;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ala[i], 4u);
                memcpy(&bb, &alb[i], 4u);
                memcpy(&be, &aeab[i], 4u);
                memcpy(&ber, &aer[i], 4u);
                const float denom = fmaxf(1.0f, fabsf(dref[i]));
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(ala[i] - dref[i]) / denom;
                const float rel2 = fabsf(alb[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (rel2 > max_rel) max_rel = rel2;
                if (br != bg || br != ba || br != bb || ber != be) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_add_batch n=%zu off=%d i=%zu ref=0x%08x got=0x%08x ala=0x%08x alb=0x%08x aab=0x%08x/0x%08x\n",
                                n, off, i, br, bg, ba, bb, ber, be);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 6; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL vec3_add_batch sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
            free(raw_aa); free(raw_ab); free(raw_eab); free(raw_er);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, subnormals, -0.0/+0.0, overflow. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 6u;
        float va[6u * 3u] = {
            pz,      nz,      pz,
            nz,      sub,     -sub,
            pinf,    pinf,    ninf,
            qnan,    1.0f,    FLT_MAX,
            -FLT_MAX, 1e38f,  -1e38f,
            3.5f,    -7.25f,  0.25f
        };
        float vb[6u * 3u] = {
            pz,      nz,      nz,
            pz,      sub,     sub,
            pinf,    ninf,    ninf,
            1.0f,    qnan,    FLT_MAX,
            -FLT_MAX, 1e38f,  -1e38f,
            -3.5f,   7.25f,   -0.25f
        };
        float dref[18], dgot[18], ala[18], alb[18], aeab[18], aer[18];
        memcpy(ala, va, sizeof(va));
        memcpy(alb, vb, sizeof(vb));
        kn_vec3_add_batch_scalar(dref, va, vb, n);
        kn_vec3_add_batch(dgot, va, vb, n);
        kn_vec3_add_batch(ala, ala, vb, n);
        kn_vec3_add_batch(alb, va, alb, n);
        kn_vec3_add_batch_scalar(aer, va, va, n);
        kn_vec3_add_batch(aeab, va, va, n);
        for (size_t i = 0; i < n * 3u; i++) {
            uint32_t br, bg, ba, bb, be, ber;
            memcpy(&br, &dref[i], 4u);
            memcpy(&bg, &dgot[i], 4u);
            memcpy(&ba, &ala[i], 4u);
            memcpy(&bb, &alb[i], 4u);
            memcpy(&be, &aeab[i], 4u);
            memcpy(&ber, &aer[i], 4u);
            if (isnan(dref[i])) {
                if (!isnan(dgot[i]) || !isnan(ala[i]) || !isnan(alb[i])) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_add_batch special NaN i=%zu ref=%g got=%g ala=%g alb=%g\n",
                                i, dref[i], dgot[i], ala[i], alb[i]);
                    }
                    errors++;
                }
            } else if (br != bg || br != ba || br != bb) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec3_add_batch special i=%zu ref=0x%08x got=0x%08x ala=0x%08x alb=0x%08x\n",
                            i, br, bg, ba, bb);
                }
                errors++;
            }
            if (isnan(aer[i])) {
                if (!isnan(aeab[i])) {
                    if (errors < 8) fprintf(stderr, "FAIL vec3_add_batch special a==b NaN i=%zu\n", i);
                    errors++;
                }
            } else if (ber != be) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec3_add_batch special a==b i=%zu ref=0x%08x got=0x%08x\n", i, ber, be);
                }
                errors++;
            }
        }
    }

    printf("vec3_add_batch:       backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w27(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};
    const int delta = 37;

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_brightness_bias_scalar(dst, src, delta, npx);
            kn_rgba_brightness_bias(dst, src, delta, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_brightness_bias_scalar(dst, src, delta, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_brightness_bias(dst, src, delta, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_brightness_bias %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t tri_sizes[] = {256u, 4096u, 16384u};
    static const int tri_iters[] = {40000, 4000, 1000};
    for (size_t s = 0; s < sizeof(tri_sizes) / sizeof(tri_sizes[0]); s++) {
        const size_t n = tri_sizes[s];
        const int it = tri_iters[s];
        float *a = (float *)malloc(n * 3u * sizeof(float));
        float *b = (float *)malloc(n * 3u * sizeof(float));
        float *out = (float *)malloc(n * 3u * sizeof(float));
        if (!a || !b || !out) {
            free(a); free(b); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 3u; i++) {
            a[i] = rng_f32(-10.0f, 10.0f);
            b[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec3_add_batch_scalar(out, a, b, n);
            kn_vec3_add_batch(out, a, b, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_add_batch_scalar(out, a, b, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_add_batch(out, a, b, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec3_add_batch       %5zu triples:     scalar=%.3f ns/tr simd=%.3f ns/tr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(a); free(b); free(out);
    }
}

static int test_rgba_channel_max_rgb(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF sweep across R, G, B, A permutations (each channel hits every value, plus ties and alpha extremes). */
    {
        const size_t n = 256u * 4u;
        uint8_t *src  = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *ali  = (uint8_t *)malloc(n * 4u);
        if (!src || !dref || !dgot || !ali) {
            free(src); free(dref); free(dgot); free(ali);
            *out_errors += 1;
            return 1;
        }
        for (size_t v = 0; v < 256u; v++) {
            const uint8_t u = (uint8_t)v;
            const uint8_t inv = (uint8_t)(255u - v);
            const uint8_t mid = (uint8_t)(v ^ 0x55u);
            /* R max, G max, B max, alpha distinct from RGB max */
            size_t base = (v * 4u) * 4u;
            src[base + 0]  = u;   src[base + 1]  = inv; src[base + 2]  = mid; src[base + 3]  = (uint8_t)(255u - u);
            src[base + 4]  = inv; src[base + 5]  = u;   src[base + 6]  = mid; src[base + 7]  = (uint8_t)(u ^ 0xAAu);
            src[base + 8]  = mid; src[base + 9]  = inv; src[base + 10] = u;   src[base + 11] = u;
            src[base + 12] = u;   src[base + 13] = u;   src[base + 14] = inv; src[base + 15] = (uint8_t)((v & 1u) ? 255u : 0u);
        }
        memcpy(ali, src, n * 4u);
        memset(dref, 0x44, n * 4u);
        memset(dgot, 0xbb, n * 4u);
        kn_rgba_channel_max_rgb_scalar(dref, src, n);
        kn_rgba_channel_max_rgb(dgot, src, n);
        kn_rgba_channel_max_rgb(ali, ali, n);
        for (size_t i = 0; i < n * 4u; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ali[i] - (int)dref[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_channel_max_rgb sweep idx=%zu ref=%u got=%u ali=%u\n",
                            i, dref[i], dgot[i], ali[i]);
                }
                errors++;
            }
        }
        /* Check alpha preserved untouched and RGB equal to max(R, G, B). */
        for (size_t i = 0; i < n; i++) {
            const size_t o = i * 4u;
            uint8_t m = src[o + 0];
            if (src[o + 1] > m) m = src[o + 1];
            if (src[o + 2] > m) m = src[o + 2];
            if (dgot[o + 0] != m || dgot[o + 1] != m || dgot[o + 2] != m || dgot[o + 3] != src[o + 3]) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_channel_max_rgb spec px=%zu src=(%u,%u,%u,%u) got=(%u,%u,%u,%u)\n",
                            i, src[o], src[o+1], src[o+2], src[o+3], dgot[o], dgot[o+1], dgot[o+2], dgot[o+3]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(ali);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_channel_max_rgb_scalar(dref, src, n);
            kn_rgba_channel_max_rgb(dgot, src, n);
            kn_rgba_channel_max_rgb(ali, ali, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_channel_max_rgb n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_channel_max_rgb sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_channel_max_rgb: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_vec3_sub_batch(int *out_errors, float *out_max_rel) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    float max_rel = 0.0f;

    /* Counts 0..33 triples, unaligned +1 byte offsets, 4-byte sentinels, aliasing. */
    for (size_t n = 0u; n <= 33u; n++) {
        const size_t nf = n * 3u;
        const size_t bytes = nf * sizeof(float);
        for (int off = 0; off <= 1; off++) {
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a   = (uint8_t *)malloc(alloc);
            uint8_t *raw_b   = (uint8_t *)malloc(alloc);
            uint8_t *raw_ref = (uint8_t *)malloc(alloc);
            uint8_t *raw_got = (uint8_t *)malloc(alloc);
            uint8_t *raw_aa  = (uint8_t *)malloc(alloc);
            uint8_t *raw_ab  = (uint8_t *)malloc(alloc);
            uint8_t *raw_eab = (uint8_t *)malloc(alloc);
            uint8_t *raw_er  = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_ref || !raw_got ||
                !raw_aa || !raw_ab || !raw_eab || !raw_er) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
                free(raw_aa); free(raw_ab); free(raw_eab); free(raw_er);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            float *a    = (float *)(raw_a + base + 4u);
            float *b    = (float *)(raw_b + base + 4u);
            float *dref = (float *)(raw_ref + base + 4u);
            float *dgot = (float *)(raw_got + base + 4u);
            float *ala  = (float *)(raw_aa + base + 4u);
            float *alb  = (float *)(raw_ab + base + 4u);
            float *aeab = (float *)(raw_eab + base + 4u);
            float *aer  = (float *)(raw_er + base + 4u);

            uint8_t *sent_bufs[6] = {raw_ref, raw_got, raw_aa, raw_ab, raw_eab, raw_er};
            for (int k = 0; k < 6; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < nf; i++) {
                a[i] = rng_f32(-50.0f, 50.0f);
                b[i] = rng_f32(-50.0f, 50.0f);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
                memset(aer, 0x88, bytes);
            }

            kn_vec3_sub_batch_scalar(dref, a, b, n);
            kn_vec3_sub_batch(dgot, a, b, n);
            kn_vec3_sub_batch(ala, ala, b, n);
            kn_vec3_sub_batch(alb, a, alb, n);
            kn_vec3_sub_batch_scalar(aer, a, a, n);
            kn_vec3_sub_batch(aeab, a, a, n);

            for (size_t i = 0; i < nf; i++) {
                uint32_t br, bg, ba, bb, be, ber;
                memcpy(&br, &dref[i], 4u);
                memcpy(&bg, &dgot[i], 4u);
                memcpy(&ba, &ala[i], 4u);
                memcpy(&bb, &alb[i], 4u);
                memcpy(&be, &aeab[i], 4u);
                memcpy(&ber, &aer[i], 4u);
                const float denom = fmaxf(1.0f, fabsf(dref[i]));
                const float rel0 = fabsf(dgot[i] - dref[i]) / denom;
                const float rel1 = fabsf(ala[i] - dref[i]) / denom;
                const float rel2 = fabsf(alb[i] - dref[i]) / denom;
                if (rel0 > max_rel) max_rel = rel0;
                if (rel1 > max_rel) max_rel = rel1;
                if (rel2 > max_rel) max_rel = rel2;
                if (br != bg || br != ba || br != bb || ber != be) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_sub_batch n=%zu off=%d i=%zu ref=0x%08x got=0x%08x ala=0x%08x alb=0x%08x aab=0x%08x/0x%08x\n",
                                n, off, i, br, bg, ba, bb, ber, be);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 6; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL vec3_sub_batch sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got);
            free(raw_aa); free(raw_ab); free(raw_eab); free(raw_er);
        }
    }

    /* Special IEEE-754 cases: NaN, +Inf, -Inf, subnormals, -0.0/+0.0, overflow. */
    {
        const float pz = 0.0f;
        const float nz = -0.0f;
        const float pinf = INFINITY;
        const float ninf = -INFINITY;
        const float qnan = NAN;
        const float sub = FLT_TRUE_MIN;
        const size_t n = 6u;
        float va[6u * 3u] = {
            pz,       nz,      pz,
            nz,       sub,     -sub,
            pinf,     pinf,    ninf,
            qnan,     1.0f,    FLT_MAX,
            -FLT_MAX, 1e38f,   -1e38f,
            3.5f,     -7.25f,  0.25f
        };
        float vb[6u * 3u] = {
            pz,       nz,      nz,
            pz,       sub,     sub,
            pinf,     ninf,    ninf,
            1.0f,     qnan,    -FLT_MAX,
            FLT_MAX,  -1e38f,  1e38f,
            3.5f,     -7.25f,  0.25f
        };
        float dref[18], dgot[18], ala[18], alb[18], aeab[18], aer[18];
        memcpy(ala, va, sizeof(va));
        memcpy(alb, vb, sizeof(vb));
        kn_vec3_sub_batch_scalar(dref, va, vb, n);
        kn_vec3_sub_batch(dgot, va, vb, n);
        kn_vec3_sub_batch(ala, ala, vb, n);
        kn_vec3_sub_batch(alb, va, alb, n);
        kn_vec3_sub_batch_scalar(aer, va, va, n);
        kn_vec3_sub_batch(aeab, va, va, n);
        for (size_t i = 0; i < n * 3u; i++) {
            uint32_t br, bg, ba, bb, be, ber;
            memcpy(&br, &dref[i], 4u);
            memcpy(&bg, &dgot[i], 4u);
            memcpy(&ba, &ala[i], 4u);
            memcpy(&bb, &alb[i], 4u);
            memcpy(&be, &aeab[i], 4u);
            memcpy(&ber, &aer[i], 4u);
            if (isnan(dref[i])) {
                if (!isnan(dgot[i]) || !isnan(ala[i]) || !isnan(alb[i])) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL vec3_sub_batch special NaN i=%zu ref=%g got=%g ala=%g alb=%g\n",
                                i, dref[i], dgot[i], ala[i], alb[i]);
                    }
                    errors++;
                }
            } else if (br != bg || br != ba || br != bb) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec3_sub_batch special i=%zu ref=0x%08x got=0x%08x ala=0x%08x alb=0x%08x\n",
                            i, br, bg, ba, bb);
                }
                errors++;
            }
            if (isnan(aer[i])) {
                if (!isnan(aeab[i])) {
                    if (errors < 8) fprintf(stderr, "FAIL vec3_sub_batch special a==b NaN i=%zu\n", i);
                    errors++;
                }
            } else if (ber != be) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL vec3_sub_batch special a==b i=%zu ref=0x%08x got=0x%08x\n", i, ber, be);
                }
                errors++;
            }
        }
    }

    printf("vec3_sub_batch:       backend=%s max_rel_err=%g parity_errors=%d\n",
           kn_client_asm_backend_name(), max_rel, errors);
    *out_errors += errors;
    *out_max_rel = max_rel;
    return errors == 0 ? 0 : 1;
}

static void bench_w28(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_channel_max_rgb_scalar(dst, src, npx);
            kn_rgba_channel_max_rgb(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_channel_max_rgb_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_channel_max_rgb(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_channel_max_rgb %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    static const size_t tri_sizes[] = {256u, 4096u, 16384u};
    static const int tri_iters[] = {40000, 4000, 1000};
    for (size_t s = 0; s < sizeof(tri_sizes) / sizeof(tri_sizes[0]); s++) {
        const size_t n = tri_sizes[s];
        const int it = tri_iters[s];
        float *a = (float *)malloc(n * 3u * sizeof(float));
        float *b = (float *)malloc(n * 3u * sizeof(float));
        float *out = (float *)malloc(n * 3u * sizeof(float));
        if (!a || !b || !out) {
            free(a); free(b); free(out);
            continue;
        }
        for (size_t i = 0; i < n * 3u; i++) {
            a[i] = rng_f32(-10.0f, 10.0f);
            b[i] = rng_f32(-10.0f, 10.0f);
        }

        volatile float fsink = 0.0f;
        for (int i = 0; i < 10; i++) {
            kn_vec3_sub_batch_scalar(out, a, b, n);
            kn_vec3_sub_batch(out, a, b, n);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_sub_batch_scalar(out, a, b, n);
            fsink += out[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_vec3_sub_batch(out, a, b, n);
            fsink += out[i & 255];
        }
        double t2 = now_ns();
        printf("bench vec3_sub_batch       %5zu triples:     scalar=%.3f ns/tr simd=%.3f ns/tr speedup=%.2fx sink=%g\n",
               n,
               (t1 - t0) / ((double)it * (double)n),
               (t2 - t1) / ((double)it * (double)n),
               (t1 - t0) / (t2 - t1), (double)fsink);

        free(a); free(b); free(out);
    }
}

static int test_rgba_channel_min_rgb(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF sweep across R, G, B, A permutations (each channel hits every value, plus ties and alpha extremes). */
    {
        const size_t n = 256u * 4u;
        uint8_t *src  = (uint8_t *)malloc(n * 4u);
        uint8_t *dref = (uint8_t *)malloc(n * 4u);
        uint8_t *dgot = (uint8_t *)malloc(n * 4u);
        uint8_t *ali  = (uint8_t *)malloc(n * 4u);
        if (!src || !dref || !dgot || !ali) {
            free(src); free(dref); free(dgot); free(ali);
            *out_errors += 1;
            return 1;
        }
        for (size_t v = 0; v < 256u; v++) {
            const uint8_t u = (uint8_t)v;
            const uint8_t inv = (uint8_t)(255u - v);
            const uint8_t mid = (uint8_t)(v ^ 0x55u);
            /* R min, G min, B min, ties and alpha distinct from RGB min */
            size_t base = (v * 4u) * 4u;
            src[base + 0]  = u;   src[base + 1]  = inv; src[base + 2]  = mid; src[base + 3]  = (uint8_t)(255u - u);
            src[base + 4]  = inv; src[base + 5]  = u;   src[base + 6]  = mid; src[base + 7]  = (uint8_t)(u ^ 0xAAu);
            src[base + 8]  = mid; src[base + 9]  = inv; src[base + 10] = u;   src[base + 11] = u;
            src[base + 12] = u;   src[base + 13] = u;   src[base + 14] = inv; src[base + 15] = (uint8_t)((v & 1u) ? 255u : 0u);
        }
        memcpy(ali, src, n * 4u);
        memset(dref, 0x44, n * 4u);
        memset(dgot, 0xbb, n * 4u);
        kn_rgba_channel_min_rgb_scalar(dref, src, n);
        kn_rgba_channel_min_rgb(dgot, src, n);
        kn_rgba_channel_min_rgb(ali, ali, n);
        for (size_t i = 0; i < n * 4u; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ali[i] - (int)dref[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_channel_min_rgb sweep idx=%zu ref=%u got=%u ali=%u\n",
                            i, dref[i], dgot[i], ali[i]);
                }
                errors++;
            }
        }
        /* Check alpha preserved untouched and RGB equal to min(R, G, B). */
        for (size_t i = 0; i < n; i++) {
            const size_t o = i * 4u;
            uint8_t m = src[o + 0];
            if (src[o + 1] < m) m = src[o + 1];
            if (src[o + 2] < m) m = src[o + 2];
            if (dgot[o + 0] != m || dgot[o + 1] != m || dgot[o + 2] != m || dgot[o + 3] != src[o + 3]) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_channel_min_rgb spec px=%zu src=(%u,%u,%u,%u) got=(%u,%u,%u,%u)\n",
                            i, src[o], src[o+1], src[o+2], src[o+3], dgot[o], dgot[o+1], dgot[o+2], dgot[o+3]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(ali);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ali  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_ali) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ali  = raw_ali + base + 4u;

            memcpy(raw_dref + base, sent, 4u);
            memcpy(raw_dref + base + 4u + bytes, sent, 4u);
            memcpy(raw_dgot + base, sent, 4u);
            memcpy(raw_dgot + base + 4u + bytes, sent, 4u);
            memcpy(raw_ali + base, sent, 4u);
            memcpy(raw_ali + base + 4u + bytes, sent, 4u);

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ali, src, bytes);
            }

            kn_rgba_channel_min_rgb_scalar(dref, src, n);
            kn_rgba_channel_min_rgb(dgot, src, n);
            kn_rgba_channel_min_rgb(ali, ali, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ali[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_channel_min_rgb n=%zu off=%d idx=%zu ref=%u got=%u ali=%u\n",
                                n, off, i, dref[i], dgot[i], ali[i]);
                    }
                    errors++;
                }
            }
            if (memcmp(raw_dref + base, sent, 4u) != 0 ||
                memcmp(raw_dref + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_dgot + base, sent, 4u) != 0 ||
                memcmp(raw_dgot + base + 4u + bytes, sent, 4u) != 0 ||
                memcmp(raw_ali + base, sent, 4u) != 0 ||
                memcmp(raw_ali + base + 4u + bytes, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_channel_min_rgb sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_ali);
        }
    }

    printf("rgba_channel_min_rgb: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_sub_sat(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_sub_sat_scalar(dref, a, b, n);
        kn_rgba_sub_sat(dgot, a, b, n);
        kn_rgba_sub_sat(ala, ala, b, n);
        kn_rgba_sub_sat(alb, a, alb, n);
        kn_rgba_sub_sat(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = (int)aeab[i];
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            const int exp = (int)a[i] > (int)b[i] ? (int)a[i] - (int)b[i] : 0;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_sub_sat sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_sub_sat_scalar(dref, a, b, n);
            kn_rgba_sub_sat(dgot, a, b, n);
            kn_rgba_sub_sat(ala, ala, b, n);
            kn_rgba_sub_sat(alb, a, alb, n);
            kn_rgba_sub_sat(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = (int)aeab[i];
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_sub_sat n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_sub_sat sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_sub_sat:         backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w29(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_channel_min_rgb_scalar(dst, src, npx);
            kn_rgba_channel_min_rgb(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_channel_min_rgb_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_channel_min_rgb(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_channel_min_rgb %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_sub_sat_scalar(dst, a, b, npx);
            kn_rgba_sub_sat(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_sub_sat_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_sub_sat(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_sub_sat         %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static int test_rgba_abs_diff(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_abs_diff_scalar(dref, a, b, n);
        kn_rgba_abs_diff(dgot, a, b, n);
        kn_rgba_abs_diff(ala, ala, b, n);
        kn_rgba_abs_diff(alb, a, alb, n);
        kn_rgba_abs_diff(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = (int)aeab[i];
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            const int exp = abs((int)a[i] - (int)b[i]);
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_abs_diff sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_abs_diff_scalar(dref, a, b, n);
            kn_rgba_abs_diff(dgot, a, b, n);
            kn_rgba_abs_diff(ala, ala, b, n);
            kn_rgba_abs_diff(alb, a, alb, n);
            kn_rgba_abs_diff(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = (int)aeab[i];
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_abs_diff n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_abs_diff sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_abs_diff:        backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_avg_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_avg_u8_scalar(dref, a, b, n);
        kn_rgba_avg_u8(dgot, a, b, n);
        kn_rgba_avg_u8(ala, ala, b, n);
        kn_rgba_avg_u8(alb, a, alb, n);
        kn_rgba_avg_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - (int)a[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            const int exp = ((int)a[i] + (int)b[i] + 1) >> 1;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_avg_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_avg_u8_scalar(dref, a, b, n);
            kn_rgba_avg_u8(dgot, a, b, n);
            kn_rgba_avg_u8(ala, ala, b, n);
            kn_rgba_avg_u8(alb, a, alb, n);
            kn_rgba_avg_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - (int)a[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_avg_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_avg_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_avg_u8:          backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w30(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_abs_diff_scalar(dst, a, b, npx);
            kn_rgba_abs_diff(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_abs_diff_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_abs_diff(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_abs_diff        %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_avg_u8_scalar(dst, a, b, npx);
            kn_rgba_avg_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_avg_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_avg_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_avg_u8          %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static int test_rgba_blend_max(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_blend_max_scalar(dref, a, b, n);
        kn_rgba_blend_max(dgot, a, b, n);
        kn_rgba_blend_max(ala, ala, b, n);
        kn_rgba_blend_max(alb, a, alb, n);
        kn_rgba_blend_max(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - (int)a[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            const int exp = a[i] > b[i] ? (int)a[i] : (int)b[i];
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_blend_max sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_blend_max_scalar(dref, a, b, n);
            kn_rgba_blend_max(dgot, a, b, n);
            kn_rgba_blend_max(ala, ala, b, n);
            kn_rgba_blend_max(alb, a, alb, n);
            kn_rgba_blend_max(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - (int)a[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_max n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_max sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_blend_max:       backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_min(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_blend_min_scalar(dref, a, b, n);
        kn_rgba_blend_min(dgot, a, b, n);
        kn_rgba_blend_min(ala, ala, b, n);
        kn_rgba_blend_min(alb, a, alb, n);
        kn_rgba_blend_min(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - (int)a[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            const int exp = a[i] < b[i] ? (int)a[i] : (int)b[i];
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_blend_min sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_blend_min_scalar(dref, a, b, n);
            kn_rgba_blend_min(dgot, a, b, n);
            kn_rgba_blend_min(ala, ala, b, n);
            kn_rgba_blend_min(alb, a, alb, n);
            kn_rgba_blend_min(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - (int)a[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_min n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_min sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_blend_min:       backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w31(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_max_scalar(dst, a, b, npx);
            kn_rgba_blend_max(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_max_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_max(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_max       %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_min_scalar(dst, a, b, npx);
            kn_rgba_blend_min(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_min_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_min(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_min       %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static int test_rgba_multiply_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_multiply_u8_scalar(dref, a, b, n);
        kn_rgba_multiply_u8(dgot, a, b, n);
        kn_rgba_multiply_u8(ala, ala, b, n);
        kn_rgba_multiply_u8(alb, a, alb, n);
        kn_rgba_multiply_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const uint32_t x = (uint32_t)a[i] * (uint32_t)b[i] + 128u;
            const int exp = (int)((x + (x >> 8)) >> 8);
            const uint32_t xs = (uint32_t)a[i] * (uint32_t)a[i] + 128u;
            const int exp_self = (int)((xs + (xs >> 8)) >> 8);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_multiply_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_multiply_u8_scalar(dref, a, b, n);
            kn_rgba_multiply_u8(dgot, a, b, n);
            kn_rgba_multiply_u8(ala, ala, b, n);
            kn_rgba_multiply_u8(alb, a, alb, n);
            kn_rgba_multiply_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const uint32_t xs = (uint32_t)a[i] * (uint32_t)a[i] + 128u;
                const int exp_self = (int)((xs + (xs >> 8)) >> 8);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - exp_self);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_multiply_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_multiply_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_multiply_u8:     backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_screen_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_screen_u8_scalar(dref, a, b, n);
        kn_rgba_screen_u8(dgot, a, b, n);
        kn_rgba_screen_u8(ala, ala, b, n);
        kn_rgba_screen_u8(alb, a, alb, n);
        kn_rgba_screen_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const uint32_t av = (uint32_t)a[i];
            const uint32_t bv = (uint32_t)b[i];
            const uint32_t x = av * bv + 128u;
            const int exp = (int)(av + bv - ((x + (x >> 8)) >> 8));
            const uint32_t xs = av * av + 128u;
            const int exp_self = (int)(av + av - ((xs + (xs >> 8)) >> 8));
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_screen_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_screen_u8_scalar(dref, a, b, n);
            kn_rgba_screen_u8(dgot, a, b, n);
            kn_rgba_screen_u8(ala, ala, b, n);
            kn_rgba_screen_u8(alb, a, alb, n);
            kn_rgba_screen_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const uint32_t av = (uint32_t)a[i];
                const uint32_t xs = av * av + 128u;
                const int exp_self = (int)(av + av - ((xs + (xs >> 8)) >> 8));
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - exp_self);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_screen_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_screen_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_screen_u8:       backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w32(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_multiply_u8_scalar(dst, a, b, npx);
            kn_rgba_multiply_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_multiply_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_multiply_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_multiply_u8     %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_screen_u8_scalar(dst, a, b, npx);
            kn_rgba_screen_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_screen_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_screen_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_screen_u8       %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static uint8_t ref_overlay_u8(uint8_t a, uint8_t b) {
    if (a < 128u) {
        const uint32_t x = 2u * (uint32_t)a * (uint32_t)b + 128u;
        return (uint8_t)((x + (x >> 8)) >> 8);
    }
    const uint32_t x = 2u * (255u - (uint32_t)a) * (255u - (uint32_t)b) + 128u;
    return (uint8_t)(255u - ((x + (x >> 8)) >> 8));
}

static int test_rgba_overlay_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_overlay_u8_scalar(dref, a, b, n);
        kn_rgba_overlay_u8(dgot, a, b, n);
        kn_rgba_overlay_u8(ala, ala, b, n);
        kn_rgba_overlay_u8(alb, a, alb, n);
        kn_rgba_overlay_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = (int)ref_overlay_u8(a[i], b[i]);
            const int exp_self = (int)ref_overlay_u8(a[i], a[i]);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_overlay_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_overlay_u8_scalar(dref, a, b, n);
            kn_rgba_overlay_u8(dgot, a, b, n);
            kn_rgba_overlay_u8(ala, ala, b, n);
            kn_rgba_overlay_u8(alb, a, alb, n);
            kn_rgba_overlay_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int exp_self = (int)ref_overlay_u8(a[i], a[i]);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - exp_self);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_overlay_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_overlay_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_overlay_u8:      backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_hard_light_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_hard_light_u8_scalar(dref, a, b, n);
        kn_rgba_hard_light_u8(dgot, a, b, n);
        kn_rgba_hard_light_u8(ala, ala, b, n);
        kn_rgba_hard_light_u8(alb, a, alb, n);
        kn_rgba_hard_light_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = (int)ref_overlay_u8(b[i], a[i]);
            const int exp_self = (int)ref_overlay_u8(a[i], a[i]);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_hard_light_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_hard_light_u8_scalar(dref, a, b, n);
            kn_rgba_hard_light_u8(dgot, a, b, n);
            kn_rgba_hard_light_u8(ala, ala, b, n);
            kn_rgba_hard_light_u8(alb, a, alb, n);
            kn_rgba_hard_light_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int exp_self = (int)ref_overlay_u8(a[i], a[i]);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - exp_self);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_hard_light_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_hard_light_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_hard_light_u8:   backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w33(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_overlay_u8_scalar(dst, a, b, npx);
            kn_rgba_overlay_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_overlay_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_overlay_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_overlay_u8      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_hard_light_u8_scalar(dst, a, b, npx);
            kn_rgba_hard_light_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_hard_light_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_hard_light_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_hard_light_u8   %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }
}

static uint8_t ref_exclusion_u8(uint8_t a, uint8_t b) {
    const uint32_t x = (uint32_t)a * (uint32_t)b + 128u;
    const uint32_t d = (x + (x >> 8)) >> 8;
    const int32_t r = (int32_t)a + (int32_t)b - 2 * (int32_t)d;
    return (uint8_t)r;
}

static uint8_t ref_clamp_u8(uint8_t v, uint8_t lo, uint8_t hi) {
    if (lo > hi) {
        const uint8_t tmp = lo;
        lo = hi;
        hi = tmp;
    }
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int test_rgba_exclusion_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 pixels). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *a    = (uint8_t *)malloc(bytes);
        uint8_t *b    = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *ala  = (uint8_t *)malloc(bytes);
        uint8_t *alb  = (uint8_t *)malloc(bytes);
        uint8_t *aeab = (uint8_t *)malloc(bytes);
        if (!a || !b || !dref || !dgot || !ala || !alb || !aeab) {
            free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) {
            a[i] = (uint8_t)(i & 255u);
            b[i] = (uint8_t)((i >> 8) & 255u);
        }
        memcpy(ala, a, bytes);
        memcpy(alb, b, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memset(aeab, 0x77, bytes);
        kn_rgba_exclusion_u8_scalar(dref, a, b, n);
        kn_rgba_exclusion_u8(dgot, a, b, n);
        kn_rgba_exclusion_u8(ala, ala, b, n);
        kn_rgba_exclusion_u8(alb, a, alb, n);
        kn_rgba_exclusion_u8(aeab, a, a, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = (int)ref_exclusion_u8(a[i], b[i]);
            const int exp_self = (int)ref_exclusion_u8(a[i], a[i]);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)ala[i] - (int)dref[i]);
            const int d2 = abs((int)alb[i] - (int)dref[i]);
            const int d3 = abs((int)aeab[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d2 > max_lsb) max_lsb = d2;
            if (d3 > max_lsb) max_lsb = d3;
            if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_exclusion_u8 sweep i=%zu a=%u b=%u exp=%d ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                            i, a[i], b[i], exp, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                }
                errors++;
            }
        }
        free(a); free(b); free(dref); free(dgot); free(ala); free(alb); free(aeab);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, aliasing dst==a, dst==b, a==b. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_a    = (uint8_t *)malloc(alloc);
            uint8_t *raw_b    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_ala  = (uint8_t *)malloc(alloc);
            uint8_t *raw_alb  = (uint8_t *)malloc(alloc);
            uint8_t *raw_aeab = (uint8_t *)malloc(alloc);
            if (!raw_a || !raw_b || !raw_dref || !raw_dgot || !raw_ala || !raw_alb || !raw_aeab) {
                free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
                free(raw_ala); free(raw_alb); free(raw_aeab);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *a    = raw_a + base + 4u;
            uint8_t *b    = raw_b + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *ala  = raw_ala + base + 4u;
            uint8_t *alb  = raw_alb + base + 4u;
            uint8_t *aeab = raw_aeab + base + 4u;

            uint8_t *sent_bufs[5] = {raw_dref, raw_dgot, raw_ala, raw_alb, raw_aeab};
            for (int k = 0; k < 5; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                a[i] = (uint8_t)(rng_u32() & 255u);
                b[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(ala, a, bytes);
                memcpy(alb, b, bytes);
                memset(aeab, 0x77, bytes);
            }

            kn_rgba_exclusion_u8_scalar(dref, a, b, n);
            kn_rgba_exclusion_u8(dgot, a, b, n);
            kn_rgba_exclusion_u8(ala, ala, b, n);
            kn_rgba_exclusion_u8(alb, a, alb, n);
            kn_rgba_exclusion_u8(aeab, a, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int exp_self = (int)ref_exclusion_u8(a[i], a[i]);
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)ala[i] - (int)dref[i]);
                const int d2 = abs((int)alb[i] - (int)dref[i]);
                const int d3 = abs((int)aeab[i] - exp_self);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d2 > max_lsb) max_lsb = d2;
                if (d3 > max_lsb) max_lsb = d3;
                if (d0 != 0 || d1 != 0 || d2 != 0 || d3 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_exclusion_u8 n=%zu off=%d idx=%zu ref=%u got=%u ala=%u alb=%u aeab=%u\n",
                                n, off, i, dref[i], dgot[i], ala[i], alb[i], aeab[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 5; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_exclusion_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_dref); free(raw_dgot);
            free(raw_ala); free(raw_alb); free(raw_aeab);
        }
    }

    printf("rgba_exclusion_u8:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_clamp_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t pairs[][2] = {
        {0u, 255u}, {0u, 0u}, {255u, 255u}, {64u, 192u}, {128u, 128u}, {200u, 50u}
    };
    const size_t npairs = sizeof(pairs) / sizeof(pairs[0]);
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF byte sweep across every (lo, hi) pair (64 px = 256 bytes). */
    for (size_t p = 0; p < npairs; p++) {
        const uint8_t lo = pairs[p][0];
        const uint8_t hi = pairs[p][1];
        const size_t n = 64u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dref || !dgot || !inp) {
            free(src); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)i;
        memcpy(inp, src, bytes);
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        kn_rgba_clamp_u8_scalar(dref, src, lo, hi, n);
        kn_rgba_clamp_u8(dgot, src, lo, hi, n);
        kn_rgba_clamp_u8(inp, inp, lo, hi, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = (int)ref_clamp_u8(src[i], lo, hi);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)inp[i] - (int)dref[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_clamp_u8 sweep lo=%u hi=%u i=%zu src=%u exp=%d ref=%u got=%u inp=%u\n",
                            lo, hi, i, src[i], exp, dref[i], dgot[i], inp[i]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 byte offsets, 4-byte sentinels, in-place dst==src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t lo = pairs[(n + (size_t)off) % npairs][0];
            const uint8_t hi = pairs[(n + (size_t)off) % npairs][1];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_inp) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;

            uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)(rng_u32() & 255u);
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_clamp_u8_scalar(dref, src, lo, hi, n);
            kn_rgba_clamp_u8(dgot, src, lo, hi, n);
            kn_rgba_clamp_u8(inp, inp, lo, hi, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_clamp_u8 n=%zu off=%d lo=%u hi=%u idx=%zu ref=%u got=%u inp=%u\n",
                                n, off, lo, hi, i, dref[i], dgot[i], inp[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_clamp_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
        }
    }

    printf("rgba_clamp_u8:        backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w34(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *a   = (uint8_t *)malloc(npx * 4u);
        uint8_t *b   = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!a || !b || !dst) {
            free(a); free(b); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            a[i] = (uint8_t)(rng_u32() & 255u);
            b[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_exclusion_u8_scalar(dst, a, b, npx);
            kn_rgba_exclusion_u8(dst, a, b, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_exclusion_u8_scalar(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_exclusion_u8(dst, a, b, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_exclusion_u8    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(a); free(b); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_clamp_u8_scalar(dst, src, 64u, 192u, npx);
            kn_rgba_clamp_u8(dst, src, 64u, 192u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_clamp_u8_scalar(dst, src, 64u, 192u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_clamp_u8(dst, src, 64u, 192u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_clamp_u8        %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static uint8_t ref_premul_over_const_alpha(uint8_t s, uint8_t d, uint8_t alpha) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    const uint32_t x = (uint32_t)s * a + (uint32_t)d * inv + 128u;
    return (uint8_t)((x + (x >> 8)) >> 8);
}

static int test_rgba_premul_over_const_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
    const size_t nalphas = sizeof(alphas) / sizeof(alphas[0]);
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 pairs = 16384 px) per alpha. */
    for (size_t ai = 0; ai < nalphas; ai++) {
        const uint8_t alpha = alphas[ai];
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dst0 = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t s = 0; s < 256u; s++) {
            for (size_t d = 0; d < 256u; d++) {
                const size_t idx = s * 256u + d;
                src[idx]  = (uint8_t)s;
                dst0[idx] = (uint8_t)d;
            }
        }
        memcpy(dref, dst0, bytes);
        memcpy(dgot, dst0, bytes);
        memcpy(inp, src, bytes);
        kn_rgba_premul_over_const_alpha_scalar(dref, src, alpha, n);
        kn_rgba_premul_over_const_alpha(dgot, src, alpha, n);
        kn_rgba_premul_over_const_alpha(inp, inp, alpha, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = (int)ref_premul_over_const_alpha(src[i], dst0[i], alpha);
            const int exp_self = (int)ref_premul_over_const_alpha(src[i], src[i], alpha);
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)inp[i] - exp_self);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_premul_over_const_alpha sweep alpha=%u i=%zu s=%u d=%u exp=%d ref=%u got=%u inp=%u\n",
                            alpha, i, src[i], dst0[i], exp, dref[i], dgot[i], inp[i]);
                }
                errors++;
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t alpha = alphas[(n + (size_t)off) % nalphas];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0 = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            uint8_t *raw_iref = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inp || !raw_iref) {
                free(raw_src); free(raw_dst0); free(raw_dref);
                free(raw_dgot); free(raw_inp); free(raw_iref);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dst0 = raw_dst0 + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;
            uint8_t *iref = raw_iref + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inp, raw_iref};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i]  = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inp, src, bytes);
                memcpy(iref, src, bytes);
            }

            kn_rgba_premul_over_const_alpha_scalar(dref, src, alpha, n);
            kn_rgba_premul_over_const_alpha(dgot, src, alpha, n);
            kn_rgba_premul_over_const_alpha_scalar(iref, iref, alpha, n);
            kn_rgba_premul_over_const_alpha(inp, inp, alpha, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)iref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_premul_over_const_alpha n=%zu off=%d alpha=%u idx=%zu ref=%u got=%u iref=%u inp=%u\n",
                                n, off, alpha, i, dref[i], dgot[i], iref[i], inp[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_premul_over_const_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref);
            free(raw_dgot); free(raw_inp); free(raw_iref);
        }
    }

    printf("rgba_premul_over_ca:  backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_permute(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t perms[][4] = {
        {0u, 1u, 2u, 3u},   /* identity */
        {2u, 1u, 0u, 3u},   /* BGRA */
        {3u, 2u, 1u, 0u},   /* ABGR */
        {0u, 0u, 0u, 0u},   /* broadcast R */
        {3u, 3u, 3u, 3u},   /* broadcast A */
        {1u, 1u, 2u, 2u},   /* duplicate channels */
        {4u, 5u, 6u, 7u},   /* mask & 3 identity */
        {7u, 10u, 13u, 16u} /* mask & 3 mixed (3,2,1,0) */
    };
    const size_t nperms = sizeof(perms) / sizeof(perms[0]);
    int errors = 0;
    int max_lsb = 0;

    for (size_t pi = 0; pi < nperms; pi++) {
        const uint8_t p0 = perms[pi][0];
        const uint8_t p1 = perms[pi][1];
        const uint8_t p2 = perms[pi][2];
        const uint8_t p3 = perms[pi][3];

        for (size_t n = 0u; n <= 33u; n++) {
            for (int off = 0; off <= 1; off++) {
                const size_t bytes = n * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_src  = (uint8_t *)malloc(alloc);
                uint8_t *raw_dref = (uint8_t *)malloc(alloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
                uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
                if (!raw_src || !raw_dref || !raw_dgot || !raw_inp) {
                    free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *src  = raw_src + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;
                uint8_t *inp  = raw_inp + base + 4u;

                uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
                for (int k = 0; k < 3; k++) {
                    memcpy(sent_bufs[k] + base, sent, 4u);
                    memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
                }

                for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)(rng_u32() & 255u);
                if (bytes > 0u) {
                    memset(dref, 0x44, bytes);
                    memset(dgot, 0xbb, bytes);
                    memcpy(inp, src, bytes);
                }

                kn_rgba_permute_scalar(dref, src, p0, p1, p2, p3, n);
                kn_rgba_permute(dgot, src, p0, p1, p2, p3, n);
                kn_rgba_permute(inp, inp, p0, p1, p2, p3, n);

                for (size_t i = 0; i < bytes; i++) {
                    const size_t px = i >> 2;
                    const size_t ch = i & 3u;
                    const uint8_t pc = perms[pi][ch] & 3u;
                    const int exp = (int)src[px * 4u + pc];
                    const int d0 = abs((int)dgot[i] - (int)dref[i]);
                    const int d1 = abs((int)inp[i] - (int)dref[i]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_permute perm=(%u,%u,%u,%u) n=%zu off=%d idx=%zu exp=%d ref=%u got=%u inp=%u\n",
                                    p0, p1, p2, p3, n, off, i, exp, dref[i], dgot[i], inp[i]);
                        }
                        errors++;
                    }
                }
                for (int k = 0; k < 3; k++) {
                    if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                        memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_permute sentinel perm=%zu n=%zu off=%d k=%d\n", pi, n, off, k);
                        errors++;
                    }
                }
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
            }
        }
    }

    printf("rgba_permute:         backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w35(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_premul_over_const_alpha_scalar(dst, src, 137u, npx);
            kn_rgba_premul_over_const_alpha(dst, src, 137u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_premul_over_const_alpha_scalar(dst, src, 137u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_premul_over_const_alpha(dst, src, 137u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_premul_over_ca  %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_permute_scalar(dst, src, 2u, 1u, 0u, 3u, npx);
            kn_rgba_permute(dst, src, 2u, 1u, 0u, 3u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_permute_scalar(dst, src, 2u, 1u, 0u, 3u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_permute(dst, src, 2u, 1u, 0u, 3u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_permute         %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_copy_rgb_keep_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF exhaustive sweep on RGB and A channels (65536 pairs = 16384 px). */
    {
        const size_t n = 16384u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dst0 = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t s = 0; s < 256u; s++) {
            for (size_t d = 0; d < 256u; d++) {
                const size_t idx = s * 256u + d;
                src[idx]  = (uint8_t)s;
                dst0[idx] = (uint8_t)d;
            }
        }
        memcpy(dref, dst0, bytes);
        memcpy(dgot, dst0, bytes);
        memcpy(inp, src, bytes);
        kn_rgba_copy_rgb_keep_alpha_scalar(dref, src, n);
        kn_rgba_copy_rgb_keep_alpha(dgot, src, n);
        kn_rgba_copy_rgb_keep_alpha(inp, inp, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = ((i & 3u) == 3u) ? (int)dst0[i] : (int)src[i];
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)inp[i] - (int)src[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_copy_rgb_keep_alpha sweep i=%zu s=%u d=%u exp=%d ref=%u got=%u inp=%u\n",
                            i, src[i], dst0[i], exp, dref[i], dgot[i], inp[i]);
                }
                errors++;
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0 = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dst0 = raw_dst0 + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;

            uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i]  = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_copy_rgb_keep_alpha_scalar(dref, src, n);
            kn_rgba_copy_rgb_keep_alpha(dgot, src, n);
            kn_rgba_copy_rgb_keep_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)src[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_copy_rgb_keep_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u src=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], src[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_copy_rgb_keep_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inp);
        }
    }

    printf("rgba_copy_rgb_keep_a: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_invert_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF exhaustive sweep across every channel position (256 px = 1024 B). */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dref || !dgot || !inp) {
            free(src); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            src[i * 4u + 0u] = (uint8_t)i;
            src[i * 4u + 1u] = (uint8_t)(255u - i);
            src[i * 4u + 2u] = (uint8_t)((i * 37u) & 255u);
            src[i * 4u + 3u] = (uint8_t)i;
        }
        memset(dref, 0x44, bytes);
        memset(dgot, 0xbb, bytes);
        memcpy(inp, src, bytes);
        kn_rgba_invert_alpha_scalar(dref, src, n);
        kn_rgba_invert_alpha(dgot, src, n);
        kn_rgba_invert_alpha(inp, inp, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = ((i & 3u) == 3u) ? (int)(255u - src[i]) : (int)src[i];
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)inp[i] - (int)dref[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_invert_alpha sweep i=%zu s=%u exp=%d ref=%u got=%u inp=%u\n",
                            i, src[i], exp, dref[i], dgot[i], inp[i]);
                }
                errors++;
            }
        }
        free(src); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dref || !raw_dgot || !raw_inp) {
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;

            uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)(rng_u32() & 255u);
            if (bytes > 0u) {
                memset(dref, 0x44, bytes);
                memset(dgot, 0xbb, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_invert_alpha_scalar(dref, src, n);
            kn_rgba_invert_alpha(dgot, src, n);
            kn_rgba_invert_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_invert_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_invert_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
        }
    }

    printf("rgba_invert_alpha:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w36(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_copy_rgb_keep_alpha_scalar(dst, src, npx);
            kn_rgba_copy_rgb_keep_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_copy_rgb_keep_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_copy_rgb_keep_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_copy_rgb_keep_a %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_invert_alpha_scalar(dst, src, npx);
            kn_rgba_invert_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_invert_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_invert_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_invert_alpha    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_copy_alpha_only(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive sweep (65536 px = 256 KiB). */
    {
        const size_t n = 65536u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dst0 = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t s = (uint8_t)(i & 255u);
            const uint8_t d = (uint8_t)((i >> 8) & 255u);
            for (size_t c = 0; c < 4u; c++) {
                const size_t idx = i * 4u + c;
                src[idx]  = s;
                dst0[idx] = d;
            }
        }
        memcpy(dref, dst0, bytes);
        memcpy(dgot, dst0, bytes);
        memcpy(inp, src, bytes);
        kn_rgba_copy_alpha_only_scalar(dref, src, n);
        kn_rgba_copy_alpha_only(dgot, src, n);
        kn_rgba_copy_alpha_only(inp, inp, n);
        for (size_t i = 0; i < bytes; i++) {
            const int exp = ((i & 3u) == 3u) ? (int)src[i] : (int)dst0[i];
            const int d0 = abs((int)dgot[i] - (int)dref[i]);
            const int d1 = abs((int)inp[i] - (int)src[i]);
            if (d0 > max_lsb) max_lsb = d0;
            if (d1 > max_lsb) max_lsb = d1;
            if (d0 != 0 || d1 != 0 || (int)dgot[i] != exp) {
                if (errors < 8) {
                    fprintf(stderr, "FAIL rgba_copy_alpha_only sweep i=%zu s=%u d=%u exp=%d ref=%u got=%u inp=%u\n",
                            i, src[i], dst0[i], exp, dref[i], dgot[i], inp[i]);
                }
                errors++;
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0 = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *dst0 = raw_dst0 + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;

            uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i]  = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_copy_alpha_only_scalar(dref, src, n);
            kn_rgba_copy_alpha_only(dgot, src, n);
            kn_rgba_copy_alpha_only(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)src[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_copy_alpha_only n=%zu off=%d idx=%zu ref=%u got=%u inp=%u src=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], src[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_copy_alpha_only sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inp);
        }
    }

    printf("rgba_copy_alpha_only: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_fill_rgb_keep_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t rgb_cases[][3] = {
        {0x00u, 0x00u, 0x00u},
        {0xffu, 0xffu, 0xffu},
        {0xffu, 0x00u, 0x80u},
        {0x12u, 0x34u, 0x56u},
        {0xdeu, 0xadu, 0xbeu}
    };
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF sweep for (r, g, b, a) bytes across 256 px (1024 B). */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *dst0 = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        if (!dst0 || !dref || !dgot) {
            free(dst0); free(dref); free(dgot);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            dst0[i * 4u + 0u] = (uint8_t)(255u - i);
            dst0[i * 4u + 1u] = (uint8_t)((i * 37u) & 255u);
            dst0[i * 4u + 2u] = (uint8_t)((i * 97u) & 255u);
            dst0[i * 4u + 3u] = (uint8_t)i;
        }
        for (size_t v = 0; v < 256u; v++) {
            const uint8_t r = (uint8_t)v;
            const uint8_t g = (uint8_t)((v * 53u + 17u) & 255u);
            const uint8_t b = (uint8_t)(255u - v);
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            kn_rgba_fill_rgb_keep_alpha_scalar(dref, r, g, b, n);
            kn_rgba_fill_rgb_keep_alpha(dgot, r, g, b, n);
            for (size_t i = 0; i < bytes; i++) {
                const size_t ch = i & 3u;
                const int exp = (ch == 0u) ? (int)r : (ch == 1u) ? (int)g : (ch == 2u) ? (int)b : (int)dst0[i];
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d0 != 0 || (int)dgot[i] != exp) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_fill_rgb_keep_alpha sweep v=%zu i=%zu exp=%d ref=%u got=%u\n",
                                v, i, exp, dref[i], dgot[i]);
                    }
                    errors++;
                }
            }
        }
        free(dst0); free(dref); free(dgot);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, in-place safety. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            for (size_t tc = 0; tc < sizeof(rgb_cases) / sizeof(rgb_cases[0]); tc++) {
                const uint8_t r = rgb_cases[tc][0];
                const uint8_t g = rgb_cases[tc][1];
                const uint8_t b = rgb_cases[tc][2];
                const size_t bytes = n * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_dst0 = (uint8_t *)malloc(alloc);
                uint8_t *raw_dref = (uint8_t *)malloc(alloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
                if (!raw_dst0 || !raw_dref || !raw_dgot) {
                    free(raw_dst0); free(raw_dref); free(raw_dgot);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *dst0 = raw_dst0 + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;

                uint8_t *sent_bufs[2] = {raw_dref, raw_dgot};
                for (int k = 0; k < 2; k++) {
                    memcpy(sent_bufs[k] + base, sent, 4u);
                    memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
                }

                for (size_t i = 0; i < bytes; i++) {
                    dst0[i] = (uint8_t)(rng_u32() & 255u);
                }
                if (bytes > 0u) {
                    memcpy(dref, dst0, bytes);
                    memcpy(dgot, dst0, bytes);
                }

                kn_rgba_fill_rgb_keep_alpha_scalar(dref, r, g, b, n);
                kn_rgba_fill_rgb_keep_alpha(dgot, r, g, b, n);

                for (size_t i = 0; i < bytes; i++) {
                    const int d0 = abs((int)dgot[i] - (int)dref[i]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d0 != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_fill_rgb_keep_alpha n=%zu off=%d tc=%zu idx=%zu ref=%u got=%u\n",
                                    n, off, tc, i, dref[i], dgot[i]);
                        }
                        errors++;
                    }
                }
                for (int k = 0; k < 2; k++) {
                    if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                        memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_fill_rgb_keep_alpha sentinel n=%zu off=%d tc=%zu k=%d\n", n, off, tc, k);
                        errors++;
                    }
                }
                free(raw_dst0); free(raw_dref); free(raw_dgot);
            }
        }
    }

    printf("rgba_fill_rgb_keep_a: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w37(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_copy_alpha_only_scalar(dst, src, npx);
            kn_rgba_copy_alpha_only(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_copy_alpha_only_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_copy_alpha_only(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_copy_alpha_only %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!dst) continue;
        for (size_t i = 0; i < npx * 4u; i++) {
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_fill_rgb_keep_alpha_scalar(dst, 0x12u, 0x34u, 0x56u, npx);
            kn_rgba_fill_rgb_keep_alpha(dst, 0x12u, 0x34u, 0x56u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_fill_rgb_keep_alpha_scalar(dst, 0x12u, 0x34u, 0x56u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_fill_rgb_keep_alpha(dst, 0x12u, 0x34u, 0x56u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_fill_rgb_keep_a %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(dst);
    }
}

static int test_rgba_soft_mask_u8(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t key_masks[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF x 0x00..0xFF exhaustive alpha*mask sweep (65536 px = 256 KiB). */
    {
        const size_t n = 65536u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *mask = (uint8_t *)malloc(n);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !mask || !dref || !dgot || !inp) {
            free(src); free(mask); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            const uint8_t a = (uint8_t)(i & 255u);
            const uint8_t m = (uint8_t)((i >> 8) & 255u);
            src[i * 4u + 0u] = (uint8_t)((i * 37u) & 255u);
            src[i * 4u + 1u] = (uint8_t)((i * 97u) & 255u);
            src[i * 4u + 2u] = (uint8_t)(255u - a);
            src[i * 4u + 3u] = a;
            mask[i] = m;
        }
        memcpy(inp, src, bytes);
        kn_rgba_soft_mask_u8_scalar(dref, src, mask, n);
        kn_rgba_soft_mask_u8(dgot, src, mask, n);
        kn_rgba_soft_mask_u8(inp, inp, mask, n);
        for (size_t i = 0; i < n; i++) {
            const size_t off = i * 4u;
            const uint32_t x = (uint32_t)src[off + 3u] * (uint32_t)mask[i] + 128u;
            const uint8_t exp_a = (uint8_t)((x + (x >> 8)) >> 8);
            for (size_t c = 0; c < 4u; c++) {
                const int exp = (c == 3u) ? (int)exp_a : (int)src[off + c];
                const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                const int d1 = abs((int)inp[off + c] - (int)dref[off + c]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_soft_mask_u8 sweep i=%zu c=%zu a=%u m=%u exp=%d ref=%u got=%u inp=%u\n",
                                i, c, src[off + 3u], mask[i], exp, dref[off + c], dgot[off + c], inp[off + c]);
                    }
                    errors++;
                }
            }
        }
        free(src); free(mask); free(dref); free(dgot); free(inp);
    }

    /* Full 0x00..0xFF sweep across mask = 0/1/127/128/254/255. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *mask = (uint8_t *)malloc(n);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        if (!src || !mask || !dref || !dgot) {
            free(src); free(mask); free(dref); free(dgot);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            src[i * 4u + 0u] = (uint8_t)i;
            src[i * 4u + 1u] = (uint8_t)(255u - i);
            src[i * 4u + 2u] = (uint8_t)((i * 53u) & 255u);
            src[i * 4u + 3u] = (uint8_t)i;
        }
        for (size_t mk = 0; mk < sizeof(key_masks) / sizeof(key_masks[0]); mk++) {
            memset(mask, key_masks[mk], n);
            kn_rgba_soft_mask_u8_scalar(dref, src, mask, n);
            kn_rgba_soft_mask_u8(dgot, src, mask, n);
            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d0 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_soft_mask_u8 key mask=%u i=%zu ref=%u got=%u\n",
                                key_masks[mk], i, dref[i], dgot[i]);
                    }
                    errors++;
                }
            }
        }
        free(src); free(mask); free(dref); free(dgot);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            const size_t malloc_sz = n + 12u;
            uint8_t *raw_src  = (uint8_t *)malloc(alloc);
            uint8_t *raw_mask = (uint8_t *)malloc(malloc_sz);
            uint8_t *raw_dref = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_mask || !raw_dref || !raw_dgot || !raw_inp) {
                free(raw_src); free(raw_mask); free(raw_dref); free(raw_dgot); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src  = raw_src + base + 4u;
            uint8_t *mask = raw_mask + base + 4u;
            uint8_t *dref = raw_dref + base + 4u;
            uint8_t *dgot = raw_dgot + base + 4u;
            uint8_t *inp  = raw_inp + base + 4u;

            uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
            for (int k = 0; k < 3; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }
            memcpy(raw_mask + base, sent, 4u);
            memcpy(raw_mask + base + 4u + n, sent, 4u);

            for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)(rng_u32() & 255u);
            for (size_t i = 0; i < n; i++) mask[i] = (uint8_t)(rng_u32() & 255u);
            if (bytes > 0u) memcpy(inp, src, bytes);

            kn_rgba_soft_mask_u8_scalar(dref, src, mask, n);
            kn_rgba_soft_mask_u8(dgot, src, mask, n);
            kn_rgba_soft_mask_u8(inp, inp, mask, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)dref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_soft_mask_u8 n=%zu off=%d idx=%zu ref=%u got=%u inp=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 3; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_soft_mask_u8 sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            if (memcmp(raw_mask + base, sent, 4u) != 0 ||
                memcmp(raw_mask + base + 4u + n, sent, 4u) != 0) {
                if (errors < 8) fprintf(stderr, "FAIL rgba_soft_mask_u8 mask sentinel n=%zu off=%d\n", n, off);
                errors++;
            }
            free(raw_src); free(raw_mask); free(raw_dref); free(raw_dgot); free(raw_inp);
        }
    }

    printf("rgba_soft_mask_u8:    backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_premul_alpha_const(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t key_alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across alpha = 0/1/127/128/254/255 and all 256 alphas. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dref || !dgot || !inp) {
            free(src); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t i = 0; i < n; i++) {
            src[i * 4u + 0u] = (uint8_t)i;
            src[i * 4u + 1u] = (uint8_t)(255u - i);
            src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
            src[i * 4u + 3u] = (uint8_t)((i * 41u + 7u) & 255u);
        }
        for (size_t a = 0u; a < 256u; a++) {
            memcpy(inp, src, bytes);
            kn_rgba_premul_alpha_const_scalar(dref, src, (uint8_t)a, n);
            kn_rgba_premul_alpha_const(dgot, src, (uint8_t)a, n);
            kn_rgba_premul_alpha_const(inp, inp, (uint8_t)a, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)src[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)a + 128u;
                        exp = (int)((x + (x >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)dref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_premul_alpha_const sweep a=%zu i=%zu c=%zu s=%u exp=%d ref=%u got=%u inp=%u\n",
                                    a, i, c, src[off + c], exp, dref[off + c], dgot[off + c], inp[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            for (size_t ai = 0; ai < sizeof(key_alphas) / sizeof(key_alphas[0]); ai++) {
                const uint8_t alpha = key_alphas[ai];
                const size_t bytes = n * 4u;
                const size_t alloc = bytes + 12u;
                uint8_t *raw_src  = (uint8_t *)malloc(alloc);
                uint8_t *raw_dref = (uint8_t *)malloc(alloc);
                uint8_t *raw_dgot = (uint8_t *)malloc(alloc);
                uint8_t *raw_inp  = (uint8_t *)malloc(alloc);
                if (!raw_src || !raw_dref || !raw_dgot || !raw_inp) {
                    free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
                    errors++;
                    continue;
                }
                const size_t base = (size_t)off;
                uint8_t *src  = raw_src + base + 4u;
                uint8_t *dref = raw_dref + base + 4u;
                uint8_t *dgot = raw_dgot + base + 4u;
                uint8_t *inp  = raw_inp + base + 4u;

                uint8_t *sent_bufs[3] = {raw_dref, raw_dgot, raw_inp};
                for (int k = 0; k < 3; k++) {
                    memcpy(sent_bufs[k] + base, sent, 4u);
                    memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
                }

                for (size_t i = 0; i < bytes; i++) src[i] = (uint8_t)(rng_u32() & 255u);
                if (bytes > 0u) memcpy(inp, src, bytes);

                kn_rgba_premul_alpha_const_scalar(dref, src, alpha, n);
                kn_rgba_premul_alpha_const(dgot, src, alpha, n);
                kn_rgba_premul_alpha_const(inp, inp, alpha, n);

                for (size_t i = 0; i < bytes; i++) {
                    const int d0 = abs((int)dgot[i] - (int)dref[i]);
                    const int d1 = abs((int)inp[i] - (int)dref[i]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_premul_alpha_const n=%zu off=%d alpha=%u idx=%zu ref=%u got=%u inp=%u\n",
                                    n, off, alpha, i, dref[i], dgot[i], inp[i]);
                        }
                        errors++;
                    }
                }
                for (int k = 0; k < 3; k++) {
                    if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                        memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                        if (errors < 8) fprintf(stderr, "FAIL rgba_premul_alpha_const sentinel n=%zu off=%d alpha=%u k=%d\n", n, off, alpha, k);
                        errors++;
                    }
                }
                free(raw_src); free(raw_dref); free(raw_dgot); free(raw_inp);
            }
        }
    }

    printf("rgba_premul_alpha_cn: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w38(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        uint8_t *mask = (uint8_t *)malloc(npx);
        if (!src || !dst || !mask) {
            free(src); free(dst); free(mask);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) src[i] = (uint8_t)(rng_u32() & 255u);
        for (size_t i = 0; i < npx; i++) mask[i] = (uint8_t)(rng_u32() & 255u);

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_soft_mask_u8_scalar(dst, src, mask, npx);
            kn_rgba_soft_mask_u8(dst, src, mask, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_soft_mask_u8_scalar(dst, src, mask, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_soft_mask_u8(dst, src, mask, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_soft_mask_u8    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst); free(mask);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) src[i] = (uint8_t)(rng_u32() & 255u);

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_premul_alpha_const_scalar(dst, src, 193u, npx);
            kn_rgba_premul_alpha_const(dst, src, 193u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_premul_alpha_const_scalar(dst, src, 193u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_premul_alpha_const(dst, src, 193u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_premul_alpha_cn %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_add_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t key_alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across src.a = 0/1/127/128/254/255. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src  = (uint8_t *)malloc(bytes);
        uint8_t *dst0 = (uint8_t *)malloc(bytes);
        uint8_t *dref = (uint8_t *)malloc(bytes);
        uint8_t *dgot = (uint8_t *)malloc(bytes);
        uint8_t *inp  = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t ai = 0; ai < sizeof(key_alphas) / sizeof(key_alphas[0]); ai++) {
            const uint8_t sa = key_alphas[ai];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = sa;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)i;
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_add_alpha_scalar(dref, src, n);
            kn_rgba_blend_add_alpha(dgot, src, n);
            kn_rgba_blend_add_alpha(inp, inp, n);

            uint8_t *inpref = (uint8_t *)malloc(bytes);
            if (!inpref) {
                free(src); free(dst0); free(dref); free(dgot); free(inp);
                *out_errors += 1;
                return 1;
            }
            memcpy(inpref, src, bytes);
            kn_rgba_blend_add_alpha_scalar(inpref, inpref, n);

            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)sa + 128u;
                        const uint32_t t = (x + (x >> 8)) >> 8;
                        const uint32_t s = (uint32_t)dst0[off + c] + t;
                        exp = (int)(s > 255u ? 255u : s);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_add_alpha sweep sa=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    sa, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
            free(inpref);
        }
        free(src); free(dst0); free(dref); free(dgot); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_add_alpha_scalar(dref, src, n);
            kn_rgba_blend_add_alpha(dgot, src, n);
            kn_rgba_blend_add_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_add_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_add_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_add_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_add_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_lerp_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const uint8_t key_alphas[] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across src.a = 0/1/127/128/254/255. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            return 1;
        }
        for (size_t ai = 0; ai < sizeof(key_alphas) / sizeof(key_alphas[0]); ai++) {
            const uint8_t sa = key_alphas[ai];
            const uint32_t inv = 255u - (uint32_t)sa;
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = sa;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)i;
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_lerp_alpha_scalar(dref, src, n);
            kn_rgba_lerp_alpha(dgot, src, n);
            kn_rgba_lerp_alpha_scalar(inpref, inpref, n);
            kn_rgba_lerp_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)sa +
                                           (uint32_t)dst0[off + c] * inv + 128u;
                        exp = (int)((x + (x >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_lerp_alpha sweep sa=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    sa, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_lerp_alpha_scalar(dref, src, n);
            kn_rgba_lerp_alpha(dgot, src, n);
            kn_rgba_lerp_alpha_scalar(inpref, inpref, n);
            kn_rgba_lerp_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_lerp_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_lerp_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_lerp_alpha:      backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w39(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_add_alpha_scalar(dst, src, npx);
            kn_rgba_blend_add_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_add_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_add_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_add_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_lerp_alpha_scalar(dst, src, npx);
            kn_rgba_lerp_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_lerp_alpha      %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_add_const_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key alpha values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = (uint8_t)((i * 13u + 5u) & 255u);
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)i;
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_add_const_alpha_scalar(dref, src, a, n);
            kn_rgba_blend_add_const_alpha(dgot, src, a, n);
            kn_rgba_blend_add_const_alpha_scalar(inpref, inpref, a, n);
            kn_rgba_blend_add_const_alpha(inp, inp, a, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)a + 128u;
                        const uint32_t t = (x + (x >> 8)) >> 8;
                        const uint32_t s = (uint32_t)dst0[off + c] + t;
                        exp = (int)(s > 255u ? 255u : s);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_add_const_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t a = alphas[(n + (size_t)off) % (sizeof(alphas) / sizeof(alphas[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_add_const_alpha_scalar(dref, src, a, n);
            kn_rgba_blend_add_const_alpha(dgot, src, a, n);
            kn_rgba_blend_add_const_alpha_scalar(inpref, inpref, a, n);
            kn_rgba_blend_add_const_alpha(inp, inp, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_add_const_alpha n=%zu off=%d a=%u idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, a, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_add_const_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_add_const_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_lerp_rgb_keep_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t ts[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key t values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t tidx = 0; tidx < sizeof(ts) / sizeof(ts[0]); tidx++) {
            const uint8_t t = ts[tidx];
            const uint32_t inv = 255u - (uint32_t)t;
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = (uint8_t)((i * 13u + 5u) & 255u);
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)i;
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_lerp_rgb_keep_alpha_scalar(dref, src, t, n);
            kn_rgba_lerp_rgb_keep_alpha(dgot, src, t, n);
            kn_rgba_lerp_rgb_keep_alpha_scalar(inpref, inpref, t, n);
            kn_rgba_lerp_rgb_keep_alpha(inp, inp, t, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)t +
                                           (uint32_t)dst0[off + c] * inv + 128u;
                        exp = (int)((x + (x >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_lerp_rgb_keep_alpha sweep t=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    t, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t t = ts[(n + (size_t)off) % (sizeof(ts) / sizeof(ts[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_lerp_rgb_keep_alpha_scalar(dref, src, t, n);
            kn_rgba_lerp_rgb_keep_alpha(dgot, src, t, n);
            kn_rgba_lerp_rgb_keep_alpha_scalar(inpref, inpref, t, n);
            kn_rgba_lerp_rgb_keep_alpha(inp, inp, t, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_lerp_rgb_keep_alpha n=%zu off=%d t=%u idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, t, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_lerp_rgb_keep_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_lerp_rgb_keep_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w40(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_add_const_alpha_scalar(dst, src, 173u, npx);
            kn_rgba_blend_add_const_alpha(dst, src, 173u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_add_const_alpha_scalar(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_add_const_alpha(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_add_const_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_lerp_rgb_keep_alpha_scalar(dst, src, 173u, npx);
            kn_rgba_lerp_rgb_keep_alpha(dst, src, 173u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_rgb_keep_alpha_scalar(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_lerp_rgb_keep_alpha(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_lerp_rgb_keep_alpha   %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_sub_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values (including underflow). */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_sub_alpha_scalar(dref, src, n);
            kn_rgba_blend_sub_alpha(dgot, src, n);
            kn_rgba_blend_sub_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_sub_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)a + 128u;
                        const uint32_t t = (x + (x >> 8)) >> 8;
                        const uint32_t d = (uint32_t)dst0[off + c];
                        exp = (int)(d > t ? (d - t) : 0u);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_sub_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (n > 0u) {
                src[3u] = alphas[(n + (size_t)off) % (sizeof(alphas) / sizeof(alphas[0]))];
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_sub_alpha_scalar(dref, src, n);
            kn_rgba_blend_sub_alpha(dgot, src, n);
            kn_rgba_blend_sub_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_sub_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_sub_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_sub_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_sub_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_sub_const_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key alpha values (including underflow). */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = (uint8_t)((i * 13u + 5u) & 255u);
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_sub_const_alpha_scalar(dref, src, a, n);
            kn_rgba_blend_sub_const_alpha(dgot, src, a, n);
            kn_rgba_blend_sub_const_alpha_scalar(inpref, inpref, a, n);
            kn_rgba_blend_sub_const_alpha(inp, inp, a, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t x = (uint32_t)src[off + c] * (uint32_t)a + 128u;
                        const uint32_t t = (x + (x >> 8)) >> 8;
                        const uint32_t d = (uint32_t)dst0[off + c];
                        exp = (int)(d > t ? (d - t) : 0u);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_sub_const_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const uint8_t a = alphas[(n + (size_t)off) % (sizeof(alphas) / sizeof(alphas[0]))];
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_sub_const_alpha_scalar(dref, src, a, n);
            kn_rgba_blend_sub_const_alpha(dgot, src, a, n);
            kn_rgba_blend_sub_const_alpha_scalar(inpref, inpref, a, n);
            kn_rgba_blend_sub_const_alpha(inp, inp, a, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_sub_const_alpha n=%zu off=%d a=%u idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, a, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_sub_const_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_sub_const_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w41(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_sub_alpha_scalar(dst, src, npx);
            kn_rgba_blend_sub_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_sub_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_sub_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_sub_alpha       %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_sub_const_alpha_scalar(dst, src, 173u, npx);
            kn_rgba_blend_sub_const_alpha(dst, src, 173u, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_sub_const_alpha_scalar(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_sub_const_alpha(dst, src, 173u, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_sub_const_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_multiply_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_multiply_alpha_scalar(dref, src, n);
            kn_rgba_blend_multiply_alpha(dgot, src, n);
            kn_rgba_blend_multiply_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_multiply_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t mx = (uint32_t)src[off + c] * d + 128u;
                        const uint32_t m = (mx + (mx >> 8)) >> 8;
                        const uint32_t bx = m * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_multiply_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_multiply_alpha_scalar(dref, src, n);
            kn_rgba_blend_multiply_alpha(dgot, src, n);
            kn_rgba_blend_multiply_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_multiply_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_multiply_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_multiply_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_multiply_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_screen_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_screen_alpha_scalar(dref, src, n);
            kn_rgba_blend_screen_alpha(dgot, src, n);
            kn_rgba_blend_screen_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_screen_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t sx = (255u - (uint32_t)src[off + c]) * (255u - d) + 128u;
                        const uint32_t s = 255u - ((sx + (sx >> 8)) >> 8);
                        const uint32_t bx = s * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_screen_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_screen_alpha_scalar(dref, src, n);
            kn_rgba_blend_screen_alpha(dgot, src, n);
            kn_rgba_blend_screen_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_screen_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_screen_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_screen_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_screen_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w42(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_multiply_alpha_scalar(dst, src, npx);
            kn_rgba_blend_multiply_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_multiply_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_multiply_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_multiply_alpha  %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_screen_alpha_scalar(dst, src, npx);
            kn_rgba_blend_screen_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_screen_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_screen_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_screen_alpha    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_darken_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_darken_alpha_scalar(dref, src, n);
            kn_rgba_blend_darken_alpha(dgot, src, n);
            kn_rgba_blend_darken_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_darken_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t s = (uint32_t)src[off + c];
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t m = s < d ? s : d;
                        const uint32_t bx = m * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_darken_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_darken_alpha_scalar(dref, src, n);
            kn_rgba_blend_darken_alpha(dgot, src, n);
            kn_rgba_blend_darken_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_darken_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_darken_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_darken_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_darken_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_lighten_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_lighten_alpha_scalar(dref, src, n);
            kn_rgba_blend_lighten_alpha(dgot, src, n);
            kn_rgba_blend_lighten_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_lighten_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t s = (uint32_t)src[off + c];
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t m = s > d ? s : d;
                        const uint32_t bx = m * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_lighten_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_lighten_alpha_scalar(dref, src, n);
            kn_rgba_blend_lighten_alpha(dgot, src, n);
            kn_rgba_blend_lighten_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_lighten_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_lighten_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_lighten_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_lighten_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w43(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_darken_alpha_scalar(dst, src, npx);
            kn_rgba_blend_darken_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_darken_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_darken_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_darken_alpha    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_lighten_alpha_scalar(dst, src, npx);
            kn_rgba_blend_lighten_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_lighten_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_lighten_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_lighten_alpha   %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_difference_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_difference_alpha_scalar(dref, src, n);
            kn_rgba_blend_difference_alpha(dgot, src, n);
            kn_rgba_blend_difference_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_difference_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t s = (uint32_t)src[off + c];
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t diff = s >= d ? (s - d) : (d - s);
                        const uint32_t bx = diff * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_difference_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_difference_alpha_scalar(dref, src, n);
            kn_rgba_blend_difference_alpha(dgot, src, n);
            kn_rgba_blend_difference_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_difference_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_difference_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_difference_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_difference_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_exclusion_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        uint8_t *excl   = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp || !excl) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(excl);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            kn_rgba_exclusion_u8_scalar(excl, src, dst0, n);
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_exclusion_alpha_scalar(dref, src, n);
            kn_rgba_blend_exclusion_alpha(dgot, src, n);
            kn_rgba_blend_exclusion_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_exclusion_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t e = (uint32_t)excl[off + c];
                        const uint32_t bx = e * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_exclusion_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(excl);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_exclusion_alpha_scalar(dref, src, n);
            kn_rgba_blend_exclusion_alpha(dgot, src, n);
            kn_rgba_blend_exclusion_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_exclusion_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_exclusion_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_exclusion_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_exclusion_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w44(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_difference_alpha_scalar(dst, src, npx);
            kn_rgba_blend_difference_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_difference_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_difference_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_difference_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_exclusion_alpha_scalar(dst, src, npx);
            kn_rgba_blend_exclusion_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_exclusion_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_exclusion_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_exclusion_alpha  %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_overlay_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        uint8_t *ovl    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp || !ovl) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(ovl);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            kn_rgba_overlay_u8_scalar(ovl, src, dst0, n);
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_overlay_alpha_scalar(dref, src, n);
            kn_rgba_blend_overlay_alpha(dgot, src, n);
            kn_rgba_blend_overlay_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_overlay_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t o = (uint32_t)ovl[off + c];
                        const uint32_t bx = o * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_overlay_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(ovl);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_overlay_alpha_scalar(dref, src, n);
            kn_rgba_blend_overlay_alpha(dgot, src, n);
            kn_rgba_blend_overlay_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_overlay_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_overlay_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_overlay_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_overlay_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_hard_light_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        uint8_t *hlt    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp || !hlt) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(hlt);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            kn_rgba_hard_light_u8_scalar(hlt, src, dst0, n);
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_hard_light_alpha_scalar(dref, src, n);
            kn_rgba_blend_hard_light_alpha(dgot, src, n);
            kn_rgba_blend_hard_light_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_hard_light_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t h = (uint32_t)hlt[off + c];
                        const uint32_t bx = h * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_hard_light_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(hlt);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_hard_light_alpha_scalar(dref, src, n);
            kn_rgba_blend_hard_light_alpha(dgot, src, n);
            kn_rgba_blend_hard_light_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_hard_light_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_hard_light_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_hard_light_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_hard_light_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w45(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_overlay_alpha_scalar(dst, src, npx);
            kn_rgba_blend_overlay_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_overlay_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_overlay_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_overlay_alpha    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_hard_light_alpha_scalar(dst, src, npx);
            kn_rgba_blend_hard_light_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_hard_light_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_hard_light_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_hard_light_alpha %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_rgba_blend_average_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        uint8_t *avg    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp || !avg) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(avg);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            kn_rgba_avg_u8_scalar(avg, src, dst0, n);
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_average_alpha_scalar(dref, src, n);
            kn_rgba_blend_average_alpha(dgot, src, n);
            kn_rgba_blend_average_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_average_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const uint32_t d = (uint32_t)dst0[off + c];
                        const uint32_t m = (uint32_t)avg[off + c];
                        const uint32_t bx = m * (uint32_t)a + d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_average_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp); free(avg);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_average_alpha_scalar(dref, src, n);
            kn_rgba_blend_average_alpha(dgot, src, n);
            kn_rgba_blend_average_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_average_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_average_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_average_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_average_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static int test_rgba_blend_negation_alpha(int *out_errors, int *out_max_lsb) {
    static const uint8_t sent[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    int errors = 0;
    int max_lsb = 0;

    /* Full 0x00..0xFF value sweep across key src.a values. */
    {
        const size_t n = 256u;
        const size_t bytes = n * 4u;
        uint8_t *src    = (uint8_t *)malloc(bytes);
        uint8_t *dst0   = (uint8_t *)malloc(bytes);
        uint8_t *dref   = (uint8_t *)malloc(bytes);
        uint8_t *dgot   = (uint8_t *)malloc(bytes);
        uint8_t *inpref = (uint8_t *)malloc(bytes);
        uint8_t *inp    = (uint8_t *)malloc(bytes);
        if (!src || !dst0 || !dref || !dgot || !inpref || !inp) {
            free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
            *out_errors += 1;
            *out_max_lsb = 0;
            return 1;
        }
        for (size_t aidx = 0; aidx < sizeof(alphas) / sizeof(alphas[0]); aidx++) {
            const uint8_t a = alphas[aidx];
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)i;
                src[i * 4u + 1u] = (uint8_t)(255u - i);
                src[i * 4u + 2u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 3u] = a;
                dst0[i * 4u + 0u] = (uint8_t)((i * 41u + 7u) & 255u);
                dst0[i * 4u + 1u] = (uint8_t)(255u - ((i * 19u) & 255u));
                dst0[i * 4u + 2u] = (uint8_t)(i >> 1);
                dst0[i * 4u + 3u] = (uint8_t)((i * 97u + 3u) & 255u);
            }
            memcpy(dref, dst0, bytes);
            memcpy(dgot, dst0, bytes);
            memcpy(inpref, src, bytes);
            memcpy(inp, src, bytes);
            kn_rgba_blend_negation_alpha_scalar(dref, src, n);
            kn_rgba_blend_negation_alpha(dgot, src, n);
            kn_rgba_blend_negation_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_negation_alpha(inp, inp, n);
            for (size_t i = 0; i < n; i++) {
                const size_t off = i * 4u;
                for (size_t c = 0; c < 4u; c++) {
                    int exp;
                    if (c == 3u) {
                        exp = (int)dst0[off + 3u];
                    } else {
                        const int32_t s = (int32_t)src[off + c];
                        const int32_t d = (int32_t)dst0[off + c];
                        const int32_t t = 255 - s - d;
                        const uint32_t neg = 255u - (uint32_t)(t < 0 ? -t : t);
                        const uint32_t bx = neg * (uint32_t)a + (uint32_t)d * (255u - (uint32_t)a) + 128u;
                        exp = (int)((bx + (bx >> 8)) >> 8);
                    }
                    const int d0 = abs((int)dgot[off + c] - (int)dref[off + c]);
                    const int d1 = abs((int)inp[off + c] - (int)inpref[off + c]);
                    if (d0 > max_lsb) max_lsb = d0;
                    if (d1 > max_lsb) max_lsb = d1;
                    if (d0 != 0 || d1 != 0 || (int)dgot[off + c] != exp) {
                        if (errors < 8) {
                            fprintf(stderr, "FAIL rgba_blend_negation_alpha sweep a=%u i=%zu c=%zu exp=%d ref=%u got=%u inp=%u inpref=%u\n",
                                    a, i, c, exp, dref[off + c], dgot[off + c], inp[off + c], inpref[off + c]);
                        }
                        errors++;
                    }
                }
            }
        }
        free(src); free(dst0); free(dref); free(dgot); free(inpref); free(inp);
    }

    /* Counts 0..33 px, unaligned +1 offsets, 4-byte sentinels, aliasing dst == src. */
    for (size_t n = 0u; n <= 33u; n++) {
        for (int off = 0; off <= 1; off++) {
            const size_t bytes = n * 4u;
            const size_t alloc = bytes + 12u;
            uint8_t *raw_src    = (uint8_t *)malloc(alloc);
            uint8_t *raw_dst0   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dref   = (uint8_t *)malloc(alloc);
            uint8_t *raw_dgot   = (uint8_t *)malloc(alloc);
            uint8_t *raw_inpref = (uint8_t *)malloc(alloc);
            uint8_t *raw_inp    = (uint8_t *)malloc(alloc);
            if (!raw_src || !raw_dst0 || !raw_dref || !raw_dgot || !raw_inpref || !raw_inp) {
                free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
                errors++;
                continue;
            }
            const size_t base = (size_t)off;
            uint8_t *src    = raw_src + base + 4u;
            uint8_t *dst0   = raw_dst0 + base + 4u;
            uint8_t *dref   = raw_dref + base + 4u;
            uint8_t *dgot   = raw_dgot + base + 4u;
            uint8_t *inpref = raw_inpref + base + 4u;
            uint8_t *inp    = raw_inp + base + 4u;

            uint8_t *sent_bufs[4] = {raw_dref, raw_dgot, raw_inpref, raw_inp};
            for (int k = 0; k < 4; k++) {
                memcpy(sent_bufs[k] + base, sent, 4u);
                memcpy(sent_bufs[k] + base + 4u + bytes, sent, 4u);
            }

            for (size_t i = 0; i < bytes; i++) {
                src[i] = (uint8_t)(rng_u32() & 255u);
                dst0[i] = (uint8_t)(rng_u32() & 255u);
            }
            if (bytes > 0u) {
                memcpy(dref, dst0, bytes);
                memcpy(dgot, dst0, bytes);
                memcpy(inpref, src, bytes);
                memcpy(inp, src, bytes);
            }

            kn_rgba_blend_negation_alpha_scalar(dref, src, n);
            kn_rgba_blend_negation_alpha(dgot, src, n);
            kn_rgba_blend_negation_alpha_scalar(inpref, inpref, n);
            kn_rgba_blend_negation_alpha(inp, inp, n);

            for (size_t i = 0; i < bytes; i++) {
                const int d0 = abs((int)dgot[i] - (int)dref[i]);
                const int d1 = abs((int)inp[i] - (int)inpref[i]);
                if (d0 > max_lsb) max_lsb = d0;
                if (d1 > max_lsb) max_lsb = d1;
                if (d0 != 0 || d1 != 0) {
                    if (errors < 8) {
                        fprintf(stderr, "FAIL rgba_blend_negation_alpha n=%zu off=%d idx=%zu ref=%u got=%u inp=%u inpref=%u\n",
                                n, off, i, dref[i], dgot[i], inp[i], inpref[i]);
                    }
                    errors++;
                }
            }
            for (int k = 0; k < 4; k++) {
                if (memcmp(sent_bufs[k] + base, sent, 4u) != 0 ||
                    memcmp(sent_bufs[k] + base + 4u + bytes, sent, 4u) != 0) {
                    if (errors < 8) fprintf(stderr, "FAIL rgba_blend_negation_alpha sentinel n=%zu off=%d k=%d\n", n, off, k);
                    errors++;
                }
            }
            free(raw_src); free(raw_dst0); free(raw_dref); free(raw_dgot); free(raw_inpref); free(raw_inp);
        }
    }

    printf("rgba_blend_negation_alpha: backend=%s max_lsb_err=%d parity_errors=%d\n",
           kn_client_asm_backend_name(), max_lsb, errors);
    *out_errors += errors;
    *out_max_lsb = max_lsb;
    return errors == 0 ? 0 : 1;
}

static void bench_w46(void) {
    static const size_t px_sizes[] = {1024u, 16384u, 65536u};
    static const int px_iters[] = {20000, 2000, 500};

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_average_alpha_scalar(dst, src, npx);
            kn_rgba_blend_average_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_average_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_average_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_average_alpha    %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }

    for (size_t s = 0; s < sizeof(px_sizes) / sizeof(px_sizes[0]); s++) {
        const size_t npx = px_sizes[s];
        const int it = px_iters[s];
        const size_t kib = (npx * 4u) / 1024u;
        uint8_t *src = (uint8_t *)malloc(npx * 4u);
        uint8_t *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) {
            free(src); free(dst);
            continue;
        }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }

        volatile uint32_t sink = 0;
        for (int i = 0; i < 10; i++) {
            kn_rgba_blend_negation_alpha_scalar(dst, src, npx);
            kn_rgba_blend_negation_alpha(dst, src, npx);
        }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_negation_alpha_scalar(dst, src, npx);
            sink += dst[i & 255];
        }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) {
            kn_rgba_blend_negation_alpha(dst, src, npx);
            sink += dst[i & 255];
        }
        double t2 = now_ns();
        printf("bench rgba_blend_negation_alpha   %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);

        free(src); free(dst);
    }
}

static int test_w47_blend_pair(const char *name,
                               void (*fn_scalar)(uint8_t *, const uint8_t *, size_t),
                               void (*fn_simd)(uint8_t *, const uint8_t *, size_t),
                               int *out_max_lsb) {
    int errors = 0, max_lsb = 0;
    const size_t max_px = 33u;
    const size_t guard = 16u;
    const size_t buf_sz = guard * 2u + (max_px + 4u) * 4u;
    uint8_t *sr = (uint8_t *)malloc(buf_sz), *dr = (uint8_t *)malloc(buf_sz);
    uint8_t *dg = (uint8_t *)malloc(buf_sz), *ir = (uint8_t *)malloc(buf_sz), *ig = (uint8_t *)malloc(buf_sz);
    if (!sr || !dr || !dg || !ir || !ig) {
        free(sr); free(dr); free(dg); free(ir); free(ig);
        return 1;
    }
    static const uint8_t alphas[6] = {0u, 1u, 127u, 128u, 254u, 255u};
    for (size_t off = 0; off < 2u; off++) {
        for (size_t n = 0; n <= max_px; n++) {
            memset(dr, 0xA5, buf_sz);
            memset(dg, 0xA5, buf_sz);
            memset(ir, 0x5A, buf_sz);
            memset(ig, 0x5A, buf_sz);
            uint8_t *src = sr + guard + off, *dref = dr + guard + off, *dgot = dg + guard + off;
            uint8_t *inpr = ir + guard + off, *inpg = ig + guard + off;
            for (size_t i = 0; i < n; i++) {
                src[i * 4u + 0u] = (uint8_t)((i * 37u + n * 11u) & 255u);
                src[i * 4u + 1u] = (uint8_t)((i * 73u + 19u) & 255u);
                src[i * 4u + 2u] = (uint8_t)(255u - ((i * 53u) & 255u));
                src[i * 4u + 3u] = alphas[(i + n) % 6u];
                dref[i * 4u + 0u] = dgot[i * 4u + 0u] = (uint8_t)((i * 29u + 7u) & 255u);
                dref[i * 4u + 1u] = dgot[i * 4u + 1u] = (uint8_t)((i * 61u + 200u) & 255u);
                dref[i * 4u + 2u] = dgot[i * 4u + 2u] = (uint8_t)((i * 17u) & 255u);
                dref[i * 4u + 3u] = dgot[i * 4u + 3u] = (uint8_t)(0x3Cu ^ (uint8_t)(i * 13u));
                memcpy(inpr + i * 4u, src + i * 4u, 4u);
                memcpy(inpg + i * 4u, src + i * 4u, 4u);
            }
            fn_scalar(dref, src, n);
            fn_simd(dgot, src, n);
            fn_scalar(inpr, inpr, n);
            fn_simd(inpg, inpg, n);
            for (size_t k = 0; k < buf_sz; k++) {
                int e1 = abs((int)dr[k] - (int)dg[k]);
                int e2 = abs((int)ir[k] - (int)ig[k]);
                if (e1 > max_lsb) max_lsb = e1;
                if (e2 > max_lsb) max_lsb = e2;
                if (e1 || e2) errors++;
            }
        }
    }
    /* Full 0x00..0xFF sweep across 6 alphas */
    free(sr); free(dr); free(dg); free(ir); free(ig);
    const size_t sn = 256u * 6u;
    sr = (uint8_t *)malloc(sn * 4u);
    dr = (uint8_t *)malloc(sn * 4u);
    dg = (uint8_t *)malloc(sn * 4u);
    if (!sr || !dr || !dg) { free(sr); free(dr); free(dg); return 1; }
    for (size_t a = 0; a < 6u; a++) {
        for (size_t v = 0; v < 256u; v++) {
            size_t i = a * 256u + v;
            sr[i * 4u + 0u] = (uint8_t)v;
            sr[i * 4u + 1u] = (uint8_t)(255u - v);
            sr[i * 4u + 2u] = (uint8_t)((v * 3u) & 255u);
            sr[i * 4u + 3u] = alphas[a];
            dr[i * 4u + 0u] = dg[i * 4u + 0u] = (uint8_t)(255u - v);
            dr[i * 4u + 1u] = dg[i * 4u + 1u] = (uint8_t)v;
            dr[i * 4u + 2u] = dg[i * 4u + 2u] = (uint8_t)((v * 7u + 5u) & 255u);
            dr[i * 4u + 3u] = dg[i * 4u + 3u] = (uint8_t)(v ^ 0xA5u);
        }
    }
    fn_scalar(dr, sr, sn);
    fn_simd(dg, sr, sn);
    for (size_t k = 0; k < sn * 4u; k++) {
        int e = abs((int)dr[k] - (int)dg[k]);
        if (e > max_lsb) max_lsb = e;
        if (e) errors++;
    }
    free(sr); free(dr); free(dg);
    *out_max_lsb = max_lsb;
    if (errors) fprintf(stderr, "FAIL %s errors=%d max_lsb=%d\n", name, errors, max_lsb);
    return errors;
}

static void bench_w47_pair(const char *name,
                           void (*fn_scalar)(uint8_t *, const uint8_t *, size_t),
                           void (*fn_simd)(uint8_t *, const uint8_t *, size_t)) {
    static const size_t px_sizes[3] = {1024u, 16384u, 65536u};
    static const int px_iters[3] = {4000, 300, 80};
    for (size_t s = 0; s < 3u; s++) {
        size_t npx = px_sizes[s], kib = (npx * 4u) / 1024u;
        int it = px_iters[s];
        uint8_t *src = (uint8_t *)malloc(npx * 4u), *dst = (uint8_t *)malloc(npx * 4u);
        if (!src || !dst) { free(src); free(dst); continue; }
        for (size_t i = 0; i < npx * 4u; i++) {
            src[i] = (uint8_t)(rng_u32() & 255u);
            dst[i] = (uint8_t)(rng_u32() & 255u);
        }
        volatile uint32_t sink = 0;
        for (int i = 0; i < 8; i++) { fn_scalar(dst, src, npx); fn_simd(dst, src, npx); }
        double t0 = now_ns();
        for (int i = 0; i < it; i++) { fn_scalar(dst, src, npx); sink += dst[i & 255]; }
        double t1 = now_ns();
        for (int i = 0; i < it; i++) { fn_simd(dst, src, npx); sink += dst[i & 255]; }
        double t2 = now_ns();
        printf("bench %-30s %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               name, npx, kib,
               (t1 - t0) / ((double)it * (double)npx),
               (t2 - t1) / ((double)it * (double)npx),
               (t1 - t0) / (t2 - t1), (unsigned)sink);
        free(src); free(dst);
    }
}

static int test_w51_const_pair(const char *name,
                               void (*fn_scalar)(uint8_t *, const uint8_t *, uint8_t, size_t),
                               void (*fn_simd)(uint8_t *, const uint8_t *, uint8_t, size_t),
                               int *out_max_lsb) {
    static const uint8_t alphas[5] = {0u, 1u, 127u, 128u, 255u};
    static const size_t lens[11] = {0, 1, 2, 3, 4, 7, 8, 9, 15, 16, 65};
    int errs = 0, max_lsb = 0;
    uint8_t src[65 * 4], dref[65 * 4], dgot[65 * 4];
    for (size_t i = 0; i < sizeof(src); i++) src[i] = (uint8_t)(rng_u32() & 0xffu);
    for (size_t ai = 0; ai < 5; ai++) {
        uint8_t a = alphas[ai];
        for (size_t li = 0; li < 11; li++) {
            size_t n = lens[li];
            for (size_t i = 0; i < n * 4; i++) { dref[i] = dgot[i] = (uint8_t)(rng_u32() & 0xffu); }
            fn_scalar(dref, src, a, n);
            fn_simd(dgot, src, a, n);
            for (size_t i = 0; i < n * 4; i++) {
                int d = (int)dref[i] - (int)dgot[i];
                if (d < 0) d = -d;
                if (d > max_lsb) max_lsb = d;
                if (d != 0) errs++;
            }
        }
    }
    if (errs) fprintf(stderr, "FAIL %s: errs=%d max_lsb=%d\n", name, errs, max_lsb);
    *out_max_lsb = max_lsb;
    return errs;
}

static void bench_w51_pair(const char *name,
                           void (*fn_scalar)(uint8_t *, const uint8_t *, uint8_t, size_t),
                           void (*fn_simd)(uint8_t *, const uint8_t *, uint8_t, size_t)) {
    static const size_t sizes[3] = {1024u, 16384u, 65536u};
    uint8_t *src = (uint8_t *)malloc(65536u * 4u);
    uint8_t *dst = (uint8_t *)malloc(65536u * 4u);
    if (!src || !dst) { free(src); free(dst); return; }
    for (size_t i = 0; i < 65536u * 4u; i++) { src[i] = (uint8_t)(i * 37u + 11u); dst[i] = (uint8_t)(i * 19u + 73u); }
    for (size_t si = 0; si < 3; si++) {
        size_t n = sizes[si];
        int iters = (n <= 1024u) ? 50000 : (n <= 16384u) ? 4000 : 1000;
        double t0 = now_ns();
        for (int it = 0; it < iters; it++) fn_scalar(dst, src, 180u, n);
        double ts = (now_ns() - t0) / ((double)iters * (double)n);
        uint32_t sink = dst[0] + dst[n * 2u] + dst[n * 4u - 1u];
        t0 = now_ns();
        for (int it = 0; it < iters; it++) fn_simd(dst, src, 180u, n);
        double tv = (now_ns() - t0) / ((double)iters * (double)n);
        sink += dst[0] + dst[n * 2u] + dst[n * 4u - 1u];
        printf("bench %-30s %5zu px (%3zu KiB): scalar=%.3f ns/px simd=%.3f ns/px speedup=%.2fx sink=%u\n",
               name, n, (n * 4u) >> 10, ts, tv, ts / tv, sink);
    }
    free(src); free(dst);
}

static int test_w61_vec4_scale(void) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const size_t sizes[] = {0u, 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 15u, 16u, 17u, 63u, 64u, 65u};
    static const float scales[] = {0.0f, -1.0f, 0.5f, 2.75f, -0.125f};
    int errors = 0;
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        const size_t n = sizes[si];
        const size_t bytes = n * 4u * sizeof(float);
        for (size_t off = 0; off < 16u; off += 4u) {
            uint8_t *raw_in = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_ref = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_got = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_ip = (uint8_t *)malloc(bytes + 64u);
            if (!raw_in || !raw_ref || !raw_got || !raw_ip) {
                free(raw_in); free(raw_ref); free(raw_got); free(raw_ip);
                return 1;
            }
            const size_t base = off;
            memcpy(raw_ref + base, sent, 4u); memcpy(raw_ref + base + 4u + bytes, sent, 4u);
            memcpy(raw_got + base, sent, 4u); memcpy(raw_got + base + 4u + bytes, sent, 4u);
            memcpy(raw_ip + base, sent, 4u);  memcpy(raw_ip + base + 4u + bytes, sent, 4u);
            float *in = (float *)(raw_in + base + 4u);
            float *ref = (float *)(raw_ref + base + 4u);
            float *got = (float *)(raw_got + base + 4u);
            float *ip = (float *)(raw_ip + base + 4u);
            for (size_t i = 0; i < n * 4u; i++) {
                in[i] = ((float)((int)(i * 37u % 200u) - 100)) * 0.25f;
            }
            for (size_t ki = 0; ki < sizeof(scales) / sizeof(scales[0]); ki++) {
                const float s = scales[ki];
                if (bytes > 0) memcpy(ip, in, bytes);
                kn_vec4_scale_batch_scalar(ref, in, s, n);
                kn_vec4_scale_batch(got, in, s, n);
                kn_vec4_scale_batch(ip, ip, s, n);
                if (bytes > 0 && (memcmp(ref, got, bytes) != 0 || memcmp(ref, ip, bytes) != 0)) {
                    errors++;
                }
                if (memcmp(raw_ref + base, sent, 4u) != 0 || memcmp(raw_ref + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_got + base, sent, 4u) != 0 || memcmp(raw_got + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_ip + base, sent, 4u) != 0  || memcmp(raw_ip + base + 4u + bytes, sent, 4u) != 0) {
                    errors++;
                }
            }
            free(raw_in); free(raw_ref); free(raw_got); free(raw_ip);
        }
    }
    return errors;
}

static int test_w61_vec4_lerp(void) {
    static const uint8_t sent[4] = {0xa5u, 0x5au, 0x3cu, 0xc3u};
    static const size_t sizes[] = {0u, 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 15u, 16u, 17u, 63u, 64u, 65u};
    static const float ts[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    int errors = 0;
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        const size_t n = sizes[si];
        const size_t bytes = n * 4u * sizeof(float);
        for (size_t off = 0; off < 16u; off += 4u) {
            uint8_t *raw_a = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_b = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_ref = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_got = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_aa = (uint8_t *)malloc(bytes + 64u);
            uint8_t *raw_ab = (uint8_t *)malloc(bytes + 64u);
            if (!raw_a || !raw_b || !raw_ref || !raw_got || !raw_aa || !raw_ab) {
                free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_aa); free(raw_ab);
                return 1;
            }
            const size_t base = off;
            memcpy(raw_ref + base, sent, 4u); memcpy(raw_ref + base + 4u + bytes, sent, 4u);
            memcpy(raw_got + base, sent, 4u); memcpy(raw_got + base + 4u + bytes, sent, 4u);
            memcpy(raw_aa + base, sent, 4u);  memcpy(raw_aa + base + 4u + bytes, sent, 4u);
            memcpy(raw_ab + base, sent, 4u);  memcpy(raw_ab + base + 4u + bytes, sent, 4u);
            float *a = (float *)(raw_a + base + 4u);
            float *b = (float *)(raw_b + base + 4u);
            float *ref = (float *)(raw_ref + base + 4u);
            float *got = (float *)(raw_got + base + 4u);
            float *aa = (float *)(raw_aa + base + 4u);
            float *ab = (float *)(raw_ab + base + 4u);
            for (size_t i = 0; i < n * 4u; i++) {
                a[i] = ((float)((int)(i * 29u % 200u) - 100)) * 0.125f;
                b[i] = ((float)((int)(i * 53u % 200u) - 100)) * 0.25f;
            }
            for (size_t ti = 0; ti < sizeof(ts) / sizeof(ts[0]); ti++) {
                const float t = ts[ti];
                if (bytes > 0) { memcpy(aa, a, bytes); memcpy(ab, b, bytes); }
                kn_vec4_lerp_batch_scalar(ref, a, b, t, n);
                kn_vec4_lerp_batch(got, a, b, t, n);
                kn_vec4_lerp_batch(aa, aa, b, t, n);
                kn_vec4_lerp_batch(ab, a, ab, t, n);
                if (bytes > 0 && (memcmp(ref, got, bytes) != 0 || memcmp(ref, aa, bytes) != 0 || memcmp(ref, ab, bytes) != 0)) {
                    errors++;
                }
                if (memcmp(raw_ref + base, sent, 4u) != 0 || memcmp(raw_ref + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_got + base, sent, 4u) != 0 || memcmp(raw_got + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_aa + base, sent, 4u) != 0  || memcmp(raw_aa + base + 4u + bytes, sent, 4u) != 0 ||
                    memcmp(raw_ab + base, sent, 4u) != 0  || memcmp(raw_ab + base + 4u + bytes, sent, 4u) != 0) {
                    errors++;
                }
            }
            free(raw_a); free(raw_b); free(raw_ref); free(raw_got); free(raw_aa); free(raw_ab);
        }
    }
    return errors;
}

static void bench_w61(void) {
    static const size_t sizes[3] = {256u, 4096u, 16384u};
    float *a = (float *)malloc(16384u * 4u * sizeof(float));
    float *b = (float *)malloc(16384u * 4u * sizeof(float));
    float *out = (float *)malloc(16384u * 4u * sizeof(float));
    if (!a || !b || !out) { free(a); free(b); free(out); return; }
    for (size_t i = 0; i < 16384u * 4u; i++) { a[i] = (float)(i & 255u) * 0.25f; b[i] = (float)((i * 3u) & 255u) * 0.5f; }
    for (size_t si = 0; si < 3; si++) {
        const size_t n = sizes[si];
        const int iters = (n <= 256u) ? 100000 : (n <= 4096u) ? 10000 : 2000;
        double t0 = now_ns();
        for (int it = 0; it < iters; it++) kn_vec4_scale_batch_scalar(out, a, 1.25f, n);
        double ts = (now_ns() - t0) / ((double)iters * (double)n);
        float sink = out[0] + out[n * 2u] + out[n * 4u - 1u];
        t0 = now_ns();
        for (int it = 0; it < iters; it++) kn_vec4_scale_batch(out, a, 1.25f, n);
        double tv = (now_ns() - t0) / ((double)iters * (double)n);
        sink += out[0] + out[n * 2u] + out[n * 4u - 1u];
        printf("bench %-30s %5zu v4 (%3zu KiB): scalar=%.3f ns/v4 simd=%.3f ns/v4 speedup=%.2fx sink=%.1f\n",
               "vec4_scale_batch", n, (n * 16u) >> 10, ts, tv, ts / tv, sink);

        t0 = now_ns();
        for (int it = 0; it < iters; it++) kn_vec4_lerp_batch_scalar(out, a, b, 0.375f, n);
        ts = (now_ns() - t0) / ((double)iters * (double)n);
        sink += out[0] + out[n * 2u] + out[n * 4u - 1u];
        t0 = now_ns();
        for (int it = 0; it < iters; it++) kn_vec4_lerp_batch(out, a, b, 0.375f, n);
        tv = (now_ns() - t0) / ((double)iters * (double)n);
        sink += out[0] + out[n * 2u] + out[n * 4u - 1u];
        printf("bench %-30s %5zu v4 (%3zu KiB): scalar=%.3f ns/v4 simd=%.3f ns/v4 speedup=%.2fx sink=%.1f\n",
               "vec4_lerp_batch", n, (n * 16u) >> 10, ts, tv, ts / tv, sink);
    }
    free(a); free(b); free(out);
}

int main(void) {
    printf("kn_client_asm_test: backend=%s avx2_fma=%d\n",
           kn_client_asm_backend_name(), kn_client_asm_has_avx2_fma());

    int errors = 0;
    float max_err = 0.0f;
    float aabb_err = 0.0f;
    float slab_err = 0.0f;
    float tri4_err = 0.0f;
    float mat34_err = 0.0f;
    float skin_err = 0.0f;
    float vfx_err = 0.0f;
    float gltf_err = 0.0f;
    int pcm_err = 0;
    int rgba_tm_err = 0;
    int rgba_ds_err = 0;
    int img_pm_err = 0;
    float aabb_b_err = 0.0f;
    float vnorm_err = 0.0f;
    float mmul_err = 0.0f;
    float vcross_err = 0.0f;
    float trs_err = 0.0f;
    float vdot_rel = 0.0f;
    float vsa_rel = 0.0f;
    float sph4_rel = 0.0f;
    int over_lsb = 0;
    int swz_lsb = 0;
    int fill_lsb = 0;
    int unpm_lsb = 0;
    int bil_lsb = 0;
    int over_pm_lsb = 0;
    int blur3_lsb = 0;
    int luma_lsb = 0;
    int gamma_lsb = 0;
    int blurv3_lsb = 0;
    int addsat_lsb = 0;
    int lerpu8_lsb = 0;
    int mtint_lsb = 0;
    float v2dot_rel = 0.0f;
    int ascale_lsb = 0;
    float v2lsq_rel = 0.0f;
    int invrgb_lsb = 0;
    float v2norm_rel = 0.0f;
    int talpha_lsb = 0;
    float v2lerp_rel = 0.0f;
    int salpha_lsb = 0;
    float v3scale_rel = 0.0f;
    int bbias_lsb = 0;
    float v3add_rel = 0.0f;
    int cmrgb_lsb = 0;
    float v3sub_rel = 0.0f;
    int cminrgb_lsb = 0;
    int subsat_lsb = 0;
    int absdiff_lsb = 0;
    int avgu8_lsb = 0;
    int bmax_lsb = 0;
    int bmin_lsb = 0;
    int mul8_lsb = 0;
    int scr8_lsb = 0;
    int ovl8_lsb = 0;
    int hlt8_lsb = 0;
    int excl8_lsb = 0;
    int clmp8_lsb = 0;
    int poca_lsb = 0;
    int perm_lsb = 0;
    int crka_lsb = 0;
    int inva_lsb = 0;
    int cao_lsb = 0;
    int frka_lsb = 0;
    int smask_lsb = 0;
    int pacon_lsb = 0;
    int baa_lsb = 0;
    int lerpa_lsb = 0;
    int baca_lsb = 0;
    int lrka_lsb = 0;
    int bsa_lsb = 0;
    int bsca_lsb = 0;
    int bma_lsb = 0;
    int bsra_lsb = 0;
    int bda_lsb = 0;
    int bla_lsb = 0;
    int bdfa_lsb = 0;
    int bea_lsb = 0;
    int boa_lsb = 0;
    int bha_lsb = 0;
    int bava_lsb = 0;
    int bna_lsb = 0;
    test_frustum_cull(&errors);
    test_frustum_cull_sphere(&errors);
    test_xform_vec4(&errors, &max_err);
    test_aabb_transform(&errors, &aabb_err);
    test_bvh_ray_slab4(&errors, &slab_err);
    test_bvh_ray_tri4(&errors, &tri4_err);
    test_mat34_xform_pts4(&errors, &mat34_err);
    test_skin_mat4_blend4(&errors, &skin_err);
    test_vfx_step_batch(&errors, &vfx_err);
    test_gltf_skin_verts(&errors, &gltf_err);
    test_pcm_gain_pan_s16(&errors, &pcm_err);
    test_rgba_premul_tonemap(&errors, &rgba_tm_err);
    test_rgba_box_downsample2x(&errors, &rgba_ds_err);
    test_image_premul_exact_65536(&errors, &img_pm_err);
    test_rgba_flip_y(&errors);
    test_aabb_bounds_pts(&errors, &aabb_b_err);
    test_vec3_normalize_batch(&errors, &vnorm_err);
    test_mat4_mul_batch(&errors, &mmul_err);
    test_vec3_cross_batch(&errors, &vcross_err);
    test_mat4_transpose4(&errors);
    test_mat4_trs_batch(&errors, &trs_err);
    test_aabb_merge_batch(&errors);
    test_vec4_dot_batch(&errors, &vdot_rel);
    test_vec3_scale_add_batch(&errors, &vsa_rel);
    test_ray_sphere4(&errors, &sph4_rel);
    test_rgba_blend_over(&errors, &over_lsb);
    test_rgba_swizzle_bgra(&errors, &swz_lsb);
    test_rgba_fill_u32(&errors, &fill_lsb);
    test_rgba_unpremul(&errors, &unpm_lsb);
    test_rgba_bilinear_row(&errors, &bil_lsb);
    test_rgba_blend_over_premul(&errors, &over_pm_lsb);
    test_rgba_blur_h3(&errors, &blur3_lsb);
    test_rgba_gray_luma(&errors, &luma_lsb);
    test_rgba_gamma_lut(&errors, &gamma_lsb);
    test_rgba_blur_v3(&errors, &blurv3_lsb);
    test_rgba_add_sat(&errors, &addsat_lsb);
    test_rgba_lerp_u8(&errors, &lerpu8_lsb);
    test_rgba_mul_tint(&errors, &mtint_lsb);
    test_vec2_dot_batch(&errors, &v2dot_rel);
    test_rgba_alpha_scale(&errors, &ascale_lsb);
    test_vec2_len_sq_batch(&errors, &v2lsq_rel);
    test_rgba_invert_rgb(&errors, &invrgb_lsb);
    test_vec2_norm_batch(&errors, &v2norm_rel);
    test_rgba_threshold_alpha(&errors, &talpha_lsb);
    test_vec2_lerp_batch(&errors, &v2lerp_rel);
    test_rgba_set_alpha(&errors, &salpha_lsb);
    test_vec3_scale_batch(&errors, &v3scale_rel);
    test_rgba_brightness_bias(&errors, &bbias_lsb);
    test_vec3_add_batch(&errors, &v3add_rel);
    test_rgba_channel_max_rgb(&errors, &cmrgb_lsb);
    test_vec3_sub_batch(&errors, &v3sub_rel);
    test_rgba_channel_min_rgb(&errors, &cminrgb_lsb);
    test_rgba_sub_sat(&errors, &subsat_lsb);
    test_rgba_abs_diff(&errors, &absdiff_lsb);
    test_rgba_avg_u8(&errors, &avgu8_lsb);
    test_rgba_blend_max(&errors, &bmax_lsb);
    test_rgba_blend_min(&errors, &bmin_lsb);
    test_rgba_multiply_u8(&errors, &mul8_lsb);
    test_rgba_screen_u8(&errors, &scr8_lsb);
    test_rgba_overlay_u8(&errors, &ovl8_lsb);
    test_rgba_hard_light_u8(&errors, &hlt8_lsb);
    test_rgba_exclusion_u8(&errors, &excl8_lsb);
    test_rgba_clamp_u8(&errors, &clmp8_lsb);
    test_rgba_premul_over_const_alpha(&errors, &poca_lsb);
    test_rgba_permute(&errors, &perm_lsb);
    test_rgba_copy_rgb_keep_alpha(&errors, &crka_lsb);
    test_rgba_invert_alpha(&errors, &inva_lsb);
    test_rgba_copy_alpha_only(&errors, &cao_lsb);
    test_rgba_fill_rgb_keep_alpha(&errors, &frka_lsb);
    test_rgba_soft_mask_u8(&errors, &smask_lsb);
    test_rgba_premul_alpha_const(&errors, &pacon_lsb);
    test_rgba_blend_add_alpha(&errors, &baa_lsb);
    test_rgba_lerp_alpha(&errors, &lerpa_lsb);
    test_rgba_blend_add_const_alpha(&errors, &baca_lsb);
    test_rgba_lerp_rgb_keep_alpha(&errors, &lrka_lsb);
    test_rgba_blend_sub_alpha(&errors, &bsa_lsb);
    test_rgba_blend_sub_const_alpha(&errors, &bsca_lsb);
    test_rgba_blend_multiply_alpha(&errors, &bma_lsb);
    test_rgba_blend_screen_alpha(&errors, &bsra_lsb);
    test_rgba_blend_darken_alpha(&errors, &bda_lsb);
    test_rgba_blend_lighten_alpha(&errors, &bla_lsb);
    test_rgba_blend_difference_alpha(&errors, &bdfa_lsb);
    test_rgba_blend_exclusion_alpha(&errors, &bea_lsb);
    test_rgba_blend_overlay_alpha(&errors, &boa_lsb);
    test_rgba_blend_hard_light_alpha(&errors, &bha_lsb);
    test_rgba_blend_average_alpha(&errors, &bava_lsb);
    test_rgba_blend_negation_alpha(&errors, &bna_lsb);
    bench_kernels();
    bench_bvh_ray_slab4();
    bench_bvh_ray_tri4();
    bench_mat34_xform_pts4();
    bench_skin_mat4_blend4();
    bench_vfx_step_batch();
    bench_gltf_skin_verts();
    bench_pcm_gain_pan_s16();
    bench_rgba_premul_tonemap();
    bench_rgba_box_downsample2x();
    bench_rgba_flip_y();
    bench_w11_geom();
    bench_w12_geom();
    bench_w13_trs_aabb();
    bench_w14_rt2();
    bench_w15_sphere_over();
    bench_w16_swizzle_bgra();
    bench_w17_rgba_u8();
    bench_w18_over_premul();
    bench_w19_img();
    bench_w20_post();
    bench_w21_blend();
    bench_w22();
    bench_w23();
    bench_w24();
    bench_w25();
    bench_w26();
    bench_w27();
    bench_w28();
    bench_w29();
    bench_w30();
    bench_w31();
    bench_w32();
    bench_w33();
    bench_w34();
    bench_w35();
    bench_w36();
    bench_w37();
    bench_w38();
    bench_w39();
    bench_w40();
    bench_w41();
    bench_w42();
    bench_w43();
    bench_w44();
    bench_w45();
    bench_w46();
    int lba_lsb = 0, lda_lsb = 0, lla_lsb = 0, pla_lsb = 0, hma_lsb = 0, pha_lsb = 0, gea_lsb = 0, gma_lsb = 0;
    errors += test_w47_blend_pair("rgba_blend_linear_burn_alpha", kn_rgba_blend_linear_burn_alpha_scalar, kn_rgba_blend_linear_burn_alpha, &lba_lsb);
    errors += test_w47_blend_pair("rgba_blend_linear_dodge_alpha", kn_rgba_blend_linear_dodge_alpha_scalar, kn_rgba_blend_linear_dodge_alpha, &lda_lsb);
    errors += test_w47_blend_pair("rgba_blend_linear_light_alpha", kn_rgba_blend_linear_light_alpha_scalar, kn_rgba_blend_linear_light_alpha, &lla_lsb);
    errors += test_w47_blend_pair("rgba_blend_pin_light_alpha", kn_rgba_blend_pin_light_alpha_scalar, kn_rgba_blend_pin_light_alpha, &pla_lsb);
    errors += test_w47_blend_pair("rgba_blend_hard_mix_alpha", kn_rgba_blend_hard_mix_alpha_scalar, kn_rgba_blend_hard_mix_alpha, &hma_lsb);
    errors += test_w47_blend_pair("rgba_blend_phoenix_alpha", kn_rgba_blend_phoenix_alpha_scalar, kn_rgba_blend_phoenix_alpha, &pha_lsb);
    errors += test_w47_blend_pair("rgba_blend_grain_extract_alpha", kn_rgba_blend_grain_extract_alpha_scalar, kn_rgba_blend_grain_extract_alpha, &gea_lsb);
    errors += test_w47_blend_pair("rgba_blend_grain_merge_alpha", kn_rgba_blend_grain_merge_alpha_scalar, kn_rgba_blend_grain_merge_alpha, &gma_lsb);
    bench_w47_pair("rgba_blend_linear_burn_alpha", kn_rgba_blend_linear_burn_alpha_scalar, kn_rgba_blend_linear_burn_alpha);
    bench_w47_pair("rgba_blend_linear_dodge_alpha", kn_rgba_blend_linear_dodge_alpha_scalar, kn_rgba_blend_linear_dodge_alpha);
    bench_w47_pair("rgba_blend_linear_light_alpha", kn_rgba_blend_linear_light_alpha_scalar, kn_rgba_blend_linear_light_alpha);
    bench_w47_pair("rgba_blend_pin_light_alpha", kn_rgba_blend_pin_light_alpha_scalar, kn_rgba_blend_pin_light_alpha);
    bench_w47_pair("rgba_blend_hard_mix_alpha", kn_rgba_blend_hard_mix_alpha_scalar, kn_rgba_blend_hard_mix_alpha);
    bench_w47_pair("rgba_blend_phoenix_alpha", kn_rgba_blend_phoenix_alpha_scalar, kn_rgba_blend_phoenix_alpha);
    bench_w47_pair("rgba_blend_grain_extract_alpha", kn_rgba_blend_grain_extract_alpha_scalar, kn_rgba_blend_grain_extract_alpha);
    bench_w47_pair("rgba_blend_grain_merge_alpha", kn_rgba_blend_grain_merge_alpha_scalar, kn_rgba_blend_grain_merge_alpha);

    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W47_PASS (rgba_lba_lsb=%d rgba_lda_lsb=%d)\n", lba_lsb, lda_lsb);
    printf("kn_client_asm_test W48_PASS (rgba_lla_lsb=%d rgba_pla_lsb=%d)\n", lla_lsb, pla_lsb);
    printf("kn_client_asm_test W49_PASS (rgba_hma_lsb=%d rgba_pha_lsb=%d)\n", hma_lsb, pha_lsb);
    printf("kn_client_asm_test W50_PASS (rgba_gea_lsb=%d rgba_gma_lsb=%d)\n", gea_lsb, gma_lsb);
    int mca_lsb = 0, sca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_multiply_const_alpha", kn_rgba_blend_multiply_const_alpha_scalar, kn_rgba_blend_multiply_const_alpha, &mca_lsb);
    errors += test_w51_const_pair("rgba_blend_screen_const_alpha", kn_rgba_blend_screen_const_alpha_scalar, kn_rgba_blend_screen_const_alpha, &sca_lsb);
    bench_w51_pair("rgba_blend_multiply_const_alpha", kn_rgba_blend_multiply_const_alpha_scalar, kn_rgba_blend_multiply_const_alpha);
    bench_w51_pair("rgba_blend_screen_const_alpha", kn_rgba_blend_screen_const_alpha_scalar, kn_rgba_blend_screen_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W51 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W51_PASS (rgba_mca_lsb=%d rgba_sca_lsb=%d)\n", mca_lsb, sca_lsb);
    int dca_lsb = 0, eca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_difference_const_alpha", kn_rgba_blend_difference_const_alpha_scalar, kn_rgba_blend_difference_const_alpha, &dca_lsb);
    errors += test_w51_const_pair("rgba_blend_exclusion_const_alpha", kn_rgba_blend_exclusion_const_alpha_scalar, kn_rgba_blend_exclusion_const_alpha, &eca_lsb);
    bench_w51_pair("rgba_blend_difference_const_alpha", kn_rgba_blend_difference_const_alpha_scalar, kn_rgba_blend_difference_const_alpha);
    bench_w51_pair("rgba_blend_exclusion_const_alpha", kn_rgba_blend_exclusion_const_alpha_scalar, kn_rgba_blend_exclusion_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W52 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W52_PASS (rgba_dca_lsb=%d rgba_eca_lsb=%d)\n", dca_lsb, eca_lsb);
    int dkca_lsb = 0, ltca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_darken_const_alpha", kn_rgba_blend_darken_const_alpha_scalar, kn_rgba_blend_darken_const_alpha, &dkca_lsb);
    errors += test_w51_const_pair("rgba_blend_lighten_const_alpha", kn_rgba_blend_lighten_const_alpha_scalar, kn_rgba_blend_lighten_const_alpha, &ltca_lsb);
    bench_w51_pair("rgba_blend_darken_const_alpha", kn_rgba_blend_darken_const_alpha_scalar, kn_rgba_blend_darken_const_alpha);
    bench_w51_pair("rgba_blend_lighten_const_alpha", kn_rgba_blend_lighten_const_alpha_scalar, kn_rgba_blend_lighten_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W53 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W53_PASS (rgba_dkca_lsb=%d rgba_ltca_lsb=%d)\n", dkca_lsb, ltca_lsb);
    int ovca_lsb = 0, hlca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_overlay_const_alpha", kn_rgba_blend_overlay_const_alpha_scalar, kn_rgba_blend_overlay_const_alpha, &ovca_lsb);
    errors += test_w51_const_pair("rgba_blend_hard_light_const_alpha", kn_rgba_blend_hard_light_const_alpha_scalar, kn_rgba_blend_hard_light_const_alpha, &hlca_lsb);
    bench_w51_pair("rgba_blend_overlay_const_alpha", kn_rgba_blend_overlay_const_alpha_scalar, kn_rgba_blend_overlay_const_alpha);
    bench_w51_pair("rgba_blend_hard_light_const_alpha", kn_rgba_blend_hard_light_const_alpha_scalar, kn_rgba_blend_hard_light_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W54 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W54_PASS (rgba_ovca_lsb=%d rgba_hlca_lsb=%d)\n", ovca_lsb, hlca_lsb);
    int avca_lsb = 0, ngca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_average_const_alpha", kn_rgba_blend_average_const_alpha_scalar, kn_rgba_blend_average_const_alpha, &avca_lsb);
    errors += test_w51_const_pair("rgba_blend_negation_const_alpha", kn_rgba_blend_negation_const_alpha_scalar, kn_rgba_blend_negation_const_alpha, &ngca_lsb);
    bench_w51_pair("rgba_blend_average_const_alpha", kn_rgba_blend_average_const_alpha_scalar, kn_rgba_blend_average_const_alpha);
    bench_w51_pair("rgba_blend_negation_const_alpha", kn_rgba_blend_negation_const_alpha_scalar, kn_rgba_blend_negation_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W55 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W55_PASS (rgba_avca_lsb=%d rgba_ngca_lsb=%d)\n", avca_lsb, ngca_lsb);
    int lbca_lsb = 0, ldca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_linear_burn_const_alpha", kn_rgba_blend_linear_burn_const_alpha_scalar, kn_rgba_blend_linear_burn_const_alpha, &lbca_lsb);
    errors += test_w51_const_pair("rgba_blend_linear_dodge_const_alpha", kn_rgba_blend_linear_dodge_const_alpha_scalar, kn_rgba_blend_linear_dodge_const_alpha, &ldca_lsb);
    bench_w51_pair("rgba_blend_linear_burn_const_alpha", kn_rgba_blend_linear_burn_const_alpha_scalar, kn_rgba_blend_linear_burn_const_alpha);
    bench_w51_pair("rgba_blend_linear_dodge_const_alpha", kn_rgba_blend_linear_dodge_const_alpha_scalar, kn_rgba_blend_linear_dodge_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W56 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W56_PASS (rgba_lbca_lsb=%d rgba_ldca_lsb=%d)\n", lbca_lsb, ldca_lsb);
    int geca_lsb = 0, gmca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_grain_extract_const_alpha", kn_rgba_blend_grain_extract_const_alpha_scalar, kn_rgba_blend_grain_extract_const_alpha, &geca_lsb);
    errors += test_w51_const_pair("rgba_blend_grain_merge_const_alpha", kn_rgba_blend_grain_merge_const_alpha_scalar, kn_rgba_blend_grain_merge_const_alpha, &gmca_lsb);
    bench_w51_pair("rgba_blend_grain_extract_const_alpha", kn_rgba_blend_grain_extract_const_alpha_scalar, kn_rgba_blend_grain_extract_const_alpha);
    bench_w51_pair("rgba_blend_grain_merge_const_alpha", kn_rgba_blend_grain_merge_const_alpha_scalar, kn_rgba_blend_grain_merge_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W57 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W57_PASS (rgba_geca_lsb=%d rgba_gmca_lsb=%d)\n", geca_lsb, gmca_lsb);
    int hmca_lsb = 0, phca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_hard_mix_const_alpha", kn_rgba_blend_hard_mix_const_alpha_scalar, kn_rgba_blend_hard_mix_const_alpha, &hmca_lsb);
    errors += test_w51_const_pair("rgba_blend_phoenix_const_alpha", kn_rgba_blend_phoenix_const_alpha_scalar, kn_rgba_blend_phoenix_const_alpha, &phca_lsb);
    bench_w51_pair("rgba_blend_hard_mix_const_alpha", kn_rgba_blend_hard_mix_const_alpha_scalar, kn_rgba_blend_hard_mix_const_alpha);
    bench_w51_pair("rgba_blend_phoenix_const_alpha", kn_rgba_blend_phoenix_const_alpha_scalar, kn_rgba_blend_phoenix_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W58 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W58_PASS (rgba_hmca_lsb=%d rgba_phca_lsb=%d)\n", hmca_lsb, phca_lsb);
    int llca_lsb = 0, plca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_linear_light_const_alpha", kn_rgba_blend_linear_light_const_alpha_scalar, kn_rgba_blend_linear_light_const_alpha, &llca_lsb);
    errors += test_w51_const_pair("rgba_blend_pin_light_const_alpha", kn_rgba_blend_pin_light_const_alpha_scalar, kn_rgba_blend_pin_light_const_alpha, &plca_lsb);
    bench_w51_pair("rgba_blend_linear_light_const_alpha", kn_rgba_blend_linear_light_const_alpha_scalar, kn_rgba_blend_linear_light_const_alpha);
    bench_w51_pair("rgba_blend_pin_light_const_alpha", kn_rgba_blend_pin_light_const_alpha_scalar, kn_rgba_blend_pin_light_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W59 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W59_PASS (rgba_llca_lsb=%d rgba_plca_lsb=%d)\n", llca_lsb, plca_lsb);
    int mxca_lsb = 0, mnca_lsb = 0;
    errors += test_w51_const_pair("rgba_blend_max_const_alpha", kn_rgba_blend_max_const_alpha_scalar, kn_rgba_blend_max_const_alpha, &mxca_lsb);
    errors += test_w51_const_pair("rgba_blend_min_const_alpha", kn_rgba_blend_min_const_alpha_scalar, kn_rgba_blend_min_const_alpha, &mnca_lsb);
    bench_w51_pair("rgba_blend_max_const_alpha", kn_rgba_blend_max_const_alpha_scalar, kn_rgba_blend_max_const_alpha);
    bench_w51_pair("rgba_blend_min_const_alpha", kn_rgba_blend_min_const_alpha_scalar, kn_rgba_blend_min_const_alpha);
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W60 with %d errors\n", errors);
        return 1;
    }
    printf("kn_client_asm_test W60_PASS (rgba_mxca_lsb=%d rgba_mnca_lsb=%d)\n", mxca_lsb, mnca_lsb);
    int v4s_err = test_w61_vec4_scale();
    int v4l_err = test_w61_vec4_lerp();
    errors += v4s_err + v4l_err;
    bench_w61();
    if (errors != 0) {
        fprintf(stderr, "kn_client_asm_test FAILED W61 with %d errors (v4s=%d v4l=%d)\n", errors, v4s_err, v4l_err);
        return 1;
    }
    printf("kn_client_asm_test W61_PASS (vec4_scale_lsb=0 vec4_lerp_lsb=0)\n");
    printf("kn_client_asm_test PASSED (parity_errors=0 xform_max_abs_err=%g aabb_max_abs_err=%g slab_max_abs_err=%g tri4_max_abs_err=%g mat34_max_abs_err=%g skin_max_abs_err=%g vfx_max_abs_err=%g gltf_skin_max_err=%g pcm_lsb_err=%d rgba_tm_lsb_err=%d rgba_ds_lsb_err=%d img_pm_lsb_err=%d aabb_bounds_err=%g vec3_norm_err=%g mat4_mul_err=%g vec3_cross_err=%g mat4_t4_err=0 mat4_trs_err=%g aabb_merge_err=0 vec4_dot_rel=%g vec3_sa_rel=%g ray_sph4_rel=%g rgba_over_lsb=%d rgba_swz_lsb=%d rgba_fill_lsb=%d rgba_unpm_lsb=%d rgba_bil_lsb=%d rgba_over_pm_lsb=%d rgba_blur3_lsb=%d rgba_luma_lsb=%d rgba_gamma_lsb=%d rgba_blurv3_lsb=%d rgba_addsat_lsb=%d rgba_lerpu8_lsb=%d rgba_mtint_lsb=%d vec2_dot_rel=%g rgba_ascale_lsb=%d vec2_lsq_rel=%g rgba_invrgb_lsb=%d vec2_norm_rel=%g rgba_talpha_lsb=%d vec2_lerp_rel=%g rgba_salpha_lsb=%d vec3_scale_rel=%g rgba_bbias_lsb=%d vec3_add_rel=%g rgba_cmrgb_lsb=%d vec3_sub_rel=%g rgba_cminrgb_lsb=%d rgba_subsat_lsb=%d rgba_absdiff_lsb=%d rgba_avgu8_lsb=%d rgba_bmax_lsb=%d rgba_bmin_lsb=%d rgba_mul8_lsb=%d rgba_scr8_lsb=%d rgba_ovl8_lsb=%d rgba_hlt8_lsb=%d rgba_excl8_lsb=%d rgba_clmp8_lsb=%d rgba_poca_lsb=%d rgba_perm_lsb=%d rgba_crka_lsb=%d rgba_inva_lsb=%d rgba_cao_lsb=%d rgba_frka_lsb=%d rgba_smask_lsb=%d rgba_pacon_lsb=%d rgba_baa_lsb=%d rgba_lerpa_lsb=%d rgba_baca_lsb=%d rgba_lrka_lsb=%d rgba_bsa_lsb=%d rgba_bsca_lsb=%d rgba_bma_lsb=%d rgba_bsra_lsb=%d rgba_bda_lsb=%d rgba_bla_lsb=%d rgba_bdfa_lsb=%d rgba_bea_lsb=%d rgba_boa_lsb=%d rgba_bha_lsb=%d rgba_bava_lsb=%d rgba_bna_lsb=%d)\n",
           max_err, aabb_err, slab_err, tri4_err, mat34_err, skin_err, vfx_err, gltf_err,
           pcm_err, rgba_tm_err, rgba_ds_err, img_pm_err, aabb_b_err, vnorm_err, mmul_err, vcross_err, trs_err, vdot_rel, vsa_rel, sph4_rel, over_lsb, swz_lsb, fill_lsb, unpm_lsb, bil_lsb, over_pm_lsb, blur3_lsb, luma_lsb, gamma_lsb, blurv3_lsb, addsat_lsb, lerpu8_lsb, mtint_lsb, v2dot_rel, ascale_lsb, v2lsq_rel, invrgb_lsb, v2norm_rel, talpha_lsb, v2lerp_rel, salpha_lsb, v3scale_rel, bbias_lsb, v3add_rel, cmrgb_lsb, v3sub_rel, cminrgb_lsb, subsat_lsb, absdiff_lsb, avgu8_lsb, bmax_lsb, bmin_lsb, mul8_lsb, scr8_lsb, ovl8_lsb, hlt8_lsb, excl8_lsb, clmp8_lsb, poca_lsb, perm_lsb, crka_lsb, inva_lsb, cao_lsb, frka_lsb, smask_lsb, pacon_lsb, baa_lsb, lerpa_lsb, baca_lsb, lrka_lsb, bsa_lsb, bsca_lsb, bma_lsb, bsra_lsb, bda_lsb, bla_lsb, bdfa_lsb, bea_lsb, boa_lsb, bha_lsb, bava_lsb, bna_lsb);
    return 0;
}

#else
typedef int kn_client_asm_test_unused_tu_t;
#endif
