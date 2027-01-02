/*
 * test_kn_k2b2.c: Exhaustive unit, ASM-vs-scalar parity, corruption, and
 * cross-file long-range dedup tests for the K2B2 codec.
 */

#include "kn_k2b2.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
extern size_t kn_k2b2_match_len_avx2(const uint8_t *a, const uint8_t *b, size_t max_len);
extern size_t kn_k2b2_match_len_back_avx2(const uint8_t *a, const uint8_t *b, size_t max_back);
extern size_t kn_k2b2_tans4_encode_bmi2(
    const kn_k2b2_tans_enc_table_t *tbl, const uint8_t *in, size_t in_len,
    uint8_t *out, size_t out_cap);
extern int kn_k2b2_tans4_decode_bmi2(
    const kn_k2b2_tans_dec_table_t *tbl, const uint8_t *in, size_t in_len,
    uint8_t *out, size_t out_len);
#define HAVE_ASM 1
#else
#define HAVE_ASM 0
#endif

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static uint32_t next_u32(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return (uint32_t)((x * 2685821657736338717ULL) >> 32);
}

static int g_fails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static void test_crc32(void) {
    const char *vec = "123456789";
    uint32_t s = kn_k2b2_crc32_scalar(0, (const uint8_t *)vec, 9);
    uint32_t a = kn_k2b2_crc32(0, (const uint8_t *)vec, 9);
    CHECK(s == 0xCBF43926u, "crc32 scalar check vector");
    CHECK(a == 0xCBF43926u, "crc32 asm check vector");

    uint8_t buf[4099];
    for (size_t i = 0; i < sizeof(buf); ++i) buf[i] = (uint8_t)(next_u32() & 0xFFu);
    for (size_t n = 0; n <= 128; ++n) {
        for (size_t off = 0; off < 4; ++off) {
            uint32_t r1 = kn_k2b2_crc32_scalar(0, buf + off, n);
            uint32_t r2 = kn_k2b2_crc32(0, buf + off, n);
            CHECK(r1 == r2, "crc32 parity small/unaligned");
        }
    }
    CHECK(kn_k2b2_crc32_scalar(0, buf, sizeof(buf)) == kn_k2b2_crc32(0, buf, sizeof(buf)),
          "crc32 parity full 4099");
    printf("PASS test_crc32 (check=0x%08x)\n", a);
}

static void test_match_len(void) {
    uint8_t a[512], b[512];
    for (size_t i = 0; i < sizeof(a); ++i) {
        a[i] = (uint8_t)(next_u32() & 0xFFu);
        b[i] = a[i];
    }
    for (size_t max_len = 0; max_len <= 140; ++max_len) {
        for (size_t pos = 0; pos <= max_len; pos += (pos < 40 ? 1 : 7)) {
            if (pos < sizeof(b)) b[pos] ^= 0x5Au;
            size_t r_s = kn_k2b2_match_len_scalar(a, b, max_len);
            size_t r_a = kn_k2b2_match_len(a, b, max_len);
            CHECK(r_s == pos && r_a == pos, "match_len fwd parity");
            if (pos < sizeof(b)) b[pos] ^= 0x5Au;
        }
        CHECK(kn_k2b2_match_len(a, b, max_len) == max_len, "match_len full eq");
    }
    /* Backward match parity */
    const uint8_t *pa = a + 300;
    const uint8_t *pb = b + 300;
    for (size_t max_b = 0; max_b <= 140; ++max_b) {
        for (size_t k = 0; k <= max_b; k += (k < 40 ? 1 : 7)) {
            if (k < 300) b[300 - 1 - k] ^= 0xA5u;
            size_t r_s = kn_k2b2_match_len_back_scalar(pa, pb, max_b);
            size_t r_a = kn_k2b2_match_len_back(pa, pb, max_b);
            CHECK(r_s == k && r_a == k, "match_len back parity");
            if (k < 300) b[300 - 1 - k] ^= 0xA5u;
        }
        CHECK(kn_k2b2_match_len_back(pa, pb, max_b) == max_b, "match_len back full eq");
    }
    printf("PASS test_match_len (backend=%s)\n", kn_k2b2_backend_name());
}

