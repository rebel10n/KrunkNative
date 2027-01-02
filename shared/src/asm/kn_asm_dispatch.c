#include "kn_asm.h"

#include <limits.h>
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

uint32_t kn_ray_obb4_scalar(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]) {
    uint32_t mask = 0;
    const float wox = origin[0];
    const float woy = origin[1];
    const float woz = origin[2];
    const float wdx = dir[0];
    const float wdy = dir[1];
    const float wdz = dir[2];

    for (int i = 0; i < 4; i++) {
        const float c = boxes->cos_y[i];
        const float s = boxes->sin_y[i];
        const float dx = wox - boxes->center_x[i];
        const float dz = woz - boxes->center_z[i];
        const float ox = dx * c - dz * s;
        const float oz = dx * s + dz * c;
        const float rdx = wdx * c - wdz * s;
        const float rdz = wdx * s + wdz * c;
        const float hx = boxes->half_x[i];
        const float hz = boxes->half_z[i];
        const float min_y = boxes->min_y[i];
        const float max_y = boxes->max_y[i];

        float tmin = 0.0f;
        float tmax = t_max;
        int par_miss = 0;

        if (rdx == 0.0f) {
            if (ox < -hx || ox > hx) par_miss = 1;
        } else {
            const float tx1 = (-hx - ox) / rdx;
            const float tx2 = ( hx - ox) / rdx;
            const float txlo = (tx1 < tx2) ? tx1 : tx2;
            const float txhi = (tx1 > tx2) ? tx1 : tx2;
            tmin = (txlo > tmin) ? txlo : tmin;
            tmax = (txhi < tmax) ? txhi : tmax;
        }

        if (rdz == 0.0f) {
            if (oz < -hz || oz > hz) par_miss = 1;
        } else {
            const float tz1 = (-hz - oz) / rdz;
            const float tz2 = ( hz - oz) / rdz;
            const float tzlo = (tz1 < tz2) ? tz1 : tz2;
            const float tzhi = (tz1 > tz2) ? tz1 : tz2;
            tmin = (tzlo > tmin) ? tzlo : tmin;
            tmax = (tzhi < tmax) ? tzhi : tmax;
        }

        if (wdy == 0.0f) {
            if (woy < min_y || woy > max_y) par_miss = 1;
        } else {
            const float ty1 = (min_y - woy) / wdy;
            const float ty2 = (max_y - woy) / wdy;
            const float tylo = (ty1 < ty2) ? ty1 : ty2;
            const float tyhi = (ty1 > ty2) ? ty1 : ty2;
            tmin = (tylo > tmin) ? tylo : tmin;
            tmax = (tyhi < tmax) ? tyhi : tmax;
        }

        if (out_tmin) {
            out_tmin[i] = tmin;
        }
        if (!par_miss && tmin <= tmax) {
            mask |= (1u << i);
        }
    }
    return mask;
}

size_t kn_aabb_sweep_batch_scalar(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits) {
    if (count == 0) {
        return 0;
    }
    if (!qmin || !qmax || !delta || !minx || !miny || !minz || !maxx || !maxy || !maxz) {
        if (out_hits) memset(out_hits, 0, count);
        return 0;
    }
    for (int k = 0; k < 3; k++) {
        if (!isfinite(qmin[k]) || !isfinite(qmax[k]) || !isfinite(delta[k])) {
            if (out_hits) memset(out_hits, 0, count);
            return 0;
        }
    }

    const int mov_x = (delta[0] != 0.0f);
    const int mov_y = (delta[1] != 0.0f);
    const int mov_z = (delta[2] != 0.0f);
    const float inv_dx = mov_x ? (1.0f / delta[0]) : 0.0f;
    const float inv_dy = mov_y ? (1.0f / delta[1]) : 0.0f;
    const float inv_dz = mov_z ? (1.0f / delta[2]) : 0.0f;
    const float qminx = qmin[0], qminy = qmin[1], qminz = qmin[2];
    const float qmaxx = qmax[0], qmaxy = qmax[1], qmaxz = qmax[2];

    size_t hits = 0;
    for (size_t i = 0; i < count; i++) {
        float tmin = 0.0f;
        float tmax = 1.0f;
        int ok = 1;

        if (mov_x) {
            const float t1 = (minx[i] - qmaxx) * inv_dx;
            const float t2 = (maxx[i] - qminx) * inv_dx;
            const float tlo = (t1 < t2) ? t1 : t2;
            const float thi = (t1 > t2) ? t1 : t2;
            tmin = (tlo > tmin) ? tlo : tmin;
            tmax = (thi < tmax) ? thi : tmax;
        } else if (!(qminx <= maxx[i] && minx[i] <= qmaxx)) {
            ok = 0;
        }

        if (mov_y) {
            const float t1 = (miny[i] - qmaxy) * inv_dy;
            const float t2 = (maxy[i] - qminy) * inv_dy;
            const float tlo = (t1 < t2) ? t1 : t2;
            const float thi = (t1 > t2) ? t1 : t2;
            tmin = (tlo > tmin) ? tlo : tmin;
            tmax = (thi < tmax) ? thi : tmax;
        } else if (!(qminy <= maxy[i] && miny[i] <= qmaxy)) {
            ok = 0;
        }

        if (mov_z) {
            const float t1 = (minz[i] - qmaxz) * inv_dz;
            const float t2 = (maxz[i] - qminz) * inv_dz;
            const float tlo = (t1 < t2) ? t1 : t2;
            const float thi = (t1 > t2) ? t1 : t2;
            tmin = (tlo > tmin) ? tlo : tmin;
            tmax = (thi < tmax) ? thi : tmax;
        } else if (!(qminz <= maxz[i] && minz[i] <= qmaxz)) {
            ok = 0;
        }

        const uint8_t hit = (ok && tmin <= tmax) ? 1u : 0u;
        hits += hit;
        if (out_hits) {
            out_hits[i] = hit;
        }
    }
    return hits;
}

void kn_quat_slerp4_scalar(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t) {
    float rx[4], ry[4], rz[4], rw[4];
    for (int i = 0; i < 4; i++) {
        float x0 = ax[i], y0 = ay[i], z0 = az[i], w0 = aw[i];
        float l0 = x0 * x0 + y0 * y0 + z0 * z0 + w0 * w0;
        if (l0 > 0.0f && isfinite(l0)) {
            float inv = 1.0f / sqrtf(l0);
            x0 *= inv; y0 *= inv; z0 *= inv; w0 *= inv;
        } else {
            x0 = 0.0f; y0 = 0.0f; z0 = 0.0f; w0 = 1.0f;
        }

        float x1 = bx[i], y1 = by[i], z1 = bz[i], w1 = bw[i];
        float l1 = x1 * x1 + y1 * y1 + z1 * z1 + w1 * w1;
        if (l1 > 0.0f && isfinite(l1)) {
            float inv = 1.0f / sqrtf(l1);
            x1 *= inv; y1 *= inv; z1 *= inv; w1 *= inv;
        } else {
            x1 = 0.0f; y1 = 0.0f; z1 = 0.0f; w1 = 1.0f;
        }

        float dot = x0 * x1 + y0 * y1 + z0 * z1 + w0 * w1;
        if (dot < 0.0f) {
            dot = -dot;
            x1 = -x1; y1 = -y1; z1 = -z1; w1 = -w1;
        }
        if (dot > 1.0f) dot = 1.0f;
        if (dot < 0.0f) dot = 0.0f;

        float s0, s1;
        if (dot > 0.9995f) {
            s0 = 1.0f - t;
            s1 = t;
        } else {
            const float theta = acosf(dot);
            const float inv_sin = 1.0f / sqrtf(1.0f - dot * dot);
            s0 = sinf((1.0f - t) * theta) * inv_sin;
            s1 = sinf(t * theta) * inv_sin;
        }

        float qx = s0 * x0 + s1 * x1;
        float qy = s0 * y0 + s1 * y1;
        float qz = s0 * z0 + s1 * z1;
        float qw = s0 * w0 + s1 * w1;
        float lq = qx * qx + qy * qy + qz * qz + qw * qw;
        if (lq > 0.0f && isfinite(lq)) {
            float inv = 1.0f / sqrtf(lq);
            rx[i] = qx * inv;
            ry[i] = qy * inv;
            rz[i] = qz * inv;
            rw[i] = qw * inv;
        } else {
            rx[i] = 0.0f;
            ry[i] = 0.0f;
            rz[i] = 0.0f;
            rw[i] = 1.0f;
        }
    }
    memcpy(ox, rx, sizeof(rx));
    memcpy(oy, ry, sizeof(ry));
    memcpy(oz, rz, sizeof(rz));
    memcpy(ow, rw, sizeof(rw));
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
    size_t i = 0;
    if (len >= 8) {
        uint64_t m64 = (uint64_t)mask | ((uint64_t)mask << 32);
        for (; i + 8 <= len; i += 8) {
            uint64_t v;
            memcpy(&v, buf + i, 8);
            v ^= m64;
            memcpy(buf + i, &v, 8);
        }
    }
    for (; i < len; i++) {
        buf[i] ^= key[i & 3u];
    }
}

void kn_ws_mask_copy_scalar(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask) {
    if (!dst || !src || len == 0) {
        return;
    }
    uint8_t key[4];
    memcpy(key, &mask, 4);
    size_t i = 0;
    if (len >= 8) {
        uint64_t m64 = (uint64_t)mask | ((uint64_t)mask << 32);
        for (; i + 8 <= len; i += 8) {
            uint64_t v;
            memcpy(&v, src + i, 8);
            v ^= m64;
            memcpy(dst + i, &v, 8);
        }
    }
    for (; i < len; i++) {
        dst[i] = (uint8_t)(src[i] ^ key[i & 3u]);
    }
}

int kn_utf8_valid_scalar(const uint8_t *s, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!s) {
        return 0;
    }
    size_t i = 0;
    while (i < len) {
        uint8_t c = s[i];
        if (c < 0x80u) {
            i++;
            continue;
        }
        size_t n;
        uint32_t cp;
        if (c >= 0xc2u && c <= 0xdfu) { n = 1; cp = c & 0x1fu; }
        else if (c >= 0xe0u && c <= 0xefu) { n = 2; cp = c & 0x0fu; }
        else if (c >= 0xf0u && c <= 0xf4u) { n = 3; cp = c & 0x07u; }
        else { return 0; }
        if (n >= len - i) {
            return 0;
        }
        for (size_t k = 1; k <= n; k++) {
            uint8_t cont = s[i + k];
            if ((cont & 0xc0u) != 0x80u) {
                return 0;
            }
            cp = (cp << 6) | (cont & 0x3fu);
        }
        if ((n == 2 && cp < 0x800u) ||
            (n == 3 && (cp < 0x10000u || cp > 0x10ffffu)) ||
            (cp >= 0xd800u && cp <= 0xdfffu)) {
            return 0;
        }
        i += n + 1;
    }
    return 1;
}

void kn_hex_encode_scalar(char *out, const uint8_t *in, size_t len) {
    if (!out || !in || len == 0) {
        return;
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = hex[in[i] >> 4];
        out[2 * i + 1] = hex[in[i] & 15u];
    }
}

static int kn_hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

int kn_hex_decode_scalar(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if ((len & 1u) != 0 || !out || !in || (len >> 1) > (size_t)INT_MAX) {
        return -1;
    }
    const size_t nbytes = len >> 1;
    for (size_t i = 0; i < nbytes; i++) {
        int hi = kn_hex_val((unsigned char)in[2 * i]);
        int lo = kn_hex_val((unsigned char)in[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)nbytes;
}

void kn_base64_encode_scalar(char *out, const uint8_t *in, size_t len) {
    if (!out || !in || len == 0) {
        return;
    }
    static const char alpha[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0;
    size_t o = 0;
    for (; i + 2 < len; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = alpha[v >> 18];
        out[o++] = alpha[(v >> 12) & 63u];
        out[o++] = alpha[(v >> 6) & 63u];
        out[o++] = alpha[v & 63u];
    }
    if (i < len) {
        uint32_t v = ((uint32_t)in[i] << 16) | (i + 1 < len ? ((uint32_t)in[i + 1] << 8) : 0u);
        out[o++] = alpha[v >> 18];
        out[o++] = alpha[(v >> 12) & 63u];
        if (i + 1 < len) out[o++] = alpha[(v >> 6) & 63u];
        else out[o++] = '=';
        out[o++] = '=';
    }
}

static int kn_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int kn_b64_strip_pad(const char *in, size_t len, size_t *out_eff_len, size_t *out_nbytes) {
    if (in[len - 1] == '=') {
        if ((len & 3u) != 0) {
            return -1;
        }
        len--;
        if (in[len - 1] == '=') {
            len--;
            if (in[len - 1] == '=') {
                return -1;
            }
        }
    } else if ((len & 3u) == 1) {
        return -1;
    }
    const size_t full = len >> 2;
    const size_t rem = len & 3u;
    if (full > (size_t)INT_MAX / 3u) {
        return -1;
    }
    const size_t need = full * 3u + (rem ? rem - 1u : 0u);
    if (need > (size_t)INT_MAX) {
        return -1;
    }
    *out_eff_len = len;
    *out_nbytes = need;
    return 0;
}

static int kn_b64_decode_tail(uint8_t *out, const char *in, size_t len) {
    size_t i = 0;
    size_t o = 0;
    for (; i + 3 < len; i += 4) {
        int a = kn_b64_val((unsigned char)in[i]);
        int b = kn_b64_val((unsigned char)in[i + 1]);
        int c = kn_b64_val((unsigned char)in[i + 2]);
        int d = kn_b64_val((unsigned char)in[i + 3]);
        if ((a | b | c | d) < 0) {
            return -1;
        }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        out[o++] = (uint8_t)(v >> 16);
        out[o++] = (uint8_t)(v >> 8);
        out[o++] = (uint8_t)v;
    }
    size_t rem = len - i;
    if (rem == 2) {
        int a = kn_b64_val((unsigned char)in[i]);
        int b = kn_b64_val((unsigned char)in[i + 1]);
        if ((a | b) < 0 || (b & 0x0f) != 0) {
            return -1;
        }
        out[o++] = (uint8_t)((a << 2) | (b >> 4));
    } else if (rem == 3) {
        int a = kn_b64_val((unsigned char)in[i]);
        int b = kn_b64_val((unsigned char)in[i + 1]);
        int c = kn_b64_val((unsigned char)in[i + 2]);
        if ((a | b | c) < 0 || (c & 0x03) != 0) {
            return -1;
        }
        uint32_t v = ((uint32_t)a << 12) | ((uint32_t)b << 6) | (uint32_t)c;
        out[o++] = (uint8_t)(v >> 10);
        out[o++] = (uint8_t)(v >> 2);
    }
    return (int)o;
}

int kn_base64_decode_scalar(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (!out || !in) {
        return -1;
    }
    size_t eff_len = 0;
    size_t nbytes = 0;
    if (kn_b64_strip_pad(in, len, &eff_len, &nbytes) != 0) {
        return -1;
    }
    if (kn_b64_decode_tail(out, in, eff_len) < 0) {
        return -1;
    }
    return (int)nbytes;
}

static int kn_b64url_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

static int kn_b64url_decode_tail(uint8_t *out, const char *in, size_t len) {
    size_t i = 0;
    size_t o = 0;
    for (; i + 3 < len; i += 4) {
        int a = kn_b64url_val((unsigned char)in[i]);
        int b = kn_b64url_val((unsigned char)in[i + 1]);
        int c = kn_b64url_val((unsigned char)in[i + 2]);
        int d = kn_b64url_val((unsigned char)in[i + 3]);
        if ((a | b | c | d) < 0) {
            return -1;
        }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        out[o++] = (uint8_t)(v >> 16);
        out[o++] = (uint8_t)(v >> 8);
        out[o++] = (uint8_t)v;
    }
    size_t rem = len - i;
    if (rem == 2) {
        int a = kn_b64url_val((unsigned char)in[i]);
        int b = kn_b64url_val((unsigned char)in[i + 1]);
        if ((a | b) < 0 || (b & 0x0f) != 0) {
            return -1;
        }
        out[o++] = (uint8_t)((a << 2) | (b >> 4));
    } else if (rem == 3) {
        int a = kn_b64url_val((unsigned char)in[i]);
        int b = kn_b64url_val((unsigned char)in[i + 1]);
        int c = kn_b64url_val((unsigned char)in[i + 2]);
        if ((a | b | c) < 0 || (c & 0x03) != 0) {
            return -1;
        }
        uint32_t v = ((uint32_t)a << 12) | ((uint32_t)b << 6) | (uint32_t)c;
        out[o++] = (uint8_t)(v >> 10);
        out[o++] = (uint8_t)(v >> 2);
    }
    return (int)o;
}

int kn_base64url_decode_scalar(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (!out || !in) {
        return -1;
    }
    size_t eff_len = 0;
    size_t nbytes = 0;
    if (kn_b64_strip_pad(in, len, &eff_len, &nbytes) != 0) {
        return -1;
    }
    if (kn_b64url_decode_tail(out, in, eff_len) < 0) {
        return -1;
    }
    return (int)nbytes;
}

size_t kn_json_escape_scan_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c == '"' || c == '\\') {
            return i;
        }
    }
    return len;
}

