#include "kn_asm.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

/* =========================================================================
 * Portable C11 scalar fallbacks
 * ========================================================================= */

void kn_mat4_mul_scalar(float out[16], const float a[16], const float b[16]) {
    float tmp[16];
    for (int r = 0; r < 4; r++) {
        const float a0 = a[r * 4 + 0];
        const float a1 = a[r * 4 + 1];
        const float a2 = a[r * 4 + 2];
        const float a3 = a[r * 4 + 3];
        for (int c = 0; c < 4; c++) {
            tmp[r * 4 + c] =
                a0 * b[0 * 4 + c] +
                a1 * b[1 * 4 + c] +
                a2 * b[2 * 4 + c] +
                a3 * b[3 * 4 + c];
        }
    }
    memcpy(out, tmp, sizeof(tmp));
}

uint32_t kn_ray_aabb4_scalar(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]) {
    uint32_t mask = 0;
    const float ox = origin[0];
    const float oy = origin[1];
    const float oz = origin[2];
    const float ix = inv_dir[0];
    const float iy = inv_dir[1];
    const float iz = inv_dir[2];

    for (int i = 0; i < 4; i++) {
        float tmin = 0.0f;
        float tmax = t_max;

        float tx1 = (minx[i] - ox) * ix;
        float tx2 = (maxx[i] - ox) * ix;
        float txlo = (tx1 < tx2) ? tx1 : tx2;
        float txhi = (tx1 > tx2) ? tx1 : tx2;
        tmin = (txlo > tmin) ? txlo : tmin;
        tmax = (txhi < tmax) ? txhi : tmax;

        float ty1 = (miny[i] - oy) * iy;
        float ty2 = (maxy[i] - oy) * iy;
        float tylo = (ty1 < ty2) ? ty1 : ty2;
        float tyhi = (ty1 > ty2) ? ty1 : ty2;
        tmin = (tylo > tmin) ? tylo : tmin;
        tmax = (tyhi < tmax) ? tyhi : tmax;

        float tz1 = (minz[i] - oz) * iz;
        float tz2 = (maxz[i] - oz) * iz;
        float tzlo = (tz1 < tz2) ? tz1 : tz2;
        float tzhi = (tz1 > tz2) ? tz1 : tz2;
        tmin = (tzlo > tmin) ? tzlo : tmin;
        tmax = (tzhi < tmax) ? tzhi : tmax;

        if (out_tmin) {
            out_tmin[i] = tmin;
        }
        if (tmin <= tmax) {
            mask |= (1u << i);
        }
    }
    return mask;
}

/* Castagnoli CRC32C table generated lazily once (poly 0x82F63B78u). */
static uint32_t g_crc32c_table[256];
static atomic_int g_crc32c_table_ready = 0;

static void kn_crc32c_init_table(void) {
    if (atomic_load_explicit(&g_crc32c_table_ready, memory_order_acquire) == 2) {
        return;
    }
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit(
            &g_crc32c_table_ready, &expected, 1,
            memory_order_acq_rel, memory_order_acquire)) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t crc = i;
            for (int b = 0; b < 8; b++) {
                crc = (crc >> 1) ^ ((crc & 1u) ? 0x82F63B78u : 0u);
            }
            g_crc32c_table[i] = crc;
        }
        atomic_store_explicit(&g_crc32c_table_ready, 2, memory_order_release);
    } else {
        while (atomic_load_explicit(&g_crc32c_table_ready, memory_order_acquire) != 2) {
            /* Spin until initializing thread publishes the completed table. */
        }
    }
}

uint32_t kn_crc32c_scalar(uint32_t seed, const uint8_t *data, size_t len) {
    kn_crc32c_init_table();
    uint32_t crc = ~seed;
    if (data && len > 0) {
        for (size_t i = 0; i < len; i++) {
            crc = (crc >> 8) ^ g_crc32c_table[(crc ^ data[i]) & 0xFFu];
        }
    }
    return ~crc;
}

