#include "kn_client_asm.h"
#include <float.h>
#include <math.h>
#include <string.h>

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

uint32_t kn_bvh_ray_tri4_scalar(const float orig[3],
                                const float dir[3],
                                float t_max,
                                int double_sided,
                                const float *tris,
                                size_t tri_count,
                                float *out_t,
                                float *out_u,
                                float *out_w,
                                float out_normal[3],
                                int *out_index) {
    static const float rt_eps = 1e-7f;
    if (tri_count == 0) return 0u;
    if (tri_count > 4) tri_count = 4;

    uint32_t mask = 0u;
    float best_t = t_max;
    float best_u = 0.0f;
    float best_w = 0.0f;
    float best_n[3] = {0.0f, 0.0f, 0.0f};
    int best_k = -1;

    for (size_t k = 0; k < tri_count; k++) {
        const float *v = tris + k * 9;
        const float e1x = v[3] - v[0], e1y = v[4] - v[1], e1z = v[5] - v[2];
        const float e2x = v[6] - v[0], e2y = v[7] - v[1], e2z = v[8] - v[2];
        const float px = dir[1] * e2z - dir[2] * e2y;
        const float py = dir[2] * e2x - dir[0] * e2z;
        const float pz = dir[0] * e2y - dir[1] * e2x;
        const float det = e1x * px + e1y * py + e1z * pz;
        if (double_sided ? !(fabsf(det) >= rt_eps) : !(det >= rt_eps)) continue;

        const float inv = 1.0f / det;
        const float tvx = orig[0] - v[0], tvy = orig[1] - v[1], tvz = orig[2] - v[2];
        const float u = (tvx * px + tvy * py + tvz * pz) * inv;
        if (!(u >= 0.0f && u <= 1.0f)) continue;

        const float qx = tvy * e1z - tvz * e1y;
        const float qy = tvz * e1x - tvx * e1z;
        const float qz = tvx * e1y - tvy * e1x;
        const float w = (dir[0] * qx + dir[1] * qy + dir[2] * qz) * inv;
        if (!(w >= 0.0f && u + w <= 1.0f)) continue;

        const float t = (e2x * qx + e2y * qy + e2z * qz) * inv;
        if (!(t > rt_eps && t < t_max)) continue;

        mask |= (1u << (unsigned)k);
        if (t < best_t) {
            best_t = t;
            best_u = u;
            best_w = w;
            best_k = (int)k;
            best_n[0] = e1y * e2z - e1z * e2y;
            best_n[1] = e1z * e2x - e1x * e2z;
            best_n[2] = e1x * e2y - e1y * e2x;
        }
    }

    if (mask != 0u) {
        if (out_t) *out_t = best_t;
        if (out_u) *out_u = best_u;
        if (out_w) *out_w = best_w;
        if (out_normal) {
            out_normal[0] = best_n[0];
            out_normal[1] = best_n[1];
            out_normal[2] = best_n[2];
        }
        if (out_index) *out_index = best_k;
    }
    return mask;
}

void kn_mat34_xform_pts4_scalar(float out_xyz[12],
                                const float mat34[12],
                                const float in_xyz[12]) {
    const float m0 = mat34[0], m1 = mat34[1], m2 = mat34[2], m3 = mat34[3];
    const float m4 = mat34[4], m5 = mat34[5], m6 = mat34[6], m7 = mat34[7];
    const float m8 = mat34[8], m9 = mat34[9], m10 = mat34[10], m11 = mat34[11];
    for (int k = 0; k < 4; k++) {
        const float x = in_xyz[k * 3 + 0];
        const float y = in_xyz[k * 3 + 1];
        const float z = in_xyz[k * 3 + 2];
        out_xyz[k * 3 + 0] = m0 * x + m1 * y + m2 * z + m3;
        out_xyz[k * 3 + 1] = m4 * x + m5 * y + m6 * z + m7;
        out_xyz[k * 3 + 2] = m8 * x + m9 * y + m10 * z + m11;
    }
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

void kn_pcm_gain_pan_s16_scalar(int16_t *out_lr,
                                const int16_t *in_lr,
                                size_t frame_count,
                                float gain,
                                float pan,
                                int mix_add) {
    if (frame_count == 0) return;
    float p = pan > -1.0f ? pan : -1.0f;
    p = p < 1.0f ? p : 1.0f;
    const float gl = gain * (p > 0.0f ? (1.0f - p) : 1.0f);
    const float gr = gain * (p < 0.0f ? (1.0f + p) : 1.0f);
    for (size_t i = 0; i < frame_count; i++) {
        const size_t idx = i * 2;
        float l = (float)in_lr[idx + 0] * gl;
        float r = (float)in_lr[idx + 1] * gr;
        if (mix_add) {
            l += (float)out_lr[idx + 0];
            r += (float)out_lr[idx + 1];
        }
        l = l > -32768.0f ? l : -32768.0f;
        l = l < 32767.0f ? l : 32767.0f;
        r = r > -32768.0f ? r : -32768.0f;
        r = r < 32767.0f ? r : 32767.0f;
        out_lr[idx + 0] = (int16_t)rintf(l);
        out_lr[idx + 1] = (int16_t)rintf(r);
    }
}

void kn_rgba_premul_tonemap_scalar(uint8_t *out_rgba,
                                   const uint8_t *in_rgba,
                                   size_t pixel_count,
                                   float gain,
                                   int mode) {
    if (pixel_count == 0) return;
    const float inv255_gain = (1.0f / 255.0f) * gain;
    const float num255_gain = 255.0f * gain;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t idx = i * 4;
        const float r = (float)in_rgba[idx + 0];
        const float g = (float)in_rgba[idx + 1];
        const float b = (float)in_rgba[idx + 2];
        const uint8_t a_u8 = in_rgba[idx + 3];
        float scale;
        if (mode == KN_RGBA_MODE_PREMUL) {
            scale = (float)a_u8 * inv255_gain;
        } else if (mode == KN_RGBA_MODE_UNPREMUL) {
            scale = (a_u8 > 0) ? (num255_gain / (float)a_u8) : 0.0f;
        } else {
            scale = gain;
        }
        float ro = r * scale;
        float go = g * scale;
        float bo = b * scale;
        ro = ro > 0.0f ? ro : 0.0f; ro = ro < 255.0f ? ro : 255.0f;
        go = go > 0.0f ? go : 0.0f; go = go < 255.0f ? go : 255.0f;
        bo = bo > 0.0f ? bo : 0.0f; bo = bo < 255.0f ? bo : 255.0f;
        out_rgba[idx + 0] = (uint8_t)rintf(ro);
        out_rgba[idx + 1] = (uint8_t)rintf(go);
        out_rgba[idx + 2] = (uint8_t)rintf(bo);
        out_rgba[idx + 3] = a_u8;
    }
}

void kn_rgba_box_downsample2x_scalar(uint8_t *out_rgba,
                                     size_t out_stride_bytes,
                                     const uint8_t *in_rgba,
                                     size_t in_stride_bytes,
                                     size_t in_width,
                                     size_t in_height) {
    const size_t ow = in_width >> 1;
    const size_t oh = in_height >> 1;
    if (ow == 0 || oh == 0) return;
    for (size_t y = 0; y < oh; y++) {
        uint8_t *dst = out_rgba + y * out_stride_bytes;
        const uint8_t *r0 = in_rgba + (y * 2) * in_stride_bytes;
        const uint8_t *r1 = r0 + in_stride_bytes;
        for (size_t x = 0; x < ow; x++) {
            const size_t sx = x * 8;
            const size_t dx = x * 4;
            for (size_t c = 0; c < 4; c++) {
                const uint32_t sum = (uint32_t)r0[sx + c] + (uint32_t)r0[sx + 4 + c] +
                                     (uint32_t)r1[sx + c] + (uint32_t)r1[sx + 4 + c] + 2u;
                dst[dx + c] = (uint8_t)(sum >> 2);
            }
        }
    }
}

void kn_rgba_flip_y_scalar(uint8_t *out_rgba,
                           const uint8_t *in_rgba,
                           size_t width,
                           size_t height) {
    if (width == 0 || height == 0) return;
    const size_t row_bytes = width * 4u;
    if (out_rgba == in_rgba) {
        if (height < 2) return;
        const size_t pairs = height >> 1;
        for (size_t y = 0; y < pairs; y++) {
            uint8_t *a = out_rgba + y * row_bytes;
            uint8_t *b = out_rgba + (height - 1u - y) * row_bytes;
            for (size_t x = 0; x < row_bytes; x++) {
                const uint8_t t = a[x];
                a[x] = b[x];
                b[x] = t;
            }
        }
    } else {
        for (size_t y = 0; y < height; y++) {
            memcpy(out_rgba + y * row_bytes,
                   in_rgba + (height - 1u - y) * row_bytes,
                   row_bytes);
        }
    }
}

void kn_aabb_bounds_pts_scalar(float out_min[3],
                               float out_max[3],
                               const float *pts,
                               size_t stride_bytes,
                               size_t count) {
    float mn0 = FLT_MAX, mn1 = FLT_MAX, mn2 = FLT_MAX;
    float mx0 = -FLT_MAX, mx1 = -FLT_MAX, mx2 = -FLT_MAX;
    const uint8_t *ptr = (const uint8_t *)pts;
    for (size_t i = 0; i < count; i++) {
        const float *p = (const float *)(ptr + i * stride_bytes);
        const float x = p[0], y = p[1], z = p[2];
        mn0 = (x < mn0) ? x : mn0;
        mn1 = (y < mn1) ? y : mn1;
        mn2 = (z < mn2) ? z : mn2;
        mx0 = (x > mx0) ? x : mx0;
        mx1 = (y > mx1) ? y : mx1;
        mx2 = (z > mx2) ? z : mx2;
    }
    out_min[0] = mn0; out_min[1] = mn1; out_min[2] = mn2;
    out_max[0] = mx0; out_max[1] = mx1; out_max[2] = mx2;
}

void kn_vec3_normalize_batch_scalar(float *out_xyz,
                                    const float *in_xyz,
                                    size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float x = in_xyz[i * 3 + 0];
        const float y = in_xyz[i * 3 + 1];
        const float z = in_xyz[i * 3 + 2];
        const float len = sqrtf(x * x + y * y + z * z);
        if (len > 0.0f) {
            const float inv = 1.0f / len;
            out_xyz[i * 3 + 0] = x * inv;
            out_xyz[i * 3 + 1] = y * inv;
            out_xyz[i * 3 + 2] = z * inv;
        } else {
            out_xyz[i * 3 + 0] = x;
            out_xyz[i * 3 + 1] = y;
            out_xyz[i * 3 + 2] = z;
        }
    }
}

void kn_mat4_mul_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count,
                              int broadcast_a) {
    for (size_t m = 0; m < count; m++) {
        const float *ma = broadcast_a ? a : (a + m * 16);
        const float *mb = b + m * 16;
        float r[16];
        for (int i = 0; i < 4; i++) {
            const float a0 = ma[i * 4 + 0];
            const float a1 = ma[i * 4 + 1];
            const float a2 = ma[i * 4 + 2];
            const float a3 = ma[i * 4 + 3];
            for (int j = 0; j < 4; j++) {
                r[i * 4 + j] = a0 * mb[j] + a1 * mb[4 + j] +
                               a2 * mb[8 + j] + a3 * mb[12 + j];
            }
        }
        memcpy(out + m * 16, r, sizeof(r));
    }
}

void kn_vec3_cross_batch_scalar(float *out_xyz,
                                const float *a_xyz,
                                const float *b_xyz,
                                size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float ax = a_xyz[i * 3 + 0];
        const float ay = a_xyz[i * 3 + 1];
        const float az = a_xyz[i * 3 + 2];
        const float bx = b_xyz[i * 3 + 0];
        const float by = b_xyz[i * 3 + 1];
        const float bz = b_xyz[i * 3 + 2];
        out_xyz[i * 3 + 0] = ay * bz - az * by;
        out_xyz[i * 3 + 1] = az * bx - ax * bz;
        out_xyz[i * 3 + 2] = ax * by - ay * bx;
    }
}

void kn_mat4_transpose4_scalar(float out[64],
                               const float in[64]) {
    float tmp[64];
    for (int m = 0; m < 4; m++) {
        const float *src = in + m * 16;
        float *dst = tmp + m * 16;
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                dst[c * 4 + r] = src[r * 4 + c];
            }
        }
    }
    memcpy(out, tmp, sizeof(tmp));
}

void kn_mat4_trs_batch_scalar(float *out_mats,
                              const float *trans,
                              const float *quats,
                              const float *scales,
                              size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float tx = trans[i * 3u + 0];
        const float ty = trans[i * 3u + 1];
        const float tz = trans[i * 3u + 2];
        const float x = quats[i * 4u + 0];
        const float y = quats[i * 4u + 1];
        const float z = quats[i * 4u + 2];
        const float w = quats[i * 4u + 3];
        const float sx = scales[i * 3u + 0];
        const float sy = scales[i * 3u + 1];
        const float sz = scales[i * 3u + 2];

        const float x2 = x + x, y2 = y + y, z2 = z + z;
        const float xx = x * x2, xy = x * y2, xz = x * z2;
        const float yy = y * y2, yz = y * z2, zz = z * z2;
        const float wx = w * x2, wy = w * y2, wz = w * z2;

        float *m = out_mats + i * 16u;
        m[0]  = (1.0f - (yy + zz)) * sx;
        m[1]  = (xy - wz) * sy;
        m[2]  = (xz + wy) * sz;
        m[3]  = tx;
        m[4]  = (xy + wz) * sx;
        m[5]  = (1.0f - (xx + zz)) * sy;
        m[6]  = (yz - wx) * sz;
        m[7]  = ty;
        m[8]  = (xz - wy) * sx;
        m[9]  = (yz + wx) * sy;
        m[10] = (1.0f - (xx + yy)) * sz;
        m[11] = tz;
        m[12] = 0.0f;
        m[13] = 0.0f;
        m[14] = 0.0f;
        m[15] = 1.0f;
    }
}

void kn_aabb_merge_batch_scalar(float out_min[3],
                                float out_max[3],
                                const float *in_boxes,
                                size_t stride_bytes,
                                size_t count) {
    float mn0 = FLT_MAX, mn1 = FLT_MAX, mn2 = FLT_MAX;
    float mx0 = -FLT_MAX, mx1 = -FLT_MAX, mx2 = -FLT_MAX;
    const uint8_t *ptr = (const uint8_t *)in_boxes;
    for (size_t i = 0; i < count; i++) {
        const float *b = (const float *)(ptr + i * stride_bytes);
        const float x0 = b[0], y0 = b[1], z0 = b[2];
        const float x1 = b[3], y1 = b[4], z1 = b[5];
        mn0 = (x0 < mn0) ? x0 : mn0;
        mn1 = (y0 < mn1) ? y0 : mn1;
        mn2 = (z0 < mn2) ? z0 : mn2;
        mx0 = (x1 > mx0) ? x1 : mx0;
        mx1 = (y1 > mx1) ? y1 : mx1;
        mx2 = (z1 > mx2) ? z1 : mx2;
    }
    out_min[0] = mn0; out_min[1] = mn1; out_min[2] = mn2;
    out_max[0] = mx0; out_max[1] = mx1; out_max[2] = mx2;
}

void kn_vec4_dot_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count,
                              int broadcast_b) {
    if (count == 0) return;
    if (broadcast_b) {
        const float bx = b[0], by = b[1], bz = b[2], bw = b[3];
        for (size_t i = 0; i < count; i++) {
            const float *va = a + i * 4u;
            out[i] = va[0] * bx + va[1] * by + va[2] * bz + va[3] * bw;
        }
    } else {
        for (size_t i = 0; i < count; i++) {
            const float *va = a + i * 4u;
            const float *vb = b + i * 4u;
            out[i] = va[0] * vb[0] + va[1] * vb[1] + va[2] * vb[2] + va[3] * vb[3];
        }
    }
}

void kn_vec3_scale_add_batch_scalar(float *out_xyz,
                                    const float *a_xyz,
                                    const float *b_xyz,
                                    float s,
                                    size_t count) {
    const size_t n = count * 3u;
    for (size_t i = 0; i < n; i++) {
        out_xyz[i] = a_xyz[i] + s * b_xyz[i];
    }
}

uint32_t kn_ray_sphere4_scalar(const float orig[3],
                               const float dir[3],
                               float t_max,
                               const float cx[4],
                               const float cy[4],
                               const float cz[4],
                               const float r[4],
                               float out_t[4]) {
    const float eps = 1e-7f;
    const float dx = dir[0], dy = dir[1], dz = dir[2];
    const float a = dx * dx + dy * dy + dz * dz;
    uint32_t mask = 0u;
    for (int k = 0; k < 4; k++) {
        const float rk = r[k];
        float hit_t = FLT_MAX;
        if (rk > 0.0f && a > 0.0f) {
            const float ocx = orig[0] - cx[k];
            const float ocy = orig[1] - cy[k];
            const float ocz = orig[2] - cz[k];
            const float b = ocx * dx + ocy * dy + ocz * dz;
            const float c = ocx * ocx + ocy * ocy + ocz * ocz - rk * rk;
            const float disc = b * b - a * c;
            if (disc >= 0.0f) {
                const float sq = sqrtf(disc);
                const float inv_a = 1.0f / a;
                const float t0 = (-b - sq) * inv_a;
                const float t1 = (-b + sq) * inv_a;
                if (t0 > eps && t0 <= t_max) {
                    hit_t = t0;
                    mask |= (1u << k);
                } else if (t1 > eps && t1 <= t_max) {
                    hit_t = t1;
                    mask |= (1u << k);
                }
            }
        }
        if (out_t) out_t[k] = hit_t;
    }
    return mask;
}

static inline uint8_t kn_mul255_round(unsigned v, unsigned a) {
    return (uint8_t)((v * a + 127u) / 255u);
}

void kn_rgba_blend_over_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const unsigned sa = s[3];
        if (sa == 0u) continue;
        if (sa == 255u) {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            d[3] = 255u;
            continue;
        }
        const unsigned inv = 255u - sa;
        const unsigned r = (unsigned)kn_mul255_round(s[0], sa) + (unsigned)kn_mul255_round(d[0], inv);
        const unsigned g = (unsigned)kn_mul255_round(s[1], sa) + (unsigned)kn_mul255_round(d[1], inv);
        const unsigned b = (unsigned)kn_mul255_round(s[2], sa) + (unsigned)kn_mul255_round(d[2], inv);
        const unsigned a = sa + (unsigned)kn_mul255_round(d[3], inv);
        d[0] = (uint8_t)(r > 255u ? 255u : r);
        d[1] = (uint8_t)(g > 255u ? 255u : g);
        d[2] = (uint8_t)(b > 255u ? 255u : b);
        d[3] = (uint8_t)(a > 255u ? 255u : a);
    }
}

void kn_rgba_blend_over_premul_scalar(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const unsigned sa = s[3];
        if (sa == 0u) continue;
        const unsigned inv = 255u - sa;
        const unsigned r = (unsigned)s[0] + (unsigned)kn_mul255_round(d[0], inv);
        const unsigned g = (unsigned)s[1] + (unsigned)kn_mul255_round(d[1], inv);
        const unsigned b = (unsigned)s[2] + (unsigned)kn_mul255_round(d[2], inv);
        const unsigned a = sa + (unsigned)kn_mul255_round(d[3], inv);
        d[0] = (uint8_t)(r > 255u ? 255u : r);
        d[1] = (uint8_t)(g > 255u ? 255u : g);
        d[2] = (uint8_t)(b > 255u ? 255u : b);
        d[3] = (uint8_t)(a > 255u ? 255u : a);
    }
}

void kn_rgba_swizzle_bgra_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const uint8_t r = s[0];
        const uint8_t g = s[1];
        const uint8_t b = s[2];
        const uint8_t a = s[3];
        d[0] = b;
        d[1] = g;
        d[2] = r;
        d[3] = a;
    }
}

void kn_rgba_fill_u32_scalar(uint8_t *dst_rgba,
                             uint32_t rgba_u32,
                             size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        memcpy(dst_rgba + i * 4u, &rgba_u32, 4u);
    }
}

void kn_rgba_unpremul_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const unsigned a = s[3];
        if (a == 0u || a == 255u) {
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            d[3] = s[3];
            continue;
        }
        const unsigned half = a >> 1;
        for (int c = 0; c < 3; c++) {
            const unsigned v = ((unsigned)s[c] * 255u + half) / a;
            d[c] = (uint8_t)(v > 255u ? 255u : v);
        }
        d[3] = (uint8_t)a;
    }
}

void kn_rgba_bilinear_row_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t dst_width,
                                 size_t src_width,
                                 uint32_t u_start_q16,
                                 uint32_t u_step_q16) {
    if (dst_width == 0u || src_width == 0u) return;
    const size_t max_idx = src_width - 1u;
    uint64_t u = (uint64_t)u_start_q16;
    for (size_t x = 0; x < dst_width; x++, u += (uint64_t)u_step_q16) {
        size_t i0 = (size_t)(u >> 16);
        size_t i1;
        if (i0 >= max_idx) {
            i0 = max_idx;
            i1 = max_idx;
        } else {
            i1 = i0 + 1u;
        }
        const unsigned w = (unsigned)(((u & 0xffffu) + 128u) >> 8);
        const unsigned inv = 256u - w;
        const uint8_t *s0 = src_rgba + i0 * 4u;
        const uint8_t *s1 = src_rgba + i1 * 4u;
        uint8_t *d = dst_rgba + x * 4u;
        for (size_t c = 0; c < 4u; c++) {
            d[c] = (uint8_t)(((unsigned)s0[c] * inv + (unsigned)s1[c] * w + 128u) >> 8);
        }
    }
}

void kn_rgba_blur_h3_scalar(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            size_t width,
                            size_t height) {
    if (width == 0u || height == 0u) return;
    const size_t row_bytes = width * 4u;
    if (width == 1u) {
        for (size_t y = 0; y < height; y++) {
            memcpy(dst_rgba + y * 4u, src_rgba + y * 4u, 4u);
        }
        return;
    }
    for (size_t y = 0; y < height; y++) {
        const uint8_t *s = src_rgba + y * row_bytes;
        uint8_t *d = dst_rgba + y * row_bytes;
        for (size_t c = 0; c < 4u; c++) {
            d[c] = (uint8_t)(((unsigned)s[c] * 3u + (unsigned)s[4u + c] + 2u) >> 2);
        }
        for (size_t x = 1u; x + 1u < width; x++) {
            const size_t off = x * 4u;
            for (size_t c = 0; c < 4u; c++) {
                d[off + c] = (uint8_t)(((unsigned)s[off - 4u + c] +
                                        (unsigned)s[off + c] * 2u +
                                        (unsigned)s[off + 4u + c] + 2u) >> 2);
            }
        }
        const size_t last = (width - 1u) * 4u;
        for (size_t c = 0; c < 4u; c++) {
            d[last + c] = (uint8_t)(((unsigned)s[last - 4u + c] + (unsigned)s[last + c] * 3u + 2u) >> 2);
        }
    }
}

void kn_rgba_gray_luma_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const uint8_t y = (uint8_t)((77u * (unsigned)s[0] + 150u * (unsigned)s[1] + 29u * (unsigned)s[2] + 128u) >> 8);
        const uint8_t a = s[3];
        d[0] = y;
        d[1] = y;
        d[2] = y;
        d[3] = a;
    }
}

void kn_rgba_gamma_lut_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              size_t pixel_count,
                              const uint8_t lut[256]) {
    for (size_t i = 0; i < pixel_count; i++) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        const uint8_t r = lut[s[0]];
        const uint8_t g = lut[s[1]];
        const uint8_t b = lut[s[2]];
        const uint8_t a = s[3];
        d[0] = r;
        d[1] = g;
        d[2] = b;
        d[3] = a;
    }
}

void kn_rgba_blur_v3_scalar(uint8_t *dst_rgba,
                            const uint8_t *row_prev,
                            const uint8_t *row_curr,
                            const uint8_t *row_next,
                            size_t width) {
    const size_t nbytes = width * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        dst_rgba[i] = (uint8_t)(((unsigned)row_prev[i] +
                                 (unsigned)row_curr[i] * 2u +
                                 (unsigned)row_next[i] + 2u) >> 2);
    }
}

void kn_rgba_add_sat_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const unsigned s = (unsigned)a_rgba[i] + (unsigned)b_rgba[i];
        dst_rgba[i] = (uint8_t)(s > 255u ? 255u : s);
    }
}

void kn_rgba_lerp_u8_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            uint8_t t,
                            size_t pixel_count) {
    const unsigned wt = (unsigned)t;
    const unsigned inv = 255u - wt;
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const unsigned x = (unsigned)a_rgba[i] * inv + (unsigned)b_rgba[i] * wt;
        const unsigned tmp = x + 128u;
        dst_rgba[i] = (uint8_t)((tmp + (tmp >> 8)) >> 8);
    }
}

void kn_rgba_mul_tint_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             const uint8_t tint[4],
                             size_t pixel_count) {
    const unsigned t0 = (unsigned)tint[0];
    const unsigned t1 = (unsigned)tint[1];
    const unsigned t2 = (unsigned)tint[2];
    const unsigned t3 = (unsigned)tint[3];
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const unsigned x0 = (unsigned)src_rgba[off + 0] * t0 + 128u;
        const unsigned x1 = (unsigned)src_rgba[off + 1] * t1 + 128u;
        const unsigned x2 = (unsigned)src_rgba[off + 2] * t2 + 128u;
        const unsigned x3 = (unsigned)src_rgba[off + 3] * t3 + 128u;
        dst_rgba[off + 0] = (uint8_t)((x0 + (x0 >> 8)) >> 8);
        dst_rgba[off + 1] = (uint8_t)((x1 + (x1 >> 8)) >> 8);
        dst_rgba[off + 2] = (uint8_t)((x2 + (x2 >> 8)) >> 8);
        dst_rgba[off + 3] = (uint8_t)((x3 + (x3 >> 8)) >> 8);
    }
}

void kn_vec2_dot_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count) {
    for (size_t i = 0; i < count; i++) {
        out[i] = a[i * 2u + 0] * b[i * 2u + 0] + a[i * 2u + 1] * b[i * 2u + 1];
    }
}

void kn_rgba_alpha_scale_scalar(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t scale,
                                size_t pixel_count) {
    const unsigned sc = (unsigned)scale;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint8_t r = src_rgba[off + 0];
        const uint8_t g = src_rgba[off + 1];
        const uint8_t b = src_rgba[off + 2];
        const unsigned x = (unsigned)src_rgba[off + 3] * sc + 128u;
        dst_rgba[off + 0] = r;
        dst_rgba[off + 1] = g;
        dst_rgba[off + 2] = b;
        dst_rgba[off + 3] = (uint8_t)((x + (x >> 8)) >> 8);
    }
}

void kn_vec2_len_sq_batch_scalar(float *out,
                                 const float *v,
                                 size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float x = v[i * 2u + 0];
        const float y = v[i * 2u + 1];
        out[i] = x * x + y * y;
    }
}

void kn_rgba_invert_rgb_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0] = (uint8_t)(src_rgba[off + 0] ^ 0xffu);
        dst_rgba[off + 1] = (uint8_t)(src_rgba[off + 1] ^ 0xffu);
        dst_rgba[off + 2] = (uint8_t)(src_rgba[off + 2] ^ 0xffu);
        dst_rgba[off + 3] = src_rgba[off + 3];
    }
}

void kn_vec2_norm_batch_scalar(float *out,
                               const float *v,
                               size_t count) {
    for (size_t i = 0; i < count; i++) {
        const float x = v[i * 2u + 0];
        const float y = v[i * 2u + 1];
        const float len_sq = x * x + y * y;
        if (len_sq > 0.0f) {
            const float inv = 1.0f / sqrtf(len_sq);
            out[i * 2u + 0] = x * inv;
            out[i * 2u + 1] = y * inv;
        } else {
            out[i * 2u + 0] = 0.0f;
            out[i * 2u + 1] = 0.0f;
        }
    }
}

void kn_rgba_threshold_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    uint8_t thresh,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0] = src_rgba[off + 0];
        dst_rgba[off + 1] = src_rgba[off + 1];
        dst_rgba[off + 2] = src_rgba[off + 2];
        dst_rgba[off + 3] = (src_rgba[off + 3] >= thresh) ? 255u : 0u;
    }
}

void kn_vec2_lerp_batch_scalar(float *out,
                               const float *a,
                               const float *b,
                               float t,
                               size_t count) {
    const size_t n = count * 2u;
    for (size_t i = 0; i < n; i++) {
        const float ai = a[i];
        out[i] = ai + (b[i] - ai) * t;
    }
}

