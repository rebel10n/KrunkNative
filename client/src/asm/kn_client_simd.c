#include "kn_client_asm.h"
#include <float.h>
#include <math.h>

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

uint32_t kn_frustum_cull_sphere4_scalar(const float planes[24],
                                        const float cx[4],
                                        const float cy[4],
                                        const float cz[4],
                                        const float r[4]) {
    uint32_t visible = 0x0fu;
    for (int i = 0; i < 6; i++) {
        const float a = planes[i * 4 + 0];
        const float b = planes[i * 4 + 1];
        const float c = planes[i * 4 + 2];
        const float d = planes[i * 4 + 3];
        for (int k = 0; k < 4; k++) {
            const float dist = a * cx[k] + b * cy[k] + c * cz[k] + d;
            if (dist < -r[k]) {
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

void kn_aabb_transform_batch_scalar(float *out_wmin,
                                    float *out_wmax,
                                    const float *mats,
                                    const float *in_lmin,
                                    const float *in_lmax,
                                    size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float *m = mats + i * 16;
        const float *lmin = in_lmin + i * 3;
        const float *lmax = in_lmax + i * 3;
        const float cx = 0.5f * (lmin[0] + lmax[0]);
        const float cy = 0.5f * (lmin[1] + lmax[1]);
        const float cz = 0.5f * (lmin[2] + lmax[2]);
        const float ex = 0.5f * (lmax[0] - lmin[0]);
        const float ey = 0.5f * (lmax[1] - lmin[1]);
        const float ez = 0.5f * (lmax[2] - lmin[2]);
        float *wmin = out_wmin + i * 3;
        float *wmax = out_wmax + i * 3;
        for (int row = 0; row < 3; row++) {
            const float m0 = m[row * 4 + 0];
            const float m1 = m[row * 4 + 1];
            const float m2 = m[row * 4 + 2];
            const float mt = m[row * 4 + 3];
            const float wc = m0 * cx + m1 * cy + m2 * cz + mt;
            const float we = fabsf(m0) * ex + fabsf(m1) * ey + fabsf(m2) * ez;
            wmin[row] = wc - we;
            wmax[row] = wc + we;
        }
    }
}

uint32_t kn_bvh_ray_slab4_scalar(const float orig[3],
                                 const float inv_dir[3],
                                 float t_max,
                                 const float minx[4],
                                 const float miny[4],
                                 const float minz[4],
                                 const float maxx[4],
                                 const float maxy[4],
                                 const float maxz[4],
                                 float out_tmin[4]) {
    const float ox = orig[0], oy = orig[1], oz = orig[2];
    const float ix = inv_dir[0], iy = inv_dir[1], iz = inv_dir[2];
    uint32_t mask = 0u;
    for (int k = 0; k < 4; k++) {
        float tmin = -FLT_MAX;
        float tmax = t_max;

        float t1 = (minx[k] - ox) * ix;
        float t2 = (maxx[k] - ox) * ix;
        float lo = t1 < t2 ? t1 : t2;
        float hi = t1 > t2 ? t1 : t2;
        tmin = tmin > lo ? tmin : lo;
        tmax = tmax < hi ? tmax : hi;

        t1 = (miny[k] - oy) * iy;
        t2 = (maxy[k] - oy) * iy;
        lo = t1 < t2 ? t1 : t2;
        hi = t1 > t2 ? t1 : t2;
        tmin = tmin > lo ? tmin : lo;
        tmax = tmax < hi ? tmax : hi;

        t1 = (minz[k] - oz) * iz;
        t2 = (maxz[k] - oz) * iz;
        lo = t1 < t2 ? t1 : t2;
        hi = t1 > t2 ? t1 : t2;
        tmin = tmin > lo ? tmin : lo;
        tmax = tmax < hi ? tmax : hi;

        if (out_tmin) out_tmin[k] = tmin;
        const float entry = tmin > 0.0f ? tmin : 0.0f;
        if (entry <= tmax) mask |= (1u << (unsigned)k);
    }
    return mask;
}

void kn_skin_mat4_blend4_scalar(float out[16],
                                const float m0[16],
                                const float m1[16],
                                const float m2[16],
                                const float m3[16],
                                const float weights[4]) {
    const float w0 = weights[0];
    const float w1 = weights[1];
    const float w2 = weights[2];
    const float w3 = weights[3];
    for (int i = 0; i < 16; i++) {
        out[i] = w0 * m0[i] + w1 * m1[i] + w2 * m2[i] + w3 * m3[i];
    }
}

void kn_vfx_step_batch_scalar(float *px,
                              float *py,
                              float *pz,
                              const float *vx,
                              float *vy,
                              const float *vz,
                              const float *grav,
                              float *life,
                              float dt,
                              size_t count) {
    for (size_t i = 0; i < count; i++) {
        px[i] += vx[i] * dt;
        py[i] += vy[i] * dt;
        pz[i] += vz[i] * dt;
        vy[i] -= grav[i] * dt;
        life[i] -= dt;
    }
}

void kn_gltf_skin_verts_scalar(float *out_pos,
                               size_t out_pos_stride_bytes,
                               float *out_normals,
                               const float *in_pos,
                               size_t in_pos_stride_bytes,
                               const float *in_normals,
                               const uint16_t *joints,
                               const float *weights,
                               const float *joint_mats,
                               size_t joint_count,
                               size_t vertex_count) {
    const int has_normals = (out_normals != NULL && in_normals != NULL);
    const unsigned char *in_p = (const unsigned char *)in_pos;
    unsigned char *out_p = (unsigned char *)out_pos;

    for (size_t i = 0; i < vertex_count; i++) {
        const float *ip = (const float *)(in_p + i * in_pos_stride_bytes);
        float *op = (float *)(out_p + i * out_pos_stride_bytes);
        const float ipx = ip[0], ipy = ip[1], ipz = ip[2];
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        float nx = 0.0f, ny = 0.0f, nz = 0.0f;
        float total = 0.0f;
        const float *in_n = has_normals ? (in_normals + i * 3) : NULL;

        for (int k = 0; k < 4; k++) {
            const float w = weights[i * 4 + (size_t)k];
            const uint16_t j = joints[i * 4 + (size_t)k];
            if (w == 0.0f || (size_t)j >= joint_count) continue;
            const float *m = joint_mats + (size_t)j * 16;
            px += w * (m[0] * ipx + m[1] * ipy + m[2] * ipz + m[3]);
            py += w * (m[4] * ipx + m[5] * ipy + m[6] * ipz + m[7]);
            pz += w * (m[8] * ipx + m[9] * ipy + m[10] * ipz + m[11]);
            if (has_normals) {
                nx += w * (m[0] * in_n[0] + m[1] * in_n[1] + m[2] * in_n[2]);
                ny += w * (m[4] * in_n[0] + m[5] * in_n[1] + m[6] * in_n[2]);
                nz += w * (m[8] * in_n[0] + m[9] * in_n[1] + m[10] * in_n[2]);
            }
            total += w;
        }

        if (total > 0.0f) {
            const float inv_total = 1.0f / total;
            op[0] = px * inv_total;
            op[1] = py * inv_total;
            op[2] = pz * inv_total;
            if (has_normals) {
                float *on = out_normals + i * 3;
                const float len = sqrtf(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    const float inv_len = 1.0f / len;
                    on[0] = nx * inv_len;
                    on[1] = ny * inv_len;
                    on[2] = nz * inv_len;
                } else {
                    on[0] = 0.0f;
                    on[1] = 1.0f;
                    on[2] = 0.0f;
                }
            }
        } else {
            if (op != ip) {
                op[0] = ipx;
                op[1] = ipy;
                op[2] = ipz;
            }
            if (has_normals) {
                float *on = out_normals + i * 3;
                if (on != in_n) {
                    on[0] = in_n[0];
                    on[1] = in_n[1];
                    on[2] = in_n[2];
                }
            }
        }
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

uint32_t kn_frustum_cull_sphere4_wasm_simd(const float planes[24],
                                           const float cx[4],
                                           const float cy[4],
                                           const float cz[4],
                                           const float r[4]) {
    const v128_t vcx = wasm_v128_load(cx);
    const v128_t vcy = wasm_v128_load(cy);
    const v128_t vcz = wasm_v128_load(cz);
    const v128_t vnegr = wasm_f32x4_neg(wasm_v128_load(r));
    v128_t vculled = wasm_i32x4_splat(0);

    for (int i = 0; i < 6; i++) {
        const v128_t va = wasm_v128_load32_splat(&planes[i * 4 + 0]);
        const v128_t vb = wasm_v128_load32_splat(&planes[i * 4 + 1]);
        const v128_t vc = wasm_v128_load32_splat(&planes[i * 4 + 2]);
        const v128_t vd = wasm_v128_load32_splat(&planes[i * 4 + 3]);

        v128_t dist = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(va, vcx), wasm_f32x4_mul(vb, vcy)),
            wasm_f32x4_add(wasm_f32x4_mul(vc, vcz), vd));
        vculled = wasm_v128_or(vculled, wasm_f32x4_lt(dist, vnegr));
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

void kn_aabb_transform_batch_wasm_simd(float *out_wmin,
                                       float *out_wmax,
                                       const float *mats,
                                       const float *in_lmin,
                                       const float *in_lmax,
                                       size_t count) {
    const v128_t half = wasm_f32x4_splat(0.5f);
    const v128_t zero = wasm_f32x4_splat(0.0f);

    for (size_t i = 0; i < count; i++) {
        const float *m = mats + i * 16;
        const float *lmin_p = in_lmin + i * 3;
        const float *lmax_p = in_lmax + i * 3;
        const v128_t lmin = wasm_f32x4_make(lmin_p[0], lmin_p[1], lmin_p[2], 0.0f);
        const v128_t lmax = wasm_f32x4_make(lmax_p[0], lmax_p[1], lmax_p[2], 0.0f);
        const v128_t c = wasm_f32x4_mul(half, wasm_f32x4_add(lmin, lmax));
        const v128_t e = wasm_f32x4_mul(half, wasm_f32x4_sub(lmax, lmin));

        const v128_t r0 = wasm_v128_load(m + 0);
        const v128_t r1 = wasm_v128_load(m + 4);
        const v128_t r2 = wasm_v128_load(m + 8);
        const v128_t t0 = wasm_i32x4_shuffle(r0, r1, 0, 4, 1, 5);
        const v128_t t1 = wasm_i32x4_shuffle(r0, r1, 2, 6, 3, 7);
        const v128_t t2 = wasm_i32x4_shuffle(r2, zero, 0, 4, 1, 5);
        const v128_t t3 = wasm_i32x4_shuffle(r2, zero, 2, 6, 3, 7);
        const v128_t col0 = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
        const v128_t col1 = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
        const v128_t col2 = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
        const v128_t col3 = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);

        const v128_t cx = wasm_i32x4_shuffle(c, c, 0, 0, 0, 0);
        const v128_t cy = wasm_i32x4_shuffle(c, c, 1, 1, 1, 1);
        const v128_t cz = wasm_i32x4_shuffle(c, c, 2, 2, 2, 2);
        const v128_t ex = wasm_i32x4_shuffle(e, e, 0, 0, 0, 0);
        const v128_t ey = wasm_i32x4_shuffle(e, e, 1, 1, 1, 1);
        const v128_t ez = wasm_i32x4_shuffle(e, e, 2, 2, 2, 2);

        const v128_t wc = wasm_f32x4_add(
            wasm_f32x4_add(col3, wasm_f32x4_mul(col0, cx)),
            wasm_f32x4_add(wasm_f32x4_mul(col1, cy), wasm_f32x4_mul(col2, cz)));
        const v128_t we = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(wasm_f32x4_abs(col0), ex),
                           wasm_f32x4_mul(wasm_f32x4_abs(col1), ey)),
            wasm_f32x4_mul(wasm_f32x4_abs(col2), ez));
        const v128_t wmin = wasm_f32x4_sub(wc, we);
        const v128_t wmax = wasm_f32x4_add(wc, we);

        float *wmin_p = out_wmin + i * 3;
        float *wmax_p = out_wmax + i * 3;
        wmin_p[0] = wasm_f32x4_extract_lane(wmin, 0);
        wmin_p[1] = wasm_f32x4_extract_lane(wmin, 1);
        wmin_p[2] = wasm_f32x4_extract_lane(wmin, 2);
        wmax_p[0] = wasm_f32x4_extract_lane(wmax, 0);
        wmax_p[1] = wasm_f32x4_extract_lane(wmax, 1);
        wmax_p[2] = wasm_f32x4_extract_lane(wmax, 2);
    }
}

uint32_t kn_bvh_ray_slab4_wasm_simd(const float orig[3],
                                    const float inv_dir[3],
                                    float t_max,
                                    const float minx[4],
                                    const float miny[4],
                                    const float minz[4],
                                    const float maxx[4],
                                    const float maxy[4],
                                    const float maxz[4],
                                    float out_tmin[4]) {
    v128_t tmin = wasm_f32x4_splat(-FLT_MAX);
    v128_t tmax = wasm_f32x4_splat(t_max);

    const v128_t ox = wasm_v128_load32_splat(&orig[0]);
    const v128_t ix = wasm_v128_load32_splat(&inv_dir[0]);
    const v128_t t1x = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(minx), ox), ix);
    const v128_t t2x = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxx), ox), ix);
    tmin = wasm_f32x4_max(tmin, wasm_f32x4_min(t1x, t2x));
    tmax = wasm_f32x4_min(tmax, wasm_f32x4_max(t1x, t2x));

    const v128_t oy = wasm_v128_load32_splat(&orig[1]);
    const v128_t iy = wasm_v128_load32_splat(&inv_dir[1]);
    const v128_t t1y = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(miny), oy), iy);
    const v128_t t2y = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxy), oy), iy);
    tmin = wasm_f32x4_max(tmin, wasm_f32x4_min(t1y, t2y));
    tmax = wasm_f32x4_min(tmax, wasm_f32x4_max(t1y, t2y));

    const v128_t oz = wasm_v128_load32_splat(&orig[2]);
    const v128_t iz = wasm_v128_load32_splat(&inv_dir[2]);
    const v128_t t1z = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(minz), oz), iz);
    const v128_t t2z = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxz), oz), iz);
    tmin = wasm_f32x4_max(tmin, wasm_f32x4_min(t1z, t2z));
    tmax = wasm_f32x4_min(tmax, wasm_f32x4_max(t1z, t2z));

    if (out_tmin) wasm_v128_store(out_tmin, tmin);
    const v128_t entry = wasm_f32x4_max(tmin, wasm_f32x4_splat(0.0f));
    return (uint32_t)wasm_i32x4_bitmask(wasm_f32x4_le(entry, tmax));
}