void kn_ws_unmask_scalar(uint8_t *buf, size_t len, uint32_t mask) {
    if (!buf || len == 0) {
        return;
    }
    uint8_t key[4];
    memcpy(key, &mask, 4);
    for (size_t i = 0; i < len; i++) {
        buf[i] ^= key[i & 3u];
    }
}

uint32_t kn_aabb_overlap4_scalar(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]) {
    uint32_t mask = 0;
    const float qminx = qmin[0], qminy = qmin[1], qminz = qmin[2];
    const float qmaxx = qmax[0], qmaxy = qmax[1], qmaxz = qmax[2];
    for (int i = 0; i < 4; i++) {
        if (qminx <= maxx[i] && minx[i] <= qmaxx &&
            qminy <= maxy[i] && miny[i] <= qmaxy &&
            qminz <= maxz[i] && minz[i] <= qmaxz) {
            mask |= (1u << i);
        }
    }
    return mask;
}

uint32_t kn_vec3_dist_sq4_scalar(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]) {
    uint32_t mask = 0;
    const float ox = p[0], oy = p[1], oz = p[2];
    for (int i = 0; i < 4; i++) {
        const float dx = px[i] - ox;
        const float dy = py[i] - oy;
        const float dz = pz[i] - oz;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (out_dist_sq) {
            out_dist_sq[i] = d2;
        }
        if (d2 <= max_dist_sq) {
            mask |= (1u << i);
        }
    }
    return mask;
}

void kn_vel_integrate_batch_scalar(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping) {
    if (!px || !py || !pz || !vx || !vy || !vz || count == 0) {
        return;
    }
    const float g_dt = gravity * dt;
    for (size_t i = 0; i < count; i++) {
        vy[i] += g_dt;
        vx[i] *= damping;
        vy[i] *= damping;
        vz[i] *= damping;
        px[i] += vx[i] * dt;
        py[i] += vy[i] * dt;
        pz[i] += vz[i] * dt;
    }
}

void kn_quat_mul4_scalar(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]) {
    float rx[4], ry[4], rz[4], rw[4];
    for (int i = 0; i < 4; i++) {
        rx[i] = ax[i] * bw[i] + aw[i] * bx[i] + ay[i] * bz[i] - az[i] * by[i];
        ry[i] = ay[i] * bw[i] + aw[i] * by[i] + az[i] * bx[i] - ax[i] * bz[i];
        rz[i] = az[i] * bw[i] + aw[i] * bz[i] + ax[i] * by[i] - ay[i] * bx[i];
        rw[i] = aw[i] * bw[i] - ax[i] * bx[i] - ay[i] * by[i] - az[i] * bz[i];
    }
    memcpy(ox, rx, sizeof(rx));
    memcpy(oy, ry, sizeof(ry));
    memcpy(oz, rz, sizeof(rz));
    memcpy(ow, rw, sizeof(rw));
}

uint32_t kn_vec3_dot_norm4_scalar(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]) {
    uint32_t mask = 0;
    float rx[4], ry[4], rz[4];
    for (int i = 0; i < 4; i++) {
        const float x = ax[i], y = ay[i], z = az[i];
        if (out_dot) {
            out_dot[i] = x * bx[i] + y * by[i] + z * bz[i];
        }
        const float len = sqrtf(x * x + y * y + z * z);
        if (len > 0.0f && len < INFINITY) {
            const float inv = 1.0f / len;
            rx[i] = x * inv;
            ry[i] = y * inv;
            rz[i] = z * inv;
            mask |= (1u << i);
        } else {
            rx[i] = 0.0f;
            ry[i] = 0.0f;
            rz[i] = 0.0f;
        }
    }
    if (nx && ny && nz) {
        memcpy(nx, rx, sizeof(rx));
        memcpy(ny, ry, sizeof(ry));
        memcpy(nz, rz, sizeof(rz));
    }
    return mask;
}

/* =========================================================================
 * WASM SIMD128 implementations
 * ========================================================================= */

#if defined(__wasm_simd128__)