static void build_test_tans(
    const uint16_t freq[256],
    kn_k2b2_tans_enc_table_t *enc,
    kn_k2b2_tans_dec_table_t *dec
) {
    const uint32_t step = (KN_K2B2_TANS_SIZE >> 1) + (KN_K2B2_TANS_SIZE >> 3) + 3u;
    uint8_t spread[KN_K2B2_TANS_SIZE];
    uint32_t pos = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        for (uint16_t k = 0; k < freq[s]; ++k) {
            spread[pos] = (uint8_t)s;
            pos = (pos + step) & KN_K2B2_TANS_MASK;
        }
    }
    uint16_t sym_next[256], cum[256];
    uint32_t acc = 0;
    for (uint32_t s = 0; s < 256u; ++s) {
        cum[s] = (uint16_t)acc;
        sym_next[s] = freq[s];
        acc += freq[s];
        uint32_t f = freq[s];
        if (f == 0) {
            enc->sym_nb[s] = 0;
            enc->sym_start[s] = 0;
            enc->sym_delta[s] = 0xFFFFFFFFu;
        } else {
            uint32_t bsr = 31u - (uint32_t)__builtin_clz(f);
            uint32_t nb_max = KN_K2B2_TANS_LOG - bsr;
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
    memcpy(enc->freq, freq, sizeof(enc->freq));
    for (uint32_t p = 0; p < KN_K2B2_TANS_SIZE; ++p) {
        uint8_t s = spread[p];
        uint16_t sub = sym_next[s]++;
        enc->state_tbl[cum[s] + (sub - freq[s])] = (uint16_t)(KN_K2B2_TANS_SIZE + p);
        uint32_t bsr = 31u - (uint32_t)__builtin_clz((uint32_t)sub);
        uint32_t nb = KN_K2B2_TANS_LOG - bsr;
        dec->entry[p].sym = s;
        dec->entry[p].nb_bits = (uint8_t)nb;
        dec->entry[p].next_base = (uint16_t)(((uint32_t)sub << nb) - KN_K2B2_TANS_SIZE);
    }
}

static void test_tans4_parity(void) {
    uint16_t freq[256];
    memset(freq, 0, sizeof(freq));
    freq['a'] = 400; freq['b'] = 250; freq['c'] = 180; freq['d'] = 120;
    freq['e'] = 50;  freq['f'] = 20;  freq['g'] = 3;   freq['h'] = 1;
    static const uint8_t syms[8] = { 'a','b','c','d','e','f','g','h' };

    kn_k2b2_tans_enc_table_t enc;
    kn_k2b2_tans_dec_table_t dec;
    build_test_tans(freq, &enc, &dec);

    uint8_t in[2048], es[4096], ea[4096], ds[2048], da[2048], dsa[2048], das[2048];
    for (size_t i = 0; i < sizeof(in); ++i) {
        uint32_t r = next_u32() & 1023u;
        if (r < 400) in[i] = syms[0];
        else if (r < 650) in[i] = syms[1];
        else if (r < 830) in[i] = syms[2];
        else if (r < 950) in[i] = syms[3];
        else if (r < 1000) in[i] = syms[4];
        else if (r < 1020) in[i] = syms[5];
        else if (r < 1023) in[i] = syms[6];
        else in[i] = syms[7];
    }

    for (size_t n = 0; n <= 65; ++n) {
        size_t ns = kn_k2b2_tans4_encode_scalar(&enc, in, n, es, sizeof(es));
        size_t na = kn_k2b2_tans4_encode(&enc, in, n, ea, sizeof(ea));
        CHECK(ns > 0 && na > 0, "tans4 enc nonzero");
        CHECK(ns == na && memcmp(es, ea, ns) == 0, "tans4 enc scalar==asm");
        CHECK(kn_k2b2_tans4_decode_scalar(&dec, es, ns, ds, n) == 0, "tans4 dec scalar");
        CHECK(kn_k2b2_tans4_decode(&dec, ea, na, da, n) == 0, "tans4 dec asm");
        CHECK(kn_k2b2_tans4_decode(&dec, es, ns, dsa, n) == 0, "tans4 cross s->a");
        CHECK(kn_k2b2_tans4_decode_scalar(&dec, ea, na, das, n) == 0, "tans4 cross a->s");
        if (n > 0) {
            CHECK(memcmp(in, ds, n) == 0, "tans4 rt scalar");
            CHECK(memcmp(in, da, n) == 0, "tans4 rt asm");
            CHECK(memcmp(in, dsa, n) == 0, "tans4 rt s->a");
            CHECK(memcmp(in, das, n) == 0, "tans4 rt a->s");
        }
    }
    /* Single-symbol degenerate table (freq[42] == 1024) */
    memset(freq, 0, sizeof(freq));
    freq[42] = 1024;
    build_test_tans(freq, &enc, &dec);
    uint8_t ones[300];
    memset(ones, 42, sizeof(ones));
    size_t ns = kn_k2b2_tans4_encode_scalar(&enc, ones, sizeof(ones), es, sizeof(es));
    size_t na = kn_k2b2_tans4_encode(&enc, ones, sizeof(ones), ea, sizeof(ea));
    CHECK(ns == na && ns > 0 && memcmp(es, ea, ns) == 0, "tans4 single-sym enc parity");
    CHECK(kn_k2b2_tans4_decode(&dec, ea, na, da, sizeof(ones)) == 0 &&
          memcmp(ones, da, sizeof(ones)) == 0, "tans4 single-sym dec parity");

    printf("PASS test_tans4_parity (single_sym_bytes=%zu)\n", na);
}

static void check_blob_roundtrip(const uint8_t *in, size_t n, const char *label) {
    size_t cap = kn_k2b2_max_encoded(n) + 128u;
    uint8_t *comp = (uint8_t *)malloc(cap);
    uint8_t *dec = (uint8_t *)malloc(n ? n : 1);
    size_t clen = 0, dlen = 0, peek = 0;
    CHECK(comp && dec, "alloc");
    CHECK(kn_k2b2_compress(in, n, comp, cap, &clen) == KN_K2B2_OK, label);
    CHECK(kn_k2b2_is_compressed(comp, clen), label);
    CHECK(kn_k2b2_peek_raw_len(comp, clen, &peek) == KN_K2B2_OK && peek == n, label);
    CHECK(kn_k2b2_decompress(comp, clen, dec, n ? n : 1, &dlen) == KN_K2B2_OK, label);
    CHECK(dlen == n && (n == 0 || memcmp(in, dec, n) == 0), label);
    if (clen > 24 && n > 0) {
        comp[20] ^= 1u; /* corrupt reserved? No, CRC is at 16..19 */
        comp[16] ^= 1u;
        CHECK(kn_k2b2_decompress(comp, clen, dec, n, &dlen) == KN_K2B2_ERR_CRC, "corrupt crc rejected");
    }
    free(comp);
    free(dec);
}

static void test_blobs_and_stream(void) {
    static const size_t lens[] = { 0, 1, 2, 3, 4, 7, 15, 16, 63, 64, 127, 255, 1024, 4096, 65536 };
    uint8_t *buf = (uint8_t *)malloc(65536);
    for (size_t i = 0; i < 65536; ++i) buf[i] = (uint8_t)(next_u32() & 0xFFu);
    for (size_t k = 0; k < sizeof(lens) / sizeof(lens[0]); ++k) {
        check_blob_roundtrip(buf, lens[k], "random blob");
    }
    const char *json = "{\"type\":\"tool_call\",\"name\":\"read_file\",\"args\":{\"path\":\"/home/dev/src/KrunkNative/shared/src/kn_k2b2.c\",\"StartLine\":1,\"EndLine\":200}}\n";
    size_t jlen = strlen(json);
    for (size_t i = 0; i < 65536; ++i) buf[i] = (uint8_t)json[i % jlen];
    check_blob_roundtrip(buf, 65536, "json repetitive blob");
    free(buf);

    /* Cross-file long-range dedup stream (> 4 MiB with repeated 64 KiB JSON chunk separated by 3 MiB noise) */
    const size_t total = 6u * 1024u * 1024u;
    uint8_t *big = (uint8_t *)malloc(total);
    for (size_t i = 0; i < total; ++i) big[i] = (uint8_t)(next_u32() & 0xFFu);
    for (size_t i = 0; i < 131072u; ++i) {
        big[100000u + i] = (uint8_t)json[i % jlen];
        big[4500000u + i] = (uint8_t)json[i % jlen];
    }
    kn_k2b2_options_t opts;
    kn_k2b2_default_options(&opts);
    opts.threads = 4;
    opts.long_log = 27;
    opts.block_size = 1024u * 1024u;
    uint8_t *scomp = NULL, *sdec = NULL;
    size_t sclen = 0, sdlen = 0;
    CHECK(kn_k2b2_compress_buffer_stream(big, total, &scomp, &sclen, &opts) == KN_K2B2_OK, "stream compress");
    CHECK(kn_k2b2_is_stream(scomp, sclen), "stream magic");
    CHECK(kn_k2b2_decompress_buffer_stream(scomp, sclen, &sdec, &sdlen, 4) == KN_K2B2_OK, "stream decompress");
    CHECK(sdlen == total && memcmp(big, sdec, total) == 0, "stream exact roundtrip");
    printf("PASS test_blobs_and_stream (6 MiB stream comp=%zu)\n", sclen);
    free(scomp);
    free(sdec);

    opts.indep_blocks = 1;
    opts.block_size = 1024u * 1024u;
    scomp = NULL; sdec = NULL; sclen = 0; sdlen = 0;
    CHECK(kn_k2b2_compress_buffer_stream(big, total, &scomp, &sclen, &opts) == KN_K2B2_OK, "indep compress");
    CHECK(kn_k2b2_decompress_buffer_stream(scomp, sclen, &sdec, &sdlen, 4) == KN_K2B2_OK, "indep decompress");
    CHECK(sdlen == total && memcmp(big, sdec, total) == 0, "indep exact roundtrip");
    printf("PASS test_indep_stream (6 MiB indep comp=%zu)\n", sclen);
    free(scomp);
    free(sdec);
    free(big);
}

int main(void) {
    printf("test_kn_k2b2 backend=%s\n", kn_k2b2_backend_name());
    test_crc32();
    test_match_len();
    test_tans4_parity();
    test_blobs_and_stream();
    if (g_fails != 0) {
        fprintf(stderr, "K2B2_TEST_FAIL fails=%d\n", g_fails);
        return 1;
    }
    printf("K2B2_TEST_PASS all checks ok\n");
    return 0;
}