void kn_ascii_tolower_scalar(char *dst, const char *src, size_t len) {
    if (!dst || !src || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 0x20u) : c);
    }
}

void kn_ascii_toupper_scalar(char *dst, const char *src, size_t len) {
    if (!dst || !src || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (char)((c >= 'a' && c <= 'z') ? (c - 0x20u) : c);
    }
}

size_t kn_memchr2_scalar(const void *s, size_t len, uint8_t a, uint8_t b) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < len; i++) {
        if (p[i] == a || p[i] == b) {
            return i;
        }
    }
    return len;
}

size_t kn_memchr1_scalar(const void *s, size_t len, uint8_t a) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < len; i++) {
        if (p[i] == a) {
            return i;
        }
    }
    return len;
}

int kn_ascii_eq_ci_scalar(const char *a, const char *b, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!a || !b) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca |= 0x20u;
        if (cb >= 'A' && cb <= 'Z') cb |= 0x20u;
        if (ca != cb) {
            return 0;
        }
    }
    return 1;
}

int kn_memcmp_eq_scalar(const void *a, const void *b, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!a || !b) {
        return 0;
    }
    if (a == b) {
        return 1;
    }
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0; i < len; i++) {
        if (pa[i] != pb[i]) {
            return 0;
        }
    }
    return 1;
}

size_t kn_byte_count_scalar(const void *s, size_t len, uint8_t needle) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    size_t count = 0;
    for (size_t i = 0; i < len; i++) {
        if (p[i] == needle) {
            count++;
        }
    }
    return count;
}

size_t kn_memchr_not_scalar(const void *s, size_t len, uint8_t needle) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < len; i++) {
        if (p[i] != needle) {
            return i;
        }
    }
    return len;
}

void kn_xor_key_stream_scalar(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len) {
    if (!out || !a || !b || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)(a[i] ^ b[i]);
    }
}

int kn_byte_minmax_scalar(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    uint8_t mn = p[0];
    uint8_t mx = p[0];
    for (size_t i = 1; i < len; i++) {
        uint8_t c = p[i];
        if (c < mn) mn = c;
        if (c > mx) mx = c;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_mem_is_zero_scalar(const void *s, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!s) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < len; i++) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

int kn_ascii_all_digits_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - (unsigned char)'0') > 9u) {
            return 0;
        }
    }
    return 1;
}

uint32_t kn_u32_sum_scalar(const uint32_t *data, size_t count) {
    if (!data || count == 0) {
        return 0u;
    }
    uint32_t sum = 0u;
    for (size_t i = 0; i < count; i++) {
        sum += data[i];
    }
    return sum;
}

int kn_ascii_all_hex_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - (unsigned char)'0') > 9u &&
            (unsigned char)((c | 0x20u) - (unsigned char)'a') > 5u) {
            return 0;
        }
    }
    return 1;
}

int kn_u32_minmax_scalar(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    uint32_t mn = data[0];
    uint32_t mx = data[0];
    for (size_t i = 1; i < count; i++) {
        uint32_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_ascii_all_printable_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - 0x20u) > 0x5Eu) {
            return 0;
        }
    }
    return 1;
}

size_t kn_u32_eq_count_scalar(const uint32_t *data, size_t count, uint32_t needle) {
    if (!data || count == 0) {
        return 0;
    }
    size_t hits = 0;
    for (size_t i = 0; i < count; i++) {
        if (data[i] == needle) {
            hits++;
        }
    }
    return hits;
}

int kn_ascii_all_alpha_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i] | 0x20u;
        if ((unsigned char)(c - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

void kn_byte_replace_scalar(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to) {
    if (!dst || !src || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        uint8_t c = src[i];
        dst[i] = (c == from) ? to : c;
    }
}

int kn_ascii_all_alnum_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - (unsigned char)'0') > 9u &&
            (unsigned char)((c | 0x20u) - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

size_t kn_ascii_trim_left_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return i;
        }
    }
    return len;
}

size_t kn_ascii_trim_right_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    while (len > 0) {
        unsigned char c = (unsigned char)s[len - 1];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return len;
        }
        len--;
    }
    return 0;
}

int kn_u16_minmax_scalar(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    uint16_t mn = data[0];
    uint16_t mx = data[0];
    for (size_t i = 1; i < count; i++) {
        uint16_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_i16_minmax_scalar(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    int16_t mn = data[0];
    int16_t mx = data[0];
    for (size_t i = 1; i < count; i++) {
        int16_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

uint16_t kn_i16_abs_max_scalar(const int16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    uint16_t mx = 0;
    for (size_t i = 0; i < count; i++) {
        int32_t v = (int32_t)data[i];
        uint16_t a = (uint16_t)(v < 0 ? -v : v);
        if (a > mx) mx = a;
    }
    return mx;
}

int kn_ascii_all_upper_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - (unsigned char)'A') > 25u) {
            return 0;
        }
    }
    return 1;
}