void kn_mat4_mul_wasm_simd128(float out[16], const float a[16], const float b[16]) {
    const v128_t b0 = wasm_v128_load(b + 0);
    const v128_t b1 = wasm_v128_load(b + 4);
    const v128_t b2 = wasm_v128_load(b + 8);
    const v128_t b3 = wasm_v128_load(b + 12);

    v128_t r[4];
    for (int i = 0; i < 4; i++) {
        const float *ar = a + i * 4;
        v128_t acc = wasm_f32x4_mul(wasm_f32x4_splat(ar[0]), b0);
        acc = wasm_f32x4_add(acc, wasm_f32x4_mul(wasm_f32x4_splat(ar[1]), b1));
        acc = wasm_f32x4_add(acc, wasm_f32x4_mul(wasm_f32x4_splat(ar[2]), b2));
        acc = wasm_f32x4_add(acc, wasm_f32x4_mul(wasm_f32x4_splat(ar[3]), b3));
        r[i] = acc;
    }

    wasm_v128_store(out + 0, r[0]);
    wasm_v128_store(out + 4, r[1]);
    wasm_v128_store(out + 8, r[2]);
    wasm_v128_store(out + 12, r[3]);
}

uint32_t kn_ray_aabb4_wasm_simd128(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]) {
    v128_t tmin = wasm_f32x4_splat(0.0f);
    v128_t tmax = wasm_f32x4_splat(t_max);

    /* pmin(b, a) computes a < b ? a : b; pmax(b, a) computes a > b ? a : b. */
    {
        const v128_t ox = wasm_f32x4_splat(origin[0]);
        const v128_t ix = wasm_f32x4_splat(inv_dir[0]);
        const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(minx), ox), ix);
        const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxx), ox), ix);
        tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
    }
    {
        const v128_t oy = wasm_f32x4_splat(origin[1]);
        const v128_t iy = wasm_f32x4_splat(inv_dir[1]);
        const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(miny), oy), iy);
        const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxy), oy), iy);
        tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
    }
    {
        const v128_t oz = wasm_f32x4_splat(origin[2]);
        const v128_t iz = wasm_f32x4_splat(inv_dir[2]);
        const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(minz), oz), iz);
        const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(maxz), oz), iz);
        tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
    }

    if (out_tmin) {
        wasm_v128_store(out_tmin, tmin);
    }
    return (uint32_t)wasm_i32x4_bitmask(wasm_f32x4_le(tmin, tmax));
}

void kn_ws_unmask_wasm_simd128(uint8_t *buf, size_t len, uint32_t mask) {
    if (!buf || len == 0) {
        return;
    }
    const v128_t vmask = wasm_i32x4_splat((int32_t)mask);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        v128_t v = wasm_v128_load(buf + i);
        wasm_v128_store(buf + i, wasm_v128_xor(v, vmask));
    }
    uint8_t key[4];
    memcpy(key, &mask, 4);
    for (; i < len; i++) {
        buf[i] ^= key[i & 3u];
    }
}

uint32_t kn_aabb_overlap4_wasm_simd128(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]) {
    const v128_t ox0 = wasm_f32x4_le(wasm_f32x4_splat(qmin[0]), wasm_v128_load(maxx));
    const v128_t ox1 = wasm_f32x4_le(wasm_v128_load(minx), wasm_f32x4_splat(qmax[0]));
    const v128_t oy0 = wasm_f32x4_le(wasm_f32x4_splat(qmin[1]), wasm_v128_load(maxy));
    const v128_t oy1 = wasm_f32x4_le(wasm_v128_load(miny), wasm_f32x4_splat(qmax[1]));
    const v128_t oz0 = wasm_f32x4_le(wasm_f32x4_splat(qmin[2]), wasm_v128_load(maxz));
    const v128_t oz1 = wasm_f32x4_le(wasm_v128_load(minz), wasm_f32x4_splat(qmax[2]));
    const v128_t hit = wasm_v128_and(
        wasm_v128_and(wasm_v128_and(ox0, ox1), wasm_v128_and(oy0, oy1)),
        wasm_v128_and(oz0, oz1));
    return (uint32_t)wasm_i32x4_bitmask(hit);
}

