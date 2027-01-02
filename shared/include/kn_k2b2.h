#ifndef KN_K2B2_H
#define KN_K2B2_H

/*
 * K2B2: x86-64 AVX2/BMI2 LZ77 + 4-way interleaved 10-bit tANS codec with
 * optional long-range rolling-hash dedup (up to 128 MiB window) and
 * IEEE 802.3 CRC-32 integrity verification.
 *
 * Single-blob wire format ("K2B2", for live trajectory blobs):
 *   [magic:4 = "K2B2"]
 *   [version:u8 = 1]
 *   [mode:u8]            (0 = RAW, 1 = TANS4, 2 = LZ77_TANS4)
 *   [flags:u16_le]       (bit 0: context-switched literals)
 *   [raw_len:u32_le]
 *   [comp_len:u32_le]    (payload bytes following this 24-byte header)
 *   [crc32_ieee:u32_le]  (IEEE 802.3 CRC-32 over raw uncompressed bytes)
 *   [reserved:u32_le = 0]
 *   [payload]
 *
 * Framed stream format ("K2S2", for cold multi-file SQLite archives):
 *   [magic:4 = "K2S2"]
 *   [version:u8 = 1]
 *   [long_log:u8]        (0 or 20..27; window size = 1 << long_log)
 *   [flags:u16_le]       (reserved, 0)
 *   [raw_total:u64_le]
 *   [block_size:u32_le]
 *   [num_blocks:u32_le]
 *   [full_crc32:u32_le]  (IEEE 802.3 CRC-32 over full uncompressed stream)
 *   [reserved:u32_le = 0]
 *   Followed by num_blocks records:
 *     [blk_mode:u8][blk_flags:u8][reserved:u16_le]
 *     [blk_raw_len:u32_le][blk_comp_len:u32_le][blk_crc32:u32_le]
 *     [blk_payload[blk_comp_len]]
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KN_K2B2_MAGIC0     'K'
#define KN_K2B2_MAGIC1     '2'
#define KN_K2B2_MAGIC2     'B'
#define KN_K2B2_MAGIC3     '2'
#define KN_K2B2_HDR_SIZE   24u

#define KN_K2S2_MAGIC0     'K'
#define KN_K2S2_MAGIC1     '2'
#define KN_K2S2_MAGIC2     'S'
#define KN_K2S2_MAGIC3     '2'
#define KN_K2S2_HDR_SIZE   32u
#define KN_K2S2_BLK_HDR    16u

#define KN_K2B2_TANS_LOG   10u
#define KN_K2B2_TANS_SIZE  (1u << KN_K2B2_TANS_LOG) /* 1024 */
#define KN_K2B2_TANS_MASK  (KN_K2B2_TANS_SIZE - 1u)

#define KN_K2B2_OK          0
#define KN_K2B2_ERR_ARG    -1
#define KN_K2B2_ERR_SPACE  -2
#define KN_K2B2_ERR_FORMAT -3
#define KN_K2B2_ERR_CRC    -4
#define KN_K2B2_ERR_MEM    -5
#define KN_K2B2_ERR_IO     -6

#define KN_K2B2_FLAG_CTX_LIT  1u
#define KN_K2B2_FLAG_CTX8_LIT 2u

#define KN_K2S2_FLAG_INDEP    1u

typedef enum kn_k2b2_mode {
    KN_K2B2_MODE_RAW        = 0,
    KN_K2B2_MODE_TANS4      = 1,
    KN_K2B2_MODE_LZ77_TANS4 = 2
} kn_k2b2_mode_t;

typedef struct kn_k2b2_options {
    int level;          /* 1..19 (default 9; 1..4 fast, 5..11 lazy, 12..19 deep) */
    int long_log;       /* 0 to disable, or 20..27 (default 27 = 128 MiB for streams) */
    int threads;        /* 1..32 (default 1 for blob, 4..28 for stream) */
    uint32_t block_size;/* stream block size in bytes (default 4 MiB) */
    int indep_blocks;   /* 1 = independent blocks (parallel Pass 1+2+3 decode) */
} kn_k2b2_options_t;

/* Default options helpers. */
void kn_k2b2_default_options(kn_k2b2_options_t *opts);

/* Header inspection helpers. */
bool kn_k2b2_is_compressed(const uint8_t *buf, size_t len);
bool kn_k2b2_is_stream(const uint8_t *buf, size_t len);
int kn_k2b2_peek_raw_len(const uint8_t *buf, size_t len, size_t *out_raw_len);
size_t kn_k2b2_max_encoded(size_t raw_len);

