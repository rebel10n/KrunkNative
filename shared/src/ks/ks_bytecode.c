// Secure KrunkScript binary bytecode container (KNBC v1):
// - Fixed 48-byte header: magic "KNBC", version u16, flags u16, scramble_seed u32,
//   payload_len u32, HMAC-SHA256 tag (32 bytes, zeroed if unsigned).
// - Self-contained FIPS 180-4 SHA-256 and RFC 2104 HMAC-SHA256 (zero external deps).
// - Optional per-build obfuscation when scramble_seed != 0: deterministic bijective
//   opcode permutation + splitmix64 XOR stream scrambling of constants and action names.
// - Strict structural verifier on load: rejects malformed headers, bad HMACs,
//   truncated payloads, excessive counts, invalid opcodes, out-of-bounds indices,
//   and out-of-bounds or mid-instruction jump targets.
#include "ks_rt.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Format constants and safety caps

#define KS_KNBC_MAGIC0 'K'
#define KS_KNBC_MAGIC1 'N'
#define KS_KNBC_MAGIC2 'B'
#define KS_KNBC_MAGIC3 'C'
#define KS_KNBC_VERSION 1u
#define KS_KNBC_HEADER_SIZE 48u

#define KS_KNBC_FLAG_SCRAMBLED 0x0001u
#define KS_KNBC_FLAG_SIGNED    0x0002u
#define KS_KNBC_FLAG_MASK      (KS_KNBC_FLAG_SCRAMBLED | KS_KNBC_FLAG_SIGNED)

#define KS_KNBC_MAX_NUMS       (1u << 20)
#define KS_KNBC_MAX_STRS       (1u << 18)
#define KS_KNBC_MAX_STR_BYTES  (16u << 20)
#define KS_KNBC_MAX_ONE_STR    (KS_MAX_STR_UNITS * 4u)
#define KS_KNBC_MAX_ACTIONS    65536u
#define KS_KNBC_MAX_NAME_LEN   1024u
#define KS_KNBC_MAX_GLOBALS    65536u
#define KS_KNBC_MAX_CODE       (16u << 20)

// Domain separators for splitmix64 scrambling streams.
#define KS_DOM_OPCODE 0x4b4e42435f4f5053ull
#define KS_DOM_NUM    0x4b4e42435f4e554dull
#define KS_DOM_STR    0x4b4e42435f535452ull
#define KS_DOM_ACT    0x4b4e42435f414354ull

// ---------------------------------------------------------------------------
// Self-contained SHA-256 and HMAC-SHA256 (FIPS 180-4 / RFC 2104)

