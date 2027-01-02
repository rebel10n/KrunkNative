/*
 * kn_k2b2.c: K2B2 v2 x86-64 AVX2/BMI2 LZ77 + 4-way interleaved 10-bit tANS codec
 * with shared 2-way long-range rolling-hash dedup (up to 128 MiB window),
 * distance-aware match scoring, 4-context literals, parallel 3-pass K2S2 decode,
 * and GF(2)-combined IEEE 802.3 CRC-32 verification.
 */

#include "kn_k2b2.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#define KN_K2B2_HAS_PTHREAD 1
#else
#define KN_K2B2_HAS_PTHREAD 0
#endif

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#define KN_K2B2_HAS_WASM_SIMD128 1
#else
#define KN_K2B2_HAS_WASM_SIMD128 0
#endif

#if defined(__x86_64__) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
#define KN_K2B2_HAS_X86_64_ASM 1
extern size_t kn_k2b2_match_len_avx2(const uint8_t *a, const uint8_t *b, size_t max_len);
extern size_t kn_k2b2_match_len_back_avx2(const uint8_t *a, const uint8_t *b, size_t max_back);
extern uint32_t kn_k2b2_crc32_s8_x86_64(
    uint32_t init, const uint8_t *buf, size_t len, const uint32_t tables[8][256]);
extern size_t kn_k2b2_tans4_encode_bmi2(
    const kn_k2b2_tans_enc_table_t *tbl,
    const uint8_t *in, size_t in_len,
    uint8_t *out, size_t out_cap);
extern int kn_k2b2_tans4_decode_bmi2(
    const kn_k2b2_tans_dec_table_t *tbl,
    const uint8_t *in, size_t in_len,
    uint8_t *out, size_t out_len);
#else
#define KN_K2B2_HAS_X86_64_ASM 0
#endif

#define KN_K2B2_MAX_THREADS 32

/* --------------------------------------------------------------------------
 * Endianness and bit helpers
 * -------------------------------------------------------------------------- */
static inline void k2b2_put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline uint16_t k2b2_get_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline void k2b2_put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint32_t k2b2_get_u32(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline void k2b2_put_u64(uint8_t *p, uint64_t v) {
    k2b2_put_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    k2b2_put_u32(p + 4, (uint32_t)(v >> 32));
}

static inline uint64_t k2b2_get_u64(const uint8_t *p) {
    return (uint64_t)k2b2_get_u32(p) | ((uint64_t)k2b2_get_u32(p + 4) << 32);
}

static inline uint32_t k2b2_read_u32_raw(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static inline uint64_t k2b2_read_u64_raw(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static inline uint32_t k2b2_bsr32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return 31u - (uint32_t)__builtin_clz(v);
#else
    uint32_t r = 0;
    while (v >>= 1) r++;
    return r;
#endif
}

/* --------------------------------------------------------------------------
 * Runtime CPU feature detection (AVX2 + BMI2 on x86-64)
 * -------------------------------------------------------------------------- */
static int g_k2b2_cpu_probed = 0;
static int g_k2b2_use_avx2_bmi2 = 0;

static void k2b2_probe_cpu(void) {
    if (g_k2b2_cpu_probed) return;
#if KN_K2B2_HAS_X86_64_ASM
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi2") &&
        __builtin_cpu_supports("bmi")) {
        g_k2b2_use_avx2_bmi2 = 1;
    }
#endif
    g_k2b2_cpu_probed = 1;
}

const char *kn_k2b2_backend_name(void) {
    k2b2_probe_cpu();
#if KN_K2B2_HAS_WASM_SIMD128
    return "wasm-simd128";
#else
    return g_k2b2_use_avx2_bmi2 ? "x86_64-avx2-bmi2" : "scalar-c11";
#endif
}

/* --------------------------------------------------------------------------
 * IEEE 802.3 CRC-32 (slicing-by-8 tables + ASM + GF(2) combine)
 * -------------------------------------------------------------------------- */
static int g_crc_ready = 0;
static uint32_t g_crc_tables[8][256];

static void k2b2_init_crc_tables(void) {
    if (g_crc_ready) return;
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int b = 0; b < 8; ++b) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_tables[0][i] = c;
    }
    for (int t = 1; t < 8; ++t) {
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = g_crc_tables[t - 1][i];
            g_crc_tables[t][i] = (c >> 8) ^ g_crc_tables[0][c & 0xFFu];
        }
    }
    g_crc_ready = 1;
}

uint32_t kn_k2b2_crc32_scalar(uint32_t init, const uint8_t *data, size_t len) {
    k2b2_init_crc_tables();
    uint32_t c = ~init;
    for (size_t i = 0; i < len; ++i) {
        c = (c >> 8) ^ g_crc_tables[0][(c ^ data[i]) & 0xFFu];
    }
    return ~c;
}

uint32_t kn_k2b2_crc32(uint32_t init, const uint8_t *data, size_t len) {
    if (!data || len == 0) return init;
    k2b2_init_crc_tables();
#if KN_K2B2_HAS_X86_64_ASM
    return kn_k2b2_crc32_s8_x86_64(init, data, len, g_crc_tables);
#else
    return kn_k2b2_crc32_scalar(init, data, len);
#endif
}

static uint32_t k2b2_gf2_mat_vec(const uint32_t mat[32], uint32_t vec) {
    uint32_t sum = 0;
    int i = 0;
    while (vec) {
        if (vec & 1u) sum ^= mat[i];
        vec >>= 1;
        i++;
    }
    return sum;
}

static void k2b2_gf2_mat_sq(uint32_t sq[32], const uint32_t mat[32]) {
    for (int n = 0; n < 32; ++n) sq[n] = k2b2_gf2_mat_vec(mat, mat[n]);
}

/* Combine CRC-32(A) and CRC-32(B) given len(B) in O(log(len(B))) time. */
static uint32_t k2b2_crc32_combine(uint32_t crc1, uint32_t crc2, size_t len2) {
    if (len2 == 0) return crc1;
    uint32_t even[32], odd[32];
    odd[0] = 0xEDB88320u;
    uint32_t row = 1u;
    for (int n = 1; n < 32; ++n) {
        odd[n] = row;
        row <<= 1;
    }
    k2b2_gf2_mat_sq(even, odd);
    k2b2_gf2_mat_sq(odd, even);
    do {
        k2b2_gf2_mat_sq(even, odd);
        if (len2 & 1u) crc1 = k2b2_gf2_mat_vec(even, crc1);
        len2 >>= 1;
        if (len2 == 0) break;
        k2b2_gf2_mat_sq(odd, even);
        if (len2 & 1u) crc1 = k2b2_gf2_mat_vec(odd, crc1);
        len2 >>= 1;
    } while (len2 != 0);
    return crc1 ^ crc2;
}

/* --------------------------------------------------------------------------
 * Match-length scanners (scalar + AVX2 dispatch)
 * -------------------------------------------------------------------------- */
size_t kn_k2b2_match_len_scalar(const uint8_t *a, const uint8_t *b, size_t max_len) {
    size_t i = 0;
    while (i + 8 <= max_len) {
        uint64_t x = k2b2_read_u64_raw(a + i) ^ k2b2_read_u64_raw(b + i);
        if (x != 0) {
#if defined(__GNUC__) || defined(__clang__)
            return i + ((size_t)__builtin_ctzll(x) >> 3);
#else
            while (i < max_len && a[i] == b[i]) i++;
            return i;
#endif
        }
        i += 8;
    }
    while (i < max_len && a[i] == b[i]) i++;
    return i;
}

size_t kn_k2b2_match_len_back_scalar(const uint8_t *a, const uint8_t *b, size_t max_back) {
    size_t i = 0;
    while (i < max_back && a[-(ptrdiff_t)i - 1] == b[-(ptrdiff_t)i - 1]) i++;
    return i;
}

size_t kn_k2b2_match_len(const uint8_t *a, const uint8_t *b, size_t max_len) {
    k2b2_probe_cpu();
#if KN_K2B2_HAS_X86_64_ASM
    if (g_k2b2_use_avx2_bmi2) return kn_k2b2_match_len_avx2(a, b, max_len);
#elif KN_K2B2_HAS_WASM_SIMD128
    size_t i = 0;
    while (i + 16u <= max_len) {
        v128_t va = wasm_v128_load(a + i);
        v128_t vb = wasm_v128_load(b + i);
        uint32_t eq = (uint32_t)wasm_i8x16_bitmask(wasm_i8x16_eq(va, vb));
        uint32_t ne = (~eq) & 0xFFFFu;
        if (ne != 0u) return i + (size_t)__builtin_ctz(ne);
        i += 16u;
    }
    while (i < max_len && a[i] == b[i]) i++;
    return i;
#endif
    return kn_k2b2_match_len_scalar(a, b, max_len);
}

size_t kn_k2b2_match_len_back(const uint8_t *a, const uint8_t *b, size_t max_back) {
    k2b2_probe_cpu();
#if KN_K2B2_HAS_X86_64_ASM
    if (g_k2b2_use_avx2_bmi2) return kn_k2b2_match_len_back_avx2(a, b, max_back);
#elif KN_K2B2_HAS_WASM_SIMD128
    size_t i = 0;
    while (i + 16u <= max_back) {
        v128_t va = wasm_v128_load(a - i - 16u);
        v128_t vb = wasm_v128_load(b - i - 16u);
        uint32_t eq = (uint32_t)wasm_i8x16_bitmask(wasm_i8x16_eq(va, vb));
        uint32_t ne = (~eq) & 0xFFFFu;
        if (ne != 0u) return i + (size_t)__builtin_clz(ne << 16);
        i += 16u;
    }
    while (i < max_back && a[-(ptrdiff_t)i - 1] == b[-(ptrdiff_t)i - 1]) i++;
    return i;
#endif
    return kn_k2b2_match_len_back_scalar(a, b, max_back);
}

/* --------------------------------------------------------------------------
 * 10-bit 4-way interleaved tANS table builder + scalar reference
 * -------------------------------------------------------------------------- */
static void k2b2_normalize_freqs(const uint64_t counts[256], uint16_t freqs[256]) {
    memset(freqs, 0, 256u * sizeof(uint16_t));
    uint64_t total = 0;
    uint32_t distinct = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        if (counts[s] > 0) {
            total += counts[s];
            distinct++;
        }
    }
    if (distinct == 0 || total == 0) {
        freqs[0] = (uint16_t)KN_K2B2_TANS_SIZE;
        return;
    }
    uint64_t rem = (uint64_t)(KN_K2B2_TANS_SIZE - distinct);
    uint64_t frac[256];
    uint32_t sum = 0;
    memset(frac, 0, sizeof(frac));
    for (uint32_t s = 0; s < 256u; ++s) {
        if (counts[s] > 0) {
            uint64_t num = counts[s] * rem;
            uint64_t add = num / total;
            frac[s] = num % total;
            freqs[s] = (uint16_t)(1u + add);
            sum += freqs[s];
        }
    }
    while (sum < KN_K2B2_TANS_SIZE) {
        uint32_t best = 0;
        int found = 0;
        for (uint32_t s = 0; s < 256u; ++s) {
            if (counts[s] > 0 &&
                (!found || frac[s] > frac[best] ||
                 (frac[s] == frac[best] && counts[s] > counts[best]))) {
                best = s;
                found = 1;
            }
        }
        if (!found) break;
        freqs[best]++;
        frac[best] = 0;
        sum++;
    }
    while (sum > KN_K2B2_TANS_SIZE) {
        uint32_t best = 0;
        int found = 0;
        for (uint32_t s = 0; s < 256u; ++s) {
            if (freqs[s] > 1u && (!found || freqs[s] > freqs[best])) {
                best = s;
                found = 1;
            }
        }
        if (!found) break;
        freqs[best]--;
        sum--;
    }
}