int kn_ascii_all_lower_scalar(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((unsigned char)(c - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

int kn_i32_minmax_scalar(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    int32_t mn = data[0];
    int32_t mx = data[0];
    for (size_t i = 1; i < count; i++) {
        int32_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

uint32_t kn_i32_abs_max_scalar(const int32_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    uint32_t mx = 0;
    for (size_t i = 0; i < count; i++) {
        int32_t v = data[i];
        uint32_t u = (uint32_t)v;
        uint32_t a = (v < 0) ? (uint32_t)(0u - u) : u;
        if (a > mx) mx = a;
    }
    return mx;
}

uint32_t kn_u16_sum_u32_scalar(const uint16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0u;
    }
    uint32_t sum = 0u;
    for (size_t i = 0; i < count; i++) {
        sum += (uint32_t)data[i];
    }
    return sum;
}

size_t kn_u16_eq_count_scalar(const uint16_t *data, size_t count, uint16_t needle) {
    if (!data || count == 0) {
        return 0;
    }
    size_t hits = 0;
    for (size_t i = 0; i < count; i++) {
        if (data[i] == needle) {
            hits++;
        }
    }
    return hits;
}

int32_t kn_i16_sum_i32_scalar(const int16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    uint32_t sum = 0u;
    for (size_t i = 0; i < count; i++) {
        sum += (uint32_t)(int32_t)data[i];
    }
    return (int32_t)sum;
}

size_t kn_byte_find_gt_scalar(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 255u) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        if (p[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_find_lt_scalar(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_eq_scalar(const uint32_t *buf, size_t n, uint32_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, p + i * 4u, 4u);
        if (v == needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_ne_scalar(const uint32_t *buf, size_t n, uint32_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, p + i * 4u, 4u);
        if (v != needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_eq_scalar(const uint16_t *buf, size_t n, uint16_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        uint16_t v;
        memcpy(&v, p + i * 2u, 2u);
        if (v == needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_ne_scalar(const uint16_t *buf, size_t n, uint16_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < n; i++) {
        uint16_t v;
        memcpy(&v, p + i * 2u, 2u);
        if (v != needle) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_count_gt_scalar(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 255u) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)buf;
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_byte_count_lt_scalar(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)buf;
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_count_gt_scalar(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == UINT32_MAX) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_count_lt_scalar(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u16_count_gt_scalar(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == UINT16_MAX) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u16_count_lt_scalar(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_find_gt_scalar(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == UINT32_MAX) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_lt_scalar(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_gt_scalar(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == UINT16_MAX) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_lt_scalar(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_count_gt_scalar(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MAX) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_count_lt_scalar(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MIN) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_find_gt_scalar(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MAX) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_find_lt_scalar(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MIN) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_count_gt_scalar(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MAX) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_count_lt_scalar(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MIN) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_find_gt_scalar(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MAX) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_find_lt_scalar(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MIN) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

int64_t kn_i32_sum_scalar(const int32_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (int64_t)buf[i];
    }
    return sum;
}

size_t kn_i32_eq_count_scalar(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == val) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_find_eq_scalar(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_find_ne_scalar(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_eq_count_scalar(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return 0;
    }
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == val) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_find_eq_scalar(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_find_ne_scalar(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_find_ne_scalar(const uint8_t *buf, size_t n, uint8_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

uint64_t kn_byte_sum_u64_scalar(const uint8_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    uint64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (uint64_t)buf[i];
    }
    return sum;
}

size_t kn_byte_find_eq_scalar(const uint8_t *buf, size_t n, uint8_t val) {
    if (!buf || n == 0) {
        return n;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

uint64_t kn_u16_sum_u64_scalar(const uint16_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    uint64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (uint64_t)buf[i];
    }
    return sum;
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

int kn_mat4_invert_scalar(float out[16], const float m[16]) {
    const float s0 = m[0] * m[5] - m[1] * m[4];
    const float s1 = m[0] * m[6] - m[2] * m[4];
    const float s2 = m[0] * m[7] - m[3] * m[4];
    const float s3 = m[1] * m[6] - m[2] * m[5];
    const float s4 = m[1] * m[7] - m[3] * m[5];
    const float s5 = m[2] * m[7] - m[3] * m[6];

    const float c5 = m[10] * m[15] - m[11] * m[14];
    const float c4 = m[9] * m[15] - m[11] * m[13];
    const float c3 = m[9] * m[14] - m[10] * m[13];
    const float c2 = m[8] * m[15] - m[11] * m[12];
    const float c1 = m[8] * m[14] - m[10] * m[12];
    const float c0 = m[8] * m[13] - m[9] * m[12];

    const float det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    if (!(fabsf(det) >= 1e-12f) || !isfinite(det)) {
        return 0;
    }

    const float inv_det = 1.0f / det;
    float tmp[16];
    tmp[0]  = ( m[5]  * c5 - m[6]  * c4 + m[7]  * c3) * inv_det;
    tmp[1]  = (-m[1]  * c5 + m[2]  * c4 - m[3]  * c3) * inv_det;
    tmp[2]  = ( m[13] * s5 - m[14] * s4 + m[15] * s3) * inv_det;
    tmp[3]  = (-m[9]  * s5 + m[10] * s4 - m[11] * s3) * inv_det;

    tmp[4]  = (-m[4]  * c5 + m[6]  * c2 - m[7]  * c1) * inv_det;
    tmp[5]  = ( m[0]  * c5 - m[2]  * c2 + m[3]  * c1) * inv_det;
    tmp[6]  = (-m[12] * s5 + m[14] * s2 - m[15] * s1) * inv_det;
    tmp[7]  = ( m[8]  * s5 - m[10] * s2 + m[11] * s1) * inv_det;

    tmp[8]  = ( m[4]  * c4 - m[5]  * c2 + m[7]  * c0) * inv_det;
    tmp[9]  = (-m[0]  * c4 + m[1]  * c2 - m[3]  * c0) * inv_det;
    tmp[10] = ( m[12] * s4 - m[13] * s2 + m[15] * s0) * inv_det;
    tmp[11] = (-m[8]  * s4 + m[9]  * s2 - m[11] * s0) * inv_det;

    tmp[12] = (-m[4]  * c3 + m[5]  * c1 - m[6]  * c0) * inv_det;
    tmp[13] = ( m[0]  * c3 - m[1]  * c1 + m[2]  * c0) * inv_det;
    tmp[14] = (-m[12] * s3 + m[13] * s1 - m[14] * s0) * inv_det;
    tmp[15] = ( m[8]  * s3 - m[9]  * s1 + m[10] * s0) * inv_det;

    memcpy(out, tmp, sizeof(tmp));
    return 1;
}

void kn_vec3_lerp_batch_scalar(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count) {
    if (!out_xyz || !a_xyz || !b_xyz || count == 0) {
        return;
    }
    const size_t n = count * 3;
    for (size_t i = 0; i < n; i++) {
        out_xyz[i] = a_xyz[i] + (b_xyz[i] - a_xyz[i]) * t;
    }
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

uint32_t kn_ray_obb4_wasm_simd128(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]) {
    const v128_t zero = wasm_f32x4_splat(0.0f);
    v128_t tmin = zero;
    v128_t tmax = wasm_f32x4_splat(t_max);

    const v128_t dx = wasm_f32x4_sub(wasm_f32x4_splat(origin[0]), wasm_v128_load(boxes->center_x));
    const v128_t dz = wasm_f32x4_sub(wasm_f32x4_splat(origin[2]), wasm_v128_load(boxes->center_z));
    const v128_t c = wasm_v128_load(boxes->cos_y);
    const v128_t s = wasm_v128_load(boxes->sin_y);

    const v128_t ox = wasm_f32x4_sub(wasm_f32x4_mul(dx, c), wasm_f32x4_mul(dz, s));
    const v128_t oz = wasm_f32x4_add(wasm_f32x4_mul(dx, s), wasm_f32x4_mul(dz, c));
    const v128_t wdx = wasm_f32x4_splat(dir[0]);
    const v128_t wdz = wasm_f32x4_splat(dir[2]);
    const v128_t rdx = wasm_f32x4_sub(wasm_f32x4_mul(wdx, c), wasm_f32x4_mul(wdz, s));
    const v128_t rdz = wasm_f32x4_add(wasm_f32x4_mul(wdx, s), wasm_f32x4_mul(wdz, c));

    v128_t par_miss = wasm_i32x4_splat(0);

    {
        const v128_t hx = wasm_v128_load(boxes->half_x);
        const v128_t nhx = wasm_f32x4_neg(hx);
        const v128_t par = wasm_f32x4_eq(rdx, zero);
        par_miss = wasm_v128_or(par_miss, wasm_v128_and(par,
            wasm_v128_or(wasm_f32x4_lt(ox, nhx), wasm_f32x4_gt(ox, hx))));
        const v128_t t1 = wasm_f32x4_div(wasm_f32x4_sub(nhx, ox), rdx);
        const v128_t t2 = wasm_f32x4_div(wasm_f32x4_sub(hx, ox), rdx);
        const v128_t ctmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        const v128_t ctmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
        tmin = wasm_v128_bitselect(tmin, ctmin, par);
        tmax = wasm_v128_bitselect(tmax, ctmax, par);
    }
    {
        const v128_t hz = wasm_v128_load(boxes->half_z);
        const v128_t nhz = wasm_f32x4_neg(hz);
        const v128_t par = wasm_f32x4_eq(rdz, zero);
        par_miss = wasm_v128_or(par_miss, wasm_v128_and(par,
            wasm_v128_or(wasm_f32x4_lt(oz, nhz), wasm_f32x4_gt(oz, hz))));
        const v128_t t1 = wasm_f32x4_div(wasm_f32x4_sub(nhz, oz), rdz);
        const v128_t t2 = wasm_f32x4_div(wasm_f32x4_sub(hz, oz), rdz);
        const v128_t ctmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        const v128_t ctmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
        tmin = wasm_v128_bitselect(tmin, ctmin, par);
        tmax = wasm_v128_bitselect(tmax, ctmax, par);
    }
    {
        const v128_t oy = wasm_f32x4_splat(origin[1]);
        const v128_t rdy = wasm_f32x4_splat(dir[1]);
        const v128_t min_y = wasm_v128_load(boxes->min_y);
        const v128_t max_y = wasm_v128_load(boxes->max_y);
        const v128_t par = wasm_f32x4_eq(rdy, zero);
        par_miss = wasm_v128_or(par_miss, wasm_v128_and(par,
            wasm_v128_or(wasm_f32x4_lt(oy, min_y), wasm_f32x4_gt(oy, max_y))));
        const v128_t t1 = wasm_f32x4_div(wasm_f32x4_sub(min_y, oy), rdy);
        const v128_t t2 = wasm_f32x4_div(wasm_f32x4_sub(max_y, oy), rdy);
        const v128_t ctmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
        const v128_t ctmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
        tmin = wasm_v128_bitselect(tmin, ctmin, par);
        tmax = wasm_v128_bitselect(tmax, ctmax, par);
    }

    if (out_tmin) {
        wasm_v128_store(out_tmin, tmin);
    }
    const v128_t hit = wasm_v128_andnot(wasm_f32x4_le(tmin, tmax), par_miss);
    return (uint32_t)wasm_i32x4_bitmask(hit);
}

size_t kn_aabb_sweep_batch_wasm_simd128(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits) {
    if (count == 0) {
        return 0;
    }
    if (!qmin || !qmax || !delta || !minx || !miny || !minz || !maxx || !maxy || !maxz) {
        if (out_hits) memset(out_hits, 0, count);
        return 0;
    }
    for (int k = 0; k < 3; k++) {
        if (!isfinite(qmin[k]) || !isfinite(qmax[k]) || !isfinite(delta[k])) {
            if (out_hits) memset(out_hits, 0, count);
            return 0;
        }
    }

    const int mov_x = (delta[0] != 0.0f);
    const int mov_y = (delta[1] != 0.0f);
    const int mov_z = (delta[2] != 0.0f);
    const float inv_dx = mov_x ? (1.0f / delta[0]) : 0.0f;
    const float inv_dy = mov_y ? (1.0f / delta[1]) : 0.0f;
    const float inv_dz = mov_z ? (1.0f / delta[2]) : 0.0f;

    const v128_t vzero = wasm_f32x4_splat(0.0f);
    const v128_t vone = wasm_f32x4_splat(1.0f);
    const v128_t vqminx = wasm_f32x4_splat(qmin[0]), vqmaxx = wasm_f32x4_splat(qmax[0]);
    const v128_t vqminy = wasm_f32x4_splat(qmin[1]), vqmaxy = wasm_f32x4_splat(qmax[1]);
    const v128_t vqminz = wasm_f32x4_splat(qmin[2]), vqmaxz = wasm_f32x4_splat(qmax[2]);
    const v128_t vidx = wasm_f32x4_splat(inv_dx);
    const v128_t vidy = wasm_f32x4_splat(inv_dy);
    const v128_t vidz = wasm_f32x4_splat(inv_dz);
    static const uint32_t lut4[16] = {
        0x00000000u, 0x00000001u, 0x00000100u, 0x00000101u,
        0x00010000u, 0x00010001u, 0x00010100u, 0x00010101u,
        0x01000000u, 0x01000001u, 0x01000100u, 0x01000101u,
        0x01010000u, 0x01010001u, 0x01010100u, 0x01010101u
    };
    static const uint8_t pop4[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};

    size_t hits = 0;
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        v128_t tmin = vzero;
        v128_t tmax = vone;
        v128_t static_ok = wasm_i32x4_splat(-1);

        {
            const v128_t bmin = wasm_v128_load(minx + i);
            const v128_t bmax = wasm_v128_load(maxx + i);
            if (mov_x) {
                const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(bmin, vqmaxx), vidx);
                const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(bmax, vqminx), vidx);
                tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
                tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
            } else {
                static_ok = wasm_v128_and(static_ok,
                    wasm_v128_and(wasm_f32x4_le(vqminx, bmax), wasm_f32x4_le(bmin, vqmaxx)));
            }
        }
        {
            const v128_t bmin = wasm_v128_load(miny + i);
            const v128_t bmax = wasm_v128_load(maxy + i);
            if (mov_y) {
                const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(bmin, vqmaxy), vidy);
                const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(bmax, vqminy), vidy);
                tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
                tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
            } else {
                static_ok = wasm_v128_and(static_ok,
                    wasm_v128_and(wasm_f32x4_le(vqminy, bmax), wasm_f32x4_le(bmin, vqmaxy)));
            }
        }
        {
            const v128_t bmin = wasm_v128_load(minz + i);
            const v128_t bmax = wasm_v128_load(maxz + i);
            if (mov_z) {
                const v128_t t1 = wasm_f32x4_mul(wasm_f32x4_sub(bmin, vqmaxz), vidz);
                const v128_t t2 = wasm_f32x4_mul(wasm_f32x4_sub(bmax, vqminz), vidz);
                tmin = wasm_f32x4_pmax(tmin, wasm_f32x4_pmin(t2, t1));
                tmax = wasm_f32x4_pmin(tmax, wasm_f32x4_pmax(t2, t1));
            } else {
                static_ok = wasm_v128_and(static_ok,
                    wasm_v128_and(wasm_f32x4_le(vqminz, bmax), wasm_f32x4_le(bmin, vqmaxz)));
            }
        }
        const uint32_t m = (uint32_t)wasm_i32x4_bitmask(
            wasm_v128_and(static_ok, wasm_f32x4_le(tmin, tmax)));
        hits += pop4[m];
        if (out_hits) {
            memcpy(out_hits + i, &lut4[m], 4);
        }
    }
    if (i < count) {
        hits += kn_aabb_sweep_batch_scalar(
            qmin, qmax, delta,
            minx + i, miny + i, minz + i,
            maxx + i, maxy + i, maxz + i,
            count - i, out_hits ? (out_hits + i) : NULL);
    }
    return hits;
}

static inline v128_t kn_w_sin_poly(v128_t x) {
    const v128_t inv_pi = wasm_f32x4_splat(0.31830988618379067f);
    const v128_t pi_hi = wasm_f32x4_splat(3.1415927410125732f);
    const v128_t pi_lo = wasm_f32x4_splat(-8.742277657347586e-8f);
    const v128_t k = wasm_f32x4_nearest(wasm_f32x4_mul(x, inv_pi));
    const v128_t odd_sign = wasm_i32x4_shl(wasm_i32x4_trunc_sat_f32x4(k), 31);
    v128_t r = wasm_f32x4_sub(wasm_f32x4_sub(x, wasm_f32x4_mul(k, pi_hi)), wasm_f32x4_mul(k, pi_lo));
    r = wasm_v128_xor(r, odd_sign);
    const v128_t r2 = wasm_f32x4_mul(r, r);
    v128_t p = wasm_f32x4_splat(2.605107635e-06f);
    p = wasm_f32x4_add(wasm_f32x4_mul(p, r2), wasm_f32x4_splat(-1.980901741e-04f));
    p = wasm_f32x4_add(wasm_f32x4_mul(p, r2), wasm_f32x4_splat(8.333050171e-03f));
    p = wasm_f32x4_add(wasm_f32x4_mul(p, r2), wasm_f32x4_splat(-1.666665795e-01f));
    p = wasm_f32x4_add(wasm_f32x4_mul(p, r2), wasm_f32x4_splat(1.0f));
    return wasm_f32x4_mul(r, p);
}

void kn_quat_slerp4_wasm_simd128(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t) {
    const v128_t zero = wasm_f32x4_splat(0.0f);
    const v128_t one = wasm_f32x4_splat(1.0f);
    const v128_t inf = wasm_f32x4_splat(INFINITY);
    const v128_t vt = wasm_f32x4_splat(t);
    const v128_t vomt = wasm_f32x4_sub(one, vt);

    v128_t vax = wasm_v128_load(ax), vay = wasm_v128_load(ay);
    v128_t vaz = wasm_v128_load(az), vaw = wasm_v128_load(aw);
    {
        const v128_t l2 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vax, vax), wasm_f32x4_mul(vay, vay)),
            wasm_f32x4_add(wasm_f32x4_mul(vaz, vaz), wasm_f32x4_mul(vaw, vaw)));
        const v128_t valid = wasm_v128_and(wasm_f32x4_gt(l2, zero), wasm_f32x4_lt(l2, inf));
        const v128_t inv = wasm_v128_and(valid, wasm_f32x4_div(one, wasm_f32x4_sqrt(l2)));
        vax = wasm_v128_and(valid, wasm_f32x4_mul(vax, inv));
        vay = wasm_v128_and(valid, wasm_f32x4_mul(vay, inv));
        vaz = wasm_v128_and(valid, wasm_f32x4_mul(vaz, inv));
        vaw = wasm_v128_bitselect(wasm_f32x4_mul(vaw, inv), one, valid);
    }

    v128_t vbx = wasm_v128_load(bx), vby = wasm_v128_load(by);
    v128_t vbz = wasm_v128_load(bz), vbw = wasm_v128_load(bw);
    {
        const v128_t l2 = wasm_f32x4_add(
            wasm_f32x4_add(wasm_f32x4_mul(vbx, vbx), wasm_f32x4_mul(vby, vby)),
            wasm_f32x4_add(wasm_f32x4_mul(vbz, vbz), wasm_f32x4_mul(vbw, vbw)));
        const v128_t valid = wasm_v128_and(wasm_f32x4_gt(l2, zero), wasm_f32x4_lt(l2, inf));
        const v128_t inv = wasm_v128_and(valid, wasm_f32x4_div(one, wasm_f32x4_sqrt(l2)));
        vbx = wasm_v128_and(valid, wasm_f32x4_mul(vbx, inv));
        vby = wasm_v128_and(valid, wasm_f32x4_mul(vby, inv));
        vbz = wasm_v128_and(valid, wasm_f32x4_mul(vbz, inv));
        vbw = wasm_v128_bitselect(wasm_f32x4_mul(vbw, inv), one, valid);
    }

    v128_t dot = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(vax, vbx), wasm_f32x4_mul(vay, vby)),
        wasm_f32x4_add(wasm_f32x4_mul(vaz, vbz), wasm_f32x4_mul(vaw, vbw)));
    const v128_t sign = wasm_v128_and(dot, wasm_i32x4_splat((int32_t)0x80000000u));
    dot = wasm_v128_xor(dot, sign);
    vbx = wasm_v128_xor(vbx, sign);
    vby = wasm_v128_xor(vby, sign);
    vbz = wasm_v128_xor(vbz, sign);
    vbw = wasm_v128_xor(vbw, sign);
    dot = wasm_f32x4_pmax(zero, wasm_f32x4_pmin(one, dot));

    const v128_t thresh = wasm_f32x4_splat(0.9995f);
    const v128_t linear = wasm_f32x4_gt(dot, thresh);
    const v128_t sd = wasm_f32x4_pmin(thresh, dot);

    const v128_t om = wasm_f32x4_sub(one, sd);
    const v128_t inv_sin = wasm_f32x4_div(one, wasm_f32x4_sqrt(wasm_f32x4_mul(om, wasm_f32x4_add(one, sd))));
    v128_t ap = wasm_f32x4_splat(-1.211737770e-03f);
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(6.491521428e-03f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(-1.684105241e-02f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(3.072212242e-02f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(-5.011430310e-02f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(8.896885320e-02f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(-2.145981556e-01f));
    ap = wasm_f32x4_add(wasm_f32x4_mul(ap, sd), wasm_f32x4_splat(1.570796298e+00f));
    const v128_t theta = wasm_f32x4_mul(wasm_f32x4_sqrt(om), ap);

    const v128_t s0 = wasm_v128_bitselect(vomt, wasm_f32x4_mul(kn_w_sin_poly(wasm_f32x4_mul(vomt, theta)), inv_sin), linear);
    const v128_t s1 = wasm_v128_bitselect(vt, wasm_f32x4_mul(kn_w_sin_poly(wasm_f32x4_mul(vt, theta)), inv_sin), linear);

    v128_t rx = wasm_f32x4_add(wasm_f32x4_mul(s0, vax), wasm_f32x4_mul(s1, vbx));
    v128_t ry = wasm_f32x4_add(wasm_f32x4_mul(s0, vay), wasm_f32x4_mul(s1, vby));
    v128_t rz = wasm_f32x4_add(wasm_f32x4_mul(s0, vaz), wasm_f32x4_mul(s1, vbz));
    v128_t rw = wasm_f32x4_add(wasm_f32x4_mul(s0, vaw), wasm_f32x4_mul(s1, vbw));

    const v128_t lq = wasm_f32x4_add(
        wasm_f32x4_add(wasm_f32x4_mul(rx, rx), wasm_f32x4_mul(ry, ry)),
        wasm_f32x4_add(wasm_f32x4_mul(rz, rz), wasm_f32x4_mul(rw, rw)));
    const v128_t valid = wasm_v128_and(wasm_f32x4_gt(lq, zero), wasm_f32x4_lt(lq, inf));
    const v128_t inv = wasm_v128_and(valid, wasm_f32x4_div(one, wasm_f32x4_sqrt(lq)));
    rx = wasm_v128_and(valid, wasm_f32x4_mul(rx, inv));
    ry = wasm_v128_and(valid, wasm_f32x4_mul(ry, inv));
    rz = wasm_v128_and(valid, wasm_f32x4_mul(rz, inv));
    rw = wasm_v128_bitselect(wasm_f32x4_mul(rw, inv), one, valid);

    wasm_v128_store(ox, rx);
    wasm_v128_store(oy, ry);
    wasm_v128_store(oz, rz);
    wasm_v128_store(ow, rw);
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

void kn_ws_mask_copy_wasm_simd128(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask) {
    if (!dst || !src || len == 0) {
        return;
    }
    const v128_t vmask = wasm_i32x4_splat((int32_t)mask);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        v128_t v = wasm_v128_load(src + i);
        wasm_v128_store(dst + i, wasm_v128_xor(v, vmask));
    }
    uint8_t key[4];
    memcpy(key, &mask, 4);
    for (; i < len; i++) {
        dst[i] = (uint8_t)(src[i] ^ key[i & 3u]);
    }
}

int kn_utf8_valid_wasm_simd128(const uint8_t *s, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!s) {
        return 0;
    }
    const v128_t b1_hi = wasm_u8x16_make(
        0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x05, 0x01, 0x19, 0xE1);
    const v128_t b1_lo = wasm_u8x16_make(
        0x2F, 0x07, 0x03, 0x03, 0x43, 0x83, 0x83, 0x83,
        0x83, 0x83, 0x83, 0x83, 0x83, 0x93, 0x83, 0x83);
    const v128_t b2_hi = wasm_u8x16_make(
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0xAE, 0xCE, 0xD6, 0xD6, 0x01, 0x01, 0x01, 0x01);
    const v128_t inc_thresh = wasm_u8x16_make(
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xEF, 0xDF, 0xBF);
    const v128_t c0f = wasm_i8x16_splat(0x0F);
    const v128_t cdf = wasm_i8x16_splat((int8_t)0xDF);
    const v128_t cef = wasm_i8x16_splat((int8_t)0xEF);
    const v128_t c02 = wasm_i8x16_splat(0x02);
    const v128_t zero = wasm_i8x16_splat(0);

    v128_t prev = zero;
    v128_t prev_inc = zero;
    v128_t err = zero;
    size_t i = 0;

    while (i + 16 <= len) {
        if (!wasm_v128_any_true(prev_inc) && i + 32 <= len) {
            v128_t a = wasm_v128_load(s + i);
            v128_t b = wasm_v128_load(s + i + 16);
            if (wasm_i8x16_bitmask(wasm_v128_or(a, b)) == 0) {
                if (wasm_v128_any_true(err)) {
                    return 0;
                }
                prev = zero;
                i += 32;
                continue;
            }
        }
        v128_t cur = wasm_v128_load(s + i);
        if (wasm_i8x16_bitmask(cur) == 0) {
            err = wasm_v128_or(err, prev_inc);
            if (wasm_v128_any_true(err)) {
                return 0;
            }
            prev = zero;
            prev_inc = zero;
            i += 16;
            continue;
        }
        const v128_t p1 = wasm_i8x16_shuffle(prev, cur,
            15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30);
        const v128_t p2 = wasm_i8x16_shuffle(prev, cur,
            14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
        const v128_t p3 = wasm_i8x16_shuffle(prev, cur,
            13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28);
        const v128_t t1 = wasm_i8x16_swizzle(b1_hi, wasm_v128_and(wasm_u16x8_shr(p1, 4), c0f));
        const v128_t t2 = wasm_i8x16_swizzle(b1_lo, wasm_v128_and(p1, c0f));
        const v128_t t3 = wasm_i8x16_swizzle(b2_hi, wasm_v128_and(wasm_u16x8_shr(cur, 4), c0f));
        const v128_t sc = wasm_v128_and(wasm_v128_and(t1, t2), t3);
        const v128_t mbc_raw = wasm_v128_or(wasm_u8x16_sub_sat(p2, cdf), wasm_u8x16_sub_sat(p3, cef));
        const v128_t mbc = wasm_v128_and(wasm_i8x16_gt(mbc_raw, zero), c02);
        err = wasm_v128_or(err, wasm_v128_xor(sc, mbc));
        prev_inc = wasm_u8x16_sub_sat(cur, inc_thresh);
        prev = cur;
        i += 16;
    }

    if (i < len) {
        uint8_t tail[16];
        memset(tail, 0, sizeof(tail));
        memcpy(tail, s + i, len - i);
        const v128_t cur = wasm_v128_load(tail);
        const v128_t p1 = wasm_i8x16_shuffle(prev, cur,
            15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30);
        const v128_t p2 = wasm_i8x16_shuffle(prev, cur,
            14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
        const v128_t p3 = wasm_i8x16_shuffle(prev, cur,
            13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28);
        const v128_t t1 = wasm_i8x16_swizzle(b1_hi, wasm_v128_and(wasm_u16x8_shr(p1, 4), c0f));
        const v128_t t2 = wasm_i8x16_swizzle(b1_lo, wasm_v128_and(p1, c0f));
        const v128_t t3 = wasm_i8x16_swizzle(b2_hi, wasm_v128_and(wasm_u16x8_shr(cur, 4), c0f));
        const v128_t sc = wasm_v128_and(wasm_v128_and(t1, t2), t3);
        const v128_t mbc_raw = wasm_v128_or(wasm_u8x16_sub_sat(p2, cdf), wasm_u8x16_sub_sat(p3, cef));
        const v128_t mbc = wasm_v128_and(wasm_i8x16_gt(mbc_raw, zero), c02);
        err = wasm_v128_or(err, wasm_v128_xor(sc, mbc));
        prev_inc = wasm_u8x16_sub_sat(cur, inc_thresh);
    }

    err = wasm_v128_or(err, prev_inc);
    return !wasm_v128_any_true(err);
}

void kn_hex_encode_wasm_simd128(char *out, const uint8_t *in, size_t len) {
    if (!out || !in || len == 0) {
        return;
    }
    const v128_t lut = wasm_u8x16_make(
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f');
    const v128_t mask = wasm_i8x16_splat(0x0F);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(in + i);
        const v128_t hi = wasm_i8x16_swizzle(lut, wasm_v128_and(wasm_u16x8_shr(v, 4), mask));
        const v128_t lo = wasm_i8x16_swizzle(lut, wasm_v128_and(v, mask));
        const v128_t out_lo = wasm_i8x16_shuffle(hi, lo,
            0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
        const v128_t out_hi = wasm_i8x16_shuffle(hi, lo,
            8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
        wasm_v128_store(out + i * 2, out_lo);
        wasm_v128_store(out + i * 2 + 16, out_hi);
    }
    static const char hex[] = "0123456789abcdef";
    for (; i < len; i++) {
        out[2 * i] = hex[in[i] >> 4];
        out[2 * i + 1] = hex[in[i] & 15u];
    }
}

int kn_hex_decode_wasm_simd128(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if ((len & 1u) != 0 || !out || !in || (len >> 1) > (size_t)INT_MAX) {
        return -1;
    }
    const v128_t lut_hi = wasm_u8x16_make(
        0, 0, 0, 1, 2, 0, 2, 0,
        0, 0, 0, 0, 0, 0, 0, 0);
    const v128_t lut_lo = wasm_u8x16_make(
        1, 3, 3, 3, 3, 3, 3, 1,
        1, 1, 0, 0, 0, 0, 0, 0);
    const v128_t lut_off = wasm_u8x16_make(
        0, 0, 0, 0, 9, 0, 9, 0,
        0, 0, 0, 0, 0, 0, 0, 0);
    const v128_t c0f = wasm_i8x16_splat(0x0F);
    const v128_t zero = wasm_i8x16_splat(0);

    size_t i = 0;
    for (; i + 32 <= len; i += 32) {
        const v128_t v0 = wasm_v128_load(in + i);
        const v128_t v1 = wasm_v128_load(in + i + 16);

        const v128_t h0 = wasm_v128_and(wasm_u16x8_shr(v0, 4), c0f);
        const v128_t l0 = wasm_v128_and(v0, c0f);
        const v128_t ok0 = wasm_v128_and(
            wasm_i8x16_swizzle(lut_hi, h0),
            wasm_i8x16_swizzle(lut_lo, l0));

        const v128_t h1 = wasm_v128_and(wasm_u16x8_shr(v1, 4), c0f);
        const v128_t l1 = wasm_v128_and(v1, c0f);
        const v128_t ok1 = wasm_v128_and(
            wasm_i8x16_swizzle(lut_hi, h1),
            wasm_i8x16_swizzle(lut_lo, l1));

        const v128_t bad = wasm_v128_or(wasm_i8x16_eq(ok0, zero), wasm_i8x16_eq(ok1, zero));
        if (wasm_v128_any_true(bad)) {
            return -1;
        }

        const v128_t n0 = wasm_i8x16_add(l0, wasm_i8x16_swizzle(lut_off, h0));
        const v128_t n1 = wasm_i8x16_add(l1, wasm_i8x16_swizzle(lut_off, h1));
        const v128_t ev = wasm_i8x16_shuffle(n0, n1,
            0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
        const v128_t od = wasm_i8x16_shuffle(n0, n1,
            1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
        wasm_v128_store(out + (i >> 1), wasm_v128_or(wasm_i16x8_shl(ev, 4), od));
    }

    for (; i < len; i += 2) {
        int hi = kn_hex_val((unsigned char)in[i]);
        int lo = kn_hex_val((unsigned char)in[i + 1]);
        if (hi < 0 || lo < 0) {
            return -1;
        }
        out[i >> 1] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(len >> 1);
}

void kn_base64_encode_wasm_simd128(char *out, const uint8_t *in, size_t len) {
    if (!out || !in || len == 0) {
        return;
    }
    const v128_t shuf = wasm_u8x16_make(
        1, 0, 2, 1, 4, 3, 5, 4, 7, 6, 8, 7, 10, 9, 11, 10);
    const v128_t lut = wasm_i8x16_make(
        65, 71, -4, -4, -4, -4, -4, -4,
        -4, -4, -4, -4, -19, -16, 0, 0);
    const v128_t m_idx0 = wasm_u32x4_splat(0x0000fc00u);
    const v128_t m_idx1 = wasm_u32x4_splat(0x000003f0u);
    const v128_t m_idx2 = wasm_u32x4_splat(0x0fc00000u);
    const v128_t m_idx3 = wasm_u32x4_splat(0x003f0000u);
    const v128_t c51 = wasm_u8x16_splat(51);
    const v128_t c25 = wasm_i8x16_splat(25);

    size_t i = 0;
    size_t o = 0;
    for (; i + 16 <= len; i += 12, o += 16) {
        const v128_t raw = wasm_v128_load(in + i);
        const v128_t w = wasm_i8x16_swizzle(raw, shuf);
        const v128_t i0 = wasm_u32x4_shr(wasm_v128_and(w, m_idx0), 10);
        const v128_t i1 = wasm_i32x4_shl(wasm_v128_and(w, m_idx1), 4);
        const v128_t i2 = wasm_u32x4_shr(wasm_v128_and(w, m_idx2), 6);
        const v128_t i3 = wasm_i32x4_shl(wasm_v128_and(w, m_idx3), 8);
        const v128_t idx = wasm_v128_or(wasm_v128_or(i0, i1), wasm_v128_or(i2, i3));
        v128_t r = wasm_u8x16_sub_sat(idx, c51);
        r = wasm_i8x16_sub(r, wasm_i8x16_gt(idx, c25));
        wasm_v128_store(out + o, wasm_i8x16_add(idx, wasm_i8x16_swizzle(lut, r)));
    }
    if (i < len) {
        kn_base64_encode_scalar(out + o, in + i, len - i);
    }
}

int kn_base64_decode_wasm_simd128(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (!out || !in) {
        return -1;
    }
    size_t eff_len = 0;
    size_t nbytes = 0;
    if (kn_b64_strip_pad(in, len, &eff_len, &nbytes) != 0) {
        return -1;
    }
    const v128_t lut_hi = wasm_u8x16_make(
        0x00, 0x00, 0x03, 0x04, 0x08, 0x10, 0x20, 0x40,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
    const v128_t lut_lo = wasm_u8x16_make(
        0x54, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C,
        0x7C, 0x7C, 0x78, 0x29, 0x28, 0x28, 0x28, 0x2A);
    const v128_t lut_off = wasm_i8x16_make(
        0, 16, 19, 4, -65, -65, -71, -71,
        0, 0, 0, 0, 0, 0, 0, 0);
    const v128_t pack_shuf = wasm_u8x16_make(
        2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, 0x80, 0x80, 0x80, 0x80);
    const v128_t c0f = wasm_i8x16_splat(0x0F);
    const v128_t c_slash = wasm_i8x16_splat('/');
    const v128_t zero = wasm_i8x16_splat(0);
    const v128_t m0 = wasm_u32x4_splat(0x0000003fu);
    const v128_t m1 = wasm_u32x4_splat(0x00003f00u);
    const v128_t m2 = wasm_u32x4_splat(0x003f0000u);

    size_t i = 0;
    size_t o = 0;
    for (; i + 16 <= eff_len; i += 16, o += 12) {
        const v128_t v = wasm_v128_load(in + i);
        const v128_t hi = wasm_v128_and(wasm_u16x8_shr(v, 4), c0f);
        const v128_t lo = wasm_v128_and(v, c0f);
        const v128_t ok = wasm_v128_and(
            wasm_i8x16_swizzle(lut_hi, hi),
            wasm_i8x16_swizzle(lut_lo, lo));
        if (wasm_v128_any_true(wasm_i8x16_eq(ok, zero))) {
            return -1;
        }
        const v128_t eq_slash = wasm_i8x16_eq(v, c_slash);
        const v128_t val = wasm_i8x16_add(
            v, wasm_i8x16_swizzle(lut_off, wasm_i8x16_add(hi, eq_slash)));
        const v128_t b0 = wasm_i32x4_shl(wasm_v128_and(val, m0), 18);
        const v128_t b1 = wasm_i32x4_shl(wasm_v128_and(val, m1), 4);
        const v128_t b2 = wasm_u32x4_shr(wasm_v128_and(val, m2), 10);
        const v128_t b3 = wasm_u32x4_shr(val, 24);
        const v128_t d = wasm_v128_or(wasm_v128_or(b0, b1), wasm_v128_or(b2, b3));
        const v128_t packed = wasm_i8x16_swizzle(d, pack_shuf);
        const uint64_t lo8 = (uint64_t)wasm_i64x2_extract_lane(packed, 0);
        const uint32_t hi4 = (uint32_t)wasm_i32x4_extract_lane(packed, 2);
        memcpy(out + o, &lo8, 8);
        memcpy(out + o + 8, &hi4, 4);
    }
    if (i < eff_len) {
        if (kn_b64_decode_tail(out + o, in + i, eff_len - i) < 0) {
            return -1;
        }
    }
    return (int)nbytes;
}

int kn_base64url_decode_wasm_simd128(uint8_t *out, const char *in, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (!out || !in) {
        return -1;
    }
    size_t eff_len = 0;
    size_t nbytes = 0;
    if (kn_b64_strip_pad(in, len, &eff_len, &nbytes) != 0) {
        return -1;
    }
    const v128_t lut_hi = wasm_u8x16_make(
        0x00, 0x00, 0x01, 0x04, 0x08, 0x12, 0x20, 0x40,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
    const v128_t lut_lo = wasm_u8x16_make(
        0x54, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C,
        0x7C, 0x7C, 0x78, 0x28, 0x28, 0x29, 0x28, 0x2A);
    const v128_t lut_off = wasm_i8x16_make(
        0, 0, 17, 4, -65, -65, -71, -71,
        0, 0, 0, 0, 0, 0, 0, 0);
    const v128_t pack_shuf = wasm_u8x16_make(
        2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, 0x80, 0x80, 0x80, 0x80);
    const v128_t c0f = wasm_i8x16_splat(0x0F);
    const v128_t c_us = wasm_i8x16_splat('_');
    const v128_t c_33 = wasm_i8x16_splat(33);
    const v128_t zero = wasm_i8x16_splat(0);
    const v128_t m0 = wasm_u32x4_splat(0x0000003fu);
    const v128_t m1 = wasm_u32x4_splat(0x00003f00u);
    const v128_t m2 = wasm_u32x4_splat(0x003f0000u);

    size_t i = 0;
    size_t o = 0;
    for (; i + 16 <= eff_len; i += 16, o += 12) {
        const v128_t v = wasm_v128_load(in + i);
        const v128_t hi = wasm_v128_and(wasm_u16x8_shr(v, 4), c0f);
        const v128_t lo = wasm_v128_and(v, c0f);
        const v128_t ok = wasm_v128_and(
            wasm_i8x16_swizzle(lut_hi, hi),
            wasm_i8x16_swizzle(lut_lo, lo));
        if (wasm_v128_any_true(wasm_i8x16_eq(ok, zero))) {
            return -1;
        }
        const v128_t eq_us = wasm_i8x16_eq(v, c_us);
        const v128_t off = wasm_i8x16_add(
            wasm_i8x16_swizzle(lut_off, hi),
            wasm_v128_and(eq_us, c_33));
        const v128_t val = wasm_i8x16_add(v, off);
        const v128_t b0 = wasm_i32x4_shl(wasm_v128_and(val, m0), 18);
        const v128_t b1 = wasm_i32x4_shl(wasm_v128_and(val, m1), 4);
        const v128_t b2 = wasm_u32x4_shr(wasm_v128_and(val, m2), 10);
        const v128_t b3 = wasm_u32x4_shr(val, 24);
        const v128_t d = wasm_v128_or(wasm_v128_or(b0, b1), wasm_v128_or(b2, b3));
        const v128_t packed = wasm_i8x16_swizzle(d, pack_shuf);
        const uint64_t lo8 = (uint64_t)wasm_i64x2_extract_lane(packed, 0);
        const uint32_t hi4 = (uint32_t)wasm_i32x4_extract_lane(packed, 2);
        memcpy(out + o, &lo8, 8);
        memcpy(out + o + 8, &hi4, 4);
    }
    if (i < eff_len) {
        if (kn_b64url_decode_tail(out + o, in + i, eff_len - i) < 0) {
            return -1;
        }
    }
    return (int)nbytes;
}

size_t kn_json_escape_scan_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const v128_t c_quote = wasm_i8x16_splat('"');
    const v128_t c_bslash = wasm_i8x16_splat('\\');
    const v128_t c_1f = wasm_u8x16_splat(0x1F);
    const v128_t zero = wasm_i8x16_splat(0);

    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(s + i);
        const v128_t is_q = wasm_i8x16_eq(v, c_quote);
        const v128_t is_b = wasm_i8x16_eq(v, c_bslash);
        const v128_t is_c = wasm_i8x16_eq(wasm_u8x16_sub_sat(v, c_1f), zero);
        const int mask = wasm_i8x16_bitmask(wasm_v128_or(wasm_v128_or(is_q, is_b), is_c));
        if (mask != 0) {
            return i + (size_t)__builtin_ctz((unsigned int)mask);
        }
    }
    for (; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c == '"' || c == '\\') {
            return i;
        }
    }
    return len;
}

void kn_ascii_tolower_wasm_simd128(char *dst, const char *src, size_t len) {
    if (!dst || !src || len == 0) {
        return;
    }
    const v128_t c40 = wasm_i8x16_splat(0x40);
    const v128_t c5b = wasm_i8x16_splat(0x5B);
    const v128_t c20 = wasm_i8x16_splat(0x20);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(src + i);
        const v128_t is_upper = wasm_v128_and(wasm_i8x16_gt(v, c40), wasm_i8x16_gt(c5b, v));
        const v128_t add = wasm_v128_and(is_upper, c20);
        wasm_v128_store(dst + i, wasm_i8x16_add(v, add));
    }
    for (; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 0x20u) : c);
    }
}

void kn_ascii_toupper_wasm_simd128(char *dst, const char *src, size_t len) {
    if (!dst || !src || len == 0) {
        return;
    }
    const v128_t c60 = wasm_i8x16_splat(0x60);
    const v128_t c7b = wasm_i8x16_splat(0x7B);
    const v128_t c20 = wasm_i8x16_splat(0x20);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(src + i);
        const v128_t is_lower = wasm_v128_and(wasm_i8x16_gt(v, c60), wasm_i8x16_gt(c7b, v));
        const v128_t sub = wasm_v128_and(is_lower, c20);
        wasm_v128_store(dst + i, wasm_i8x16_sub(v, sub));
    }
    for (; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (char)((c >= 'a' && c <= 'z') ? (c - 0x20u) : c);
    }
}

size_t kn_memchr2_wasm_simd128(const void *s, size_t len, uint8_t a, uint8_t b) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t va = wasm_i8x16_splat((int8_t)a);
    const v128_t vb = wasm_i8x16_splat((int8_t)b);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t eq = wasm_v128_or(wasm_i8x16_eq(v, va), wasm_i8x16_eq(v, vb));
        const int mask = wasm_i8x16_bitmask(eq);
        if (mask != 0) {
            return i + (size_t)__builtin_ctz((unsigned int)mask);
        }
    }
    for (; i < len; i++) {
        if (p[i] == a || p[i] == b) {
            return i;
        }
    }
    return len;
}

size_t kn_memchr1_wasm_simd128(const void *s, size_t len, uint8_t a) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t va = wasm_i8x16_splat((int8_t)a);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const int mask = wasm_i8x16_bitmask(wasm_i8x16_eq(v, va));
        if (mask != 0) {
            return i + (size_t)__builtin_ctz((unsigned int)mask);
        }
    }
    for (; i < len; i++) {
        if (p[i] == a) {
            return i;
        }
    }
    return len;
}

int kn_ascii_eq_ci_wasm_simd128(const char *a, const char *b, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!a || !b) {
        return 0;
    }
    if (a == b) {
        return 1;
    }
    const v128_t c20 = wasm_i8x16_splat(0x20);
    const v128_t c60 = wasm_i8x16_splat(0x60);
    const v128_t c7b = wasm_i8x16_splat(0x7B);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t va = wasm_v128_load(a + i);
        const v128_t vb = wasm_v128_load(b + i);
        const v128_t diff = wasm_v128_xor(va, vb);
        const v128_t lc = wasm_v128_or(va, c20);
        const v128_t is_alpha = wasm_v128_and(wasm_i8x16_gt(lc, c60), wasm_i8x16_gt(c7b, lc));
        const v128_t allow = wasm_v128_and(is_alpha, c20);
        const v128_t bad = wasm_v128_and(diff, wasm_v128_not(allow));
        if (wasm_v128_any_true(bad)) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca |= 0x20u;
        if (cb >= 'A' && cb <= 'Z') cb |= 0x20u;
        if (ca != cb) {
            return 0;
        }
    }
    return 1;
}

int kn_memcmp_eq_wasm_simd128(const void *a, const void *b, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!a || !b) {
        return 0;
    }
    if (a == b) {
        return 1;
    }
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t va = wasm_v128_load(pa + i);
        const v128_t vb = wasm_v128_load(pb + i);
        if (wasm_v128_any_true(wasm_v128_xor(va, vb))) {
            return 0;
        }
    }
    for (; i < len; i++) {
        if (pa[i] != pb[i]) {
            return 0;
        }
    }
    return 1;
}

size_t kn_byte_count_wasm_simd128(const void *s, size_t len, uint8_t needle) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t vn = wasm_i8x16_splat((int8_t)needle);
    size_t count = 0;
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const int mask = wasm_i8x16_bitmask(wasm_i8x16_eq(v, vn));
        count += (size_t)__builtin_popcount((unsigned int)mask);
    }
    for (; i < len; i++) {
        if (p[i] == needle) {
            count++;
        }
    }
    return count;
}

size_t kn_memchr_not_wasm_simd128(const void *s, size_t len, uint8_t needle) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t vn = wasm_i8x16_splat((int8_t)needle);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const int mask = wasm_i8x16_bitmask(wasm_i8x16_eq(v, vn));
        if (mask != 0xFFFF) {
            return i + (size_t)__builtin_ctz((unsigned int)(~mask & 0xFFFF));
        }
    }
    for (; i < len; i++) {
        if (p[i] != needle) {
            return i;
        }
    }
    return len;
}

void kn_xor_key_stream_wasm_simd128(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len) {
    if (!out || !a || !b || len == 0) {
        return;
    }
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t va = wasm_v128_load(a + i);
        const v128_t vb = wasm_v128_load(b + i);
        wasm_v128_store(out + i, wasm_v128_xor(va, vb));
    }
    for (; i < len; i++) {
        out[i] = (uint8_t)(a[i] ^ b[i]);
    }
}

int kn_byte_minmax_wasm_simd128(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    uint8_t mn = 255u;
    uint8_t mx = 0u;
    size_t i = 0;
    if (len >= 16) {
        v128_t vmin = wasm_v128_load(p);
        v128_t vmax = vmin;
        for (i = 16; i + 16 <= len; i += 16) {
            const v128_t v = wasm_v128_load(p + i);
            vmin = wasm_u8x16_min(vmin, v);
            vmax = wasm_u8x16_max(vmax, v);
        }
        vmin = wasm_u8x16_min(vmin, wasm_i8x16_shuffle(vmin, vmin, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7));
        vmax = wasm_u8x16_max(vmax, wasm_i8x16_shuffle(vmax, vmax, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7));
        vmin = wasm_u8x16_min(vmin, wasm_i8x16_shuffle(vmin, vmin, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3));
        vmax = wasm_u8x16_max(vmax, wasm_i8x16_shuffle(vmax, vmax, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3));
        vmin = wasm_u8x16_min(vmin, wasm_i8x16_shuffle(vmin, vmin, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1));
        vmax = wasm_u8x16_max(vmax, wasm_i8x16_shuffle(vmax, vmax, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1));
        vmin = wasm_u8x16_min(vmin, wasm_i8x16_shuffle(vmin, vmin, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0));
        vmax = wasm_u8x16_max(vmax, wasm_i8x16_shuffle(vmax, vmax, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0));
        mn = wasm_u8x16_extract_lane(vmin, 0);
        mx = wasm_u8x16_extract_lane(vmax, 0);
    } else {
        mn = mx = p[0];
        i = 1;
    }
    for (; i < len; i++) {
        uint8_t c = p[i];
        if (c < mn) mn = c;
        if (c > mx) mx = c;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_mem_is_zero_wasm_simd128(const void *s, size_t len) {
    if (len == 0) {
        return 1;
    }
    if (!s) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        if (wasm_v128_any_true(v)) {
            return 0;
        }
    }
    for (; i < len; i++) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

int kn_ascii_all_digits_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t bias = wasm_i8x16_splat((int8_t)0xB0);
    const v128_t lim = wasm_i8x16_splat((int8_t)0x89);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t bad = wasm_i8x16_gt(wasm_i8x16_sub(v, bias), lim);
        if (wasm_i8x16_bitmask(bad) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        if ((unsigned char)(p[i] - (unsigned char)'0') > 9u) {
            return 0;
        }
    }
    return 1;
}

uint32_t kn_u32_sum_wasm_simd128(const uint32_t *data, size_t count) {
    if (!data || count == 0) {
        return 0u;
    }
    v128_t acc = wasm_i32x4_splat(0);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        const v128_t v = wasm_v128_load(data + i);
        acc = wasm_i32x4_add(acc, v);
    }
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 2, 3, 0, 1));
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 1, 0, 3, 2));
    uint32_t sum = (uint32_t)wasm_i32x4_extract_lane(acc, 0);
    for (; i < count; i++) {
        sum += data[i];
    }
    return sum;
}