void kn_rgba_set_alpha_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              uint8_t alpha,
                              size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0] = src_rgba[off + 0];
        dst_rgba[off + 1] = src_rgba[off + 1];
        dst_rgba[off + 2] = src_rgba[off + 2];
        dst_rgba[off + 3] = alpha;
    }
}

void kn_vec3_scale_batch_scalar(float *out,
                                const float *v,
                                float s,
                                size_t count) {
    const size_t n = count * 3u;
    for (size_t i = 0; i < n; i++) {
        out[i] = v[i] * s;
    }
}

void kn_rgba_brightness_bias_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    int delta,
                                    size_t pixel_count) {
    int d = delta;
    if (d < -255) d = -255;
    if (d > 255) d = 255;
    if (d >= 0) {
        for (size_t i = 0; i < pixel_count; i++) {
            const size_t off = i * 4u;
            int r = (int)src_rgba[off + 0] + d;
            int g = (int)src_rgba[off + 1] + d;
            int b = (int)src_rgba[off + 2] + d;
            dst_rgba[off + 0] = (uint8_t)(r > 255 ? 255 : r);
            dst_rgba[off + 1] = (uint8_t)(g > 255 ? 255 : g);
            dst_rgba[off + 2] = (uint8_t)(b > 255 ? 255 : b);
            dst_rgba[off + 3] = src_rgba[off + 3];
        }
    } else {
        const int mag = -d;
        for (size_t i = 0; i < pixel_count; i++) {
            const size_t off = i * 4u;
            int r = (int)src_rgba[off + 0] - mag;
            int g = (int)src_rgba[off + 1] - mag;
            int b = (int)src_rgba[off + 2] - mag;
            dst_rgba[off + 0] = (uint8_t)(r < 0 ? 0 : r);
            dst_rgba[off + 1] = (uint8_t)(g < 0 ? 0 : g);
            dst_rgba[off + 2] = (uint8_t)(b < 0 ? 0 : b);
            dst_rgba[off + 3] = src_rgba[off + 3];
        }
    }
}

void kn_vec3_add_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count) {
    const size_t n = count * 3u;
    for (size_t i = 0; i < n; i++) {
        out[i] = a[i] + b[i];
    }
}

void kn_rgba_channel_max_rgb_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint8_t r = src_rgba[off + 0];
        const uint8_t g = src_rgba[off + 1];
        const uint8_t b = src_rgba[off + 2];
        const uint8_t a = src_rgba[off + 3];
        uint8_t m = r > g ? r : g;
        if (b > m) m = b;
        dst_rgba[off + 0] = m;
        dst_rgba[off + 1] = m;
        dst_rgba[off + 2] = m;
        dst_rgba[off + 3] = a;
    }
}

void kn_vec3_sub_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count) {
    const size_t n = count * 3u;
    for (size_t i = 0; i < n; i++) {
        out[i] = a[i] - b[i];
    }
}

void kn_rgba_channel_min_rgb_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint8_t r = src_rgba[off + 0];
        const uint8_t g = src_rgba[off + 1];
        const uint8_t b = src_rgba[off + 2];
        const uint8_t a = src_rgba[off + 3];
        uint8_t m = r < g ? r : g;
        if (b < m) m = b;
        dst_rgba[off + 0] = m;
        dst_rgba[off + 1] = m;
        dst_rgba[off + 2] = m;
        dst_rgba[off + 3] = a;
    }
}

void kn_rgba_sub_sat_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const int d = (int)a_rgba[i] - (int)b_rgba[i];
        dst_rgba[i] = (uint8_t)(d < 0 ? 0 : d);
    }
}

void kn_rgba_abs_diff_scalar(uint8_t *dst_rgba,
                             const uint8_t *a_rgba,
                             const uint8_t *b_rgba,
                             size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const int d = (int)a_rgba[i] - (int)b_rgba[i];
        dst_rgba[i] = (uint8_t)(d < 0 ? -d : d);
    }
}

void kn_rgba_avg_u8_scalar(uint8_t *dst_rgba,
                           const uint8_t *a_rgba,
                           const uint8_t *b_rgba,
                           size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        dst_rgba[i] = (uint8_t)(((unsigned)a_rgba[i] + (unsigned)b_rgba[i] + 1u) >> 1);
    }
}

void kn_rgba_blend_max_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint8_t a = a_rgba[i];
        const uint8_t b = b_rgba[i];
        dst_rgba[i] = a > b ? a : b;
    }
}

void kn_rgba_blend_min_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint8_t a = a_rgba[i];
        const uint8_t b = b_rgba[i];
        dst_rgba[i] = a < b ? a : b;
    }
}

void kn_rgba_multiply_u8_scalar(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t x = (uint32_t)a_rgba[i] * (uint32_t)b_rgba[i] + 128u;
        dst_rgba[i] = (uint8_t)((x + (x >> 8)) >> 8);
    }
}

void kn_rgba_screen_u8_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t a = (uint32_t)a_rgba[i];
        const uint32_t b = (uint32_t)b_rgba[i];
        const uint32_t x = a * b + 128u;
        dst_rgba[i] = (uint8_t)(a + b - ((x + (x >> 8)) >> 8));
    }
}

void kn_rgba_overlay_u8_scalar(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t a = (uint32_t)a_rgba[i];
        const uint32_t b = (uint32_t)b_rgba[i];
        if (a < 128u) {
            const uint32_t x = 2u * a * b + 128u;
            dst_rgba[i] = (uint8_t)((x + (x >> 8)) >> 8);
        } else {
            const uint32_t x = 2u * (255u - a) * (255u - b) + 128u;
            dst_rgba[i] = (uint8_t)(255u - ((x + (x >> 8)) >> 8));
        }
    }
}

void kn_rgba_hard_light_u8_scalar(uint8_t *dst_rgba,
                                  const uint8_t *a_rgba,
                                  const uint8_t *b_rgba,
                                  size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t a = (uint32_t)a_rgba[i];
        const uint32_t b = (uint32_t)b_rgba[i];
        if (b < 128u) {
            const uint32_t x = 2u * a * b + 128u;
            dst_rgba[i] = (uint8_t)((x + (x >> 8)) >> 8);
        } else {
            const uint32_t x = 2u * (255u - a) * (255u - b) + 128u;
            dst_rgba[i] = (uint8_t)(255u - ((x + (x >> 8)) >> 8));
        }
    }
}

void kn_rgba_exclusion_u8_scalar(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) {
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t a = (uint32_t)a_rgba[i];
        const uint32_t b = (uint32_t)b_rgba[i];
        const uint32_t x = a * b + 128u;
        const uint32_t d = (x + (x >> 8)) >> 8;
        dst_rgba[i] = (uint8_t)(a + b - 2u * d);
    }
}

void kn_rgba_clamp_u8_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             uint8_t lo,
                             uint8_t hi,
                             size_t pixel_count) {
    if (lo > hi) {
        const uint8_t tmp = lo;
        lo = hi;
        hi = tmp;
    }
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        uint8_t v = src_rgba[i];
        if (v < lo) v = lo;
        else if (v > hi) v = hi;
        dst_rgba[i] = v;
    }
}

void kn_rgba_premul_over_const_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    const size_t nbytes = pixel_count * 4u;
    for (size_t i = 0; i < nbytes; i++) {
        const uint32_t x = (uint32_t)src_rgba[i] * a + (uint32_t)dst_rgba[i] * inv + 128u;
        dst_rgba[i] = (uint8_t)((x + (x >> 8)) >> 8);
    }
}

void kn_rgba_permute_scalar(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            uint8_t p0,
                            uint8_t p1,
                            uint8_t p2,
                            uint8_t p3,
                            size_t pixel_count) {
    const uint8_t b0 = (uint8_t)(p0 & 3u);
    const uint8_t b1 = (uint8_t)(p1 & 3u);
    const uint8_t b2 = (uint8_t)(p2 & 3u);
    const uint8_t b3 = (uint8_t)(p3 & 3u);
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint8_t r0 = src_rgba[off + b0];
        const uint8_t r1 = src_rgba[off + b1];
        const uint8_t r2 = src_rgba[off + b2];
        const uint8_t r3 = src_rgba[off + b3];
        dst_rgba[off + 0u] = r0;
        dst_rgba[off + 1u] = r1;
        dst_rgba[off + 2u] = r2;
        dst_rgba[off + 3u] = r3;
    }
}

void kn_rgba_copy_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0u] = src_rgba[off + 0u];
        dst_rgba[off + 1u] = src_rgba[off + 1u];
        dst_rgba[off + 2u] = src_rgba[off + 2u];
    }
}

void kn_rgba_invert_alpha_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0u] = src_rgba[off + 0u];
        dst_rgba[off + 1u] = src_rgba[off + 1u];
        dst_rgba[off + 2u] = src_rgba[off + 2u];
        dst_rgba[off + 3u] = (uint8_t)(255u - src_rgba[off + 3u]);
    }
}

void kn_rgba_copy_alpha_only_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 3u] = src_rgba[off + 3u];
    }
}

void kn_rgba_fill_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        uint8_t r,
                                        uint8_t g,
                                        uint8_t b,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        dst_rgba[off + 0u] = r;
        dst_rgba[off + 1u] = g;
        dst_rgba[off + 2u] = b;
    }
}

void kn_rgba_soft_mask_u8_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 const uint8_t *mask,
                                 size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t x = (uint32_t)src_rgba[off + 3u] * (uint32_t)mask[i] + 128u;
        dst_rgba[off + 0u] = src_rgba[off + 0u];
        dst_rgba[off + 1u] = src_rgba[off + 1u];
        dst_rgba[off + 2u] = src_rgba[off + 2u];
        dst_rgba[off + 3u] = (uint8_t)((x + (x >> 8)) >> 8);
    }
}

void kn_rgba_premul_alpha_const_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * a + 128u;
            dst_rgba[off + c] = (uint8_t)((x + (x >> 8)) >> 8);
        }
        dst_rgba[off + 3u] = src_rgba[off + 3u];
    }
}

void kn_rgba_blend_add_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * sa + 128u;
            const uint32_t t = (x + (x >> 8)) >> 8;
            const uint32_t s = (uint32_t)dst_rgba[off + c] + t;
            dst_rgba[off + c] = (uint8_t)(s > 255u ? 255u : s);
        }
    }
}

void kn_rgba_lerp_alpha_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * sa +
                               (uint32_t)dst_rgba[off + c] * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((x + (x >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_add_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * a + 128u;
            const uint32_t t = (x + (x >> 8)) >> 8;
            const uint32_t s = (uint32_t)dst_rgba[off + c] + t;
            dst_rgba[off + c] = (uint8_t)(s > 255u ? 255u : s);
        }
    }
}

void kn_rgba_lerp_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t t,
                                        size_t pixel_count) {
    const uint32_t w = (uint32_t)t;
    const uint32_t inv = 255u - w;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * w +
                               (uint32_t)dst_rgba[off + c] * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((x + (x >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_sub_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * sa + 128u;
            const uint32_t t = (x + (x >> 8)) >> 8;
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            dst_rgba[off + c] = (uint8_t)(d > t ? (d - t) : 0u);
        }
    }
}

void kn_rgba_blend_sub_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t x = (uint32_t)src_rgba[off + c] * a + 128u;
            const uint32_t t = (x + (x >> 8)) >> 8;
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            dst_rgba[off + c] = (uint8_t)(d > t ? (d - t) : 0u);
        }
    }
}

void kn_rgba_blend_multiply_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t mx = (uint32_t)src_rgba[off + c] * d + 128u;
            const uint32_t m = (mx + (mx >> 8)) >> 8;
            const uint32_t bx = m * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_screen_alpha_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t sx = (255u - (uint32_t)src_rgba[off + c]) * (255u - d) + 128u;
            const uint32_t s = 255u - ((sx + (sx >> 8)) >> 8);
            const uint32_t bx = s * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_darken_alpha_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = s < d ? s : d;
            const uint32_t bx = m * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_lighten_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = s > d ? s : d;
            const uint32_t bx = m * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_difference_alpha_scalar(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t diff = s >= d ? (s - d) : (d - s);
            const uint32_t bx = diff * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_exclusion_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t px = s * d + 128u;
            const uint32_t p = (px + (px >> 8)) >> 8;
            const uint32_t e = s + d - 2u * p;
            const uint32_t bx = e * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_overlay_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            uint32_t o;
            if (s < 128u) {
                const uint32_t x = 2u * s * d + 128u;
                o = (x + (x >> 8)) >> 8;
            } else {
                const uint32_t x = 2u * (255u - s) * (255u - d) + 128u;
                o = 255u - ((x + (x >> 8)) >> 8);
            }
            const uint32_t bx = o * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_hard_light_alpha_scalar(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            uint32_t h;
            if (d < 128u) {
                const uint32_t x = 2u * s * d + 128u;
                h = (x + (x >> 8)) >> 8;
            } else {
                const uint32_t x = 2u * (255u - s) * (255u - d) + 128u;
                h = 255u - ((x + (x >> 8)) >> 8);
            }
            const uint32_t bx = h * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_average_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = (s + d + 1u) >> 1;
            const uint32_t bx = m * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_negation_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const int32_t t = 255 - (int32_t)s - (int32_t)d;
            const uint32_t n = 255u - (uint32_t)(t < 0 ? -t : t);
            const uint32_t bx = n * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_burn_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            const int32_t sum = s + d - 255;
            const uint32_t lb = (uint32_t)(sum > 0 ? sum : 0);
            const uint32_t bx = lb * sa + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_dodge_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t sum = s + d;
            const uint32_t ld = sum < 255u ? sum : 255u;
            const uint32_t bx = ld * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_light_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t ll = d + 2 * s - 255;
            if (ll < 0) ll = 0;
            if (ll > 255) ll = 255;
            const uint32_t bx = (uint32_t)ll * sa + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_pin_light_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t pl;
            if (s < 128) {
                const int32_t ts = 2 * s;
                pl = d < ts ? d : ts;
            } else {
                const int32_t ts = 2 * s - 255;
                pl = d > ts ? d : ts;
            }
            const uint32_t bx = (uint32_t)pl * sa + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_hard_mix_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t hm = (s + d >= 255u) ? 255u : 0u;
            const uint32_t bx = hm * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_phoenix_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t ad = s >= d ? (s - d) : (d - s);
            const uint32_t ph = 255u - ad;
            const uint32_t bx = ph * sa + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_grain_extract_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t ge = d - s + 128;
            if (ge < 0) ge = 0;
            if (ge > 255) ge = 255;
            const uint32_t bx = (uint32_t)ge * sa + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_grain_merge_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        const uint32_t sa = (uint32_t)src_rgba[off + 3u];
        const uint32_t inv = 255u - sa;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t gm = d + s - 128;
            if (gm < 0) gm = 0;
            if (gm > 255) gm = 255;
            const uint32_t bx = (uint32_t)gm * sa + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_multiply_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t mt = s * d + 128u;
            const uint32_t m = (mt + (mt >> 8)) >> 8;
            const uint32_t bx = m * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_screen_const_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t st = (255u - s) * (255u - d) + 128u;
            const uint32_t sc = 255u - ((st + (st >> 8)) >> 8);
            const uint32_t bx = sc * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_difference_const_alpha_scalar(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t df = s >= d ? (s - d) : (d - s);
            const uint32_t bx = df * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_exclusion_const_alpha_scalar(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t mt = s * d + 128u;
            const uint32_t m = (mt + (mt >> 8)) >> 8;
            const uint32_t ex = s + d - 2u * m;
            const uint32_t bx = ex * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_darken_const_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t dk = s < d ? s : d;
            const uint32_t bx = dk * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_lighten_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t lt = s > d ? s : d;
            const uint32_t bx = lt * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_overlay_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            uint32_t o;
            if (s < 128u) {
                const uint32_t x = 2u * s * d + 128u;
                o = (x + (x >> 8)) >> 8;
            } else {
                const uint32_t x = 2u * (255u - s) * (255u - d) + 128u;
                o = 255u - ((x + (x >> 8)) >> 8);
            }
            const uint32_t bx = o * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_hard_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            uint32_t h;
            if (d < 128u) {
                const uint32_t x = 2u * s * d + 128u;
                h = (x + (x >> 8)) >> 8;
            } else {
                const uint32_t x = 2u * (255u - s) * (255u - d) + 128u;
                h = 255u - ((x + (x >> 8)) >> 8);
            }
            const uint32_t bx = h * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_average_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = (s + d + 1u) >> 1;
            const uint32_t bx = m * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_negation_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const int32_t t = 255 - (int32_t)s - (int32_t)d;
            const uint32_t n = 255u - (uint32_t)(t < 0 ? -t : t);
            const uint32_t bx = n * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_burn_const_alpha_scalar(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            const int32_t sum = s + d - 255;
            const uint32_t lb = (uint32_t)(sum > 0 ? sum : 0);
            const uint32_t bx = lb * a + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_dodge_const_alpha_scalar(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t sum = s + d;
            const uint32_t ld = sum < 255u ? sum : 255u;
            const uint32_t bx = ld * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_grain_extract_const_alpha_scalar(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t ge = d - s + 128;
            if (ge < 0) ge = 0;
            if (ge > 255) ge = 255;
            const uint32_t bx = (uint32_t)ge * a + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_grain_merge_const_alpha_scalar(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t gm = d + s - 128;
            if (gm < 0) gm = 0;
            if (gm > 255) gm = 255;
            const uint32_t bx = (uint32_t)gm * a + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_hard_mix_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t hm = (s + d >= 255u) ? 255u : 0u;
            const uint32_t bx = hm * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_phoenix_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t ad = s >= d ? (s - d) : (d - s);
            const uint32_t ph = 255u - ad;
            const uint32_t bx = ph * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_linear_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t ll = d + 2 * s - 255;
            if (ll < 0) ll = 0;
            if (ll > 255) ll = 255;
            const uint32_t bx = (uint32_t)ll * a + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_pin_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const int32_t s = (int32_t)src_rgba[off + c];
            const int32_t d = (int32_t)dst_rgba[off + c];
            int32_t pl;
            if (s < 128) {
                const int32_t ts = 2 * s;
                pl = d < ts ? d : ts;
            } else {
                const int32_t ts = 2 * s - 255;
                pl = d > ts ? d : ts;
            }
            const uint32_t bx = (uint32_t)pl * a + (uint32_t)d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_max_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = s > d ? s : d;
            const uint32_t bx = m * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_rgba_blend_min_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
    const uint32_t a = (uint32_t)alpha;
    const uint32_t inv = 255u - a;
    for (size_t i = 0; i < pixel_count; i++) {
        const size_t off = i * 4u;
        for (size_t c = 0; c < 3u; c++) {
            const uint32_t s = (uint32_t)src_rgba[off + c];
            const uint32_t d = (uint32_t)dst_rgba[off + c];
            const uint32_t m = s < d ? s : d;
            const uint32_t bx = m * a + d * inv + 128u;
            dst_rgba[off + c] = (uint8_t)((bx + (bx >> 8)) >> 8);
        }
    }
}

void kn_vec4_scale_batch_scalar(float *out_xyzw,
                                const float *in_xyzw,
                                float scale,
                                size_t count) {
    const size_t n = count * 4u;
    for (size_t i = 0; i < n; i++) {
        out_xyzw[i] = in_xyzw[i] * scale;
    }
}

void kn_vec4_lerp_batch_scalar(float *out_xyzw,
                               const float *a_xyzw,
                               const float *b_xyzw,
                               float t,
                               size_t count) {
    const size_t n = count * 4u;
    for (size_t i = 0; i < n; i++) {
        const float ai = a_xyzw[i];
        out_xyzw[i] = ai + (b_xyzw[i] - ai) * t;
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

uint32_t kn_bvh_ray_tri4_wasm_simd(const float orig[3],
                                   const float dir[3],
                                   float t_max,
                                   int double_sided,
                                   const float *tris,
                                   size_t tri_count,
                                   float *out_t,
                                   float *out_u,
                                   float *out_w,
                                   float out_normal[3],
                                   int *out_index) {
    if (tri_count == 0) return 0u;
    if (tri_count > 4) tri_count = 4;

    float v0x_a[4] = {0}, v0y_a[4] = {0}, v0z_a[4] = {0};
    float v1x_a[4] = {0}, v1y_a[4] = {0}, v1z_a[4] = {0};
    float v2x_a[4] = {0}, v2y_a[4] = {0}, v2z_a[4] = {0};
    for (size_t k = 0; k < tri_count; k++) {
        const float *v = tris + k * 9;
        v0x_a[k] = v[0]; v0y_a[k] = v[1]; v0z_a[k] = v[2];
        v1x_a[k] = v[3]; v1y_a[k] = v[4]; v1z_a[k] = v[5];
        v2x_a[k] = v[6]; v2y_a[k] = v[7]; v2z_a[k] = v[8];
    }

    const v128_t v0x = wasm_v128_load(v0x_a);
    const v128_t v0y = wasm_v128_load(v0y_a);
    const v128_t v0z = wasm_v128_load(v0z_a);
    const v128_t e1x = wasm_f32x4_sub(wasm_v128_load(v1x_a), v0x);
    const v128_t e1y = wasm_f32x4_sub(wasm_v128_load(v1y_a), v0y);
    const v128_t e1z = wasm_f32x4_sub(wasm_v128_load(v1z_a), v0z);
    const v128_t e2x = wasm_f32x4_sub(wasm_v128_load(v2x_a), v0x);
    const v128_t e2y = wasm_f32x4_sub(wasm_v128_load(v2y_a), v0y);
    const v128_t e2z = wasm_f32x4_sub(wasm_v128_load(v2z_a), v0z);

    const v128_t dx = wasm_v128_load32_splat(&dir[0]);
    const v128_t dy = wasm_v128_load32_splat(&dir[1]);
    const v128_t dz = wasm_v128_load32_splat(&dir[2]);

    const v128_t px = wasm_f32x4_sub(wasm_f32x4_mul(dy, e2z), wasm_f32x4_mul(dz, e2y));
    const v128_t py = wasm_f32x4_sub(wasm_f32x4_mul(dz, e2x), wasm_f32x4_mul(dx, e2z));
    const v128_t pz = wasm_f32x4_sub(wasm_f32x4_mul(dx, e2y), wasm_f32x4_mul(dy, e2x));

    const v128_t det = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(e1x, px), wasm_f32x4_mul(e1y, py)),
        wasm_f32x4_mul(e1z, pz));

    const v128_t veps = wasm_f32x4_splat(1e-7f);
    const v128_t det_chk = double_sided ? wasm_f32x4_abs(det) : det;
    uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_f32x4_ge(det_chk, veps));
    mask &= (1u << (unsigned)tri_count) - 1u;
    if (!mask) return 0u;

    const v128_t inv = wasm_f32x4_div(wasm_f32x4_splat(1.0f), det);
    const v128_t tvx = wasm_f32x4_sub(wasm_v128_load32_splat(&orig[0]), v0x);
    const v128_t tvy = wasm_f32x4_sub(wasm_v128_load32_splat(&orig[1]), v0y);
    const v128_t tvz = wasm_f32x4_sub(wasm_v128_load32_splat(&orig[2]), v0z);

    const v128_t u = wasm_f32x4_mul(
        wasm_f32x4_add(wasm_f32x4_add(wasm_f32x4_mul(tvx, px), wasm_f32x4_mul(tvy, py)),
                       wasm_f32x4_mul(tvz, pz)),
        inv);
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t vone = wasm_f32x4_splat(1.0f);
    mask &= (uint32_t)wasm_i32x4_bitmask(
        wasm_v128_and(wasm_f32x4_ge(u, vzero), wasm_f32x4_le(u, vone)));
    if (!mask) return 0u;

    const v128_t qx = wasm_f32x4_sub(wasm_f32x4_mul(tvy, e1z), wasm_f32x4_mul(tvz, e1y));
    const v128_t qy = wasm_f32x4_sub(wasm_f32x4_mul(tvz, e1x), wasm_f32x4_mul(tvx, e1z));
    const v128_t qz = wasm_f32x4_sub(wasm_f32x4_mul(tvx, e1y), wasm_f32x4_mul(tvy, e1x));

    const v128_t w = wasm_f32x4_mul(
        wasm_f32x4_add(wasm_f32x4_add(wasm_f32x4_mul(dx, qx), wasm_f32x4_mul(dy, qy)),
                       wasm_f32x4_mul(dz, qz)),
        inv);
    mask &= (uint32_t)wasm_i32x4_bitmask(
        wasm_v128_and(wasm_f32x4_ge(w, vzero), wasm_f32x4_le(wasm_f32x4_add(u, w), vone)));
    if (!mask) return 0u;

    const v128_t t = wasm_f32x4_mul(
        wasm_f32x4_add(wasm_f32x4_add(wasm_f32x4_mul(e2x, qx), wasm_f32x4_mul(e2y, qy)),
                       wasm_f32x4_mul(e2z, qz)),
        inv);
    mask &= (uint32_t)wasm_i32x4_bitmask(
        wasm_v128_and(wasm_f32x4_gt(t, veps), wasm_f32x4_lt(t, wasm_f32x4_splat(t_max))));
    if (!mask) return 0u;

    float t_a[4], u_a[4], w_a[4];
    wasm_v128_store(t_a, t);
    wasm_v128_store(u_a, u);
    wasm_v128_store(w_a, w);

    float best_t = t_max;
    int best_k = -1;
    for (int k = 0; k < 4; k++) {
        if ((mask & (1u << (unsigned)k)) && t_a[k] < best_t) {
            best_t = t_a[k];
            best_k = k;
        }
    }

    if (out_t) *out_t = best_t;
    if (out_u) *out_u = u_a[best_k];
    if (out_w) *out_w = w_a[best_k];
    if (out_index) *out_index = best_k;
    if (out_normal) {
        const float *v = tris + (size_t)best_k * 9;
        const float be1x = v[3] - v[0], be1y = v[4] - v[1], be1z = v[5] - v[2];
        const float be2x = v[6] - v[0], be2y = v[7] - v[1], be2z = v[8] - v[2];
        out_normal[0] = be1y * be2z - be1z * be2y;
        out_normal[1] = be1z * be2x - be1x * be2z;
        out_normal[2] = be1x * be2y - be1y * be2x;
    }
    return mask;
}

void kn_mat34_xform_pts4_wasm_simd(float out_xyz[12],
                                   const float mat34[12],
                                   const float in_xyz[12]) {
    const v128_t vx = wasm_f32x4_make(in_xyz[0], in_xyz[3], in_xyz[6], in_xyz[9]);
    const v128_t vy = wasm_f32x4_make(in_xyz[1], in_xyz[4], in_xyz[7], in_xyz[10]);
    const v128_t vz = wasm_f32x4_make(in_xyz[2], in_xyz[5], in_xyz[8], in_xyz[11]);

    const v128_t ox = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[0]), vx),
                       wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[1]), vy)),
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[2]), vz),
                       wasm_v128_load32_splat(&mat34[3])));
    const v128_t oy = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[4]), vx),
                       wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[5]), vy)),
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[6]), vz),
                       wasm_v128_load32_splat(&mat34[7])));
    const v128_t oz = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[8]), vx),
                       wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[9]), vy)),
        wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load32_splat(&mat34[10]), vz),
                       wasm_v128_load32_splat(&mat34[11])));

    out_xyz[0]  = wasm_f32x4_extract_lane(ox, 0);
    out_xyz[1]  = wasm_f32x4_extract_lane(oy, 0);
    out_xyz[2]  = wasm_f32x4_extract_lane(oz, 0);
    out_xyz[3]  = wasm_f32x4_extract_lane(ox, 1);
    out_xyz[4]  = wasm_f32x4_extract_lane(oy, 1);
    out_xyz[5]  = wasm_f32x4_extract_lane(oz, 1);
    out_xyz[6]  = wasm_f32x4_extract_lane(ox, 2);
    out_xyz[7]  = wasm_f32x4_extract_lane(oy, 2);
    out_xyz[8]  = wasm_f32x4_extract_lane(oz, 2);
    out_xyz[9]  = wasm_f32x4_extract_lane(ox, 3);
    out_xyz[10] = wasm_f32x4_extract_lane(oy, 3);
    out_xyz[11] = wasm_f32x4_extract_lane(oz, 3);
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