void kn_skin_mat4_blend4_wasm_simd(float out[16],
                                   const float m0[16],
                                   const float m1[16],
                                   const float m2[16],
                                   const float m3[16],
                                   const float weights[4]) {
    const v128_t w0 = wasm_v128_load32_splat(&weights[0]);
    const v128_t w1 = wasm_v128_load32_splat(&weights[1]);
    const v128_t w2 = wasm_v128_load32_splat(&weights[2]);
    const v128_t w3 = wasm_v128_load32_splat(&weights[3]);

    /* Compute all 4 rows before storing so out may alias any input. */
    v128_t r0 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(w0, wasm_v128_load(m0 + 0)),
                       wasm_f32x4_mul(w1, wasm_v128_load(m1 + 0))),
        wasm_f32x4_add(wasm_f32x4_mul(w2, wasm_v128_load(m2 + 0)),
                       wasm_f32x4_mul(w3, wasm_v128_load(m3 + 0))));
    v128_t r1 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(w0, wasm_v128_load(m0 + 4)),
                       wasm_f32x4_mul(w1, wasm_v128_load(m1 + 4))),
        wasm_f32x4_add(wasm_f32x4_mul(w2, wasm_v128_load(m2 + 4)),
                       wasm_f32x4_mul(w3, wasm_v128_load(m3 + 4))));
    v128_t r2 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(w0, wasm_v128_load(m0 + 8)),
                       wasm_f32x4_mul(w1, wasm_v128_load(m1 + 8))),
        wasm_f32x4_add(wasm_f32x4_mul(w2, wasm_v128_load(m2 + 8)),
                       wasm_f32x4_mul(w3, wasm_v128_load(m3 + 8))));
    v128_t r3 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(w0, wasm_v128_load(m0 + 12)),
                       wasm_f32x4_mul(w1, wasm_v128_load(m1 + 12))),
        wasm_f32x4_add(wasm_f32x4_mul(w2, wasm_v128_load(m2 + 12)),
                       wasm_f32x4_mul(w3, wasm_v128_load(m3 + 12))));

    wasm_v128_store(out + 0, r0);
    wasm_v128_store(out + 4, r1);
    wasm_v128_store(out + 8, r2);
    wasm_v128_store(out + 12, r3);
}