int kn_ascii_all_hex_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t dig_bias = wasm_i8x16_splat((int8_t)0xB0);
    const v128_t dig_lim = wasm_i8x16_splat((int8_t)0x89);
    const v128_t fold = wasm_i8x16_splat(0x20);
    const v128_t hex_bias = wasm_i8x16_splat((int8_t)0xE1);
    const v128_t hex_lim = wasm_i8x16_splat((int8_t)0x85);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t not_dig = wasm_i8x16_gt(wasm_i8x16_sub(v, dig_bias), dig_lim);
        const v128_t vf = wasm_v128_or(v, fold);
        const v128_t not_hex = wasm_i8x16_gt(wasm_i8x16_sub(vf, hex_bias), hex_lim);
        if (wasm_i8x16_bitmask(wasm_v128_and(not_dig, not_hex)) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if ((unsigned char)(c - (unsigned char)'0') > 9u &&
            (unsigned char)((c | 0x20u) - (unsigned char)'a') > 5u) {
            return 0;
        }
    }
    return 1;
}

int kn_u32_minmax_wasm_simd128(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    uint32_t mn = 0xFFFFFFFFu;
    uint32_t mx = 0u;
    size_t i = 0;
    if (count >= 4) {
        v128_t vmin = wasm_v128_load(data);
        v128_t vmax = vmin;
        for (i = 4; i + 4 <= count; i += 4) {
            const v128_t v = wasm_v128_load(data + i);
            vmin = wasm_u32x4_min(vmin, v);
            vmax = wasm_u32x4_max(vmax, v);
        }
        vmin = wasm_u32x4_min(vmin, wasm_i32x4_shuffle(vmin, vmin, 2, 3, 0, 1));
        vmin = wasm_u32x4_min(vmin, wasm_i32x4_shuffle(vmin, vmin, 1, 0, 3, 2));
        vmax = wasm_u32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 2, 3, 0, 1));
        vmax = wasm_u32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 1, 0, 3, 2));
        mn = wasm_u32x4_extract_lane(vmin, 0);
        mx = wasm_u32x4_extract_lane(vmax, 0);
    } else {
        mn = mx = data[0];
        i = 1;
    }
    for (; i < count; i++) {
        uint32_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_ascii_all_printable_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t bias = wasm_i8x16_splat((int8_t)0xA0);
    const v128_t lim = wasm_i8x16_splat((int8_t)0xDE);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t bad = wasm_i8x16_gt(wasm_i8x16_sub(v, bias), lim);
        if (wasm_i8x16_bitmask(bad) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if ((unsigned char)(c - 0x20u) > 0x5Eu) {
            return 0;
        }
    }
    return 1;
}