void kn_pcm_gain_pan_s16_wasm_simd(int16_t *out_lr,
                                   const int16_t *in_lr,
                                   size_t frame_count,
                                   float gain,
                                   float pan,
                                   int mix_add) {
    if (frame_count == 0) return;
    float p = pan > -1.0f ? pan : -1.0f;
    p = p < 1.0f ? p : 1.0f;
    const float gl = gain * (p > 0.0f ? (1.0f - p) : 1.0f);
    const float gr = gain * (p < 0.0f ? (1.0f + p) : 1.0f);
    const v128_t vg = wasm_f32x4_make(gl, gr, gl, gr);
    const v128_t vmin = wasm_f32x4_splat(-32768.0f);
    const v128_t vmax = wasm_f32x4_splat(32767.0f);

    size_t i = 0;
    for (; i + 4 <= frame_count; i += 4) {
        const size_t idx = i * 2;
        const v128_t vi = wasm_v128_load(in_lr + idx);
        v128_t lo = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_low_i16x8(vi)), vg);
        v128_t hi = wasm_f32x4_mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_high_i16x8(vi)), vg);
        if (mix_add) {
            const v128_t vo = wasm_v128_load(out_lr + idx);
            lo = wasm_f32x4_add(lo, wasm_f32x4_convert_i32x4(wasm_i32x4_extend_low_i16x8(vo)));
            hi = wasm_f32x4_add(hi, wasm_f32x4_convert_i32x4(wasm_i32x4_extend_high_i16x8(vo)));
        }
        lo = wasm_f32x4_pmin(vmax, wasm_f32x4_pmax(vmin, lo));
        hi = wasm_f32x4_pmin(vmax, wasm_f32x4_pmax(vmin, hi));
        const v128_t ilo = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(lo));
        const v128_t ihi = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(hi));
        wasm_v128_store(out_lr + idx, wasm_i16x8_narrow_i32x4(ilo, ihi));
    }
    for (; i < frame_count; i++) {
        const size_t idx = i * 2;
        float l = (float)in_lr[idx + 0] * gl;
        float r = (float)in_lr[idx + 1] * gr;
        if (mix_add) {
            l += (float)out_lr[idx + 0];
            r += (float)out_lr[idx + 1];
        }
        l = l > -32768.0f ? l : -32768.0f;
        l = l < 32767.0f ? l : 32767.0f;
        r = r > -32768.0f ? r : -32768.0f;
        r = r < 32767.0f ? r : 32767.0f;
        out_lr[idx + 0] = (int16_t)rintf(l);
        out_lr[idx + 1] = (int16_t)rintf(r);
    }
}

void kn_rgba_premul_tonemap_wasm_simd(uint8_t *out_rgba,
                                      const uint8_t *in_rgba,
                                      size_t pixel_count,
                                      float gain,
                                      int mode) {
    if (pixel_count == 0) return;
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t v255 = wasm_f32x4_splat(255.0f);
    const v128_t vone = wasm_f32x4_splat(1.0f);
    const v128_t vgain = wasm_f32x4_splat(gain);
    const v128_t vinv = wasm_f32x4_splat((1.0f / 255.0f) * gain);
    const v128_t vnum = wasm_f32x4_splat(255.0f * gain);
    const v128_t va_mask = wasm_i32x4_make(0, 0, 0, -1);

    size_t i = 0;
    for (; i + 4 <= pixel_count; i += 4) {
        const v128_t px = wasm_v128_load(in_rgba + i * 4);
        const v128_t wlo = wasm_u16x8_extend_low_u8x16(px);
        const v128_t whi = wasm_u16x8_extend_high_u8x16(px);
        v128_t p0 = wasm_f32x4_convert_u32x4(wasm_u32x4_extend_low_u16x8(wlo));
        v128_t p1 = wasm_f32x4_convert_u32x4(wasm_u32x4_extend_high_u16x8(wlo));
        v128_t p2 = wasm_f32x4_convert_u32x4(wasm_u32x4_extend_low_u16x8(whi));
        v128_t p3 = wasm_f32x4_convert_u32x4(wasm_u32x4_extend_high_u16x8(whi));
        v128_t o0, o1, o2, o3;
        if (mode == KN_RGBA_MODE_PREMUL) {
            const v128_t a0 = wasm_f32x4_mul(wasm_i32x4_shuffle(p0, p0, 3, 3, 3, 3), vinv);
            const v128_t a1 = wasm_f32x4_mul(wasm_i32x4_shuffle(p1, p1, 3, 3, 3, 3), vinv);
            const v128_t a2 = wasm_f32x4_mul(wasm_i32x4_shuffle(p2, p2, 3, 3, 3, 3), vinv);
            const v128_t a3 = wasm_f32x4_mul(wasm_i32x4_shuffle(p3, p3, 3, 3, 3, 3), vinv);
            o0 = wasm_f32x4_mul(p0, a0);
            o1 = wasm_f32x4_mul(p1, a1);
            o2 = wasm_f32x4_mul(p2, a2);
            o3 = wasm_f32x4_mul(p3, a3);
        } else if (mode == KN_RGBA_MODE_UNPREMUL) {
            const v128_t a0 = wasm_i32x4_shuffle(p0, p0, 3, 3, 3, 3);
            const v128_t a1 = wasm_i32x4_shuffle(p1, p1, 3, 3, 3, 3);
            const v128_t a2 = wasm_i32x4_shuffle(p2, p2, 3, 3, 3, 3);
            const v128_t a3 = wasm_i32x4_shuffle(p3, p3, 3, 3, 3, 3);
            const v128_t m0 = wasm_f32x4_gt(a0, vzero);
            const v128_t m1 = wasm_f32x4_gt(a1, vzero);
            const v128_t m2 = wasm_f32x4_gt(a2, vzero);
            const v128_t m3 = wasm_f32x4_gt(a3, vzero);
            o0 = wasm_f32x4_mul(p0, wasm_v128_and(m0, wasm_f32x4_div(vnum, wasm_v128_bitselect(a0, vone, m0))));
            o1 = wasm_f32x4_mul(p1, wasm_v128_and(m1, wasm_f32x4_div(vnum, wasm_v128_bitselect(a1, vone, m1))));
            o2 = wasm_f32x4_mul(p2, wasm_v128_and(m2, wasm_f32x4_div(vnum, wasm_v128_bitselect(a2, vone, m2))));
            o3 = wasm_f32x4_mul(p3, wasm_v128_and(m3, wasm_f32x4_div(vnum, wasm_v128_bitselect(a3, vone, m3))));
        } else {
            o0 = wasm_f32x4_mul(p0, vgain);
            o1 = wasm_f32x4_mul(p1, vgain);
            o2 = wasm_f32x4_mul(p2, vgain);
            o3 = wasm_f32x4_mul(p3, vgain);
        }
        o0 = wasm_v128_bitselect(p0, o0, va_mask);
        o1 = wasm_v128_bitselect(p1, o1, va_mask);
        o2 = wasm_v128_bitselect(p2, o2, va_mask);
        o3 = wasm_v128_bitselect(p3, o3, va_mask);
        o0 = wasm_f32x4_pmin(v255, wasm_f32x4_pmax(vzero, o0));
        o1 = wasm_f32x4_pmin(v255, wasm_f32x4_pmax(vzero, o1));
        o2 = wasm_f32x4_pmin(v255, wasm_f32x4_pmax(vzero, o2));
        o3 = wasm_f32x4_pmin(v255, wasm_f32x4_pmax(vzero, o3));
        const v128_t i0 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(o0));
        const v128_t i1 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(o1));
        const v128_t i2 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(o2));
        const v128_t i3 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_nearest(o3));
        const v128_t lo16 = wasm_i16x8_narrow_i32x4(i0, i1);
        const v128_t hi16 = wasm_i16x8_narrow_i32x4(i2, i3);
        wasm_v128_store(out_rgba + i * 4, wasm_u8x16_narrow_i16x8(lo16, hi16));
    }
    for (; i < pixel_count; i++) {
        const size_t idx = i * 4;
        const float r = (float)in_rgba[idx + 0];
        const float g = (float)in_rgba[idx + 1];
        const float b = (float)in_rgba[idx + 2];
        const uint8_t a_u8 = in_rgba[idx + 3];
        float scale;
        if (mode == KN_RGBA_MODE_PREMUL) {
            scale = (float)a_u8 * ((1.0f / 255.0f) * gain);
        } else if (mode == KN_RGBA_MODE_UNPREMUL) {
            scale = (a_u8 > 0) ? ((255.0f * gain) / (float)a_u8) : 0.0f;
        } else {
            scale = gain;
        }
        float ro = r * scale;
        float go = g * scale;
        float bo = b * scale;
        ro = ro > 0.0f ? ro : 0.0f; ro = ro < 255.0f ? ro : 255.0f;
        go = go > 0.0f ? go : 0.0f; go = go < 255.0f ? go : 255.0f;
        bo = bo > 0.0f ? bo : 0.0f; bo = bo < 255.0f ? bo : 255.0f;
        out_rgba[idx + 0] = (uint8_t)rintf(ro);
        out_rgba[idx + 1] = (uint8_t)rintf(go);
        out_rgba[idx + 2] = (uint8_t)rintf(bo);
        out_rgba[idx + 3] = a_u8;
    }
}

void kn_rgba_box_downsample2x_wasm_simd(uint8_t *out_rgba,
                                        size_t out_stride_bytes,
                                        const uint8_t *in_rgba,
                                        size_t in_stride_bytes,
                                        size_t in_width,
                                        size_t in_height) {
    const size_t ow = in_width >> 1;
    const size_t oh = in_height >> 1;
    if (ow == 0 || oh == 0) return;
    const v128_t vtwo = wasm_i16x8_splat(2);
    for (size_t y = 0; y < oh; y++) {
        uint8_t *dst = out_rgba + y * out_stride_bytes;
        const uint8_t *r0 = in_rgba + (y * 2) * in_stride_bytes;
        const uint8_t *r1 = r0 + in_stride_bytes;
        size_t x = 0;
        for (; x + 4 <= ow; x += 4) {
            const size_t sx = x * 8;
            const v128_t r0a = wasm_v128_load(r0 + sx);
            const v128_t r0b = wasm_v128_load(r0 + sx + 16);
            const v128_t r1a = wasm_v128_load(r1 + sx);
            const v128_t r1b = wasm_v128_load(r1 + sx + 16);
            const v128_t v0_lo = wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(r0a), wasm_u16x8_extend_low_u8x16(r1a));
            const v128_t v0_hi = wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(r0a), wasm_u16x8_extend_high_u8x16(r1a));
            const v128_t v1_lo = wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(r0b), wasm_u16x8_extend_low_u8x16(r1b));
            const v128_t v1_hi = wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(r0b), wasm_u16x8_extend_high_u8x16(r1b));
            const v128_t o01 = wasm_u16x8_shr(wasm_i16x8_add(
                wasm_i16x8_add(wasm_i64x2_shuffle(v0_lo, v0_hi, 0, 2),
                               wasm_i64x2_shuffle(v0_lo, v0_hi, 1, 3)), vtwo), 2);
            const v128_t o23 = wasm_u16x8_shr(wasm_i16x8_add(
                wasm_i16x8_add(wasm_i64x2_shuffle(v1_lo, v1_hi, 0, 2),
                               wasm_i64x2_shuffle(v1_lo, v1_hi, 1, 3)), vtwo), 2);
            wasm_v128_store(dst + x * 4, wasm_u8x16_narrow_i16x8(o01, o23));
        }
        for (; x < ow; x++) {
            const size_t sx = x * 8;
            const size_t dx = x * 4;
            for (size_t c = 0; c < 4; c++) {
                const uint32_t sum = (uint32_t)r0[sx + c] + (uint32_t)r0[sx + 4 + c] +
                                     (uint32_t)r1[sx + c] + (uint32_t)r1[sx + 4 + c] + 2u;
                dst[dx + c] = (uint8_t)(sum >> 2);
            }
        }
    }
}

void kn_rgba_flip_y_wasm_simd(uint8_t *out_rgba,
                              const uint8_t *in_rgba,
                              size_t width,
                              size_t height) {
    if (width == 0 || height == 0) return;
    const size_t row_bytes = width * 4u;
    if (out_rgba == in_rgba) {
        if (height < 2) return;
        const size_t pairs = height >> 1;
        uint8_t *top = out_rgba;
        uint8_t *bot = out_rgba + (height - 1u) * row_bytes;
        for (size_t y = 0; y < pairs; y++) {
            size_t i = 0;
            for (; i + 32 <= row_bytes; i += 32) {
                const v128_t a0 = wasm_v128_load(top + i);
                const v128_t a1 = wasm_v128_load(top + i + 16);
                const v128_t b0 = wasm_v128_load(bot + i);
                const v128_t b1 = wasm_v128_load(bot + i + 16);
                wasm_v128_store(top + i, b0);
                wasm_v128_store(top + i + 16, b1);
                wasm_v128_store(bot + i, a0);
                wasm_v128_store(bot + i + 16, a1);
            }
            for (; i + 16 <= row_bytes; i += 16) {
                const v128_t a0 = wasm_v128_load(top + i);
                const v128_t b0 = wasm_v128_load(bot + i);
                wasm_v128_store(top + i, b0);
                wasm_v128_store(bot + i, a0);
            }
            for (; i < row_bytes; i += 4) {
                uint32_t ta, tb;
                memcpy(&ta, top + i, 4);
                memcpy(&tb, bot + i, 4);
                memcpy(top + i, &tb, 4);
                memcpy(bot + i, &ta, 4);
            }
            top += row_bytes;
            bot -= row_bytes;
        }
    } else {
        uint8_t *dst = out_rgba;
        const uint8_t *src = in_rgba + (height - 1u) * row_bytes;
        for (size_t y = 0; y < height; y++) {
            size_t i = 0;
            for (; i + 32 <= row_bytes; i += 32) {
                const v128_t v0 = wasm_v128_load(src + i);
                const v128_t v1 = wasm_v128_load(src + i + 16);
                wasm_v128_store(dst + i, v0);
                wasm_v128_store(dst + i + 16, v1);
            }
            for (; i + 16 <= row_bytes; i += 16) {
                wasm_v128_store(dst + i, wasm_v128_load(src + i));
            }
            for (; i < row_bytes; i += 4) {
                uint32_t v;
                memcpy(&v, src + i, 4);
                memcpy(dst + i, &v, 4);
            }
            dst += row_bytes;
            src -= row_bytes;
        }
    }
}

void kn_aabb_bounds_pts_wasm_simd(float out_min[3],
                                  float out_max[3],
                                  const float *pts,
                                  size_t stride_bytes,
                                  size_t count) {
    const v128_t init_min = wasm_f32x4_splat(FLT_MAX);
    const v128_t init_max = wasm_f32x4_splat(-FLT_MAX);
    v128_t vmin = init_min;
    v128_t vmax = init_max;
    const uint8_t *ptr = (const uint8_t *)pts;
    size_t i = 0;

    if (stride_bytes == 12u && count >= 4u) {
        /* 4 tightly packed vec3 points = 48 bytes = 3 exact v128 loads. */
        v128_t mn0 = init_min, mn1 = init_min, mn2 = init_min;
        v128_t mx0 = init_max, mx1 = init_max, mx2 = init_max;
        for (; i + 4u <= count; i += 4u) {
            const float *p = (const float *)(ptr + i * 12u);
            const v128_t v0 = wasm_v128_load(p + 0); /* x0 y0 z0 x1 */
            const v128_t v1 = wasm_v128_load(p + 4); /* y1 z1 x2 y2 */
            const v128_t v2 = wasm_v128_load(p + 8); /* z2 x3 y3 z3 */
            mn0 = wasm_f32x4_pmin(mn0, v0);
            mn1 = wasm_f32x4_pmin(mn1, v1);
            mn2 = wasm_f32x4_pmin(mn2, v2);
            mx0 = wasm_f32x4_pmax(mx0, v0);
            mx1 = wasm_f32x4_pmax(mx1, v1);
            mx2 = wasm_f32x4_pmax(mx2, v2);
        }
        /* Fold lane 3 into lane 0 for each phase, then align to [x, y, z, ?]. */
        mn0 = wasm_f32x4_replace_lane(mn0, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmin(mn0, wasm_i32x4_shuffle(mn0, mn0, 3, 3, 3, 3)), 0));
        mn1 = wasm_f32x4_replace_lane(mn1, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmin(mn1, wasm_i32x4_shuffle(mn1, mn1, 3, 3, 3, 3)), 0));
        mn2 = wasm_f32x4_replace_lane(mn2, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmin(mn2, wasm_i32x4_shuffle(mn2, mn2, 3, 3, 3, 3)), 0));
        vmin = wasm_f32x4_pmin(
            wasm_f32x4_pmin(mn0, wasm_i32x4_shuffle(mn1, mn1, 2, 0, 1, 0)),
            wasm_i32x4_shuffle(mn2, mn2, 1, 2, 0, 0));

        mx0 = wasm_f32x4_replace_lane(mx0, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmax(mx0, wasm_i32x4_shuffle(mx0, mx0, 3, 3, 3, 3)), 0));
        mx1 = wasm_f32x4_replace_lane(mx1, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmax(mx1, wasm_i32x4_shuffle(mx1, mx1, 3, 3, 3, 3)), 0));
        mx2 = wasm_f32x4_replace_lane(mx2, 0, wasm_f32x4_extract_lane(
            wasm_f32x4_pmax(mx2, wasm_i32x4_shuffle(mx2, mx2, 3, 3, 3, 3)), 0));
        vmax = wasm_f32x4_pmax(
            wasm_f32x4_pmax(mx0, wasm_i32x4_shuffle(mx1, mx1, 2, 0, 1, 0)),
            wasm_i32x4_shuffle(mx2, mx2, 1, 2, 0, 0));
    }

    for (; i < count; i++) {
        const float *p = (const float *)(ptr + i * stride_bytes);
        const v128_t v = wasm_f32x4_make(p[0], p[1], p[2], 0.0f);
        vmin = wasm_f32x4_pmin(vmin, v);
        vmax = wasm_f32x4_pmax(vmax, v);
    }

    out_min[0] = wasm_f32x4_extract_lane(vmin, 0);
    out_min[1] = wasm_f32x4_extract_lane(vmin, 1);
    out_min[2] = wasm_f32x4_extract_lane(vmin, 2);
    out_max[0] = wasm_f32x4_extract_lane(vmax, 0);
    out_max[1] = wasm_f32x4_extract_lane(vmax, 1);
    out_max[2] = wasm_f32x4_extract_lane(vmax, 2);
}

void kn_vec3_normalize_batch_wasm_simd(float *out_xyz,
                                       const float *in_xyz,
                                       size_t count) {
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t vone = wasm_f32x4_splat(1.0f);
    size_t i = 0;

    for (; i + 4u <= count; i += 4u) {
        const float *ip = in_xyz + i * 3u;
        const v128_t a = wasm_v128_load(ip + 0); /* x0 y0 z0 x1 */
        const v128_t b = wasm_v128_load(ip + 4); /* y1 z1 x2 y2 */
        const v128_t c = wasm_v128_load(ip + 8); /* z2 x3 y3 z3 */

        const v128_t bx_x = wasm_v128_bitselect(b, a, wasm_i32x4_const(0, 0, -1, 0));
        v128_t vx = wasm_v128_bitselect(c, bx_x, wasm_i32x4_const(0, -1, 0, 0));
        vx = wasm_i32x4_shuffle(vx, vx, 0, 3, 2, 1);

        const v128_t ay_y = wasm_v128_bitselect(a, b, wasm_i32x4_const(0, -1, 0, 0));
        v128_t vy = wasm_v128_bitselect(c, ay_y, wasm_i32x4_const(0, 0, -1, 0));
        vy = wasm_i32x4_shuffle(vy, vy, 1, 0, 3, 2);

        const v128_t bz_z = wasm_v128_bitselect(b, c, wasm_i32x4_const(0, -1, 0, 0));
        v128_t vz = wasm_v128_bitselect(a, bz_z, wasm_i32x4_const(0, 0, -1, 0));
        vz = wasm_i32x4_shuffle(vz, vz, 2, 1, 0, 3);

        const v128_t len2 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vx, vx), wasm_f32x4_mul(vy, vy)),
            wasm_f32x4_mul(vz, vz));
        const v128_t len = wasm_f32x4_sqrt(len2);
        const v128_t mask = wasm_f32x4_gt(len, vzero);
        const v128_t safe_len = wasm_v128_bitselect(len, vone, mask);
        const v128_t inv = wasm_f32x4_div(vone, safe_len);
        const v128_t scale = wasm_v128_bitselect(inv, vone, mask);

        vx = wasm_i32x4_shuffle(wasm_f32x4_mul(vx, scale), wasm_f32x4_mul(vx, scale), 0, 3, 2, 1);
        vy = wasm_i32x4_shuffle(wasm_f32x4_mul(vy, scale), wasm_f32x4_mul(vy, scale), 1, 0, 3, 2);
        vz = wasm_i32x4_shuffle(wasm_f32x4_mul(vz, scale), wasm_f32x4_mul(vz, scale), 2, 1, 0, 3);

        const v128_t oa = wasm_v128_bitselect(
            vz, wasm_v128_bitselect(vy, vx, wasm_i32x4_const(0, -1, 0, 0)),
            wasm_i32x4_const(0, 0, -1, 0));
        const v128_t ob = wasm_v128_bitselect(
            vx, wasm_v128_bitselect(vz, vy, wasm_i32x4_const(0, -1, 0, 0)),
            wasm_i32x4_const(0, 0, -1, 0));
        const v128_t oc = wasm_v128_bitselect(
            vy, wasm_v128_bitselect(vx, vz, wasm_i32x4_const(0, -1, 0, 0)),
            wasm_i32x4_const(0, 0, -1, 0));

        float *op = out_xyz + i * 3u;
        wasm_v128_store(op + 0, oa);
        wasm_v128_store(op + 4, ob);
        wasm_v128_store(op + 8, oc);
    }

    for (; i < count; i++) {
        const float *ip = in_xyz + i * 3u;
        float *op = out_xyz + i * 3u;
        const float x = ip[0], y = ip[1], z = ip[2];
        const float len = sqrtf(x * x + y * y + z * z);
        if (len > 0.0f) {
            const float inv = 1.0f / len;
            op[0] = x * inv;
            op[1] = y * inv;
            op[2] = z * inv;
        } else {
            op[0] = x;
            op[1] = y;
            op[2] = z;
        }
    }
}

void kn_mat4_mul_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count,
                                 int broadcast_a) {
    v128_t ar0 = wasm_f32x4_splat(0.0f);
    v128_t ar1 = ar0, ar2 = ar0, ar3 = ar0;
    if (broadcast_a && count > 0u) {
        ar0 = wasm_v128_load(a + 0);
        ar1 = wasm_v128_load(a + 4);
        ar2 = wasm_v128_load(a + 8);
        ar3 = wasm_v128_load(a + 12);
    }
    for (size_t m = 0; m < count; m++) {
        if (!broadcast_a) {
            const float *ma = a + m * 16u;
            ar0 = wasm_v128_load(ma + 0);
            ar1 = wasm_v128_load(ma + 4);
            ar2 = wasm_v128_load(ma + 8);
            ar3 = wasm_v128_load(ma + 12);
        }
        const float *mb = b + m * 16u;
        const v128_t br0 = wasm_v128_load(mb + 0);
        const v128_t br1 = wasm_v128_load(mb + 4);
        const v128_t br2 = wasm_v128_load(mb + 8);
        const v128_t br3 = wasm_v128_load(mb + 12);

        const v128_t o0 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar0, ar0, 0, 0, 0, 0), br0),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar0, ar0, 1, 1, 1, 1), br1)),
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar0, ar0, 2, 2, 2, 2), br2),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar0, ar0, 3, 3, 3, 3), br3)));
        const v128_t o1 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar1, ar1, 0, 0, 0, 0), br0),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar1, ar1, 1, 1, 1, 1), br1)),
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar1, ar1, 2, 2, 2, 2), br2),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar1, ar1, 3, 3, 3, 3), br3)));
        const v128_t o2 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar2, ar2, 0, 0, 0, 0), br0),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar2, ar2, 1, 1, 1, 1), br1)),
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar2, ar2, 2, 2, 2, 2), br2),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar2, ar2, 3, 3, 3, 3), br3)));
        const v128_t o3 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar3, ar3, 0, 0, 0, 0), br0),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar3, ar3, 1, 1, 1, 1), br1)),
            wasm_f32x4_add(wasm_f32x4_mul(wasm_i32x4_shuffle(ar3, ar3, 2, 2, 2, 2), br2),
                           wasm_f32x4_mul(wasm_i32x4_shuffle(ar3, ar3, 3, 3, 3, 3), br3)));

        float *mo = out + m * 16u;
        wasm_v128_store(mo + 0, o0);
        wasm_v128_store(mo + 4, o1);
        wasm_v128_store(mo + 8, o2);
        wasm_v128_store(mo + 12, o3);
    }
}

void kn_vec3_cross_batch_wasm_simd(float *out_xyz,
                                   const float *a_xyz,
                                   const float *b_xyz,
                                   size_t count) {
    const v128_t mask_x = wasm_i32x4_const(0, 0, -1, 0);
    const v128_t mask_y = wasm_i32x4_const(0, -1, 0, 0);
    size_t i = 0;

    for (; i + 4u <= count; i += 4u) {
        const float *ap = a_xyz + i * 3u;
        const v128_t a0 = wasm_v128_load(ap + 0);
        const v128_t a1 = wasm_v128_load(ap + 4);
        const v128_t a2 = wasm_v128_load(ap + 8);

        v128_t ax = wasm_v128_bitselect(a2, wasm_v128_bitselect(a1, a0, mask_x), mask_y);
        ax = wasm_i32x4_shuffle(ax, ax, 0, 3, 2, 1);
        v128_t ay = wasm_v128_bitselect(a2, wasm_v128_bitselect(a0, a1, mask_y), mask_x);
        ay = wasm_i32x4_shuffle(ay, ay, 1, 0, 3, 2);
        v128_t az = wasm_v128_bitselect(a0, wasm_v128_bitselect(a1, a2, mask_y), mask_x);
        az = wasm_i32x4_shuffle(az, az, 2, 1, 0, 3);

        const float *bp = b_xyz + i * 3u;
        const v128_t b0 = wasm_v128_load(bp + 0);
        const v128_t b1 = wasm_v128_load(bp + 4);
        const v128_t b2 = wasm_v128_load(bp + 8);

        v128_t bx = wasm_v128_bitselect(b2, wasm_v128_bitselect(b1, b0, mask_x), mask_y);
        bx = wasm_i32x4_shuffle(bx, bx, 0, 3, 2, 1);
        v128_t by = wasm_v128_bitselect(b2, wasm_v128_bitselect(b0, b1, mask_y), mask_x);
        by = wasm_i32x4_shuffle(by, by, 1, 0, 3, 2);
        v128_t bz = wasm_v128_bitselect(b0, wasm_v128_bitselect(b1, b2, mask_y), mask_x);
        bz = wasm_i32x4_shuffle(bz, bz, 2, 1, 0, 3);

        v128_t cx = wasm_f32x4_sub(wasm_f32x4_mul(ay, bz), wasm_f32x4_mul(az, by));
        v128_t cy = wasm_f32x4_sub(wasm_f32x4_mul(az, bx), wasm_f32x4_mul(ax, bz));
        v128_t cz = wasm_f32x4_sub(wasm_f32x4_mul(ax, by), wasm_f32x4_mul(ay, bx));

        cx = wasm_i32x4_shuffle(cx, cx, 0, 3, 2, 1);
        cy = wasm_i32x4_shuffle(cy, cy, 1, 0, 3, 2);
        cz = wasm_i32x4_shuffle(cz, cz, 2, 1, 0, 3);

        const v128_t oa = wasm_v128_bitselect(cz, wasm_v128_bitselect(cy, cx, mask_y), mask_x);
        const v128_t ob = wasm_v128_bitselect(cx, wasm_v128_bitselect(cz, cy, mask_y), mask_x);
        const v128_t oc = wasm_v128_bitselect(cy, wasm_v128_bitselect(cx, cz, mask_y), mask_x);

        float *op = out_xyz + i * 3u;
        wasm_v128_store(op + 0, oa);
        wasm_v128_store(op + 4, ob);
        wasm_v128_store(op + 8, oc);
    }

    for (; i < count; i++) {
        const float ax = a_xyz[i * 3u + 0];
        const float ay = a_xyz[i * 3u + 1];
        const float az = a_xyz[i * 3u + 2];
        const float bx = b_xyz[i * 3u + 0];
        const float by = b_xyz[i * 3u + 1];
        const float bz = b_xyz[i * 3u + 2];
        out_xyz[i * 3u + 0] = ay * bz - az * by;
        out_xyz[i * 3u + 1] = az * bx - ax * bz;
        out_xyz[i * 3u + 2] = ax * by - ay * bx;
    }
}

