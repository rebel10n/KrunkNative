/* Targeted RFC 6455 ws_frame parity test (kn_ws_mask and kn_ws_frame_encode). */
#include "kn_test.h"
#include "knsvc/ws.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

static uint64_t rng_next(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return x * 2685821657736338717ULL;
}

static void ref_mask(uint8_t *data, size_t len, const uint8_t mask[4], size_t offset) {
    for (size_t i = 0; i < len; i++) {
        data[i] ^= mask[(i + offset) & 3u];
    }
}

int main(void) {
    static const uint8_t masks[][4] = {
        {0x00, 0x00, 0x00, 0x00},
        {0xff, 0xff, 0xff, 0xff},
        {0x12, 0x34, 0x56, 0x78},
        {0xde, 0xad, 0xbe, 0xef},
        {0xa5, 0x5a, 0x3c, 0xc3},
    };
    const size_t max_len = 4099;
    const size_t pad = 32;
    uint8_t *orig = malloc(max_len + pad + 2);
    uint8_t *ref = malloc(max_len + pad + 2);
    uint8_t *got = malloc(max_len + pad + 2);
    CHECK(orig && ref && got);
    if (!orig || !ref || !got) {
        free(orig);
        free(ref);
        free(got);
        TEST_DONE("knsvc_ws_frame");
    }

    for (size_t i = 0; i < max_len + pad + 2; i++) {
        orig[i] = (uint8_t)(rng_next() & 0xffu);
    }

    size_t mask_mm = 0;
    for (size_t mi = 0; mi < sizeof(masks) / sizeof(masks[0]); mi++) {
        const uint8_t *mask = masks[mi];
        for (size_t off = 0; off < 4; off++) {
            size_t align = ((mi + off) & 15u) + 1; /* always unaligned */
            for (size_t len = 0; len <= max_len; len++) {
                memcpy(ref + align, orig + align, len);
                memcpy(got + align, orig + align, len);
                ref[align - 1] = 0xaa;
                ref[align + len] = 0x55;
                got[align - 1] = 0xaa;
                got[align + len] = 0x55;

                ref_mask(ref + align, len, mask, off);
                kn_ws_mask(got + align, len, mask, off);
                if (got[align - 1] != 0xaa || got[align + len] != 0x55 ||
                    memcmp(ref + align, got + align, len) != 0) {
                    mask_mm++;
                }

                kn_ws_mask(got + align, len, mask, off);
                if (memcmp(orig + align, got + align, len) != 0) {
                    mask_mm++;
                }
            }
        }
    }
    CHECK_EQ_INT(mask_mm, 0);

    /* Offset values >= 4 must wrap modulo 4 identically to offset & 3. */
    size_t wrap_mm = 0;
    const size_t wrap_offs[] = {4, 5, 6, 7, 1001, 1002, 1003, ((size_t)1 << 20) | 3u};
    for (size_t wi = 0; wi < sizeof(wrap_offs) / sizeof(wrap_offs[0]); wi++) {
        size_t len = 1029;
        memcpy(ref + 3, orig + 3, len);
        memcpy(got + 3, orig + 3, len);
        ref_mask(ref + 3, len, masks[3], wrap_offs[wi]);
        kn_ws_mask(got + 3, len, masks[3], wrap_offs[wi]);
        if (memcmp(ref + 3, got + 3, len) != 0) wrap_mm++;
    }
    CHECK_EQ_INT(wrap_mm, 0);

    /* Verify kn_ws_frame_encode for masked and unmasked frames across lengths 0..4099. */
    kn_buf enc = {0};
    size_t enc_mm = 0;
    for (size_t len = 0; len <= max_len; len++) {
        size_t align = (len & 15u) + 1;
        const uint8_t *mask = masks[len % 5];

        kn_buf_reset(&enc);
        if (kn_ws_frame_encode(&enc, 2, 1, orig + align, len, mask) != 0) {
            enc_mm++;
            continue;
        }
        kn_ws_frame f;
        int r = kn_ws_frame_parse((const uint8_t *)enc.data, enc.len, &f);
        if (r != 1 || f.opcode != 2 || f.fin != 1 || !f.masked ||
            f.payload_len != len || enc.len != f.header_len + len ||
            memcmp(f.mask, mask, 4) != 0 || enc.data[enc.len] != 0) {
            enc_mm++;
            continue;
        }
        memcpy(ref, orig + align, len);
        ref_mask(ref, len, mask, 0);
        if (memcmp(enc.data + f.header_len, ref, len) != 0) enc_mm++;

        kn_buf_reset(&enc);
        if (kn_ws_frame_encode(&enc, 2, 1, orig + align, len, NULL) != 0) {
            enc_mm++;
            continue;
        }
        r = kn_ws_frame_parse((const uint8_t *)enc.data, enc.len, &f);
        if (r != 1 || f.masked || f.payload_len != len ||
            enc.len != f.header_len + len || enc.data[enc.len] != 0 ||
            memcmp(enc.data + f.header_len, orig + align, len) != 0) {
            enc_mm++;
        }
    }
    CHECK_EQ_INT(enc_mm, 0);

    /* RFC 3629 UTF-8 validation parity (kn_utf8_valid). */
    size_t utf8_mm = 0;
    CHECK_EQ_INT(kn_utf8_valid(NULL, 0), 1);
    for (size_t len = 0; len <= max_len; len++) {
        size_t align = (len & 15u) + 1u;
        memset(got + align, 'A', len);
        got[align - 1] = 0xFF;
        got[align + len] = 0xC0;
        if (kn_utf8_valid(got + align, len) != 1) utf8_mm++;
    }
    static const struct { const uint8_t b[6]; size_t n; int ok; } uvecs[] = {
        {{0xC2, 0x80}, 2, 1},
        {{0xDF, 0xBF}, 2, 1},
        {{0xE0, 0xA0, 0x80}, 3, 1},
        {{0xED, 0x9F, 0xBF}, 3, 1},
        {{0xEE, 0x80, 0x80}, 3, 1},
        {{0xEF, 0xBF, 0xBF}, 3, 1},
        {{0xF0, 0x90, 0x80, 0x80}, 4, 1},
        {{0xF4, 0x8F, 0xBF, 0xBF}, 4, 1},
        {{0x80}, 1, 0},
        {{0xC0, 0x80}, 2, 0},
        {{0xC1, 0xBF}, 2, 0},
        {{0xE0, 0x9F, 0xBF}, 3, 0},
        {{0xED, 0xA0, 0x80}, 3, 0},
        {{0xED, 0xBF, 0xBF}, 3, 0},
        {{0xF0, 0x8F, 0xBF, 0xBF}, 4, 0},
        {{0xF4, 0x90, 0x80, 0x80}, 4, 0},
        {{0xF5, 0x80, 0x80, 0x80}, 4, 0},
        {{0xC2}, 1, 0},
        {{0xE1, 0x80}, 2, 0},
        {{0xF0, 0x90, 0x80}, 3, 0},
        {{0xE1, 0x80, 0x80, 0x80}, 4, 0},
        {{0xF0, 0x90, 0x80, 0x41}, 4, 0},
    };
    const size_t upads[] = {0, 1, 29, 30, 31, 32, 33, 63, 64};
    for (size_t vi = 0; vi < sizeof(uvecs) / sizeof(uvecs[0]); vi++) {
        for (size_t pi = 0; pi < sizeof(upads) / sizeof(upads[0]); pi++) {
            size_t p = upads[pi];
            memset(got + 1, 'x', p);
            memcpy(got + 1 + p, uvecs[vi].b, uvecs[vi].n);
            got[0] = 0xFF;
            got[1 + p + uvecs[vi].n] = 0xC0;
            if (kn_utf8_valid(got + 1, p + uvecs[vi].n) != uvecs[vi].ok) utf8_mm++;
        }
    }
    CHECK_EQ_INT(utf8_mm, 0);

    kn_buf_free(&enc);
    free(orig);
    free(ref);
    free(got);
    TEST_DONE("knsvc_ws_frame");
}