size_t kn_u32_eq_count_wasm_simd128(const uint32_t *data, size_t count, uint32_t needle) {
    if (!data || count == 0) {
        return 0;
    }
    const v128_t vn = wasm_i32x4_splat((int32_t)needle);
    size_t hits = 0;
    size_t i = 0;
    /* Accumulate lane-wise -(-1) in bounded chunks so 32-bit lanes cannot overflow. */
    while (i + 4 <= count) {
        size_t chunk = (count - i) & ~(size_t)3u;
        if (chunk > (1u << 28)) {
            chunk = (1u << 28);
        }
        size_t end = i + chunk;
        v128_t acc = wasm_i32x4_splat(0);
        for (; i < end; i += 4) {
            const v128_t v = wasm_v128_load(data + i);
            acc = wasm_i32x4_sub(acc, wasm_i32x4_eq(v, vn));
        }
        hits += (size_t)(uint32_t)wasm_i32x4_extract_lane(acc, 0) +
                (size_t)(uint32_t)wasm_i32x4_extract_lane(acc, 1) +
                (size_t)(uint32_t)wasm_i32x4_extract_lane(acc, 2) +
                (size_t)(uint32_t)wasm_i32x4_extract_lane(acc, 3);
    }
    for (; i < count; i++) {
        if (data[i] == needle) {
            hits++;
        }
    }
    return hits;
}

int kn_ascii_all_alpha_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t fold = wasm_i8x16_splat(0x20);
    const v128_t bias = wasm_i8x16_splat((int8_t)0xE1);
    const v128_t lim = wasm_i8x16_splat((int8_t)0x99);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t vf = wasm_v128_or(v, fold);
        const v128_t bad = wasm_i8x16_gt(wasm_i8x16_sub(vf, bias), lim);
        if (wasm_i8x16_bitmask(bad) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i] | 0x20u;
        if ((unsigned char)(c - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

void kn_byte_replace_wasm_simd128(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to) {
    if (!dst || !src || len == 0) {
        return;
    }
    const v128_t vfrom = wasm_i8x16_splat((int8_t)from);
    const v128_t vto = wasm_i8x16_splat((int8_t)to);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(src + i);
        const v128_t eq = wasm_i8x16_eq(v, vfrom);
        wasm_v128_store(dst + i, wasm_v128_bitselect(vto, v, eq));
    }
    for (; i < len; i++) {
        uint8_t c = src[i];
        dst[i] = (c == from) ? to : c;
    }
}

int kn_ascii_all_alnum_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t dbias = wasm_i8x16_splat((int8_t)0xB0);
    const v128_t dlim = wasm_i8x16_splat((int8_t)0x8A);
    const v128_t fold = wasm_i8x16_splat(0x20);
    const v128_t abias = wasm_i8x16_splat((int8_t)0xE1);
    const v128_t alim = wasm_i8x16_splat((int8_t)0x9A);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t is_dig = wasm_i8x16_lt(wasm_i8x16_sub(v, dbias), dlim);
        const v128_t is_alp = wasm_i8x16_lt(wasm_i8x16_sub(wasm_v128_or(v, fold), abias), alim);
        if (wasm_i8x16_bitmask(wasm_v128_or(is_dig, is_alp)) != 0xFFFF) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if ((unsigned char)(c - (unsigned char)'0') > 9u &&
            (unsigned char)((c | 0x20u) - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

size_t kn_ascii_trim_left_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t lut = wasm_i8x16_make(
        0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x09, 0x0A, 0x00, 0x00, 0x0D, 0x00, 0x00);
    const v128_t mask0f = wasm_i8x16_splat(0x0F);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t eq = wasm_i8x16_eq(wasm_i8x16_swizzle(lut, wasm_v128_and(v, mask0f)), v);
        const uint32_t m = (uint32_t)wasm_i8x16_bitmask(eq);
        if (m != 0xFFFFu) {
            return i + (size_t)__builtin_ctz(~m);
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return i;
        }
    }
    return len;
}

size_t kn_ascii_trim_right_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t lut = wasm_i8x16_make(
        0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x09, 0x0A, 0x00, 0x00, 0x0D, 0x00, 0x00);
    const v128_t mask0f = wasm_i8x16_splat(0x0F);
    while (len >= 16) {
        const v128_t v = wasm_v128_load(p + len - 16);
        const v128_t eq = wasm_i8x16_eq(wasm_i8x16_swizzle(lut, wasm_v128_and(v, mask0f)), v);
        const uint32_t m = (uint32_t)wasm_i8x16_bitmask(eq);
        if (m != 0xFFFFu) {
            const uint32_t inv = m ^ 0xFFFFu;
            const size_t k = (size_t)(31 - __builtin_clz(inv));
            return (len - 15u) + k;
        }
        len -= 16;
    }
    while (len > 0) {
        unsigned char c = p[len - 1];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return len;
        }
        len--;
    }
    return 0;
}