typedef struct {
    uint32_t state[8];
    uint64_t count_bits;
    uint8_t buf[64];
    size_t buf_len;
} KsSha256;

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static inline void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static void sha256_compress(KsSha256 *ctx, const uint8_t *block)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = rd_be32(block + (size_t)i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void sha256_init(KsSha256 *ctx)
{
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->count_bits = 0;
    ctx->buf_len = 0;
}

static void sha256_update(KsSha256 *ctx, const uint8_t *data, size_t len)
{
    if (len == 0) return;
    ctx->count_bits += (uint64_t)len * 8u;
    size_t i = 0;
    if (ctx->buf_len > 0) {
        size_t need = 64u - ctx->buf_len;
        size_t take = len < need ? len : need;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        i += take;
        if (ctx->buf_len == 64u) {
            sha256_compress(ctx, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (i + 64u <= len) {
        sha256_compress(ctx, data + i);
        i += 64u;
    }
    if (i < len) {
        size_t rem = len - i;
        memcpy(ctx->buf, data + i, rem);
        ctx->buf_len = rem;
    }
}

static void sha256_final(KsSha256 *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->count_bits;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        sha256_compress(ctx, ctx->buf);
        ctx->buf_len = 0;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    wr_be32(ctx->buf + 56, (uint32_t)(bits >> 32));
    wr_be32(ctx->buf + 60, (uint32_t)(bits));
    sha256_compress(ctx, ctx->buf);
    for (int i = 0; i < 8; i++) wr_be32(out + (size_t)i * 4, ctx->state[i]);
}

static void ct_memzero(void *p, size_t n)
{
    volatile uint8_t *vp = (volatile uint8_t *)p;
    for (size_t i = 0; i < n; i++) vp[i] = 0;
}

static void hmac_sha256_parts(const uint8_t *key, size_t key_len,
                              const uint8_t *p1, size_t len1,
                              const uint8_t *p2, size_t len2,
                              uint8_t out[32])
{
    uint8_t kblock[64];
    memset(kblock, 0, sizeof kblock);
    if (key_len > 64u) {
        KsSha256 kh;
        sha256_init(&kh);
        sha256_update(&kh, key, key_len);
        sha256_final(&kh, kblock);
        ct_memzero(&kh, sizeof kh);
    } else if (key_len > 0) {
        memcpy(kblock, key, key_len);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = kblock[i] ^ 0x36u;
        opad[i] = kblock[i] ^ 0x5cu;
    }

    uint8_t inner[32];
    KsSha256 ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, ipad, 64);
    if (len1 > 0) sha256_update(&ctx, p1, len1);
    if (len2 > 0) sha256_update(&ctx, p2, len2);
    sha256_final(&ctx, inner);

    sha256_init(&ctx);
    sha256_update(&ctx, opad, 64);
    sha256_update(&ctx, inner, 32);
    sha256_final(&ctx, out);

    ct_memzero(kblock, sizeof kblock);
    ct_memzero(ipad, sizeof ipad);
    ct_memzero(opad, sizeof opad);
    ct_memzero(inner, sizeof inner);
    ct_memzero(&ctx, sizeof ctx);
}

static int ct_memeq(const uint8_t *a, const uint8_t *b, size_t n)
{
    const volatile uint8_t *va = (const volatile uint8_t *)a;
    const volatile uint8_t *vb = (const volatile uint8_t *)b;
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (uint8_t)(va[i] ^ vb[i]);
    return diff == 0;
}

// ---------------------------------------------------------------------------
// Deterministic scrambling (splitmix64 + bijective opcode permutation)

static uint64_t splitmix64(uint64_t *x)
{
    uint64_t z = (*x += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

static void build_opcode_perm(uint32_t seed, uint8_t enc_op[256], uint8_t dec_op[256])
{
    for (int i = 0; i < 256; i++) enc_op[i] = (uint8_t)i;
    uint64_t st = ((uint64_t)seed << 32) ^ (uint64_t)seed ^ KS_DOM_OPCODE;
    for (int i = 255; i > 0; i--) {
        int j = (int)(splitmix64(&st) % (uint64_t)(i + 1));
        uint8_t tmp = enc_op[i];
        enc_op[i] = enc_op[j];
        enc_op[j] = tmp;
    }
    for (int i = 0; i < 256; i++) dec_op[enc_op[i]] = (uint8_t)i;
}

static void xor_stream_bytes(uint8_t *buf, size_t len, uint32_t seed, uint64_t domain, uint32_t index)
{
    uint64_t st = ((uint64_t)seed << 32) ^ (uint64_t)index ^ domain;
    size_t i = 0;
    while (i < len) {
        uint64_t w = splitmix64(&st);
        for (int b = 0; b < 8 && i < len; b++, i++) {
            buf[i] ^= (uint8_t)(w >> (b * 8));
        }
    }
}

// ---------------------------------------------------------------------------
// Little-endian wire helpers

static inline void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
}

static inline void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void wr_le64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}

static inline uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int32_t rd_lei32(const uint8_t *p)
{
    return (int32_t)rd_le32(p);
}

static inline uint64_t rd_le64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)p[i] << (i * 8));
    return v;
}

// ---------------------------------------------------------------------------
// Instruction length table (opcode byte + operand bytes)

