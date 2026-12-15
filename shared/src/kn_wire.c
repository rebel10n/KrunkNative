#include <kn_wire.h>

#include <stdlib.h>
#include <string.h>

static int knw_reserve(KnwWriter *w, size_t extra) {
    if (w->err) return 0;
    if (extra > SIZE_MAX - w->len) { w->err = 1; return 0; }
    const size_t need = w->len + extra;
    if (need <= w->cap) return 1;
    size_t cap = w->cap ? w->cap * 2 : 64;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    uint8_t *grown = realloc(w->data, cap);
    if (!grown) { w->err = 1; return 0; }
    w->data = grown;
    w->cap = cap;
    return 1;
}

void knw_writer_init(KnwWriter *w, size_t initial_cap) {
    w->data = NULL;
    w->len = 0;
    w->cap = 0;
    w->err = 0;
    if (initial_cap) knw_reserve(w, initial_cap);
}

void knw_writer_free(KnwWriter *w) {
    free(w->data);
    w->data = NULL;
    w->len = w->cap = 0;
    w->err = 0;
}

void knw_write_u8(KnwWriter *w, uint8_t v) {
    if (!knw_reserve(w, 1)) return;
    w->data[w->len++] = v;
}

void knw_write_u16(KnwWriter *w, uint16_t v) {
    if (!knw_reserve(w, 2)) return;
    w->data[w->len++] = (uint8_t) (v & 0xffu);
    w->data[w->len++] = (uint8_t) ((v >> 8) & 0xffu);
}

void knw_write_u32(KnwWriter *w, uint32_t v) {
    if (!knw_reserve(w, 4)) return;
    w->data[w->len++] = (uint8_t) (v & 0xffu);
    w->data[w->len++] = (uint8_t) ((v >> 8) & 0xffu);
    w->data[w->len++] = (uint8_t) ((v >> 16) & 0xffu);
    w->data[w->len++] = (uint8_t) ((v >> 24) & 0xffu);
}

void knw_write_varuint(KnwWriter *w, uint64_t v) {
    if (!knw_reserve(w, 10)) return;
    while (v >= 0x80u) {
        w->data[w->len++] = (uint8_t) ((v & 0x7fu) | 0x80u);
        v >>= 7;
    }
    w->data[w->len++] = (uint8_t) v;
}

void knw_write_varint(KnwWriter *w, int64_t v) {
    const uint64_t zz = ((uint64_t) v << 1) ^ (uint64_t) (v >> 63);
    knw_write_varuint(w, zz);
}

void knw_write_f32(KnwWriter *w, float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    knw_write_u32(w, bits);
}

void knw_write_f64(KnwWriter *w, double v) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    knw_write_u32(w, (uint32_t) (bits & 0xffffffffu));
    knw_write_u32(w, (uint32_t) (bits >> 32));
}

void knw_write_bytes(KnwWriter *w, const void *src, size_t len) {
    if (!len) return;
    if (!knw_reserve(w, len)) return;
    memcpy(w->data + w->len, src, len);
    w->len += len;
}

void knw_val_null(KnwWriter *w) { knw_write_u8(w, KNW_VAL_NULL); }
void knw_val_bool(KnwWriter *w, int v) { knw_write_u8(w, v ? KNW_VAL_TRUE : KNW_VAL_FALSE); }
void knw_val_int(KnwWriter *w, int64_t v) { knw_write_u8(w, KNW_VAL_VARINT); knw_write_varint(w, v); }
void knw_val_f32(KnwWriter *w, float v) { knw_write_u8(w, KNW_VAL_F32); knw_write_f32(w, v); }
void knw_val_f64(KnwWriter *w, double v) { knw_write_u8(w, KNW_VAL_F64); knw_write_f64(w, v); }
void knw_val_bytes(KnwWriter *w, const void *src, size_t len) {
    knw_write_u8(w, KNW_VAL_BYTES);
    knw_write_varuint(w, len);
    knw_write_bytes(w, src, len);
}
void knw_val_string(KnwWriter *w, const char *s, size_t len) {
    knw_write_u8(w, KNW_VAL_STRING);
    knw_write_varuint(w, len);
    knw_write_bytes(w, s, len);
}
void knw_val_cstr(KnwWriter *w, const char *s) {
    if (!s) { knw_val_null(w); return; }
    knw_val_string(w, s, strlen(s));
}
void knw_val_array(KnwWriter *w, uint32_t count) { knw_write_u8(w, KNW_VAL_ARRAY); knw_write_varuint(w, count); }
void knw_val_map(KnwWriter *w, uint32_t count) { knw_write_u8(w, KNW_VAL_MAP); knw_write_varuint(w, count); }
void knw_val_imap(KnwWriter *w, uint32_t count) { knw_write_u8(w, KNW_VAL_IMAP); knw_write_varuint(w, count); }

