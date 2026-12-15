#pragma once

#include <stddef.h>
#include <stdint.h>

// KNW1: lightweight, zero-JSON, LZ4-block-compressed binary wire protocol for
// Web Workers, Service Workers, MessagePort (worker-to-worker), BroadcastChannel,
// and iframe postMessage communication. Byte-for-byte identical to ui/js/kn-wire.js.

#define KNW_MAGIC0 0x4Bu // 'K'
#define KNW_MAGIC1 0x57u // 'W'
#define KNW_VERSION 1u

#define KNW_FLAG_VER_MASK 0x03u
#define KNW_FLAG_LZ       0x04u // payload is LZ4-block compressed (preceded by varuint raw_len)
#define KNW_FLAG_HAS_ID   0x08u // 4-byte u32 LE req_id follows the 4-byte header

#define KNW_MAX_RAW_LEN (32u * 1024u * 1024u)
#define KNW_LZ_THRESHOLD 64u

// Standard opcodes (0x80..0xFF reserved for app/custom worker-to-worker messages)
enum {
    KNW_OP_PING                = 0x01,
    KNW_OP_PONG                = 0x02,
    KNW_OP_CHANNEL_MSG         = 0x03,
    KNW_OP_PUSH_REQ_VAPID      = 0x10,
    KNW_OP_PUSH_VAPID_RESP     = 0x11,
    KNW_OP_PUSH_SUB_CHANGED    = 0x12,
    KNW_OP_PUSH_SUB_LOST       = 0x13,
    KNW_OP_VIEWER_CAPTURE_REQ  = 0x20,
    KNW_OP_VIEWER_CAPTURE_RESP = 0x21,
    KNW_OP_ASSET_FETCH_REQ     = 0x30,
    KNW_OP_ASSET_FETCH_RESP    = 0x31,
};

// Compact binary value type tags (no JSON)
enum {
    KNW_VAL_NULL   = 0x00,
    KNW_VAL_FALSE  = 0x01,
    KNW_VAL_TRUE   = 0x02,
    KNW_VAL_VARINT = 0x03, // zigzag LEB128 signed integer
    KNW_VAL_F64    = 0x04, // IEEE-754 float64 LE
    KNW_VAL_F32    = 0x05, // IEEE-754 float32 LE
    KNW_VAL_BYTES  = 0x06, // varuint len + raw bytes
    KNW_VAL_STRING = 0x07, // varuint len + UTF-8 bytes
    KNW_VAL_ARRAY  = 0x08, // varuint count + N values
    KNW_VAL_MAP    = 0x09, // varuint count + N (varuint klen + key + value)
    KNW_VAL_IMAP   = 0x0A, // varuint count + N (varuint key_id + value)
};

// Growable binary writer
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    int err;
} KnwWriter;

// Bounds-checked binary reader
typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    int err;
} KnwReader;

typedef struct {
    uint8_t opcode;
    uint8_t flags;
    uint32_t req_id;
    uint8_t *payload;     // heap-allocated (caller frees with free()), always NUL-terminated at payload_len
    size_t payload_len;
} KnwFrame;

// Writer helpers
void knw_writer_init(KnwWriter *w, size_t initial_cap);
void knw_writer_free(KnwWriter *w);
void knw_write_u8(KnwWriter *w, uint8_t v);
void knw_write_u16(KnwWriter *w, uint16_t v);
void knw_write_u32(KnwWriter *w, uint32_t v);
void knw_write_varuint(KnwWriter *w, uint64_t v);
void knw_write_varint(KnwWriter *w, int64_t v);
void knw_write_f32(KnwWriter *w, float v);
void knw_write_f64(KnwWriter *w, double v);
void knw_write_bytes(KnwWriter *w, const void *src, size_t len);

// Typed value writers
void knw_val_null(KnwWriter *w);
void knw_val_bool(KnwWriter *w, int v);
void knw_val_int(KnwWriter *w, int64_t v);
void knw_val_f32(KnwWriter *w, float v);
void knw_val_f64(KnwWriter *w, double v);
void knw_val_bytes(KnwWriter *w, const void *src, size_t len);
void knw_val_string(KnwWriter *w, const char *s, size_t len);
void knw_val_cstr(KnwWriter *w, const char *s);
void knw_val_array(KnwWriter *w, uint32_t count);
void knw_val_map(KnwWriter *w, uint32_t count);
void knw_val_imap(KnwWriter *w, uint32_t count);

// Reader helpers
void knw_reader_init(KnwReader *r, const uint8_t *data, size_t len);
uint8_t knw_read_u8(KnwReader *r);
uint16_t knw_read_u16(KnwReader *r);
uint32_t knw_read_u32(KnwReader *r);
uint64_t knw_read_varuint(KnwReader *r);
int64_t knw_read_varint(KnwReader *r);
float knw_read_f32(KnwReader *r);
double knw_read_f64(KnwReader *r);
const uint8_t *knw_read_bytes(KnwReader *r, size_t len);

// LZ4-style block compression/decompression (exact match with ui/js/kn-wire.js)
// Returns compressed size (>0), or 0 if incompressible / dst too small.
size_t knw_lz_compress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);
// Returns decompressed size (== dst_len on success), or 0 on corrupt input / overflow.
size_t knw_lz_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len);

// High-level KNW1 frame encode/decode (auto-compresses when compress != 0 && payload_len >= KNW_LZ_THRESHOLD)
// Returns heap-allocated frame bytes (caller frees) and sets *out_len, or NULL on error.
uint8_t *knw_encode_frame(uint8_t opcode, uint32_t req_id, int has_id,
                          const uint8_t *payload, size_t payload_len,
                          int compress, size_t *out_len);

// Decodes a KNW1 frame into `out`. Returns 1 on success, 0 on invalid/corrupt frame.
int knw_decode_frame(const uint8_t *frame, size_t frame_len, KnwFrame *out);
void knw_frame_free(KnwFrame *f);