void kn_mat4_transpose4_wasm_simd(float out[64],
                                  const float in[64]) {
    v128_t res[16];
    for (int m = 0; m < 4; m++) {
        const float *src = in + m * 16;
        const v128_t r0 = wasm_v128_load(src + 0);
        const v128_t r1 = wasm_v128_load(src + 4);
        const v128_t r2 = wasm_v128_load(src + 8);
        const v128_t r3 = wasm_v128_load(src + 12);
        const v128_t t0 = wasm_i32x4_shuffle(r0, r1, 0, 4, 1, 5);
        const v128_t t1 = wasm_i32x4_shuffle(r0, r1, 2, 6, 3, 7);
        const v128_t t2 = wasm_i32x4_shuffle(r2, r3, 0, 4, 1, 5);
        const v128_t t3 = wasm_i32x4_shuffle(r2, r3, 2, 6, 3, 7);
        res[m * 4 + 0] = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
        res[m * 4 + 1] = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
        res[m * 4 + 2] = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
        res[m * 4 + 3] = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);
    }
    for (int i = 0; i < 16; i++) {
        wasm_v128_store(out + i * 4, res[i]);
    }
}

void kn_mat4_trs_batch_wasm_simd(float *out_mats,
                                 const float *trans,
                                 const float *quats,
                                 const float *scales,
                                 size_t count) {
    const v128_t vone = wasm_f32x4_splat(1.0f);
    const v128_t vrow3 = wasm_f32x4_make(0.0f, 0.0f, 0.0f, 1.0f);
    const v128_t mask_x = wasm_i32x4_const(0, 0, -1, 0);
    const v128_t mask_y = wasm_i32x4_const(0, -1, 0, 0);
    size_t i = 0;

    for (; i + 4u <= count; i += 4u) {
        const float *qp = quats + i * 4u;
        const v128_t q0 = wasm_v128_load(qp + 0);
        const v128_t q1 = wasm_v128_load(qp + 4);
        const v128_t q2 = wasm_v128_load(qp + 8);
        const v128_t q3 = wasm_v128_load(qp + 12);

        const v128_t qt0 = wasm_i32x4_shuffle(q0, q1, 0, 4, 1, 5);
        const v128_t qt1 = wasm_i32x4_shuffle(q0, q1, 2, 6, 3, 7);
        const v128_t qt2 = wasm_i32x4_shuffle(q2, q3, 0, 4, 1, 5);
        const v128_t qt3 = wasm_i32x4_shuffle(q2, q3, 2, 6, 3, 7);
        const v128_t x = wasm_i32x4_shuffle(qt0, qt2, 0, 1, 4, 5);
        const v128_t y = wasm_i32x4_shuffle(qt0, qt2, 2, 3, 6, 7);
        const v128_t z = wasm_i32x4_shuffle(qt1, qt3, 0, 1, 4, 5);
        const v128_t w = wasm_i32x4_shuffle(qt1, qt3, 2, 3, 6, 7);

        const v128_t x2 = wasm_f32x4_add(x, x);
        const v128_t y2 = wasm_f32x4_add(y, y);
        const v128_t z2 = wasm_f32x4_add(z, z);

        const v128_t xx = wasm_f32x4_mul(x, x2);
        const v128_t xy = wasm_f32x4_mul(x, y2);
        const v128_t xz = wasm_f32x4_mul(x, z2);
        const v128_t yy = wasm_f32x4_mul(y, y2);
        const v128_t yz = wasm_f32x4_mul(y, z2);
        const v128_t zz = wasm_f32x4_mul(z, z2);
        const v128_t wx = wasm_f32x4_mul(w, x2);
        const v128_t wy = wasm_f32x4_mul(w, y2);
        const v128_t wz = wasm_f32x4_mul(w, z2);

        const float *sp = scales + i * 3u;
        const v128_t s0 = wasm_v128_load(sp + 0);
        const v128_t s1 = wasm_v128_load(sp + 4);
        const v128_t s2 = wasm_v128_load(sp + 8);
        v128_t sx = wasm_v128_bitselect(s2, wasm_v128_bitselect(s1, s0, mask_x), mask_y);
        sx = wasm_i32x4_shuffle(sx, sx, 0, 3, 2, 1);
        v128_t sy = wasm_v128_bitselect(s2, wasm_v128_bitselect(s0, s1, mask_y), mask_x);
        sy = wasm_i32x4_shuffle(sy, sy, 1, 0, 3, 2);
        v128_t sz = wasm_v128_bitselect(s0, wasm_v128_bitselect(s1, s2, mask_y), mask_x);
        sz = wasm_i32x4_shuffle(sz, sz, 2, 1, 0, 3);

        const float *tp = trans + i * 3u;
        const v128_t t0 = wasm_v128_load(tp + 0);
        const v128_t t1 = wasm_v128_load(tp + 4);
        const v128_t t2 = wasm_v128_load(tp + 8);
        v128_t tx = wasm_v128_bitselect(t2, wasm_v128_bitselect(t1, t0, mask_x), mask_y);
        tx = wasm_i32x4_shuffle(tx, tx, 0, 3, 2, 1);
        v128_t ty = wasm_v128_bitselect(t2, wasm_v128_bitselect(t0, t1, mask_y), mask_x);
        ty = wasm_i32x4_shuffle(ty, ty, 1, 0, 3, 2);
        v128_t tz = wasm_v128_bitselect(t0, wasm_v128_bitselect(t1, t2, mask_y), mask_x);
        tz = wasm_i32x4_shuffle(tz, tz, 2, 1, 0, 3);

        const v128_t m00 = wasm_f32x4_mul(wasm_f32x4_sub(vone, wasm_f32x4_add(yy, zz)), sx);
        const v128_t m01 = wasm_f32x4_mul(wasm_f32x4_sub(xy, wz), sy);
        const v128_t m02 = wasm_f32x4_mul(wasm_f32x4_add(xz, wy), sz);

        const v128_t m10 = wasm_f32x4_mul(wasm_f32x4_add(xy, wz), sx);
        const v128_t m11 = wasm_f32x4_mul(wasm_f32x4_sub(vone, wasm_f32x4_add(xx, zz)), sy);
        const v128_t m12 = wasm_f32x4_mul(wasm_f32x4_sub(yz, wx), sz);

        const v128_t m20 = wasm_f32x4_mul(wasm_f32x4_sub(xz, wy), sx);
        const v128_t m21 = wasm_f32x4_mul(wasm_f32x4_add(yz, wx), sy);
        const v128_t m22 = wasm_f32x4_mul(wasm_f32x4_sub(vone, wasm_f32x4_add(xx, yy)), sz);

        const v128_t r0a = wasm_i32x4_shuffle(m00, m01, 0, 4, 1, 5);
        const v128_t r0b = wasm_i32x4_shuffle(m00, m01, 2, 6, 3, 7);
        const v128_t r0c = wasm_i32x4_shuffle(m02, tx, 0, 4, 1, 5);
        const v128_t r0d = wasm_i32x4_shuffle(m02, tx, 2, 6, 3, 7);

        const v128_t r1a = wasm_i32x4_shuffle(m10, m11, 0, 4, 1, 5);
        const v128_t r1b = wasm_i32x4_shuffle(m10, m11, 2, 6, 3, 7);
        const v128_t r1c = wasm_i32x4_shuffle(m12, ty, 0, 4, 1, 5);
        const v128_t r1d = wasm_i32x4_shuffle(m12, ty, 2, 6, 3, 7);

        const v128_t r2a = wasm_i32x4_shuffle(m20, m21, 0, 4, 1, 5);
        const v128_t r2b = wasm_i32x4_shuffle(m20, m21, 2, 6, 3, 7);
        const v128_t r2c = wasm_i32x4_shuffle(m22, tz, 0, 4, 1, 5);
        const v128_t r2d = wasm_i32x4_shuffle(m22, tz, 2, 6, 3, 7);

        float *mo = out_mats + i * 16u;
        wasm_v128_store(mo + 0,  wasm_i32x4_shuffle(r0a, r0c, 0, 1, 4, 5));
        wasm_v128_store(mo + 4,  wasm_i32x4_shuffle(r1a, r1c, 0, 1, 4, 5));
        wasm_v128_store(mo + 8,  wasm_i32x4_shuffle(r2a, r2c, 0, 1, 4, 5));
        wasm_v128_store(mo + 12, vrow3);

        wasm_v128_store(mo + 16, wasm_i32x4_shuffle(r0a, r0c, 2, 3, 6, 7));
        wasm_v128_store(mo + 20, wasm_i32x4_shuffle(r1a, r1c, 2, 3, 6, 7));
        wasm_v128_store(mo + 24, wasm_i32x4_shuffle(r2a, r2c, 2, 3, 6, 7));
        wasm_v128_store(mo + 28, vrow3);

        wasm_v128_store(mo + 32, wasm_i32x4_shuffle(r0b, r0d, 0, 1, 4, 5));
        wasm_v128_store(mo + 36, wasm_i32x4_shuffle(r1b, r1d, 0, 1, 4, 5));
        wasm_v128_store(mo + 40, wasm_i32x4_shuffle(r2b, r2d, 0, 1, 4, 5));
        wasm_v128_store(mo + 44, vrow3);

        wasm_v128_store(mo + 48, wasm_i32x4_shuffle(r0b, r0d, 2, 3, 6, 7));
        wasm_v128_store(mo + 52, wasm_i32x4_shuffle(r1b, r1d, 2, 3, 6, 7));
        wasm_v128_store(mo + 56, wasm_i32x4_shuffle(r2b, r2d, 2, 3, 6, 7));
        wasm_v128_store(mo + 60, vrow3);
    }

    if (i < count) {
        kn_mat4_trs_batch_scalar(out_mats + i * 16u, trans + i * 3u,
                                 quats + i * 4u, scales + i * 3u, count - i);
    }
}

void kn_aabb_merge_batch_wasm_simd(float out_min[3],
                                   float out_max[3],
                                   const float *in_boxes,
                                   size_t stride_bytes,
                                   size_t count) {
    const v128_t init_min = wasm_f32x4_splat(FLT_MAX);
    const v128_t init_max = wasm_f32x4_splat(-FLT_MAX);
    v128_t vmin = init_min;
    v128_t vmax = init_max;
    const uint8_t *ptr = (const uint8_t *)in_boxes;
    size_t i = 0;

    if (stride_bytes == 24u && count >= 2u) {
        v128_t mn0 = init_min, mn1 = init_min, mn2 = init_min;
        v128_t mx0 = init_max, mx1 = init_max, mx2 = init_max;
        for (; i + 2u <= count; i += 2u) {
            const float *p = (const float *)(ptr + i * 24u);
            const v128_t v0 = wasm_v128_load(p + 0);
            const v128_t v1 = wasm_v128_load(p + 4);
            const v128_t v2 = wasm_v128_load(p + 8);
            mn0 = wasm_f32x4_pmin(mn0, v0);
            mn1 = wasm_f32x4_pmin(mn1, v1);
            mn2 = wasm_f32x4_pmin(mn2, v2);
            mx0 = wasm_f32x4_pmax(mx0, v0);
            mx1 = wasm_f32x4_pmax(mx1, v1);
            mx2 = wasm_f32x4_pmax(mx2, v2);
        }
        const v128_t mn_b1 = wasm_i32x4_shuffle(mn1, mn2, 2, 3, 4, 4);
        vmin = wasm_f32x4_pmin(mn0, mn_b1);
        const v128_t mx_b0 = wasm_i32x4_shuffle(mx0, mx1, 3, 4, 5, 5);
        const v128_t mx_b1 = wasm_i32x4_shuffle(mx2, mx2, 1, 2, 3, 3);
        vmax = wasm_f32x4_pmax(mx_b0, mx_b1);
    }

    for (; i < count; i++) {
        const float *b = (const float *)(ptr + i * stride_bytes);
        const v128_t vmn = wasm_f32x4_make(b[0], b[1], b[2], 0.0f);
        const v128_t vmx = wasm_f32x4_make(b[3], b[4], b[5], 0.0f);
        vmin = wasm_f32x4_pmin(vmin, vmn);
        vmax = wasm_f32x4_pmax(vmax, vmx);
    }

    out_min[0] = wasm_f32x4_extract_lane(vmin, 0);
    out_min[1] = wasm_f32x4_extract_lane(vmin, 1);
    out_min[2] = wasm_f32x4_extract_lane(vmin, 2);
    out_max[0] = wasm_f32x4_extract_lane(vmax, 0);
    out_max[1] = wasm_f32x4_extract_lane(vmax, 1);
    out_max[2] = wasm_f32x4_extract_lane(vmax, 2);
}

void kn_vec4_dot_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count,
                                 int broadcast_b) {
    if (count == 0) return;
    size_t i = 0;
    if (broadcast_b) {
        const v128_t bx = wasm_v128_load32_splat(b + 0);
        const v128_t by = wasm_v128_load32_splat(b + 1);
        const v128_t bz = wasm_v128_load32_splat(b + 2);
        const v128_t bw = wasm_v128_load32_splat(b + 3);
        for (; i + 4u <= count; i += 4u) {
            const float *ap = a + i * 4u;
            const v128_t a0 = wasm_v128_load(ap + 0);
            const v128_t a1 = wasm_v128_load(ap + 4);
            const v128_t a2 = wasm_v128_load(ap + 8);
            const v128_t a3 = wasm_v128_load(ap + 12);
            const v128_t t0 = wasm_i32x4_shuffle(a0, a1, 0, 4, 1, 5);
            const v128_t t1 = wasm_i32x4_shuffle(a0, a1, 2, 6, 3, 7);
            const v128_t t2 = wasm_i32x4_shuffle(a2, a3, 0, 4, 1, 5);
            const v128_t t3 = wasm_i32x4_shuffle(a2, a3, 2, 6, 3, 7);
            const v128_t ax = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
            const v128_t ay = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
            const v128_t az = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
            const v128_t aw = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);
            const v128_t s01 = wasm_f32x4_add(wasm_f32x4_mul(ax, bx), wasm_f32x4_mul(ay, by));
            const v128_t s23 = wasm_f32x4_add(wasm_f32x4_mul(az, bz), wasm_f32x4_mul(aw, bw));
            wasm_v128_store(out + i, wasm_f32x4_add(s01, s23));
        }
        if (i < count) {
            kn_vec4_dot_batch_scalar(out + i, a + i * 4u, b, count - i, 1);
        }
    } else {
        for (; i + 4u <= count; i += 4u) {
            const float *ap = a + i * 4u;
            const float *bp = b + i * 4u;
            const v128_t p0 = wasm_f32x4_mul(wasm_v128_load(ap + 0),  wasm_v128_load(bp + 0));
            const v128_t p1 = wasm_f32x4_mul(wasm_v128_load(ap + 4),  wasm_v128_load(bp + 4));
            const v128_t p2 = wasm_f32x4_mul(wasm_v128_load(ap + 8),  wasm_v128_load(bp + 8));
            const v128_t p3 = wasm_f32x4_mul(wasm_v128_load(ap + 12), wasm_v128_load(bp + 12));
            const v128_t t0 = wasm_i32x4_shuffle(p0, p1, 0, 4, 1, 5);
            const v128_t t1 = wasm_i32x4_shuffle(p0, p1, 2, 6, 3, 7);
            const v128_t t2 = wasm_i32x4_shuffle(p2, p3, 0, 4, 1, 5);
            const v128_t t3 = wasm_i32x4_shuffle(p2, p3, 2, 6, 3, 7);
            const v128_t sx = wasm_i32x4_shuffle(t0, t2, 0, 1, 4, 5);
            const v128_t sy = wasm_i32x4_shuffle(t0, t2, 2, 3, 6, 7);
            const v128_t sz = wasm_i32x4_shuffle(t1, t3, 0, 1, 4, 5);
            const v128_t sw = wasm_i32x4_shuffle(t1, t3, 2, 3, 6, 7);
            const v128_t s01 = wasm_f32x4_add(sx, sy);
            const v128_t s23 = wasm_f32x4_add(sz, sw);
            wasm_v128_store(out + i, wasm_f32x4_add(s01, s23));
        }
        if (i < count) {
            kn_vec4_dot_batch_scalar(out + i, a + i * 4u, b + i * 4u, count - i, 0);
        }
    }
}

void kn_vec3_scale_add_batch_wasm_simd(float *out_xyz,
                                       const float *a_xyz,
                                       const float *b_xyz,
                                       float s,
                                       size_t count) {
    const size_t n = count * 3u;
    const v128_t vs = wasm_f32x4_splat(s);
    size_t i = 0;
    for (; i + 8u <= n; i += 8u) {
        const v128_t a0 = wasm_v128_load(a_xyz + i + 0);
        const v128_t b0 = wasm_v128_load(b_xyz + i + 0);
        const v128_t a1 = wasm_v128_load(a_xyz + i + 4);
        const v128_t b1 = wasm_v128_load(b_xyz + i + 4);
        wasm_v128_store(out_xyz + i + 0, wasm_f32x4_add(a0, wasm_f32x4_mul(vs, b0)));
        wasm_v128_store(out_xyz + i + 4, wasm_f32x4_add(a1, wasm_f32x4_mul(vs, b1)));
    }
    for (; i + 4u <= n; i += 4u) {
        const v128_t va = wasm_v128_load(a_xyz + i);
        const v128_t vb = wasm_v128_load(b_xyz + i);
        wasm_v128_store(out_xyz + i, wasm_f32x4_add(va, wasm_f32x4_mul(vs, vb)));
    }
    for (; i < n; i++) {
        out_xyz[i] = a_xyz[i] + s * b_xyz[i];
    }
}

uint32_t kn_ray_sphere4_wasm_simd(const float orig[3],
                                  const float dir[3],
                                  float t_max,
                                  const float cx[4],
                                  const float cy[4],
                                  const float cz[4],
                                  const float r[4],
                                  float out_t[4]) {
    const v128_t vox = wasm_f32x4_splat(orig[0]);
    const v128_t voy = wasm_f32x4_splat(orig[1]);
    const v128_t voz = wasm_f32x4_splat(orig[2]);
    const v128_t vdx = wasm_f32x4_splat(dir[0]);
    const v128_t vdy = wasm_f32x4_splat(dir[1]);
    const v128_t vdz = wasm_f32x4_splat(dir[2]);
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t veps = wasm_f32x4_splat(1e-7f);
    const v128_t vtmax = wasm_f32x4_splat(t_max);
    const v128_t vfltmax = wasm_f32x4_splat(FLT_MAX);

    const v128_t va = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(vdx, vdx), wasm_f32x4_mul(vdy, vdy)),
        wasm_f32x4_mul(vdz, vdz));
    const v128_t vr = wasm_v128_load(r);
    const v128_t ocx = wasm_f32x4_sub(vox, wasm_v128_load(cx));
    const v128_t ocy = wasm_f32x4_sub(voy, wasm_v128_load(cy));
    const v128_t ocz = wasm_f32x4_sub(voz, wasm_v128_load(cz));

    const v128_t vb = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(ocx, vdx), wasm_f32x4_mul(ocy, vdy)),
        wasm_f32x4_mul(ocz, vdz));
    const v128_t vc = wasm_f32x4_sub(
        wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(ocx, ocx), wasm_f32x4_mul(ocy, ocy)),
            wasm_f32x4_mul(ocz, ocz)),
        wasm_f32x4_mul(vr, vr));
    const v128_t vdisc = wasm_f32x4_sub(wasm_f32x4_mul(vb, vb), wasm_f32x4_mul(va, vc));

    const v128_t valid_in = wasm_v128_and(
        wasm_v128_and(wasm_f32x4_gt(vr, vzero), wasm_f32x4_gt(va, vzero)),
        wasm_f32x4_ge(vdisc, vzero));

    const v128_t vsq = wasm_f32x4_sqrt(wasm_f32x4_max(vdisc, vzero));
    const v128_t vinv_a = wasm_f32x4_div(wasm_f32x4_splat(1.0f), va);
    const v128_t vnb = wasm_f32x4_neg(vb);
    const v128_t vt0 = wasm_f32x4_mul(wasm_f32x4_sub(vnb, vsq), vinv_a);
    const v128_t vt1 = wasm_f32x4_mul(wasm_f32x4_add(vnb, vsq), vinv_a);

    const v128_t m0 = wasm_v128_and(valid_in,
        wasm_v128_and(wasm_f32x4_gt(vt0, veps), wasm_f32x4_le(vt0, vtmax)));
    const v128_t m1 = wasm_v128_and(valid_in,
        wasm_v128_and(wasm_f32x4_gt(vt1, veps), wasm_f32x4_le(vt1, vtmax)));
    const v128_t hit = wasm_v128_or(m0, m1);

    if (out_t) {
        const v128_t t_pick = wasm_v128_bitselect(vt0, wasm_v128_bitselect(vt1, vfltmax, m1), m0);
        wasm_v128_store(out_t, t_pick);
    }
    return (uint32_t)wasm_i32x4_bitmask(hit);
}

static inline v128_t kn_div255_u16_wasm(v128_t x) {
    /* Exact (x + 127) / 255 for all x in [0, 65025] using uint16_t math. */
    const v128_t c128 = wasm_i16x8_splat(128);
    const v128_t t = wasm_i16x8_add(x, c128);
    return wasm_u16x8_shr(wasm_i16x8_add(t, wasm_u16x8_shr(t, 8)), 8);
}

void kn_rgba_blend_over_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vzero = wasm_i16x8_splat(0);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const uint8_t *sp = src_rgba + i * 4u;
        uint8_t *dp = dst_rgba + i * 4u;
        const v128_t s8 = wasm_v128_load(sp);
        const v128_t d8 = wasm_v128_load(dp);

        const v128_t s_lo = wasm_u16x8_extend_low_u8x16(s8);
        const v128_t s_hi = wasm_u16x8_extend_high_u8x16(s8);
        const v128_t d_lo = wasm_u16x8_extend_low_u8x16(d8);
        const v128_t d_hi = wasm_u16x8_extend_high_u8x16(d8);

        /* Broadcast alpha lane (3 and 7) across each pixel's 4 u16 lanes. */
        const v128_t sa_lo = wasm_i16x8_shuffle(s_lo, s_lo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t sa_hi = wasm_i16x8_shuffle(s_hi, s_hi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t inv_lo = wasm_i16x8_sub(v255, sa_lo);
        const v128_t inv_hi = wasm_i16x8_sub(v255, sa_hi);

        /* src_term = (src_rgb * sa + 127) / 255; alpha lane replaced by sa. */
        const v128_t sr_lo = kn_div255_u16_wasm(wasm_i16x8_mul(s_lo, sa_lo));
        const v128_t sr_hi = kn_div255_u16_wasm(wasm_i16x8_mul(s_hi, sa_hi));
        const v128_t dr_lo = kn_div255_u16_wasm(wasm_i16x8_mul(d_lo, inv_lo));
        const v128_t dr_hi = kn_div255_u16_wasm(wasm_i16x8_mul(d_hi, inv_hi));

        const v128_t a_mask = wasm_i16x8_make(0, 0, 0, -1, 0, 0, 0, -1);
        const v128_t st_lo = wasm_v128_bitselect(sa_lo, sr_lo, a_mask);
        const v128_t st_hi = wasm_v128_bitselect(sa_hi, sr_hi, a_mask);

        const v128_t out_lo = wasm_u16x8_min(wasm_i16x8_add(st_lo, dr_lo), v255);
        const v128_t out_hi = wasm_u16x8_min(wasm_i16x8_add(st_hi, dr_hi), v255);
        const v128_t packed = wasm_u8x16_narrow_i16x8(wasm_i16x8_max(out_lo, vzero),
                                                      wasm_i16x8_max(out_hi, vzero));
        wasm_v128_store(dp, packed);
    }
    if (i < pixel_count) {
        kn_rgba_blend_over_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i);
    }
}

void kn_rgba_blend_over_premul_wasm_simd(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) {
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vzero = wasm_i16x8_splat(0);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const uint8_t *sp = src_rgba + i * 4u;
        uint8_t *dp = dst_rgba + i * 4u;
        const v128_t s8 = wasm_v128_load(sp);
        const v128_t d8 = wasm_v128_load(dp);

        const v128_t s_lo = wasm_u16x8_extend_low_u8x16(s8);
        const v128_t s_hi = wasm_u16x8_extend_high_u8x16(s8);
        const v128_t d_lo = wasm_u16x8_extend_low_u8x16(d8);
        const v128_t d_hi = wasm_u16x8_extend_high_u8x16(d8);

        const v128_t sa_lo = wasm_i16x8_shuffle(s_lo, s_lo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t sa_hi = wasm_i16x8_shuffle(s_hi, s_hi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t nz_lo = wasm_i16x8_ne(sa_lo, vzero);
        const v128_t nz_hi = wasm_i16x8_ne(sa_hi, vzero);
        const v128_t inv_lo = wasm_i16x8_sub(v255, sa_lo);
        const v128_t inv_hi = wasm_i16x8_sub(v255, sa_hi);

        /* Zero src when sa == 0 so div255(dst * 255) preserves dst verbatim. */
        const v128_t sm_lo = wasm_v128_and(s_lo, nz_lo);
        const v128_t sm_hi = wasm_v128_and(s_hi, nz_hi);
        const v128_t dr_lo = kn_div255_u16_wasm(wasm_i16x8_mul(d_lo, inv_lo));
        const v128_t dr_hi = kn_div255_u16_wasm(wasm_i16x8_mul(d_hi, inv_hi));

        const v128_t out_lo = wasm_i16x8_add(sm_lo, dr_lo);
        const v128_t out_hi = wasm_i16x8_add(sm_hi, dr_hi);
        wasm_v128_store(dp, wasm_u8x16_narrow_i16x8(out_lo, out_hi));
    }
    if (i < pixel_count) {
        kn_rgba_blend_over_premul_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i);
    }
}

void kn_rgba_swizzle_bgra_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const v128_t v = wasm_v128_load(src_rgba + i * 4u);
        const v128_t s = wasm_i8x16_shuffle(v, v,
                                            2, 1, 0, 3,
                                            6, 5, 4, 7,
                                            10, 9, 8, 11,
                                            14, 13, 12, 15);
        wasm_v128_store(dst_rgba + i * 4u, s);
    }
    if (i < pixel_count) {
        kn_rgba_swizzle_bgra_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i);
    }
}

void kn_rgba_fill_u32_wasm_simd(uint8_t *dst_rgba,
                                uint32_t rgba_u32,
                                size_t pixel_count) {
    const v128_t v = wasm_i32x4_splat((int32_t)rgba_u32);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        wasm_v128_store(dst_rgba + i * 4u, v);
    }
    for (; i < pixel_count; i++) {
        memcpy(dst_rgba + i * 4u, &rgba_u32, 4u);
    }
}

void kn_rgba_unpremul_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count) {
    const v128_t vzero = wasm_i32x4_splat(0);
    const v128_t v1 = wasm_i32x4_splat(1);
    const v128_t v255 = wasm_i32x4_splat(255);
    const v128_t vone_f = wasm_f32x4_splat(1.0f);
    const v128_t veps_f = wasm_f32x4_splat(1.0f / 4096.0f);
    const v128_t v255_f = wasm_f32x4_splat(255.0f);
    const v128_t vamask = wasm_i32x4_splat((int32_t)0xff000000u);

    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const v128_t src = wasm_v128_load(src_rgba + i * 4u);
        const v128_t a = wasm_u32x4_shr(src, 24);
        const v128_t preserve = wasm_v128_or(
            wasm_v128_or(wasm_i32x4_eq(a, vzero), wasm_i32x4_eq(a, v255)),
            vamask);
        const v128_t half = wasm_u32x4_shr(a, 1);
        const v128_t a_safe = wasm_u32x4_max(a, v1);
        const v128_t inv = wasm_f32x4_div(vone_f, wasm_f32x4_convert_i32x4(a_safe));

        const v128_t u16_lo = wasm_u16x8_extend_low_u8x16(src);
        const v128_t u16_hi = wasm_u16x8_extend_high_u8x16(src);

        const v128_t p0 = wasm_u32x4_extend_low_u16x8(u16_lo);
        const v128_t p1 = wasm_u32x4_extend_high_u16x8(u16_lo);
        const v128_t p2 = wasm_u32x4_extend_low_u16x8(u16_hi);
        const v128_t p3 = wasm_u32x4_extend_high_u16x8(u16_hi);

        const v128_t n0 = wasm_i32x4_add(wasm_i32x4_sub(wasm_i32x4_shl(p0, 8), p0), wasm_i32x4_splat(wasm_i32x4_extract_lane(half, 0)));
        const v128_t n1 = wasm_i32x4_add(wasm_i32x4_sub(wasm_i32x4_shl(p1, 8), p1), wasm_i32x4_splat(wasm_i32x4_extract_lane(half, 1)));
        const v128_t n2 = wasm_i32x4_add(wasm_i32x4_sub(wasm_i32x4_shl(p2, 8), p2), wasm_i32x4_splat(wasm_i32x4_extract_lane(half, 2)));
        const v128_t n3 = wasm_i32x4_add(wasm_i32x4_sub(wasm_i32x4_shl(p3, 8), p3), wasm_i32x4_splat(wasm_i32x4_extract_lane(half, 3)));

        const v128_t q0 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_min(wasm_f32x4_add(wasm_f32x4_mul(wasm_f32x4_convert_i32x4(n0), wasm_f32x4_splat(wasm_f32x4_extract_lane(inv, 0))), veps_f), v255_f));
        const v128_t q1 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_min(wasm_f32x4_add(wasm_f32x4_mul(wasm_f32x4_convert_i32x4(n1), wasm_f32x4_splat(wasm_f32x4_extract_lane(inv, 1))), veps_f), v255_f));
        const v128_t q2 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_min(wasm_f32x4_add(wasm_f32x4_mul(wasm_f32x4_convert_i32x4(n2), wasm_f32x4_splat(wasm_f32x4_extract_lane(inv, 2))), veps_f), v255_f));
        const v128_t q3 = wasm_i32x4_trunc_sat_f32x4(wasm_f32x4_min(wasm_f32x4_add(wasm_f32x4_mul(wasm_f32x4_convert_i32x4(n3), wasm_f32x4_splat(wasm_f32x4_extract_lane(inv, 3))), veps_f), v255_f));

        const v128_t o_lo = wasm_u16x8_narrow_i32x4(q0, q1);
        const v128_t o_hi = wasm_u16x8_narrow_i32x4(q2, q3);
        const v128_t out = wasm_v128_bitselect(src, wasm_u8x16_narrow_i16x8(o_lo, o_hi), preserve);
        wasm_v128_store(dst_rgba + i * 4u, out);
    }
    if (i < pixel_count) {
        kn_rgba_unpremul_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i);
    }
}