uint32_t kn_vec3_dist_sq4_wasm_simd128(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]) {
    const v128_t dx = wasm_f32x4_sub(wasm_v128_load(px), wasm_f32x4_splat(p[0]));
    const v128_t dy = wasm_f32x4_sub(wasm_v128_load(py), wasm_f32x4_splat(p[1]));
    const v128_t dz = wasm_f32x4_sub(wasm_v128_load(pz), wasm_f32x4_splat(p[2]));
    const v128_t d2 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(dx, dx), wasm_f32x4_mul(dy, dy)),
        wasm_f32x4_mul(dz, dz));
    if (out_dist_sq) {
        wasm_v128_store(out_dist_sq, d2);
    }
    return (uint32_t)wasm_i32x4_bitmask(wasm_f32x4_le(d2, wasm_f32x4_splat(max_dist_sq)));
}

void kn_vel_integrate_batch_wasm_simd128(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping) {
    if (!px || !py || !pz || !vx || !vy || !vz || count == 0) {
        return;
    }
    const float g_dt = gravity * dt;
    const v128_t vdt = wasm_f32x4_splat(dt);
    const v128_t vdamp = wasm_f32x4_splat(damping);
    const v128_t vgdt = wasm_f32x4_splat(g_dt);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        v128_t nvx = wasm_f32x4_mul(wasm_v128_load(vx + i), vdamp);
        v128_t nvy = wasm_f32x4_mul(wasm_f32x4_add(wasm_v128_load(vy + i), vgdt), vdamp);
        v128_t nvz = wasm_f32x4_mul(wasm_v128_load(vz + i), vdamp);
        wasm_v128_store(vx + i, nvx);
        wasm_v128_store(vy + i, nvy);
        wasm_v128_store(vz + i, nvz);
        wasm_v128_store(px + i, wasm_f32x4_add(wasm_v128_load(px + i), wasm_f32x4_mul(nvx, vdt)));
        wasm_v128_store(py + i, wasm_f32x4_add(wasm_v128_load(py + i), wasm_f32x4_mul(nvy, vdt)));
        wasm_v128_store(pz + i, wasm_f32x4_add(wasm_v128_load(pz + i), wasm_f32x4_mul(nvz, vdt)));
    }
    for (; i < count; i++) {
        vy[i] += g_dt;
        vx[i] *= damping;
        vy[i] *= damping;
        vz[i] *= damping;
        px[i] += vx[i] * dt;
        py[i] += vy[i] * dt;
        pz[i] += vz[i] * dt;
    }
}

void kn_quat_mul4_wasm_simd128(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]) {
    const v128_t vax = wasm_v128_load(ax);
    const v128_t vay = wasm_v128_load(ay);
    const v128_t vaz = wasm_v128_load(az);
    const v128_t vaw = wasm_v128_load(aw);
    const v128_t vbx = wasm_v128_load(bx);
    const v128_t vby = wasm_v128_load(by);
    const v128_t vbz = wasm_v128_load(bz);
    const v128_t vbw = wasm_v128_load(bw);

    const v128_t rx = wasm_f32x4_sub(
        wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vax, vbw), wasm_f32x4_mul(vaw, vbx)),
            wasm_f32x4_mul(vay, vbz)),
        wasm_f32x4_mul(vaz, vby));
    const v128_t ry = wasm_f32x4_sub(
        wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vay, vbw), wasm_f32x4_mul(vaw, vby)),
            wasm_f32x4_mul(vaz, vbx)),
        wasm_f32x4_mul(vax, vbz));
    const v128_t rz = wasm_f32x4_sub(
        wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vaz, vbw), wasm_f32x4_mul(vaw, vbz)),
            wasm_f32x4_mul(vax, vby)),
        wasm_f32x4_mul(vay, vbx));
    const v128_t rw = wasm_f32x4_sub(
        wasm_f32x4_sub(
            wasm_f32x4_sub(wasm_f32x4_mul(vaw, vbw), wasm_f32x4_mul(vax, vbx)),
            wasm_f32x4_mul(vay, vby)),
        wasm_f32x4_mul(vaz, vbz));

    wasm_v128_store(ox, rx);
    wasm_v128_store(oy, ry);
    wasm_v128_store(oz, rz);
    wasm_v128_store(ow, rw);
}