void knw_reader_init(KnwReader *r, const uint8_t *data, size_t len) {
    r->data = data;
    r->len = len;
    r->pos = 0;
    r->err = 0;
}

uint8_t knw_read_u8(KnwReader *r) {
    if (r->err || r->pos + 1 > r->len) { r->err = 1; return 0; }
    return r->data[r->pos++];
}

uint16_t knw_read_u16(KnwReader *r) {
    if (r->err || r->pos + 2 > r->len) { r->err = 1; return 0; }
    const uint16_t v = (uint16_t) r->data[r->pos] | ((uint16_t) r->data[r->pos + 1] << 8);
    r->pos += 2;
    return v;
}

uint32_t knw_read_u32(KnwReader *r) {
    if (r->err || r->pos + 4 > r->len) { r->err = 1; return 0; }
    const uint32_t v = (uint32_t) r->data[r->pos] |
                       ((uint32_t) r->data[r->pos + 1] << 8) |
                       ((uint32_t) r->data[r->pos + 2] << 16) |
                       ((uint32_t) r->data[r->pos + 3] << 24);
    r->pos += 4;
    return v;
}

uint64_t knw_read_varuint(KnwReader *r) {
    uint64_t v = 0;
    unsigned shift = 0;
    while (!r->err) {
        if (r->pos >= r->len || shift >= 64) { r->err = 1; return 0; }
        const uint8_t b = r->data[r->pos++];
        v |= (uint64_t) (b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) return v;
        shift += 7;
    }
    return 0;
}

int64_t knw_read_varint(KnwReader *r) {
    const uint64_t zz = knw_read_varuint(r);
    return (int64_t) ((zz >> 1) ^ (uint64_t) -(int64_t) (zz & 1u));
}