void kn_rgba_bilinear_row_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t dst_width,
                                    size_t src_width,
                                    uint32_t u_start_q16,
                                    uint32_t u_step_q16) {
    if (dst_width == 0u || src_width == 0u) return;
    const size_t max_idx = src_width - 1u;
    const v128_t v256 = wasm_i16x8_splat(256);
    const v128_t v128 = wasm_i16x8_splat(128);
    uint64_t u = (uint64_t)u_start_q16;
    size_t x = 0;

    for (; x + 4u <= dst_width; x += 4u) {
        uint32_t p0[4], p1[4];
        uint16_t w[4];
        for (int k = 0; k < 4; k++, u += (uint64_t)u_step_q16) {
            size_t i0 = (size_t)(u >> 16);
            size_t i1 = i0 + 1u;
            if (i0 > max_idx) i0 = max_idx;
            if (i1 > max_idx) i1 = max_idx;
            w[k] = (uint16_t)(((u & 0xffffu) + 128u) >> 8);
            memcpy(&p0[k], src_rgba + i0 * 4u, 4u);
            memcpy(&p1[k], src_rgba + i1 * 4u, 4u);
        }
        const v128_t s0_8 = wasm_v128_load(p0);
        const v128_t s1_8 = wasm_v128_load(p1);
        const v128_t s0_lo = wasm_u16x8_extend_low_u8x16(s0_8);
        const v128_t s0_hi = wasm_u16x8_extend_high_u8x16(s0_8);
        const v128_t s1_lo = wasm_u16x8_extend_low_u8x16(s1_8);
        const v128_t s1_hi = wasm_u16x8_extend_high_u8x16(s1_8);

        const v128_t w_lo = wasm_i16x8_make((int16_t)w[0], (int16_t)w[0], (int16_t)w[0], (int16_t)w[0],
                                            (int16_t)w[1], (int16_t)w[1], (int16_t)w[1], (int16_t)w[1]);
        const v128_t w_hi = wasm_i16x8_make((int16_t)w[2], (int16_t)w[2], (int16_t)w[2], (int16_t)w[2],
                                            (int16_t)w[3], (int16_t)w[3], (int16_t)w[3], (int16_t)w[3]);
        const v128_t inv_lo = wasm_i16x8_sub(v256, w_lo);
        const v128_t inv_hi = wasm_i16x8_sub(v256, w_hi);

        const v128_t r_lo = wasm_u16x8_shr(
            wasm_i16x8_add(wasm_i16x8_add(wasm_i16x8_mul(s0_lo, inv_lo), wasm_i16x8_mul(s1_lo, w_lo)), v128), 8);
        const v128_t r_hi = wasm_u16x8_shr(
            wasm_i16x8_add(wasm_i16x8_add(wasm_i16x8_mul(s0_hi, inv_hi), wasm_i16x8_mul(s1_hi, w_hi)), v128), 8);
        wasm_v128_store(dst_rgba + x * 4u, wasm_u8x16_narrow_i16x8(r_lo, r_hi));
    }
    if (x < dst_width) {
        kn_rgba_bilinear_row_scalar(dst_rgba + x * 4u, src_rgba, dst_width - x, src_width,
                                    (uint32_t)u, u_step_q16);
    }
}

void kn_rgba_blur_h3_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t width,
                               size_t height) {
    if (width == 0u || height == 0u) return;
    if (width == 1u) {
        for (size_t y = 0; y < height; y++) {
            memcpy(dst_rgba + y * 4u, src_rgba + y * 4u, 4u);
        }
        return;
    }
    const size_t row_bytes = width * 4u;
    const v128_t vtwo = wasm_i16x8_splat(2);
    for (size_t y = 0; y < height; y++) {
        const uint8_t *s = src_rgba + y * row_bytes;
        uint8_t *d = dst_rgba + y * row_bytes;
        for (size_t c = 0; c < 4u; c++) {
            d[c] = (uint8_t)(((unsigned)s[c] * 3u + (unsigned)s[4u + c] + 2u) >> 2);
        }
        size_t x = 1u;
        for (; x + 4u <= width - 1u; x += 4u) {
            const size_t off = x * 4u;
            const v128_t vl = wasm_v128_load(s + off - 4u);
            const v128_t vc = wasm_v128_load(s + off);
            const v128_t vr = wasm_v128_load(s + off + 4u);

            const v128_t lo = wasm_u16x8_shr(
                wasm_i16x8_add(
                    wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(vl),
                                   wasm_i16x8_shl(wasm_u16x8_extend_low_u8x16(vc), 1)),
                    wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(vr), vtwo)),
                2);
            const v128_t hi = wasm_u16x8_shr(
                wasm_i16x8_add(
                    wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(vl),
                                   wasm_i16x8_shl(wasm_u16x8_extend_high_u8x16(vc), 1)),
                    wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(vr), vtwo)),
                2);
            wasm_v128_store(d + off, wasm_u8x16_narrow_i16x8(lo, hi));
        }
        for (; x + 1u < width; x++) {
            const size_t off = x * 4u;
            for (size_t c = 0; c < 4u; c++) {
                d[off + c] = (uint8_t)(((unsigned)s[off - 4u + c] +
                                        (unsigned)s[off + c] * 2u +
                                        (unsigned)s[off + 4u + c] + 2u) >> 2);
            }
        }
        const size_t last = (width - 1u) * 4u;
        for (size_t c = 0; c < 4u; c++) {
            d[last + c] = (uint8_t)(((unsigned)s[last - 4u + c] + (unsigned)s[last + c] * 3u + 2u) >> 2);
        }
    }
}

void kn_rgba_gray_luma_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
    const v128_t vw = wasm_i16x8_make(77, 150, 29, 0, 77, 150, 29, 0);
    const v128_t v128 = wasm_i32x4_splat(128);
    const v128_t vzero = wasm_i32x4_splat(0);
    const v128_t vamask = wasm_i32x4_splat((int32_t)0xff000000u);
    size_t i = 0;

    for (; i + 4u <= pixel_count; i += 4u) {
        const v128_t src = wasm_v128_load(src_rgba + i * 4u);
        const v128_t d0 = wasm_i32x4_dot_i16x8(wasm_u16x8_extend_low_u8x16(src), vw);
        const v128_t d1 = wasm_i32x4_dot_i16x8(wasm_u16x8_extend_high_u8x16(src), vw);

        const v128_t s0 = wasm_u32x4_shr(
            wasm_i32x4_add(
                wasm_i32x4_add(d0, wasm_i8x16_shuffle(d0, vzero, 4, 5, 6, 7, 16, 17, 18, 19, 12, 13, 14, 15, 16, 17, 18, 19)),
                v128),
            8);
        const v128_t s1 = wasm_u32x4_shr(
            wasm_i32x4_add(
                wasm_i32x4_add(d1, wasm_i8x16_shuffle(d1, vzero, 4, 5, 6, 7, 16, 17, 18, 19, 12, 13, 14, 15, 16, 17, 18, 19)),
                v128),
            8);

        const v128_t gray = wasm_i8x16_shuffle(
            s0, s1,
            0, 0, 0, 0, 8, 8, 8, 8,
            16, 16, 16, 16, 24, 24, 24, 24);
        wasm_v128_store(dst_rgba + i * 4u, wasm_v128_bitselect(src, gray, vamask));
    }
    if (i < pixel_count) {
        kn_rgba_gray_luma_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i);
    }
}

void kn_rgba_gamma_lut_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count,
                                 const uint8_t lut[256]) {
    /*
     * Unrolled 4-pixel packed-u32 path avoids V8's per-swizzle bounds-check
     * overhead on 16-slice i8x16.swizzle tables while keeping alpha verbatim
     * and safe in-place dst == src semantics.
     */
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const uint8_t *s = src_rgba + i * 4u;
        uint8_t *d = dst_rgba + i * 4u;
        uint32_t v0, v1, v2, v3;
        memcpy(&v0, s, 4u);
        memcpy(&v1, s + 4u, 4u);
        memcpy(&v2, s + 8u, 4u);
        memcpy(&v3, s + 12u, 4u);
        v0 = (uint32_t)lut[v0 & 255u] |
             ((uint32_t)lut[(v0 >> 8) & 255u] << 8) |
             ((uint32_t)lut[(v0 >> 16) & 255u] << 16) |
             (v0 & 0xff000000u);
        v1 = (uint32_t)lut[v1 & 255u] |
             ((uint32_t)lut[(v1 >> 8) & 255u] << 8) |
             ((uint32_t)lut[(v1 >> 16) & 255u] << 16) |
             (v1 & 0xff000000u);
        v2 = (uint32_t)lut[v2 & 255u] |
             ((uint32_t)lut[(v2 >> 8) & 255u] << 8) |
             ((uint32_t)lut[(v2 >> 16) & 255u] << 16) |
             (v2 & 0xff000000u);
        v3 = (uint32_t)lut[v3 & 255u] |
             ((uint32_t)lut[(v3 >> 8) & 255u] << 8) |
             ((uint32_t)lut[(v3 >> 16) & 255u] << 16) |
             (v3 & 0xff000000u);
        memcpy(d, &v0, 4u);
        memcpy(d + 4u, &v1, 4u);
        memcpy(d + 8u, &v2, 4u);
        memcpy(d + 12u, &v3, 4u);
    }
    if (i < pixel_count) {
        kn_rgba_gamma_lut_scalar(dst_rgba + i * 4u, src_rgba + i * 4u, pixel_count - i, lut);
    }
}

void kn_rgba_blur_v3_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *row_prev,
                               const uint8_t *row_curr,
                               const uint8_t *row_next,
                               size_t width) {
    const v128_t vtwo = wasm_i16x8_splat(2);
    size_t x = 0;
    for (; x + 4u <= width; x += 4u) {
        const size_t off = x * 4u;
        const v128_t vp = wasm_v128_load(row_prev + off);
        const v128_t vc = wasm_v128_load(row_curr + off);
        const v128_t vn = wasm_v128_load(row_next + off);

        const v128_t lo = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(vp),
                               wasm_i16x8_shl(wasm_u16x8_extend_low_u8x16(vc), 1)),
                wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(vn), vtwo)),
            2);
        const v128_t hi = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(vp),
                               wasm_i16x8_shl(wasm_u16x8_extend_high_u8x16(vc), 1)),
                wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(vn), vtwo)),
            2);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_narrow_i16x8(lo, hi));
    }
    if (x < width) {
        const size_t off = x * 4u;
        kn_rgba_blur_v3_scalar(dst_rgba + off, row_prev + off, row_curr + off, row_next + off, width - x);
    }
}

void kn_rgba_add_sat_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_add_sat(va, vb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_add_sat_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_lerp_u8_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               uint8_t t,
                               size_t pixel_count) {
    const uint16_t wt = (uint16_t)t;
    const uint16_t inv = (uint16_t)(255u - (unsigned)t);
    const v128_t vinv = wasm_i16x8_splat((int16_t)inv);
    const v128_t vt = wasm_i16x8_splat((int16_t)wt);
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(va), vinv),
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(vb), vt));
        lo = wasm_i16x8_add(lo, v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(va), vinv),
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(vb), vt));
        hi = wasm_i16x8_add(hi, v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_u8x16_narrow_i16x8(lo, hi));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_lerp_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, t, pixel_count - i);
    }
}

void kn_rgba_mul_tint_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                const uint8_t tint[4],
                                size_t pixel_count) {
    const v128_t vt_u8 = wasm_v128_load32_splat(tint);
    const v128_t vt = wasm_u16x8_extend_low_u8x16(vt_u8);
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(vs), vt),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(vs), vt),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_u8x16_narrow_i16x8(lo, hi));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_mul_tint_scalar(dst_rgba + off, src_rgba + off, tint, pixel_count - i);
    }
}

void kn_vec2_dot_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count) {
    size_t i = 0;
    for (; i + 4u <= count; i += 4u) {
        const float *ap = a + i * 2u;
        const float *bp = b + i * 2u;
        const v128_t p0 = wasm_f32x4_mul(wasm_v128_load(ap + 0), wasm_v128_load(bp + 0));
        const v128_t p1 = wasm_f32x4_mul(wasm_v128_load(ap + 4), wasm_v128_load(bp + 4));
        const v128_t px = wasm_i32x4_shuffle(p0, p1, 0, 2, 4, 6);
        const v128_t py = wasm_i32x4_shuffle(p0, p1, 1, 3, 5, 7);
        wasm_v128_store(out + i, wasm_f32x4_add(px, py));
    }
    if (i < count) {
        kn_vec2_dot_batch_scalar(out + i, a + i * 2u, b + i * 2u, count - i);
    }
}

void kn_rgba_alpha_scale_wasm_simd(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t scale,
                                   size_t pixel_count) {
    const v128_t vscale = wasm_i16x8_splat((int16_t)scale);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vrgb_mask = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        v128_t va = wasm_u32x4_shr(vs, 24);
        va = wasm_i16x8_add(wasm_i16x8_mul(va, vscale), v128);
        va = wasm_u16x8_shr(wasm_i16x8_add(va, wasm_u16x8_shr(va, 8)), 8);
        const v128_t out = wasm_v128_or(wasm_v128_and(vs, vrgb_mask),
                                        wasm_i32x4_shl(va, 24));
        wasm_v128_store(dst_rgba + off, out);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_alpha_scale_scalar(dst_rgba + off, src_rgba + off, scale, pixel_count - i);
    }
}

void kn_vec2_len_sq_batch_wasm_simd(float *out,
                                    const float *v,
                                    size_t count) {
    size_t i = 0;
    for (; i + 4u <= count; i += 4u) {
        const float *vp = v + i * 2u;
        const v128_t v0 = wasm_v128_load(vp + 0);
        const v128_t v1 = wasm_v128_load(vp + 4);
        const v128_t p0 = wasm_f32x4_mul(v0, v0);
        const v128_t p1 = wasm_f32x4_mul(v1, v1);
        const v128_t px = wasm_i32x4_shuffle(p0, p1, 0, 2, 4, 6);
        const v128_t py = wasm_i32x4_shuffle(p0, p1, 1, 3, 5, 7);
        wasm_v128_store(out + i, wasm_f32x4_add(px, py));
    }
    if (i < count) {
        kn_vec2_len_sq_batch_scalar(out + i, v + i * 2u, count - i);
    }
}

void kn_rgba_invert_rgb_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
    const v128_t mask = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_v128_xor(v, mask));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_invert_rgb_scalar(dst_rgba + off, src_rgba + off, pixel_count - i);
    }
}

void kn_vec2_norm_batch_wasm_simd(float *out,
                                  const float *v,
                                  size_t count) {
    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t vone = wasm_f32x4_splat(1.0f);
    size_t i = 0;
    for (; i + 4u <= count; i += 4u) {
        const float *vp = v + i * 2u;
        const v128_t v0 = wasm_v128_load(vp + 0);
        const v128_t v1 = wasm_v128_load(vp + 4);
        const v128_t p0 = wasm_f32x4_mul(v0, v0);
        const v128_t p1 = wasm_f32x4_mul(v1, v1);
        const v128_t x2 = wasm_i32x4_shuffle(p0, p1, 0, 2, 4, 6);
        const v128_t y2 = wasm_i32x4_shuffle(p0, p1, 1, 3, 5, 7);
        const v128_t lsq = wasm_f32x4_add(x2, y2);
        const v128_t mask = wasm_f32x4_gt(lsq, vzero);
        const v128_t len = wasm_f32x4_sqrt(lsq);
        const v128_t safe_len = wasm_v128_bitselect(len, vone, mask);
        const v128_t inv = wasm_f32x4_div(vone, safe_len);
        const v128_t inv0 = wasm_i32x4_shuffle(inv, inv, 0, 0, 1, 1);
        const v128_t inv1 = wasm_i32x4_shuffle(inv, inv, 2, 2, 3, 3);
        const v128_t m0 = wasm_i32x4_shuffle(mask, mask, 0, 0, 1, 1);
        const v128_t m1 = wasm_i32x4_shuffle(mask, mask, 2, 2, 3, 3);
        const v128_t o0 = wasm_v128_and(wasm_f32x4_mul(v0, inv0), m0);
        const v128_t o1 = wasm_v128_and(wasm_f32x4_mul(v1, inv1), m1);
        float *op = out + i * 2u;
        wasm_v128_store(op + 0, o0);
        wasm_v128_store(op + 4, o1);
    }
    if (i < count) {
        kn_vec2_norm_batch_scalar(out + i * 2u, v + i * 2u, count - i);
    }
}

void kn_rgba_threshold_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t thresh,
                                       size_t pixel_count) {
    const v128_t tm1 = wasm_i32x4_splat((int32_t)thresh - 1);
    const v128_t a_mask = wasm_u32x4_splat(0xff000000u);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        const v128_t a = wasm_u32x4_shr(v, 24);
        const v128_t gt = wasm_i32x4_gt(a, tm1);
        const v128_t out = wasm_v128_bitselect(gt, v, a_mask);
        wasm_v128_store(dst_rgba + off, out);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_threshold_alpha_scalar(dst_rgba + off, src_rgba + off, thresh, pixel_count - i);
    }
}

void kn_vec2_lerp_batch_wasm_simd(float *out,
                                  const float *a,
                                  const float *b,
                                  float t,
                                  size_t count) {
    const size_t n = count * 2u;
    const v128_t vt = wasm_f32x4_splat(t);
    size_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        const v128_t va = wasm_v128_load(a + i);
        const v128_t vb = wasm_v128_load(b + i);
        const v128_t d = wasm_f32x4_sub(vb, va);
        const v128_t o = wasm_f32x4_add(va, wasm_f32x4_mul(d, vt));
        wasm_v128_store(out + i, o);
    }
    if (i < n) {
        kn_vec2_lerp_batch_scalar(out + i, a + i, b + i, t, (n - i) >> 1);
    }
}

void kn_rgba_set_alpha_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 uint8_t alpha,
                                 size_t pixel_count) {
    const v128_t rgb_mask = wasm_u32x4_splat(0x00ffffffu);
    const v128_t alpha_bits = wasm_u32x4_splat((uint32_t)alpha << 24);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        const v128_t out = wasm_v128_or(wasm_v128_and(v, rgb_mask), alpha_bits);
        wasm_v128_store(dst_rgba + off, out);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_set_alpha_scalar(dst_rgba + off, src_rgba + off, alpha, pixel_count - i);
    }
}

void kn_vec3_scale_batch_wasm_simd(float *out,
                                   const float *v,
                                   float s,
                                   size_t count) {
    const size_t n = count * 3u;
    const v128_t vs = wasm_f32x4_splat(s);
    size_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        const v128_t vv = wasm_v128_load(v + i);
        wasm_v128_store(out + i, wasm_f32x4_mul(vv, vs));
    }
    for (; i < n; i++) {
        out[i] = v[i] * s;
    }
}

void kn_rgba_brightness_bias_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       int delta,
                                       size_t pixel_count) {
    int d = delta;
    if (d < -255) d = -255;
    if (d > 255) d = 255;
    size_t i = 0;
    if (d >= 0) {
        const uint32_t mag = (uint32_t)d * 0x00010101u;
        const v128_t vb = wasm_u32x4_splat(mag);
        for (; i + 4u <= pixel_count; i += 4u) {
            const size_t off = i * 4u;
            const v128_t v = wasm_v128_load(src_rgba + off);
            wasm_v128_store(dst_rgba + off, wasm_u8x16_add_sat(v, vb));
        }
    } else {
        const uint32_t mag = (uint32_t)(-d) * 0x00010101u;
        const v128_t vb = wasm_u32x4_splat(mag);
        for (; i + 4u <= pixel_count; i += 4u) {
            const size_t off = i * 4u;
            const v128_t v = wasm_v128_load(src_rgba + off);
            wasm_v128_store(dst_rgba + off, wasm_u8x16_sub_sat(v, vb));
        }
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_brightness_bias_scalar(dst_rgba + off, src_rgba + off, d, pixel_count - i);
    }
}

void kn_vec3_add_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count) {
    const size_t n = count * 3u;
    size_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        const v128_t va = wasm_v128_load(a + i);
        const v128_t vb = wasm_v128_load(b + i);
        wasm_v128_store(out + i, wasm_f32x4_add(va, vb));
    }
    for (; i < n; i++) {
        out[i] = a[i] + b[i];
    }
}

void kn_rgba_channel_max_rgb_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        const v128_t r1 = wasm_i8x16_shuffle(v, v,
            1, 2, 0, 3, 5, 6, 4, 7, 9, 10, 8, 11, 13, 14, 12, 15);
        const v128_t r2 = wasm_i8x16_shuffle(v, v,
            2, 0, 1, 3, 6, 4, 5, 7, 10, 8, 9, 11, 14, 12, 13, 15);
        const v128_t m = wasm_u8x16_max(wasm_u8x16_max(v, r1), r2);
        wasm_v128_store(dst_rgba + off, m);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_channel_max_rgb_scalar(dst_rgba + off, src_rgba + off, pixel_count - i);
    }
}

void kn_vec3_sub_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count) {
    const size_t n = count * 3u;
    size_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        const v128_t va = wasm_v128_load(a + i);
        const v128_t vb = wasm_v128_load(b + i);
        wasm_v128_store(out + i, wasm_f32x4_sub(va, vb));
    }
    for (; i < n; i++) {
        out[i] = a[i] - b[i];
    }
}

void kn_rgba_channel_min_rgb_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        const v128_t r1 = wasm_i8x16_shuffle(v, v,
            1, 2, 0, 3, 5, 6, 4, 7, 9, 10, 8, 11, 13, 14, 12, 15);
        const v128_t r2 = wasm_i8x16_shuffle(v, v,
            2, 0, 1, 3, 6, 4, 5, 7, 10, 8, 9, 11, 14, 12, 13, 15);
        const v128_t m = wasm_u8x16_min(wasm_u8x16_min(v, r1), r2);
        wasm_v128_store(dst_rgba + off, m);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_channel_min_rgb_scalar(dst_rgba + off, src_rgba + off, pixel_count - i);
    }
}

void kn_rgba_sub_sat_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_sub_sat(va, vb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_sub_sat_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_abs_diff_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        const v128_t vmax = wasm_u8x16_max(va, vb);
        const v128_t vmin = wasm_u8x16_min(va, vb);
        wasm_v128_store(dst_rgba + off, wasm_i8x16_sub(vmax, vmin));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_abs_diff_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_avg_u8_wasm_simd(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_avgr(va, vb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_avg_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_blend_max_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_max(va, vb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_max_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_blend_min_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) {
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_min(va, vb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_min_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_multiply_u8_wasm_simd(uint8_t *dst_rgba,
                                   const uint8_t *a_rgba,
                                   const uint8_t *b_rgba,
                                   size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(va),
                           wasm_u16x8_extend_low_u8x16(vb)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(va),
                           wasm_u16x8_extend_high_u8x16(vb)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_u8x16_narrow_i16x8(lo, hi));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_multiply_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_screen_u8_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vff = wasm_i8x16_splat((int8_t)0xff);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_xor(wasm_v128_load(a_rgba + off), vff);
        const v128_t vb = wasm_v128_xor(wasm_v128_load(b_rgba + off), vff);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(va),
                           wasm_u16x8_extend_low_u8x16(vb)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(va),
                           wasm_u16x8_extend_high_u8x16(vb)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_v128_xor(wasm_u8x16_narrow_i16x8(lo, hi), vff));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_screen_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_overlay_u8_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *a_rgba,
                                  const uint8_t *b_rgba,
                                  size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        const v128_t mask = wasm_i8x16_shr(va, 7);
        const v128_t am = wasm_v128_xor(va, mask);
        const v128_t bm = wasm_v128_xor(vb, mask);
        const v128_t am2 = wasm_i8x16_add(am, am);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(am2),
                           wasm_u16x8_extend_low_u8x16(bm)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(am2),
                           wasm_u16x8_extend_high_u8x16(bm)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_v128_xor(wasm_u8x16_narrow_i16x8(lo, hi), mask));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_overlay_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_hard_light_u8_wasm_simd(uint8_t *dst_rgba,
                                     const uint8_t *a_rgba,
                                     const uint8_t *b_rgba,
                                     size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        const v128_t mask = wasm_i8x16_shr(vb, 7);
        const v128_t bm = wasm_v128_xor(vb, mask);
        const v128_t am = wasm_v128_xor(va, mask);
        const v128_t bm2 = wasm_i8x16_add(bm, bm);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(bm2),
                           wasm_u16x8_extend_low_u8x16(am)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(bm2),
                           wasm_u16x8_extend_high_u8x16(am)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_v128_xor(wasm_u8x16_narrow_i16x8(lo, hi), mask));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_hard_light_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_exclusion_u8_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *a_rgba,
                                    const uint8_t *b_rgba,
                                    size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_rgba + off);
        const v128_t vb = wasm_v128_load(b_rgba + off);
        const v128_t sum = wasm_i8x16_add(va, vb);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(va),
                           wasm_u16x8_extend_low_u8x16(vb)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(va),
                           wasm_u16x8_extend_high_u8x16(vb)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t d = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_i8x16_sub(sum, wasm_i8x16_add(d, d)));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_exclusion_u8_scalar(dst_rgba + off, a_rgba + off, b_rgba + off, pixel_count - i);
    }
}

void kn_rgba_clamp_u8_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t lo,
                                uint8_t hi,
                                size_t pixel_count) {
    if (lo > hi) {
        const uint8_t tmp = lo;
        lo = hi;
        hi = tmp;
    }
    const v128_t vlo = wasm_u8x16_splat(lo);
    const v128_t vhi = wasm_u8x16_splat(hi);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_min(wasm_u8x16_max(v, vlo), vhi));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_clamp_u8_scalar(dst_rgba + off, src_rgba + off, lo, hi, pixel_count - i);
    }
}

void kn_rgba_premul_over_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) {
    const uint16_t a = (uint16_t)alpha;
    const uint16_t inv = (uint16_t)(255u - a);
    const v128_t va = wasm_i16x8_splat((int16_t)a);
    const v128_t vinv = wasm_i16x8_splat((int16_t)inv);
    const v128_t v128 = wasm_i16x8_splat(128);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(
                wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(vs), va),
                wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(vd), vinv)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(
                wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(vs), va),
                wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(vd), vinv)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        wasm_v128_store(dst_rgba + off, wasm_u8x16_narrow_i16x8(lo, hi));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_premul_over_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                               alpha, pixel_count - i);
    }
}

void kn_rgba_permute_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               uint8_t p0,
                               uint8_t p1,
                               uint8_t p2,
                               uint8_t p3,
                               size_t pixel_count) {
    const uint8_t b0 = (uint8_t)(p0 & 3u);
    const uint8_t b1 = (uint8_t)(p1 & 3u);
    const uint8_t b2 = (uint8_t)(p2 & 3u);
    const uint8_t b3 = (uint8_t)(p3 & 3u);
    const v128_t mask = wasm_i8x16_make(
        (int8_t)(b0),       (int8_t)(b1),       (int8_t)(b2),       (int8_t)(b3),
        (int8_t)(b0 + 4u),  (int8_t)(b1 + 4u),  (int8_t)(b2 + 4u),  (int8_t)(b3 + 4u),
        (int8_t)(b0 + 8u),  (int8_t)(b1 + 8u),  (int8_t)(b2 + 8u),  (int8_t)(b3 + 8u),
        (int8_t)(b0 + 12u), (int8_t)(b1 + 12u), (int8_t)(b2 + 12u), (int8_t)(b3 + 12u));
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t v = wasm_v128_load(src_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_i8x16_swizzle(v, mask));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_permute_scalar(dst_rgba + off, src_rgba + off,
                               b0, b1, b2, b3, pixel_count - i);
    }
}