int kn_u16_minmax_wasm_simd128(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    uint16_t mn = 0xFFFFu;
    uint16_t mx = 0u;
    size_t i = 0;
    if (count >= 8) {
        v128_t vmin = wasm_v128_load(data);
        v128_t vmax = vmin;
        for (i = 8; i + 8 <= count; i += 8) {
            const v128_t v = wasm_v128_load(data + i);
            vmin = wasm_u16x8_min(vmin, v);
            vmax = wasm_u16x8_max(vmax, v);
        }
        vmin = wasm_u16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 4, 5, 6, 7, 0, 1, 2, 3));
        vmin = wasm_u16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 2, 3, 0, 1, 6, 7, 4, 5));
        vmin = wasm_u16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 1, 0, 3, 2, 5, 4, 7, 6));
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 4, 5, 6, 7, 0, 1, 2, 3));
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 2, 3, 0, 1, 6, 7, 4, 5));
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 1, 0, 3, 2, 5, 4, 7, 6));
        mn = wasm_u16x8_extract_lane(vmin, 0);
        mx = wasm_u16x8_extract_lane(vmax, 0);
    } else {
        mn = mx = data[0];
        i = 1;
    }
    for (; i < count; i++) {
        uint16_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

int kn_i16_minmax_wasm_simd128(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    int16_t mn = 32767;
    int16_t mx = -32768;
    size_t i = 0;
    if (count >= 8) {
        v128_t vmin = wasm_v128_load(data);
        v128_t vmax = vmin;
        for (i = 8; i + 8 <= count; i += 8) {
            const v128_t v = wasm_v128_load(data + i);
            vmin = wasm_i16x8_min(vmin, v);
            vmax = wasm_i16x8_max(vmax, v);
        }
        vmin = wasm_i16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 4, 5, 6, 7, 0, 1, 2, 3));
        vmin = wasm_i16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 2, 3, 0, 1, 6, 7, 4, 5));
        vmin = wasm_i16x8_min(vmin, wasm_i16x8_shuffle(vmin, vmin, 1, 0, 3, 2, 5, 4, 7, 6));
        vmax = wasm_i16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 4, 5, 6, 7, 0, 1, 2, 3));
        vmax = wasm_i16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 2, 3, 0, 1, 6, 7, 4, 5));
        vmax = wasm_i16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 1, 0, 3, 2, 5, 4, 7, 6));
        mn = wasm_i16x8_extract_lane(vmin, 0);
        mx = wasm_i16x8_extract_lane(vmax, 0);
    } else {
        mn = mx = data[0];
        i = 1;
    }
    for (; i < count; i++) {
        int16_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

uint16_t kn_i16_abs_max_wasm_simd128(const int16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    uint16_t mx = 0;
    size_t i = 0;
    if (count >= 8) {
        v128_t vmax = wasm_i16x8_abs(wasm_v128_load(data));
        for (i = 8; i + 8 <= count; i += 8) {
            const v128_t v = wasm_i16x8_abs(wasm_v128_load(data + i));
            vmax = wasm_u16x8_max(vmax, v);
        }
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 4, 5, 6, 7, 0, 1, 2, 3));
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 2, 3, 0, 1, 6, 7, 4, 5));
        vmax = wasm_u16x8_max(vmax, wasm_i16x8_shuffle(vmax, vmax, 1, 0, 3, 2, 5, 4, 7, 6));
        mx = wasm_u16x8_extract_lane(vmax, 0);
    }
    for (; i < count; i++) {
        int32_t v = (int32_t)data[i];
        uint16_t a = (uint16_t)(v < 0 ? -v : v);
        if (a > mx) mx = a;
    }
    return mx;
}

int kn_ascii_all_upper_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t bias = wasm_i8x16_splat((int8_t)0xC1);
    const v128_t lim = wasm_i8x16_splat((int8_t)0x99);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t bad = wasm_i8x16_gt(wasm_i8x16_sub(v, bias), lim);
        if (wasm_i8x16_bitmask(bad) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if ((unsigned char)(c - (unsigned char)'A') > 25u) {
            return 0;
        }
    }
    return 1;
}

int kn_ascii_all_lower_wasm_simd128(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    const uint8_t *p = (const uint8_t *)s;
    const v128_t bias = wasm_i8x16_splat((int8_t)0xE1);
    const v128_t lim = wasm_i8x16_splat((int8_t)0x99);
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const v128_t bad = wasm_i8x16_gt(wasm_i8x16_sub(v, bias), lim);
        if (wasm_i8x16_bitmask(bad) != 0) {
            return 0;
        }
    }
    for (; i < len; i++) {
        unsigned char c = p[i];
        if ((unsigned char)(c - (unsigned char)'a') > 25u) {
            return 0;
        }
    }
    return 1;
}

int kn_i32_minmax_wasm_simd128(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max) {
    if (!data || count == 0) {
        return 0;
    }
    int32_t mn = 0;
    int32_t mx = 0;
    size_t i = 0;
    if (count >= 4) {
        v128_t vmin = wasm_v128_load(data);
        v128_t vmax = vmin;
        for (i = 4; i + 4 <= count; i += 4) {
            const v128_t v = wasm_v128_load(data + i);
            vmin = wasm_i32x4_min(vmin, v);
            vmax = wasm_i32x4_max(vmax, v);
        }
        vmin = wasm_i32x4_min(vmin, wasm_i32x4_shuffle(vmin, vmin, 2, 3, 0, 1));
        vmin = wasm_i32x4_min(vmin, wasm_i32x4_shuffle(vmin, vmin, 1, 0, 3, 2));
        vmax = wasm_i32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 2, 3, 0, 1));
        vmax = wasm_i32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 1, 0, 3, 2));
        mn = wasm_i32x4_extract_lane(vmin, 0);
        mx = wasm_i32x4_extract_lane(vmax, 0);
    } else {
        mn = mx = data[0];
        i = 1;
    }
    for (; i < count; i++) {
        int32_t v = data[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (out_min) *out_min = mn;
    if (out_max) *out_max = mx;
    return 1;
}

uint32_t kn_i32_abs_max_wasm_simd128(const int32_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    uint32_t mx = 0;
    size_t i = 0;
    if (count >= 4) {
        v128_t vmax = wasm_i32x4_abs(wasm_v128_load(data));
        for (i = 4; i + 4 <= count; i += 4) {
            const v128_t v = wasm_i32x4_abs(wasm_v128_load(data + i));
            vmax = wasm_u32x4_max(vmax, v);
        }
        vmax = wasm_u32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 2, 3, 0, 1));
        vmax = wasm_u32x4_max(vmax, wasm_i32x4_shuffle(vmax, vmax, 1, 0, 3, 2));
        mx = wasm_u32x4_extract_lane(vmax, 0);
    }
    for (; i < count; i++) {
        int32_t v = data[i];
        uint32_t u = (uint32_t)v;
        uint32_t a = (v < 0) ? (uint32_t)(0u - u) : u;
        if (a > mx) mx = a;
    }
    return mx;
}

uint32_t kn_u16_sum_u32_wasm_simd128(const uint16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0u;
    }
    const v128_t bias = wasm_i16x8_splat((int16_t)0x8000);
    const v128_t ones = wasm_i16x8_splat(1);
    v128_t acc = wasm_i32x4_splat(0);
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const v128_t v = wasm_v128_xor(wasm_v128_load(data + i), bias);
        acc = wasm_i32x4_add(acc, wasm_i32x4_dot_i16x8(v, ones));
    }
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 2, 3, 0, 1));
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 1, 0, 3, 2));
    uint32_t sum = (uint32_t)wasm_i32x4_extract_lane(acc, 0) + ((uint32_t)i << 15);
    for (; i < count; i++) {
        sum += (uint32_t)data[i];
    }
    return sum;
}

size_t kn_u16_eq_count_wasm_simd128(const uint16_t *data, size_t count, uint16_t needle) {
    if (!data || count == 0) {
        return 0;
    }
    const v128_t vn = wasm_i16x8_splat((int16_t)needle);
    size_t hits = 0;
    size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const v128_t v = wasm_v128_load(data + i);
        hits += (size_t)__builtin_popcount((unsigned int)wasm_i16x8_bitmask(wasm_i16x8_eq(v, vn)));
    }
    for (; i < count; i++) {
        if (data[i] == needle) {
            hits++;
        }
    }
    return hits;
}

int32_t kn_i16_sum_i32_wasm_simd128(const int16_t *data, size_t count) {
    if (!data || count == 0) {
        return 0;
    }
    const v128_t ones = wasm_i16x8_splat(1);
    v128_t acc0 = wasm_i32x4_splat(0);
    v128_t acc1 = wasm_i32x4_splat(0);
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        acc0 = wasm_i32x4_add(acc0, wasm_i32x4_dot_i16x8(wasm_v128_load(data + i), ones));
        acc1 = wasm_i32x4_add(acc1, wasm_i32x4_dot_i16x8(wasm_v128_load(data + i + 8), ones));
    }
    v128_t acc = wasm_i32x4_add(acc0, acc1);
    for (; i + 8 <= count; i += 8) {
        acc = wasm_i32x4_add(acc, wasm_i32x4_dot_i16x8(wasm_v128_load(data + i), ones));
    }
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 2, 3, 0, 1));
    acc = wasm_i32x4_add(acc, wasm_i32x4_shuffle(acc, acc, 1, 0, 3, 2));
    uint32_t sum = (uint32_t)wasm_i32x4_extract_lane(acc, 0);
    for (; i < count; i++) {
        sum += (uint32_t)(int32_t)data[i];
    }
    return (int32_t)sum;
}

size_t kn_byte_find_gt_wasm_simd128(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 255u) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    const v128_t vt = wasm_u8x16_splat(threshold);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_u8x16_gt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (p[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_find_lt_wasm_simd128(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    const uint8_t *p = (const uint8_t *)buf;
    const v128_t vt = wasm_u8x16_splat(threshold);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_u8x16_lt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (p[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_eq_wasm_simd128(const uint32_t *buf, size_t n, uint32_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vn = wasm_i32x4_splat((int32_t)needle);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(p + i * 4u);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_eq(v, vn));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        uint32_t val;
        memcpy(&val, p + i * 4u, 4u);
        if (val == needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_ne_wasm_simd128(const uint32_t *buf, size_t n, uint32_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vn = wasm_i32x4_splat((int32_t)needle);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(p + i * 4u);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_ne(v, vn));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        uint32_t val;
        memcpy(&val, p + i * 4u, 4u);
        if (val != needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_eq_wasm_simd128(const uint16_t *buf, size_t n, uint16_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vn = wasm_i16x8_splat((int16_t)needle);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(p + i * 2u);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_eq(v, vn));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        uint16_t val;
        memcpy(&val, p + i * 2u, 2u);
        if (val == needle) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_ne_wasm_simd128(const uint16_t *buf, size_t n, uint16_t needle) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vn = wasm_i16x8_splat((int16_t)needle);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(p + i * 2u);
        const uint32_t eq = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_eq(v, vn));
        const uint32_t ne = (~eq) & 0xFFu;
        if (ne != 0u) {
            return i + (size_t)__builtin_ctz(ne);
        }
    }
    for (; i < n; i++) {
        uint16_t val;
        memcpy(&val, p + i * 2u, 2u);
        if (val != needle) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_count_gt_wasm_simd128(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 255u) {
        return 0;
    }
    const v128_t vt = wasm_u8x16_splat(threshold);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_u8x16_gt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (p[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_byte_count_lt_wasm_simd128(const void *buf, size_t n, uint8_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    const v128_t vt = wasm_u8x16_splat(threshold);
    const uint8_t *p = (const uint8_t *)buf;
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(p + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_u8x16_lt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (p[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_count_gt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == UINT32_MAX) {
        return 0;
    }
    const v128_t vt = wasm_u32x4_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_u32x4_gt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_count_lt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    const v128_t vt = wasm_u32x4_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_u32x4_lt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u16_count_gt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == UINT16_MAX) {
        return 0;
    }
    const v128_t vt = wasm_u16x8_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_u16x8_gt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u16_count_lt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return 0;
    }
    const v128_t vt = wasm_u16x8_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_u16x8_lt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_u32_find_gt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == UINT32_MAX) {
        return n;
    }
    const v128_t vt = wasm_u32x4_splat(threshold);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_u32x4_gt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u32_find_lt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    const v128_t vt = wasm_u32x4_splat(threshold);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_u32x4_lt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_gt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == UINT16_MAX) {
        return n;
    }
    const v128_t vt = wasm_u16x8_splat(threshold);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_u16x8_gt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_u16_find_lt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold) {
    if (!buf || n == 0 || threshold == 0u) {
        return n;
    }
    const v128_t vt = wasm_u16x8_splat(threshold);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_u16x8_lt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_count_gt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MAX) {
        return 0;
    }
    const v128_t vt = wasm_i16x8_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_gt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_count_lt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MIN) {
        return 0;
    }
    const v128_t vt = wasm_i16x8_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_lt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_find_gt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MAX) {
        return n;
    }
    const v128_t vt = wasm_i16x8_splat(threshold);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_gt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_find_lt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold) {
    if (!buf || n == 0 || threshold == INT16_MIN) {
        return n;
    }
    const v128_t vt = wasm_i16x8_splat(threshold);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_lt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_count_gt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MAX) {
        return 0;
    }
    const v128_t vt = wasm_i32x4_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_gt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_count_lt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MIN) {
        return 0;
    }
    const v128_t vt = wasm_i32x4_splat(threshold);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_lt(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_find_gt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MAX) {
        return n;
    }
    const v128_t vt = wasm_i32x4_splat(threshold);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_gt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] > threshold) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_find_lt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold) {
    if (!buf || n == 0 || threshold == INT32_MIN) {
        return n;
    }
    const v128_t vt = wasm_i32x4_splat(threshold);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_lt(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] < threshold) {
            return i;
        }
    }
    return n;
}

int64_t kn_i32_sum_wasm_simd128(const int32_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    v128_t acc_lo = wasm_i64x2_splat(0);
    v128_t acc_hi = wasm_i64x2_splat(0);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        acc_lo = wasm_i64x2_add(acc_lo, wasm_i64x2_extend_low_i32x4(v));
        acc_hi = wasm_i64x2_add(acc_hi, wasm_i64x2_extend_high_i32x4(v));
    }
    const v128_t acc = wasm_i64x2_add(acc_lo, acc_hi);
    int64_t sum = wasm_i64x2_extract_lane(acc, 0) + wasm_i64x2_extract_lane(acc, 1);
    for (; i < n; i++) {
        sum += (int64_t)buf[i];
    }
    return sum;
}