float knw_read_f32(KnwReader *r) {
    const uint32_t bits = knw_read_u32(r);
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

double knw_read_f64(KnwReader *r) {
    const uint32_t lo = knw_read_u32(r);
    const uint32_t hi = knw_read_u32(r);
    const uint64_t bits = (uint64_t) lo | ((uint64_t) hi << 32);
    double v;
    memcpy(&v, &bits, 8);
    return v;
}

const uint8_t *knw_read_bytes(KnwReader *r, size_t len) {
    if (r->err || len > r->len - r->pos) { r->err = 1; return NULL; }
    const uint8_t *p = r->data + r->pos;
    r->pos += len;
    return p;
}

// ---- LZ4-style block codec (4096-entry hash table, 4-byte min match, 65535 max distance)

#define KNW_HASH_LOG 12u
#define KNW_HASH_SIZE (1u << KNW_HASH_LOG)
#define KNW_MIN_MATCH 4u

static inline uint32_t knw_hash4(const uint8_t *p) {
    const uint32_t v = (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
    return (v * 2654435761u) >> (32u - KNW_HASH_LOG);
}

size_t knw_lz_compress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || src_len < 12 || dst_cap == 0) return 0;
    int32_t table[KNW_HASH_SIZE];
    for (size_t i = 0; i < KNW_HASH_SIZE; i++) table[i] = -1;

    size_t ip = 0, anchor = 0, op = 0;
    const size_t mflimit = src_len - 12;
    const size_t matchlimit = src_len - 5;

    while (ip <= mflimit) {
        const uint32_t h = knw_hash4(src + ip);
        const int32_t ref_i = table[h];
        table[h] = (int32_t) ip;

        if (ref_i < 0 || (ip - (size_t) ref_i) == 0 || (ip - (size_t) ref_i) > 65535u ||
            memcmp(src + ref_i, src + ip, KNW_MIN_MATCH) != 0) {
            ip++;
            continue;
        }

        const size_t ref = (size_t) ref_i;
        const size_t lit_len = ip - anchor;
        size_t match_len = KNW_MIN_MATCH;
        while (ip + match_len < matchlimit && src[ref + match_len] == src[ip + match_len]) match_len++;

        const size_t ml_code = match_len - KNW_MIN_MATCH;
        const size_t lit_extra = lit_len >= 15 ? (lit_len - 15) / 255 + 1 : 0;
        const size_t ml_extra = ml_code >= 15 ? (ml_code - 15) / 255 + 1 : 0;
        if (op + 1 + lit_extra + lit_len + 2 + ml_extra > dst_cap) return 0;

        dst[op++] = (uint8_t) (((lit_len >= 15 ? 15u : lit_len) << 4) | (ml_code >= 15 ? 15u : ml_code));
        if (lit_len >= 15) {
            size_t rem = lit_len - 15;
            while (rem >= 255) { dst[op++] = 255; rem -= 255; }
            dst[op++] = (uint8_t) rem;
        }
        if (lit_len) {
            memcpy(dst + op, src + anchor, lit_len);
            op += lit_len;
        }
        const uint16_t dist = (uint16_t) (ip - ref);
        dst[op++] = (uint8_t) (dist & 0xffu);
        dst[op++] = (uint8_t) (dist >> 8);
        if (ml_code >= 15) {
            size_t rem = ml_code - 15;
            while (rem >= 255) { dst[op++] = 255; rem -= 255; }
            dst[op++] = (uint8_t) rem;
        }

        ip += match_len;
        anchor = ip;
        if (ip <= mflimit) table[knw_hash4(src + ip - 2)] = (int32_t) (ip - 2);
    }

    // Trailing literals
    const size_t last_lit = src_len - anchor;
    const size_t lit_extra = last_lit >= 15 ? (last_lit - 15) / 255 + 1 : 0;
    if (op + 1 + lit_extra + last_lit > dst_cap) return 0;
    dst[op++] = (uint8_t) ((last_lit >= 15 ? 15u : last_lit) << 4);
    if (last_lit >= 15) {
        size_t rem = last_lit - 15;
        while (rem >= 255) { dst[op++] = 255; rem -= 255; }
        dst[op++] = (uint8_t) rem;
    }
    if (last_lit) {
        memcpy(dst + op, src + anchor, last_lit);
        op += last_lit;
    }
    return op;
}

size_t knw_lz_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    if (!src || !dst || src_len == 0) return 0;
    size_t ip = 0, op = 0;
    while (ip < src_len) {
        const uint8_t token = src[ip++];
        size_t lit_len = (size_t) (token >> 4);
        if (lit_len == 15) {
            uint8_t b;
            do {
                if (ip >= src_len) return 0;
                b = src[ip++];
                lit_len += b;
                if (lit_len > dst_len - op) return 0;
            } while (b == 255);
        }
        if (lit_len > src_len - ip || lit_len > dst_len - op) return 0;
        if (lit_len) {
            memcpy(dst + op, src + ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }
        if (ip >= src_len) break;

        if (ip + 2 > src_len) return 0;
        const size_t dist = (size_t) src[ip] | ((size_t) src[ip + 1] << 8);
        ip += 2;
        if (dist == 0 || dist > op) return 0;

        size_t match_len = (size_t) (token & 0x0fu) + KNW_MIN_MATCH;
        if ((token & 0x0fu) == 15) {
            uint8_t b;
            do {
                if (ip >= src_len) return 0;
                b = src[ip++];
                match_len += b;
                if (match_len > dst_len - op) return 0;
            } while (b == 255);
        }
        if (match_len > dst_len - op) return 0;
        size_t ref = op - dist;
        for (size_t i = 0; i < match_len; i++) dst[op++] = dst[ref++];
    }
    return op == dst_len ? op : 0;
}