void kn_vfx_step_batch_wasm_simd(float *px,
                                 float *py,
                                 float *pz,
                                 const float *vx,
                                 float *vy,
                                 const float *vz,
                                 const float *grav,
                                 float *life,
                                 float dt,
                                 size_t count) {
    const v128_t vdt = wasm_f32x4_splat(dt);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        const v128_t vvx = wasm_v128_load(vx + i);
        const v128_t vvy = wasm_v128_load(vy + i);
        const v128_t vvz = wasm_v128_load(vz + i);
        const v128_t vg  = wasm_v128_load(grav + i);

        wasm_v128_store(px + i, wasm_f32x4_add(wasm_v128_load(px + i), wasm_f32x4_mul(vvx, vdt)));
        wasm_v128_store(py + i, wasm_f32x4_add(wasm_v128_load(py + i), wasm_f32x4_mul(vvy, vdt)));
        wasm_v128_store(pz + i, wasm_f32x4_add(wasm_v128_load(pz + i), wasm_f32x4_mul(vvz, vdt)));
        wasm_v128_store(vy + i, wasm_f32x4_sub(vvy, wasm_f32x4_mul(vg, vdt)));
        wasm_v128_store(life + i, wasm_f32x4_sub(wasm_v128_load(life + i), vdt));
    }
    for (; i < count; i++) {
        px[i] += vx[i] * dt;
        py[i] += vy[i] * dt;
        pz[i] += vz[i] * dt;
        vy[i] -= grav[i] * dt;
        life[i] -= dt;
    }
}