uint32_t kn_vec3_dot_norm4_wasm_simd128(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]) {
    const v128_t vax = wasm_v128_load(ax);
    const v128_t vay = wasm_v128_load(ay);
    const v128_t vaz = wasm_v128_load(az);
    if (out_dot) {
        const v128_t vdot = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vax, wasm_v128_load(bx)),
                           wasm_f32x4_mul(vay, wasm_v128_load(by))),
            wasm_f32x4_mul(vaz, wasm_v128_load(bz)));
        wasm_v128_store(out_dot, vdot);
    }
    const v128_t vlen2 = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(vax, vax), wasm_f32x4_mul(vay, vay)),
        wasm_f32x4_mul(vaz, vaz));
    const v128_t vlen = wasm_f32x4_sqrt(vlen2);
    const v128_t valid = wasm_v128_and(
        wasm_f32x4_gt(vlen, wasm_f32x4_splat(0.0f)),
        wasm_f32x4_lt(vlen, wasm_f32x4_splat(INFINITY)));
    const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(valid);
    if (nx && ny && nz) {
        const v128_t inv = wasm_v128_and(
            valid, wasm_f32x4_div(wasm_f32x4_splat(1.0f), vlen));
        wasm_v128_store(nx, wasm_v128_and(valid, wasm_f32x4_mul(vax, inv)));
        wasm_v128_store(ny, wasm_v128_and(valid, wasm_f32x4_mul(vay, inv)));
        wasm_v128_store(nz, wasm_v128_and(valid, wasm_f32x4_mul(vaz, inv)));
    }
    return mask;
}

#endif /* __wasm_simd128__ */

/* =========================================================================
 * Runtime CPU capability detection and dispatch
 * ========================================================================= */

static atomic_uint g_caps_cached = 0;
static atomic_int g_caps_init = 0;

uint32_t kn_asm_cpu_caps(void) {
    if (atomic_load_explicit(&g_caps_init, memory_order_acquire)) {
        return atomic_load_explicit(&g_caps_cached, memory_order_relaxed);
    }
    uint32_t caps = 0;
#if defined(__x86_64__) && defined(__GNUC__) && !defined(__EMSCRIPTEN__)
    __builtin_cpu_init();
    if (__builtin_cpu_supports("sse4.2")) {
        caps |= KN_ASM_CAP_SSE42;
    }
    if (__builtin_cpu_supports("avx2")) {
        caps |= KN_ASM_CAP_AVX2;
    }
    if (__builtin_cpu_supports("fma")) {
        caps |= KN_ASM_CAP_FMA;
    }
#endif
#if defined(__wasm_simd128__)
    caps |= KN_ASM_CAP_WASM_SIMD128;
#endif
    atomic_store_explicit(&g_caps_cached, caps, memory_order_relaxed);
    atomic_store_explicit(&g_caps_init, 1, memory_order_release);
    return caps;
}

const char *kn_asm_backend_name(void) {
    const uint32_t caps = kn_asm_cpu_caps();
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if ((caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA | KN_ASM_CAP_SSE42)) ==
        (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA | KN_ASM_CAP_SSE42)) {
        return "x86_64-avx2-fma-sse4.2";
    }
    if (caps & KN_ASM_CAP_AVX2) {
        return "x86_64-avx2";
    }
    if (caps & KN_ASM_CAP_SSE42) {
        return "x86_64-sse4.2";
    }
#elif defined(__wasm_simd128__)
    if (caps & KN_ASM_CAP_WASM_SIMD128) {
        return "wasm-simd128";
    }