static int k2b2_build_tans_tables(
    const uint16_t freq[256],
    kn_k2b2_tans_enc_table_t *enc,
    kn_k2b2_tans_dec_table_t *dec
) {
    uint32_t sum = 0;
    for (uint32_t s = 0; s < 256u; ++s) sum += freq[s];
    if (sum != KN_K2B2_TANS_SIZE) return KN_K2B2_ERR_FORMAT;

    const uint32_t step = (KN_K2B2_TANS_SIZE >> 1) + (KN_K2B2_TANS_SIZE >> 3) + 3u;
    uint8_t spread[KN_K2B2_TANS_SIZE];
    uint32_t pos = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        uint16_t f = freq[s];
        for (uint16_t k = 0; k < f; ++k) {
            spread[pos] = (uint8_t)s;
            pos = (pos + step) & KN_K2B2_TANS_MASK;
        }
    }

    uint16_t sym_next[256];
    uint16_t cum[256];
    uint32_t acc = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        cum[s] = (uint16_t)acc;
        sym_next[s] = freq[s];
        acc += freq[s];
    }

    if (enc) {
        memcpy(enc->freq, freq, sizeof(enc->freq));
        for (uint32_t s = 0; s < 256u; ++s) {
            uint32_t f = freq[s];
            if (f == 0) {
                enc->sym_nb[s] = 0;
                enc->sym_start[s] = 0;
                enc->sym_delta[s] = 0xFFFFFFFFu;
                continue;
            }
            uint32_t nb_max = KN_K2B2_TANS_LOG - k2b2_bsr32(f);
            uint32_t nb_low = (f >= KN_K2B2_TANS_SIZE) ? 0u : (nb_max - 1u);
            uint32_t thresh = (f >= KN_K2B2_TANS_SIZE)
                ? (2u * KN_K2B2_TANS_SIZE + 1u)
                : (f << (nb_low + 1u));
            if (f == 1u) {
                nb_low = KN_K2B2_TANS_LOG;
                thresh = 2u * KN_K2B2_TANS_SIZE + 1u;
            }
            enc->sym_nb[s] = (uint8_t)nb_low;
            enc->sym_delta[s] = thresh;
            enc->sym_start[s] = (uint16_t)((int16_t)((int32_t)cum[s] - (int32_t)f));
        }
    }

    for (uint32_t p = 0; p < KN_K2B2_TANS_SIZE; ++p) {
        uint8_t s = spread[p];
        uint16_t sub = sym_next[s]++;
        if (enc) {
            uint32_t idx = (uint32_t)cum[s] + (uint32_t)(sub - freq[s]);
            enc->state_tbl[idx] = (uint16_t)(KN_K2B2_TANS_SIZE + p);
        }
        if (dec) {
            uint32_t nb = KN_K2B2_TANS_LOG - k2b2_bsr32((uint32_t)sub);
            dec->entry[p].sym = s;
            dec->entry[p].nb_bits = (uint8_t)nb;
            dec->entry[p].next_base = (uint16_t)(((uint32_t)sub << nb) - KN_K2B2_TANS_SIZE);
        }
    }
    return KN_K2B2_OK;
}

size_t kn_k2b2_tans4_encode_scalar(
    const kn_k2b2_tans_enc_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap
) {
    if (!tbl || (!in && in_len > 0) || !out || out_cap < 9u) return 0;
    size_t max_bytes = out_cap - 8u;
    uint32_t st[4] = {
        KN_K2B2_TANS_SIZE, KN_K2B2_TANS_SIZE,
        KN_K2B2_TANS_SIZE, KN_K2B2_TANS_SIZE
    };
    uint64_t bit_buf = 0;
    int bit_cnt = 0;
    size_t pos = 0;

    for (size_t i = in_len; i > 0; ) {
        i--;
        uint8_t s = in[i];
        uint32_t lane = (uint32_t)(i & 3u);
        uint32_t x = st[lane];
        uint32_t nb = (uint32_t)tbl->sym_nb[s];
        if (x >= tbl->sym_delta[s]) nb++;
        uint64_t bits = (uint64_t)(x & ((1u << nb) - 1u));
        bit_buf |= bits << bit_cnt;
        bit_cnt += (int)nb;
        while (bit_cnt >= 32) {
            if (pos + 4u > max_bytes) return 0;
            k2b2_put_u32(out + pos, (uint32_t)(bit_buf & 0xFFFFFFFFu));
            pos += 4u;
            bit_buf >>= 32;
            bit_cnt -= 32;
        }
        int32_t start = (int32_t)(int16_t)tbl->sym_start[s];
        st[lane] = tbl->state_tbl[(uint32_t)(start + (int32_t)(x >> nb))];
    }

    int rem = 0;
    while (bit_cnt > 0) {
        if (pos >= max_bytes) return 0;
        out[pos++] = (uint8_t)(bit_buf & 0xFFu);
        bit_buf >>= 8;
        if (bit_cnt < 8) { rem = bit_cnt; bit_cnt = 0; }
        else { bit_cnt -= 8; }
    }

    k2b2_put_u16(out + pos,      (uint16_t)(st[0] | ((uint32_t)rem << 12)));
    k2b2_put_u16(out + pos + 2u, (uint16_t)st[1]);
    k2b2_put_u16(out + pos + 4u, (uint16_t)st[2]);
    k2b2_put_u16(out + pos + 6u, (uint16_t)st[3]);
    return pos + 8u;
}

int kn_k2b2_tans4_decode_scalar(
    const kn_k2b2_tans_dec_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_len
) {
    if (!tbl || !in || in_len < 8u || (!out && out_len > 0)) return KN_K2B2_ERR_FORMAT;
    size_t ptr = in_len - 8u;
    uint32_t raw0 = k2b2_get_u16(in + ptr);
    uint32_t rem = raw0 >> 12;
    if (rem > 7u) return KN_K2B2_ERR_FORMAT;
    uint32_t st[4];
    st[0] = (raw0 & 0x0FFFu) - KN_K2B2_TANS_SIZE;
    st[1] = (uint32_t)k2b2_get_u16(in + ptr + 2u) - KN_K2B2_TANS_SIZE;
    st[2] = (uint32_t)k2b2_get_u16(in + ptr + 4u) - KN_K2B2_TANS_SIZE;
    st[3] = (uint32_t)k2b2_get_u16(in + ptr + 6u) - KN_K2B2_TANS_SIZE;
    if (st[0] >= KN_K2B2_TANS_SIZE || st[1] >= KN_K2B2_TANS_SIZE ||
        st[2] >= KN_K2B2_TANS_SIZE || st[3] >= KN_K2B2_TANS_SIZE) {
        return KN_K2B2_ERR_FORMAT;
    }

    uint64_t bit_buf = 0;
    int bit_cnt = 0;
    if (rem > 0) {
        if (ptr == 0) return KN_K2B2_ERR_FORMAT;
        ptr--;
        bit_buf = (uint64_t)(in[ptr] & ((1u << rem) - 1u));
        bit_cnt = (int)rem;
    }
    while (bit_cnt < 56 && ptr > 0) {
        ptr--;
        bit_buf = (bit_buf << 8) | (uint64_t)in[ptr];
        bit_cnt += 8;
    }

    for (size_t i = 0; i < out_len; ++i) {
        while (bit_cnt < 16 && ptr > 0) {
            ptr--;
            bit_buf = (bit_buf << 8) | (uint64_t)in[ptr];
            bit_cnt += 8;
        }
        uint32_t lane = (uint32_t)(i & 3u);
        kn_k2b2_tans_dec_ent_t e = tbl->entry[st[lane]];
        out[i] = e.sym;
        uint32_t nb = (uint32_t)e.nb_bits;
        bit_cnt -= (int)nb;
        if (bit_cnt < 0) return KN_K2B2_ERR_FORMAT;
        uint32_t bits = (nb == 0) ? 0u : (uint32_t)((bit_buf >> bit_cnt) & ((1u << nb) - 1u));
        st[lane] = (uint32_t)e.next_base + bits;
    }
    return KN_K2B2_OK;
}

size_t kn_k2b2_tans4_encode(
    const kn_k2b2_tans_enc_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap
) {
    k2b2_probe_cpu();
#if KN_K2B2_HAS_X86_64_ASM
    if (g_k2b2_use_avx2_bmi2) return kn_k2b2_tans4_encode_bmi2(tbl, in, in_len, out, out_cap);
#endif
    return kn_k2b2_tans4_encode_scalar(tbl, in, in_len, out, out_cap);
}

int kn_k2b2_tans4_decode(
    const kn_k2b2_tans_dec_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_len
) {
    k2b2_probe_cpu();
#if KN_K2B2_HAS_X86_64_ASM
    if (g_k2b2_use_avx2_bmi2) return kn_k2b2_tans4_decode_bmi2(tbl, in, in_len, out, out_len);
#endif
    return kn_k2b2_tans4_decode_scalar(tbl, in, in_len, out, out_len);
}

/* --------------------------------------------------------------------------
 * Sparse frequency table serialization + sub-stream framing
 * -------------------------------------------------------------------------- */
static size_t k2b2_write_freq_table(const uint16_t freq[256], uint8_t *out, size_t cap) {
    uint16_t active = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        if (freq[s] > 0) active++;
    }
    if (cap < 2u) return 0;
    k2b2_put_u16(out, active);
    size_t pos = 2u;
    for (uint32_t s = 0; s < 256u; ++s) {
        uint16_t f = freq[s];
        if (f == 0) continue;
        if (pos + 3u > cap) return 0;
        out[pos++] = (uint8_t)s;
        if (f < 128u) {
            out[pos++] = (uint8_t)f;
        } else {
            out[pos++] = (uint8_t)((f & 0x7Fu) | 0x80u);
            out[pos++] = (uint8_t)(f >> 7);
        }
    }
    return pos;
}

static size_t k2b2_read_freq_table(const uint8_t *in, size_t len, uint16_t freq[256]) {
    memset(freq, 0, 256u * sizeof(uint16_t));
    if (len < 2u) return 0;
    uint16_t active = k2b2_get_u16(in);
    if (active == 0 || active > 256u) return 0;
    size_t pos = 2u;
    uint32_t sum = 0;
    for (uint16_t k = 0; k < active; ++k) {
        if (pos + 2u > len) return 0;
        uint8_t s = in[pos++];
        uint8_t f0 = in[pos++];
        uint16_t f = f0;
        if (f0 & 0x80u) {
            if (pos >= len) return 0;
            uint8_t f1 = in[pos++];
            f = (uint16_t)((f0 & 0x7Fu) | ((uint16_t)f1 << 7));
        }
        if (f == 0 || f > KN_K2B2_TANS_SIZE || freq[s] != 0) return 0;
        freq[s] = f;
        sum += f;
    }
    return (sum == KN_K2B2_TANS_SIZE) ? pos : 0;
}

static int k2b2_encode_substream(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_written
) {
    if (out_cap < 5u) return KN_K2B2_ERR_SPACE;
    if (in_len == 0) {
        out[0] = 0;
        k2b2_put_u32(out + 1u, 0);
        *out_written = 5u;
        return KN_K2B2_OK;
    }
    if (in_len >= 64u) {
        uint64_t counts[256];
        memset(counts, 0, sizeof(counts));
        for (size_t i = 0; i < in_len; ++i) counts[in[i]]++;
        uint16_t freq[256];
        k2b2_normalize_freqs(counts, freq);
        kn_k2b2_tans_enc_table_t enc;
        if (k2b2_build_tans_tables(freq, &enc, NULL) == KN_K2B2_OK) {
            size_t tbl_bytes = k2b2_write_freq_table(freq, out + 5u, out_cap - 5u);
            if (tbl_bytes > 0 && 5u + tbl_bytes < out_cap) {
                size_t body = kn_k2b2_tans4_encode(
                    &enc, in, in_len, out + 5u + tbl_bytes, out_cap - 5u - tbl_bytes);
                if (body > 0 && tbl_bytes + body < in_len) {
                    out[0] = 1;
                    k2b2_put_u32(out + 1u, (uint32_t)(tbl_bytes + body));
                    *out_written = 5u + tbl_bytes + body;
                    return KN_K2B2_OK;
                }
            }
        }
    }
    if (5u + in_len > out_cap) return KN_K2B2_ERR_SPACE;
    out[0] = 0;
    k2b2_put_u32(out + 1u, (uint32_t)in_len);
    memcpy(out + 5u, in, in_len);
    *out_written = 5u + in_len;
    return KN_K2B2_OK;
}