static uint32_t opcode_size(uint8_t op)
{
    switch (op) {
    case KS_OPC_UNDEF:
    case KS_OPC_NULL:
    case KS_OPC_TRUE:
    case KS_OPC_FALSE:
    case KS_OPC_POP:
    case KS_OPC_DUP:
    case KS_OPC_DUP2:
    case KS_OPC_SET_INDEX:
    case KS_OPC_ADD:
    case KS_OPC_SUB:
    case KS_OPC_MUL:
    case KS_OPC_DIV:
    case KS_OPC_MOD:
    case KS_OPC_POW:
    case KS_OPC_SHL:
    case KS_OPC_SHR:
    case KS_OPC_USHR:
    case KS_OPC_BAND:
    case KS_OPC_BOR:
    case KS_OPC_BXOR:
    case KS_OPC_EQ:
    case KS_OPC_NE:
    case KS_OPC_LT:
    case KS_OPC_LE:
    case KS_OPC_GT:
    case KS_OPC_GE:
    case KS_OPC_NEG:
    case KS_OPC_POS:
    case KS_OPC_BNOT:
    case KS_OPC_NOT:
    case KS_OPC_INC:
    case KS_OPC_DEC:
    case KS_OPC_TOSTR:
    case KS_OPC_LENGTHOF:
    case KS_OPC_NOTEMPTY:
    case KS_OPC_REMOVE_INDEX:
    case KS_OPC_NEW_OBJECT:
    case KS_OPC_ENTRIES:
    case KS_OPC_RETURN:
    case KS_OPC_RETURN_UNDEF:
        return 1u;

    case KS_OPC_CAST:
        return 2u;

    case KS_OPC_GET_LOCAL:
    case KS_OPC_SET_LOCAL:
    case KS_OPC_GET_API:
    case KS_OPC_SET_API:
    case KS_OPC_API_REF:
        return 3u;

    case KS_OPC_CALL_API:
        return 4u;

    case KS_OPC_NUM:
    case KS_OPC_STR:
    case KS_OPC_GET_GLOBAL:
    case KS_OPC_SET_GLOBAL:
    case KS_OPC_GET_MEMBER:
    case KS_OPC_SET_MEMBER:
    case KS_OPC_ACTION_REF:
    case KS_OPC_JMP:
    case KS_OPC_JF:
    case KS_OPC_JF_KEEP:
    case KS_OPC_JT_KEEP:
    case KS_OPC_HASPROP:
    case KS_OPC_ADDTO:
    case KS_OPC_REMOVE_MEMBER:
    case KS_OPC_NEW_ARRAY:
    case KS_OPC_INIT_PROP:
        return 5u;

    case KS_OPC_CALL:
    case KS_OPC_CALL_VALUE:
        return 6u;

    case KS_OPC_GET_INDEX:
    case KS_OPC_CHECK_INDEX:
    case KS_OPC_LOOP:
        return 9u;

    case KS_OPC_FOREACH:
        return 11u;

    case KS_OPC_CALL_METHOD:
        return 14u;

    default:
        return 0u;
    }
}

// ---------------------------------------------------------------------------
// Serialization: KsProgram -> KNBC v1

static int add_size(size_t *acc, size_t n)
{
    if (*acc > SIZE_MAX - n) return 0;
    *acc += n;
    return 1;
}