#endif
    (void)caps;
    return "c11-scalar";
}

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__EMSCRIPTEN__)
/* Weak references so targets that glob shared/src/*.c without .S still link cleanly. */
#pragma weak kn_mat4_mul_avx2
#pragma weak kn_ray_aabb4_avx2
#pragma weak kn_crc32c_sse42
#pragma weak kn_ws_unmask_avx2
#pragma weak kn_aabb_overlap4_avx2
#pragma weak kn_vec3_dist_sq4_avx2
#pragma weak kn_vel_integrate_batch_avx2
#pragma weak kn_quat_mul4_avx2
#pragma weak kn_vec3_dot_norm4_avx2
#endif

void kn_asm_mat4_mul(float out[16], const float a[16], const float b[16]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_mat4_mul_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_mat4_mul_avx2(out, a, b);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_mat4_mul_wasm_simd128(out, a, b);
    return;
#endif
    kn_mat4_mul_scalar(out, a, b);
}

uint32_t kn_asm_ray_aabb4(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ray_aabb4_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ray_aabb4_avx2(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, t_max, out_tmin);
    }
#elif defined(__wasm_simd128__)
    return kn_ray_aabb4_wasm_simd128(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, t_max, out_tmin);
#endif
    return kn_ray_aabb4_scalar(origin, inv_dir, minx, miny, minz, maxx, maxy, maxz, t_max, out_tmin);
}

uint32_t kn_asm_crc32c(uint32_t seed, const uint8_t *data, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_crc32c_sse42 && (kn_asm_cpu_caps() & KN_ASM_CAP_SSE42)) {
        return kn_crc32c_sse42(seed, data, len);
    }
#endif
    return kn_crc32c_scalar(seed, data, len);
}

void kn_asm_ws_unmask(uint8_t *buf, size_t len, uint32_t mask) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ws_unmask_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_ws_unmask_avx2(buf, len, mask);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_ws_unmask_wasm_simd128(buf, len, mask);
    return;
#endif
    kn_ws_unmask_scalar(buf, len, mask);
}

uint32_t kn_asm_aabb_overlap4(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_aabb_overlap4_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_aabb_overlap4_avx2(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
    }
#elif defined(__wasm_simd128__)
    return kn_aabb_overlap4_wasm_simd128(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
#endif
    return kn_aabb_overlap4_scalar(qmin, qmax, minx, miny, minz, maxx, maxy, maxz);
}

uint32_t kn_asm_vec3_dist_sq4(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_vec3_dist_sq4_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        return kn_vec3_dist_sq4_avx2(p, px, py, pz, max_dist_sq, out_dist_sq);
    }
#elif defined(__wasm_simd128__)
    return kn_vec3_dist_sq4_wasm_simd128(p, px, py, pz, max_dist_sq, out_dist_sq);
#endif
    return kn_vec3_dist_sq4_scalar(p, px, py, pz, max_dist_sq, out_dist_sq);
}

void kn_asm_vel_integrate_batch(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_vel_integrate_batch_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_vel_integrate_batch_avx2(px, py, pz, vx, vy, vz, count, dt, gravity, damping);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_vel_integrate_batch_wasm_simd128(px, py, pz, vx, vy, vz, count, dt, gravity, damping);
    return;
#endif
    kn_vel_integrate_batch_scalar(px, py, pz, vx, vy, vz, count, dt, gravity, damping);
}

void kn_asm_quat_mul4(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_quat_mul4_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_quat_mul4_avx2(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_quat_mul4_wasm_simd128(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
    return;
#endif
    kn_quat_mul4_scalar(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw);
}

uint32_t kn_asm_vec3_dot_norm4(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_vec3_dot_norm4_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        return kn_vec3_dot_norm4_avx2(ax, ay, az, bx, by, bz, out_dot, nx, ny, nz);
    }
#elif defined(__wasm_simd128__)
    return kn_vec3_dot_norm4_wasm_simd128(ax, ay, az, bx, by, bz, out_dot, nx, ny, nz);
#endif
    return kn_vec3_dot_norm4_scalar(ax, ay, az, bx, by, bz, out_dot, nx, ny, nz);
}