static int k2b2_decode_substream(
    const uint8_t *in,
    size_t in_len,
    size_t *in_consumed,
    uint8_t *out,
    size_t out_len
) {
    if (in_len < 5u) return KN_K2B2_ERR_FORMAT;
    uint8_t flag = in[0];
    uint32_t elen = k2b2_get_u32(in + 1u);
    if (5u + (size_t)elen > in_len) return KN_K2B2_ERR_FORMAT;
    if (out_len == 0) {
        if (flag != 0 || elen != 0) return KN_K2B2_ERR_FORMAT;
        *in_consumed = 5u;
        return KN_K2B2_OK;
    }
    if (flag == 0) {
        if ((size_t)elen != out_len) return KN_K2B2_ERR_FORMAT;
        memcpy(out, in + 5u, out_len);
        *in_consumed = 5u + (size_t)elen;
        return KN_K2B2_OK;
    }
    if (flag == 1) {
        uint16_t freq[256];
        size_t tbl_bytes = k2b2_read_freq_table(in + 5u, elen, freq);
        if (tbl_bytes == 0 || tbl_bytes >= elen) return KN_K2B2_ERR_FORMAT;
        kn_k2b2_tans_dec_table_t dec;
        if (k2b2_build_tans_tables(freq, NULL, &dec) != KN_K2B2_OK) return KN_K2B2_ERR_FORMAT;
        int rc = kn_k2b2_tans4_decode(
            &dec, in + 5u + tbl_bytes, (size_t)elen - tbl_bytes, out, out_len);
        if (rc != KN_K2B2_OK) return rc;
        *in_consumed = 5u + (size_t)elen;
        return KN_K2B2_OK;
    }
    return KN_K2B2_ERR_FORMAT;
}

/* --------------------------------------------------------------------------
 * Shared 2-way Long-Range Rolling-Hash Index (LRM)
 *
 * Each bucket holds { s0 = first/older pos, s1 = latest pos }. Built ONCE for
 * the input buffer in a single fast pass and shared read-only across all
 * block worker threads (eliminating the 128x redundant rebuild in v1).
 * -------------------------------------------------------------------------- */
#define K2B2_LRM_LEN   32u
#define K2B2_LRM_STEP  16u
#define K2B2_LRM_PRIME 11400714819323198485ULL

static inline uint32_t k2b2_hash4(uint32_t v) {
    return (v * 2654435761u) >> 12; /* 20-bit */
}

static inline uint32_t k2b2_hash6(const uint8_t *p) {
    uint64_t v = (uint64_t)k2b2_read_u32_raw(p) | ((uint64_t)k2b2_get_u16(p + 4) << 32);
    return (uint32_t)((v * 0x9E3779B97F4A7C15ULL) >> 44); /* 20-bit */
}

static inline uint64_t k2b2_lrm_hash32(const uint8_t *p) {
    uint64_t h = 0xCBF29CE484222325ULL;
    h = (h ^ k2b2_read_u64_raw(p + 0))  * K2B2_LRM_PRIME;
    h = (h ^ k2b2_read_u64_raw(p + 8))  * K2B2_LRM_PRIME;
    h = (h ^ k2b2_read_u64_raw(p + 16)) * K2B2_LRM_PRIME;
    h = (h ^ k2b2_read_u64_raw(p + 24)) * K2B2_LRM_PRIME;
    return h;
}

typedef struct k2b2_lrm_bucket {
    uint32_t s[4]; /* s[0]=earliest ever, s[1]=earliest+32M, s[2]=earliest+64M, s[3]=latest */
} k2b2_lrm_bucket_t;

typedef struct k2b2_lrm_index {
    k2b2_lrm_bucket_t *buckets;
    uint32_t           bits;
    uint32_t           mask;
} k2b2_lrm_index_t;

static int k2b2_lrm_init(k2b2_lrm_index_t *lrm, uint32_t bits) {
    if (bits < 14u) bits = 14u;
    if (bits > 21u) bits = 21u; /* 2M buckets * 16 B = 32 MiB */
    size_t sz = (size_t)1u << bits;
    lrm->buckets = (k2b2_lrm_bucket_t *)malloc(sz * sizeof(k2b2_lrm_bucket_t));
    if (!lrm->buckets) return KN_K2B2_ERR_MEM;
    memset(lrm->buckets, 0xFF, sz * sizeof(k2b2_lrm_bucket_t));
    lrm->bits = bits;
    lrm->mask = (uint32_t)(sz - 1u);
    return KN_K2B2_OK;
}

static void k2b2_lrm_free(k2b2_lrm_index_t *lrm) {
    free(lrm->buckets);
    lrm->buckets = NULL;
}

static void k2b2_lrm_build_range(
    k2b2_lrm_index_t *lrm,
    const uint8_t *base,
    size_t start,
    size_t end
) {
    uint32_t shift = 64u - lrm->bits;
    for (size_t pos = start; pos <= end; pos += K2B2_LRM_STEP) {
        uint32_t p = (uint32_t)pos;
        uint64_t h = k2b2_lrm_hash32(base + pos);
        k2b2_lrm_bucket_t *bk = &lrm->buckets[(uint32_t)(h >> shift) & lrm->mask];
        uint32_t cur0 = __atomic_load_n(&bk->s[0], __ATOMIC_RELAXED);
        if (cur0 == UINT32_MAX || p < cur0) {
            while ((cur0 == UINT32_MAX || p < cur0) &&
                   !__atomic_compare_exchange_n(&bk->s[0], &cur0, p, 1,
                                                __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            }
        } else {
            uint32_t cur1 = __atomic_load_n(&bk->s[1], __ATOMIC_RELAXED);
            if (cur1 == UINT32_MAX) {
                if (p >= cur0 + 64u) __atomic_store_n(&bk->s[1], p, __ATOMIC_RELAXED);
            } else {
                uint32_t cur2 = __atomic_load_n(&bk->s[2], __ATOMIC_RELAXED);
                if (cur2 == UINT32_MAX && p >= cur1 + (16u << 20)) {
                    __atomic_store_n(&bk->s[2], p, __ATOMIC_RELAXED);
                } else {
                    __atomic_store_n(&bk->s[3], p, __ATOMIC_RELAXED);
                }
            }
        }
    }
}

typedef struct k2b2_lrm_par_ctx {
    k2b2_lrm_index_t *lrm;
    const uint8_t    *base;
    size_t            start;
    size_t            end;
} k2b2_lrm_par_ctx_t;

#if KN_K2B2_HAS_PTHREAD
static void *k2b2_lrm_worker(void *arg) {
    k2b2_lrm_par_ctx_t *c = (k2b2_lrm_par_ctx_t *)arg;
    k2b2_lrm_build_range(c->lrm, c->base, c->start, c->end);
    return NULL;
}
#endif

static void k2b2_lrm_build_par(k2b2_lrm_index_t *lrm, const uint8_t *base, size_t len, int nthreads) {
    if (!lrm || !lrm->buckets || len < K2B2_LRM_LEN) return;
    size_t limit = len - K2B2_LRM_LEN;
    size_t steps = limit / K2B2_LRM_STEP + 1u;
#if KN_K2B2_HAS_PTHREAD
    if (nthreads > 1 && steps >= 65536u) {
        if (nthreads > KN_K2B2_MAX_THREADS) nthreads = KN_K2B2_MAX_THREADS;
        k2b2_lrm_par_ctx_t jobs[KN_K2B2_MAX_THREADS];
        pthread_t th[KN_K2B2_MAX_THREADS];
        size_t chunk = (steps + (size_t)nthreads - 1u) / (size_t)nthreads;
        int launched = 0;
        for (int t = 0; t < nthreads; ++t) {
            size_t s0 = (size_t)t * chunk * K2B2_LRM_STEP;
            if (s0 > limit) break;
            size_t s1 = ((size_t)(t + 1) * chunk - 1u) * K2B2_LRM_STEP;
            if (s1 > limit) s1 = limit;
            jobs[t].lrm = lrm;
            jobs[t].base = base;
            jobs[t].start = s0;
            jobs[t].end = s1;
            pthread_create(&th[t], NULL, k2b2_lrm_worker, &jobs[t]);
            launched++;
        }
        for (int t = 0; t < launched; ++t) pthread_join(th[t], NULL);
        return;
    }
#else
    (void)nthreads;
#endif
    k2b2_lrm_build_range(lrm, base, 0, limit);
}

/* --------------------------------------------------------------------------
 * Dynamic byte buffer helper
 * -------------------------------------------------------------------------- */
typedef struct k2b2_buf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} k2b2_buf_t;

static int k2b2_buf_reserve(k2b2_buf_t *b, size_t extra) {
    if (b->len + extra <= b->cap) return KN_K2B2_OK;
    size_t ncap = b->cap ? b->cap * 2u : 4096u;
    while (ncap < b->len + extra) ncap *= 2u;
    uint8_t *nd = (uint8_t *)realloc(b->data, ncap);
    if (!nd) return KN_K2B2_ERR_MEM;
    b->data = nd;
    b->cap = ncap;
    return KN_K2B2_OK;
}

static inline int k2b2_buf_push(k2b2_buf_t *b, uint8_t v) {
    if (b->len >= b->cap && k2b2_buf_reserve(b, 1u) != KN_K2B2_OK) return KN_K2B2_ERR_MEM;
    b->data[b->len++] = v;
    return KN_K2B2_OK;
}

static inline int k2b2_buf_append(k2b2_buf_t *b, const uint8_t *src, size_t n) {
    if (n == 0) return KN_K2B2_OK;
    if (k2b2_buf_reserve(b, n) != KN_K2B2_OK) return KN_K2B2_ERR_MEM;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return KN_K2B2_OK;
}