size_t ks_program_serialize(const KsProgram *prog, const uint8_t *hmac_key, size_t key_len,
                            uint32_t scramble_seed, uint8_t *out, size_t cap)
{
    if (!prog) return 0;
    if (!hmac_key && key_len > 0) return 0;
    if (prog->side != KS_SIDE_CLIENT && prog->side != KS_SIDE_SERVER && prog->side != KS_SIDE_SHARED) return 0;
    if (prog->code_len == 0 || !prog->code) return 0;
    if (prog->num_count > 0 && !prog->nums) return 0;
    if (prog->str_count > 0 && !prog->strs) return 0;
    if (prog->action_count > 0 && !prog->actions) return 0;
    if (prog->num_count > KS_KNBC_MAX_NUMS || prog->str_count > KS_KNBC_MAX_STRS ||
        prog->action_count > KS_KNBC_MAX_ACTIONS || prog->global_count > KS_KNBC_MAX_GLOBALS ||
        prog->code_len > KS_KNBC_MAX_CODE) return 0;

    // Compute payload length.
    // Payload fixed header: side(1) + reserved(1) + init_locals(2) + init_code(4) +
    // global_count(4) + num_count(4) + str_count(4) + action_count(4) + code_len(4) = 28 bytes.
    size_t payload_len = 28u;
    if (!add_size(&payload_len, (size_t)prog->num_count * 8u)) return 0;

    size_t total_str_bytes = 0;
    for (uint32_t i = 0; i < prog->str_count; i++) {
        uint32_t slen = prog->strs[i].len;
        if (slen > 0 && !prog->strs[i].data) return 0;
        if (slen > KS_KNBC_MAX_ONE_STR) return 0;
        if (!add_size(&total_str_bytes, slen) || total_str_bytes > KS_KNBC_MAX_STR_BYTES) return 0;
        if (!add_size(&payload_len, 4u + (size_t)slen)) return 0;
    }

    for (uint32_t i = 0; i < prog->action_count; i++) {
        const char *name = prog->actions[i].name ? prog->actions[i].name : "";
        size_t nlen = strlen(name);
        if (nlen > KS_KNBC_MAX_NAME_LEN) return 0;
        // name_len(4) + name(nlen) + code(4) + params(2) + locals(2) + is_public(1)
        if (!add_size(&payload_len, 13u + nlen)) return 0;
    }

    if (!add_size(&payload_len, prog->code_len)) return 0;
    if (payload_len > UINT32_MAX || payload_len > SIZE_MAX - KS_KNBC_HEADER_SIZE) return 0;

    size_t total_size = (size_t)KS_KNBC_HEADER_SIZE + payload_len;
    if (!out || cap < total_size) return total_size;

    uint16_t flags = 0;
    if (scramble_seed != 0) flags |= KS_KNBC_FLAG_SCRAMBLED;
    if (hmac_key && key_len > 0) flags |= KS_KNBC_FLAG_SIGNED;

    // Write 48-byte container header (HMAC filled after payload).
    out[0] = KS_KNBC_MAGIC0;
    out[1] = KS_KNBC_MAGIC1;
    out[2] = KS_KNBC_MAGIC2;
    out[3] = KS_KNBC_MAGIC3;
    wr_le16(out + 4, (uint16_t)KS_KNBC_VERSION);
    wr_le16(out + 6, flags);
    wr_le32(out + 8, scramble_seed);
    wr_le32(out + 12, (uint32_t)payload_len);
    memset(out + 16, 0, 32);

    uint8_t *p = out + KS_KNBC_HEADER_SIZE;
    p[0] = (uint8_t)prog->side;
    p[1] = 0;
    wr_le16(p + 2, prog->init_locals);
    wr_le32(p + 4, prog->init_code);
    wr_le32(p + 8, prog->global_count);
    wr_le32(p + 12, prog->num_count);
    wr_le32(p + 16, prog->str_count);
    wr_le32(p + 20, prog->action_count);
    wr_le32(p + 24, prog->code_len);
    p += 28;

    // Numbers
    for (uint32_t i = 0; i < prog->num_count; i++) {
        uint64_t bits = 0;
        memcpy(&bits, &prog->nums[i], sizeof bits);
        wr_le64(p, bits);
        if (scramble_seed != 0) xor_stream_bytes(p, 8, scramble_seed, KS_DOM_NUM, i);
        p += 8;
    }

    // Strings
    for (uint32_t i = 0; i < prog->str_count; i++) {
        uint32_t slen = prog->strs[i].len;
        wr_le32(p, slen);
        p += 4;
        if (slen > 0) {
            memcpy(p, prog->strs[i].data, slen);
            if (scramble_seed != 0) xor_stream_bytes(p, slen, scramble_seed, KS_DOM_STR, i);
            p += slen;
        }
    }

    // Actions
    for (uint32_t i = 0; i < prog->action_count; i++) {
        const KsActionInfo *a = &prog->actions[i];
        const char *name = a->name ? a->name : "";
        uint32_t nlen = (uint32_t)strlen(name);
        wr_le32(p, nlen);
        p += 4;
        if (nlen > 0) {
            memcpy(p, name, nlen);
            if (scramble_seed != 0) xor_stream_bytes(p, nlen, scramble_seed, KS_DOM_ACT, i);
            p += nlen;
        }
        wr_le32(p, a->code);
        wr_le16(p + 4, a->params);
        wr_le16(p + 6, a->locals);
        p[8] = a->is_public ? 1u : 0u;
        p += 9;
    }

    // Bytecode instructions
    memcpy(p, prog->code, prog->code_len);
    if (scramble_seed != 0) {
        uint8_t enc_op[256], dec_op[256];
        build_opcode_perm(scramble_seed, enc_op, dec_op);
        uint32_t pc = 0;
        while (pc < prog->code_len) {
            uint8_t op = prog->code[pc];
            uint32_t sz = opcode_size(op);
            if (sz == 0 || sz > prog->code_len - pc) return 0;
            p[pc] = enc_op[op];
            pc += sz;
        }
    }

    // HMAC-SHA256 over header prefix (0..15) + payload
    if (flags & KS_KNBC_FLAG_SIGNED) {
        hmac_sha256_parts(hmac_key, key_len, out, 16, out + KS_KNBC_HEADER_SIZE, payload_len, out + 16);
    }

    return total_size;
}

// ---------------------------------------------------------------------------
// Verification and deserialization: KNBC v1 -> KsProgram

static void set_err(KsDiag *err, const char *msg)
{
    if (!err) return;
    err->line = 0;
    err->col = 0;
    snprintf(err->message, sizeof err->message, "%s", msg);
}

typedef struct {
    uint32_t entry;
    uint16_t locals;
} FnRegion;

static int cmp_region(const void *a, const void *b)
{
    uint32_t ea = ((const FnRegion *)a)->entry;
    uint32_t eb = ((const FnRegion *)b)->entry;
    return ea < eb ? -1 : ea > eb ? 1 : 0;
}