size_t kn_i32_eq_count_wasm_simd128(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return 0;
    }
    const v128_t vt = wasm_i32x4_splat(val);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_eq(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] == val) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i32_find_eq_wasm_simd128(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i32x4_splat(val);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_eq(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

size_t kn_i32_find_ne_wasm_simd128(const int32_t *buf, size_t n, int32_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i32x4_splat(val);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i32x4_bitmask(wasm_i32x4_ne(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_eq_count_wasm_simd128(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return 0;
    }
    const v128_t vt = wasm_i16x8_splat(val);
    size_t i = 0;
    size_t cnt = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_eq(v, vt));
        cnt += (size_t)__builtin_popcount(mask);
    }
    for (; i < n; i++) {
        if (buf[i] == val) {
            cnt++;
        }
    }
    return cnt;
}

size_t kn_i16_find_eq_wasm_simd128(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i16x8_splat(val);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_eq(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

size_t kn_i16_find_ne_wasm_simd128(const int16_t *buf, size_t n, int16_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i16x8_splat(val);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i16x8_bitmask(wasm_i16x8_ne(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

size_t kn_byte_find_ne_wasm_simd128(const uint8_t *buf, size_t n, uint8_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i8x16_splat((int8_t)val);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_i8x16_ne(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] != val) {
            return i;
        }
    }
    return n;
}

uint64_t kn_byte_sum_u64_wasm_simd128(const uint8_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    v128_t acc = wasm_i64x2_splat(0);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(buf + i);
        const v128_t s16 = wasm_u16x8_extadd_pairwise_u8x16(v);
        const v128_t s32 = wasm_u32x4_extadd_pairwise_u16x8(s16);
        acc = wasm_i64x2_add(acc, wasm_u64x2_extend_low_u32x4(s32));
        acc = wasm_i64x2_add(acc, wasm_u64x2_extend_high_u32x4(s32));
    }
    uint64_t sum = (uint64_t)wasm_i64x2_extract_lane(acc, 0) +
                   (uint64_t)wasm_i64x2_extract_lane(acc, 1);
    for (; i < n; i++) {
        sum += (uint64_t)buf[i];
    }
    return sum;
}

size_t kn_byte_find_eq_wasm_simd128(const uint8_t *buf, size_t n, uint8_t val) {
    if (!buf || n == 0) {
        return n;
    }
    const v128_t vt = wasm_i8x16_splat((int8_t)val);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const v128_t v = wasm_v128_load(buf + i);
        const uint32_t mask = (uint32_t)wasm_i8x16_bitmask(wasm_i8x16_eq(v, vt));
        if (mask != 0u) {
            return i + (size_t)__builtin_ctz(mask);
        }
    }
    for (; i < n; i++) {
        if (buf[i] == val) {
            return i;
        }
    }
    return n;
}

uint64_t kn_u16_sum_u64_wasm_simd128(const uint16_t *buf, size_t n) {
    if (!buf || n == 0) {
        return 0;
    }
    v128_t acc = wasm_i64x2_splat(0);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const v128_t v = wasm_v128_load(buf + i);
        const v128_t lo = wasm_u32x4_extend_low_u16x8(v);
        const v128_t hi = wasm_u32x4_extend_high_u16x8(v);
        const v128_t s = wasm_i32x4_add(lo, hi);
        acc = wasm_i64x2_add(acc, wasm_u64x2_extend_low_u32x4(s));
        acc = wasm_i64x2_add(acc, wasm_u64x2_extend_high_u32x4(s));
    }
    uint64_t sum = (uint64_t)wasm_i64x2_extract_lane(acc, 0) +
                   (uint64_t)wasm_i64x2_extract_lane(acc, 1);
    for (; i < n; i++) {
        sum += (uint64_t)buf[i];
    }
    return sum;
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

static inline v128_t kn_w_mat2_mul(v128_t p, v128_t q) {
    const v128_t p0022 = wasm_i32x4_shuffle(p, p, 0, 0, 2, 2);
    const v128_t p1133 = wasm_i32x4_shuffle(p, p, 1, 1, 3, 3);
    const v128_t q0101 = wasm_i32x4_shuffle(q, q, 0, 1, 0, 1);
    const v128_t q2323 = wasm_i32x4_shuffle(q, q, 2, 3, 2, 3);
    return wasm_f32x4_add(wasm_f32x4_mul(p0022, q0101), wasm_f32x4_mul(p1133, q2323));
}

static inline v128_t kn_w_mat2_adj_mul(v128_t p, v128_t q) {
    const v128_t p3300 = wasm_i32x4_shuffle(p, p, 3, 3, 0, 0);
    const v128_t p1122 = wasm_i32x4_shuffle(p, p, 1, 1, 2, 2);
    const v128_t q2301 = wasm_i32x4_shuffle(q, q, 2, 3, 0, 1);
    return wasm_f32x4_sub(wasm_f32x4_mul(p3300, q), wasm_f32x4_mul(p1122, q2301));
}

static inline v128_t kn_w_mat2_mul_adj(v128_t p, v128_t q) {
    const v128_t q3030 = wasm_i32x4_shuffle(q, q, 3, 0, 3, 0);
    const v128_t q2121 = wasm_i32x4_shuffle(q, q, 2, 1, 2, 1);
    const v128_t p1032 = wasm_i32x4_shuffle(p, p, 1, 0, 3, 2);
    return wasm_f32x4_sub(wasm_f32x4_mul(p, q3030), wasm_f32x4_mul(p1032, q2121));
}

int kn_mat4_invert_wasm_simd128(float out[16], const float m[16]) {
    const v128_t r0 = wasm_v128_load(m + 0);
    const v128_t r1 = wasm_v128_load(m + 4);
    const v128_t r2 = wasm_v128_load(m + 8);
    const v128_t r3 = wasm_v128_load(m + 12);

    const v128_t A = wasm_i32x4_shuffle(r0, r1, 0, 1, 4, 5);
    const v128_t B = wasm_i32x4_shuffle(r0, r1, 2, 3, 6, 7);
    const v128_t C = wasm_i32x4_shuffle(r2, r3, 0, 1, 4, 5);
    const v128_t D = wasm_i32x4_shuffle(r2, r3, 2, 3, 6, 7);

    const v128_t d0 = wasm_i32x4_shuffle(r0, r2, 0, 2, 4, 6);
    const v128_t d1 = wasm_i32x4_shuffle(r1, r3, 1, 3, 5, 7);
    const v128_t d2 = wasm_i32x4_shuffle(r0, r2, 1, 3, 5, 7);
    const v128_t d3 = wasm_i32x4_shuffle(r1, r3, 0, 2, 4, 6);
    const v128_t det_sub = wasm_f32x4_sub(wasm_f32x4_mul(d0, d1), wasm_f32x4_mul(d2, d3));

    const v128_t detA = wasm_i32x4_shuffle(det_sub, det_sub, 0, 0, 0, 0);
    const v128_t detB = wasm_i32x4_shuffle(det_sub, det_sub, 1, 1, 1, 1);
    const v128_t detC = wasm_i32x4_shuffle(det_sub, det_sub, 2, 2, 2, 2);
    const v128_t detD = wasm_i32x4_shuffle(det_sub, det_sub, 3, 3, 3, 3);

    const v128_t AB = kn_w_mat2_adj_mul(A, B);
    const v128_t DC = kn_w_mat2_adj_mul(D, C);

    const v128_t X = wasm_f32x4_sub(wasm_f32x4_mul(detD, A), kn_w_mat2_mul(B, DC));
    const v128_t W = wasm_f32x4_sub(wasm_f32x4_mul(detA, D), kn_w_mat2_mul(C, AB));
    const v128_t Y = wasm_f32x4_sub(wasm_f32x4_mul(detB, C), kn_w_mat2_mul_adj(D, AB));
    const v128_t Z = wasm_f32x4_sub(wasm_f32x4_mul(detC, B), kn_w_mat2_mul_adj(A, DC));

    const v128_t tr_v = wasm_f32x4_mul(AB, wasm_i32x4_shuffle(DC, DC, 0, 2, 1, 3));
    const float tr = wasm_f32x4_extract_lane(tr_v, 0) + wasm_f32x4_extract_lane(tr_v, 1) +
                     wasm_f32x4_extract_lane(tr_v, 2) + wasm_f32x4_extract_lane(tr_v, 3);
    const float det = wasm_f32x4_extract_lane(det_sub, 0) * wasm_f32x4_extract_lane(det_sub, 3) +
                      wasm_f32x4_extract_lane(det_sub, 1) * wasm_f32x4_extract_lane(det_sub, 2) - tr;
    if (!(fabsf(det) >= 1e-12f) || !isfinite(det)) {
        return 0;
    }

    const float inv = 1.0f / det;
    const v128_t scale = wasm_f32x4_make(inv, -inv, -inv, inv);
    const v128_t P = wasm_f32x4_mul(wasm_i32x4_shuffle(X, X, 3, 1, 2, 0), scale);
    const v128_t Q = wasm_f32x4_mul(wasm_i32x4_shuffle(Y, Y, 3, 1, 2, 0), scale);
    const v128_t R = wasm_f32x4_mul(wasm_i32x4_shuffle(Z, Z, 3, 1, 2, 0), scale);
    const v128_t S = wasm_f32x4_mul(wasm_i32x4_shuffle(W, W, 3, 1, 2, 0), scale);

    wasm_v128_store(out + 0,  wasm_i32x4_shuffle(P, Q, 0, 1, 4, 5));
    wasm_v128_store(out + 4,  wasm_i32x4_shuffle(P, Q, 2, 3, 6, 7));
    wasm_v128_store(out + 8,  wasm_i32x4_shuffle(R, S, 0, 1, 4, 5));
    wasm_v128_store(out + 12, wasm_i32x4_shuffle(R, S, 2, 3, 6, 7));
    return 1;
}

void kn_vec3_lerp_batch_wasm_simd128(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count) {
    if (!out_xyz || !a_xyz || !b_xyz || count == 0) {
        return;
    }
    const size_t n = count * 3;
    const v128_t vt = wasm_f32x4_splat(t);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t va = wasm_v128_load(a_xyz + i);
        const v128_t vb = wasm_v128_load(b_xyz + i);
        wasm_v128_store(out_xyz + i, wasm_f32x4_add(va, wasm_f32x4_mul(wasm_f32x4_sub(vb, va), vt)));
    }
    for (; i < n; i++) {
        out_xyz[i] = a_xyz[i] + (b_xyz[i] - a_xyz[i]) * t;
    }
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
#pragma weak kn_ray_obb4_avx2
#pragma weak kn_aabb_sweep_batch_avx2
#pragma weak kn_quat_slerp4_avx2
#pragma weak kn_crc32c_sse42
#pragma weak kn_ws_unmask_avx2
#pragma weak kn_ws_mask_copy_avx2
#pragma weak kn_utf8_valid_avx2
#pragma weak kn_hex_encode_avx2
#pragma weak kn_hex_decode_avx2
#pragma weak kn_base64_encode_avx2
#pragma weak kn_base64_decode_avx2
#pragma weak kn_base64url_decode_avx2
#pragma weak kn_json_escape_scan_avx2
#pragma weak kn_ascii_tolower_avx2
#pragma weak kn_ascii_toupper_avx2
#pragma weak kn_memchr2_avx2
#pragma weak kn_memchr1_avx2
#pragma weak kn_ascii_eq_ci_avx2
#pragma weak kn_memcmp_eq_avx2
#pragma weak kn_byte_count_avx2
#pragma weak kn_memchr_not_avx2
#pragma weak kn_xor_key_stream_avx2
#pragma weak kn_byte_minmax_avx2
#pragma weak kn_mem_is_zero_avx2
#pragma weak kn_ascii_all_digits_avx2
#pragma weak kn_u32_sum_avx2
#pragma weak kn_ascii_all_hex_avx2
#pragma weak kn_u32_minmax_avx2
#pragma weak kn_ascii_all_printable_avx2
#pragma weak kn_u32_eq_count_avx2
#pragma weak kn_ascii_all_alpha_avx2
#pragma weak kn_byte_replace_avx2
#pragma weak kn_ascii_all_alnum_avx2
#pragma weak kn_ascii_trim_left_avx2
#pragma weak kn_ascii_trim_right_avx2
#pragma weak kn_u16_minmax_avx2
#pragma weak kn_i16_minmax_avx2
#pragma weak kn_i16_abs_max_avx2
#pragma weak kn_ascii_all_upper_avx2
#pragma weak kn_ascii_all_lower_avx2
#pragma weak kn_i32_minmax_avx2
#pragma weak kn_i32_abs_max_avx2
#pragma weak kn_u16_sum_u32_avx2
#pragma weak kn_u16_eq_count_avx2
#pragma weak kn_i16_sum_i32_avx2
#pragma weak kn_byte_find_gt_avx2
#pragma weak kn_byte_find_lt_avx2
#pragma weak kn_u32_find_eq_avx2
#pragma weak kn_u32_find_ne_avx2
#pragma weak kn_u16_find_eq_avx2
#pragma weak kn_u16_find_ne_avx2
#pragma weak kn_byte_count_gt_avx2
#pragma weak kn_byte_count_lt_avx2
#pragma weak kn_u32_count_gt_avx2
#pragma weak kn_u32_count_lt_avx2
#pragma weak kn_u16_count_gt_avx2
#pragma weak kn_u16_count_lt_avx2
#pragma weak kn_u32_find_gt_avx2
#pragma weak kn_u32_find_lt_avx2
#pragma weak kn_u16_find_gt_avx2
#pragma weak kn_u16_find_lt_avx2
#pragma weak kn_i16_count_gt_avx2
#pragma weak kn_i16_count_lt_avx2
#pragma weak kn_i16_find_gt_avx2
#pragma weak kn_i16_find_lt_avx2
#pragma weak kn_i32_count_gt_avx2
#pragma weak kn_i32_count_lt_avx2
#pragma weak kn_i32_find_gt_avx2
#pragma weak kn_i32_find_lt_avx2
#pragma weak kn_i32_sum_avx2
#pragma weak kn_i32_eq_count_avx2
#pragma weak kn_i32_find_eq_avx2
#pragma weak kn_i32_find_ne_avx2
#pragma weak kn_i16_eq_count_avx2
#pragma weak kn_i16_find_eq_avx2
#pragma weak kn_i16_find_ne_avx2
#pragma weak kn_byte_find_ne_avx2
#pragma weak kn_byte_sum_u64_avx2
#pragma weak kn_byte_find_eq_avx2
#pragma weak kn_u16_sum_u64_avx2
#pragma weak kn_aabb_overlap4_avx2
#pragma weak kn_vec3_dist_sq4_avx2
#pragma weak kn_vel_integrate_batch_avx2
#pragma weak kn_quat_mul4_avx2
#pragma weak kn_vec3_dot_norm4_avx2
#pragma weak kn_mat4_invert_avx2
#pragma weak kn_vec3_lerp_batch_avx2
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

uint32_t kn_asm_ray_obb4(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_ray_obb4_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        return kn_ray_obb4_avx2(origin, dir, boxes, t_max, out_tmin);
    }
#elif defined(__wasm_simd128__)
    return kn_ray_obb4_wasm_simd128(origin, dir, boxes, t_max, out_tmin);
#endif
    return kn_ray_obb4_scalar(origin, dir, boxes, t_max, out_tmin);
}

size_t kn_asm_aabb_sweep_batch(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_aabb_sweep_batch_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        return kn_aabb_sweep_batch_avx2(qmin, qmax, delta, minx, miny, minz, maxx, maxy, maxz, count, out_hits);
    }
#elif defined(__wasm_simd128__)
    return kn_aabb_sweep_batch_wasm_simd128(qmin, qmax, delta, minx, miny, minz, maxx, maxy, maxz, count, out_hits);
#endif
    return kn_aabb_sweep_batch_scalar(qmin, qmax, delta, minx, miny, minz, maxx, maxy, maxz, count, out_hits);
}

void kn_asm_quat_slerp4(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_quat_slerp4_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_quat_slerp4_avx2(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw, t);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_quat_slerp4_wasm_simd128(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw, t);
    return;
#endif
    kn_quat_slerp4_scalar(ox, oy, oz, ow, ax, ay, az, aw, bx, by, bz, bw, t);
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

void kn_asm_ws_mask_copy(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ws_mask_copy_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_ws_mask_copy_avx2(dst, src, len, mask);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_ws_mask_copy_wasm_simd128(dst, src, len, mask);
    return;
#endif
    kn_ws_mask_copy_scalar(dst, src, len, mask);
}

int kn_asm_utf8_valid(const uint8_t *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_utf8_valid_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_utf8_valid_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_utf8_valid_wasm_simd128(s, len);
#endif
    return kn_utf8_valid_scalar(s, len);
}

void kn_asm_hex_encode(char *out, const uint8_t *in, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_hex_encode_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_hex_encode_avx2(out, in, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_hex_encode_wasm_simd128(out, in, len);
    return;
#endif
    kn_hex_encode_scalar(out, in, len);
}

int kn_asm_hex_decode(uint8_t *out, const char *in, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_hex_decode_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_hex_decode_avx2(out, in, len);
    }
#elif defined(__wasm_simd128__)
    return kn_hex_decode_wasm_simd128(out, in, len);
#endif
    return kn_hex_decode_scalar(out, in, len);
}

void kn_asm_base64_encode(char *out, const uint8_t *in, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_base64_encode_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_base64_encode_avx2(out, in, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_base64_encode_wasm_simd128(out, in, len);
    return;
#endif
    kn_base64_encode_scalar(out, in, len);
}

int kn_asm_base64_decode(uint8_t *out, const char *in, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_base64_decode_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_base64_decode_avx2(out, in, len);
    }
#elif defined(__wasm_simd128__)
    return kn_base64_decode_wasm_simd128(out, in, len);
#endif
    return kn_base64_decode_scalar(out, in, len);
}

int kn_asm_base64url_decode(uint8_t *out, const char *in, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_base64url_decode_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_base64url_decode_avx2(out, in, len);
    }
#elif defined(__wasm_simd128__)
    return kn_base64url_decode_wasm_simd128(out, in, len);
#endif
    return kn_base64url_decode_scalar(out, in, len);
}

size_t kn_asm_json_escape_scan(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_json_escape_scan_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_json_escape_scan_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_json_escape_scan_wasm_simd128(s, len);
#endif
    return kn_json_escape_scan_scalar(s, len);
}

void kn_asm_ascii_tolower(char *dst, const char *src, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_tolower_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_ascii_tolower_avx2(dst, src, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_ascii_tolower_wasm_simd128(dst, src, len);
    return;
#endif
    kn_ascii_tolower_scalar(dst, src, len);
}

void kn_asm_ascii_toupper(char *dst, const char *src, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_toupper_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_ascii_toupper_avx2(dst, src, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_ascii_toupper_wasm_simd128(dst, src, len);
    return;
#endif
    kn_ascii_toupper_scalar(dst, src, len);
}

size_t kn_asm_memchr2(const void *s, size_t len, uint8_t a, uint8_t b) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_memchr2_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_memchr2_avx2(s, len, a, b);
    }
#elif defined(__wasm_simd128__)
    return kn_memchr2_wasm_simd128(s, len, a, b);
#endif
    return kn_memchr2_scalar(s, len, a, b);
}

size_t kn_asm_memchr1(const void *s, size_t len, uint8_t a) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_memchr1_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_memchr1_avx2(s, len, a);
    }