static inline int k2b2_buf_varint(k2b2_buf_t *b, uint32_t v) {
    uint8_t tmp[5];
    size_t n = 0;
    while (v >= 0x80u) {
        tmp[n++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    tmp[n++] = (uint8_t)v;
    return k2b2_buf_append(b, tmp, n);
}

static inline uint32_t k2b2_read_varint(const uint8_t *p, size_t avail, size_t *consumed) {
    uint32_t v = 0;
    int shift = 0;
    size_t i = 0;
    while (i < avail && shift < 35) {
        uint8_t b = p[i++];
        v |= (uint32_t)(b & 0x7Fu) << shift;
        if (!(b & 0x80u)) {
            *consumed = i;
            return v;
        }
        shift += 7;
    }
    *consumed = 0;
    return 0;
}

static void k2b2_buf_free(k2b2_buf_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

/* JSON/ASCII-tuned 8-context literal classifier (0=ctrl, 1=ws, 2=punct,
 * 3=digits, 4=upper, 5=a..m, 6=n..z, 7=high/UTF-8). */
static inline int k2b2_lit_ctx8(uint8_t b) {
    if (b >= 0x80u) return 7;
    if (b >= 'n' && b <= 'z') return 6;
    if (b >= 'a' && b <= 'm') return 5;
    if (b >= 'A' && b <= 'Z') return 4;
    if (b >= '0' && b <= '9') return 3;
    if (b == ' ' || b == '\n' || b == '\r' || b == '\t') return 1;
    if (b >= 0x21u) return 2;
    return 0;
}

/* Distance-aware match net-bit savings score (calibrated to real SQLite/JSON entropy:
 * ~6.3 bits/literal, ~7 bits/rep, ~10 + bsr(dist) bits/new offset). */
static inline int k2b2_match_score(size_t ml, size_t dist, int is_rep) {
    int gain = (int)ml * 7;
    int cost = is_rep ? 5 : (10 + (int)k2b2_bsr32((uint32_t)(dist ? dist : 1u)));
    return gain - cost;
}

/* --------------------------------------------------------------------------
 * Block Compressor (LZ77 + 2-way LRM + distance-aware scoring + 4-ctx lits)
 * -------------------------------------------------------------------------- */
static int k2b2_compress_block_impl(
    const uint8_t *full,
    size_t win_start,
    size_t blk_start,
    size_t blk_len,
    const k2b2_lrm_index_t *lrm,
    const kn_k2b2_options_t *opts,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len,
    uint8_t *out_mode,
    uint8_t *out_flags
) {
    const uint8_t *blk = full + blk_start;
    int level = opts ? opts->level : 9;
    if (level < 1) level = 1;
    if (level > 19) level = 19;

    *out_mode = (uint8_t)KN_K2B2_MODE_RAW;
    *out_flags = 0;
    if (blk_len == 0) {
        *out_len = 0;
        return KN_K2B2_OK;
    }
    size_t best_size = blk_len;
    if (blk_len <= out_cap) {
        memcpy(out, blk, blk_len);
        *out_len = blk_len;
    }

    if (blk_len >= 64u && blk_len <= 262144u) {
        uint8_t *tmp = (uint8_t *)malloc(blk_len + 1024u);
        if (tmp) {
            size_t tw = 0;
            if (k2b2_encode_substream(blk, blk_len, tmp, blk_len + 1024u, &tw) == KN_K2B2_OK &&
                tw < best_size && tw <= out_cap) {
                memcpy(out, tmp, tw);
                best_size = tw;
                *out_len = tw;
                *out_mode = (uint8_t)KN_K2B2_MODE_TANS4;
            }
            free(tmp);
        }
    }
    if (blk_len < 16u) return (best_size <= out_cap) ? KN_K2B2_OK : KN_K2B2_ERR_SPACE;

    const uint32_t max_chain = (level <= 2) ? 2u : (level <= 5) ? 8u : (level <= 10) ? 24u : (level <= 15) ? 48u : 128u;
    const int use_lazy = (level >= 4);
    const uint32_t hash_size = 1u << 20;
    const uint32_t chain_log = (level <= 4) ? 18u : (level <= 9) ? 20u : 22u;
    const uint32_t chain_size = 1u << chain_log;
    const uint32_t chain_mask = chain_size - 1u;

    uint32_t *head4 = (uint32_t *)malloc(hash_size * sizeof(uint32_t));
    uint32_t *head6 = (level >= 5) ? (uint32_t *)malloc((1u << 20) * sizeof(uint32_t)) : NULL;
    uint32_t *chain = (uint32_t *)malloc(chain_size * sizeof(uint32_t));
    if (!head4 || !chain) {
        free(head4); free(head6); free(chain);
        return KN_K2B2_ERR_MEM;
    }
    memset(head4, 0xFF, hash_size * sizeof(uint32_t));
    if (head6) memset(head6, 0xFF, (1u << 20) * sizeof(uint32_t));

    /* Pre-seed short history suffix (up to 1 MiB for high levels) for cross-block matches. */
    const size_t seed_max = (level >= 15) ? 2097152u : (level >= 9) ? 1048576u : 262144u;
    size_t seed_start = (blk_start > win_start + seed_max) ? (blk_start - seed_max) : win_start;
    if (blk_start > seed_start + 8u) {
        size_t s_end = blk_start - 8u;
        size_t step = (level >= 15) ? 1u : (level >= 9) ? 2u : 4u;
        for (size_t sp = seed_start; sp < s_end; sp += step) {
            uint32_t h4 = k2b2_hash4(k2b2_read_u32_raw(full + sp));
            chain[sp & chain_mask] = head4[h4];
            head4[h4] = (uint32_t)sp;
            if (head6) head6[k2b2_hash6(full + sp)] = (uint32_t)sp;
        }
    }

    k2b2_buf_t toks = {0}, offs = {0}, lits = {0}, ovf = {0}, xbits = {0};
    uint64_t xbuf = 0;
    int xcnt = 0;
    uint32_t num_seqs = 0;
    uint32_t rep[3] = { 1u, 4u, 8u };

    const size_t blk_end = blk_start + blk_len;
    const size_t match_limit = (blk_end > 8u) ? (blk_end - 8u) : blk_start;
    const size_t max_win_dist = (opts && opts->long_log >= 20 && opts->long_log <= 27)
        ? ((size_t)1u << opts->long_log)
        : ((size_t)1u << 27);
    const uint32_t lrm_shift = (lrm && lrm->buckets) ? (64u - lrm->bits) : 0u;

    size_t anchor = blk_start;
    size_t pos = blk_start;
    int rc = KN_K2B2_OK;

#define K2B2_PUSH_OFF_BITS(val, nb) do { \
    if ((nb) > 0) { \
        xbuf |= ((uint64_t)(val) & (((uint64_t)1u << (nb)) - 1u)) << xcnt; \
        xcnt += (nb); \
        while (xcnt >= 8) { \
            if (k2b2_buf_push(&xbits, (uint8_t)(xbuf & 0xFFu)) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; } \
            xbuf >>= 8; \
            xcnt -= 8; \
        } \
    } \
} while (0)

    while (pos < match_limit) {
        size_t best_ml = 0;
        size_t best_off = 0;
        size_t best_pos = pos;
        int best_is_rep = -1;
        int best_score = 4; /* keep any match saving > 4 net bits over raw literals */

        /* 1. Repeat offsets (cheap 1-code, zero extra bits). */
        for (int r = 0; r < 3; ++r) {
            size_t roff = rep[r];
            if (roff > 0 && pos >= win_start + roff &&
                k2b2_read_u32_raw(full + pos) == k2b2_read_u32_raw(full + pos - roff)) {
                size_t ml = kn_k2b2_match_len(full + pos, full + pos - roff, blk_end - pos);
                int sc = k2b2_match_score(ml, roff, 1);
                if (sc > best_score || (sc == best_score && ml > best_ml)) {
                    best_ml = ml;
                    best_off = roff;
                    best_is_rep = r;
                    best_score = sc;
                }
            }
        }

        /* 2. Shared 4-way earliest-sticky long-range rolling-hash table.
         * At fast levels (<= 5), probe LRM on 4-byte boundaries for speed. */
        if (lrm && lrm->buckets && best_ml < 128u && pos + K2B2_LRM_LEN <= blk_end &&
            (level >= 6 || (pos & 3u) == 0u)) {
            uint64_t lh = k2b2_lrm_hash32(full + pos);
            const k2b2_lrm_bucket_t *bk = &lrm->buckets[(uint32_t)(lh >> lrm_shift) & lrm->mask];
            for (int ci = 0; ci < 4; ++ci) {
                uint32_t cand = bk->s[ci];
                if (cand == UINT32_MAX || (size_t)cand < win_start || (size_t)cand >= pos) continue;
                size_t dist = pos - (size_t)cand;
                if (dist > max_win_dist || dist >= (1u << 28)) continue;
                if (k2b2_read_u64_raw(full + pos) != k2b2_read_u64_raw(full + cand)) continue;
                size_t fwd = kn_k2b2_match_len(full + pos, full + cand, blk_end - pos);
                if (fwd < 16u) continue;
                size_t max_back = (pos - anchor < (size_t)cand - win_start)
                    ? (pos - anchor) : ((size_t)cand - win_start);
                size_t bwd = (max_back > 0)
                    ? kn_k2b2_match_len_back(full + pos, full + cand, max_back)
                    : 0u;
                size_t tot = bwd + fwd;
                if (tot >= 16u) {
                    int sc = k2b2_match_score(tot, dist, 0);
                    if (sc > best_score) {
                        best_pos = pos - bwd;
                        best_ml = tot;
                        best_off = dist;
                        best_is_rep = -1;
                        best_score = sc;
                        if (best_ml >= 256u) break;
                    }
                }
            }
        }

        /* 3. Local 6-byte hash lookup. */
        if (head6 && best_ml < 96u && pos + 6u <= blk_end) {
            uint32_t h6 = k2b2_hash6(full + pos);
            uint32_t cand = head6[h6];
            head6[h6] = (uint32_t)pos;
            if (cand != UINT32_MAX && (size_t)cand >= win_start && (size_t)cand < pos) {
                size_t dist = pos - (size_t)cand;
                if (dist <= max_win_dist && dist < (1u << 28) &&
                    k2b2_read_u32_raw(full + pos) == k2b2_read_u32_raw(full + cand)) {
                    size_t ml = kn_k2b2_match_len(full + pos, full + cand, blk_end - pos);
                    if (ml >= 6u) {
                        int sc = k2b2_match_score(ml, dist, 0);
                        if (sc > best_score) {
                            best_pos = pos;
                            best_ml = ml;
                            best_off = dist;
                            best_is_rep = -1;
                            best_score = sc;
                        }
                    }
                }
            }
        }

        /* 4. Local 4-byte hash-chain lookup with distance-aware scoring. */
        uint32_t h4 = k2b2_hash4(k2b2_read_u32_raw(full + pos));
        uint32_t cand = head4[h4];
        chain[pos & chain_mask] = cand;
        head4[h4] = (uint32_t)pos;

        if (best_ml < 128u) {
            uint32_t steps = 0;
            while (cand != UINT32_MAX && steps < max_chain &&
                   (size_t)cand >= win_start && (size_t)cand < pos) {
                size_t dist = pos - (size_t)cand;
                if (dist > max_win_dist || dist >= (1u << 28)) break;
                if (k2b2_read_u32_raw(full + pos) == k2b2_read_u32_raw(full + cand)) {
                    size_t ml = kn_k2b2_match_len(full + pos, full + cand, blk_end - pos);
                    if (ml >= 4u) {
                        int sc = k2b2_match_score(ml, dist, 0);
                        if (sc > best_score) {
                            best_pos = pos;
                            best_ml = ml;
                            best_off = dist;
                            best_is_rep = -1;
                            best_score = sc;
                            if (ml >= 128u) break;
                        }
                    }
                }
                uint32_t prev = chain[cand & chain_mask];
                if (prev >= cand) break;
                cand = prev;
                steps++;
            }
        }

        /* Lazy lookahead at pos + 1 (and pos + 2 for level >= 15). */
        if (use_lazy && best_ml >= 4u && best_ml < 96u && pos + 1u < match_limit) {
            int max_look = (level >= 15 && pos + 2u < match_limit) ? 2 : 1;
            for (int lk = 1; lk <= max_look; ++lk) {
                size_t p1 = pos + (size_t)lk;
                uint32_t h1 = k2b2_hash4(k2b2_read_u32_raw(full + p1));
                uint32_t c1 = head4[h1];
                if (c1 != UINT32_MAX && (size_t)c1 >= win_start && (size_t)c1 < p1) {
                    size_t d1 = p1 - (size_t)c1;
                    if (d1 <= max_win_dist && d1 < (1u << 28) &&
                        k2b2_read_u32_raw(full + p1) == k2b2_read_u32_raw(full + c1)) {
                        size_t ml1 = kn_k2b2_match_len(full + p1, full + c1, blk_end - p1);
                        if (ml1 >= 4u) {
                            int sc1 = k2b2_match_score(ml1, d1, 0);
                            if (sc1 > best_score + 7 * lk) {
                                pos = p1;
                                chain[p1 & chain_mask] = c1;
                                head4[h1] = (uint32_t)p1;
                                best_pos = p1;
                                best_ml = ml1;
                                best_off = d1;
                                best_is_rep = -1;
                                best_score = sc1;
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (best_ml >= 4u) {
            pos = best_pos;
            size_t ll = pos - anchor;
            size_t ml_enc = best_ml - 4u;
            uint8_t ll_c = (ll >= 15u) ? 15u : (uint8_t)ll;
            uint8_t ml_c = (ml_enc >= 15u) ? 15u : (uint8_t)ml_enc;
            if (k2b2_buf_push(&toks, (uint8_t)((ll_c << 4) | ml_c)) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }
            if (ll >= 15u && k2b2_buf_varint(&ovf, (uint32_t)(ll - 15u)) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }
            if (ml_enc >= 15u && k2b2_buf_varint(&ovf, (uint32_t)(ml_enc - 15u)) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }
            if (ll > 0 && k2b2_buf_append(&lits, full + anchor, ll) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }

            if (best_is_rep >= 0) {
                if (k2b2_buf_push(&offs, (uint8_t)best_is_rep) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }
                uint32_t chosen = rep[best_is_rep];
                if (best_is_rep == 1) { rep[1] = rep[0]; rep[0] = chosen; }
                else if (best_is_rep == 2) { rep[2] = rep[1]; rep[1] = rep[0]; rep[0] = chosen; }
            } else {
                uint32_t d = (uint32_t)best_off;
                uint32_t b = k2b2_bsr32(d);
                if (b > 28u) { rc = KN_K2B2_ERR_FORMAT; goto lz_done; }
                if (k2b2_buf_push(&offs, (uint8_t)(3u + b)) != KN_K2B2_OK) { rc = KN_K2B2_ERR_MEM; goto lz_done; }
                K2B2_PUSH_OFF_BITS(d - (1u << b), (int)b);
                rep[2] = rep[1];
                rep[1] = rep[0];
                rep[0] = d;
            }
            num_seqs++;

            size_t next_pos = pos + best_ml;
            if (best_ml <= 256u && level >= 5) {
                size_t step = (best_ml > 64u) ? 4u : 2u;
                for (size_t k = pos + 1u; k < next_pos && k < match_limit; k += step) {
                    uint32_t hk = k2b2_hash4(k2b2_read_u32_raw(full + k));
                    chain[k & chain_mask] = head4[hk];
                    head4[hk] = (uint32_t)k;
                    if (head6 && level >= 9 && k + 6u <= blk_end) {
                        head6[k2b2_hash6(full + k)] = (uint32_t)k;
                    }
                }
            } else if (next_pos > 2u && next_pos - 2u < match_limit) {
                size_t k = next_pos - 2u;
                uint32_t hk = k2b2_hash4(k2b2_read_u32_raw(full + k));
                chain[k & chain_mask] = head4[hk];
                head4[hk] = (uint32_t)k;
            }
            pos = next_pos;
            anchor = pos;
        } else {
            pos++;
        }
    }
#undef K2B2_PUSH_OFF_BITS

    size_t trail_ll = blk_end - anchor;
    if (trail_ll > 0 && k2b2_buf_append(&lits, full + anchor, trail_ll) != KN_K2B2_OK) {
        rc = KN_K2B2_ERR_MEM;
        goto lz_done;
    }
    if (xcnt > 0 && k2b2_buf_push(&xbits, (uint8_t)(xbuf & 0xFFu)) != KN_K2B2_OK) {
        rc = KN_K2B2_ERR_MEM;
        goto lz_done;
    }

    /* Try encoding literals both flat (1 stream) and 4-context (prev_lit >> 6). */
    {
        size_t tmp_cap = 20u + toks.len + offs.len + lits.len + ovf.len + xbits.len + 8192u;
        uint8_t *tmp = (uint8_t *)malloc(tmp_cap);
        if (tmp) {
            size_t p = 20u, w = 0;
            int ok = 1;
            k2b2_put_u32(tmp + 0u,  num_seqs);
            k2b2_put_u32(tmp + 4u,  (uint32_t)lits.len);
            k2b2_put_u32(tmp + 8u,  (uint32_t)ovf.len);
            k2b2_put_u32(tmp + 12u, (uint32_t)xbits.len);
            k2b2_put_u32(tmp + 16u, (uint32_t)trail_ll);

            ok = ok && (k2b2_encode_substream(toks.data, toks.len, tmp + p, tmp_cap - p, &w) == KN_K2B2_OK);
            p += w;
            ok = ok && (k2b2_encode_substream(offs.data, offs.len, tmp + p, tmp_cap - p, &w) == KN_K2B2_OK);
            p += w;

            /* Encode flat literals into tmp_flat first; compare against 4-context split. */
            uint8_t lit_flag = 0;
            size_t lit_hdr_pos = p;
            size_t flat_w = 0;
            int flat_ok = ok && (k2b2_encode_substream(lits.data, lits.len, tmp + p, tmp_cap - p, &flat_w) == KN_K2B2_OK);

            if (flat_ok && lits.len >= 4096u) {
                /* Try 4-context (prev >> 6) */
                k2b2_buf_t ctx_lits[4] = {{0}, {0}, {0}, {0}};
                uint8_t prev = 0;
                int split_ok = 1;
                for (size_t i = 0; i < lits.len; ++i) {
                    uint8_t ch = lits.data[i];
                    if (k2b2_buf_push(&ctx_lits[prev >> 6], ch) != KN_K2B2_OK) { split_ok = 0; break; }
                    prev = ch;
                }
                size_t ctx_cap = lits.len + 4096u;
                uint8_t *ctx_buf = split_ok ? (uint8_t *)malloc(ctx_cap) : NULL;
                if (ctx_buf) {
                    size_t cp = 16u;
                    for (int c = 0; c < 4; ++c) {
                        k2b2_put_u32(ctx_buf + (size_t)c * 4u, (uint32_t)ctx_lits[c].len);
                        size_t cw = 0;
                        if (k2b2_encode_substream(ctx_lits[c].data, ctx_lits[c].len, ctx_buf + cp, ctx_cap - cp, &cw) != KN_K2B2_OK) {
                            split_ok = 0;
                            break;
                        }
                        cp += cw;
                    }
                    if (split_ok && cp < flat_w && lit_hdr_pos + cp < tmp_cap) {
                        memcpy(tmp + lit_hdr_pos, ctx_buf, cp);
                        flat_w = cp;
                        lit_flag = (uint8_t)KN_K2B2_FLAG_CTX_LIT;
                    }
                    free(ctx_buf);
                }
                for (int c = 0; c < 4; ++c) k2b2_buf_free(&ctx_lits[c]);

                /* Try 8-context ASCII/JSON classifier (level >= 7 or large blocks) */
                if (lits.len >= 16384u) {
                    k2b2_buf_t c8[8] = {{0}};
                    uint8_t p8 = 0;
                    int s8_ok = 1;
                    for (size_t i = 0; i < lits.len; ++i) {
                        uint8_t ch = lits.data[i];
                        if (k2b2_buf_push(&c8[k2b2_lit_ctx8(p8)], ch) != KN_K2B2_OK) { s8_ok = 0; break; }
                        p8 = ch;
                    }
                    size_t c8_cap = lits.len + 8192u;
                    uint8_t *c8_buf = s8_ok ? (uint8_t *)malloc(c8_cap) : NULL;
                    if (c8_buf) {
                        size_t cp8 = 32u;
                        for (int c = 0; c < 8; ++c) {
                            k2b2_put_u32(c8_buf + (size_t)c * 4u, (uint32_t)c8[c].len);
                            size_t cw = 0;
                            if (k2b2_encode_substream(c8[c].data, c8[c].len, c8_buf + cp8, c8_cap - cp8, &cw) != KN_K2B2_OK) {
                                s8_ok = 0;
                                break;
                            }
                            cp8 += cw;
                        }
                        if (s8_ok && cp8 < flat_w && lit_hdr_pos + cp8 < tmp_cap) {
                            memcpy(tmp + lit_hdr_pos, c8_buf, cp8);
                            flat_w = cp8;
                            lit_flag = (uint8_t)KN_K2B2_FLAG_CTX8_LIT;
                        }
                        free(c8_buf);
                    }
                    for (int c = 0; c < 8; ++c) k2b2_buf_free(&c8[c]);
                }
            }

            ok = flat_ok;
            p += flat_w;
            ok = ok && (k2b2_encode_substream(ovf.data, ovf.len, tmp + p, tmp_cap - p, &w) == KN_K2B2_OK);
            p += w;
            if (ok && p + xbits.len <= tmp_cap) {
                if (xbits.len > 0) memcpy(tmp + p, xbits.data, xbits.len);
                p += xbits.len;
                if (p < best_size && p <= out_cap) {
                    memcpy(out, tmp, p);
                    best_size = p;
                    *out_len = p;
                    *out_mode = (uint8_t)KN_K2B2_MODE_LZ77_TANS4;
                    *out_flags = lit_flag;
                }
            }
            free(tmp);
        }
    }

lz_done:
    k2b2_buf_free(&toks);
    k2b2_buf_free(&offs);
    k2b2_buf_free(&lits);
    k2b2_buf_free(&ovf);
    k2b2_buf_free(&xbits);
    free(head4);
    free(head6);
    free(chain);
    if (rc != KN_K2B2_OK) return rc;
    return (best_size <= out_cap) ? KN_K2B2_OK : KN_K2B2_ERR_SPACE;
}

/* --------------------------------------------------------------------------
 * Decoded block container (enables parallel Pass 1 tANS4 decode + Pass 2 stitch)
 * -------------------------------------------------------------------------- */
typedef struct k2b2_dec_blk {
    uint8_t  mode;
    uint8_t  flags;
    uint32_t raw_len;
    uint32_t comp_len;
    uint32_t crc32;
    size_t   in_off;
    size_t   out_off;
    /* Decoded LZ77 sub-streams (populated in parallel Pass 1) */
    uint32_t num_seqs;
    uint32_t lit_len;
    uint32_t ovf_len;
    uint32_t extra_len;
    uint32_t trail_ll;
    uint8_t *toks;
    uint8_t *offs;
    uint8_t *lits;
    uint8_t *ovf;
    const uint8_t *xbits;
    int      rc;
} k2b2_dec_blk_t;

static void k2b2_dec_blk_free(k2b2_dec_blk_t *d) {
    free(d->toks);
    free(d->offs);
    free(d->lits);
    free(d->ovf);
    d->toks = d->offs = d->lits = d->ovf = NULL;
}

static int k2b2_dec_blk_parse_streams(const uint8_t *in, k2b2_dec_blk_t *d) {
    if (d->mode == KN_K2B2_MODE_RAW) {
        if (d->comp_len != d->raw_len) return KN_K2B2_ERR_FORMAT;
        return KN_K2B2_OK;
    }
    if (d->mode == KN_K2B2_MODE_TANS4) {
        d->lits = d->raw_len ? (uint8_t *)malloc(d->raw_len) : NULL;
        if (d->raw_len && !d->lits) return KN_K2B2_ERR_MEM;
        size_t c = 0;
        int rc = k2b2_decode_substream(in, d->comp_len, &c, d->lits, d->raw_len);
        if (rc != KN_K2B2_OK || c != d->comp_len) return KN_K2B2_ERR_FORMAT;
        return KN_K2B2_OK;
    }
    if (d->mode != KN_K2B2_MODE_LZ77_TANS4) return KN_K2B2_ERR_FORMAT;
    if (d->comp_len < 20u) return KN_K2B2_ERR_FORMAT;

    d->num_seqs  = k2b2_get_u32(in + 0u);
    d->lit_len   = k2b2_get_u32(in + 4u);
    d->ovf_len   = k2b2_get_u32(in + 8u);
    d->extra_len = k2b2_get_u32(in + 12u);
    d->trail_ll  = k2b2_get_u32(in + 16u);
    if ((size_t)d->lit_len > d->raw_len || (size_t)d->trail_ll > (size_t)d->lit_len) {
        return KN_K2B2_ERR_FORMAT;
    }

    d->toks = d->num_seqs ? (uint8_t *)malloc(d->num_seqs) : NULL;
    d->offs = d->num_seqs ? (uint8_t *)malloc(d->num_seqs) : NULL;
    d->lits = d->lit_len  ? (uint8_t *)malloc(d->lit_len)  : NULL;
    d->ovf  = d->ovf_len  ? (uint8_t *)malloc(d->ovf_len)  : NULL;
    if ((d->num_seqs && (!d->toks || !d->offs)) ||
        (d->lit_len && !d->lits) ||
        (d->ovf_len && !d->ovf)) {
        return KN_K2B2_ERR_MEM;
    }

    size_t p = 20u, c = 0;
    int rc = k2b2_decode_substream(in + p, d->comp_len - p, &c, d->toks, d->num_seqs);
    if (rc != KN_K2B2_OK) return rc;
    p += c;
    rc = k2b2_decode_substream(in + p, d->comp_len - p, &c, d->offs, d->num_seqs);
    if (rc != KN_K2B2_OK) return rc;
    p += c;

    if (d->flags & (KN_K2B2_FLAG_CTX_LIT | KN_K2B2_FLAG_CTX8_LIT)) {
        int nctx = (d->flags & KN_K2B2_FLAG_CTX8_LIT) ? 8 : 4;
        size_t hdr_bytes = (size_t)nctx * 4u;
        if (p + hdr_bytes > d->comp_len) return KN_K2B2_ERR_FORMAT;
        uint32_t clen[8] = {0};
        size_t sum = 0;
        for (int k = 0; k < nctx; ++k) {
            clen[k] = k2b2_get_u32(in + p + (size_t)k * 4u);
            sum += clen[k];
        }
        if (sum != (size_t)d->lit_len) return KN_K2B2_ERR_FORMAT;
        p += hdr_bytes;
        uint8_t *cb[8] = {0};
        for (int k = 0; k < nctx; ++k) {
            cb[k] = clen[k] ? (uint8_t *)malloc(clen[k]) : NULL;
            if (clen[k] && !cb[k]) {
                for (int j = 0; j < k; ++j) free(cb[j]);
                return KN_K2B2_ERR_MEM;
            }
            rc = k2b2_decode_substream(in + p, d->comp_len - p, &c, cb[k], clen[k]);
            if (rc != KN_K2B2_OK) {
                for (int j = 0; j <= k; ++j) free(cb[j]);
                return rc;
            }
            p += c;
        }
        size_t cpos[8] = {0};
        uint8_t prev = 0;
        if (nctx == 8) {
            for (size_t i = 0; i < d->lit_len; ++i) {
                int b = k2b2_lit_ctx8(prev);
                if (cpos[b] >= clen[b]) {
                    for (int j = 0; j < 8; ++j) free(cb[j]);
                    return KN_K2B2_ERR_FORMAT;
                }
                uint8_t ch = cb[b][cpos[b]++];
                d->lits[i] = ch;
                prev = ch;
            }
        } else {
            for (size_t i = 0; i < d->lit_len; ++i) {
                int b = prev >> 6;
                if (cpos[b] >= clen[b]) {
                    for (int j = 0; j < 4; ++j) free(cb[j]);
                    return KN_K2B2_ERR_FORMAT;
                }
                uint8_t ch = cb[b][cpos[b]++];
                d->lits[i] = ch;
                prev = ch;
            }
        }
        for (int j = 0; j < nctx; ++j) free(cb[j]);
    } else {
        rc = k2b2_decode_substream(in + p, d->comp_len - p, &c, d->lits, d->lit_len);
        if (rc != KN_K2B2_OK) return rc;
        p += c;
    }

    rc = k2b2_decode_substream(in + p, d->comp_len - p, &c, d->ovf, d->ovf_len);
    if (rc != KN_K2B2_OK) return rc;
    p += c;
    if (p + (size_t)d->extra_len != d->comp_len) return KN_K2B2_ERR_FORMAT;
    d->xbits = in + p;
    return KN_K2B2_OK;
}

static inline void k2b2_copy_fast(uint8_t *dst, const uint8_t *src, size_t n) {
    if (n <= 8u) {
        if (n == 0u) return;
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
        return;
    }
    if (n <= 16u) {
        uint64_t a, b;
        memcpy(&a, src, 8u);
        memcpy(&b, src + n - 8u, 8u);
        memcpy(dst, &a, 8u);
        memcpy(dst + n - 8u, &b, 8u);
        return;
    }
    memcpy(dst, src, n);
}

static int k2b2_dec_blk_stitch(
    const k2b2_dec_blk_t *d,
    const uint8_t *in_blk,
    uint8_t *full,
    size_t win_start
) {
    size_t blk_start = d->out_off;
    size_t blk_len = d->raw_len;
    if (d->mode == KN_K2B2_MODE_RAW) {
        if (blk_len > 0) memcpy(full + blk_start, in_blk, blk_len);
        return KN_K2B2_OK;
    }
    if (d->mode == KN_K2B2_MODE_TANS4) {
        if (blk_len > 0) memcpy(full + blk_start, d->lits, blk_len);
        return KN_K2B2_OK;
    }
    const uint8_t *xbits = d->xbits;
    const uint8_t *toks = d->toks;
    const uint8_t *offs = d->offs;
    const uint8_t *lits = d->lits;
    const uint8_t *ovf = d->ovf;
    size_t xptr = 0, extra_len = d->extra_len;
    size_t lit_len = d->lit_len, ovf_len = d->ovf_len;
    uint64_t xbuf = 0;
    int xcnt = 0;
    size_t lit_pos = 0, ovf_pos = 0, out_pos = blk_start, blk_end = blk_start + blk_len;
    uint32_t rep0 = 1u, rep1 = 4u, rep2 = 8u;
    uint32_t num_seqs = d->num_seqs;

    for (uint32_t s = 0; s < num_seqs; ++s) {
        uint8_t tok = toks[s];
        size_t ll = (size_t)(tok >> 4);
        size_t ml = (size_t)(tok & 0x0Fu);
        if (__builtin_expect(ll == 15u, 0)) {
            size_t cn = 0;
            uint32_t ex = k2b2_read_varint(ovf + ovf_pos, ovf_len - ovf_pos, &cn);
            if (__builtin_expect(cn == 0, 0)) return KN_K2B2_ERR_FORMAT;
            ovf_pos += cn;
            ll += ex;
        }
        ml += 4u;
        if (__builtin_expect(ml == 19u, 0)) {
            size_t cn = 0;
            uint32_t ex = k2b2_read_varint(ovf + ovf_pos, ovf_len - ovf_pos, &cn);
            if (__builtin_expect(cn == 0, 0)) return KN_K2B2_ERR_FORMAT;
            ovf_pos += cn;
            ml += ex;
        }
        if (__builtin_expect(lit_pos + ll > lit_len || out_pos + ll > blk_end, 0)) {
            return KN_K2B2_ERR_FORMAT;
        }
        if (ll > 0) {
            if (ll <= 16u && out_pos + 16u <= blk_end && lit_pos + 16u <= lit_len) {
                uint64_t a, b;
                memcpy(&a, lits + lit_pos, 8u);
                memcpy(&b, lits + lit_pos + 8u, 8u);
                memcpy(full + out_pos, &a, 8u);
                memcpy(full + out_pos + 8u, &b, 8u);
            } else {
                k2b2_copy_fast(full + out_pos, lits + lit_pos, ll);
            }
            lit_pos += ll;
            out_pos += ll;
        }

        uint8_t oc = offs[s];
        size_t dist;
        if (oc < 3u) {
            if (oc == 0u) {
                dist = rep0;
            } else if (oc == 1u) {
                dist = rep1; rep1 = rep0; rep0 = (uint32_t)dist;
            } else {
                dist = rep2; rep2 = rep1; rep1 = rep0; rep0 = (uint32_t)dist;
            }
        } else {
            int nb = (int)oc - 3;
            if (__builtin_expect(nb > 28, 0)) return KN_K2B2_ERR_FORMAT;
            if (xcnt < nb && xptr + 8u <= extra_len) {
                /* Bulk refill from extra bits stream */
                uint64_t w;
                memcpy(&w, xbits + xptr, 8u);
                int take = (64 - xcnt) >> 3;
                xbuf |= w << xcnt;
                xptr += (size_t)take;
                xcnt += take * 8;
            } else {
                while (xcnt < nb && xptr < extra_len) {
                    xbuf |= (uint64_t)xbits[xptr++] << xcnt;
                    xcnt += 8;
                }
            }
            if (__builtin_expect(xcnt < nb, 0)) return KN_K2B2_ERR_FORMAT;
            uint32_t ex = (nb == 0) ? 0u : (uint32_t)(xbuf & (((uint64_t)1u << nb) - 1u));
            xbuf >>= nb;
            xcnt -= nb;
            dist = ((size_t)1u << nb) + (size_t)ex;
            rep2 = rep1;
            rep1 = rep0;
            rep0 = (uint32_t)dist;
        }
        if (__builtin_expect(dist == 0 || out_pos < win_start + dist || out_pos + ml > blk_end, 0)) {
            return KN_K2B2_ERR_FORMAT;
        }
        const uint8_t *m = full + out_pos - dist;
        if (dist >= ml) {
            if (ml <= 16u && out_pos + 16u <= blk_end) {
                uint64_t a, b;
                memcpy(&a, m, 8u);
                memcpy(&b, m + 8u, 8u);
                memcpy(full + out_pos, &a, 8u);
                memcpy(full + out_pos + 8u, &b, 8u);
            } else if (ml <= 32u && out_pos + 32u <= blk_end) {
                uint64_t a, b, c, e;
                memcpy(&a, m, 8u); memcpy(&b, m + 8u, 8u);
                memcpy(&c, m + 16u, 8u); memcpy(&e, m + 24u, 8u);
                memcpy(full + out_pos, &a, 8u); memcpy(full + out_pos + 8u, &b, 8u);
                memcpy(full + out_pos + 16u, &c, 8u); memcpy(full + out_pos + 24u, &e, 8u);
            } else {
                memcpy(full + out_pos, m, ml);
            }
        } else if (dist >= 8u) {
            size_t k = 0;
            while (k + 8u <= ml) {
                memcpy(full + out_pos + k, m + k, 8u);
                k += 8u;
            }
            while (k < ml) { full[out_pos + k] = m[k]; k++; }
        } else {
            for (size_t k = 0; k < ml; ++k) full[out_pos + k] = m[k];
        }
        out_pos += ml;
    }

    if (lit_pos + d->trail_ll != lit_len || out_pos + d->trail_ll != blk_end || ovf_pos != ovf_len) {
        return KN_K2B2_ERR_FORMAT;
    }
    if (d->trail_ll > 0) memcpy(full + out_pos, lits + lit_pos, d->trail_ll);
    return KN_K2B2_OK;
}

/* --------------------------------------------------------------------------
 * Public Single-Blob API ("K2B2")
 * -------------------------------------------------------------------------- */
void kn_k2b2_default_options(kn_k2b2_options_t *opts) {
    if (!opts) return;
    opts->level = 9;
    opts->long_log = 27;
    opts->threads = 1;
    opts->block_size = 4u * 1024u * 1024u;
    opts->indep_blocks = 0;
}

bool kn_k2b2_is_compressed(const uint8_t *buf, size_t len) {
    return buf && len >= KN_K2B2_HDR_SIZE &&
           buf[0] == KN_K2B2_MAGIC0 && buf[1] == KN_K2B2_MAGIC1 &&
           buf[2] == KN_K2B2_MAGIC2 && buf[3] == KN_K2B2_MAGIC3;
}

bool kn_k2b2_is_stream(const uint8_t *buf, size_t len) {
    return buf && len >= KN_K2S2_HDR_SIZE &&
           buf[0] == KN_K2S2_MAGIC0 && buf[1] == KN_K2S2_MAGIC1 &&
           buf[2] == KN_K2S2_MAGIC2 && buf[3] == KN_K2S2_MAGIC3;
}

int kn_k2b2_peek_raw_len(const uint8_t *buf, size_t len, size_t *out_raw_len) {
    if (!buf || !out_raw_len) return KN_K2B2_ERR_ARG;
    if (kn_k2b2_is_compressed(buf, len)) {
        *out_raw_len = (size_t)k2b2_get_u32(buf + 8u);
        return KN_K2B2_OK;
    }
    if (kn_k2b2_is_stream(buf, len)) {
        *out_raw_len = (size_t)k2b2_get_u64(buf + 8u);
        return KN_K2B2_OK;
    }
    return KN_K2B2_ERR_FORMAT;
}

size_t kn_k2b2_max_encoded(size_t raw_len) {
    return KN_K2B2_HDR_SIZE + raw_len;
}

int kn_k2b2_compress_ex(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len,
    const kn_k2b2_options_t *opts
) {
    if ((!in && in_len > 0) || !out || !out_len || in_len > 0xFFFFFFFFu) return KN_K2B2_ERR_ARG;
    if (out_cap < KN_K2B2_HDR_SIZE) return KN_K2B2_ERR_SPACE;

    uint32_t crc = kn_k2b2_crc32(0, in, in_len);
    uint8_t mode = KN_K2B2_MODE_RAW;
    uint8_t flags = 0;
    size_t comp_len = 0;

    int rc = k2b2_compress_block_impl(
        in, 0, 0, in_len, NULL, opts,
        out + KN_K2B2_HDR_SIZE, out_cap - KN_K2B2_HDR_SIZE,
        &comp_len, &mode, &flags
    );
    if (rc != KN_K2B2_OK) return rc;

    out[0] = (uint8_t)KN_K2B2_MAGIC0;
    out[1] = (uint8_t)KN_K2B2_MAGIC1;
    out[2] = (uint8_t)KN_K2B2_MAGIC2;
    out[3] = (uint8_t)KN_K2B2_MAGIC3;
    out[4] = 1u;
    out[5] = mode;
    k2b2_put_u16(out + 6u, (uint16_t)flags);
    k2b2_put_u32(out + 8u, (uint32_t)in_len);
    k2b2_put_u32(out + 12u, (uint32_t)comp_len);
    k2b2_put_u32(out + 16u, crc);
    k2b2_put_u32(out + 20u, 0u);
    *out_len = KN_K2B2_HDR_SIZE + comp_len;
    return KN_K2B2_OK;
}

int kn_k2b2_compress(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
) {
    kn_k2b2_options_t opts;
    kn_k2b2_default_options(&opts);
    opts.long_log = 0;
    return kn_k2b2_compress_ex(in, in_len, out, out_cap, out_len, &opts);
}

int kn_k2b2_decompress(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
) {
    if (!in || (!out && out_cap > 0) || !out_len) return KN_K2B2_ERR_ARG;
    if (!kn_k2b2_is_compressed(in, in_len)) return KN_K2B2_ERR_FORMAT;
    if (in[4] != 1u) return KN_K2B2_ERR_FORMAT;
    uint32_t raw_len = k2b2_get_u32(in + 8u);
    uint32_t comp_len = k2b2_get_u32(in + 12u);
    uint32_t want_crc = k2b2_get_u32(in + 16u);
    if (KN_K2B2_HDR_SIZE + (size_t)comp_len != in_len) return KN_K2B2_ERR_FORMAT;
    if ((size_t)raw_len > out_cap) return KN_K2B2_ERR_SPACE;

    k2b2_dec_blk_t d;
    memset(&d, 0, sizeof(d));
    d.mode = in[5];
    d.flags = (uint8_t)(k2b2_get_u16(in + 6u) & 0xFFu);
    d.raw_len = raw_len;
    d.comp_len = comp_len;
    int rc = k2b2_dec_blk_parse_streams(in + KN_K2B2_HDR_SIZE, &d);
    if (rc == KN_K2B2_OK) rc = k2b2_dec_blk_stitch(&d, in + KN_K2B2_HDR_SIZE, out, 0);
    k2b2_dec_blk_free(&d);
    if (rc != KN_K2B2_OK) return rc;
    if (kn_k2b2_crc32(0, out, (size_t)raw_len) != want_crc) return KN_K2B2_ERR_CRC;
    *out_len = (size_t)raw_len;
    return KN_K2B2_OK;
}

/* --------------------------------------------------------------------------
 * Framed Multi-Block Long-Range Stream API ("K2S2")
 *   Encode: single-pass shared 2-way LRM + parallel pthread block workers
 *   Decode: parallel Pass 1 tANS4 decode + sequential stitch + parallel CRC
 * -------------------------------------------------------------------------- */
typedef struct k2s2_blk_result {
    uint8_t *data;
    size_t   comp_len;
    uint32_t raw_len;
    uint32_t crc32;
    uint8_t  mode;
    uint8_t  flags;
    int      rc;
} k2s2_blk_result_t;

typedef struct k2s2_job_ctx {
    const uint8_t          *in;
    size_t                  in_len;
    size_t                  block_size;
    uint32_t                num_blocks;
    size_t                  win_size;
    const k2b2_lrm_index_t *lrm;
    kn_k2b2_options_t       opts;
    k2s2_blk_result_t      *results;
    uint32_t                next_blk;
#if KN_K2B2_HAS_PTHREAD
    pthread_mutex_t         mu;
#endif
} k2s2_job_ctx_t;

static void k2s2_run_one_block(k2s2_job_ctx_t *ctx, uint32_t b) {
    size_t blk_start = (size_t)b * ctx->block_size;
    size_t blk_len = ctx->block_size;
    if (blk_start + blk_len > ctx->in_len) blk_len = ctx->in_len - blk_start;
    size_t win_start = ctx->opts.indep_blocks
        ? blk_start
        : ((ctx->win_size > 0 && blk_start > ctx->win_size) ? (blk_start - ctx->win_size) : 0u);

    k2s2_blk_result_t *r = &ctx->results[b];
    r->raw_len = (uint32_t)blk_len;
    r->crc32 = kn_k2b2_crc32(0, ctx->in + blk_start, blk_len);
    r->data = (uint8_t *)malloc(blk_len + 1024u);
    if (!r->data) { r->rc = KN_K2B2_ERR_MEM; return; }

    r->rc = k2b2_compress_block_impl(
        ctx->in, win_start, blk_start, blk_len,
        ctx->opts.indep_blocks ? NULL : ctx->lrm, &ctx->opts,
        r->data, blk_len + 1024u, &r->comp_len, &r->mode, &r->flags
    );
}

#if KN_K2B2_HAS_PTHREAD
static void *k2s2_enc_worker(void *arg) {
    k2s2_job_ctx_t *ctx = (k2s2_job_ctx_t *)arg;
    for (;;) {
        pthread_mutex_lock(&ctx->mu);
        uint32_t b = ctx->next_blk++;
        pthread_mutex_unlock(&ctx->mu);
        if (b >= ctx->num_blocks) break;
        k2s2_run_one_block(ctx, b);
    }
    return NULL;
}
#endif

int kn_k2b2_compress_buffer_stream(
    const uint8_t *in,
    size_t in_len,
    uint8_t **out_buf,
    size_t *out_len,
    const kn_k2b2_options_t *opts_in
) {
    if ((!in && in_len > 0) || !out_buf || !out_len) return KN_K2B2_ERR_ARG;
    kn_k2b2_options_t opts;
    if (opts_in) opts = *opts_in;
    else kn_k2b2_default_options(&opts);
    if (opts.block_size < 65536u) opts.block_size = 4u * 1024u * 1024u;
    if (opts.threads < 1) opts.threads = 1;
    if (opts.threads > KN_K2B2_MAX_THREADS) opts.threads = KN_K2B2_MAX_THREADS;
    if (opts.long_log != 0 && (opts.long_log < 20 || opts.long_log > 27)) opts.long_log = 27;

    uint32_t num_blocks = (in_len == 0)
        ? 0u
        : (uint32_t)((in_len + opts.block_size - 1u) / opts.block_size);

    k2s2_blk_result_t *results = num_blocks
        ? (k2s2_blk_result_t *)calloc(num_blocks, sizeof(k2s2_blk_result_t))
        : NULL;
    if (num_blocks && !results) return KN_K2B2_ERR_MEM;

    /* Build shared read-only 4-way LRM ONCE over the entire input buffer (unless indep). */
    k2b2_lrm_index_t lrm = {0};
    const k2b2_lrm_index_t *lrm_ptr = NULL;
    if (!opts.indep_blocks && opts.long_log > 0 && in_len >= K2B2_LRM_LEN && in_len <= 0xFFFFFFFFu) {
        uint32_t bits = 21u; /* 2M buckets * 16 B (32 MiB) */
        if (in_len < (8u << 20)) bits = 17u;
        else if (in_len < (32u << 20)) bits = 19u;
        if (k2b2_lrm_init(&lrm, bits) == KN_K2B2_OK) {
            k2b2_lrm_build_par(&lrm, in, in_len, opts.threads);
            lrm_ptr = &lrm;
        }
    }

    k2s2_job_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.in = in;
    ctx.in_len = in_len;
    ctx.block_size = opts.block_size;
    ctx.num_blocks = num_blocks;
    ctx.win_size = (opts.long_log > 0) ? ((size_t)1u << opts.long_log) : 0u;
    ctx.lrm = lrm_ptr;
    ctx.opts = opts;
    ctx.results = results;

#if KN_K2B2_HAS_PTHREAD
    int nthreads = (opts.threads > 1 && num_blocks > 1) ? opts.threads : 1;
    if ((uint32_t)nthreads > num_blocks && num_blocks > 0) nthreads = (int)num_blocks;
    if (nthreads > 1) {
        pthread_mutex_init(&ctx.mu, NULL);
        pthread_t th[KN_K2B2_MAX_THREADS];
        for (int t = 0; t < nthreads; ++t) pthread_create(&th[t], NULL, k2s2_enc_worker, &ctx);
        for (int t = 0; t < nthreads; ++t) pthread_join(th[t], NULL);
        pthread_mutex_destroy(&ctx.mu);
    } else
#endif
    {
        for (uint32_t b = 0; b < num_blocks; ++b) k2s2_run_one_block(&ctx, b);
    }

    k2b2_lrm_free(&lrm);

    /* Combine per-block CRCs in O(num_blocks * log(block_size)) without re-scanning input. */
    uint32_t full_crc = 0;
    size_t total = KN_K2S2_HDR_SIZE;
    int rc = KN_K2B2_OK;
    for (uint32_t b = 0; b < num_blocks; ++b) {
        if (results[b].rc != KN_K2B2_OK) { rc = results[b].rc; break; }
        full_crc = (b == 0) ? results[b].crc32
                            : k2b2_crc32_combine(full_crc, results[b].crc32, results[b].raw_len);
        total += KN_K2S2_BLK_HDR + results[b].comp_len;
    }

    uint8_t *out = NULL;
    if (rc == KN_K2B2_OK) {
        out = (uint8_t *)malloc(total);
        if (!out) rc = KN_K2B2_ERR_MEM;
    }
    if (rc == KN_K2B2_OK) {
        out[0] = (uint8_t)KN_K2S2_MAGIC0;
        out[1] = (uint8_t)KN_K2S2_MAGIC1;
        out[2] = (uint8_t)KN_K2S2_MAGIC2;
        out[3] = (uint8_t)KN_K2S2_MAGIC3;
        out[4] = 1u;
        out[5] = (uint8_t)opts.long_log;
        k2b2_put_u16(out + 6u, opts.indep_blocks ? (uint16_t)KN_K2S2_FLAG_INDEP : 0u);
        k2b2_put_u64(out + 8u, (uint64_t)in_len);
        k2b2_put_u32(out + 16u, opts.block_size);
        k2b2_put_u32(out + 20u, num_blocks);
        k2b2_put_u32(out + 24u, full_crc);
        k2b2_put_u32(out + 28u, 0u);
        size_t pos = KN_K2S2_HDR_SIZE;
        for (uint32_t b = 0; b < num_blocks; ++b) {
            out[pos + 0u] = results[b].mode;
            out[pos + 1u] = results[b].flags;
            k2b2_put_u16(out + pos + 2u, 0u);
            k2b2_put_u32(out + pos + 4u, results[b].raw_len);
            k2b2_put_u32(out + pos + 8u, (uint32_t)results[b].comp_len);
            k2b2_put_u32(out + pos + 12u, results[b].crc32);
            pos += KN_K2S2_BLK_HDR;
            if (results[b].comp_len > 0) {
                memcpy(out + pos, results[b].data, results[b].comp_len);
                pos += results[b].comp_len;
            }
        }
        *out_buf = out;
        *out_len = pos;
    }

    for (uint32_t b = 0; b < num_blocks; ++b) free(results[b].data);
    free(results);
    return rc;
}

typedef struct k2s2_dec_ctx {
    const uint8_t  *in;
    uint8_t        *out;
    k2b2_dec_blk_t *blks;
    uint32_t        num_blocks;
    uint32_t        next_blk;
    int             phase; /* 1 = tANS4 parse, 3 = CRC32 verify */
#if KN_K2B2_HAS_PTHREAD
    pthread_mutex_t mu;
#endif
} k2s2_dec_ctx_t;

#if KN_K2B2_HAS_PTHREAD
static void *k2s2_dec_worker(void *arg) {
    k2s2_dec_ctx_t *ctx = (k2s2_dec_ctx_t *)arg;
    for (;;) {
        pthread_mutex_lock(&ctx->mu);
        uint32_t b = ctx->next_blk++;
        pthread_mutex_unlock(&ctx->mu);
        if (b >= ctx->num_blocks) break;
        k2b2_dec_blk_t *d = &ctx->blks[b];
        if (ctx->phase == 4) {
            /* Fully independent block: parse + stitch + CRC32 in parallel! */
            int rc = k2b2_dec_blk_parse_streams(ctx->in + d->in_off, d);
            if (rc == KN_K2B2_OK) rc = k2b2_dec_blk_stitch(d, ctx->in + d->in_off, ctx->out, d->out_off);
            if (rc == KN_K2B2_OK) {
                uint32_t got = kn_k2b2_crc32(0, ctx->out + d->out_off, d->raw_len);
                rc = (got == d->crc32) ? KN_K2B2_OK : KN_K2B2_ERR_CRC;
            }
            k2b2_dec_blk_free(d);
            d->rc = rc;
        } else if (ctx->phase == 1) {
            d->rc = k2b2_dec_blk_parse_streams(ctx->in + d->in_off, d);
        } else {
            uint32_t got = kn_k2b2_crc32(0, ctx->out + d->out_off, d->raw_len);
            d->rc = (got == d->crc32) ? KN_K2B2_OK : KN_K2B2_ERR_CRC;
        }
    }
    return NULL;
}
#endif

int kn_k2b2_decompress_buffer_stream(
    const uint8_t *in,
    size_t in_len,
    uint8_t **out_buf,
    size_t *out_len,
    int threads
) {
    if (!in || !out_buf || !out_len) return KN_K2B2_ERR_ARG;
    if (!kn_k2b2_is_stream(in, in_len)) return KN_K2B2_ERR_FORMAT;
    if (in[4] != 1u) return KN_K2B2_ERR_FORMAT;
    uint8_t long_log = in[5];
    uint16_t sflags = k2b2_get_u16(in + 6u);
    uint64_t raw_total = k2b2_get_u64(in + 8u);
    uint32_t num_blocks = k2b2_get_u32(in + 20u);
    uint32_t want_crc = k2b2_get_u32(in + 24u);
    if (long_log != 0 && (long_log < 20 || long_log > 27)) return KN_K2B2_ERR_FORMAT;
    if (raw_total > (uint64_t)SIZE_MAX) return KN_K2B2_ERR_SPACE;
    if (threads < 1) threads = 1;
    if (threads > KN_K2B2_MAX_THREADS) threads = KN_K2B2_MAX_THREADS;

    k2b2_dec_blk_t *blks = num_blocks
        ? (k2b2_dec_blk_t *)calloc(num_blocks, sizeof(k2b2_dec_blk_t))
        : NULL;
    if (num_blocks && !blks) return KN_K2B2_ERR_MEM;

    size_t ipos = KN_K2S2_HDR_SIZE, opos = 0;
    for (uint32_t b = 0; b < num_blocks; ++b) {
        if (ipos + KN_K2S2_BLK_HDR > in_len) { free(blks); return KN_K2B2_ERR_FORMAT; }
        blks[b].mode = in[ipos + 0u];
        blks[b].flags = in[ipos + 1u];
        blks[b].raw_len = k2b2_get_u32(in + ipos + 4u);
        blks[b].comp_len = k2b2_get_u32(in + ipos + 8u);
        blks[b].crc32 = k2b2_get_u32(in + ipos + 12u);
        ipos += KN_K2S2_BLK_HDR;
        if (ipos + (size_t)blks[b].comp_len > in_len ||
            opos + (size_t)blks[b].raw_len > (size_t)raw_total) {
            free(blks);
            return KN_K2B2_ERR_FORMAT;
        }
        blks[b].in_off = ipos;
        blks[b].out_off = opos;
        ipos += (size_t)blks[b].comp_len;
        opos += (size_t)blks[b].raw_len;
    }
    if (ipos != in_len || opos != (size_t)raw_total) { free(blks); return KN_K2B2_ERR_FORMAT; }

    uint8_t *out = raw_total ? (uint8_t *)malloc((size_t)raw_total) : (uint8_t *)malloc(1);
    if (!out) { free(blks); return KN_K2B2_ERR_MEM; }

    int nthreads = (threads > 1 && num_blocks > 1) ? threads : 1;
    if ((uint32_t)nthreads > num_blocks && num_blocks > 0) nthreads = (int)num_blocks;

    k2s2_dec_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.in = in;
    ctx.out = out;
    ctx.blks = blks;
    ctx.num_blocks = num_blocks;

    int rc = KN_K2B2_OK;
    if ((sflags & KN_K2S2_FLAG_INDEP) && num_blocks > 0) {
        /* Independent blocks: run Pass 1 + Pass 2 + Pass 3 per block in parallel! */
        ctx.phase = 4;
        ctx.next_blk = 0;
#if KN_K2B2_HAS_PTHREAD
        if (nthreads > 1) {
            pthread_mutex_init(&ctx.mu, NULL);
            pthread_t th[KN_K2B2_MAX_THREADS];
            for (int t = 0; t < nthreads; ++t) pthread_create(&th[t], NULL, k2s2_dec_worker, &ctx);
            for (int t = 0; t < nthreads; ++t) pthread_join(th[t], NULL);
            pthread_mutex_destroy(&ctx.mu);
        } else
#endif
        {
            for (uint32_t b = 0; b < num_blocks; ++b) {
                k2b2_dec_blk_t *d = &blks[b];
                int brc = k2b2_dec_blk_parse_streams(in + d->in_off, d);
                if (brc == KN_K2B2_OK) brc = k2b2_dec_blk_stitch(d, in + d->in_off, out, d->out_off);
                if (brc == KN_K2B2_OK && kn_k2b2_crc32(0, out + d->out_off, d->raw_len) != d->crc32) {
                    brc = KN_K2B2_ERR_CRC;
                }
                k2b2_dec_blk_free(d);
                d->rc = brc;
            }
        }
        uint32_t combined = 0;
        for (uint32_t b = 0; b < num_blocks; ++b) {
            if (blks[b].rc != KN_K2B2_OK) { rc = blks[b].rc; break; }
            combined = (b == 0) ? blks[b].crc32
                                : k2b2_crc32_combine(combined, blks[b].crc32, blks[b].raw_len);
        }
        if (rc == KN_K2B2_OK && combined != want_crc) rc = KN_K2B2_ERR_CRC;
        free(blks);
        if (rc != KN_K2B2_OK) { free(out); return rc; }
        *out_buf = out;
        *out_len = (size_t)raw_total;
        return KN_K2B2_OK;
    }

    /* Dependent cross-block long-range mode: parallel Pass 1, seq Pass 2, parallel Pass 3. */
    ctx.phase = 1;
    ctx.next_blk = 0;
#if KN_K2B2_HAS_PTHREAD
    if (nthreads > 1) {
        pthread_mutex_init(&ctx.mu, NULL);
        pthread_t th[KN_K2B2_MAX_THREADS];
        for (int t = 0; t < nthreads; ++t) pthread_create(&th[t], NULL, k2s2_dec_worker, &ctx);
        for (int t = 0; t < nthreads; ++t) pthread_join(th[t], NULL);
        pthread_mutex_destroy(&ctx.mu);
    } else
#endif
    {
        for (uint32_t b = 0; b < num_blocks; ++b) {
            blks[b].rc = k2b2_dec_blk_parse_streams(in + blks[b].in_off, &blks[b]);
        }
    }

    for (uint32_t b = 0; b < num_blocks; ++b) {
        if (blks[b].rc != KN_K2B2_OK) { rc = blks[b].rc; break; }
    }

    /* Pass 2: fast sequential LZ77 memcpy stitch (full 128 MiB history). */
    size_t win_size = long_log ? ((size_t)1u << long_log) : 0u;
    if (rc == KN_K2B2_OK) {
        for (uint32_t b = 0; b < num_blocks; ++b) {
            size_t ws = (win_size > 0 && blks[b].out_off > win_size)
                ? (blks[b].out_off - win_size) : 0u;
            rc = k2b2_dec_blk_stitch(&blks[b], in + blks[b].in_off, out, ws);
            if (rc != KN_K2B2_OK) break;
        }
    }

    /* Pass 3: parallel per-block CRC-32 verify + GF(2) combine. */
    if (rc == KN_K2B2_OK && num_blocks > 0) {
        ctx.phase = 3;
        ctx.next_blk = 0;
#if KN_K2B2_HAS_PTHREAD
        if (nthreads > 1) {
            pthread_mutex_init(&ctx.mu, NULL);
            pthread_t th[KN_K2B2_MAX_THREADS];
            for (int t = 0; t < nthreads; ++t) pthread_create(&th[t], NULL, k2s2_dec_worker, &ctx);
            for (int t = 0; t < nthreads; ++t) pthread_join(th[t], NULL);
            pthread_mutex_destroy(&ctx.mu);
        } else
#endif
        {
            for (uint32_t b = 0; b < num_blocks; ++b) {
                uint32_t got = kn_k2b2_crc32(0, out + blks[b].out_off, blks[b].raw_len);
                blks[b].rc = (got == blks[b].crc32) ? KN_K2B2_OK : KN_K2B2_ERR_CRC;
            }
        }
        uint32_t combined = 0;
        for (uint32_t b = 0; b < num_blocks; ++b) {
            if (blks[b].rc != KN_K2B2_OK) { rc = blks[b].rc; break; }
            combined = (b == 0) ? blks[b].crc32
                                : k2b2_crc32_combine(combined, blks[b].crc32, blks[b].raw_len);
        }
        if (rc == KN_K2B2_OK && combined != want_crc) rc = KN_K2B2_ERR_CRC;
    }

    for (uint32_t b = 0; b < num_blocks; ++b) k2b2_dec_blk_free(&blks[b]);
    free(blks);
    if (rc != KN_K2B2_OK) { free(out); return rc; }
    *out_buf = out;
    *out_len = (size_t)raw_total;
    return KN_K2B2_OK;
}

/* --------------------------------------------------------------------------
 * File I/O helpers (CLI & cold archive integration)
 * -------------------------------------------------------------------------- */
static int k2b2_read_all_file(const char *path, uint8_t **out_buf, size_t *out_len) {
    FILE *fp = (strcmp(path, "-") == 0) ? stdin : fopen(path, "rb");
    if (!fp) return KN_K2B2_ERR_IO;
    size_t cap = 65536u, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) { if (fp != stdin) fclose(fp); return KN_K2B2_ERR_MEM; }
    for (;;) {
        if (len == cap) {
            size_t ncap = cap * 2u;
            uint8_t *nb = (uint8_t *)realloc(buf, ncap);
            if (!nb) { free(buf); if (fp != stdin) fclose(fp); return KN_K2B2_ERR_MEM; }
            buf = nb;
            cap = ncap;
        }
        size_t got = fread(buf + len, 1, cap - len, fp);
        len += got;
        if (got == 0) {
            if (ferror(fp)) { free(buf); if (fp != stdin) fclose(fp); return KN_K2B2_ERR_IO; }
            break;
        }
    }
    if (fp != stdin) fclose(fp);
    *out_buf = buf;
    *out_len = len;
    return KN_K2B2_OK;
}

static int k2b2_write_all_file(const char *path, const uint8_t *buf, size_t len) {
    FILE *fp = (strcmp(path, "-") == 0) ? stdout : fopen(path, "wb");
    if (!fp) return KN_K2B2_ERR_IO;
    size_t wrote = len ? fwrite(buf, 1, len, fp) : 0;
    int err = (wrote != len) || (fp != stdout && fclose(fp) != 0);
    if (err && fp == stdout) fflush(stdout);
    return err ? KN_K2B2_ERR_IO : KN_K2B2_OK;
}

int kn_k2b2_compress_file(
    const char *in_path,
    const char *out_path,
    const kn_k2b2_options_t *opts,
    uint64_t *out_raw_bytes,
    uint64_t *out_comp_bytes,
    uint32_t *out_crc32
) {
    if (!in_path || !out_path) return KN_K2B2_ERR_ARG;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    int rc = k2b2_read_all_file(in_path, &raw, &raw_len);
    if (rc != KN_K2B2_OK) return rc;
    uint8_t *comp = NULL;
    size_t comp_len = 0;
    rc = kn_k2b2_compress_buffer_stream(raw, raw_len, &comp, &comp_len, opts);
    if (rc == KN_K2B2_OK) rc = k2b2_write_all_file(out_path, comp, comp_len);
    if (rc == KN_K2B2_OK) {
        if (out_raw_bytes) *out_raw_bytes = (uint64_t)raw_len;
        if (out_comp_bytes) *out_comp_bytes = (uint64_t)comp_len;
        if (out_crc32) *out_crc32 = kn_k2b2_crc32(0, raw, raw_len);
    }
    free(comp);
    free(raw);
    return rc;
}

int kn_k2b2_decompress_file(
    const char *in_path,
    const char *out_path,
    int threads,
    uint64_t *out_raw_bytes,
    uint32_t *out_crc32
) {
    if (!in_path || !out_path) return KN_K2B2_ERR_ARG;
    uint8_t *comp = NULL;
    size_t comp_len = 0;
    int rc = k2b2_read_all_file(in_path, &comp, &comp_len);
    if (rc != KN_K2B2_OK) return rc;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (kn_k2b2_is_stream(comp, comp_len)) {
        rc = kn_k2b2_decompress_buffer_stream(comp, comp_len, &raw, &raw_len, threads);
    } else if (kn_k2b2_is_compressed(comp, comp_len)) {
        size_t want = 0;
        rc = kn_k2b2_peek_raw_len(comp, comp_len, &want);
        if (rc == KN_K2B2_OK) {
            raw = want ? (uint8_t *)malloc(want) : (uint8_t *)malloc(1);
            if (!raw) rc = KN_K2B2_ERR_MEM;
            else rc = kn_k2b2_decompress(comp, comp_len, raw, want, &raw_len);
        }
    } else {
        rc = KN_K2B2_ERR_FORMAT;
    }
    if (rc == KN_K2B2_OK) rc = k2b2_write_all_file(out_path, raw, raw_len);
    if (rc == KN_K2B2_OK) {
        if (out_raw_bytes) *out_raw_bytes = (uint64_t)raw_len;
        if (out_crc32) *out_crc32 = kn_k2b2_crc32(0, raw, raw_len);
    }
    free(raw);
    free(comp);
    return rc;
}