void kn_rgba_copy_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    const v128_t mask_rgb = wasm_i32x4_splat(0x00ffffff);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(vs, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_copy_rgb_keep_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           pixel_count - i);
    }
}

void kn_rgba_invert_alpha_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
    const v128_t mask_a = wasm_i32x4_splat((int32_t)0xff000000u);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_v128_xor(vs, mask_a));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_invert_alpha_scalar(dst_rgba + off, src_rgba + off,
                                    pixel_count - i);
    }
}

void kn_rgba_copy_alpha_only_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    const v128_t mask_a = wasm_i32x4_splat((int32_t)0xff000000u);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(vs, vd, mask_a));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_copy_alpha_only_scalar(dst_rgba + off, src_rgba + off,
                                       pixel_count - i);
    }
}

void kn_rgba_fill_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           uint8_t r,
                                           uint8_t g,
                                           uint8_t b,
                                           size_t pixel_count) {
    const uint32_t rgb = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
    const v128_t mask_a = wasm_i32x4_splat((int32_t)0xff000000u);
    const v128_t vrgb = wasm_i32x4_splat((int32_t)rgb);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        wasm_v128_store(dst_rgba + off,
                        wasm_v128_or(wasm_v128_and(vd, mask_a), vrgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_fill_rgb_keep_alpha_scalar(dst_rgba + off, r, g, b,
                                           pixel_count - i);
    }
}

void kn_rgba_soft_mask_u8_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    const uint8_t *mask,
                                    size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vrgb_mask = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vm = wasm_i32x4_make((int32_t)mask[i + 0u],
                                          (int32_t)mask[i + 1u],
                                          (int32_t)mask[i + 2u],
                                          (int32_t)mask[i + 3u]);
        v128_t va = wasm_u32x4_shr(vs, 24);
        va = wasm_i16x8_add(wasm_i16x8_mul(va, vm), v128);
        va = wasm_u16x8_shr(wasm_i16x8_add(va, wasm_u16x8_shr(va, 8)), 8);
        const v128_t out = wasm_v128_or(wasm_v128_and(vs, vrgb_mask),
                                        wasm_i32x4_shl(va, 24));
        wasm_v128_store(dst_rgba + off, out);
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_soft_mask_u8_scalar(dst_rgba + off, src_rgba + off,
                                    mask + i, pixel_count - i);
    }
}

void kn_rgba_premul_alpha_const_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(vs), va), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(vs), va), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t scaled = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off,
                        wasm_v128_bitselect(scaled, vs, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_premul_alpha_const_scalar(dst_rgba + off, src_rgba + off,
                                          alpha, pixel_count - i);
    }
}

void kn_rgba_blend_add_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        v128_t lo = wasm_i16x8_add(wasm_i16x8_mul(slo, alo), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(wasm_i16x8_mul(shi, ahi), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t t = wasm_v128_and(wasm_u8x16_narrow_i16x8(lo, hi), mask_rgb);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_add_sat(vd, t));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_add_alpha_scalar(dst_rgba + off, src_rgba + off,
                                       pixel_count - i);
    }
}

void kn_rgba_lerp_alpha_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ilo = wasm_i16x8_sub(v255, alo);
        const v128_t ihi = wasm_i16x8_sub(v255, ahi);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(slo, alo), wasm_i16x8_mul(dlo, ilo)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(shi, ahi), wasm_i16x8_mul(dhi, ihi)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t blended = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off,
                        wasm_v128_bitselect(blended, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_lerp_alpha_scalar(dst_rgba + off, src_rgba + off,
                                  pixel_count - i);
    }
}

void kn_rgba_blend_add_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        v128_t lo = wasm_i16x8_add(wasm_i16x8_mul(slo, va), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(wasm_i16x8_mul(shi, va), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t t = wasm_v128_and(wasm_u8x16_narrow_i16x8(lo, hi), mask_rgb);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_add_sat(vd, t));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_add_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             alpha, pixel_count - i);
    }
}

void kn_rgba_lerp_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t t,
                                           size_t pixel_count) {
    const v128_t vw = wasm_i16x8_splat((int16_t)t);
    const v128_t vi = wasm_i16x8_splat((int16_t)(255u - (uint32_t)t));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(slo, vw), wasm_i16x8_mul(dlo, vi)),
            v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(shi, vw), wasm_i16x8_mul(dhi, vi)),
            v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t blended = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off,
                        wasm_v128_bitselect(blended, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_lerp_rgb_keep_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           t, pixel_count - i);
    }
}

void kn_rgba_blend_sub_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        v128_t lo = wasm_i16x8_add(wasm_i16x8_mul(slo, alo), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(wasm_i16x8_mul(shi, ahi), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t t = wasm_v128_and(wasm_u8x16_narrow_i16x8(lo, hi), mask_rgb);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_sub_sat(vd, t));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_sub_alpha_scalar(dst_rgba + off, src_rgba + off,
                                       pixel_count - i);
    }
}

void kn_rgba_blend_sub_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        v128_t lo = wasm_i16x8_add(wasm_i16x8_mul(slo, va), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);
        v128_t hi = wasm_i16x8_add(wasm_i16x8_mul(shi, va), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);
        const v128_t t = wasm_v128_and(wasm_u8x16_narrow_i16x8(lo, hi), mask_rgb);
        wasm_v128_store(dst_rgba + off, wasm_u8x16_sub_sat(vd, t));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_sub_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             alpha, pixel_count - i);
    }
}

void kn_rgba_blend_multiply_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t mlo = wasm_i16x8_add(wasm_i16x8_mul(slo, dlo), v128);
        mlo = wasm_u16x8_shr(wasm_i16x8_add(mlo, wasm_u16x8_shr(mlo, 8)), 8);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t mhi = wasm_i16x8_add(wasm_i16x8_mul(shi, dhi), v128);
        mhi = wasm_u16x8_shr(wasm_i16x8_add(mhi, wasm_u16x8_shr(mhi, 8)), 8);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_multiply_alpha_scalar(dst_rgba + off, src_rgba + off,
                                            pixel_count - i);
    }
}

void kn_rgba_blend_screen_alpha_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t qlo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_i16x8_sub(v255, slo), wasm_i16x8_sub(v255, dlo)), v128);
        qlo = wasm_u16x8_shr(wasm_i16x8_add(qlo, wasm_u16x8_shr(qlo, 8)), 8);
        const v128_t scrlo = wasm_i16x8_sub(v255, qlo);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(scrlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t qhi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_i16x8_sub(v255, shi), wasm_i16x8_sub(v255, dhi)), v128);
        qhi = wasm_u16x8_shr(wasm_i16x8_add(qhi, wasm_u16x8_shr(qhi, 8)), 8);
        const v128_t scrhi = wasm_i16x8_sub(v255, qhi);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(scrhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_screen_alpha_scalar(dst_rgba + off, src_rgba + off,
                                          pixel_count - i);
    }
}

void kn_rgba_blend_darken_alpha_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vmin = wasm_u8x16_min(vs, vd);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vmin);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vmin);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_darken_alpha_scalar(dst_rgba + off, src_rgba + off,
                                          pixel_count - i);
    }
}

void kn_rgba_blend_lighten_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vmax = wasm_u8x16_max(vs, vd);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vmax);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vmax);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_lighten_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           pixel_count - i);
    }
}

void kn_rgba_blend_difference_alpha_wasm_simd(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vdiff = wasm_i8x16_sub(wasm_u8x16_max(vs, vd), wasm_u8x16_min(vs, vd));
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vdiff);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vdiff);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_difference_alpha_scalar(dst_rgba + off, src_rgba + off,
                                              pixel_count - i);
    }
}

void kn_rgba_blend_exclusion_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t plo = wasm_i16x8_add(wasm_i16x8_mul(slo, dlo), v128);
        plo = wasm_u16x8_shr(wasm_i16x8_add(plo, wasm_u16x8_shr(plo, 8)), 8);
        const v128_t elo = wasm_i16x8_sub(wasm_i16x8_add(slo, dlo), wasm_i16x8_add(plo, plo));

        v128_t phi = wasm_i16x8_add(wasm_i16x8_mul(shi, dhi), v128);
        phi = wasm_u16x8_shr(wasm_i16x8_add(phi, wasm_u16x8_shr(phi, 8)), 8);
        const v128_t ehi = wasm_i16x8_sub(wasm_i16x8_add(shi, dhi), wasm_i16x8_add(phi, phi));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(elo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(ehi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_exclusion_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             pixel_count - i);
    }
}

void kn_rgba_blend_overlay_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t mask = wasm_i8x16_shr(vs, 7);
        const v128_t sm = wasm_v128_xor(vs, mask);
        const v128_t dm = wasm_v128_xor(vd, mask);
        const v128_t sm2 = wasm_i8x16_add(sm, sm);

        v128_t olo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(sm2),
                           wasm_u16x8_extend_low_u8x16(dm)),
            v128);
        olo = wasm_u16x8_shr(wasm_i16x8_add(olo, wasm_u16x8_shr(olo, 8)), 8);

        v128_t ohi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(sm2),
                           wasm_u16x8_extend_high_u8x16(dm)),
            v128);
        ohi = wasm_u16x8_shr(wasm_i16x8_add(ohi, wasm_u16x8_shr(ohi, 8)), 8);

        const v128_t vo = wasm_v128_xor(wasm_u8x16_narrow_i16x8(olo, ohi), mask);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vo);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vo);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_overlay_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           pixel_count - i);
    }
}

void kn_rgba_blend_hard_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t mask = wasm_i8x16_shr(vd, 7);
        const v128_t dm = wasm_v128_xor(vd, mask);
        const v128_t sm = wasm_v128_xor(vs, mask);
        const v128_t dm2 = wasm_i8x16_add(dm, dm);

        v128_t hlo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(dm2),
                           wasm_u16x8_extend_low_u8x16(sm)),
            v128);
        hlo = wasm_u16x8_shr(wasm_i16x8_add(hlo, wasm_u16x8_shr(hlo, 8)), 8);

        v128_t hhi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(dm2),
                           wasm_u16x8_extend_high_u8x16(sm)),
            v128);
        hhi = wasm_u16x8_shr(wasm_i16x8_add(hhi, wasm_u16x8_shr(hhi, 8)), 8);

        const v128_t vh = wasm_v128_xor(wasm_u8x16_narrow_i16x8(hlo, hhi), mask);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vh);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vh);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_hard_light_alpha_scalar(dst_rgba + off, src_rgba + off,
                                              pixel_count - i);
    }
}

void kn_rgba_blend_average_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vm = wasm_u8x16_avgr(vs, vd);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vm);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_average_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           pixel_count - i);
    }
}

void kn_rgba_blend_negation_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t inv_s = wasm_v128_xor(vs, vff);
        const v128_t vn = wasm_v128_xor(
            wasm_i8x16_sub(wasm_u8x16_max(inv_s, vd), wasm_u8x16_min(inv_s, vd)),
            vff);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t nlo = wasm_u16x8_extend_low_u8x16(vn);
        const v128_t nhi = wasm_u16x8_extend_high_u8x16(vn);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(nlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(nhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_negation_alpha_scalar(dst_rgba + off, src_rgba + off,
                                            pixel_count - i);
    }
}

void kn_rgba_blend_linear_burn_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vlb = wasm_u8x16_sub_sat(vd, wasm_v128_xor(vs, vff));

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t llo = wasm_u16x8_extend_low_u8x16(vlb);
        const v128_t lhi = wasm_u16x8_extend_high_u8x16(vlb);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(llo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(lhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_burn_alpha_scalar(dst_rgba + off, src_rgba + off,
                                               pixel_count - i);
    }
}

void kn_rgba_blend_linear_dodge_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vld = wasm_u8x16_add_sat(vs, vd);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t llo = wasm_u16x8_extend_low_u8x16(vld);
        const v128_t lhi = wasm_u16x8_extend_high_u8x16(vld);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(llo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(lhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_dodge_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                pixel_count - i);
    }
}

void kn_rgba_blend_linear_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count) {
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t llo = wasm_i16x8_sub(wasm_i16x8_add(dlo, wasm_i16x8_add(slo, slo)), v255);
        llo = wasm_i16x8_min(v255, wasm_i16x8_max(v0, llo));
        v128_t lhi = wasm_i16x8_sub(wasm_i16x8_add(dhi, wasm_i16x8_add(shi, shi)), v255);
        lhi = wasm_i16x8_min(v255, wasm_i16x8_max(v0, lhi));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(llo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(lhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_light_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                pixel_count - i);
    }
}

void kn_rgba_blend_pin_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        const v128_t ts_lo = wasm_i16x8_add(slo, slo);
        const v128_t plo = wasm_v128_bitselect(
            wasm_i16x8_min(dlo, ts_lo),
            wasm_i16x8_max(dlo, wasm_i16x8_sub(ts_lo, v255)),
            wasm_i16x8_lt(slo, v128));
        const v128_t ts_hi = wasm_i16x8_add(shi, shi);
        const v128_t phi = wasm_v128_bitselect(
            wasm_i16x8_min(dhi, ts_hi),
            wasm_i16x8_max(dhi, wasm_i16x8_sub(ts_hi, v255)),
            wasm_i16x8_lt(shi, v128));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(plo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(phi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_pin_light_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             pixel_count - i);
    }
}

void kn_rgba_blend_hard_mix_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t v255u8 = wasm_u8x16_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vhm = wasm_i8x16_eq(wasm_u8x16_add_sat(vs, vd), v255u8);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t hlo = wasm_u16x8_extend_low_u8x16(vhm);
        const v128_t hhi = wasm_u16x8_extend_high_u8x16(vhm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(hlo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(hhi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_hard_mix_alpha_scalar(dst_rgba + off, src_rgba + off,
                                            pixel_count - i);
    }
}

void kn_rgba_blend_phoenix_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) {
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t v255u8 = wasm_u8x16_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vph = wasm_v128_xor(
            v255u8,
            wasm_i8x16_sub(wasm_u8x16_max(vs, vd), wasm_u8x16_min(vs, vd)));

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t plo = wasm_u16x8_extend_low_u8x16(vph);
        const v128_t phi = wasm_u16x8_extend_high_u8x16(vph);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(plo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(phi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_phoenix_alpha_scalar(dst_rgba + off, src_rgba + off,
                                           pixel_count - i);
    }
}

void kn_rgba_blend_grain_extract_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 size_t pixel_count) {
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t glo = wasm_i16x8_add(wasm_i16x8_sub(dlo, slo), v128);
        glo = wasm_i16x8_min(v255, wasm_i16x8_max(v0, glo));
        v128_t ghi = wasm_i16x8_add(wasm_i16x8_sub(dhi, shi), v128);
        ghi = wasm_i16x8_min(v255, wasm_i16x8_max(v0, ghi));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(glo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(ghi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_grain_extract_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                 pixel_count - i);
    }
}

void kn_rgba_blend_grain_merge_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count) {
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);
        const v128_t alo = wasm_i16x8_shuffle(slo, slo, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t ahi = wasm_i16x8_shuffle(shi, shi, 3, 3, 3, 3, 7, 7, 7, 7);
        const v128_t invalo = wasm_i16x8_sub(v255, alo);
        const v128_t invahi = wasm_i16x8_sub(v255, ahi);

        v128_t glo = wasm_i16x8_sub(wasm_i16x8_add(dlo, slo), v128);
        glo = wasm_i16x8_min(v255, wasm_i16x8_max(v0, glo));
        v128_t ghi = wasm_i16x8_sub(wasm_i16x8_add(dhi, shi), v128);
        ghi = wasm_i16x8_min(v255, wasm_i16x8_max(v0, ghi));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(glo, alo), wasm_i16x8_mul(dlo, invalo)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(ghi, ahi), wasm_i16x8_mul(dhi, invahi)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_grain_merge_alpha_scalar(dst_rgba + off, src_rgba + off,
                                               pixel_count - i);
    }
}

void kn_rgba_blend_multiply_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t mlo = wasm_i16x8_add(wasm_i16x8_mul(slo, dlo), v128);
        mlo = wasm_u16x8_shr(wasm_i16x8_add(mlo, wasm_u16x8_shr(mlo, 8)), 8);
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t mhi = wasm_i16x8_add(wasm_i16x8_mul(shi, dhi), v128);
        mhi = wasm_u16x8_shr(wasm_i16x8_add(mhi, wasm_u16x8_shr(mhi, 8)), 8);
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_multiply_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                  alpha, pixel_count - i);
    }
}

void kn_rgba_blend_screen_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t mlo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_i16x8_sub(v255, slo), wasm_i16x8_sub(v255, dlo)), v128);
        mlo = wasm_i16x8_sub(v255, wasm_u16x8_shr(wasm_i16x8_add(mlo, wasm_u16x8_shr(mlo, 8)), 8));
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t mhi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_i16x8_sub(v255, shi), wasm_i16x8_sub(v255, dhi)), v128);
        mhi = wasm_i16x8_sub(v255, wasm_u16x8_shr(wasm_i16x8_add(mhi, wasm_u16x8_shr(mhi, 8)), 8));
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_screen_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                alpha, pixel_count - i);
    }
}

void kn_rgba_blend_difference_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vdf = wasm_i8x16_sub(wasm_u8x16_max(vs, vd), wasm_u8x16_min(vs, vd));

        const v128_t flo = wasm_u16x8_extend_low_u8x16(vdf);
        const v128_t fhi = wasm_u16x8_extend_high_u8x16(vdf);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(flo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(fhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_difference_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                    alpha, pixel_count - i);
    }
}

void kn_rgba_blend_darken_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vdk = wasm_u8x16_min(vs, vd);

        const v128_t flo = wasm_u16x8_extend_low_u8x16(vdk);
        const v128_t fhi = wasm_u16x8_extend_high_u8x16(vdk);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(flo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(fhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_darken_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                alpha, pixel_count - i);
    }
}

void kn_rgba_blend_lighten_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vlt = wasm_u8x16_max(vs, vd);

        const v128_t flo = wasm_u16x8_extend_low_u8x16(vlt);
        const v128_t fhi = wasm_u16x8_extend_high_u8x16(vlt);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(flo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(fhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_lighten_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                 alpha, pixel_count - i);
    }
}

void kn_rgba_blend_overlay_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t mask = wasm_i8x16_shr(vs, 7);
        const v128_t sm = wasm_v128_xor(vs, mask);
        const v128_t dm = wasm_v128_xor(vd, mask);
        const v128_t sm2 = wasm_i8x16_add(sm, sm);

        v128_t olo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(sm2),
                           wasm_u16x8_extend_low_u8x16(dm)),
            v128);
        olo = wasm_u16x8_shr(wasm_i16x8_add(olo, wasm_u16x8_shr(olo, 8)), 8);

        v128_t ohi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(sm2),
                           wasm_u16x8_extend_high_u8x16(dm)),
            v128);
        ohi = wasm_u16x8_shr(wasm_i16x8_add(ohi, wasm_u16x8_shr(ohi, 8)), 8);

        const v128_t vo = wasm_v128_xor(wasm_u8x16_narrow_i16x8(olo, ohi), mask);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vo);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vo);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_overlay_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                 alpha, pixel_count - i);
    }
}

void kn_rgba_blend_hard_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t mask = wasm_i8x16_shr(vd, 7);
        const v128_t dm = wasm_v128_xor(vd, mask);
        const v128_t sm = wasm_v128_xor(vs, mask);
        const v128_t dm2 = wasm_i8x16_add(dm, dm);

        v128_t hlo = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(dm2),
                           wasm_u16x8_extend_low_u8x16(sm)),
            v128);
        hlo = wasm_u16x8_shr(wasm_i16x8_add(hlo, wasm_u16x8_shr(hlo, 8)), 8);

        v128_t hhi = wasm_i16x8_add(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(dm2),
                           wasm_u16x8_extend_high_u8x16(sm)),
            v128);
        hhi = wasm_u16x8_shr(wasm_i16x8_add(hhi, wasm_u16x8_shr(hhi, 8)), 8);

        const v128_t vh = wasm_v128_xor(wasm_u8x16_narrow_i16x8(hlo, hhi), mask);
        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vh);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vh);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_hard_light_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                    alpha, pixel_count - i);
    }
}

void kn_rgba_blend_average_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vm = wasm_u8x16_avgr(vs, vd);

        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vm);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_average_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                 alpha, pixel_count - i);
    }
}

void kn_rgba_blend_negation_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t inv_s = wasm_v128_xor(vs, vff);
        const v128_t vn = wasm_v128_xor(
            wasm_i8x16_sub(wasm_u8x16_max(inv_s, vd), wasm_u8x16_min(inv_s, vd)),
            vff);

        const v128_t nlo = wasm_u16x8_extend_low_u8x16(vn);
        const v128_t nhi = wasm_u16x8_extend_high_u8x16(vn);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(nlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(nhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_negation_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                  alpha, pixel_count - i);
    }
}

void kn_rgba_blend_linear_burn_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vb = wasm_u8x16_sub_sat(vd, wasm_v128_xor(vs, vff));

        const v128_t blo = wasm_u16x8_extend_low_u8x16(vb);
        const v128_t bhi = wasm_u16x8_extend_high_u8x16(vb);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(blo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(bhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_burn_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                     alpha, pixel_count - i);
    }
}

void kn_rgba_blend_linear_dodge_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vb = wasm_u8x16_add_sat(vs, vd);

        const v128_t blo = wasm_u16x8_extend_low_u8x16(vb);
        const v128_t bhi = wasm_u16x8_extend_high_u8x16(vb);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(blo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(bhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_dodge_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                      alpha, pixel_count - i);
    }
}

void kn_rgba_blend_grain_extract_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                       const uint8_t *src_rgba,
                                                       uint8_t alpha,
                                                       size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        const v128_t gelo = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_add(wasm_i16x8_sub(dlo, slo), v128), v0), v255);
        const v128_t gehi = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_add(wasm_i16x8_sub(dhi, shi), v128), v0), v255);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(gelo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(gehi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_grain_extract_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                       alpha, pixel_count - i);
    }
}

void kn_rgba_blend_grain_merge_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        const v128_t gmlo = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_sub(wasm_i16x8_add(dlo, slo), v128), v0), v255);
        const v128_t gmhi = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_sub(wasm_i16x8_add(dhi, shi), v128), v0), v255);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(gmlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(gmhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_grain_merge_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                     alpha, pixel_count - i);
    }
}

void kn_rgba_blend_hard_mix_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t inv_s = wasm_v128_xor(vs, vff);
        const v128_t vhm = wasm_i8x16_eq(wasm_u8x16_min(inv_s, vd), inv_s);

        const v128_t hlo = wasm_u16x8_extend_low_u8x16(vhm);
        const v128_t hhi = wasm_u16x8_extend_high_u8x16(vhm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(hlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(hhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_hard_mix_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                  alpha, pixel_count - i);
    }
}

void kn_rgba_blend_phoenix_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t vff = wasm_i8x16_splat(-1);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vph = wasm_v128_xor(
            wasm_i8x16_sub(wasm_u8x16_max(vs, vd), wasm_u8x16_min(vs, vd)),
            vff);

        const v128_t plo = wasm_u16x8_extend_low_u8x16(vph);
        const v128_t phi = wasm_u16x8_extend_high_u8x16(vph);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(plo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(phi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_phoenix_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                 alpha, pixel_count - i);
    }
}

void kn_rgba_blend_linear_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v0 = wasm_i16x8_splat(0);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        const v128_t llo = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_sub(wasm_i16x8_add(dlo, wasm_i16x8_add(slo, slo)), v255), v0), v255);
        const v128_t lhi = wasm_i16x8_min(wasm_i16x8_max(wasm_i16x8_sub(wasm_i16x8_add(dhi, wasm_i16x8_add(shi, shi)), v255), v0), v255);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(llo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(lhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_linear_light_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                      alpha, pixel_count - i);
    }
}

void kn_rgba_blend_pin_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v127 = wasm_i16x8_splat(127);
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);

        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        const v128_t ts2_lo = wasm_i16x8_add(slo, slo);
        const v128_t ts2_hi = wasm_i16x8_add(shi, shi);
        const v128_t plo = wasm_v128_bitselect(
            wasm_i16x8_max(dlo, wasm_i16x8_sub(ts2_lo, v255)),
            wasm_i16x8_min(dlo, ts2_lo),
            wasm_i16x8_gt(slo, v127));
        const v128_t phi = wasm_v128_bitselect(
            wasm_i16x8_max(dhi, wasm_i16x8_sub(ts2_hi, v255)),
            wasm_i16x8_min(dhi, ts2_hi),
            wasm_i16x8_gt(shi, v127));

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(plo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(phi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_pin_light_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                   alpha, pixel_count - i);
    }
}

void kn_rgba_blend_max_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vm = wasm_u8x16_max(vs, vd);

        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vm);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_max_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             alpha, pixel_count - i);
    }
}

void kn_rgba_blend_min_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t vm = wasm_u8x16_min(vs, vd);

        const v128_t mlo = wasm_u16x8_extend_low_u8x16(vm);
        const v128_t mhi = wasm_u16x8_extend_high_u8x16(vm);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mlo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(mhi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_min_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                             alpha, pixel_count - i);
    }
}

void kn_vec4_scale_batch_wasm_simd(float *out_xyzw,
                                   const float *in_xyzw,
                                   float scale,
                                   size_t count) {
    const v128_t vs = wasm_f32x4_splat(scale);
    for (size_t i = 0; i < count; i++) {
        const size_t off = i * 4u;
        wasm_v128_store(out_xyzw + off, wasm_f32x4_mul(wasm_v128_load(in_xyzw + off), vs));
    }
}

void kn_vec4_lerp_batch_wasm_simd(float *out_xyzw,
                                  const float *a_xyzw,
                                  const float *b_xyzw,
                                  float t,
                                  size_t count) {
    const v128_t vt = wasm_f32x4_splat(t);
    for (size_t i = 0; i < count; i++) {
        const size_t off = i * 4u;
        const v128_t va = wasm_v128_load(a_xyzw + off);
        const v128_t vb = wasm_v128_load(b_xyzw + off);
        const v128_t d = wasm_f32x4_sub(vb, va);
        wasm_v128_store(out_xyzw + off, wasm_f32x4_add(va, wasm_f32x4_mul(d, vt)));
    }
}