void kn_gltf_skin_verts_wasm_simd(float *out_pos,
                                  size_t out_pos_stride_bytes,
                                  float *out_normals,
                                  const float *in_pos,
                                  size_t in_pos_stride_bytes,
                                  const float *in_normals,
                                  const uint16_t *joints,
                                  const float *weights,
                                  const float *joint_mats,
                                  size_t joint_count,
                                  size_t vertex_count) {
    const int has_normals = (out_normals != NULL && in_normals != NULL);
    const unsigned char *in_p = (const unsigned char *)in_pos;
    unsigned char *out_p = (unsigned char *)out_pos;
    const v128_t vzero = wasm_f32x4_splat(0.0f);

    for (size_t i = 0; i < vertex_count; i++) {
        v128_t r0 = vzero;
        v128_t r1 = vzero;
        v128_t r2 = vzero;
        float total = 0.0f;

        for (int k = 0; k < 4; k++) {
            const float w = weights[i * 4 + (size_t)k];
            const uint16_t j = joints[i * 4 + (size_t)k];
            if (w == 0.0f || (size_t)j >= joint_count) continue;
            const float *m = joint_mats + (size_t)j * 16;
            const v128_t vw = wasm_f32x4_splat(w);
            r0 = wasm_f32x4_add(r0, wasm_f32x4_mul(vw, wasm_v128_load(m + 0)));
            r1 = wasm_f32x4_add(r1, wasm_f32x4_mul(vw, wasm_v128_load(m + 4)));
            r2 = wasm_f32x4_add(r2, wasm_f32x4_mul(vw, wasm_v128_load(m + 8)));
            total += w;
        }

        const float *ip = (const float *)(in_p + i * in_pos_stride_bytes);
        float *op = (float *)(out_p + i * out_pos_stride_bytes);

        if (total > 0.0f) {
            const v128_t vp = wasm_f32x4_make(ip[0], ip[1], ip[2], 1.0f);
            const v128_t p0 = wasm_f32x4_mul(r0, vp);
            const v128_t p1 = wasm_f32x4_mul(r1, vp);
            const v128_t p2 = wasm_f32x4_mul(r2, vp);
            const float inv_total = 1.0f / total;
            const float px = (wasm_f32x4_extract_lane(p0, 0) + wasm_f32x4_extract_lane(p0, 1)) +
                             (wasm_f32x4_extract_lane(p0, 2) + wasm_f32x4_extract_lane(p0, 3));
            const float py = (wasm_f32x4_extract_lane(p1, 0) + wasm_f32x4_extract_lane(p1, 1)) +
                             (wasm_f32x4_extract_lane(p1, 2) + wasm_f32x4_extract_lane(p1, 3));
            const float pz = (wasm_f32x4_extract_lane(p2, 0) + wasm_f32x4_extract_lane(p2, 1)) +
                             (wasm_f32x4_extract_lane(p2, 2) + wasm_f32x4_extract_lane(p2, 3));
            op[0] = px * inv_total;
            op[1] = py * inv_total;
            op[2] = pz * inv_total;

            if (has_normals) {
                const float *in_n = in_normals + i * 3;
                float *on = out_normals + i * 3;
                const v128_t vn = wasm_f32x4_make(in_n[0], in_n[1], in_n[2], 0.0f);
                const v128_t n0 = wasm_f32x4_mul(r0, vn);
                const v128_t n1 = wasm_f32x4_mul(r1, vn);
                const v128_t n2 = wasm_f32x4_mul(r2, vn);
                const float nx = (wasm_f32x4_extract_lane(n0, 0) + wasm_f32x4_extract_lane(n0, 1)) +
                                 wasm_f32x4_extract_lane(n0, 2);
                const float ny = (wasm_f32x4_extract_lane(n1, 0) + wasm_f32x4_extract_lane(n1, 1)) +
                                 wasm_f32x4_extract_lane(n1, 2);
                const float nz = (wasm_f32x4_extract_lane(n2, 0) + wasm_f32x4_extract_lane(n2, 1)) +
                                 wasm_f32x4_extract_lane(n2, 2);
                const float len = sqrtf(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    const float inv_len = 1.0f / len;
                    on[0] = nx * inv_len;
                    on[1] = ny * inv_len;
                    on[2] = nz * inv_len;
                } else {
                    on[0] = 0.0f;
                    on[1] = 1.0f;
                    on[2] = 0.0f;
                }
            }
        } else {
            if (op != ip) {
                op[0] = ip[0];
                op[1] = ip[1];
                op[2] = ip[2];
            }
            if (has_normals) {
                const float *in_n = in_normals + i * 3;
                float *on = out_normals + i * 3;
                if (on != in_n) {
                    on[0] = in_n[0];
                    on[1] = in_n[1];
                    on[2] = in_n[2];
                }
            }
        }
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

extern uint32_t kn_frustum_cull_sphere4_avx2(const float planes[24],
                                             const float cx[4],
                                             const float cy[4],
                                             const float cz[4],
                                             const float r[4]) __attribute__((weak));

extern void kn_xform_vec4_batch_avx2(float *out_xyzw,
                                     const float mat[16],
                                     const float *in_xyzw,
                                     size_t count) __attribute__((weak));

extern void kn_aabb_transform_batch_avx2(float *out_wmin,
                                         float *out_wmax,
                                         const float *mats,
                                         const float *in_lmin,
                                         const float *in_lmax,
                                         size_t count) __attribute__((weak));

extern uint32_t kn_bvh_ray_slab4_avx2(const float orig[3],
                                      const float inv_dir[3],
                                      float t_max,
                                      const float minx[4],
                                      const float miny[4],
                                      const float minz[4],
                                      const float maxx[4],
                                      const float maxy[4],
                                      const float maxz[4],
                                      float out_tmin[4]) __attribute__((weak));

extern void kn_skin_mat4_blend4_avx2(float out[16],
                                     const float m0[16],
                                     const float m1[16],
                                     const float m2[16],
                                     const float m3[16],
                                     const float weights[4]) __attribute__((weak));

extern void kn_vfx_step_batch_avx2(float *px,
                                   float *py,
                                   float *pz,
                                   const float *vx,
                                   float *vy,
                                   const float *vz,
                                   const float *grav,
                                   float *life,
                                   float dt,
                                   size_t count) __attribute__((weak));

extern void kn_gltf_skin_verts_avx2(float *out_pos,
                                    size_t out_pos_stride_bytes,
                                    float *out_normals,
                                    const float *in_pos,
                                    size_t in_pos_stride_bytes,
                                    const float *in_normals,
                                    const uint16_t *joints,
                                    const float *weights,
                                    const float *joint_mats,
                                    size_t joint_count,
                                    size_t vertex_count) __attribute__((weak));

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

static int kn_client_asm_use_avx2_sphere(void) {
    return kn_frustum_cull_sphere4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_xform(void) {
    return kn_xform_vec4_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_aabb_xform(void) {
    return kn_aabb_transform_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_slab(void) {
    return kn_bvh_ray_slab4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_skin_blend(void) {
    return kn_skin_mat4_blend4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vfx_step(void) {
    return kn_vfx_step_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_gltf_skin(void) {
    return kn_gltf_skin_verts_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

#else

int kn_client_asm_has_avx2_fma(void) {
    return 0;
}

#endif

const char *kn_client_asm_backend_name(void) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_cull() && kn_client_asm_use_avx2_sphere() &&
        kn_client_asm_use_avx2_xform() && kn_client_asm_use_avx2_aabb_xform() &&
        kn_client_asm_use_avx2_slab() && kn_client_asm_use_avx2_skin_blend() &&
        kn_client_asm_use_avx2_vfx_step() && kn_client_asm_use_avx2_gltf_skin()) {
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

uint32_t kn_frustum_cull_sphere4(const float planes[24],
                                 const float cx[4],
                                 const float cy[4],
                                 const float cz[4],
                                 const float r[4]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_sphere()) {
        return kn_frustum_cull_sphere4_avx2(planes, cx, cy, cz, r);
    }
    return kn_frustum_cull_sphere4_scalar(planes, cx, cy, cz, r);
#elif defined(__wasm_simd128__)
    return kn_frustum_cull_sphere4_wasm_simd(planes, cx, cy, cz, r);
#else
    return kn_frustum_cull_sphere4_scalar(planes, cx, cy, cz, r);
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

void kn_aabb_transform_batch(float *out_wmin,
                             float *out_wmax,
                             const float *mats,
                             const float *in_lmin,
                             const float *in_lmax,
                             size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_aabb_xform()) {
        kn_aabb_transform_batch_avx2(out_wmin, out_wmax, mats, in_lmin, in_lmax, count);
        return;
    }
    kn_aabb_transform_batch_scalar(out_wmin, out_wmax, mats, in_lmin, in_lmax, count);
#elif defined(__wasm_simd128__)
    kn_aabb_transform_batch_wasm_simd(out_wmin, out_wmax, mats, in_lmin, in_lmax, count);
#else
    kn_aabb_transform_batch_scalar(out_wmin, out_wmax, mats, in_lmin, in_lmax, count);
#endif
}

uint32_t kn_bvh_ray_slab4(const float orig[3],
                          const float inv_dir[3],
                          float t_max,
                          const float minx[4],
                          const float miny[4],
                          const float minz[4],
                          const float maxx[4],
                          const float maxy[4],
                          const float maxz[4],
                          float out_tmin[4]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_slab()) {
        return kn_bvh_ray_slab4_avx2(orig, inv_dir, t_max, minx, miny, minz, maxx, maxy, maxz, out_tmin);
    }
    return kn_bvh_ray_slab4_scalar(orig, inv_dir, t_max, minx, miny, minz, maxx, maxy, maxz, out_tmin);
#elif defined(__wasm_simd128__)
    return kn_bvh_ray_slab4_wasm_simd(orig, inv_dir, t_max, minx, miny, minz, maxx, maxy, maxz, out_tmin);
#else
    return kn_bvh_ray_slab4_scalar(orig, inv_dir, t_max, minx, miny, minz, maxx, maxy, maxz, out_tmin);
#endif
}

void kn_skin_mat4_blend4(float out[16],
                         const float m0[16],
                         const float m1[16],
                         const float m2[16],
                         const float m3[16],
                         const float weights[4]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_skin_blend()) {
        kn_skin_mat4_blend4_avx2(out, m0, m1, m2, m3, weights);
        return;
    }
    kn_skin_mat4_blend4_scalar(out, m0, m1, m2, m3, weights);
#elif defined(__wasm_simd128__)
    kn_skin_mat4_blend4_wasm_simd(out, m0, m1, m2, m3, weights);
#else
    kn_skin_mat4_blend4_scalar(out, m0, m1, m2, m3, weights);
#endif
}

void kn_vfx_step_batch(float *px,
                       float *py,
                       float *pz,
                       const float *vx,
                       float *vy,
                       const float *vz,
                       const float *grav,
                       float *life,
                       float dt,
                       size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vfx_step()) {
        kn_vfx_step_batch_avx2(px, py, pz, vx, vy, vz, grav, life, dt, count);
        return;
    }
    kn_vfx_step_batch_scalar(px, py, pz, vx, vy, vz, grav, life, dt, count);
#elif defined(__wasm_simd128__)
    kn_vfx_step_batch_wasm_simd(px, py, pz, vx, vy, vz, grav, life, dt, count);
#else
    kn_vfx_step_batch_scalar(px, py, pz, vx, vy, vz, grav, life, dt, count);
#endif
}

void kn_gltf_skin_verts(float *out_pos,
                        size_t out_pos_stride_bytes,
                        float *out_normals,
                        const float *in_pos,
                        size_t in_pos_stride_bytes,
                        const float *in_normals,
                        const uint16_t *joints,
                        const float *weights,
                        const float *joint_mats,
                        size_t joint_count,
                        size_t vertex_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_gltf_skin()) {
        kn_gltf_skin_verts_avx2(out_pos, out_pos_stride_bytes, out_normals,
                                in_pos, in_pos_stride_bytes, in_normals,
                                joints, weights, joint_mats, joint_count, vertex_count);
        return;
    }
    kn_gltf_skin_verts_scalar(out_pos, out_pos_stride_bytes, out_normals,
                              in_pos, in_pos_stride_bytes, in_normals,
                              joints, weights, joint_mats, joint_count, vertex_count);
#elif defined(__wasm_simd128__)
    kn_gltf_skin_verts_wasm_simd(out_pos, out_pos_stride_bytes, out_normals,
                                 in_pos, in_pos_stride_bytes, in_normals,
                                 joints, weights, joint_mats, joint_count, vertex_count);
#else
    kn_gltf_skin_verts_scalar(out_pos, out_pos_stride_bytes, out_normals,
                              in_pos, in_pos_stride_bytes, in_normals,
                              joints, weights, joint_mats, joint_count, vertex_count);
#endif
}