static inline int bit_get(const uint8_t *bits, uint32_t idx)
{
    return (bits[idx >> 3] >> (idx & 7u)) & 1;
}

static inline void bit_set(uint8_t *bits, uint32_t idx)
{
    bits[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
}

static int valid_jump_target(uint32_t next_pc, int32_t rel, uint32_t reg_start, uint32_t reg_end,
                             const uint8_t *insn_starts)
{
    int64_t target = (int64_t)next_pc + (int64_t)rel;
    if (target < (int64_t)reg_start || target >= (int64_t)reg_end) return 0;
    return bit_get(insn_starts, (uint32_t)target);
}

KsProgram *ks_program_verify_and_load(const uint8_t *buf, size_t len,
                                      const uint8_t *hmac_key, size_t key_len,
                                      KsDiag *err)
{
    if (!buf || len < KS_KNBC_HEADER_SIZE) {
        set_err(err, "Truncated KNBC header.");
        return NULL;
    }
    if (!hmac_key && key_len > 0) {
        set_err(err, "Invalid HMAC key parameter.");
        return NULL;
    }
    if (buf[0] != KS_KNBC_MAGIC0 || buf[1] != KS_KNBC_MAGIC1 ||
        buf[2] != KS_KNBC_MAGIC2 || buf[3] != KS_KNBC_MAGIC3) {
        set_err(err, "Invalid KNBC magic.");
        return NULL;
    }
    uint16_t version = rd_le16(buf + 4);
    if (version != KS_KNBC_VERSION) {
        set_err(err, "Unsupported KNBC version.");
        return NULL;
    }
    uint16_t flags = rd_le16(buf + 6);
    if ((flags & ~KS_KNBC_FLAG_MASK) != 0) {
        set_err(err, "Invalid KNBC flags.");
        return NULL;
    }
    uint32_t scramble_seed = rd_le32(buf + 8);
    int scrambled = (flags & KS_KNBC_FLAG_SCRAMBLED) != 0;
    if (scrambled != (scramble_seed != 0)) {
        set_err(err, "Inconsistent KNBC scramble flags.");
        return NULL;
    }
    uint32_t payload_len = rd_le32(buf + 12);
    if ((size_t)payload_len != len - KS_KNBC_HEADER_SIZE) {
        set_err(err, "Truncated or mismatched KNBC payload length.");
        return NULL;
    }

    int is_signed = (flags & KS_KNBC_FLAG_SIGNED) != 0;
    int has_key = (hmac_key != NULL && key_len > 0);
    if (is_signed && !has_key) {
        set_err(err, "Signed KNBC requires an HMAC key.");
        return NULL;
    }
    if (!is_signed && has_key) {
        set_err(err, "Unsigned KNBC rejected when HMAC key is provided.");
        return NULL;
    }
    if (is_signed) {
        uint8_t expected[32];
        hmac_sha256_parts(hmac_key, key_len, buf, 16, buf + KS_KNBC_HEADER_SIZE, payload_len, expected);
        if (!ct_memeq(buf + 16, expected, 32)) {
            set_err(err, "KNBC HMAC-SHA256 verification failed.");
            return NULL;
        }
    } else {
        static const uint8_t zeros[32] = {0};
        if (!ct_memeq(buf + 16, zeros, 32)) {
            set_err(err, "Unsigned KNBC has non-zero HMAC tag.");
            return NULL;
        }
    }

    const uint8_t *payload = buf + KS_KNBC_HEADER_SIZE;
    if (payload_len < 28u) {
        set_err(err, "Truncated KNBC program header.");
        return NULL;
    }

    uint8_t side_u8 = payload[0];
    uint8_t reserved = payload[1];
    if (side_u8 > (uint8_t)KS_SIDE_SHARED || reserved != 0) {
        set_err(err, "Invalid KNBC program metadata.");
        return NULL;
    }
    uint16_t init_locals = rd_le16(payload + 2);
    uint32_t init_code = rd_le32(payload + 4);
    uint32_t global_count = rd_le32(payload + 8);
    uint32_t num_count = rd_le32(payload + 12);
    uint32_t str_count = rd_le32(payload + 16);
    uint32_t action_count = rd_le32(payload + 20);
    uint32_t code_len = rd_le32(payload + 24);

    if (num_count > KS_KNBC_MAX_NUMS || str_count > KS_KNBC_MAX_STRS ||
        action_count > KS_KNBC_MAX_ACTIONS || global_count > KS_KNBC_MAX_GLOBALS ||
        code_len == 0 || code_len > KS_KNBC_MAX_CODE) {
        set_err(err, "KNBC section count exceeds safety limits.");
        return NULL;
    }
    if (init_code >= code_len) {
        set_err(err, "KNBC init_code out of bounds.");
        return NULL;
    }

    size_t off = 28u;
    size_t nums_bytes = (size_t)num_count * 8u;
    if (nums_bytes > payload_len - off) {
        set_err(err, "Truncated KNBC number pool.");
        return NULL;
    }

    KsProgram *prog = calloc(1, sizeof *prog);
    if (!prog) {
        set_err(err, "Out of memory.");
        return NULL;
    }
    prog->side = (KsSide)side_u8;
    prog->init_locals = init_locals;
    prog->init_code = init_code;
    prog->global_count = global_count;

    // Load numbers
    if (num_count > 0) {
        prog->nums = malloc((size_t)num_count * sizeof(double));
        if (!prog->nums) {
            ks_program_free(prog);
            set_err(err, "Out of memory.");
            return NULL;
        }
        prog->num_count = num_count;
        prog->num_cap = num_count;
        for (uint32_t i = 0; i < num_count; i++) {
            uint8_t tmp[8];
            memcpy(tmp, payload + off, 8);
            off += 8;
            if (scrambled) xor_stream_bytes(tmp, 8, scramble_seed, KS_DOM_NUM, i);
            uint64_t bits = rd_le64(tmp);
            memcpy(&prog->nums[i], &bits, sizeof(double));
        }
    }

    // Load strings
    if (str_count > 0) {
        prog->strs = calloc(str_count, sizeof(KsConstStr));
        if (!prog->strs) {
            ks_program_free(prog);
            set_err(err, "Out of memory.");
            return NULL;
        }
        prog->str_count = str_count;
        prog->str_cap = str_count;
        size_t total_str_bytes = 0;
        for (uint32_t i = 0; i < str_count; i++) {
            if (payload_len - off < 4u) {
                ks_program_free(prog);
                set_err(err, "Truncated KNBC string table.");
                return NULL;
            }
            uint32_t slen = rd_le32(payload + off);
            off += 4;
            if (slen > KS_KNBC_MAX_ONE_STR || slen > payload_len - off) {
                ks_program_free(prog);
                set_err(err, "Invalid or truncated KNBC string entry.");
                return NULL;
            }
            if (!add_size(&total_str_bytes, slen) || total_str_bytes > KS_KNBC_MAX_STR_BYTES) {
                ks_program_free(prog);
                set_err(err, "KNBC string pool exceeds byte limit.");
                return NULL;
            }
            char *sdata = malloc((size_t)slen + 1u);
            if (!sdata) {
                ks_program_free(prog);
                set_err(err, "Out of memory.");
                return NULL;
            }
            if (slen > 0) {
                memcpy(sdata, payload + off, slen);
                off += slen;
                if (scrambled) xor_stream_bytes((uint8_t *)sdata, slen, scramble_seed, KS_DOM_STR, i);
            }
            sdata[slen] = '\0';
            prog->strs[i].data = sdata;
            prog->strs[i].len = slen;
        }
    }

    // Load actions
    if (action_count > 0) {
        prog->actions = calloc(action_count, sizeof(KsActionInfo));
        if (!prog->actions) {
            ks_program_free(prog);
            set_err(err, "Out of memory.");
            return NULL;
        }
        prog->action_count = action_count;
        for (uint32_t i = 0; i < action_count; i++) {
            if (payload_len - off < 4u) {
                ks_program_free(prog);
                set_err(err, "Truncated KNBC action table.");
                return NULL;
            }
            uint32_t nlen = rd_le32(payload + off);
            off += 4;
            if (nlen > KS_KNBC_MAX_NAME_LEN || payload_len - off < (size_t)nlen + 9u) {
                ks_program_free(prog);
                set_err(err, "Invalid or truncated KNBC action entry.");
                return NULL;
            }
            char *name = malloc((size_t)nlen + 1u);
            if (!name) {
                ks_program_free(prog);
                set_err(err, "Out of memory.");
                return NULL;
            }
            if (nlen > 0) {
                memcpy(name, payload + off, nlen);
                off += nlen;
                if (scrambled) xor_stream_bytes((uint8_t *)name, nlen, scramble_seed, KS_DOM_ACT, i);
                if (memchr(name, '\0', nlen) != NULL) {
                    free(name);
                    ks_program_free(prog);
                    set_err(err, "Invalid NUL byte in KNBC action name.");
                    return NULL;
                }
            }
            name[nlen] = '\0';

            uint32_t acode = rd_le32(payload + off);
            uint16_t params = rd_le16(payload + off + 4);
            uint16_t locals = rd_le16(payload + off + 6);
            uint8_t is_public = payload[off + 8];
            off += 9;

            if (acode >= code_len || params > locals || is_public > 1u) {
                free(name);
                ks_program_free(prog);
                set_err(err, "Invalid KNBC action metadata.");
                return NULL;
            }
            prog->actions[i].name = name;
            prog->actions[i].code = acode;
            prog->actions[i].params = params;
            prog->actions[i].locals = locals;
            prog->actions[i].is_public = is_public;
        }
    }

    // Load bytecode
    if (payload_len - off != code_len) {
        ks_program_free(prog);
        set_err(err, "Truncated or trailing bytes in KNBC bytecode section.");
        return NULL;
    }
    prog->code = malloc(code_len);
    if (!prog->code) {
        ks_program_free(prog);
        set_err(err, "Out of memory.");
        return NULL;
    }
    memcpy(prog->code, payload + off, code_len);
    prog->code_len = code_len;
    prog->code_cap = code_len;

    // Pass 1: unscramble opcodes (if scrambled), mark instruction starts, validate opcodes & lengths
    uint8_t enc_op[256], dec_op[256];
    if (scrambled) build_opcode_perm(scramble_seed, enc_op, dec_op);

    uint8_t *insn_starts = calloc(((size_t)code_len + 7u) / 8u, 1);
    FnRegion *regions = malloc(((size_t)action_count + 1u) * sizeof(FnRegion));
    if (!insn_starts || !regions) {
        free(insn_starts);
        free(regions);
        ks_program_free(prog);
        set_err(err, "Out of memory.");
        return NULL;
    }

    uint32_t pc = 0;
    uint8_t last_op = KS_OPC__COUNT;
    while (pc < code_len) {
        bit_set(insn_starts, pc);
        uint8_t op = scrambled ? dec_op[prog->code[pc]] : prog->code[pc];
        if (op >= KS_OPC__COUNT) {
            free(insn_starts);
            free(regions);
            ks_program_free(prog);
            set_err(err, "Invalid opcode in KNBC bytecode.");
            return NULL;
        }
        prog->code[pc] = op;
        uint32_t sz = opcode_size(op);
        if (sz == 0 || sz > code_len - pc) {
            free(insn_starts);
            free(regions);
            ks_program_free(prog);
            set_err(err, "Truncated instruction in KNBC bytecode.");
            return NULL;
        }
        last_op = op;
        pc += sz;
    }

    if (last_op != KS_OPC_RETURN && last_op != KS_OPC_RETURN_UNDEF && last_op != KS_OPC_JMP) {
        free(insn_starts);
        free(regions);
        ks_program_free(prog);
        set_err(err, "KNBC bytecode does not end with a terminating instruction.");
        return NULL;
    }

    // Verify all entry points land on instruction boundaries and build sorted region map
    if (!bit_get(insn_starts, prog->init_code)) {
        free(insn_starts);
        free(regions);
        ks_program_free(prog);
        set_err(err, "KNBC init_code is not on an instruction boundary.");
        return NULL;
    }
    regions[0].entry = prog->init_code;
    regions[0].locals = prog->init_locals;
    for (uint32_t i = 0; i < action_count; i++) {
        if (!bit_get(insn_starts, prog->actions[i].code)) {
            free(insn_starts);
            free(regions);
            ks_program_free(prog);
            set_err(err, "KNBC action entry point is not on an instruction boundary.");
            return NULL;
        }
        regions[i + 1].entry = prog->actions[i].code;
        regions[i + 1].locals = prog->actions[i].locals;
    }
    size_t region_count = (size_t)action_count + 1u;
    qsort(regions, region_count, sizeof(FnRegion), cmp_region);
    if (regions[0].entry != 0) {
        free(insn_starts);
        free(regions);
        ks_program_free(prog);
        set_err(err, "KNBC bytecode has unreachable prefix before first entry point.");
        return NULL;
    }
    for (size_t i = 1; i < region_count; i++) {
        if (regions[i].entry == regions[i - 1].entry) {
            free(insn_starts);
            free(regions);
            ks_program_free(prog);
            set_err(err, "Duplicate entry point in KNBC bytecode.");
            return NULL;
        }
    }

    // Pass 2: validate every operand index, local slot, API id, region boundary, and jump target
    pc = 0;
    size_t cur_reg = 0;
    const char *vfail = NULL;
    while (pc < code_len && !vfail) {
        while (cur_reg + 1 < region_count && pc >= regions[cur_reg + 1].entry) cur_reg++;
        uint32_t reg_start = regions[cur_reg].entry;
        uint32_t reg_end = (cur_reg + 1 < region_count) ? regions[cur_reg + 1].entry : code_len;
        uint16_t fn_locals = regions[cur_reg].locals;
        uint8_t op = prog->code[pc];
        uint32_t sz = opcode_size(op);
        uint32_t next_pc = pc + sz;
        const uint8_t *arg = prog->code + pc + 1;

        // Every function region must terminate before falling into the next region.
        if (next_pc == reg_end && op != KS_OPC_RETURN && op != KS_OPC_RETURN_UNDEF && op != KS_OPC_JMP) {
            vfail = "KNBC function does not end with a terminating instruction.";
            break;
        }

        switch (op) {
        case KS_OPC_NUM:
            if (rd_le32(arg) >= prog->num_count) vfail = "KNBC constant number index out of bounds.";
            break;
        case KS_OPC_STR:
        case KS_OPC_GET_MEMBER:
        case KS_OPC_SET_MEMBER:
        case KS_OPC_HASPROP:
        case KS_OPC_ADDTO:
        case KS_OPC_REMOVE_MEMBER:
        case KS_OPC_INIT_PROP:
            if (rd_le32(arg) >= prog->str_count) vfail = "KNBC constant string index out of bounds.";
            break;
        case KS_OPC_GET_LOCAL:
        case KS_OPC_SET_LOCAL:
            if (rd_le16(arg) >= fn_locals) vfail = "KNBC local slot index out of bounds.";
            break;
        case KS_OPC_GET_GLOBAL:
        case KS_OPC_SET_GLOBAL:
            if (rd_le32(arg) >= prog->global_count) vfail = "KNBC global slot index out of bounds.";
            break;
        case KS_OPC_GET_API:
        case KS_OPC_SET_API:
        case KS_OPC_API_REF:
        case KS_OPC_CALL_API:
            if (rd_le16(arg) >= KS_API_COUNT) vfail = "KNBC API id out of bounds.";
            break;
        case KS_OPC_CALL:
        case KS_OPC_ACTION_REF:
            if (rd_le32(arg) >= prog->action_count) vfail = "KNBC action index out of bounds.";
            break;
        case KS_OPC_CALL_VALUE:
            if (rd_le32(arg + 1) >= prog->str_count) vfail = "KNBC call-value text index out of bounds.";
            break;
        case KS_OPC_CALL_METHOD:
            if (rd_le32(arg) >= prog->str_count) vfail = "KNBC method name index out of bounds.";
            break;
        case KS_OPC_JMP:
        case KS_OPC_JF:
        case KS_OPC_JF_KEEP:
        case KS_OPC_JT_KEEP:
            if (!valid_jump_target(next_pc, rd_lei32(arg), reg_start, reg_end, insn_starts))
                vfail = "KNBC jump target out of bounds or misaligned.";
            break;
        case KS_OPC_CAST: {
            uint8_t base = arg[0];
            if (base != KS_T_NUM && base != KS_T_STR && base != KS_T_BOOL && base != KS_T_OBJ)
                vfail = "KNBC cast target type invalid.";
            break;
        }
        case KS_OPC_NEW_ARRAY:
            if (rd_le32(arg) > KS_MAX_ARR_LEN) vfail = "KNBC array literal size exceeds limit.";
            break;
        case KS_OPC_FOREACH: {
            uint16_t s_arr = rd_le16(arg);
            uint16_t s_idx = rd_le16(arg + 2);
            uint16_t s_var = rd_le16(arg + 4);
            int32_t exit_rel = rd_lei32(arg + 6);
            if (s_arr >= fn_locals || s_idx >= fn_locals || s_var >= fn_locals)
                vfail = "KNBC foreach local slot out of bounds.";
            else if (!valid_jump_target(next_pc, exit_rel, reg_start, reg_end, insn_starts))
                vfail = "KNBC foreach exit target out of bounds or misaligned.";
            break;
        }
        default:
            break;
        }
        pc = next_pc;
    }

    free(insn_starts);
    free(regions);

    if (vfail) {
        ks_program_free(prog);
        set_err(err, vfail);
        return NULL;
    }
    return prog;
}