#elif defined(__wasm_simd128__)
    return kn_memchr1_wasm_simd128(s, len, a);
#endif
    return kn_memchr1_scalar(s, len, a);
}

int kn_asm_ascii_eq_ci(const char *a, const char *b, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_eq_ci_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_eq_ci_avx2(a, b, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_eq_ci_wasm_simd128(a, b, len);
#endif
    return kn_ascii_eq_ci_scalar(a, b, len);
}

int kn_asm_memcmp_eq(const void *a, const void *b, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_memcmp_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_memcmp_eq_avx2(a, b, len);
    }
#elif defined(__wasm_simd128__)
    return kn_memcmp_eq_wasm_simd128(a, b, len);
#endif
    return kn_memcmp_eq_scalar(a, b, len);
}

size_t kn_asm_byte_count(const void *s, size_t len, uint8_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_byte_count_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) {
        return kn_byte_count_avx2(s, len, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_count_wasm_simd128(s, len, needle);
#endif
    return kn_byte_count_scalar(s, len, needle);
}

size_t kn_asm_memchr_not(const void *s, size_t len, uint8_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_memchr_not_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_memchr_not_avx2(s, len, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_memchr_not_wasm_simd128(s, len, needle);
#endif
    return kn_memchr_not_scalar(s, len, needle);
}

void kn_asm_xor_key_stream(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_xor_key_stream_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_xor_key_stream_avx2(out, a, b, len);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_xor_key_stream_wasm_simd128(out, a, b, len);
    return;
#endif
    kn_xor_key_stream_scalar(out, a, b, len);
}

int kn_asm_byte_minmax(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_minmax_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_minmax_avx2(s, len, out_min, out_max);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_minmax_wasm_simd128(s, len, out_min, out_max);
#endif
    return kn_byte_minmax_scalar(s, len, out_min, out_max);
}

int kn_asm_mem_is_zero(const void *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_mem_is_zero_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_mem_is_zero_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_mem_is_zero_wasm_simd128(s, len);
#endif
    return kn_mem_is_zero_scalar(s, len);
}

int kn_asm_ascii_all_digits(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_digits_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_digits_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_digits_wasm_simd128(s, len);
#endif
    return kn_ascii_all_digits_scalar(s, len);
}

uint32_t kn_asm_u32_sum(const uint32_t *data, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_sum_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_sum_avx2(data, count);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_sum_wasm_simd128(data, count);
#endif
    return kn_u32_sum_scalar(data, count);
}

int kn_asm_ascii_all_hex(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_hex_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_hex_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_hex_wasm_simd128(s, len);
#endif
    return kn_ascii_all_hex_scalar(s, len);
}

int kn_asm_u32_minmax(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_minmax_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_minmax_avx2(data, count, out_min, out_max);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_minmax_wasm_simd128(data, count, out_min, out_max);
#endif
    return kn_u32_minmax_scalar(data, count, out_min, out_max);
}

int kn_asm_ascii_all_printable(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_printable_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_printable_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_printable_wasm_simd128(s, len);
#endif
    return kn_ascii_all_printable_scalar(s, len);
}

size_t kn_asm_u32_eq_count(const uint32_t *data, size_t count, uint32_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_u32_eq_count_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) {
        return kn_u32_eq_count_avx2(data, count, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_eq_count_wasm_simd128(data, count, needle);
#endif
    return kn_u32_eq_count_scalar(data, count, needle);
}

int kn_asm_ascii_all_alpha(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_alpha_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_alpha_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_alpha_wasm_simd128(s, len);
#endif
    return kn_ascii_all_alpha_scalar(s, len);
}

void kn_asm_byte_replace(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_replace_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        kn_byte_replace_avx2(dst, src, len, from, to);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_byte_replace_wasm_simd128(dst, src, len, from, to);
    return;
#endif
    kn_byte_replace_scalar(dst, src, len, from, to);
}

int kn_asm_ascii_all_alnum(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_alnum_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_alnum_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_alnum_wasm_simd128(s, len);
#endif
    return kn_ascii_all_alnum_scalar(s, len);
}

size_t kn_asm_ascii_trim_left(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_trim_left_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_trim_left_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_trim_left_wasm_simd128(s, len);
#endif
    return kn_ascii_trim_left_scalar(s, len);
}

size_t kn_asm_ascii_trim_right(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_trim_right_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_trim_right_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_trim_right_wasm_simd128(s, len);
#endif
    return kn_ascii_trim_right_scalar(s, len);
}

int kn_asm_u16_minmax(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_minmax_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_minmax_avx2(data, count, out_min, out_max);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_minmax_wasm_simd128(data, count, out_min, out_max);
#endif
    return kn_u16_minmax_scalar(data, count, out_min, out_max);
}

int kn_asm_i16_minmax(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_minmax_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_minmax_avx2(data, count, out_min, out_max);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_minmax_wasm_simd128(data, count, out_min, out_max);
#endif
    return kn_i16_minmax_scalar(data, count, out_min, out_max);
}

uint16_t kn_asm_i16_abs_max(const int16_t *data, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_abs_max_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_abs_max_avx2(data, count);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_abs_max_wasm_simd128(data, count);
#endif
    return kn_i16_abs_max_scalar(data, count);
}

int kn_asm_ascii_all_upper(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_upper_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_upper_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_upper_wasm_simd128(s, len);
#endif
    return kn_ascii_all_upper_scalar(s, len);
}

int kn_asm_ascii_all_lower(const char *s, size_t len) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_ascii_all_lower_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_ascii_all_lower_avx2(s, len);
    }
#elif defined(__wasm_simd128__)
    return kn_ascii_all_lower_wasm_simd128(s, len);
#endif
    return kn_ascii_all_lower_scalar(s, len);
}

int kn_asm_i32_minmax(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_minmax_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_minmax_avx2(data, count, out_min, out_max);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_minmax_wasm_simd128(data, count, out_min, out_max);
#endif
    return kn_i32_minmax_scalar(data, count, out_min, out_max);
}

uint32_t kn_asm_i32_abs_max(const int32_t *data, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_abs_max_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_abs_max_avx2(data, count);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_abs_max_wasm_simd128(data, count);
#endif
    return kn_i32_abs_max_scalar(data, count);
}

uint32_t kn_asm_u16_sum_u32(const uint16_t *data, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_sum_u32_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_sum_u32_avx2(data, count);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_sum_u32_wasm_simd128(data, count);
#endif
    return kn_u16_sum_u32_scalar(data, count);
}

size_t kn_asm_u16_eq_count(const uint16_t *data, size_t count, uint16_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_u16_eq_count_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_SSE42)) {
        return kn_u16_eq_count_avx2(data, count, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_eq_count_wasm_simd128(data, count, needle);
#endif
    return kn_u16_eq_count_scalar(data, count, needle);
}

int32_t kn_asm_i16_sum_i32(const int16_t *data, size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_sum_i32_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_sum_i32_avx2(data, count);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_sum_i32_wasm_simd128(data, count);
#endif
    return kn_i16_sum_i32_scalar(data, count);
}

size_t kn_asm_byte_find_gt(const void *buf, size_t n, uint8_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_find_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_find_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_find_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_byte_find_gt_scalar(buf, n, threshold);
}

size_t kn_asm_byte_find_lt(const void *buf, size_t n, uint8_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_find_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_find_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_find_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_byte_find_lt_scalar(buf, n, threshold);
}

size_t kn_asm_u32_find_eq(const uint32_t *buf, size_t n, uint32_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_find_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_find_eq_avx2(buf, n, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_find_eq_wasm_simd128(buf, n, needle);
#endif
    return kn_u32_find_eq_scalar(buf, n, needle);
}

size_t kn_asm_u32_find_ne(const uint32_t *buf, size_t n, uint32_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_find_ne_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_find_ne_avx2(buf, n, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_find_ne_wasm_simd128(buf, n, needle);
#endif
    return kn_u32_find_ne_scalar(buf, n, needle);
}

size_t kn_asm_u16_find_eq(const uint16_t *buf, size_t n, uint16_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_find_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_find_eq_avx2(buf, n, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_find_eq_wasm_simd128(buf, n, needle);
#endif
    return kn_u16_find_eq_scalar(buf, n, needle);
}

size_t kn_asm_u16_find_ne(const uint16_t *buf, size_t n, uint16_t needle) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_find_ne_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_find_ne_avx2(buf, n, needle);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_find_ne_wasm_simd128(buf, n, needle);
#endif
    return kn_u16_find_ne_scalar(buf, n, needle);
}

size_t kn_asm_byte_count_gt(const void *buf, size_t n, uint8_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_count_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_count_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_count_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_byte_count_gt_scalar(buf, n, threshold);
}

size_t kn_asm_byte_count_lt(const void *buf, size_t n, uint8_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_count_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_count_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_count_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_byte_count_lt_scalar(buf, n, threshold);
}

size_t kn_asm_u32_count_gt(const uint32_t *buf, size_t n, uint32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_count_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_count_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_count_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u32_count_gt_scalar(buf, n, threshold);
}

size_t kn_asm_u32_count_lt(const uint32_t *buf, size_t n, uint32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_count_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_count_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_count_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u32_count_lt_scalar(buf, n, threshold);
}

size_t kn_asm_u16_count_gt(const uint16_t *buf, size_t n, uint16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_count_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_count_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_count_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u16_count_gt_scalar(buf, n, threshold);
}

size_t kn_asm_u16_count_lt(const uint16_t *buf, size_t n, uint16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_count_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_count_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_count_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u16_count_lt_scalar(buf, n, threshold);
}

size_t kn_asm_u32_find_gt(const uint32_t *buf, size_t n, uint32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_find_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_find_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_find_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u32_find_gt_scalar(buf, n, threshold);
}

size_t kn_asm_u32_find_lt(const uint32_t *buf, size_t n, uint32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u32_find_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u32_find_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u32_find_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u32_find_lt_scalar(buf, n, threshold);
}

size_t kn_asm_u16_find_gt(const uint16_t *buf, size_t n, uint16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_find_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_find_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_find_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u16_find_gt_scalar(buf, n, threshold);
}

size_t kn_asm_u16_find_lt(const uint16_t *buf, size_t n, uint16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_find_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_find_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_find_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_u16_find_lt_scalar(buf, n, threshold);
}

size_t kn_asm_i16_count_gt(const int16_t *buf, size_t n, int16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_count_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_count_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_count_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i16_count_gt_scalar(buf, n, threshold);
}

size_t kn_asm_i16_count_lt(const int16_t *buf, size_t n, int16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_count_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_count_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_count_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i16_count_lt_scalar(buf, n, threshold);
}

size_t kn_asm_i16_find_gt(const int16_t *buf, size_t n, int16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_find_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_find_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_find_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i16_find_gt_scalar(buf, n, threshold);
}

size_t kn_asm_i16_find_lt(const int16_t *buf, size_t n, int16_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_find_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_find_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_find_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i16_find_lt_scalar(buf, n, threshold);
}

size_t kn_asm_i32_count_gt(const int32_t *buf, size_t n, int32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_count_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_count_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_count_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i32_count_gt_scalar(buf, n, threshold);
}

size_t kn_asm_i32_count_lt(const int32_t *buf, size_t n, int32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_count_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_count_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_count_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i32_count_lt_scalar(buf, n, threshold);
}

size_t kn_asm_i32_find_gt(const int32_t *buf, size_t n, int32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_find_gt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_find_gt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_find_gt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i32_find_gt_scalar(buf, n, threshold);
}

size_t kn_asm_i32_find_lt(const int32_t *buf, size_t n, int32_t threshold) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_find_lt_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_find_lt_avx2(buf, n, threshold);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_find_lt_wasm_simd128(buf, n, threshold);
#endif
    return kn_i32_find_lt_scalar(buf, n, threshold);
}

int64_t kn_asm_i32_sum(const int32_t *buf, size_t n) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_sum_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_sum_avx2(buf, n);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_sum_wasm_simd128(buf, n);
#endif
    return kn_i32_sum_scalar(buf, n);
}

size_t kn_asm_i32_eq_count(const int32_t *buf, size_t n, int32_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_eq_count_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_eq_count_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_eq_count_wasm_simd128(buf, n, val);
#endif
    return kn_i32_eq_count_scalar(buf, n, val);
}

size_t kn_asm_i32_find_eq(const int32_t *buf, size_t n, int32_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_find_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_find_eq_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_find_eq_wasm_simd128(buf, n, val);
#endif
    return kn_i32_find_eq_scalar(buf, n, val);
}

size_t kn_asm_i32_find_ne(const int32_t *buf, size_t n, int32_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i32_find_ne_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i32_find_ne_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i32_find_ne_wasm_simd128(buf, n, val);
#endif
    return kn_i32_find_ne_scalar(buf, n, val);
}

size_t kn_asm_i16_eq_count(const int16_t *buf, size_t n, int16_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_eq_count_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_eq_count_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_eq_count_wasm_simd128(buf, n, val);
#endif
    return kn_i16_eq_count_scalar(buf, n, val);
}

size_t kn_asm_i16_find_eq(const int16_t *buf, size_t n, int16_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_find_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_find_eq_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_find_eq_wasm_simd128(buf, n, val);
#endif
    return kn_i16_find_eq_scalar(buf, n, val);
}

size_t kn_asm_i16_find_ne(const int16_t *buf, size_t n, int16_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_i16_find_ne_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_i16_find_ne_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_i16_find_ne_wasm_simd128(buf, n, val);
#endif
    return kn_i16_find_ne_scalar(buf, n, val);
}

size_t kn_asm_byte_find_ne(const uint8_t *buf, size_t n, uint8_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_find_ne_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_find_ne_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_find_ne_wasm_simd128(buf, n, val);
#endif
    return kn_byte_find_ne_scalar(buf, n, val);
}

uint64_t kn_asm_byte_sum_u64(const uint8_t *buf, size_t n) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_sum_u64_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_sum_u64_avx2(buf, n);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_sum_u64_wasm_simd128(buf, n);
#endif
    return kn_byte_sum_u64_scalar(buf, n);
}

size_t kn_asm_byte_find_eq(const uint8_t *buf, size_t n, uint8_t val) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_byte_find_eq_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_byte_find_eq_avx2(buf, n, val);
    }
#elif defined(__wasm_simd128__)
    return kn_byte_find_eq_wasm_simd128(buf, n, val);
#endif
    return kn_byte_find_eq_scalar(buf, n, val);
}

uint64_t kn_asm_u16_sum_u64(const uint16_t *buf, size_t n) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    if (kn_u16_sum_u64_avx2 && (kn_asm_cpu_caps() & KN_ASM_CAP_AVX2)) {
        return kn_u16_sum_u64_avx2(buf, n);
    }
#elif defined(__wasm_simd128__)
    return kn_u16_sum_u64_wasm_simd128(buf, n);
#endif
    return kn_u16_sum_u64_scalar(buf, n);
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

int kn_asm_mat4_invert(float out[16], const float m[16]) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_mat4_invert_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        return kn_mat4_invert_avx2(out, m);
    }
#elif defined(__wasm_simd128__)
    return kn_mat4_invert_wasm_simd128(out, m);
#endif
    return kn_mat4_invert_scalar(out, m);
}

void kn_asm_vec3_lerp_batch(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count) {
#if defined(__x86_64__) && !defined(__EMSCRIPTEN__)
    const uint32_t caps = kn_asm_cpu_caps();
    if (kn_vec3_lerp_batch_avx2 &&
        (caps & (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) == (KN_ASM_CAP_AVX2 | KN_ASM_CAP_FMA)) {
        kn_vec3_lerp_batch_avx2(out_xyz, a_xyz, b_xyz, t, count);
        return;
    }
#elif defined(__wasm_simd128__)
    kn_vec3_lerp_batch_wasm_simd128(out_xyz, a_xyz, b_xyz, t, count);
    return;
#endif
    kn_vec3_lerp_batch_scalar(out_xyz, a_xyz, b_xyz, t, count);
}