uint8_t *knw_encode_frame(uint8_t opcode, uint32_t req_id, int has_id,
                          const uint8_t *payload, size_t payload_len,
                          int compress, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (payload_len > KNW_MAX_RAW_LEN) return NULL;

    uint8_t flags = KNW_VERSION | (has_id ? KNW_FLAG_HAS_ID : 0u);
    uint8_t *lz_buf = NULL;
    const uint8_t *body = payload;
    size_t body_len = payload_len;

    if (compress && payload && payload_len >= KNW_LZ_THRESHOLD) {
        const size_t cap = payload_len - 4; // only compress if it saves > 4 bytes
        lz_buf = malloc(cap);
        if (lz_buf) {
            const size_t csize = knw_lz_compress(payload, payload_len, lz_buf, cap);
            if (csize > 0 && csize < cap) {
                flags |= KNW_FLAG_LZ;
                body = lz_buf;
                body_len = csize;
            }
        }
    }

    KnwWriter w;
    knw_writer_init(&w, 16 + body_len);
    knw_write_u8(&w, KNW_MAGIC0);
    knw_write_u8(&w, KNW_MAGIC1);
    knw_write_u8(&w, flags);
    knw_write_u8(&w, opcode);
    if (has_id) knw_write_u32(&w, req_id);
    if (flags & KNW_FLAG_LZ) knw_write_varuint(&w, payload_len);
    if (body && body_len) knw_write_bytes(&w, body, body_len);
    free(lz_buf);

    if (w.err) {
        knw_writer_free(&w);
        return NULL;
    }
    if (out_len) *out_len = w.len;
    return w.data;
}

int knw_decode_frame(const uint8_t *frame, size_t frame_len, KnwFrame *out) {
    if (!frame || !out || frame_len < 4) return 0;
    memset(out, 0, sizeof(*out));
    if (frame[0] != KNW_MAGIC0 || frame[1] != KNW_MAGIC1) return 0;

    KnwReader r;
    knw_reader_init(&r, frame + 2, frame_len - 2);
    const uint8_t flags = knw_read_u8(&r);
    if ((flags & KNW_FLAG_VER_MASK) != KNW_VERSION) return 0;
    const uint8_t opcode = knw_read_u8(&r);
    uint32_t req_id = 0;
    if (flags & KNW_FLAG_HAS_ID) req_id = knw_read_u32(&r);
    if (r.err) return 0;

    uint8_t *payload = NULL;
    size_t payload_len = 0;
    if (flags & KNW_FLAG_LZ) {
        const uint64_t raw_len = knw_read_varuint(&r);
        if (r.err || raw_len == 0 || raw_len > KNW_MAX_RAW_LEN) return 0;
        payload_len = (size_t) raw_len;
        payload = malloc(payload_len + 1);
        if (!payload) return 0;
        const size_t got = knw_lz_decompress(r.data + r.pos, r.len - r.pos, payload, payload_len);
        if (got != payload_len) {
            free(payload);
            return 0;
        }
        payload[payload_len] = 0;
    } else {
        payload_len = r.len - r.pos;
        if (payload_len > KNW_MAX_RAW_LEN) return 0;
        payload = malloc(payload_len + 1);
        if (!payload) return 0;
        if (payload_len) memcpy(payload, r.data + r.pos, payload_len);
        payload[payload_len] = 0;
    }

    out->opcode = opcode;
    out->flags = flags;
    out->req_id = req_id;
    out->payload = payload;
    out->payload_len = payload_len;
    return 1;
}

void knw_frame_free(KnwFrame *f) {
    if (!f) return;
    free(f->payload);
    f->payload = NULL;
    f->payload_len = 0;
}