void kn_rgba_blend_exclusion_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) {
    const v128_t va = wasm_i16x8_splat((int16_t)alpha);
    const v128_t vinv = wasm_i16x8_splat((int16_t)(255u - (uint32_t)alpha));
    const v128_t v128 = wasm_i16x8_splat(128);
    const v128_t mask_rgb = wasm_u32x4_splat(0x00ffffffu);
    size_t i = 0;
    for (; i + 4u <= pixel_count; i += 4u) {
        const size_t off = i * 4u;
        const v128_t vs = wasm_v128_load(src_rgba + off);
        const v128_t vd = wasm_v128_load(dst_rgba + off);
        const v128_t slo = wasm_u16x8_extend_low_u8x16(vs);
        const v128_t shi = wasm_u16x8_extend_high_u8x16(vs);
        const v128_t dlo = wasm_u16x8_extend_low_u8x16(vd);
        const v128_t dhi = wasm_u16x8_extend_high_u8x16(vd);

        v128_t mlo = wasm_i16x8_add(wasm_i16x8_mul(slo, dlo), v128);
        mlo = wasm_u16x8_shr(wasm_i16x8_add(mlo, wasm_u16x8_shr(mlo, 8)), 8);
        const v128_t elo = wasm_i16x8_sub(wasm_i16x8_add(slo, dlo), wasm_i16x8_add(mlo, mlo));
        v128_t lo = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(elo, va), wasm_i16x8_mul(dlo, vinv)), v128);
        lo = wasm_u16x8_shr(wasm_i16x8_add(lo, wasm_u16x8_shr(lo, 8)), 8);

        v128_t mhi = wasm_i16x8_add(wasm_i16x8_mul(shi, dhi), v128);
        mhi = wasm_u16x8_shr(wasm_i16x8_add(mhi, wasm_u16x8_shr(mhi, 8)), 8);
        const v128_t ehi = wasm_i16x8_sub(wasm_i16x8_add(shi, dhi), wasm_i16x8_add(mhi, mhi));
        v128_t hi = wasm_i16x8_add(
            wasm_i16x8_add(wasm_i16x8_mul(ehi, va), wasm_i16x8_mul(dhi, vinv)), v128);
        hi = wasm_u16x8_shr(wasm_i16x8_add(hi, wasm_u16x8_shr(hi, 8)), 8);

        const v128_t res = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dst_rgba + off, wasm_v128_bitselect(res, vd, mask_rgb));
    }
    if (i < pixel_count) {
        const size_t off = i * 4u;
        kn_rgba_blend_exclusion_const_alpha_scalar(dst_rgba + off, src_rgba + off,
                                                   alpha, pixel_count - i);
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

extern uint32_t kn_bvh_ray_tri4_avx2(const float orig[3],
                                     const float dir[3],
                                     float t_max,
                                     int double_sided,
                                     const float *tris,
                                     size_t tri_count,
                                     float *out_t,
                                     float *out_u,
                                     float *out_w,
                                     float out_normal[3],
                                     int *out_index) __attribute__((weak));

extern void kn_mat34_xform_pts4_avx2(float out_xyz[12],
                                     const float mat34[12],
                                     const float in_xyz[12]) __attribute__((weak));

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

extern void kn_pcm_gain_pan_s16_avx2(int16_t *out_lr,
                                     const int16_t *in_lr,
                                     size_t frame_count,
                                     float gain,
                                     float pan,
                                     int mix_add) __attribute__((weak));

extern void kn_rgba_premul_tonemap_avx2(uint8_t *out_rgba,
                                        const uint8_t *in_rgba,
                                        size_t pixel_count,
                                        float gain,
                                        int mode) __attribute__((weak));

extern void kn_rgba_box_downsample2x_avx2(uint8_t *out_rgba,
                                          size_t out_stride_bytes,
                                          const uint8_t *in_rgba,
                                          size_t in_stride_bytes,
                                          size_t in_width,
                                          size_t in_height) __attribute__((weak));

extern void kn_rgba_flip_y_avx2(uint8_t *out_rgba,
                                const uint8_t *in_rgba,
                                size_t width,
                                size_t height) __attribute__((weak));

extern void kn_aabb_bounds_pts_avx2(float out_min[3],
                                    float out_max[3],
                                    const float *pts,
                                    size_t stride_bytes,
                                    size_t count) __attribute__((weak));

extern void kn_vec3_normalize_batch_avx2(float *out_xyz,
                                         const float *in_xyz,
                                         size_t count) __attribute__((weak));

extern void kn_mat4_mul_batch_avx2(float *out,
                                   const float *a,
                                   const float *b,
                                   size_t count,
                                   int broadcast_a) __attribute__((weak));

extern void kn_vec3_cross_batch_avx2(float *out_xyz,
                                     const float *a_xyz,
                                     const float *b_xyz,
                                     size_t count) __attribute__((weak));

extern void kn_mat4_transpose4_avx2(float out[64],
                                    const float in[64]) __attribute__((weak));

extern void kn_mat4_trs_batch_avx2(float *out_mats,
                                   const float *trans,
                                   const float *quats,
                                   const float *scales,
                                   size_t count) __attribute__((weak));

extern void kn_aabb_merge_batch_avx2(float out_min[3],
                                     float out_max[3],
                                     const float *in_boxes,
                                     size_t stride_bytes,
                                     size_t count) __attribute__((weak));

extern void kn_vec4_dot_batch_avx2(float *out,
                                   const float *a,
                                   const float *b,
                                   size_t count,
                                   int broadcast_b) __attribute__((weak));

extern void kn_vec3_scale_add_batch_avx2(float *out_xyz,
                                         const float *a_xyz,
                                         const float *b_xyz,
                                         float s,
                                         size_t count) __attribute__((weak));

extern uint32_t kn_ray_sphere4_avx2(const float orig[3],
                                    const float dir[3],
                                    float t_max,
                                    const float cx[4],
                                    const float cy[4],
                                    const float cz[4],
                                    const float r[4],
                                    float out_t[4]) __attribute__((weak));

extern void kn_rgba_blend_over_avx2(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_over_premul_avx2(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count) __attribute__((weak));

extern void kn_rgba_swizzle_bgra_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_fill_u32_avx2(uint8_t *dst_rgba,
                                  uint32_t rgba_u32,
                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_unpremul_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_bilinear_row_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t dst_width,
                                      size_t src_width,
                                      uint32_t u_start_q16,
                                      uint32_t u_step_q16) __attribute__((weak));

extern void kn_rgba_blur_h3_avx2(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t width,
                                 size_t height) __attribute__((weak));

extern void kn_rgba_gray_luma_avx2(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_gamma_lut_avx2(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count,
                                   const uint8_t lut[256]) __attribute__((weak));

extern void kn_rgba_blur_v3_avx2(uint8_t *dst_rgba,
                                 const uint8_t *row_prev,
                                 const uint8_t *row_curr,
                                 const uint8_t *row_next,
                                 size_t width) __attribute__((weak));

extern void kn_rgba_add_sat_avx2(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_lerp_u8_avx2(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 uint8_t t,
                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_mul_tint_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  const uint8_t tint[4],
                                  size_t pixel_count) __attribute__((weak));

extern void kn_vec2_dot_batch_avx2(float *out,
                                   const float *a,
                                   const float *b,
                                   size_t count) __attribute__((weak));

extern void kn_rgba_alpha_scale_avx2(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     uint8_t scale,
                                     size_t pixel_count) __attribute__((weak));

extern void kn_vec2_len_sq_batch_avx2(float *out,
                                      const float *v,
                                      size_t count) __attribute__((weak));

extern void kn_rgba_invert_rgb_avx2(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) __attribute__((weak));

extern void kn_vec2_norm_batch_avx2(float *out,
                                    const float *v,
                                    size_t count) __attribute__((weak));

extern void kn_rgba_threshold_alpha_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         uint8_t thresh,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_vec2_lerp_batch_avx2(float *out,
                                    const float *a,
                                    const float *b,
                                    float t,
                                    size_t count) __attribute__((weak));

extern void kn_rgba_set_alpha_avx2(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count) __attribute__((weak));

extern void kn_vec3_scale_batch_avx2(float *out,
                                     const float *v,
                                     float s,
                                     size_t count) __attribute__((weak));

extern void kn_rgba_brightness_bias_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         int delta,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_vec3_add_batch_avx2(float *out,
                                   const float *a,
                                   const float *b,
                                   size_t count) __attribute__((weak));

extern void kn_rgba_channel_max_rgb_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_vec3_sub_batch_avx2(float *out,
                                   const float *a,
                                   const float *b,
                                   size_t count) __attribute__((weak));

extern void kn_rgba_channel_min_rgb_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_rgba_sub_sat_avx2(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_abs_diff_avx2(uint8_t *dst_rgba,
                                  const uint8_t *a_rgba,
                                  const uint8_t *b_rgba,
                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_avg_u8_avx2(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_max_avx2(uint8_t *dst_rgba,
                                   const uint8_t *a_rgba,
                                   const uint8_t *b_rgba,
                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_min_avx2(uint8_t *dst_rgba,
                                   const uint8_t *a_rgba,
                                   const uint8_t *b_rgba,
                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_multiply_u8_avx2(uint8_t *dst_rgba,
                                     const uint8_t *a_rgba,
                                     const uint8_t *b_rgba,
                                     size_t pixel_count) __attribute__((weak));

extern void kn_rgba_screen_u8_avx2(uint8_t *dst_rgba,
                                   const uint8_t *a_rgba,
                                   const uint8_t *b_rgba,
                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_overlay_u8_avx2(uint8_t *dst_rgba,
                                    const uint8_t *a_rgba,
                                    const uint8_t *b_rgba,
                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_hard_light_u8_avx2(uint8_t *dst_rgba,
                                       const uint8_t *a_rgba,
                                       const uint8_t *b_rgba,
                                       size_t pixel_count) __attribute__((weak));

extern void kn_rgba_exclusion_u8_avx2(uint8_t *dst_rgba,
                                      const uint8_t *a_rgba,
                                      const uint8_t *b_rgba,
                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_clamp_u8_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  uint8_t lo,
                                  uint8_t hi,
                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_premul_over_const_alpha_avx2(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_permute_avx2(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 uint8_t p0,
                                 uint8_t p1,
                                 uint8_t p2,
                                 uint8_t p3,
                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_copy_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_invert_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_copy_alpha_only_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_rgba_fill_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                             uint8_t r,
                                             uint8_t g,
                                             uint8_t b,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_soft_mask_u8_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      const uint8_t *mask,
                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_premul_alpha_const_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_add_alpha_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_rgba_lerp_alpha_avx2(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_add_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_rgba_lerp_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t t,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_sub_alpha_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_sub_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_multiply_alpha_avx2(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_screen_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_darken_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_lighten_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_difference_alpha_avx2(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_exclusion_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_overlay_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_hard_light_alpha_avx2(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_average_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_negation_alpha_avx2(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_burn_alpha_avx2(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_dodge_alpha_avx2(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_light_alpha_avx2(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_pin_light_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_hard_mix_alpha_avx2(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_phoenix_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_grain_extract_alpha_avx2(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_grain_merge_alpha_avx2(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_multiply_const_alpha_avx2(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_screen_const_alpha_avx2(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_difference_const_alpha_avx2(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_exclusion_const_alpha_avx2(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_darken_const_alpha_avx2(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_lighten_const_alpha_avx2(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_overlay_const_alpha_avx2(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_hard_light_const_alpha_avx2(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_average_const_alpha_avx2(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_negation_const_alpha_avx2(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_burn_const_alpha_avx2(uint8_t *dst_rgba,
                                                       const uint8_t *src_rgba,
                                                       uint8_t alpha,
                                                       size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_dodge_const_alpha_avx2(uint8_t *dst_rgba,
                                                        const uint8_t *src_rgba,
                                                        uint8_t alpha,
                                                        size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_grain_extract_const_alpha_avx2(uint8_t *dst_rgba,
                                                         const uint8_t *src_rgba,
                                                         uint8_t alpha,
                                                         size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_grain_merge_const_alpha_avx2(uint8_t *dst_rgba,
                                                       const uint8_t *src_rgba,
                                                       uint8_t alpha,
                                                       size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_hard_mix_const_alpha_avx2(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_phoenix_const_alpha_avx2(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_linear_light_const_alpha_avx2(uint8_t *dst_rgba,
                                                        const uint8_t *src_rgba,
                                                        uint8_t alpha,
                                                        size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_pin_light_const_alpha_avx2(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_max_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_rgba_blend_min_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count) __attribute__((weak));

extern void kn_vec4_scale_batch_avx2(float *out_xyzw,
                                     const float *in_xyzw,
                                     float scale,
                                     size_t count) __attribute__((weak));

extern void kn_vec4_lerp_batch_avx2(float *out_xyzw,
                                    const float *a_xyzw,
                                    const float *b_xyzw,
                                    float t,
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

static int kn_client_asm_use_avx2_tri4(void) {
    return kn_bvh_ray_tri4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_mat34_pts4(void) {
    return kn_mat34_xform_pts4_avx2 != NULL && kn_client_asm_has_avx2_fma();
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

static int kn_client_asm_use_avx2_pcm_gain_pan(void) {
    return kn_pcm_gain_pan_s16_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_tonemap(void) {
    return kn_rgba_premul_tonemap_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_downsample(void) {
    return kn_rgba_box_downsample2x_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_flip_y(void) {
    return kn_rgba_flip_y_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_aabb_bounds(void) {
    return kn_aabb_bounds_pts_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_norm(void) {
    return kn_vec3_normalize_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_mat4_mul(void) {
    return kn_mat4_mul_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_cross(void) {
    return kn_vec3_cross_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_mat4_transpose4(void) {
    return kn_mat4_transpose4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_mat4_trs(void) {
    return kn_mat4_trs_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_aabb_merge(void) {
    return kn_aabb_merge_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec4_dot(void) {
    return kn_vec4_dot_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_scale_add(void) {
    return kn_vec3_scale_add_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_ray_sphere4(void) {
    return kn_ray_sphere4_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_over(void) {
    return kn_rgba_blend_over_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_over_premul(void) {
    return kn_rgba_blend_over_premul_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_swizzle_bgra(void) {
    return kn_rgba_swizzle_bgra_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_fill_u32(void) {
    return kn_rgba_fill_u32_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_unpremul(void) {
    return kn_rgba_unpremul_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_bilinear_row(void) {
    return kn_rgba_bilinear_row_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blur_h3(void) {
    return kn_rgba_blur_h3_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_gray_luma(void) {
    return kn_rgba_gray_luma_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_gamma_lut(void) {
    return kn_rgba_gamma_lut_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blur_v3(void) {
    return kn_rgba_blur_v3_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_add_sat(void) {
    return kn_rgba_add_sat_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_lerp_u8(void) {
    return kn_rgba_lerp_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_mul_tint(void) {
    return kn_rgba_mul_tint_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec2_dot(void) {
    return kn_vec2_dot_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_alpha_scale(void) {
    return kn_rgba_alpha_scale_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec2_len_sq(void) {
    return kn_vec2_len_sq_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_invert_rgb(void) {
    return kn_rgba_invert_rgb_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec2_norm(void) {
    return kn_vec2_norm_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_threshold_alpha(void) {
    return kn_rgba_threshold_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec2_lerp(void) {
    return kn_vec2_lerp_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_set_alpha(void) {
    return kn_rgba_set_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_scale(void) {
    return kn_vec3_scale_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_brightness_bias(void) {
    return kn_rgba_brightness_bias_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_add(void) {
    return kn_vec3_add_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_channel_max_rgb(void) {
    return kn_rgba_channel_max_rgb_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec3_sub(void) {
    return kn_vec3_sub_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_channel_min_rgb(void) {
    return kn_rgba_channel_min_rgb_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_sub_sat(void) {
    return kn_rgba_sub_sat_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_abs_diff(void) {
    return kn_rgba_abs_diff_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_avg_u8(void) {
    return kn_rgba_avg_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_max(void) {
    return kn_rgba_blend_max_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_min(void) {
    return kn_rgba_blend_min_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_multiply_u8(void) {
    return kn_rgba_multiply_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_screen_u8(void) {
    return kn_rgba_screen_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_overlay_u8(void) {
    return kn_rgba_overlay_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_hard_light_u8(void) {
    return kn_rgba_hard_light_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_exclusion_u8(void) {
    return kn_rgba_exclusion_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_clamp_u8(void) {
    return kn_rgba_clamp_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_premul_over_const_alpha(void) {
    return kn_rgba_premul_over_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_permute(void) {
    return kn_rgba_permute_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_copy_rgb_keep_alpha(void) {
    return kn_rgba_copy_rgb_keep_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_invert_alpha(void) {
    return kn_rgba_invert_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_copy_alpha_only(void) {
    return kn_rgba_copy_alpha_only_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_fill_rgb_keep_alpha(void) {
    return kn_rgba_fill_rgb_keep_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_soft_mask_u8(void) {
    return kn_rgba_soft_mask_u8_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_premul_alpha_const(void) {
    return kn_rgba_premul_alpha_const_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_add_alpha(void) {
    return kn_rgba_blend_add_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_lerp_alpha(void) {
    return kn_rgba_lerp_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_add_const_alpha(void) {
    return kn_rgba_blend_add_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_lerp_rgb_keep_alpha(void) {
    return kn_rgba_lerp_rgb_keep_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_sub_alpha(void) {
    return kn_rgba_blend_sub_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_sub_const_alpha(void) {
    return kn_rgba_blend_sub_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_multiply_alpha(void) {
    return kn_rgba_blend_multiply_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_screen_alpha(void) {
    return kn_rgba_blend_screen_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_darken_alpha(void) {
    return kn_rgba_blend_darken_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_lighten_alpha(void) {
    return kn_rgba_blend_lighten_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_difference_alpha(void) {
    return kn_rgba_blend_difference_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_exclusion_alpha(void) {
    return kn_rgba_blend_exclusion_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_overlay_alpha(void) {
    return kn_rgba_blend_overlay_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_hard_light_alpha(void) {
    return kn_rgba_blend_hard_light_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_average_alpha(void) {
    return kn_rgba_blend_average_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_negation_alpha(void) {
    return kn_rgba_blend_negation_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_burn_alpha(void) {
    return kn_rgba_blend_linear_burn_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_dodge_alpha(void) {
    return kn_rgba_blend_linear_dodge_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_light_alpha(void) {
    return kn_rgba_blend_linear_light_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_pin_light_alpha(void) {
    return kn_rgba_blend_pin_light_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_hard_mix_alpha(void) {
    return kn_rgba_blend_hard_mix_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_phoenix_alpha(void) {
    return kn_rgba_blend_phoenix_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_grain_extract_alpha(void) {
    return kn_rgba_blend_grain_extract_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_grain_merge_alpha(void) {
    return kn_rgba_blend_grain_merge_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_multiply_const_alpha(void) {
    return kn_rgba_blend_multiply_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_screen_const_alpha(void) {
    return kn_rgba_blend_screen_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_difference_const_alpha(void) {
    return kn_rgba_blend_difference_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_exclusion_const_alpha(void) {
    return kn_rgba_blend_exclusion_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_darken_const_alpha(void) {
    return kn_rgba_blend_darken_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_lighten_const_alpha(void) {
    return kn_rgba_blend_lighten_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_overlay_const_alpha(void) {
    return kn_rgba_blend_overlay_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_hard_light_const_alpha(void) {
    return kn_rgba_blend_hard_light_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_average_const_alpha(void) {
    return kn_rgba_blend_average_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_negation_const_alpha(void) {
    return kn_rgba_blend_negation_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_burn_const_alpha(void) {
    return kn_rgba_blend_linear_burn_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_dodge_const_alpha(void) {
    return kn_rgba_blend_linear_dodge_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_grain_extract_const_alpha(void) {
    return kn_rgba_blend_grain_extract_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_grain_merge_const_alpha(void) {
    return kn_rgba_blend_grain_merge_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_hard_mix_const_alpha(void) {
    return kn_rgba_blend_hard_mix_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_phoenix_const_alpha(void) {
    return kn_rgba_blend_phoenix_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_linear_light_const_alpha(void) {
    return kn_rgba_blend_linear_light_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_pin_light_const_alpha(void) {
    return kn_rgba_blend_pin_light_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_max_const_alpha(void) {
    return kn_rgba_blend_max_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_rgba_blend_min_const_alpha(void) {
    return kn_rgba_blend_min_const_alpha_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec4_scale_batch(void) {
    return kn_vec4_scale_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
}

static int kn_client_asm_use_avx2_vec4_lerp_batch(void) {
    return kn_vec4_lerp_batch_avx2 != NULL && kn_client_asm_has_avx2_fma();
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
        kn_client_asm_use_avx2_slab() && kn_client_asm_use_avx2_tri4() &&
        kn_client_asm_use_avx2_mat34_pts4() && kn_client_asm_use_avx2_skin_blend() &&
        kn_client_asm_use_avx2_vfx_step() && kn_client_asm_use_avx2_gltf_skin() &&
        kn_client_asm_use_avx2_pcm_gain_pan() && kn_client_asm_use_avx2_rgba_tonemap() &&
        kn_client_asm_use_avx2_rgba_downsample() && kn_client_asm_use_avx2_rgba_flip_y() &&
        kn_client_asm_use_avx2_aabb_bounds() && kn_client_asm_use_avx2_vec3_norm() &&
        kn_client_asm_use_avx2_mat4_mul() && kn_client_asm_use_avx2_vec3_cross() &&
        kn_client_asm_use_avx2_mat4_transpose4() && kn_client_asm_use_avx2_mat4_trs() &&
        kn_client_asm_use_avx2_aabb_merge() && kn_client_asm_use_avx2_vec4_dot() &&
        kn_client_asm_use_avx2_vec3_scale_add() && kn_client_asm_use_avx2_ray_sphere4() &&
        kn_client_asm_use_avx2_rgba_blend_over() && kn_client_asm_use_avx2_rgba_blend_over_premul() &&
        kn_client_asm_use_avx2_rgba_swizzle_bgra() &&
        kn_client_asm_use_avx2_rgba_fill_u32() && kn_client_asm_use_avx2_rgba_unpremul() &&
        kn_client_asm_use_avx2_rgba_bilinear_row() &&
        kn_client_asm_use_avx2_rgba_blur_h3() &&
        kn_client_asm_use_avx2_rgba_gray_luma() &&
        kn_client_asm_use_avx2_rgba_gamma_lut() &&
        kn_client_asm_use_avx2_rgba_blur_v3() &&
        kn_client_asm_use_avx2_rgba_add_sat() &&
        kn_client_asm_use_avx2_rgba_lerp_u8() &&
        kn_client_asm_use_avx2_rgba_mul_tint() &&
        kn_client_asm_use_avx2_vec2_dot() &&
        kn_client_asm_use_avx2_rgba_alpha_scale() &&
        kn_client_asm_use_avx2_vec2_len_sq() &&
        kn_client_asm_use_avx2_rgba_invert_rgb() &&
        kn_client_asm_use_avx2_vec2_norm() &&
        kn_client_asm_use_avx2_rgba_threshold_alpha() &&
        kn_client_asm_use_avx2_vec2_lerp() &&
        kn_client_asm_use_avx2_rgba_set_alpha() &&
        kn_client_asm_use_avx2_vec3_scale() &&
        kn_client_asm_use_avx2_rgba_brightness_bias() &&
        kn_client_asm_use_avx2_vec3_add() &&
        kn_client_asm_use_avx2_rgba_channel_max_rgb() &&
        kn_client_asm_use_avx2_vec3_sub() &&
        kn_client_asm_use_avx2_rgba_channel_min_rgb() &&
        kn_client_asm_use_avx2_rgba_sub_sat() &&
        kn_client_asm_use_avx2_rgba_abs_diff() &&
        kn_client_asm_use_avx2_rgba_avg_u8() &&
        kn_client_asm_use_avx2_rgba_multiply_u8() &&
        kn_client_asm_use_avx2_rgba_screen_u8() &&
        kn_client_asm_use_avx2_rgba_overlay_u8() &&
        kn_client_asm_use_avx2_rgba_hard_light_u8() &&
        kn_client_asm_use_avx2_rgba_exclusion_u8() &&
        kn_client_asm_use_avx2_rgba_clamp_u8() &&
        kn_client_asm_use_avx2_rgba_premul_over_const_alpha() &&
        kn_client_asm_use_avx2_rgba_permute() &&
        kn_client_asm_use_avx2_rgba_copy_rgb_keep_alpha() &&
        kn_client_asm_use_avx2_rgba_invert_alpha() &&
        kn_client_asm_use_avx2_rgba_copy_alpha_only() &&
        kn_client_asm_use_avx2_rgba_fill_rgb_keep_alpha()) {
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

uint32_t kn_bvh_ray_tri4(const float orig[3],
                         const float dir[3],
                         float t_max,
                         int double_sided,
                         const float *tris,
                         size_t tri_count,
                         float *out_t,
                         float *out_u,
                         float *out_w,
                         float out_normal[3],
                         int *out_index) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_tri4()) {
        return kn_bvh_ray_tri4_avx2(orig, dir, t_max, double_sided, tris, tri_count,
                                    out_t, out_u, out_w, out_normal, out_index);
    }
    return kn_bvh_ray_tri4_scalar(orig, dir, t_max, double_sided, tris, tri_count,
                                  out_t, out_u, out_w, out_normal, out_index);
#elif defined(__wasm_simd128__)
    return kn_bvh_ray_tri4_wasm_simd(orig, dir, t_max, double_sided, tris, tri_count,
                                     out_t, out_u, out_w, out_normal, out_index);
#else
    return kn_bvh_ray_tri4_scalar(orig, dir, t_max, double_sided, tris, tri_count,
                                  out_t, out_u, out_w, out_normal, out_index);
#endif
}

void kn_mat34_xform_pts4(float out_xyz[12],
                         const float mat34[12],
                         const float in_xyz[12]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_mat34_pts4()) {
        kn_mat34_xform_pts4_avx2(out_xyz, mat34, in_xyz);
        return;
    }
    kn_mat34_xform_pts4_scalar(out_xyz, mat34, in_xyz);
#elif defined(__wasm_simd128__)
    kn_mat34_xform_pts4_wasm_simd(out_xyz, mat34, in_xyz);
#else
    kn_mat34_xform_pts4_scalar(out_xyz, mat34, in_xyz);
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

void kn_pcm_gain_pan_s16(int16_t *out_lr,
                         const int16_t *in_lr,
                         size_t frame_count,
                         float gain,
                         float pan,
                         int mix_add) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_pcm_gain_pan()) {
        kn_pcm_gain_pan_s16_avx2(out_lr, in_lr, frame_count, gain, pan, mix_add);
        return;
    }
    kn_pcm_gain_pan_s16_scalar(out_lr, in_lr, frame_count, gain, pan, mix_add);
#elif defined(__wasm_simd128__)
    kn_pcm_gain_pan_s16_wasm_simd(out_lr, in_lr, frame_count, gain, pan, mix_add);
#else
    kn_pcm_gain_pan_s16_scalar(out_lr, in_lr, frame_count, gain, pan, mix_add);
#endif
}

void kn_rgba_premul_tonemap(uint8_t *out_rgba,
                            const uint8_t *in_rgba,
                            size_t pixel_count,
                            float gain,
                            int mode) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_tonemap()) {
        kn_rgba_premul_tonemap_avx2(out_rgba, in_rgba, pixel_count, gain, mode);
        return;
    }
    kn_rgba_premul_tonemap_scalar(out_rgba, in_rgba, pixel_count, gain, mode);
#elif defined(__wasm_simd128__)
    kn_rgba_premul_tonemap_wasm_simd(out_rgba, in_rgba, pixel_count, gain, mode);
#else
    kn_rgba_premul_tonemap_scalar(out_rgba, in_rgba, pixel_count, gain, mode);
#endif
}

void kn_rgba_box_downsample2x(uint8_t *out_rgba,
                              size_t out_stride_bytes,
                              const uint8_t *in_rgba,
                              size_t in_stride_bytes,
                              size_t in_width,
                              size_t in_height) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_downsample()) {
        kn_rgba_box_downsample2x_avx2(out_rgba, out_stride_bytes,
                                      in_rgba, in_stride_bytes,
                                      in_width, in_height);
        return;
    }
    kn_rgba_box_downsample2x_scalar(out_rgba, out_stride_bytes,
                                    in_rgba, in_stride_bytes,
                                    in_width, in_height);
#elif defined(__wasm_simd128__)
    kn_rgba_box_downsample2x_wasm_simd(out_rgba, out_stride_bytes,
                                       in_rgba, in_stride_bytes,
                                       in_width, in_height);
#else
    kn_rgba_box_downsample2x_scalar(out_rgba, out_stride_bytes,
                                    in_rgba, in_stride_bytes,
                                    in_width, in_height);
#endif
}

void kn_rgba_flip_y(uint8_t *out_rgba,
                    const uint8_t *in_rgba,
                    size_t width,
                    size_t height) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_flip_y()) {
        kn_rgba_flip_y_avx2(out_rgba, in_rgba, width, height);
        return;
    }
    kn_rgba_flip_y_scalar(out_rgba, in_rgba, width, height);
#elif defined(__wasm_simd128__)
    kn_rgba_flip_y_wasm_simd(out_rgba, in_rgba, width, height);
#else
    kn_rgba_flip_y_scalar(out_rgba, in_rgba, width, height);
#endif
}

void kn_aabb_bounds_pts(float out_min[3],
                        float out_max[3],
                        const float *pts,
                        size_t stride_bytes,
                        size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_aabb_bounds()) {
        kn_aabb_bounds_pts_avx2(out_min, out_max, pts, stride_bytes, count);
        return;
    }
    kn_aabb_bounds_pts_scalar(out_min, out_max, pts, stride_bytes, count);
#elif defined(__wasm_simd128__)
    kn_aabb_bounds_pts_wasm_simd(out_min, out_max, pts, stride_bytes, count);
#else
    kn_aabb_bounds_pts_scalar(out_min, out_max, pts, stride_bytes, count);
#endif
}

void kn_vec3_normalize_batch(float *out_xyz,
                             const float *in_xyz,
                             size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_norm()) {
        kn_vec3_normalize_batch_avx2(out_xyz, in_xyz, count);
        return;
    }
    kn_vec3_normalize_batch_scalar(out_xyz, in_xyz, count);
#elif defined(__wasm_simd128__)
    kn_vec3_normalize_batch_wasm_simd(out_xyz, in_xyz, count);
#else
    kn_vec3_normalize_batch_scalar(out_xyz, in_xyz, count);
#endif
}

void kn_mat4_mul_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count,
                       int broadcast_a) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_mat4_mul()) {
        kn_mat4_mul_batch_avx2(out, a, b, count, broadcast_a);
        return;
    }
    kn_mat4_mul_batch_scalar(out, a, b, count, broadcast_a);
#elif defined(__wasm_simd128__)
    kn_mat4_mul_batch_wasm_simd(out, a, b, count, broadcast_a);
#else
    kn_mat4_mul_batch_scalar(out, a, b, count, broadcast_a);
#endif
}

void kn_vec3_cross_batch(float *out_xyz,
                         const float *a_xyz,
                         const float *b_xyz,
                         size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_cross()) {
        kn_vec3_cross_batch_avx2(out_xyz, a_xyz, b_xyz, count);
        return;
    }
    kn_vec3_cross_batch_scalar(out_xyz, a_xyz, b_xyz, count);
#elif defined(__wasm_simd128__)
    kn_vec3_cross_batch_wasm_simd(out_xyz, a_xyz, b_xyz, count);
#else
    kn_vec3_cross_batch_scalar(out_xyz, a_xyz, b_xyz, count);
#endif
}

void kn_mat4_transpose4(float out[64],
                        const float in[64]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_mat4_transpose4()) {
        kn_mat4_transpose4_avx2(out, in);
        return;
    }
    kn_mat4_transpose4_scalar(out, in);
#elif defined(__wasm_simd128__)
    kn_mat4_transpose4_wasm_simd(out, in);
#else
    kn_mat4_transpose4_scalar(out, in);
#endif
}

void kn_mat4_trs_batch(float *out_mats,
                       const float *trans,
                       const float *quats,
                       const float *scales,
                       size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_mat4_trs()) {
        kn_mat4_trs_batch_avx2(out_mats, trans, quats, scales, count);
        return;
    }
    kn_mat4_trs_batch_scalar(out_mats, trans, quats, scales, count);
#elif defined(__wasm_simd128__)
    kn_mat4_trs_batch_wasm_simd(out_mats, trans, quats, scales, count);
#else
    kn_mat4_trs_batch_scalar(out_mats, trans, quats, scales, count);
#endif
}

void kn_aabb_merge_batch(float out_min[3],
                         float out_max[3],
                         const float *in_boxes,
                         size_t stride_bytes,
                         size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_aabb_merge()) {
        kn_aabb_merge_batch_avx2(out_min, out_max, in_boxes, stride_bytes, count);
        return;
    }
    kn_aabb_merge_batch_scalar(out_min, out_max, in_boxes, stride_bytes, count);
#elif defined(__wasm_simd128__)
    kn_aabb_merge_batch_wasm_simd(out_min, out_max, in_boxes, stride_bytes, count);
#else
    kn_aabb_merge_batch_scalar(out_min, out_max, in_boxes, stride_bytes, count);
#endif
}

void kn_vec4_dot_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count,
                       int broadcast_b) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec4_dot()) {
        kn_vec4_dot_batch_avx2(out, a, b, count, broadcast_b);
        return;
    }
    kn_vec4_dot_batch_scalar(out, a, b, count, broadcast_b);
#elif defined(__wasm_simd128__)
    kn_vec4_dot_batch_wasm_simd(out, a, b, count, broadcast_b);
#else
    kn_vec4_dot_batch_scalar(out, a, b, count, broadcast_b);
#endif
}

void kn_vec3_scale_add_batch(float *out_xyz,
                             const float *a_xyz,
                             const float *b_xyz,
                             float s,
                             size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_scale_add()) {
        kn_vec3_scale_add_batch_avx2(out_xyz, a_xyz, b_xyz, s, count);
        return;
    }
    kn_vec3_scale_add_batch_scalar(out_xyz, a_xyz, b_xyz, s, count);
#elif defined(__wasm_simd128__)
    kn_vec3_scale_add_batch_wasm_simd(out_xyz, a_xyz, b_xyz, s, count);
#else
    kn_vec3_scale_add_batch_scalar(out_xyz, a_xyz, b_xyz, s, count);
#endif
}

uint32_t kn_ray_sphere4(const float orig[3],
                        const float dir[3],
                        float t_max,
                        const float cx[4],
                        const float cy[4],
                        const float cz[4],
                        const float r[4],
                        float out_t[4]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_ray_sphere4()) {
        return kn_ray_sphere4_avx2(orig, dir, t_max, cx, cy, cz, r, out_t);
    }
    return kn_ray_sphere4_scalar(orig, dir, t_max, cx, cy, cz, r, out_t);
#elif defined(__wasm_simd128__)
    return kn_ray_sphere4_wasm_simd(orig, dir, t_max, cx, cy, cz, r, out_t);
#else
    return kn_ray_sphere4_scalar(orig, dir, t_max, cx, cy, cz, r, out_t);
#endif
}

void kn_rgba_blend_over(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_over()) {
        kn_rgba_blend_over_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_over_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_over_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_over_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_over_premul(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_over_premul()) {
        kn_rgba_blend_over_premul_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_over_premul_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_over_premul_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_over_premul_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_swizzle_bgra(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_swizzle_bgra()) {
        kn_rgba_swizzle_bgra_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_swizzle_bgra_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_swizzle_bgra_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_swizzle_bgra_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_fill_u32(uint8_t *dst_rgba,
                      uint32_t rgba_u32,
                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_fill_u32()) {
        kn_rgba_fill_u32_avx2(dst_rgba, rgba_u32, pixel_count);
        return;
    }
    kn_rgba_fill_u32_scalar(dst_rgba, rgba_u32, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_fill_u32_wasm_simd(dst_rgba, rgba_u32, pixel_count);
#else
    kn_rgba_fill_u32_scalar(dst_rgba, rgba_u32, pixel_count);
#endif
}

void kn_rgba_unpremul(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_unpremul()) {
        kn_rgba_unpremul_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_unpremul_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_unpremul_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_unpremul_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_bilinear_row(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t dst_width,
                          size_t src_width,
                          uint32_t u_start_q16,
                          uint32_t u_step_q16) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_bilinear_row()) {
        kn_rgba_bilinear_row_avx2(dst_rgba, src_rgba, dst_width, src_width, u_start_q16, u_step_q16);
        return;
    }
    kn_rgba_bilinear_row_scalar(dst_rgba, src_rgba, dst_width, src_width, u_start_q16, u_step_q16);
#elif defined(__wasm_simd128__)
    kn_rgba_bilinear_row_wasm_simd(dst_rgba, src_rgba, dst_width, src_width, u_start_q16, u_step_q16);
#else
    kn_rgba_bilinear_row_scalar(dst_rgba, src_rgba, dst_width, src_width, u_start_q16, u_step_q16);
#endif
}

void kn_rgba_blur_h3(uint8_t *dst_rgba,
                     const uint8_t *src_rgba,
                     size_t width,
                     size_t height) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blur_h3()) {
        kn_rgba_blur_h3_avx2(dst_rgba, src_rgba, width, height);
        return;
    }
    kn_rgba_blur_h3_scalar(dst_rgba, src_rgba, width, height);
#elif defined(__wasm_simd128__)
    kn_rgba_blur_h3_wasm_simd(dst_rgba, src_rgba, width, height);
#else
    kn_rgba_blur_h3_scalar(dst_rgba, src_rgba, width, height);
#endif
}

void kn_rgba_gray_luma(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_gray_luma()) {
        kn_rgba_gray_luma_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_gray_luma_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_gray_luma_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_gray_luma_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_gamma_lut(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       size_t pixel_count,
                       const uint8_t lut[256]) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_gamma_lut()) {
        kn_rgba_gamma_lut_avx2(dst_rgba, src_rgba, pixel_count, lut);
        return;
    }
    kn_rgba_gamma_lut_scalar(dst_rgba, src_rgba, pixel_count, lut);
#elif defined(__wasm_simd128__)
    kn_rgba_gamma_lut_wasm_simd(dst_rgba, src_rgba, pixel_count, lut);
#else
    kn_rgba_gamma_lut_scalar(dst_rgba, src_rgba, pixel_count, lut);
#endif
}

void kn_rgba_blur_v3(uint8_t *dst_rgba,
                     const uint8_t *row_prev,
                     const uint8_t *row_curr,
                     const uint8_t *row_next,
                     size_t width) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blur_v3()) {
        kn_rgba_blur_v3_avx2(dst_rgba, row_prev, row_curr, row_next, width);
        return;
    }
    kn_rgba_blur_v3_scalar(dst_rgba, row_prev, row_curr, row_next, width);
#elif defined(__wasm_simd128__)
    kn_rgba_blur_v3_wasm_simd(dst_rgba, row_prev, row_curr, row_next, width);
#else
    kn_rgba_blur_v3_scalar(dst_rgba, row_prev, row_curr, row_next, width);
#endif
}

void kn_rgba_add_sat(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_add_sat()) {
        kn_rgba_add_sat_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_add_sat_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_add_sat_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_add_sat_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_lerp_u8(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     uint8_t t,
                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_lerp_u8()) {
        kn_rgba_lerp_u8_avx2(dst_rgba, a_rgba, b_rgba, t, pixel_count);
        return;
    }
    kn_rgba_lerp_u8_scalar(dst_rgba, a_rgba, b_rgba, t, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_lerp_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, t, pixel_count);
#else
    kn_rgba_lerp_u8_scalar(dst_rgba, a_rgba, b_rgba, t, pixel_count);
#endif
}

void kn_rgba_mul_tint(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      const uint8_t tint[4],
                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_mul_tint()) {
        kn_rgba_mul_tint_avx2(dst_rgba, src_rgba, tint, pixel_count);
        return;
    }
    kn_rgba_mul_tint_scalar(dst_rgba, src_rgba, tint, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_mul_tint_wasm_simd(dst_rgba, src_rgba, tint, pixel_count);
#else
    kn_rgba_mul_tint_scalar(dst_rgba, src_rgba, tint, pixel_count);
#endif
}

void kn_vec2_dot_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec2_dot()) {
        kn_vec2_dot_batch_avx2(out, a, b, count);
        return;
    }
    kn_vec2_dot_batch_scalar(out, a, b, count);
#elif defined(__wasm_simd128__)
    kn_vec2_dot_batch_wasm_simd(out, a, b, count);
#else
    kn_vec2_dot_batch_scalar(out, a, b, count);
#endif
}

void kn_rgba_alpha_scale(uint8_t *dst_rgba,
                         const uint8_t *src_rgba,
                         uint8_t scale,
                         size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_alpha_scale()) {
        kn_rgba_alpha_scale_avx2(dst_rgba, src_rgba, scale, pixel_count);
        return;
    }
    kn_rgba_alpha_scale_scalar(dst_rgba, src_rgba, scale, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_alpha_scale_wasm_simd(dst_rgba, src_rgba, scale, pixel_count);
#else
    kn_rgba_alpha_scale_scalar(dst_rgba, src_rgba, scale, pixel_count);
#endif
}

void kn_vec2_len_sq_batch(float *out,
                          const float *v,
                          size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec2_len_sq()) {
        kn_vec2_len_sq_batch_avx2(out, v, count);
        return;
    }
    kn_vec2_len_sq_batch_scalar(out, v, count);
#elif defined(__wasm_simd128__)
    kn_vec2_len_sq_batch_wasm_simd(out, v, count);
#else
    kn_vec2_len_sq_batch_scalar(out, v, count);
#endif
}

void kn_rgba_invert_rgb(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_invert_rgb()) {
        kn_rgba_invert_rgb_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_invert_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_invert_rgb_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_invert_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_vec2_norm_batch(float *out,
                        const float *v,
                        size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec2_norm()) {
        kn_vec2_norm_batch_avx2(out, v, count);
        return;
    }
    kn_vec2_norm_batch_scalar(out, v, count);
#elif defined(__wasm_simd128__)
    kn_vec2_norm_batch_wasm_simd(out, v, count);
#else
    kn_vec2_norm_batch_scalar(out, v, count);
#endif
}

void kn_rgba_threshold_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             uint8_t thresh,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_threshold_alpha()) {
        kn_rgba_threshold_alpha_avx2(dst_rgba, src_rgba, thresh, pixel_count);
        return;
    }
    kn_rgba_threshold_alpha_scalar(dst_rgba, src_rgba, thresh, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_threshold_alpha_wasm_simd(dst_rgba, src_rgba, thresh, pixel_count);
#else
    kn_rgba_threshold_alpha_scalar(dst_rgba, src_rgba, thresh, pixel_count);
#endif
}

void kn_vec2_lerp_batch(float *out,
                        const float *a,
                        const float *b,
                        float t,
                        size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec2_lerp()) {
        kn_vec2_lerp_batch_avx2(out, a, b, t, count);
        return;
    }
    kn_vec2_lerp_batch_scalar(out, a, b, t, count);
#elif defined(__wasm_simd128__)
    kn_vec2_lerp_batch_wasm_simd(out, a, b, t, count);
#else
    kn_vec2_lerp_batch_scalar(out, a, b, t, count);
#endif
}

void kn_rgba_set_alpha(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       uint8_t alpha,
                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_set_alpha()) {
        kn_rgba_set_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_set_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_set_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_set_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_vec3_scale_batch(float *out,
                         const float *v,
                         float s,
                         size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_scale()) {
        kn_vec3_scale_batch_avx2(out, v, s, count);
        return;
    }
    kn_vec3_scale_batch_scalar(out, v, s, count);
#elif defined(__wasm_simd128__)
    kn_vec3_scale_batch_wasm_simd(out, v, s, count);
#else
    kn_vec3_scale_batch_scalar(out, v, s, count);
#endif
}

void kn_rgba_brightness_bias(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             int delta,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_brightness_bias()) {
        kn_rgba_brightness_bias_avx2(dst_rgba, src_rgba, delta, pixel_count);
        return;
    }
    kn_rgba_brightness_bias_scalar(dst_rgba, src_rgba, delta, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_brightness_bias_wasm_simd(dst_rgba, src_rgba, delta, pixel_count);
#else
    kn_rgba_brightness_bias_scalar(dst_rgba, src_rgba, delta, pixel_count);
#endif
}

void kn_vec3_add_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_add()) {
        kn_vec3_add_batch_avx2(out, a, b, count);
        return;
    }
    kn_vec3_add_batch_scalar(out, a, b, count);
#elif defined(__wasm_simd128__)
    kn_vec3_add_batch_wasm_simd(out, a, b, count);
#else
    kn_vec3_add_batch_scalar(out, a, b, count);
#endif
}

void kn_rgba_channel_max_rgb(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_channel_max_rgb()) {
        kn_rgba_channel_max_rgb_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_channel_max_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_channel_max_rgb_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_channel_max_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_vec3_sub_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec3_sub()) {
        kn_vec3_sub_batch_avx2(out, a, b, count);
        return;
    }
    kn_vec3_sub_batch_scalar(out, a, b, count);
#elif defined(__wasm_simd128__)
    kn_vec3_sub_batch_wasm_simd(out, a, b, count);
#else
    kn_vec3_sub_batch_scalar(out, a, b, count);
#endif
}

void kn_rgba_channel_min_rgb(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_channel_min_rgb()) {
        kn_rgba_channel_min_rgb_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_channel_min_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_channel_min_rgb_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_channel_min_rgb_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_sub_sat(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_sub_sat()) {
        kn_rgba_sub_sat_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_sub_sat_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_sub_sat_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_sub_sat_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_abs_diff(uint8_t *dst_rgba,
                      const uint8_t *a_rgba,
                      const uint8_t *b_rgba,
                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_abs_diff()) {
        kn_rgba_abs_diff_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_abs_diff_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_abs_diff_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_abs_diff_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_avg_u8(uint8_t *dst_rgba,
                    const uint8_t *a_rgba,
                    const uint8_t *b_rgba,
                    size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_avg_u8()) {
        kn_rgba_avg_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_avg_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_avg_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_avg_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_blend_max(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_max()) {
        kn_rgba_blend_max_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_max_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_max_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_blend_max_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_blend_min(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_min()) {
        kn_rgba_blend_min_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_min_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_min_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_blend_min_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_multiply_u8(uint8_t *dst_rgba,
                         const uint8_t *a_rgba,
                         const uint8_t *b_rgba,
                         size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_multiply_u8()) {
        kn_rgba_multiply_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_multiply_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_multiply_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_multiply_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_screen_u8(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_screen_u8()) {
        kn_rgba_screen_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_screen_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_screen_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_screen_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_overlay_u8(uint8_t *dst_rgba,
                        const uint8_t *a_rgba,
                        const uint8_t *b_rgba,
                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_overlay_u8()) {
        kn_rgba_overlay_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_overlay_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_overlay_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_overlay_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_hard_light_u8(uint8_t *dst_rgba,
                           const uint8_t *a_rgba,
                           const uint8_t *b_rgba,
                           size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_hard_light_u8()) {
        kn_rgba_hard_light_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_hard_light_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_hard_light_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_hard_light_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_exclusion_u8(uint8_t *dst_rgba,
                          const uint8_t *a_rgba,
                          const uint8_t *b_rgba,
                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_exclusion_u8()) {
        kn_rgba_exclusion_u8_avx2(dst_rgba, a_rgba, b_rgba, pixel_count);
        return;
    }
    kn_rgba_exclusion_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_exclusion_u8_wasm_simd(dst_rgba, a_rgba, b_rgba, pixel_count);
#else
    kn_rgba_exclusion_u8_scalar(dst_rgba, a_rgba, b_rgba, pixel_count);
#endif
}

void kn_rgba_clamp_u8(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      uint8_t lo,
                      uint8_t hi,
                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_clamp_u8()) {
        kn_rgba_clamp_u8_avx2(dst_rgba, src_rgba, lo, hi, pixel_count);
        return;
    }
    kn_rgba_clamp_u8_scalar(dst_rgba, src_rgba, lo, hi, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_clamp_u8_wasm_simd(dst_rgba, src_rgba, lo, hi, pixel_count);
#else
    kn_rgba_clamp_u8_scalar(dst_rgba, src_rgba, lo, hi, pixel_count);
#endif
}

void kn_rgba_premul_over_const_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     uint8_t alpha,
                                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_premul_over_const_alpha()) {
        kn_rgba_premul_over_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_premul_over_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_premul_over_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_premul_over_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_permute(uint8_t *dst_rgba,
                     const uint8_t *src_rgba,
                     uint8_t p0,
                     uint8_t p1,
                     uint8_t p2,
                     uint8_t p3,
                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_permute()) {
        kn_rgba_permute_avx2(dst_rgba, src_rgba, p0, p1, p2, p3, pixel_count);
        return;
    }
    kn_rgba_permute_scalar(dst_rgba, src_rgba, p0, p1, p2, p3, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_permute_wasm_simd(dst_rgba, src_rgba, p0, p1, p2, p3, pixel_count);
#else
    kn_rgba_permute_scalar(dst_rgba, src_rgba, p0, p1, p2, p3, pixel_count);
#endif
}

void kn_rgba_copy_rgb_keep_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_copy_rgb_keep_alpha()) {
        kn_rgba_copy_rgb_keep_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_copy_rgb_keep_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_copy_rgb_keep_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_copy_rgb_keep_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_invert_alpha(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_invert_alpha()) {
        kn_rgba_invert_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_invert_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_invert_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_invert_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_copy_alpha_only(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_copy_alpha_only()) {
        kn_rgba_copy_alpha_only_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_copy_alpha_only_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_copy_alpha_only_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_copy_alpha_only_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_fill_rgb_keep_alpha(uint8_t *dst_rgba,
                                 uint8_t r,
                                 uint8_t g,
                                 uint8_t b,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_fill_rgb_keep_alpha()) {
        kn_rgba_fill_rgb_keep_alpha_avx2(dst_rgba, r, g, b, pixel_count);
        return;
    }
    kn_rgba_fill_rgb_keep_alpha_scalar(dst_rgba, r, g, b, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_fill_rgb_keep_alpha_wasm_simd(dst_rgba, r, g, b, pixel_count);
#else
    kn_rgba_fill_rgb_keep_alpha_scalar(dst_rgba, r, g, b, pixel_count);
#endif
}

void kn_rgba_soft_mask_u8(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          const uint8_t *mask,
                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_soft_mask_u8()) {
        kn_rgba_soft_mask_u8_avx2(dst_rgba, src_rgba, mask, pixel_count);
        return;
    }
    kn_rgba_soft_mask_u8_scalar(dst_rgba, src_rgba, mask, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_soft_mask_u8_wasm_simd(dst_rgba, src_rgba, mask, pixel_count);
#else
    kn_rgba_soft_mask_u8_scalar(dst_rgba, src_rgba, mask, pixel_count);
#endif
}

void kn_rgba_premul_alpha_const(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t alpha,
                                size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_premul_alpha_const()) {
        kn_rgba_premul_alpha_const_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_premul_alpha_const_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_premul_alpha_const_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_premul_alpha_const_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_add_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_add_alpha()) {
        kn_rgba_blend_add_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_add_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_add_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_add_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_lerp_alpha(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_lerp_alpha()) {
        kn_rgba_lerp_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_lerp_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_lerp_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_lerp_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_add_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_add_const_alpha()) {
        kn_rgba_blend_add_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_add_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_add_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_add_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_lerp_rgb_keep_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 uint8_t t,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_lerp_rgb_keep_alpha()) {
        kn_rgba_lerp_rgb_keep_alpha_avx2(dst_rgba, src_rgba, t, pixel_count);
        return;
    }
    kn_rgba_lerp_rgb_keep_alpha_scalar(dst_rgba, src_rgba, t, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_lerp_rgb_keep_alpha_wasm_simd(dst_rgba, src_rgba, t, pixel_count);
#else
    kn_rgba_lerp_rgb_keep_alpha_scalar(dst_rgba, src_rgba, t, pixel_count);
#endif
}

void kn_rgba_blend_sub_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_sub_alpha()) {
        kn_rgba_blend_sub_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_sub_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_sub_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_sub_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_sub_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_sub_const_alpha()) {
        kn_rgba_blend_sub_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_sub_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_sub_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_sub_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_multiply_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_multiply_alpha()) {
        kn_rgba_blend_multiply_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_multiply_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_multiply_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_multiply_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_screen_alpha(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_screen_alpha()) {
        kn_rgba_blend_screen_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_screen_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_screen_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_screen_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_darken_alpha(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_darken_alpha()) {
        kn_rgba_blend_darken_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_darken_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_darken_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_darken_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_lighten_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_lighten_alpha()) {
        kn_rgba_blend_lighten_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_lighten_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_lighten_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_lighten_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_difference_alpha(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_difference_alpha()) {
        kn_rgba_blend_difference_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_difference_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_difference_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_difference_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_exclusion_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_exclusion_alpha()) {
        kn_rgba_blend_exclusion_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_exclusion_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_exclusion_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_exclusion_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_overlay_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_overlay_alpha()) {
        kn_rgba_blend_overlay_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_overlay_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_overlay_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_overlay_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_hard_light_alpha(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_hard_light_alpha()) {
        kn_rgba_blend_hard_light_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_hard_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_hard_light_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_hard_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_average_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_average_alpha()) {
        kn_rgba_blend_average_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_average_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_average_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_average_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_negation_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_negation_alpha()) {
        kn_rgba_blend_negation_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_negation_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_negation_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_negation_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_linear_burn_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_burn_alpha()) {
        kn_rgba_blend_linear_burn_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_linear_burn_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_burn_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_linear_burn_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_linear_dodge_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_dodge_alpha()) {
        kn_rgba_blend_linear_dodge_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_linear_dodge_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_dodge_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_linear_dodge_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_linear_light_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_light_alpha()) {
        kn_rgba_blend_linear_light_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_linear_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_light_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_linear_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_pin_light_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_pin_light_alpha()) {
        kn_rgba_blend_pin_light_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_pin_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_pin_light_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_pin_light_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_hard_mix_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_hard_mix_alpha()) {
        kn_rgba_blend_hard_mix_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_hard_mix_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_hard_mix_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_hard_mix_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_phoenix_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_phoenix_alpha()) {
        kn_rgba_blend_phoenix_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_phoenix_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_phoenix_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_phoenix_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_grain_extract_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_grain_extract_alpha()) {
        kn_rgba_blend_grain_extract_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_grain_extract_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_grain_extract_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_grain_extract_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_grain_merge_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_grain_merge_alpha()) {
        kn_rgba_blend_grain_merge_alpha_avx2(dst_rgba, src_rgba, pixel_count);
        return;
    }
    kn_rgba_blend_grain_merge_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_grain_merge_alpha_wasm_simd(dst_rgba, src_rgba, pixel_count);
#else
    kn_rgba_blend_grain_merge_alpha_scalar(dst_rgba, src_rgba, pixel_count);
#endif
}

void kn_rgba_blend_multiply_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_multiply_const_alpha()) {
        kn_rgba_blend_multiply_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_multiply_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_multiply_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_multiply_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_screen_const_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      uint8_t alpha,
                                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_screen_const_alpha()) {
        kn_rgba_blend_screen_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_screen_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_screen_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_screen_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_difference_const_alpha(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_difference_const_alpha()) {
        kn_rgba_blend_difference_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_difference_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_difference_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_difference_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_exclusion_const_alpha(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         uint8_t alpha,
                                         size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_exclusion_const_alpha()) {
        kn_rgba_blend_exclusion_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_exclusion_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_exclusion_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_exclusion_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_darken_const_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      uint8_t alpha,
                                      size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_darken_const_alpha()) {
        kn_rgba_blend_darken_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_darken_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_darken_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_darken_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_lighten_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_lighten_const_alpha()) {
        kn_rgba_blend_lighten_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_lighten_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_lighten_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_lighten_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_overlay_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_overlay_const_alpha()) {
        kn_rgba_blend_overlay_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_overlay_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_overlay_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_overlay_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_hard_light_const_alpha(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_hard_light_const_alpha()) {
        kn_rgba_blend_hard_light_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_hard_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_hard_light_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_hard_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_average_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_average_const_alpha()) {
        kn_rgba_blend_average_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_average_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_average_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_average_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_negation_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_negation_const_alpha()) {
        kn_rgba_blend_negation_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_negation_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_negation_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_negation_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_linear_burn_const_alpha(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_burn_const_alpha()) {
        kn_rgba_blend_linear_burn_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_linear_burn_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_burn_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_linear_burn_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_linear_dodge_const_alpha(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_dodge_const_alpha()) {
        kn_rgba_blend_linear_dodge_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_linear_dodge_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_dodge_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_linear_dodge_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_grain_extract_const_alpha(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_grain_extract_const_alpha()) {
        kn_rgba_blend_grain_extract_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_grain_extract_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_grain_extract_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_grain_extract_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_grain_merge_const_alpha(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_grain_merge_const_alpha()) {
        kn_rgba_blend_grain_merge_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_grain_merge_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_grain_merge_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_grain_merge_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_hard_mix_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_hard_mix_const_alpha()) {
        kn_rgba_blend_hard_mix_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_hard_mix_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_hard_mix_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_hard_mix_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_phoenix_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_phoenix_const_alpha()) {
        kn_rgba_blend_phoenix_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_phoenix_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_phoenix_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_phoenix_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_linear_light_const_alpha(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_linear_light_const_alpha()) {
        kn_rgba_blend_linear_light_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_linear_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_linear_light_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_linear_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_pin_light_const_alpha(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         uint8_t alpha,
                                         size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_pin_light_const_alpha()) {
        kn_rgba_blend_pin_light_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_pin_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_pin_light_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_pin_light_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_max_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_max_const_alpha()) {
        kn_rgba_blend_max_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_max_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_max_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_max_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_rgba_blend_min_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_rgba_blend_min_const_alpha()) {
        kn_rgba_blend_min_const_alpha_avx2(dst_rgba, src_rgba, alpha, pixel_count);
        return;
    }
    kn_rgba_blend_min_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#elif defined(__wasm_simd128__)
    kn_rgba_blend_min_const_alpha_wasm_simd(dst_rgba, src_rgba, alpha, pixel_count);
#else
    kn_rgba_blend_min_const_alpha_scalar(dst_rgba, src_rgba, alpha, pixel_count);
#endif
}

void kn_vec4_scale_batch(float *out_xyzw,
                         const float *in_xyzw,
                         float scale,
                         size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec4_scale_batch()) {
        kn_vec4_scale_batch_avx2(out_xyzw, in_xyzw, scale, count);
        return;
    }
    kn_vec4_scale_batch_scalar(out_xyzw, in_xyzw, scale, count);
#elif defined(__wasm_simd128__)
    kn_vec4_scale_batch_wasm_simd(out_xyzw, in_xyzw, scale, count);
#else
    kn_vec4_scale_batch_scalar(out_xyzw, in_xyzw, scale, count);
#endif
}

void kn_vec4_lerp_batch(float *out_xyzw,
                        const float *a_xyzw,
                        const float *b_xyzw,
                        float t,
                        size_t count) {
#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)
    if (kn_client_asm_use_avx2_vec4_lerp_batch()) {
        kn_vec4_lerp_batch_avx2(out_xyzw, a_xyzw, b_xyzw, t, count);
        return;
    }
    kn_vec4_lerp_batch_scalar(out_xyzw, a_xyzw, b_xyzw, t, count);
#elif defined(__wasm_simd128__)
    kn_vec4_lerp_batch_wasm_simd(out_xyzw, a_xyzw, b_xyzw, t, count);
#else
    kn_vec4_lerp_batch_scalar(out_xyzw, a_xyzw, b_xyzw, t, count);
#endif
}
