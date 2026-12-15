#include <kn_wire.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static void test_primitives(void) {
    KnwWriter w;
    knw_writer_init(&w, 32);
    knw_write_u8(&w, 0xAB);
    knw_write_u16(&w, 0xBEEF);
    knw_write_u32(&w, 0xDEADBEEFu);
    knw_write_varuint(&w, 0);
    knw_write_varuint(&w, 127);
    knw_write_varuint(&w, 128);
    knw_write_varuint(&w, 16384);
    knw_write_varint(&w, 0);
    knw_write_varint(&w, -1);
    knw_write_varint(&w, 1);
    knw_write_varint(&w, -123456789LL);
    knw_write_varint(&w, 9876543210LL);
    knw_write_f32(&w, -3.25f);
    knw_write_f64(&w, 3.141592653589793);
    CHECK(!w.err, "writer no err");

    KnwReader r;
    knw_reader_init(&r, w.data, w.len);
    CHECK(knw_read_u8(&r) == 0xAB, "u8");
    CHECK(knw_read_u16(&r) == 0xBEEF, "u16");
    CHECK(knw_read_u32(&r) == 0xDEADBEEFu, "u32");
    CHECK(knw_read_varuint(&r) == 0, "varuint 0");
    CHECK(knw_read_varuint(&r) == 127, "varuint 127");
    CHECK(knw_read_varuint(&r) == 128, "varuint 128");
    CHECK(knw_read_varuint(&r) == 16384, "varuint 16384");
    CHECK(knw_read_varint(&r) == 0, "varint 0");
    CHECK(knw_read_varint(&r) == -1, "varint -1");
    CHECK(knw_read_varint(&r) == 1, "varint 1");
    CHECK(knw_read_varint(&r) == -123456789LL, "varint neg");
    CHECK(knw_read_varint(&r) == 9876543210LL, "varint pos");
    CHECK(fabsf(knw_read_f32(&r) - (-3.25f)) < 1e-6f, "f32");
    CHECK(fabs(knw_read_f64(&r) - 3.141592653589793) < 1e-12, "f64");
    CHECK(!r.err && r.pos == r.len, "reader consumed exact len");
    knw_writer_free(&w);
}

static void test_lz_and_frames(void) {
    // Repetitive structured payload (representative of editor/worker messages)
    KnwWriter pw;
    knw_writer_init(&pw, 1024);
    knw_val_array(&pw, 32);
    for (int i = 0; i < 32; i++) {
        knw_val_imap(&pw, 3);
        knw_write_varuint(&pw, 1); knw_val_int(&pw, i);
        knw_write_varuint(&pw, 2); knw_val_cstr(&pw, "frontier_tree_prefab_instance");
        knw_write_varuint(&pw, 3); knw_val_bool(&pw, i & 1);
    }
    CHECK(!pw.err && pw.len > 500, "payload built");

    size_t flen = 0;
    uint8_t *frame = knw_encode_frame(KNW_OP_CHANNEL_MSG, 4242u, 1, pw.data, pw.len, 1, &flen);
    CHECK(frame != NULL && flen > 0, "encoded frame");
    CHECK((frame[2] & KNW_FLAG_LZ) != 0, "LZ flag set on compressible payload");
    CHECK((frame[2] & KNW_FLAG_HAS_ID) != 0, "HAS_ID flag set");
    CHECK(flen < pw.len / 3, "compressed frame < 1/3 raw size");

    KnwFrame out;
    CHECK(knw_decode_frame(frame, flen, &out) == 1, "decode compressed frame");
    CHECK(out.opcode == KNW_OP_CHANNEL_MSG, "opcode match");
    CHECK(out.req_id == 4242u, "req_id match");
    CHECK(out.payload_len == pw.len && memcmp(out.payload, pw.data, pw.len) == 0, "roundtrip bytes exact");
    knw_frame_free(&out);
    free(frame);

    // Small payload should skip compression
    const uint8_t tiny[] = {1, 2, 3, 4, 5};
    frame = knw_encode_frame(KNW_OP_PING, 0, 0, tiny, sizeof(tiny), 1, &flen);
    CHECK(frame != NULL && (frame[2] & KNW_FLAG_LZ) == 0, "small frame uncompressed");
    CHECK(flen == 4 + sizeof(tiny), "small frame exact 4B header overhead");
    CHECK(knw_decode_frame(frame, flen, &out) == 1 && out.payload_len == sizeof(tiny), "decode small frame");
    knw_frame_free(&out);
    free(frame);

    // Malformed / truncated / decompression bomb frames rejected cleanly
    const uint8_t bad_magic[] = {0x00, 0x00, 0x01, 0x01};
    CHECK(knw_decode_frame(bad_magic, sizeof(bad_magic), &out) == 0, "reject bad magic");
    const uint8_t bad_ver[] = {KNW_MAGIC0, KNW_MAGIC1, 0x02, 0x01};
    CHECK(knw_decode_frame(bad_ver, sizeof(bad_ver), &out) == 0, "reject bad version");
    const uint8_t bad_lz[] = {KNW_MAGIC0, KNW_MAGIC1, KNW_VERSION | KNW_FLAG_LZ, 0x01, 0x20, 0xF0, 0x00};
    CHECK(knw_decode_frame(bad_lz, sizeof(bad_lz), &out) == 0, "reject corrupt LZ");
    // Bomb claiming > 32 MiB raw_len
    const uint8_t bomb[] = {KNW_MAGIC0, KNW_MAGIC1, KNW_VERSION | KNW_FLAG_LZ, 0x01, 0x80, 0x80, 0x80, 0x80, 0x01, 0x00};
    CHECK(knw_decode_frame(bomb, sizeof(bomb), &out) == 0, "reject >32MiB raw_len bomb");

    knw_writer_free(&pw);
}

int main(void) {
    test_primitives();
    test_lz_and_frames();
    printf("kn_wire_test: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