/*
 * Single-blob compression/decompression (drop-in replacement for K2B1).
 * Pass opts == NULL for default balanced settings (level=9, long_log=0, threads=1).
 */
int kn_k2b2_compress_ex(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len,
    const kn_k2b2_options_t *opts
);

int kn_k2b2_compress(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
);

int kn_k2b2_decompress(
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap,
    size_t *out_len
);

/*
 * Framed multi-block long-range stream compression/decompression.
 * Uses a shared read-only history window (up to 1 << long_log bytes) and
 * parallel pthread block workers when opts->threads > 1.
 */
int kn_k2b2_compress_buffer_stream(
    const uint8_t *in,
    size_t in_len,
    uint8_t **out_buf,
    size_t *out_len,
    const kn_k2b2_options_t *opts
);

int kn_k2b2_decompress_buffer_stream(
    const uint8_t *in,
    size_t in_len,
    uint8_t **out_buf,
    size_t *out_len,
    int threads
);

/* File helpers for CLI / cold archive scripts. */
int kn_k2b2_compress_file(
    const char *in_path,
    const char *out_path,
    const kn_k2b2_options_t *opts,
    uint64_t *out_raw_bytes,
    uint64_t *out_comp_bytes,
    uint32_t *out_crc32
);

int kn_k2b2_decompress_file(
    const char *in_path,
    const char *out_path,
    int threads,
    uint64_t *out_raw_bytes,
    uint32_t *out_crc32
);

/* Fast IEEE 802.3 CRC-32 (uses x86-64 slicing-by-8 ASM when available). */
uint32_t kn_k2b2_crc32(uint32_t init, const uint8_t *data, size_t len);

/*
 * Low-level kernel entry points (exposed for unit tests and parity checks).
 * In x86-64 ELF builds, *_asm symbols come from shared/src/asm/kn_k2b2_x86_64.S.
 */
typedef struct kn_k2b2_tans_enc_sym {
    uint16_t nb_bits;
    uint16_t base_state;
    uint32_t max_state_exc; /* (freq << (10 - nb_bits)) - 1 or equivalent packed threshold */
} kn_k2b2_tans_enc_sym_t;

typedef struct kn_k2b2_tans_dec_ent {
    uint16_t next_base;
    uint8_t  sym;
    uint8_t  nb_bits;
} kn_k2b2_tans_dec_ent_t;

typedef struct kn_k2b2_tans_enc_table {
    uint16_t freq[256];
    uint16_t state_tbl[KN_K2B2_TANS_SIZE];
    uint16_t sym_start[256];
    uint8_t  sym_nb[256];
    uint32_t sym_delta[256]; /* state >= sym_delta[s] -> emit (nb+1) bits */
} kn_k2b2_tans_enc_table_t;

typedef struct kn_k2b2_tans_dec_table {
    kn_k2b2_tans_dec_ent_t entry[KN_K2B2_TANS_SIZE];
} kn_k2b2_tans_dec_table_t;

size_t kn_k2b2_match_len_scalar(const uint8_t *a, const uint8_t *b, size_t max_len);
size_t kn_k2b2_match_len_back_scalar(const uint8_t *a, const uint8_t *b, size_t max_back);
uint32_t kn_k2b2_crc32_scalar(uint32_t init, const uint8_t *data, size_t len);

size_t kn_k2b2_tans4_encode_scalar(
    const kn_k2b2_tans_enc_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap
);

int kn_k2b2_tans4_decode_scalar(
    const kn_k2b2_tans_dec_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_len
);

/* Best available backend (AVX2/BMI2 ASM on x86-64, scalar fallback elsewhere). */
size_t kn_k2b2_match_len(const uint8_t *a, const uint8_t *b, size_t max_len);
size_t kn_k2b2_match_len_back(const uint8_t *a, const uint8_t *b, size_t max_back);
size_t kn_k2b2_tans4_encode(
    const kn_k2b2_tans_enc_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_cap
);
int kn_k2b2_tans4_decode(
    const kn_k2b2_tans_dec_table_t *tbl,
    const uint8_t *in,
    size_t in_len,
    uint8_t *out,
    size_t out_len
);

const char *kn_k2b2_backend_name(void);

#ifdef __cplusplus
}
#endif

#endif /* KN_K2B2_H */
