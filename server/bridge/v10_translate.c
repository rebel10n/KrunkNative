/*
 * v10_translate.c - the Krunker v10 <-> KrunkerBox native packet mappings (see v10_translate.h).
 *
 * Each function is the C form of a function of net-bridge/v10Translate.ts, with the same field
 * order, the same arguments and the same stop reasons. The byte offsets are the NetXxxPacket
 * layouts that the TS comments name (shared/include/shared.h); the tests replay the TS fixtures.
 *
 * JavaScript semantics the TS relies on are kept where a value can carry them: Number(x) of an
 * unknown value (js_num), truthiness (js_truthy), `x || 1` (js_or1), Math.round (js_round),
 * ToInt32 for `n | 0` (js_int32), and the sanitised UTF-8 of Buffer.toString("utf8") (text fields
 * become UTF-8 with each invalid byte replaced by U+FFFD; Node replaces maximal subparts, so a
 * damaged multi-byte sequence can differ by a replacement character).
 */
#include "v10_translate.h"
#include "net_ext.h" /* NET_EXT_ENTITY_* (the entity records) */
#include "live_trade.h" /* NetTradeResponsePacket, NetTradeItemPacket, NetTradeCurrencyStatePacket, NetTradeChatLinePacket */
#include "ai.h"      /* NetAIRemovePacket, NetAIAnimPacket */
#include "social_v7.h" /* NetSprayV7Packet */
#include "ks_net.h"  /* KS_NET_ID_MAX, KsNetChunkHeader */

#include "krunker_maps.h" /* KRUNKER_OFFICIAL_MAPS: the official list an official map's INIT is numbered by */
#include "progression.h" /* g_progression_medals: the names of the END_MEDALS medals */
#include "network_sounds.h" /* config.networkSounds: the ids "s" / "so" / "sso" carry */
#include "mode_columns.h" /* each mode's teams, endStats and leaderStats */
#include "shared.h" /* NET_PROTOCOL_MAJOR / MINOR / PATCH, NET_HELLO_RULESETS: the HELLO this bridge sends */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define V10_MAX_CHUNKS_TOTAL ((size_t)128 * 1024 * 1024) /* a map or config text this large is refused */

/* ---- native packet field readers (little endian; the callers check the lengths) */

static int32_t rd_i32(const uint8_t *p, size_t at) {
    return (int32_t)((uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24);
}
static uint32_t rd_u32(const uint8_t *p, size_t at) {
    return (uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24;
}
static uint16_t rd_u16(const uint8_t *p, size_t at) { return (uint16_t)(p[at] | p[at + 1] << 8); }
static int16_t rd_i16(const uint8_t *p, size_t at) { return (int16_t)rd_u16(p, at); }
static double rd_f32(const uint8_t *p, size_t at) {
    uint32_t u = rd_u32(p, at);
    float f;
    memcpy(&f, &u, sizeof f);
    return (double)f;
}
static double rd_f64(const uint8_t *p, size_t at) {
    const uint64_t u = (uint64_t) rd_u32(p, at) | (uint64_t) rd_u32(p, at + 4) << 32;
    double d;
    memcpy(&d, &u, sizeof d);
    return d;
}
static void wr_i32(uint8_t *p, size_t at, int64_t v) {
    const uint32_t u = (uint32_t)v; /* the low 32 bits: Buffer.writeInt32LE for an int32 value */
    p[at] = (uint8_t)u;
    p[at + 1] = (uint8_t)(u >> 8);
    p[at + 2] = (uint8_t)(u >> 16);
    p[at + 3] = (uint8_t)(u >> 24);
}
static void wr_f32(uint8_t *p, size_t at, double v) {
    const float f = (float)v;
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    wr_i32(p, at, (int64_t)u);
}

/* The length of the NUL-terminated field of `size` bytes at `at` (TS: str / cText): the bytes up to
 * the first NUL inside the field, or the whole field. Bounded by the packet's length n. */
static size_t field_len(const uint8_t *p, size_t n, size_t at, size_t size) {
    size_t end = at + size;
    if (end > n) end = n;
    size_t i = at;
    while (i < end && p[i]) i++;
    return i - at;
}

/* ---- UTF-8 (Buffer.toString("utf8") replaces each invalid byte with U+FFFD) */

static int is_cont(uint8_t b) { return (b & 0xC0) == 0x80; }

/* The length of the valid UTF-8 sequence at s (n bytes available), 0 when there is none at s. */
static size_t utf8_seq(const uint8_t *s, size_t n) {
    const uint8_t c = s[0];
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) return n >= 2 && is_cont(s[1]) ? 2 : 0;
    if (c >= 0xE0 && c <= 0xEF) {
        if (n < 3 || !is_cont(s[1]) || !is_cont(s[2])) return 0;
        if (c == 0xE0 && s[1] < 0xA0) return 0;
        if (c == 0xED && s[1] > 0x9F) return 0;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (n < 4 || !is_cont(s[1]) || !is_cont(s[2]) || !is_cont(s[3])) return 0;
        if (c == 0xF0 && s[1] < 0x90) return 0;
        if (c == 0xF4 && s[1] > 0x8F) return 0;
        return 4;
    }
    return 0;
}

/* Copies s[0..n) into dst as valid UTF-8 (dst needs 3 * n bytes); returns the length. */
static size_t utf8_sanitize(const uint8_t *s, size_t n, uint8_t *dst) {
    size_t i = 0, o = 0;
    while (i < n) {
        const size_t len = utf8_seq(s + i, n - i);
        if (len == 0) {
            dst[o++] = 0xEF; /* U+FFFD */
            dst[o++] = 0xBF;
            dst[o++] = 0xBD;
            i++;
            continue;
        }
        memcpy(dst + o, s + i, len);
        o += len;
        i += len;
    }
    return o;
}

/* The code point at s (valid UTF-8 after utf8_sanitize, avail bytes left) and its length. */
static uint32_t cp_at(const uint8_t *s, size_t avail, size_t *len) {
    const size_t l = utf8_seq(s, avail);
    *len = l ? l : 1;
    if (l == 0) return 0xFFFD;
    if (l == 1) return s[0];
    if (l == 2) return ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
    if (l == 3) return ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    return ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) | ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
}

/* JavaScript's String.prototype.trim whitespace (WhiteSpace and LineTerminator). */
static int js_is_space(uint32_t cp) {
    switch (cp) {
    case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
    case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
        return 1;
    default:
        return cp >= 0x2000 && cp <= 0x200A;
    }
}

/* ---- JavaScript value semantics over the decoded KrunkerValue (NULL is undefined) */

static int ascii_space(uint8_t c) { return c == ' ' || (c >= 0x09 && c <= 0x0D); }

/* Number(string): the whole string is a decimal or hex literal, Infinity, or blank (0); else NaN. */
static double js_str_to_num(const uint8_t *s, size_t n) {
    size_t a = 0, b = n;
    while (a < b && ascii_space(s[a])) a++;
    while (b > a && ascii_space(s[b - 1])) b--;
    if (a == b) return 0;
    char buf[128];
    if (b - a >= sizeof buf) return NAN;
    memcpy(buf, s + a, b - a);
    buf[b - a] = 0;
    if (!strcmp(buf, "Infinity") || !strcmp(buf, "+Infinity")) return INFINITY;
    if (!strcmp(buf, "-Infinity")) return -INFINITY;
    if (buf[0] == '0' && (buf[1] == 'x' || buf[1] == 'X')) {
        if (buf[2] == 0) return NAN;
        double v = 0;
        for (const char *h = buf + 2; *h; h++) {
            if (!isxdigit((unsigned char)*h)) return NAN;
            v = v * 16 + (isdigit((unsigned char)*h) ? *h - '0' : (tolower((unsigned char)*h) - 'a' + 10));
        }
        return v;
    }
    /* decimal literal: [+-] digits [. digits] [e [+-] digits], at least one digit in the mantissa */
    const char *q = buf;
    if (*q == '+' || *q == '-') q++;
    int digits = 0;
    while (isdigit((unsigned char)*q)) q++, digits++;
    if (*q == '.') {
        q++;
        while (isdigit((unsigned char)*q)) q++, digits++;
    }
    if (digits == 0) return NAN;
    if (*q == 'e' || *q == 'E') {
        q++;
        if (*q == '+' || *q == '-') q++;
        int ed = 0;
        while (isdigit((unsigned char)*q)) q++, ed++;
        if (ed == 0) return NAN;
    }
    if (*q) return NAN;
    return strtod(buf, NULL);
}

/* parseFloat(string): the longest decimal prefix (after leading whitespace); NaN when there is none. */
static double js_parse_float(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n && ascii_space(s[i])) i++;
    const size_t start = i;
    if (i < n && (s[i] == '+' || s[i] == '-')) i++;
    if (n - i >= 8 && !memcmp(s + i, "Infinity", 8)) return s[start] == '-' ? -INFINITY : INFINITY;
    size_t digits = 0;
    while (i < n && isdigit(s[i])) i++, digits++;
    if (i < n && s[i] == '.') {
        size_t j = i + 1, fd = 0;
        while (j < n && isdigit(s[j])) j++, fd++;
        if (digits + fd > 0) {
            i = j;
            digits += fd;
        }
    }
    if (digits == 0) return NAN;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        size_t j = i + 1, ed = 0;
        if (j < n && (s[j] == '+' || s[j] == '-')) j++;
        while (j < n && isdigit(s[j])) j++, ed++;
        if (ed > 0) i = j;
    }
    char buf[128];
    if (i - start >= sizeof buf) return NAN;
    memcpy(buf, s + start, i - start);
    buf[i - start] = 0;
    return strtod(buf, NULL);
}

/* parseInt(string) with no radix: leading whitespace, a sign, then the longest run of decimal digits (hex digits
 * after a 0x prefix); NaN when no digit follows. */
static double js_parse_int(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n && ascii_space(s[i])) i++;
    double sign = 1;
    if (i < n && (s[i] == '+' || s[i] == '-')) sign = s[i++] == '-' ? -1 : 1;
    int hex = 0;
    if (n - i >= 2 && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) hex = 1, i += 2;
    double v = 0;
    size_t digits = 0;
    for (; i < n && (hex ? isxdigit(s[i]) : isdigit(s[i])); i++, digits++)
        v = v * (hex ? 16 : 10) + (isdigit(s[i]) ? s[i] - '0' : tolower(s[i]) - 'a' + 10);
    return digits ? sign * v : NAN;
}

/* Number(v) for the values a client sends (undefined: NaN). */
static double js_num(const KrunkerValue *v) {
    if (!v) return NAN;
    switch ((KrunkerValueType)v->type) {
    case KRUNKER_NIL: return 0;
    case KRUNKER_BOOL: return v->u.boolean ? 1 : 0;
    case KRUNKER_NUM: return v->u.num;
    case KRUNKER_STR: return js_str_to_num((const uint8_t *)v->u.str, v->len);
    case KRUNKER_ARRAY:
        /* Number([x]) is Number(String(x)): a one-item array of a number, a string or null */
        if (v->len == 0) return 0;
        if (v->len == 1) {
            const KrunkerValue *x = &v->u.items[0];
            if (x->type == KRUNKER_NIL) return 0;
            if (x->type == KRUNKER_NUM) return x->u.num;
            if (x->type == KRUNKER_STR) return js_str_to_num((const uint8_t *)x->u.str, x->len);
        }
        return NAN;
    default: return NAN;
    }
}

/* Truthiness: 0, NaN, "", null, undefined and false are falsy; objects and arrays are truthy. */
static int js_truthy(const KrunkerValue *v) {
    if (!v) return 0;
    switch ((KrunkerValueType)v->type) {
    case KRUNKER_NIL: return 0;
    case KRUNKER_BOOL: return v->u.boolean != 0;
    case KRUNKER_NUM: return v->u.num != 0 && !isnan(v->u.num);
    case KRUNKER_STR: return v->len > 0;
    default: return 1;
    }
}

int v10_truthy(const KrunkerValue *v) { return js_truthy(v); }

/* ToInt32 (`n | 0`). */
static int32_t js_int32(double d) {
    if (!isfinite(d)) return 0;
    double m = fmod(trunc(d), 4294967296.0);
    if (m < 0) m += 4294967296.0;
    return (int32_t)(uint32_t)m;
}

/* Number.isInteger(n) && n >= 0 ? n : -1 (storeIndex / cosmeticIndex). */
static int64_t index_of(const KrunkerValue *v) {
    const double n = js_num(v);
    if (isfinite(n) && n == floor(n) && n >= 0) return n >= 9.2e18 ? INT64_MAX : (int64_t)n;
    return -1;
}

/* A loadout slot of ENTER_GAME: v10.0.7 sends an owned copy as "<copyId>#<index>" (iîìîiìï, deob-10.0.7.js:24381-24383;
 * ENTER_GAME sends the saved values as they are, :215052) and its server splits it with iïiíiïí (:24362-24380):
 * skinId = parseInt(the part before '#'), skinIndex = parseInt(the part after it). Any other value is a plain index
 * (index_of). The store index (-1 none) and, through `copy`, the copy id (0: a plain index or no item). */
static int64_t slot_index(const KrunkerValue *v, int32_t *copy) {
    if (copy) *copy = 0;
    if (!v || v->type != KRUNKER_STR) return index_of(v);
    const uint8_t *s = (const uint8_t *)v->u.str;
    const uint8_t *hash = memchr(s, '#', v->len);
    if (!hash) return index_of(v);
    const size_t at = (size_t)(hash - s);
    const double ind = js_parse_int(hash + 1, v->len - at - 1), id = js_parse_int(s, at);
    if (!isfinite(ind) || ind < 0) return -1;
    if (copy && isfinite(id) && id >= 1 && id <= INT32_MAX) *copy = (int32_t)id;
    return ind >= 9.2e18 ? INT64_MAX : (int64_t)ind;
}

/* int32(value, fallback): Number(value) | 0 when finite, else the fallback. */
static int64_t int32_or(const KrunkerValue *v, int64_t fallback) {
    const double n = js_num(v);
    return isfinite(n) ? js_int32(n) : fallback;
}

/* Math.round (ties toward +Infinity). */
static double js_round(double x) {
    const double f = floor(x);
    return (x - f >= 0.5) ? f + 1 : f;
}
static double r1(double n) { return js_round(n * 10) / 10; }
static double r2(double n) { return js_round(n * 100) / 100; }
/* x || 1 */
static double or1(double x) { return (x == 0 || isnan(x)) ? 1 : x; }

/* ---- the v10 output arena */

struct V10Block {
    V10Block *next;
    size_t cap, used;
};
#define V10_BLOCK_DATA(b) ((uint8_t *)((b) + 1))

void *v10_arena(V10Out *o, size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (!o->blocks || o->blocks->cap - o->blocks->used < n) {
        const size_t cap = n > 4096 ? n : 4096;
        V10Block *b = malloc(sizeof(V10Block) + cap);
        if (!b) {
            o->oom = 1;
            return NULL;
        }
        b->next = o->blocks;
        b->cap = cap;
        b->used = 0;
        o->blocks = b;
    }
    void *p = V10_BLOCK_DATA(o->blocks) + o->blocks->used;
    o->blocks->used += n;
    memset(p, 0, n);
    return p;
}

void v10_out_init(V10Out *o) { memset(o, 0, sizeof *o); }

void v10_out_free(V10Out *o) {
    for (V10Block *b = o->blocks; b;) {
        V10Block *next = b->next;
        free(b);
        b = next;
    }
    free(o->msgs);
    memset(o, 0, sizeof *o);
}

int v10_push(V10Out *o, const char *label, const KrunkerValue *args, uint32_t argc) {
    if (o->count == o->cap) {
        const size_t cap = o->cap ? o->cap * 2 : 8;
        V10Msg *m = realloc(o->msgs, cap * sizeof *m);
        if (!m) {
            o->oom = 1;
            return -1;
        }
        o->msgs = m;
        o->cap = cap;
    }
    KrunkerValue *copy = NULL;
    if (argc) {
        copy = v10_arena(o, argc * sizeof *copy);
        if (!copy) return -1;
        memcpy(copy, args, argc * sizeof *copy);
    }
    o->msgs[o->count++] = (V10Msg){.label = label, .args = copy, .argc = argc};
    return 0;
}

KrunkerValue v10_arr(V10Out *o, const KrunkerValue *items, uint32_t n) {
    KrunkerValue *copy = NULL;
    if (n) {
        copy = v10_arena(o, n * sizeof *copy);
        if (!copy) return KRUNKER_V_NIL;
        memcpy(copy, items, n * sizeof *copy);
    }
    return KRUNKER_V_ARRAY(copy, n);
}

KrunkerValue v10_obj(V10Out *o, const char *const *keys, const KrunkerValue *vals, uint32_t n) {
    KrunkerValue *kv = n ? v10_arena(o, 2 * (size_t)n * sizeof *kv) : NULL;
    if (n && !kv) return KRUNKER_V_NIL;
    for (uint32_t i = 0; i < n; i++) {
        kv[2 * i] = KRUNKER_V_STR(keys[i]);
        kv[2 * i + 1] = vals[i];
    }
    return KRUNKER_V_MAP(kv, n);
}

KrunkerValue v10_text(V10Out *o, const uint8_t *s, size_t n) {
    uint8_t *dst = v10_arena(o, 3 * n + 1);
    if (!dst) return KRUNKER_V_NIL;
    const size_t len = utf8_sanitize(s, n, dst);
    return KRUNKER_V_STRN((const char *)dst, len);
}

/* A text field of a packet: sanitised UTF-8 of the NUL-terminated field, copied into the arena. */
static KrunkerValue field_text(V10Out *o, const uint8_t *p, size_t n, size_t at, size_t size) {
    return v10_text(o, p + at, field_len(p, n, at, size));
}

/* The same field into a NUL-terminated buffer of the sanitised text (cap >= 3 * size + 1). */
static void field_copy(const uint8_t *p, size_t n, size_t at, size_t size, char *dst) {
    uint8_t tmp[3 * 128];
    const size_t len = field_len(p, n, at, size);
    const size_t clean = utf8_sanitize(p + at, len, tmp);
    memcpy(dst, tmp, clean);
    dst[clean] = 0;
}

void v10_hello_payload(uint8_t out[V10_HELLO_PAYLOAD_SIZE]) {
    /* Announce patch 7 (NET_PROTOCOL_PATCH_SOUND_V2) rather than patch 8 (NET_PROTOCOL_PATCH_STATE_DELTA):
     * v10_bridge translates NET_PACKET_STATE + NET_EXT_PLAYER_SYNC into v10 "k" frames, not NET_PACKET_STATE_DELTA (37). */
    out[0] = NET_PROTOCOL_MAJOR;
    out[1] = NET_PROTOCOL_MINOR;
    out[2] = NET_PROTOCOL_PATCH_SOUND_V2;
    out[3] = NET_HELLO_RULESETS;
}

/* ---- client -> bridge */

/* ENT (V9) layout (shared.h NetEntPacket): class @0, secondary @4, cosmetics @8 (7 int32: skin colour,
 * hair colour, hat, back, waist, face, dye), spectate @36, slid_cont @37, spray @38, skins @42 (3 int32),
 * lag_comp @54 (float), attach @58, challMode @62, anonMode @63, v7 cosmetics @64 (9 int32: head, back,
 * shoe, pet, wrist, charm[2], player card, badge), show_badges @100. */
enum {
    EN_CLASS = 0, EN_SPRAY = 1, EN_SKINS = 2, EN_HAT = 3, EN_BODY = 4, EN_SECONDARY = 5, EN_SPECTATE = 6,
    EN_CHALLENGE = 7, EN_MELEE = 9, EN_SKIN_COLOR = 10, EN_LAG_COMP = 11, EN_ATTACH = 12, EN_DYE = 14,
    EN_SHOE = 15, EN_WAIST = 16, EN_HAIR = 17, EN_ANON = 19, EN_FACE = 20, EN_PET = 21, EN_VERIFIED = 22,
    EN_PREMIUM = 23, EN_CUSTOM_BADGE = 24, EN_WRIST = 25, EN_CHARMS = 29, EN_BACK = 30, EN_HEAD = 31,
    EN_PLAYER_CARD = 32, EN_RANK_BADGE = 33,
};
#define EN_LENGTH_MIN (EN_SHOE + 1)
#define ENT_COSMETICS_AT 8
#define ENT_SPECTATE_AT 36
#define ENT_SPRAY_AT 38
#define ENT_SKINS_AT 42
#define ENT_LAG_COMP_AT 54
#define ENT_ATTACH_AT 58
#define ENT_CHALL_AT 62
#define ENT_ANON_AT 63
#define ENT_V9_COSMETICS_AT 64
#define ENT_SHOW_BADGES_AT 100
_Static_assert(ENT_SHOW_BADGES_AT + 1 == V10_ENT_SIZE, "the V9 ENT size");

static const int64_t SKIN_COLORS[V10_SKIN_COLORS_N] = {0x805c4a, 0xa77860, 0xd38d6f, 0xcc997e, 0xedbfa6};

/* skinColorFromIndex */
static int64_t skin_color_from_index(const KrunkerValue *v) {
    const double i = js_num(v);
    if (isfinite(i) && i == floor(i) && i >= 0 && i < V10_SKIN_COLORS_N) return SKIN_COLORS[(int)i];
    return -1;
}

/* skinIndexFromColor: the table index of a colour, 0 when it is not in the table. */
static int64_t skin_index_from_color(int64_t color) {
    for (int i = 0; i < V10_SKIN_COLORS_N; i++)
        if (SKIN_COLORS[i] == color) return i;
    return 0;
}

static int hex_digit(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* hairColorFromKrunker: a number > 0 as is, or "#rrggbb" / "rrggbb" (any case); else -1. */
static int64_t hair_color_from_krunker(const KrunkerValue *v) {
    if (v && v->type == KRUNKER_NUM) return v->u.num > 0 ? js_int32(v->u.num) : -1;
    const uint8_t *s = NULL;
    size_t n = 0;
    if (v && v->type == KRUNKER_STR) {
        s = (const uint8_t *)v->u.str;
        n = v->len;
    } else if (v && v->type == KRUNKER_ARRAY && v->len == 1 && v->u.items[0].type == KRUNKER_STR) {
        s = (const uint8_t *)v->u.items[0].u.str; /* String([text]) is the text */
        n = v->u.items[0].len;
    }
    if (!s) return -1;
    if (n == 7 && s[0] == '#') {
        s++;
        n--;
    }
    if (n != 6) return -1;
    int64_t c = 0;
    for (size_t i = 0; i < 6; i++) {
        const int d = hex_digit(s[i]);
        if (d < 0) return -1;
        c = c * 16 + d;
    }
    return c;
}

/* lagCompFromEnt: parseFloat of a string, Number of anything else; 1 when missing or not finite. */
static double lag_comp_from_ent(const KrunkerValue *v) {
    if (!v || v->type == KRUNKER_NIL || (v->type == KRUNKER_STR && v->len == 0)) return 1;
    const double lc = v->type == KRUNKER_STR ? js_parse_float((const uint8_t *)v->u.str, v->len) : js_num(v);
    return isfinite(lc) ? lc : 1;
}

/* An item of a JS array value, or NULL (undefined) past its end or for a non-array. */
static const KrunkerValue *item_of(const KrunkerValue *arr, uint32_t i) {
    if (!arr || arr->type != KRUNKER_ARRAY || i >= arr->len) return NULL;
    return &arr->u.items[i];
}

int v10_encode_enter(const KrunkerValue *en, uint8_t out[V10_ENT_SIZE]) {
    if (!en || en->type != KRUNKER_ARRAY || en->len < EN_LENGTH_MIN) return 0;
    memset(out, 0, V10_ENT_SIZE);
#define IT(i) item_of(en, (i))
    wr_i32(out, 0, int32_or(IT(EN_CLASS), 0));
    wr_i32(out, 4, int32_or(IT(EN_SECONDARY), -1));

    /* cosmeticsFromEnt: the Krunker ent slots (3 hat, 4 back, 10 skinColIndex, 14 dye, 17 waist, 18 hairCol, 21 face) */
    const int64_t skin_color = skin_color_from_index(IT(EN_SKIN_COLOR));
    const int64_t hair_color = hair_color_from_krunker(IT(EN_HAIR));
    wr_i32(out, ENT_COSMETICS_AT + 0, skin_color);
    wr_i32(out, ENT_COSMETICS_AT + 4, hair_color);
    wr_i32(out, ENT_COSMETICS_AT + 8, slot_index(IT(EN_HAT), NULL));
    wr_i32(out, ENT_COSMETICS_AT + 12, slot_index(IT(EN_BODY), NULL));
    wr_i32(out, ENT_COSMETICS_AT + 16, slot_index(IT(EN_WAIST), NULL));
    wr_i32(out, ENT_COSMETICS_AT + 20, slot_index(IT(EN_FACE), NULL));
    wr_i32(out, ENT_COSMETICS_AT + 24, slot_index(IT(EN_DYE), NULL));

    out[ENT_SPECTATE_AT] = js_truthy(IT(EN_SPECTATE)) ? 1 : 0;
    out[ENT_SPECTATE_AT + 1] = 1; /* slidCont: not in the v10 array, the setting's default */
    wr_i32(out, ENT_SPRAY_AT, int32_or(IT(EN_SPRAY), 0));

    /* skinsFromKrunker: [2] = [primary, secondary] and [9] = meleeIndex */
    wr_i32(out, ENT_SKINS_AT + 0, slot_index(item_of(IT(EN_SKINS), 0), NULL));
    wr_i32(out, ENT_SKINS_AT + 4, slot_index(item_of(IT(EN_SKINS), 1), NULL));
    wr_i32(out, ENT_SKINS_AT + 8, slot_index(IT(EN_MELEE), NULL));
    wr_f32(out, ENT_LAG_COMP_AT, lag_comp_from_ent(IT(EN_LAG_COMP)));

    wr_i32(out, ENT_ATTACH_AT, int32_or(IT(EN_ATTACH), -1));
    out[ENT_CHALL_AT] = js_truthy(IT(EN_CHALLENGE)) ? 1 : 0;
    out[ENT_ANON_AT] = js_truthy(IT(EN_ANON)) ? 1 : 0;

    const KrunkerValue *charms = IT(EN_CHARMS);
    const int64_t v7[9] = {
        slot_index(IT(EN_HEAD), NULL),        slot_index(IT(EN_BACK), NULL),  slot_index(IT(EN_SHOE), NULL),
        slot_index(IT(EN_PET), NULL),         slot_index(IT(EN_WRIST), NULL), slot_index(item_of(charms, 0), NULL),
        slot_index(item_of(charms, 1), NULL), slot_index(IT(EN_PLAYER_CARD), NULL), -1, /* badge: the server takes the account's */
    };
    for (int i = 0; i < 9; i++) wr_i32(out, ENT_V9_COSMETICS_AT + 4 * (size_t)i, v7[i]);
    /* PLAYER_SHOW_BADGE_*: verified 0x01, premium 0x02, rank 0x04 (ent[33], deob-10.0.7.js:215052), custom 0x08 */
    out[ENT_SHOW_BADGES_AT] = (js_truthy(IT(EN_VERIFIED)) ? 0x01 : 0) | (js_truthy(IT(EN_PREMIUM)) ? 0x02 : 0) |
                              (js_truthy(IT(EN_RANK_BADGE)) ? 0x04 : 0) | (js_truthy(IT(EN_CUSTOM_BADGE)) ? 0x08 : 0);
#undef IT
    return 1;
}

int v10_encode_skin_copy_ids(const KrunkerValue *en, uint8_t out[V10_SKIN_COPY_IDS_SIZE]) {
    if (!en || en->type != KRUNKER_ARRAY || en->len < EN_LENGTH_MIN) return 0;
    _Static_assert(V10_SKIN_COPY_IDS_SIZE == NET_EXT_HEADER_SIZE + sizeof(NetSkinCopyIdsPacket), "the EXT body is NetSkinCopyIdsPacket");
    memset(out, 0, V10_SKIN_COPY_IDS_SIZE);
    out[0] = (uint8_t)(NET_EXT_KN_SKIN_COPY_IDS & 0xFF);
    out[1] = (uint8_t)(NET_EXT_KN_SKIN_COPY_IDS >> 8);
    const KrunkerValue *charms = item_of(en, EN_CHARMS), *skins = item_of(en, EN_SKINS);
    /* the ENT slots of v10_encode_enter, in SKIN_COPY_SLOT order */
    const KrunkerValue *slot[SKIN_COPY_SLOTS] = {
        [SKIN_COPY_SLOT_PRIMARY] = item_of(skins, 0), [SKIN_COPY_SLOT_SECONDARY] = item_of(skins, 1),
        [SKIN_COPY_SLOT_MELEE] = item_of(en, EN_MELEE), [SKIN_COPY_SLOT_HAT] = item_of(en, EN_HAT),
        [SKIN_COPY_SLOT_BODY] = item_of(en, EN_BODY), [SKIN_COPY_SLOT_WAIST] = item_of(en, EN_WAIST),
        [SKIN_COPY_SLOT_FACE] = item_of(en, EN_FACE), [SKIN_COPY_SLOT_DYE] = item_of(en, EN_DYE),
        [SKIN_COPY_SLOT_HEAD] = item_of(en, EN_HEAD), [SKIN_COPY_SLOT_BACK] = item_of(en, EN_BACK),
        [SKIN_COPY_SLOT_SHOE] = item_of(en, EN_SHOE), [SKIN_COPY_SLOT_PET] = item_of(en, EN_PET),
        [SKIN_COPY_SLOT_WRIST] = item_of(en, EN_WRIST), [SKIN_COPY_SLOT_CHARM1] = item_of(charms, 0),
        [SKIN_COPY_SLOT_CHARM2] = item_of(charms, 1), [SKIN_COPY_SLOT_CARD] = item_of(en, EN_PLAYER_CARD),
    };
    for (int k = 0; k < SKIN_COPY_SLOTS; k++) {
        int32_t copy = 0;
        const int64_t ind = slot_index(slot[k], &copy);
        const int64_t skin = ind >= 0 && ind <= INT32_MAX ? ind : -1;
        wr_i32(out, NET_EXT_HEADER_SIZE + 4 * (size_t)k, skin);
        wr_i32(out, NET_EXT_HEADER_SIZE + 4 * (size_t)(SKIN_COPY_SLOTS + k), skin >= 0 ? copy : 0);
    }
    return 1;
}

/* Code points of the first `max` of a sanitised text, and the byte count they take. */
static size_t chat_prefix_bytes(const uint8_t *s, size_t n, size_t max) {
    size_t i = 0, cps = 0;
    while (i < n && cps < max) {
        size_t l;
        cp_at(s + i, n - i, &l);
        i += l;
        cps++;
    }
    return i;
}

size_t v10_encode_chat(const KrunkerValue *text, uint8_t out[V10_CHAT_TEXT_SIZE]) {
    if (!text || text->type != KRUNKER_STR) return 0;
    uint8_t *clean = malloc(3 * (size_t)text->len + 1);
    if (!clean) return 0;
    const size_t cn = utf8_sanitize((const uint8_t *)text->u.str, text->len, clean);
    size_t i = 0;
    int blank = 1;
    while (i < cn) {
        size_t l;
        if (!js_is_space(cp_at(clean + i, cn - i, &l))) blank = 0;
        i += l;
    }
    size_t keep = 0;
    if (!blank) {
        /* encodeChatSend: the first 70 code points, then at most 287 bytes, then the NUL */
        keep = chat_prefix_bytes(clean, cn, 70);
        if (keep > V10_CHAT_TEXT_SIZE - 1) keep = V10_CHAT_TEXT_SIZE - 1;
        memcpy(out, clean, keep);
    }
    free(clean);
    if (blank) return 0;
    out[keep] = 0;
    return keep + 1;
}

/* ---- native -> v10: the map, the config and the network data */

int v10_parse_map_info(const uint8_t *p, size_t n, V10MapInfo *out) {
    if (n != 44) return 0;
    out->map_index = rd_i32(p, 0);
    out->hash = rd_u32(p, 4);
    out->size = rd_u32(p, 8);
    field_copy(p, n, 12, 32, out->name);
    return 1;
}

void v10_encode_map_request(uint32_t hash, uint8_t out[4]) { wr_i32(out, 0, (int64_t)hash); }

int v10_parse_map_data(const uint8_t *p, size_t n, uint32_t *hash, uint32_t *offset, const uint8_t **data, size_t *dlen) {
    if (n < 10) return 0;
    if (n != 10 + (size_t)rd_u16(p, 8)) return 0;
    *hash = rd_u32(p, 0);
    *offset = rd_u32(p, 4);
    *data = p + 10;
    *dlen = n - 10;
    return 1;
}

int v10_parse_game_config_chunk(const uint8_t *p, size_t n, uint32_t *total, uint32_t *offset, const uint8_t **data, size_t *dlen) {
    if (n < 8) return 0;
    *total = rd_u32(p, 0);
    *offset = rd_u32(p, 4);
    *data = p + 8;
    *dlen = n - 8;
    return 1;
}

int v10_parse_network_data(const uint8_t *p, size_t n, V10Network *out) {
    if (n != 10) return 0;
    out->snf = rd_u16(p, 0);
    out->tf = rd_u16(p, 2);
    out->sf = rd_u16(p, 4);
    return 1;
}

/* NetValuePacket: uint8 flags, char key[71] (TEXT_MAX 70 + NUL), double value. */
#define VALUE_KEY_SIZE 71
#define VALUE_RESET 0x01

int v10_parse_global_value(const uint8_t *p, size_t n, V10GlobalValue *out) {
    if (n != 1 + VALUE_KEY_SIZE + 8) return 0;
    size_t nul = n; /* indexOf(0, 1) */
    for (size_t i = 1; i < n; i++)
        if (!p[i]) {
            nul = i;
            break;
        }
    const size_t end = nul > VALUE_KEY_SIZE ? 1 + VALUE_KEY_SIZE : nul; /* nul < 0 (none) reads as > 71 */
    out->reset = (p[0] & VALUE_RESET) != 0;
    uint8_t tmp[3 * VALUE_KEY_SIZE];
    const size_t clean = utf8_sanitize(p + 1, end - 1, tmp);
    memcpy(out->key, tmp, clean);
    out->key[clean] = 0;
    uint64_t bits = (uint64_t)rd_u32(p, 1 + VALUE_KEY_SIZE) | (uint64_t)rd_u32(p, 1 + VALUE_KEY_SIZE + 4) << 32;
    memcpy(&out->value, &bits, sizeof bits);
    return 1;
}

/* The sound packets' name field: NET_SOUND_NAME_SIZE (64) since protocol patch 7, NET_SOUND_NAME_SIZE_V1 (24) before
 * (shared.h). NetPlayerSoundPacket: int32 uid, uint8 add, force, loop, float volume, rate, char name[24 | 64]. */
static size_t sound_name_size(size_t n, size_t others) {
    return n == others + NET_SOUND_NAME_SIZE ? NET_SOUND_NAME_SIZE : n == others + NET_SOUND_NAME_SIZE_V1 ? NET_SOUND_NAME_SIZE_V1 : 0;
}

int v10_parse_player_sound(const uint8_t *p, size_t n, V10PlayerSound *out) {
    const size_t name = sound_name_size(n, 15);
    if (!name) return 0;
    out->uid = rd_i32(p, 0);
    out->add = p[4] != 0;
    out->force = p[5] != 0;
    out->loop = p[6] != 0;
    out->volume = rd_f32(p, 7);
    out->rate = rd_f32(p, 11);
    field_copy(p, n, 15, name, out->name);
    return 1;
}

/* NetSoundPacket: char name[24 | 64], int32 uid, float position[3], float volume, rate. */
int v10_parse_sound(const uint8_t *p, size_t n, V10Sound *out) {
    const size_t name = sound_name_size(n, 24);
    if (!name) return 0;
    field_copy(p, n, 0, name, out->name);
    out->uid = rd_i32(p, name);
    for (int k = 0; k < 3; k++) out->position[k] = rd_f32(p, name + 4 + 4 * (size_t)k);
    out->volume = rd_f32(p, name + 16);
    out->rate = rd_f32(p, name + 20);
    return 1;
}

/* NetStopSoundPacket: char name[24 | 64], uint8 asset. */
int v10_parse_stop_sound(const uint8_t *p, size_t n, V10StopSound *out) {
    const size_t name = sound_name_size(n, 1);
    if (!name) return 0;
    field_copy(p, n, 0, name, out->name);
    out->asset = p[name] != 0;
    return 1;
}

/* An all-digit id ("30001"), -1 for anything else. */
static double sound_digits(const char *s) {
    if (!s || !*s || strlen(s) > 9) return -1;
    for (const char *c = s; *c; c++)
        if (*c < '0' || *c > '9') return -1;
    return (double)strtol(s, NULL, 10);
}

/* The sound as v10's server sends it: networkSounds.indexOf(name) when the list has it, a user asset's id (isAsset),
 * else the name itself (copied into the arena). */
static KrunkerValue sound_value(V10Out *o, const char *name, int asset_digits, int *is_asset) {
    *is_asset = 0;
    if (asset_digits) {
        const double id = sound_digits(name);
        if (id >= 0) {
            *is_asset = 1;
            return KRUNKER_V_NUM(id);
        }
    } else if (!strncmp(name, "asset:", 6) && sound_digits(name + 6) >= 0) { /* audio.c's user asset names */
        *is_asset = 1;
        return KRUNKER_V_NUM(sound_digits(name + 6));
    }
    const int id = network_sound_index(name);
    return id >= 0 ? KRUNKER_V_NUM(id) : v10_text(o, (const uint8_t *)name, strlen(name));
}

void v10_map_sound(V10Out *o, const uint8_t *p, size_t n) {
    V10Sound snd;
    if (!v10_parse_sound(p, n, &snd)) {
        o->stop = "malformed";
        return;
    }
    if (!snd.name[0]) return; /* playSound: nothing to play */
    int asset;
    const KrunkerValue sound = sound_value(o, snd.name, 0, &asset);
    if (snd.uid == -2) { /* "so" mode 1: SOUND.play(sound, vol, false, rate || 1, isAsset) */
        const KrunkerValue args[10] = {sound, KRUNKER_V_NUM(snd.volume), KRUNKER_V_NUM(1), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0),
                                       KRUNKER_V_NUM(snd.rate), KRUNKER_V_NIL, KRUNKER_V_NIL, KRUNKER_V_BOOL(asset)};
        v10_push(o, V10_IN_PLAY_SOUND, args, 10);
        return;
    }
    /* "s": playerSound at the player (the sid), or forcePos at x y z; no dist / roll in NetSoundPacket (the client's
     * play3D defaults) */
    const int force = snd.uid < 0;
    const KrunkerValue args[11] = {sound, KRUNKER_V_NUM(force ? 0 : snd.uid), KRUNKER_V_NUM(snd.position[0]), KRUNKER_V_NUM(snd.position[1]),
                                   KRUNKER_V_NUM(snd.position[2]), KRUNKER_V_NUM(snd.volume), KRUNKER_V_NUM(snd.rate), KRUNKER_V_NIL,
                                   KRUNKER_V_NIL, KRUNKER_V_BOOL(force), KRUNKER_V_BOOL(asset)};
    v10_push(o, V10_IN_PLAYER_SOUND, args, 11);
}

void v10_map_stop_sound(V10Out *o, const uint8_t *p, size_t n) {
    V10StopSound st;
    if (!v10_parse_stop_sound(p, n, &st)) {
        o->stop = "malformed";
        return;
    }
    if (!st.name[0]) return;
    int asset;
    const KrunkerValue sound = sound_value(o, st.name, st.asset, &asset);
    const KrunkerValue args[2] = {sound, KRUNKER_V_BOOL(asset)};
    v10_push(o, V10_IN_STOP_SOUND, args, 2);
}

int v10_parse_timer(const uint8_t *p, size_t n, V10Timer *out) {
    if (n != 5) return 0;
    out->seconds = rd_i32(p, 0);
    out->end = p[4] != 0;
    return 1;
}

int v10_parse_init(const uint8_t *p, size_t n, V10Init *out) {
    if (n < 17) return 0;
    out->map_index = rd_i32(p, 3);
    out->mode_index = rd_i32(p, 7);
    out->tick_rate = rd_u16(p, 11);
    out->client_id = rd_i32(p, 13);
    out->ruleset = n > 17 ? p[17] : 0;
    return 1;
}

/* The official list (krunker_maps.h): the name and object count of each entry. */
static const struct {
    int index;
    const char *name;
    int objects;
} k_official_maps[] = {
#define V10_OFFICIAL_ROW(index, name, file, objects) {index, name, objects},
    KRUNKER_OFFICIAL_MAPS(V10_OFFICIAL_ROW)
#undef V10_OFFICIAL_ROW
};

int v10_official_map_index(const uint8_t *map, size_t map_len) {
    if (!map || map_len == 0) return -1;
    char *z = malloc(map_len + 1);
    if (!z) return -1;
    memcpy(z, map, map_len);
    z[map_len] = 0;
    cJSON *root = cJSON_ParseWithOpts(z, NULL, 0);
    free(z);
    int index = -1;
    const cJSON *name = root ? cJSON_GetObjectItemCaseSensitive(root, "name") : NULL;
    const cJSON *objects = root ? cJSON_GetObjectItemCaseSensitive(root, "objects") : NULL;
    if (cJSON_IsString(name) && cJSON_IsArray(objects)) {
        const int count = cJSON_GetArraySize(objects);
        for (size_t i = 0; i < sizeof k_official_maps / sizeof k_official_maps[0]; i++) {
            if (k_official_maps[i].objects == count && !strcmp(name->valuestring, k_official_maps[i].name)) {
                index = k_official_maps[i].index;
                break;
            }
        }
    }
    cJSON_Delete(root);
    return index;
}

/* INIT_GAME arguments (buildInitArgs, v10.js 222270). */
void v10_init_game(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len, KrunkerValue config,
                   KrunkerValue network, int ranked) {
    v10_init_game_seed(o, init, map, map_len, config, network, ranked, 0, 0.0);
}

void v10_init_game_seed(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len, KrunkerValue config,
                        KrunkerValue network, int ranked, int has_seed, double seed) {
    v10_init_game_ex(o, init, map, map_len, config, network, ranked, has_seed, seed, NULL, 1);
}

void v10_init_game_ex(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len, KrunkerValue config,
                      KrunkerValue network, int ranked, int has_seed, double seed, const char *host_id,
                      int is_official) {
    const int official = v10_official_map_index(map, map_len);
    const int32_t map_index = official >= 0 ? official : init->map_index;
    const KrunkerValue empty = v10_obj(o, NULL, NULL, 0);
    /* the init's sync data (v7 getSyncData, game.js 3844): gor 1 is a game in progress; the v10 init reads it; v10.0.3's
     * entSeed (:220292) when the server sent its entities' seed */
    const char *const sync_keys[2] = {"gor", "entSeed"};
    const KrunkerValue sync_vals[2] = {KRUNKER_V_NUM(1), KRUNKER_V_NUM(seed)};
    const KrunkerValue sync = v10_obj(o, sync_keys, sync_vals, has_seed ? 2 : 1);
    const char *const map_keys[5] = {"data", "id", "creator", "info", "accType"};
    const KrunkerValue map_vals[5] = {KRUNKER_V_STRN((const char *)map, map_len), KRUNKER_V_NIL, KRUNKER_V_STR(""), empty, KRUNKER_V_NUM(1)};
    const KrunkerValue map_obj = v10_obj(o, map_keys, map_vals, 5);
    const KrunkerValue host_val = (host_id && host_id[0]) ? KRUNKER_V_STR(host_id) : KRUNKER_V_NIL;
    const KrunkerValue args[V10_INIT_ARGS] = {
        KRUNKER_V_NUM(map_index), KRUNKER_V_NUM(init->mode_index), KRUNKER_V_NUM(0), KRUNKER_V_NIL, KRUNKER_V_NIL,
        host_val,                 config,                          KRUNKER_V_NIL, KRUNKER_V_NUM(0), official >= 0 ? KRUNKER_V_NIL : map_obj,
        KRUNKER_V_NIL,                  sync,                              network,       KRUNKER_V_BOOL(is_official ? 1 : 0), KRUNKER_V_BOOL(0),
        KRUNKER_V_BOOL(0),              KRUNKER_V_BOOL(ranked),            KRUNKER_V_NIL, KRUNKER_V_NIL,     KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_INIT_GAME, args, V10_INIT_ARGS);
}

KrunkerValue v10_network_value(V10Out *o, const V10Network *net) {
    static const char *const keys[3] = {"snf", "tf", "sf"};
    const KrunkerValue vals[3] = {KRUNKER_V_NUM(net->snf), KRUNKER_V_NUM(net->tf), KRUNKER_V_NUM(net->sf)};
    return v10_obj(o, keys, vals, 3);
}

/* JSON text -> cJSON (JSON.parse). The null value throws in buildConfig (msg.settings), so it is refused too. */
cJSON *v10_config_parse(const uint8_t *text, size_t len) {
    char *z = malloc(len + 1);
    if (!z) return NULL;
    memcpy(z, text, len);
    z[len] = 0;
    cJSON *root = cJSON_ParseWithOpts(z, NULL, 1); /* JSON.parse: nothing after the value */
    free(z);
    if (root && cJSON_IsNull(root)) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

/* cJSON value -> v10 value (JSON.parse's values: numbers are doubles, objects keep their key order). */
static KrunkerValue json_value(V10Out *o, const cJSON *j, int depth) {
    if (depth > 200) return KRUNKER_V_NIL;
    if (cJSON_IsNull(j)) return KRUNKER_V_NIL;
    if (cJSON_IsBool(j)) return KRUNKER_V_BOOL(cJSON_IsTrue(j));
    if (cJSON_IsNumber(j)) return KRUNKER_V_NUM(j->valuedouble);
    if (cJSON_IsString(j)) return v10_text(o, (const uint8_t *)j->valuestring, strlen(j->valuestring));
    if (cJSON_IsArray(j)) {
        const int n = cJSON_GetArraySize(j);
        KrunkerValue *items = n ? v10_arena(o, (size_t)n * sizeof *items) : NULL;
        if (n && !items) return KRUNKER_V_NIL;
        int i = 0;
        for (const cJSON *c = j->child; c; c = c->next, i++) items[i] = json_value(o, c, depth + 1);
        return KRUNKER_V_ARRAY(items, (uint32_t)n);
    }
    /* object */
    int n = 0;
    for (const cJSON *c = j->child; c; c = c->next) n++;
    KrunkerValue *kv = n ? v10_arena(o, 2 * (size_t)n * sizeof *kv) : NULL;
    if (n && !kv) return KRUNKER_V_NIL;
    int i = 0;
    for (const cJSON *c = j->child; c; c = c->next, i++) {
        kv[2 * i] = v10_text(o, (const uint8_t *)c->string, strlen(c->string));
        kv[2 * i + 1] = json_value(o, c, depth + 1);
    }
    return KRUNKER_V_MAP(kv, (uint32_t)n);
}

KrunkerValue v10_config_value(V10Out *o, const cJSON *root) {
    /* buildConfig: {...settings} (an object's keys, an array's indices), then config.classes = msg.classes */
    const cJSON *settings = root && cJSON_IsObject(root) ? cJSON_GetObjectItem(root, "settings") : NULL;
    const cJSON *classes = root && cJSON_IsObject(root) ? cJSON_GetObjectItem(root, "classes") : NULL;
    int n = 0;
    if (settings && cJSON_IsObject(settings)) {
        for (const cJSON *c = settings->child; c; c = c->next) n++;
    } else if (settings && cJSON_IsArray(settings)) {
        n = cJSON_GetArraySize(settings);
    }
    const int has_classes = classes && cJSON_IsArray(classes);
    int classes_at = -1;
    if (has_classes) {
        classes_at = -1;
        int i = 0;
        if (settings && cJSON_IsObject(settings))
            for (const cJSON *c = settings->child; c; c = c->next, i++)
                if (!strcmp(c->string, "classes")) classes_at = i;
        if (classes_at < 0) n++;
    }
    KrunkerValue *kv = n ? v10_arena(o, 2 * (size_t)n * sizeof *kv) : NULL;
    if (n && !kv) return KRUNKER_V_NIL;
    int i = 0;
    if (settings && cJSON_IsObject(settings)) {
        for (const cJSON *c = settings->child; c; c = c->next, i++) {
            kv[2 * i] = v10_text(o, (const uint8_t *)c->string, strlen(c->string));
            kv[2 * i + 1] = json_value(o, c, 1);
        }
    } else if (settings && cJSON_IsArray(settings)) {
        for (const cJSON *c = settings->child; c; c = c->next, i++) {
            char key[16];
            snprintf(key, sizeof key, "%d", i);
            kv[2 * i] = v10_text(o, (const uint8_t *)key, strlen(key));
            kv[2 * i + 1] = json_value(o, c, 1);
        }
    }
    if (has_classes) {
        const KrunkerValue val = json_value(o, classes, 1);
        if (classes_at >= 0) {
            kv[2 * classes_at + 1] = val; /* the key keeps its place */
        } else {
            kv[2 * i] = v10_text(o, (const uint8_t *)"classes", 7);
            kv[2 * i + 1] = val;
            i++;
        }
    }
    return KRUNKER_V_MAP(kv, (uint32_t)i);
}

int v10_chunks_init(V10Chunks *c, size_t total) {
    c->buf = NULL;
    c->total = c->end = 0;
    if (total > V10_MAX_CHUNKS_TOTAL) return -1;
    c->buf = malloc(total ? total : 1);
    if (!c->buf) return -1;
    c->total = total;
    return 0;
}

void v10_chunks_free(V10Chunks *c) {
    free(c->buf);
    c->buf = NULL;
    c->total = c->end = 0;
}

int v10_chunks_add(V10Chunks *c, uint32_t offset, const uint8_t *data, size_t n) {
    if ((size_t)offset != c->end || n > c->total - c->end) return 0;
    if (n) memcpy(c->buf + c->end, data, n);
    c->end += n;
    return 1;
}

int v10_chunks_complete(const V10Chunks *c) { return c->end == c->total; }

/* ---- MODE_STATE, OBJECT_STATE, GAME_ANNOUNCEMENT */

/* NetModeStatePacket (little endian): mode_id @0, team_scores[2] @4, flag_info[2][32] @12, active_objective @76,
 * objective_weapon @80, move_lock @84, locked @85, lives @86, flag_count @90, flags[8] (25 bytes each) @91,
 * message[96] @291. */
#define MODE_STATE_SIZE 387
#define MODE_FLAG_SIZE 25
#define MODE_FLAGS_AT 91
#define MODE_MESSAGE_AT 291

void v10_map_mode_state(V10Out *o, const uint8_t *p, size_t n) {
    if (n != MODE_STATE_SIZE) {
        o->stop = "malformed";
        return;
    }
    /* an active objective is sent by MODE_SYNC_V7 (obj needs its time); a weapon objective is wep here */
    if (p[84] != 0) {
        o->stop = "move lock: v10 lm needs the player's position";
        return;
    }
    /* flags in play: ufl(uid, x, y, z, carrier || 0), after the team lines (v10.js 188667 / 188698) */
    KrunkerValue flags[8][5];
    int nflags = 0;
    const int count = p[90] < 8 ? p[90] : 8;
    for (int f = 0; f < count; f++) {
        const size_t at = MODE_FLAGS_AT + (size_t)f * MODE_FLAG_SIZE;
        if (p[at + 24] == 0) continue; /* not in play for this mode */
        const int32_t uid = rd_i32(p, at + 20);
        if (uid < 0) {
            o->stop = "an active flag with no map object id";
            return;
        }
        const int32_t carrier = rd_i32(p, at + 12);
        flags[nflags][0] = KRUNKER_V_NUM(uid);
        flags[nflags][1] = KRUNKER_V_NUM(rd_f32(p, at));
        flags[nflags][2] = KRUNKER_V_NUM(rd_f32(p, at + 4));
        flags[nflags][3] = KRUNKER_V_NUM(rd_f32(p, at + 8));
        flags[nflags][4] = KRUNKER_V_NUM(carrier >= 0 ? carrier : 0);
        nflags++;
    }

    /* the team scores: "ts" for the teams with a score, as the mode sync and the official server send them (a team's score
     * changes only in a team mode). A free-for-all's zero "ts" is a TypeError in the client: its team score table is made
     * only for team modes. */
    for (int t = 1; t <= 2; t++) {
        const int32_t score = rd_i32(p, (size_t)t * 4);
        if (score != 0) v10_push(o, V10_IN_TEAM_SCORE, (KrunkerValue[]){KRUNKER_V_NUM(t), KRUNKER_V_NUM(score)}, 2);
    }
    if (rd_i32(p, 80) >= 0) v10_push(o, V10_IN_SET_WEAPON, (KrunkerValue[]){KRUNKER_V_NUM(rd_i32(p, 80))}, 1);
    if (nflags) {
        v10_push(o, V10_IN_UPDATE_FLAG_INFO, (KrunkerValue[]){KRUNKER_V_NUM(1), field_text(o, p, n, 12, 32)}, 2);
        v10_push(o, V10_IN_UPDATE_FLAG_INFO, (KrunkerValue[]){KRUNKER_V_NUM(2), field_text(o, p, n, 44, 32)}, 2);
        for (int f = 0; f < nflags; f++) v10_push(o, V10_IN_UPDATE_FLAG, flags[f], 5);
    }
    const int32_t lives = rd_i32(p, 86);
    if (lives >= 0) v10_push(o, V10_IN_UPDATE_LIVES, (KrunkerValue[]){KRUNKER_V_NUM(lives)}, 1);
    if (p[85] != 0) v10_push(o, V10_IN_LOCK_PLAYER, (KrunkerValue[]){KRUNKER_V_BOOL(1)}, 1);
    const size_t message_len = field_len(p, n, MODE_MESSAGE_AT, 96);
    if (message_len) v10_push(o, V10_IN_UPDATE_GAME_MESSAGE, (KrunkerValue[]){v10_text(o, p + MODE_MESSAGE_AT, message_len)}, 1);
}

/* ---- INPUT (q): see v10_translate.h and decodeInputBatch in v10Translate.ts */

void v10_input_init(V10Input *in) {
    memset(in, 0, sizeof *in);
    in->vals[4] = -1; /* the server's reset of the move field (krunker_sync_test.c server_decode_q) */
}

void v10_input_free(V10Input *in) {
    free(in->angles);
    memset(in, 0, sizeof *in);
}

static int32_t clamp_i32(double v, int32_t lo, int32_t hi) {
    return v < lo ? lo : v > hi ? hi : (int32_t)v;
}

NetInputPacket *v10_decode_input(V10Input *in, const KrunkerValue *args, uint32_t argc, size_t *count) {
    *count = 0;
    const KrunkerValue *a1 = argc > 1 ? &args[1] : NULL;
    const KrunkerValue *a2 = argc > 2 ? &args[2] : NULL;
    const KrunkerValue *a3 = argc > 3 ? &args[3] : NULL;
    const double first = js_num(a1);
    if (!isfinite(first) || first != floor(first)) return NULL;
    const double dt_len = a3 ? js_num(a3) : 0;
    /* dts: one string of equal-width numbers (dtLen wide), or an array; anything else is malformed */
    size_t n = 0;
    double *dts = NULL;
    if (a2 && a2->type == KRUNKER_STR) {
        const size_t w = dt_len > 0 && isfinite(dt_len) ? (size_t)dt_len : 0;
        n = w ? a2->len / w : 0;
        dts = malloc((n ? n : 1) * sizeof *dts);
        if (!dts) return NULL;
        for (size_t i = 0; i < n; i++) {
            char part[32];
            const size_t len = w < sizeof part - 1 ? w : sizeof part - 1;
            memcpy(part, a2->u.str + i * w, len);
            part[len] = 0;
            dts[i] = js_str_to_num((const uint8_t *)part, len);
        }
    } else if (a2 && a2->type == KRUNKER_ARRAY) {
        n = a2->len;
        dts = malloc((n ? n : 1) * sizeof *dts);
        if (!dts) return NULL;
        for (size_t i = 0; i < n; i++) dts[i] = js_num(&a2->u.items[i]);
    } else {
        return NULL;
    }
    const int resync = argc > 0 && js_truthy(&args[0]);
    if (resync) {
        for (int k = 0; k < 15; k++) in->vals[k] = 0;
        in->vals[4] = -1;
        in->angle_count = 0;
    }
    const KrunkerValue *a4 = argc > 4 ? &args[4] : NULL;
    if (a4 && a4->type == KRUNKER_ARRAY) { /* absent or 0: the window before's */
        if (a4->len > in->angle_cap) {
            double *grown = realloc(in->angles, (a4->len ? a4->len : 1) * sizeof *grown);
            if (!grown) { free(dts); return NULL; }
            in->angles = grown;
            in->angle_cap = a4->len;
        }
        for (uint32_t i = 0; i < a4->len; i++) in->angles[i] = js_num(&a4->u.items[i]);
        in->angle_count = a4->len;
    }
    const KrunkerValue *changes = argc > 5 && args[5].type == KRUNKER_MAP ? &args[5] : NULL;
    NetInputPacket *out = malloc((n ? n : 1) * sizeof *out);
    if (!out) { free(dts); return NULL; }
    double pitch = 0, yaw = 0;
    for (size_t j = 0; j < n; j++) {
        if (j == 0) {
            pitch = in->angle_count >= 2 ? in->angles[0] : 0;
            yaw = in->angle_count >= 2 ? in->angles[1] : 0;
        } else if (in->angle_count > 2 * j + 1) {
            pitch += in->angles[2 * j];
            yaw += in->angles[2 * j + 1];
        }
        for (int k = 4; k <= 14; k++) {
            char key[24];
            snprintf(key, sizeof key, "%zu-%d", j, k);
            const KrunkerValue *c = changes ? krunker_get(changes, key) : NULL;
            if (c) in->vals[k] = js_num(c);
        }
        const double *v = in->vals;
        const int reset = v[13] == 2 ? NET_INPUT_RESET_LAST : v[13] == 1 ? NET_INPUT_RESET_START : 0;
        NetInputPacket *f = &out[j];
        memset(f, 0, sizeof *f);
        f->seq = (int32_t) (first + (double) j);
        f->move_dir = v[4] >= 0 && v[4] <= 7 ? (int32_t) ((int) v[4] + 7) % 8 : -1;
        f->delta = (float) (dts[j] / 1000.0);
        f->x_dir = (float) (pitch / 1000.0); /* the pitch (bots.c: in.x_dir = pitch) */
        f->y_dir = (float) (yaw / 1000.0);   /* the yaw */
        f->flags = (uint8_t) ((v[5] ? NET_INPUT_SHOOT : 0) | (v[6] ? NET_INPUT_SCOPE : 0) | (v[7] ? NET_INPUT_JUMP : 0) |
                              (v[8] ? NET_INPUT_RELOAD : 0) | (v[9] ? NET_INPUT_CROUCH : 0) | reset | (v[14] ? NET_INPUT_INTERACT : 0));
        /* input[11] (shared.h / player.c): 1 swapSecondary, 2 swapMelee, 3 primary (slot 0), 4 swapEquipment. */
        f->swap = isfinite(v[11]) && v[11] >= 1 && v[11] <= 4 ? (uint8_t) (int) trunc(v[11]) : 0;
        f->slowdown = (uint8_t) clamp_i32(js_round(v[12] * 10), 0, 10);
        f->scroll = (int8_t) clamp_i32(trunc(v[10]), -1, 1);
    }
    free(dts);
    *count = n;
    return out;
}

size_t v10_encode_input_batch(const NetInputPacket *frames, size_t n, uint8_t *out) {
    out[0] = (uint8_t) n;
    if (n) memcpy(out + 1, frames, n * sizeof *frames);
    return 1 + n * sizeof *frames;
}

/* EXT 0x8120: NetServerLinePacket (324 bytes: int32 uid @0, name[32] @4, text[288] @36). The template's first "$" is the
 * name (net_format_server_line); a server line (kind 2, no name) as the server's own lines (mapServerLine). */
#define SERVER_LINE_SIZE 324
static void chat_line(V10Out *o, uint8_t kind, const uint8_t *raw, size_t raw_len, const uint8_t *name, size_t name_len,
                      int32_t channel, int has_account, int32_t account);
void v10_map_server_line(V10Out *o, const uint8_t *body, size_t n) {
    if (n != SERVER_LINE_SIZE) {
        o->stop = "malformed";
        return;
    }
    const size_t name_len = field_len(body, n, 4, 32);
    const size_t text_len = field_len(body, n, 36, 288);
    const uint8_t *name = body + 4;
    const uint8_t *tpl = body + 36;
    uint8_t *line = v10_arena(o, name_len + text_len + 1); /* the template with its first $ replaced: at most this */
    if (!line) return;
    /* the first "$" of the template is the name; a template with none shows as it is */
    size_t w = 0, i = 0;
    int replaced = 0;
    for (; i < text_len; i++) {
        if (!replaced && tpl[i] == '$') {
            memcpy(line + w, name, name_len);
            w += name_len;
            replaced = 1;
        } else {
            line[w++] = tpl[i];
        }
    }
    chat_line(o, 2, line, w, NULL, 0, -1, 0, 0);
}

/* LEAVE: NetLeavePacket (4 bytes): int32 uid, the sid v10 knows the player by. */
void v10_map_leave(V10Out *o, const uint8_t *p, size_t n) {
    if (n != 4) {
        o->stop = "malformed";
        return;
    }
    v10_push(o, V10_IN_REMOVE_PLAYER, (KrunkerValue[]){KRUNKER_V_NUM(rd_i32(p, 0))}, 1);
}

/* HEALTH: NetHealthPacket (17 bytes packed: uid, health, has_source, source_x, source_z) -> v10 "h"
 * [health, sid|null, srcX, srcZ, noHitMarker, resetMax] (deob-10.0.3.js:221040, client/src/net/krunker_link.c:849-876).
 * Matches v10's server: sid is null for the receiving player (self_uid), and noHitMarker is true when has_source is 0. */
void v10_map_health(V10Out *o, const uint8_t *p, size_t n, int32_t self_uid) {
    NetHealthPacket h;
    if (n != sizeof h) {
        o->stop = "malformed";
        return;
    }
    memcpy(&h, p, sizeof h);
    const KrunkerValue sid = h.uid == self_uid ? KRUNKER_V_NIL : KRUNKER_V_NUM(h.uid);
    const KrunkerValue src_x = h.has_source ? KRUNKER_V_NUM(h.source_x) : KRUNKER_V_NIL;
    const KrunkerValue src_z = h.has_source ? KRUNKER_V_NUM(h.source_z) : KRUNKER_V_NIL;
    const KrunkerValue no_hit_marker = KRUNKER_V_BOOL(!h.has_source);
    const KrunkerValue args[6] = {KRUNKER_V_NUM(h.health), sid, src_x, src_z, no_hit_marker, KRUNKER_V_BOOL(0)};
    v10_push(o, V10_IN_CHANGE_HEALTH, args, 6);
}

/* KILL: NetKillPacket (35 bytes packed) -> v10 "3"
 * [victimSid, victimDeaths, killerSid, deathStats, killInfo, hideFeed] (client/src/net/krunker_link.c:775-820).
 * killer_uid <= 0 becomes 0 (v10 draws the suicide row when findBySid(0) is null). */
void v10_map_kill(V10Out *o, const uint8_t *p, size_t n) {
    NetKillPacket k;
    if (n != sizeof k) {
        o->stop = "malformed";
        return;
    }
    memcpy(&k, p, sizeof k);
    const int streak = NET_KILL_STREAK(k.fists);
    static const char *const keys[6] = {"wId", "fs", "hs", "wb", "pj", "stk"};
    const KrunkerValue vals[6] = {
        k.weapon_index >= 0 ? KRUNKER_V_NUM(k.weapon_index) : KRUNKER_V_NIL,
        KRUNKER_V_BOOL((k.fists & NET_KILL_FISTS) != 0),
        KRUNKER_V_BOOL(k.headshot != 0),
        KRUNKER_V_BOOL(k.wallbang != 0),
        KRUNKER_V_BOOL((k.fists & NET_KILL_THROWN) != 0),
        streak >= 0 ? KRUNKER_V_NUM(streak) : KRUNKER_V_NIL,
    };
    const KrunkerValue info = v10_obj(o, keys, vals, 6);
    const KrunkerValue args[6] = {
        KRUNKER_V_NUM(k.victim_uid),
        KRUNKER_V_NUM(k.victim_deaths),
        KRUNKER_V_NUM(k.killer_uid > 0 ? k.killer_uid : 0),
        KRUNKER_V_ARRAY(NULL, 0),
        info,
        KRUNKER_V_BOOL((k.fists & NET_KILL_HIDE_FEED) != 0),
    };
    v10_push(o, V10_IN_KILL_PLAYER, args, 6);
}

/* PROJECTILE: NetProjectilePacket (46 bytes packed) -> v10 "pr"
 * [x, y, z, yaw, pitch, index, sid, isStored, customProj, owner] (client/src/net/krunker_link.c:2467-2510).
 * Inverts Projectile.init velocity: d = yaw - pi, v = spd * (sin(d)*cos(pitch), sin(pitch), cos(d)*cos(pitch)). */
void v10_map_projectile(V10Out *o, const uint8_t *p, size_t n) {
    NetProjectilePacket pr;
    if (n != sizeof pr) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pr, p, sizeof pr);
    const double vx = (double)pr.velocity[0];
    const double vy = (double)pr.velocity[1];
    const double vz = (double)pr.velocity[2];
    const double horiz = sqrt(vx * vx + vz * vz);
    const double speed = sqrt(horiz * horiz + vy * vy);
    const double pi = 3.14159265358979323846;
    const double pitch = speed > 0.0 ? atan2(vy, horiz) : 0.0;
    const double yaw = horiz > 0.0 ? atan2(vx, vz) + pi : 0.0;
    int is_stored = 0;
    int32_t index = pr.weapon_index;
    if (pr.bomb) {
        is_stored = 1;
        index = 2; /* stored[2]: bombardment bomb */
    } else if (pr.ai_kind) {
        is_stored = 1;
        index = 1; /* stored[1]: AI orb */
    } else if (pr.weapon_index == 12) {
        is_stored = 1;
        index = 0; /* stored[0]: thrown knife */
    }
    const KrunkerValue owner = pr.owner_uid >= 0 ? KRUNKER_V_NUM(pr.owner_uid) : KRUNKER_V_NIL;
    const KrunkerValue args[10] = {
        KRUNKER_V_NUM(pr.position[0]),
        KRUNKER_V_NUM(pr.position[1]),
        KRUNKER_V_NUM(pr.position[2]),
        KRUNKER_V_NUM(yaw),
        KRUNKER_V_NUM(pitch),
        KRUNKER_V_NUM(index),
        KRUNKER_V_NUM(pr.id),
        KRUNKER_V_BOOL(is_stored),
        KRUNKER_V_NIL,
        owner,
    };
    v10_push(o, V10_IN_SHOW_PROJECTILE, args, 10);
}

/* PROJECTILE_END: NetProjectileEndPacket (17 bytes packed) -> v10 "pre"
 * [sid | ownShotCnt, isOwn, x, y, z, impact] (client/src/net/krunker_link.c:2529-2546). */
void v10_map_projectile_end(V10Out *o, const uint8_t *p, size_t n) {
    NetProjectileEndPacket e;
    if (n != sizeof e) {
        o->stop = "malformed";
        return;
    }
    memcpy(&e, p, sizeof e);
    const int is_own = e.id <= NET_PROJECTILE_END_OWN;
    const int32_t sid = is_own ? (NET_PROJECTILE_END_OWN - e.id) : e.id;
    const KrunkerValue args[6] = {
        KRUNKER_V_NUM(sid),
        KRUNKER_V_BOOL(is_own),
        KRUNKER_V_NUM(e.position[0]),
        KRUNKER_V_NUM(e.position[1]),
        KRUNKER_V_NUM(e.position[2]),
        KRUNKER_V_BOOL(e.impact != 0),
    };
    v10_push(o, V10_IN_END_PROJECTILE, args, 6);
}

/* ---- Full native S->C packet sweep translators ---- */

/* HIT (NetHitPacket, 11 bytes packed) -> v10 "4" [targetSid, damage, crit, kill, isAI] */
void v10_map_hit(V10Out *o, const uint8_t *p, size_t n) {
    NetHitPacket h;
    if (n != sizeof h) {
        o->stop = "malformed";
        return;
    }
    memcpy(&h, p, sizeof h);
    const KrunkerValue args[5] = {
        KRUNKER_V_NUM(h.target_uid),
        KRUNKER_V_NUM(h.damage),
        KRUNKER_V_BOOL(h.crit != 0),
        KRUNKER_V_BOOL(h.kill != 0),
        KRUNKER_V_BOOL(h.ai != 0),
    };
    v10_push(o, V10_IN_HIT_MARKER, args, 5);
}

/* SCORE (NetScorePacket, 8 bytes packed) -> v10 "5" [delta, relay=false, absolute=false, class=nil] */
void v10_map_score(V10Out *o, const uint8_t *p, size_t n) {
    NetScorePacket sc;
    if (n != sizeof sc) {
        o->stop = "malformed";
        return;
    }
    memcpy(&sc, p, sizeof sc);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(sc.delta),
        KRUNKER_V_BOOL(0),
        KRUNKER_V_BOOL(0),
        KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_GET_SCORE, args, 4);
}

/* EXPLOSION (NetExplosionPacket, 16 bytes packed) -> v10 "ex" [x, y, z, radius, smCnt, lgCnt] */
void v10_map_explosion(V10Out *o, const uint8_t *p, size_t n) {
    NetExplosionPacket ex;
    if (n != sizeof ex) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ex, p, sizeof ex);
    const KrunkerValue args[6] = {
        KRUNKER_V_NUM(ex.position[0]),
        KRUNKER_V_NUM(ex.position[1]),
        KRUNKER_V_NUM(ex.position[2]),
        KRUNKER_V_NUM(ex.radius),
        KRUNKER_V_NUM(0),
        KRUNKER_V_NUM(0),
    };
    v10_push(o, V10_IN_EXPLOSION, args, 6);
}

/* ERROR (NetErrorPacket, 104 bytes packed) -> v10 "error" [message, code] */
void v10_map_error(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetErrorPacket)) {
        o->stop = "malformed";
        return;
    }
    const size_t mlen = field_len(p, n, offsetof(NetErrorPacket, message), sizeof(((NetErrorPacket *)0)->message));
    const size_t clen = field_len(p, n, offsetof(NetErrorPacket, code), sizeof(((NetErrorPacket *)0)->code));
    const KrunkerValue args[2] = {
        v10_text(o, p + offsetof(NetErrorPacket, message), mlen),
        v10_text(o, p + offsetof(NetErrorPacket, code), clen),
    };
    v10_push(o, V10_IN_ERROR, args, 2);
}

/* GAME_MESSAGE (NetGameMessagePacket, 96 bytes packed) -> v10 "gmsg" [text] */
void v10_map_game_message(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetGameMessagePacket)) {
        o->stop = "malformed";
        return;
    }
    const size_t tlen = field_len(p, n, 0, sizeof(((NetGameMessagePacket *)0)->text));
    const KrunkerValue arg = v10_text(o, p, tlen);
    v10_push(o, V10_IN_UPDATE_GAME_MESSAGE, &arg, 1);
}

/* TEAM (NetTeamPacket, 16 bytes packed) -> v10 "tm" [uid, team] */
void v10_map_team(V10Out *o, const uint8_t *p, size_t n) {
    NetTeamPacket t;
    if (n != sizeof t) {
        o->stop = "malformed";
        return;
    }
    memcpy(&t, p, sizeof t);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(t.uid), KRUNKER_V_NUM(t.team)};
    v10_push(o, V10_IN_UPDATE_TEAM, args, 2);
}

/* TEAM_SCORE (NetTeamScorePacket, 8 bytes packed) -> v10 "ts" [team, score] */
void v10_map_team_score(V10Out *o, const uint8_t *p, size_t n) {
    NetTeamScorePacket ts;
    if (n != sizeof ts) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ts, p, sizeof ts);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(ts.team), KRUNKER_V_NUM(ts.score)};
    v10_push(o, V10_IN_TEAM_SCORE, args, 2);
}

/* OBJECTIVE (NetObjectivePacket, 8 bytes packed) -> "obj" [value, 0, false] or "wep" [value] */
void v10_map_objective(V10Out *o, const uint8_t *p, size_t n) {
    NetObjectivePacket obj;
    if (n != sizeof obj) {
        o->stop = "malformed";
        return;
    }
    memcpy(&obj, p, sizeof obj);
    if (obj.kind == NET_OBJECTIVE_WEAPON) {
        const KrunkerValue arg = KRUNKER_V_NUM(obj.value);
        v10_push(o, V10_IN_SET_WEAPON, &arg, 1);
    } else {
        const KrunkerValue args[3] = {KRUNKER_V_NUM(obj.value), KRUNKER_V_NUM(0), KRUNKER_V_BOOL(0)};
        v10_push(o, V10_IN_SET_OBJECTIVE, args, 3);
    }
}

/* LIVES (NetLivesPacket, 4 bytes packed) -> v10 "lv" [lives] */
void v10_map_lives(V10Out *o, const uint8_t *p, size_t n) {
    NetLivesPacket lv;
    if (n != sizeof lv) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lv, p, sizeof lv);
    const KrunkerValue arg = KRUNKER_V_NUM(lv.lives);
    v10_push(o, V10_IN_UPDATE_LIVES, &arg, 1);
}

/* ACTION (NetActionPacket, 40 bytes packed) -> v10 "ac" [uid, other_uid, text] */
void v10_map_action(V10Out *o, const uint8_t *p, size_t n) {
    NetActionPacket ac;
    if (n != sizeof ac) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ac, p, sizeof ac);
    const size_t tlen = field_len(p, n, offsetof(NetActionPacket, text), sizeof ac.text);
    const KrunkerValue args[3] = {
        KRUNKER_V_NUM(ac.uid),
        ac.other_uid >= 0 ? KRUNKER_V_NUM(ac.other_uid) : KRUNKER_V_NIL,
        v10_text(o, p + offsetof(NetActionPacket, text), tlen),
    };
    v10_push(o, V10_IN_ACTION_FEED, args, 3);
}

/* LOCK (NetLockPacket, 2 bytes packed) -> "lock" [locked] or "lm" [] / "ulm" [] */
void v10_map_lock(V10Out *o, const uint8_t *p, size_t n) {
    NetLockPacket lk;
    if (n != sizeof lk) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lk, p, sizeof lk);
    if (lk.kind == NET_LOCK_MOVE) {
        v10_push(o, lk.locked ? V10_IN_LOCK_MOVE : V10_IN_UNLOCK_MOVE, NULL, 0);
    } else {
        const KrunkerValue arg = KRUNKER_V_BOOL(lk.locked != 0);
        v10_push(o, V10_IN_LOCK_PLAYER, &arg, 1);
    }
}

/* MEDAL (NetMedalPacket, 36 bytes packed) -> v10 "am" [[[text, score, 0, 1]]] */
void v10_map_medal(V10Out *o, const uint8_t *p, size_t n) {
    NetMedalPacket m;
    if (n != sizeof m) {
        o->stop = "malformed";
        return;
    }
    memcpy(&m, p, sizeof m);
    const size_t tlen = field_len(p, n, offsetof(NetMedalPacket, text), sizeof m.text);
    const KrunkerValue entry[4] = {
        v10_text(o, p + offsetof(NetMedalPacket, text), tlen),
        KRUNKER_V_NUM(m.score),
        KRUNKER_V_NUM(0),
        KRUNKER_V_NUM(1),
    };
    const KrunkerValue list = v10_arr(o, entry, 4);
    const KrunkerValue outer = v10_arr(o, &list, 1);
    v10_push(o, V10_IN_ADD_MEDAL, &outer, 1);
}

/* KILL_MEDALS (NetKillMedalsPacket) -> v10 "6" [flat_pairs, 0, kills, true] */
void v10_map_kill_medals(V10Out *o, const uint8_t *p, size_t n) {
    NetKillMedalsPacket km;
    if (n != sizeof km) {
        o->stop = "malformed";
        return;
    }
    memcpy(&km, p, sizeof km);
    const uint8_t cnt = km.count <= NET_KILL_MEDALS_MAX ? km.count : NET_KILL_MEDALS_MAX;
    KrunkerValue *pairs = cnt ? v10_arena(o, 2 * (size_t)cnt * sizeof *pairs) : NULL;
    if (cnt && !pairs) return;
    for (uint8_t i = 0; i < cnt; i++) {
        const size_t off = offsetof(NetKillMedalsPacket, medals) + (size_t)i * sizeof(NetMedalPacket) + offsetof(NetMedalPacket, text);
        const size_t tlen = field_len(p, n, off, NET_MODE_TEXT_SIZE);
        pairs[2 * i] = v10_text(o, p + off, tlen);
        pairs[2 * i + 1] = KRUNKER_V_NUM(km.medals[i].score);
    }
    const KrunkerValue args[4] = {
        KRUNKER_V_ARRAY(pairs, (uint32_t)(2 * cnt)),
        KRUNKER_V_NUM(0),
        KRUNKER_V_NUM(km.kills),
        KRUNKER_V_BOOL(1),
    };
    v10_push(o, V10_IN_KILL_MEDALS, args, 4);
}

/* KILL_STREAK (NetKillStreakPacket, 8 bytes packed) -> v10 "kst" [uid, streak] */
void v10_map_kill_streak(V10Out *o, const uint8_t *p, size_t n) {
    NetKillStreakPacket ks;
    if (n != sizeof ks) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ks, p, sizeof ks);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(ks.uid), KRUNKER_V_NUM(ks.streak)};
    v10_push(o, V10_IN_KILL_STREAK_M, args, 2);
}

/* CHECKPOINT (0 or 1 byte NetCheckpointPacket) -> v10 "chp" [] or [true] */
void v10_map_checkpoint(V10Out *o, const uint8_t *p, size_t n) {
    if (n == 0) {
        v10_push(o, V10_IN_CHECKPOINT, NULL, 0);
        return;
    }
    if (n != sizeof(NetCheckpointPacket)) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue arg = KRUNKER_V_BOOL(p[0] != 0);
    v10_push(o, V10_IN_CHECKPOINT, &arg, 1);
}

/* JUMP_SCARE (NetJumpScarePacket, 4 bytes packed) -> v10 "scr" [index] */
void v10_map_jump_scare(V10Out *o, const uint8_t *p, size_t n) {
    NetJumpScarePacket js;
    if (n != sizeof js) {
        o->stop = "malformed";
        return;
    }
    memcpy(&js, p, sizeof js);
    const KrunkerValue arg = KRUNKER_V_NUM(js.index);
    v10_push(o, V10_IN_JUMP_SCARE, &arg, 1);
}

/* POPUP (NetPopupPacket) -> v10 "am" [text, nil] */
void v10_map_popup(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetPopupPacket)) {
        o->stop = "malformed";
        return;
    }
    const size_t tlen = field_len(p, n, 0, sizeof(((NetPopupPacket *)0)->text));
    const KrunkerValue args[2] = {v10_text(o, p, tlen), KRUNKER_V_NIL};
    v10_push(o, V10_IN_ADD_MEDAL, args, 2);
}

/* GUI_TOGGLE (NetGuiTogglePacket, 5 bytes packed) -> v10 "tgui" [id, status] */
void v10_map_gui_toggle(V10Out *o, const uint8_t *p, size_t n) {
    NetGuiTogglePacket gt;
    if (n != sizeof gt) {
        o->stop = "malformed";
        return;
    }
    memcpy(&gt, p, sizeof gt);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(gt.id), KRUNKER_V_NUM(gt.status)};
    v10_push(o, V10_IN_GUI_TOGGLE, args, 2);
}

/* AMBIENT_CHANGE (NetAmbientPacket, 4 or 12 bytes packed) -> v10 "camb" [ambient, custom, fade_ms] */
void v10_map_ambient_change(V10Out *o, const uint8_t *p, size_t n) {
    if (n == NET_AMBIENT_PACKET_V1_SIZE) {
        const int32_t amb = rd_i32(p, 0);
        const KrunkerValue args[3] = {
            amb == INT32_MIN ? KRUNKER_V_NIL : KRUNKER_V_NUM(amb),
            KRUNKER_V_BOOL(0),
            KRUNKER_V_NUM(0),
        };
        v10_push(o, V10_IN_CHANGE_AMBIENT, args, 3);
        return;
    }
    NetAmbientPacket a;
    if (n != sizeof a) {
        o->stop = "malformed";
        return;
    }
    memcpy(&a, p, sizeof a);
    const KrunkerValue args[3] = {
        a.ambient == INT32_MIN ? KRUNKER_V_NIL : KRUNKER_V_NUM(a.ambient),
        KRUNKER_V_BOOL(a.custom != 0),
        KRUNKER_V_NUM(a.fade_ms),
    };
    v10_push(o, V10_IN_CHANGE_AMBIENT, args, 3);
}

/* CONFIRM_INTERACT (NetConfirmPacket, 5 bytes packed) -> v10 "cnfm" [uid, kind] */
void v10_map_confirm_interact(V10Out *o, const uint8_t *p, size_t n) {
    NetConfirmPacket c;
    if (n != sizeof c) {
        o->stop = "malformed";
        return;
    }
    memcpy(&c, p, sizeof c);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(c.uid), KRUNKER_V_NUM(c.kind)};
    v10_push(o, V10_IN_CONFIRM_INTERACT, args, 2);
}

/* CHANGE_POSITION (NetChangePositionPacket, 23 bytes packed) -> v10 "chgp" [uid, x, y, z, recon, stop_momentum, dir|nil] */
void v10_map_change_position(V10Out *o, const uint8_t *p, size_t n) {
    NetChangePositionPacket cp;
    if (n != sizeof cp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&cp, p, sizeof cp);
    const KrunkerValue args[7] = {
        KRUNKER_V_NUM(cp.uid),
        KRUNKER_V_NUM(cp.x),
        KRUNKER_V_NUM(cp.y),
        KRUNKER_V_NUM(cp.z),
        KRUNKER_V_BOOL(cp.recon != 0),
        KRUNKER_V_BOOL(cp.stop_momentum != 0),
        cp.has_direction ? KRUNKER_V_NUM(cp.direction) : KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_CHANGE_POSITION, args, 7);
}

/* ZONE (NetZonePacket, 16 bytes packed) -> v10 "zn" [[x, z, size_x, size_z]] */
void v10_map_zone(V10Out *o, const uint8_t *p, size_t n) {
    NetZonePacket z;
    if (n != sizeof z) {
        o->stop = "malformed";
        return;
    }
    memcpy(&z, p, sizeof z);
    const KrunkerValue inner[4] = {
        KRUNKER_V_NUM(z.x),
        KRUNKER_V_NUM(z.z),
        KRUNKER_V_NUM(z.size_x),
        KRUNKER_V_NUM(z.size_z),
    };
    const KrunkerValue arr = v10_arr(o, inner, 4);
    v10_push(o, V10_IN_UPDATE_ZONE, &arr, 1);
}

/* OBJECT_ANIM (NetObjectAnimPacket, 39 bytes packed) -> v10 "ana" [uid, clip, raw, is_object] */
void v10_map_object_anim(V10Out *o, const uint8_t *p, size_t n) {
    NetObjectAnimPacket a;
    if (n != sizeof a) {
        o->stop = "malformed";
        return;
    }
    memcpy(&a, p, sizeof a);
    const size_t clen = field_len(p, n, offsetof(NetObjectAnimPacket, clip), sizeof a.clip);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(a.uid),
        v10_text(o, p + offsetof(NetObjectAnimPacket, clip), clen),
        KRUNKER_V_BOOL(a.raw != 0),
        KRUNKER_V_BOOL(a.is_object != 0),
    };
    v10_push(o, V10_IN_SERV_ANIM, args, 4);
}

/* OBJECTIVE_V7 (NetObjectiveV7Packet, 9 bytes packed) -> v10 "obj" [uid, time_ms, initial] */
void v10_map_objective_v7(V10Out *o, const uint8_t *p, size_t n) {
    NetObjectiveV7Packet obj;
    if (n != sizeof obj) {
        o->stop = "malformed";
        return;
    }
    memcpy(&obj, p, sizeof obj);
    const KrunkerValue args[3] = {
        KRUNKER_V_NUM(obj.uid),
        KRUNKER_V_NUM(obj.time_ms),
        KRUNKER_V_BOOL(obj.initial != 0),
    };
    v10_push(o, V10_IN_SET_OBJECTIVE, args, 3);
}

/* OBJECTIVE_OCCUPANCY (NetObjectiveOccupancyPacket, 8 bytes packed) -> v10 "uobj" [uid, on_zone] */
void v10_map_objective_occupancy(V10Out *o, const uint8_t *p, size_t n) {
    NetObjectiveOccupancyPacket u;
    if (n != sizeof u) {
        o->stop = "malformed";
        return;
    }
    memcpy(&u, p, sizeof u);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(u.uid), KRUNKER_V_NUM(u.on_zone)};
    v10_push(o, V10_IN_UPDATE_OBJECTIVE, args, 2);
}

/* DOM_CAPTURE (NetDomCapturePacket, 8 bytes packed) -> v10 "cct" [uid, team] */
void v10_map_dom_capture(V10Out *o, const uint8_t *p, size_t n) {
    NetDomCapturePacket d;
    if (n != sizeof d) {
        o->stop = "malformed";
        return;
    }
    memcpy(&d, p, sizeof d);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(d.uid), KRUNKER_V_NUM(d.team)};
    v10_push(o, V10_IN_DOM_CAPTURE, args, 2);
}

/* ROUNDS (NetRoundsPacket) -> v10 "rds" [rounds_left, false, win_team, team_round_wins|nil] */
void v10_map_rounds(V10Out *o, const uint8_t *p, size_t n) {
    NetRoundsPacket r;
    if (n != sizeof r) {
        o->stop = "malformed";
        return;
    }
    memcpy(&r, p, sizeof r);
    KrunkerValue wins = KRUNKER_V_NIL;
    if (r.has_round_wins) {
        KrunkerValue w[MODE_TEAMS];
        for (int i = 0; i < MODE_TEAMS; i++) w[i] = KRUNKER_V_NUM(r.team_round_wins[i]);
        wins = v10_arr(o, w, MODE_TEAMS);
    }
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(r.rounds_left),
        KRUNKER_V_BOOL(0),
        KRUNKER_V_NUM(r.win_team),
        wins,
    };
    v10_push(o, V10_IN_UPDATE_ROUNDS, args, 4);
}

/* LOCKOUT (NetLockoutPacket, 4 bytes packed) -> v10 "lkt" [ms] */
void v10_map_lockout(V10Out *o, const uint8_t *p, size_t n) {
    NetLockoutPacket lk;
    if (n != sizeof lk) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lk, p, sizeof lk);
    const KrunkerValue arg = KRUNKER_V_NUM(lk.ms);
    v10_push(o, V10_IN_UPDATE_LOCKOUT_TIM, &arg, 1);
}

/* TEXT_POPUP (NetTextPopupPacket, 64 bytes packed) -> v10 "tx" [title, text] */
void v10_map_text_popup(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetTextPopupPacket)) {
        o->stop = "malformed";
        return;
    }
    const size_t t1 = field_len(p, n, offsetof(NetTextPopupPacket, title), NET_MODE_TEXT_SIZE);
    const size_t t2 = field_len(p, n, offsetof(NetTextPopupPacket, text), NET_MODE_TEXT_SIZE);
    const KrunkerValue args[2] = {
        v10_text(o, p + offsetof(NetTextPopupPacket, title), t1),
        v10_text(o, p + offsetof(NetTextPopupPacket, text), t2),
    };
    v10_push(o, V10_IN_TEXT_POPUP, args, 2);
}

/* POWERUP (NetPowerupPacket, 5 bytes packed) -> v10 "pwup" [index, ms] */
void v10_map_powerup(V10Out *o, const uint8_t *p, size_t n) {
    NetPowerupPacket pw;
    if (n != sizeof pw) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pw, p, sizeof pw);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(pw.index), KRUNKER_V_NUM(pw.ms)};
    v10_push(o, V10_IN_POWERUP, args, 2);
}

/* ZOMBIE_WAVE (NetZombieWavePacket, 28 bytes packed) -> v10 "upz" [wave, special] */
void v10_map_zombie_wave(V10Out *o, const uint8_t *p, size_t n) {
    NetZombieWavePacket zw;
    if (n != sizeof zw) {
        o->stop = "malformed";
        return;
    }
    memcpy(&zw, p, sizeof zw);
    const size_t slen = field_len(p, n, offsetof(NetZombieWavePacket, special), sizeof zw.special);
    const KrunkerValue args[2] = {
        KRUNKER_V_NUM(zw.wave),
        v10_text(o, p + offsetof(NetZombieWavePacket, special), slen),
    };
    v10_push(o, V10_IN_ZOMBIE_WAVE, args, 2);
}

/* SHARING (NetSharingPacket, 1 byte packed) -> v10 "sic" [on] */
void v10_map_sharing(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetSharingPacket)) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue arg = KRUNKER_V_BOOL(p[0] != 0);
    v10_push(o, V10_IN_SHARING, &arg, 1);
}

/* AI_REMOVE (NetAIRemovePacket, 4 bytes packed) -> v10 "rai" [sid] */
void v10_map_ai_remove(V10Out *o, const uint8_t *p, size_t n) {
    NetAIRemovePacket ar;
    if (n != sizeof ar) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ar, p, sizeof ar);
    const KrunkerValue arg = KRUNKER_V_NUM(ar.sid);
    v10_push(o, V10_IN_AI_REMOVE, &arg, 1);
}

/* AI_ANIM (NetAIAnimPacket) -> v10 "ana" [sid, clip, raw, false] */
void v10_map_ai_anim(V10Out *o, const uint8_t *p, size_t n) {
    NetAIAnimPacket aa;
    if (n != sizeof aa) {
        o->stop = "malformed";
        return;
    }
    memcpy(&aa, p, sizeof aa);
    const size_t clen = field_len(p, n, offsetof(NetAIAnimPacket, clip), sizeof aa.clip);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(aa.sid),
        v10_text(o, p + offsetof(NetAIAnimPacket, clip), clen),
        KRUNKER_V_BOOL(aa.raw != 0),
        KRUNKER_V_BOOL(0),
    };
    v10_push(o, V10_IN_SERV_ANIM, args, 4);
}

/* EFFECT (NetEffectPacket, 2 bytes packed) -> v10 "pk" [effect, count] */
void v10_map_effect(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetEffectPacket)) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue args[2] = {KRUNKER_V_NUM(p[0]), KRUNKER_V_NUM(p[1])};
    v10_push(o, V10_IN_EFFECT, args, 2);
}

/* STREAK (NetStreakPacket, 2 bytes packed) -> v10 "st" [streak, count] */
void v10_map_streak(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetStreakPacket)) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue args[2] = {KRUNKER_V_NUM(p[0]), KRUNKER_V_NUM(p[1])};
    v10_push(o, V10_IN_STREAK, args, 2);
}

/* NUKE (NetNukePacket, 1 byte packed) -> v10 "n" [state] */
void v10_map_nuke(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetNukePacket)) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue arg = KRUNKER_V_NUM(p[0]);
    v10_push(o, V10_IN_NUKE, &arg, 1);
}

/* JUGGERNAUT (NetJuggernautPacket, 9 bytes packed) -> v10 "jg" [uid, on] */
void v10_map_juggernaut(V10Out *o, const uint8_t *p, size_t n) {
    NetJuggernautPacket jg;
    if (n != sizeof jg) {
        o->stop = "malformed";
        return;
    }
    memcpy(&jg, p, sizeof jg);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(jg.uid), KRUNKER_V_BOOL(jg.on != 0)};
    v10_push(o, V10_IN_JUGGERNAUT, args, 2);
}

/* AIRDROP_REMOVE (NetAirDropRemovePacket, 4 bytes packed) -> v10 "rad" [sid] */
void v10_map_airdrop_remove(V10Out *o, const uint8_t *p, size_t n) {
    NetAirDropRemovePacket ad;
    if (n != sizeof ad) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ad, p, sizeof ad);
    const KrunkerValue arg = KRUNKER_V_NUM(ad.sid);
    v10_push(o, V10_IN_AIRDROP_REMOVE, &arg, 1);
}

/* AIRDROP_CLAIM (NetAirDropClaimPacket, 8 bytes packed) -> v10 "krp" [owner_uid, claimer_uid] */
void v10_map_airdrop_claim(V10Out *o, const uint8_t *p, size_t n) {
    NetAirDropClaimPacket ac;
    if (n != sizeof ac) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ac, p, sizeof ac);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(ac.owner_uid), KRUNKER_V_NUM(ac.claimer_uid)};
    v10_push(o, V10_IN_AIRDROP_CLAIM, args, 2);
}

/* WEAPON_STREAK (NetWeaponStreakPacket, 8 bytes packed) -> v10 "wstk" [weapon, count] */
void v10_map_weapon_streak(V10Out *o, const uint8_t *p, size_t n) {
    NetWeaponStreakPacket ws;
    if (n != sizeof ws) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ws, p, sizeof ws);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(ws.weapon), KRUNKER_V_NUM(ws.count)};
    v10_push(o, V10_IN_WEAPON_STREAK, args, 2);
}

/* Minimal ks_serialize decoder into V10Out arena (matches shared/src/ks/ks_net_official.c tags 0..7). */
typedef struct {
    const uint8_t *in;
    size_t len, pos;
    int ok;
    V10Out *o;
} KsDec;

static int ks_get_varint(KsDec *d, uint64_t *out) {
    uint64_t v = 0;
    int shift = 0;
    while (d->pos < d->len && shift < 64) {
        const uint8_t b = d->in[d->pos++];
        v |= (uint64_t)(b & 0x7Fu) << shift;
        if (!(b & 0x80u)) {
            *out = v;
            return 1;
        }
        shift += 7;
    }
    d->ok = 0;
    return 0;
}

static char *ks_get_str(KsDec *d, const char *prefix, uint32_t *out_len) {
    uint64_t n = 0;
    if (!ks_get_varint(d, &n) || n > d->len - d->pos) {
        d->ok = 0;
        return NULL;
    }
    const size_t pre = prefix ? strlen(prefix) : 0;
    char *s = v10_arena(d->o, pre + (size_t)n + 1);
    if (!s) {
        d->ok = 0;
        return NULL;
    }
    if (pre) memcpy(s, prefix, pre);
    if (n) memcpy(s + pre, d->in + d->pos, (size_t)n);
    s[pre + n] = 0;
    d->pos += (size_t)n;
    *out_len = (uint32_t)(pre + n);
    return s;
}

static void ks_dec_val(KsDec *d, KrunkerValue *out, int depth) {
    memset(out, 0, sizeof *out);
    if (!d->ok || d->pos >= d->len || depth > 64) {
        d->ok = 0;
        return;
    }
    const uint8_t tag = d->in[d->pos++];
    switch (tag) {
    case 0:
    case 1:
        out->type = KRUNKER_NIL;
        return;
    case 2:
    case 3:
        out->type = KRUNKER_BOOL;
        out->u.boolean = (tag == 3);
        return;
    case 4: {
        if (d->len - d->pos < 8) {
            d->ok = 0;
            return;
        }
        uint64_t bits = 0;
        for (int i = 0; i < 8; i++) bits |= (uint64_t)d->in[d->pos + i] << (8 * i);
        d->pos += 8;
        out->type = KRUNKER_NUM;
        memcpy(&out->u.num, &bits, 8);
        return;
    }
    case 5: {
        uint32_t slen = 0;
        char *s = ks_get_str(d, NULL, &slen);
        out->type = KRUNKER_STR;
        out->u.str = s;
        out->len = slen;
        return;
    }
    case 6:
    case 7: {
        uint64_t count = 0;
        if (!ks_get_varint(d, &count) || count > d->len - d->pos) {
            d->ok = 0;
            return;
        }
        const size_t slots = (size_t)count * (tag == 7 ? 2u : 1u);
        KrunkerValue *items = slots ? v10_arena(d->o, slots * sizeof *items) : NULL;
        if (slots && !items) {
            d->ok = 0;
            return;
        }
        out->type = (tag == 7) ? KRUNKER_MAP : KRUNKER_ARRAY;
        out->len = (uint32_t)count;
        out->u.items = items;
        for (uint64_t i = 0; i < count && d->ok; i++) {
            if (tag == 7) {
                uint32_t klen = 0;
                char *k = ks_get_str(d, "V_", &klen);
                items[i * 2].type = KRUNKER_STR;
                items[i * 2].u.str = k;
                items[i * 2].len = klen;
                ks_dec_val(d, &items[i * 2 + 1], depth + 1);
            } else {
                ks_dec_val(d, &items[i], depth + 1);
            }
        }
        return;
    }
    default:
        d->ok = 0;
        return;
    }
}

/* SCRIPT_MSG (200) reassembled body (uint8 id_len, id, ks_serialize(data)) -> v10 "sd" [id, data] */
void v10_map_script_msg_body(V10Out *o, const uint8_t *body, size_t len) {
    if (!body || len < 1) {
        o->stop = "malformed";
        return;
    }
    const size_t id_len = body[0];
    if (id_len > KS_NET_ID_MAX || 1 + id_len > len) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue id = v10_text(o, body + 1, id_len);
    KrunkerValue data = KRUNKER_V_NIL;
    if (1 + id_len < len) {
        KsDec d = {.in = body, .len = len, .pos = 1 + id_len, .ok = 1, .o = o};
        ks_dec_val(&d, &data, 1);
        if (!d.ok || d.pos != len) {
            /* Do not kill session on unknown future ks_serialize extension: deliver nil payload */
            data = KRUNKER_V_NIL;
        }
    }
    const KrunkerValue args[2] = {id, data};
    v10_push(o, V10_IN_SCRIPT_MSG, args, 2);
}

/* SCRIPT_LOG (201): uint8 is_error + UTF-8 text -> v10 "ksL" [text, is_error] */
void v10_map_script_log(V10Out *o, const uint8_t *p, size_t n) {
    if (n < 1) {
        o->stop = "malformed";
        return;
    }
    const KrunkerValue args[2] = {
        v10_text(o, p + 1, n - 1),
        KRUNKER_V_BOOL(p[0] != 0),
    };
    v10_push(o, V10_IN_SCRIPT_LOG, args, 2);
}

/* SCRIPT_CHAT (203, NetScriptChatPacket) -> v10 "ch" [-1, nil, text, 2, color] */
void v10_map_script_chat(V10Out *o, const uint8_t *p, size_t n) {
    if (n != sizeof(NetScriptChatPacket)) {
        o->stop = "malformed";
        return;
    }
    NetScriptChatPacket sc;
    memcpy(&sc, p, sizeof sc);
    char color_hex[16];
    snprintf(color_hex, sizeof color_hex, "#%06x", (unsigned)(sc.color & 0xFFFFFFu));
    const size_t tlen = field_len(p, n, offsetof(NetScriptChatPacket, chat) + offsetof(NetChatPacket, text), sizeof sc.chat.text);
    const KrunkerValue args[5] = {
        KRUNKER_V_NUM(-1),
        KRUNKER_V_NIL,
        v10_text(o, p + offsetof(NetScriptChatPacket, chat) + offsetof(NetChatPacket, text), tlen),
        KRUNKER_V_NUM(2),
        v10_text(o, (const uint8_t *)color_hex, strlen(color_hex)),
    };
    v10_push(o, V10_IN_ADD_CHAT, args, 5);
}

/* SPRAY_V7 (247, NetSprayV7Packet) -> v10 "sp" ["<uid>_<slot>", skin, x, y, z, y_rot, x_rot, z_rot, dye] */
void v10_map_spray_v7(V10Out *o, const uint8_t *p, size_t n) {
    NetSprayV7Packet sp;
    if (n != sizeof sp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&sp, p, sizeof sp);
    char key[48];
    snprintf(key, sizeof key, "%d_%u", (int)sp.uid, (unsigned)sp.slot);
    const KrunkerValue args[9] = {
        v10_text(o, (const uint8_t *)key, strlen(key)),
        KRUNKER_V_NUM(sp.skin),
        KRUNKER_V_NUM(sp.position[0]),
        KRUNKER_V_NUM(sp.position[1]),
        KRUNKER_V_NUM(sp.position[2]),
        KRUNKER_V_NUM(sp.y_rot),
        KRUNKER_V_NUM(sp.x_rot),
        KRUNKER_V_NUM(sp.z_rot),
        sp.dye >= 0 ? KRUNKER_V_NUM(sp.dye) : KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_SPRAY, args, 9);
}

/* EXT 0x0200 PLAYER_POSE (NetPlayerPosePacket, 48 B) -> v10 "pz" [sid, pose || 0] */
void v10_map_player_pose(V10Out *o, const uint8_t *body, size_t n) {
    NetPlayerPosePacket pp;
    if (n != sizeof pp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pp, body, sizeof pp);
    const uint16_t has = (uint16_t)(pp.has & PLAYER_POSE_KEYS);
    if (!has) {
        const KrunkerValue args[2] = {KRUNKER_V_NUM(pp.uid), KRUNKER_V_NUM(0)};
        v10_push(o, V10_IN_PLAYER_POSE, args, 2);
        return;
    }
    const char *keys[11];
    KrunkerValue vals[11];
    uint32_t k = 0;
    if (has & PLAYER_POSE_LEGS) {
        keys[k] = "legs";
        vals[k++] = KRUNKER_V_NUM(pp.legs);
    }
    if (has & PLAYER_POSE_WEAPON) {
        keys[k] = "weapon";
        vals[k++] = KRUNKER_V_NUM(pp.weapon ? 1 : 0);
    }
    if (has & PLAYER_POSE_BOB) {
        keys[k] = "bob";
        vals[k++] = KRUNKER_V_NUM(pp.bob ? 1 : 0);
    }
    if (has & PLAYER_POSE_FACE_RIDE) {
        keys[k] = "faceRide";
        vals[k++] = KRUNKER_V_BOOL(pp.face_ride != 0);
    }
    if (has & PLAYER_POSE_HOLD) {
        keys[k] = "hold";
        vals[k++] = KRUNKER_V_BOOL(pp.hold != 0);
    }
    if (has & PLAYER_POSE_HOLD_L) {
        keys[k] = "holdL";
        vals[k++] = KRUNKER_V_BOOL(pp.hold_l != 0);
    }
    if (has & PLAYER_POSE_LEG_X) {
        keys[k] = "legX";
        vals[k++] = KRUNKER_V_NUM(pp.leg_x);
    }
    if (has & PLAYER_POSE_BODY_Y) {
        keys[k] = "bodyY";
        vals[k++] = KRUNKER_V_NUM(pp.body_y);
    }
    if (has & PLAYER_POSE_TORSO_X) {
        keys[k] = "torsoX";
        vals[k++] = KRUNKER_V_NUM(pp.torso_x);
    }
    if (has & PLAYER_POSE_ARM_L) {
        const KrunkerValue arm[3] = {KRUNKER_V_NUM(pp.arm_l[0]), KRUNKER_V_NUM(pp.arm_l[1]), KRUNKER_V_NUM(pp.arm_l[2])};
        keys[k] = "armL";
        vals[k++] = v10_arr(o, arm, 3);
    }
    if (has & PLAYER_POSE_ARM_R) {
        const KrunkerValue arm[3] = {KRUNKER_V_NUM(pp.arm_r[0]), KRUNKER_V_NUM(pp.arm_r[1]), KRUNKER_V_NUM(pp.arm_r[2])};
        keys[k] = "armR";
        vals[k++] = v10_arr(o, arm, 3);
    }
    const KrunkerValue args[2] = {KRUNKER_V_NUM(pp.uid), v10_obj(o, keys, vals, k)};
    v10_push(o, V10_IN_PLAYER_POSE, args, 2);
}

/* EXT 0x0201 PLAYER_LOCKS (NetPlayerLocksPacket, 2 B) -> v10 "plk" [disableShooting, disableMelee] */
void v10_map_player_locks(V10Out *o, const uint8_t *body, size_t n) {
    NetPlayerLocksPacket lk;
    if (n != sizeof lk) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lk, body, sizeof lk);
    const KrunkerValue args[2] = {KRUNKER_V_BOOL(lk.disable_shooting != 0), KRUNKER_V_BOOL(lk.disable_melee != 0)};
    v10_push(o, V10_IN_PLAYER_LOCKS, args, 2);
}

/* EXT 0x0202 PLAYER_SPEED_BOOST (NetSpeedBoostPacket, 5 B) -> v10 "spb" [boost, silent] */
void v10_map_speed_boost(V10Out *o, const uint8_t *body, size_t n) {
    NetSpeedBoostPacket sb;
    if (n != sizeof sb) {
        o->stop = "malformed";
        return;
    }
    memcpy(&sb, body, sizeof sb);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(sb.boost), KRUNKER_V_BOOL(sb.silent != 0)};
    v10_push(o, V10_IN_SPEED_BOOST, args, 2);
}

/* EXT 0x0204 PLAYER_ANIM (NetPlayerAnimPacket, 9 B) -> v10 "c" [sid, clip, reps] */
void v10_map_player_anim(V10Out *o, const uint8_t *body, size_t n) {
    NetPlayerAnimPacket an;
    if (n != sizeof an) {
        o->stop = "malformed";
        return;
    }
    memcpy(&an, body, sizeof an);
    if (an.clip >= NET_PLAYER_CLIP_COUNT) return;
    const KrunkerValue args[3] = {KRUNKER_V_NUM(an.sid), KRUNKER_V_NUM(an.clip), KRUNKER_V_NUM(an.reps != 0.0f ? an.reps : 1.0f)};
    v10_push(o, V10_IN_PLAYER_ANIM, args, 3);
}

/* EXT 0x0205 PLAYER_ASSET_ID (NetPlayerAssetIdPacket, 36 B) -> v10 "uai" [sid, asset] */
void v10_map_player_asset_id(V10Out *o, const uint8_t *body, size_t n) {
    NetPlayerAssetIdPacket ai;
    if (n != sizeof ai) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ai, body, sizeof ai);
    const size_t alen = field_len(body, n, offsetof(NetPlayerAssetIdPacket, asset), sizeof ai.asset);
    if (!alen) return;
    const KrunkerValue args[2] = {KRUNKER_V_NUM(ai.sid), v10_text(o, body + offsetof(NetPlayerAssetIdPacket, asset), alen)};
    v10_push(o, V10_IN_UPDATE_ASSET_ID, args, 2);
}

/* EXT 0x0208 PLAYER_INTER_PROG (NetInterProgPacket, 5 B) -> v10 "p" / "mp" [prog] */
void v10_map_inter_prog(V10Out *o, const uint8_t *body, size_t n) {
    NetInterProgPacket ip;
    if (n != sizeof ip) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ip, body, sizeof ip);
    if (ip.bar >= NET_INTER_BAR_COUNT) return;
    const KrunkerValue arg = KRUNKER_V_NUM(ip.prog);
    v10_push(o, ip.bar == NET_INTER_BAR_CHARGE ? V10_IN_INTER_M_PROG : V10_IN_INTER_PROG, &arg, 1);
}

/* Helper: convert a cJSON value to KrunkerValue inside V10Out arena (forward-safe for KPD data / CAPTCHA challenge). */
static KrunkerValue cjson_to_krunker(V10Out *o, const cJSON *j) {
    if (!j || cJSON_IsNull(j)) return KRUNKER_V_NIL;
    if (cJSON_IsBool(j)) return KRUNKER_V_BOOL(cJSON_IsTrue(j));
    if (cJSON_IsNumber(j)) return KRUNKER_V_NUM(j->valuedouble);
    if (cJSON_IsString(j)) {
        const char *s = j->valuestring ? j->valuestring : "";
        return v10_text(o, (const uint8_t *)s, strlen(s));
    }
    if (cJSON_IsArray(j)) {
        const uint32_t len = (uint32_t)cJSON_GetArraySize(j);
        KrunkerValue *items = len ? v10_arena(o, len * sizeof *items) : NULL;
        if (len && !items) return KRUNKER_V_NIL;
        for (uint32_t i = 0; i < len; i++) items[i] = cjson_to_krunker(o, cJSON_GetArrayItem(j, (int)i));
        return KRUNKER_V_ARRAY(items, len);
    }
    if (cJSON_IsObject(j)) {
        uint32_t len = 0;
        for (const cJSON *c = j->child; c; c = c->next) len++;
        KrunkerValue *kv = len ? v10_arena(o, 2 * (size_t)len * sizeof *kv) : NULL;
        if (len && !kv) return KRUNKER_V_NIL;
        uint32_t i = 0;
        for (const cJSON *c = j->child; c; c = c->next, i++) {
            const char *k = c->string ? c->string : "";
            kv[2 * i] = v10_text(o, (const uint8_t *)k, strlen(k));
            kv[2 * i + 1] = cjson_to_krunker(o, c);
        }
        return KRUNKER_V_MAP(kv, len);
    }
    return KRUNKER_V_NIL;
}

/* EXT 0x0203 PLAYER_NAME (NetPlayerNamePacket, 36 B) -> v10 "00" [[id, name, name], true]
 * Always sets keepOpen = true (arg 1) so the v10 client does not close its WebSocket (deob-10.0.3.js:220322). */
void v10_map_player_name(V10Out *o, const uint8_t *body, size_t n, int32_t self_uid, const char *socket_id) {
    NetPlayerNamePacket pn;
    if (n != sizeof pn) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pn, body, sizeof pn);
    char sid_buf[16];
    const char *id = (pn.uid == self_uid && socket_id && socket_id[0]) ? socket_id : (snprintf(sid_buf, sizeof sid_buf, "%d", pn.uid), sid_buf);
    const size_t nlen = field_len(body, n, offsetof(NetPlayerNamePacket, name), sizeof pn.name);
    const KrunkerValue name_v = v10_text(o, body + offsetof(NetPlayerNamePacket, name), nlen);
    const KrunkerValue triple[3] = {v10_text(o, (const uint8_t *)id, strlen(id)), name_v, name_v};
    const KrunkerValue args[2] = {v10_arr(o, triple, 3), KRUNKER_V_BOOL(1)};
    v10_push(o, V10_IN_UPDATE_NAMES, args, 2);
}

/* EXT 0x0304 UNBOX_MESSAGE (NetUnboxMessagePacket, 45 B) -> v10 "unbS" [uid, item] or "unb" [name, item, kr] */
void v10_map_unbox_message(V10Out *o, const uint8_t *body, size_t n) {
    NetUnboxMessagePacket u;
    if (n != sizeof u) {
        o->stop = "malformed";
        return;
    }
    memcpy(&u, body, sizeof u);
    if (u.kind == NET_UNBOX_PLAYER) {
        const KrunkerValue args[2] = {KRUNKER_V_NUM(u.uid), KRUNKER_V_NUM(u.item)};
        v10_push(o, V10_IN_UNBOX_MESSAGE_S, args, 2);
    } else {
        const size_t nlen = field_len(body, n, offsetof(NetUnboxMessagePacket, name), sizeof u.name);
        const KrunkerValue args[3] = {v10_text(o, body + offsetof(NetUnboxMessagePacket, name), nlen),
                                      KRUNKER_V_NUM(u.item), KRUNKER_V_NUM(u.kr)};
        v10_push(o, V10_IN_UNBOX_MESSAGE, args, 3);
    }
}

/* EXT 0x0305 LOTTERY_PRIZE_WON (NetLotteryPrizePacket, 64 B) -> v10 "lotWin" [0, 0, {type, ref, quantity}, uid] */
void v10_map_lottery_prize(V10Out *o, const uint8_t *body, size_t n) {
    NetLotteryPrizePacket lp;
    if (n != sizeof lp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lp, body, sizeof lp);
    const char *type_str = lp.type == NET_PRIZE_SKIN ? "skin"
                         : lp.type == NET_PRIZE_CURRENCY ? "currency"
                         : lp.type == NET_PRIZE_SUBSCRIPTION ? "subscription"
                         : "";
    const size_t rlen = field_len(body, n, offsetof(NetLotteryPrizePacket, ref), sizeof lp.ref);
    static const char *const keys[3] = {"type", "ref", "quantity"};
    const KrunkerValue vals[3] = {KRUNKER_V_STR(type_str), v10_text(o, body + offsetof(NetLotteryPrizePacket, ref), rlen),
                                  KRUNKER_V_NUM(lp.quantity)};
    const KrunkerValue prize = v10_obj(o, keys, vals, 3);
    const KrunkerValue args[4] = {KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), prize, KRUNKER_V_NUM(lp.uid)};
    v10_push(o, V10_IN_LOTTERY_PRIZE, args, 4);
}

/* EXT 0x0306 SPIN_WHEEL_RESPONSE (NetSpinWheelPacket, 21 B) -> v10 "spinW" [socketId, uid, null, rand, skin, funds] */
void v10_map_spin_wheel(V10Out *o, const uint8_t *body, size_t n, const char *socket_id) {
    NetSpinWheelPacket sw;
    if (n != sizeof sw) {
        o->stop = "malformed";
        return;
    }
    memcpy(&sw, body, sizeof sw);
    const char *sid = (sw.mine && socket_id) ? socket_id : "";
    const KrunkerValue args[6] = {v10_text(o, (const uint8_t *)sid, strlen(sid)), KRUNKER_V_NUM(sw.uid), KRUNKER_V_NIL,
                                  KRUNKER_V_NUM(sw.rand), KRUNKER_V_NUM(sw.skin), KRUNKER_V_NUM(sw.funds)};
    v10_push(o, V10_IN_SPIN_WHEEL, args, 6);
}

/* EXT 0x0500 CHARGE_CONSENT_REQUEST (NetChargeConsentRequestPacket, 13 B) -> v10 "chreq" [id, amount, modal] */
void v10_map_charge_consent_request(V10Out *o, const uint8_t *body, size_t n) {
    NetChargeConsentRequestPacket cr;
    if (n != sizeof cr) {
        o->stop = "malformed";
        return;
    }
    memcpy(&cr, body, sizeof cr);
    const KrunkerValue args[3] = {KRUNKER_V_NUM(cr.id), KRUNKER_V_NUM(cr.amount), KRUNKER_V_BOOL(cr.modal != 0)};
    v10_push(o, V10_IN_CHARGE_REQ, args, 3);
}

/* EXT 0x0601 LATEST_RANKED_MMR_CHANGE (NetLatestRankedMmrPacket, 12 B) -> v10 "lrmr" [mmr_change, latest_rank] */
void v10_map_latest_ranked_mmr(V10Out *o, const uint8_t *body, size_t n) {
    NetLatestRankedMmrPacket mmr;
    if (n != sizeof mmr) {
        o->stop = "malformed";
        return;
    }
    memcpy(&mmr, body, sizeof mmr);
    const KrunkerValue args[2] = {KRUNKER_V_NUM(mmr.mmr_change), KRUNKER_V_NUM(mmr.latest_rank)};
    v10_push(o, V10_IN_LATEST_MMR, args, 2);
}

/* EXT 0x0602 WARS_CLAN (NetWarsClanPacket, 125 B) -> v10 "warsClan" [null] or [clan_id, clan_name, clan_logo, banner_color] */
void v10_map_wars_clan(V10Out *o, const uint8_t *body, size_t n) {
    NetWarsClanPacket wc;
    if (n != sizeof wc) {
        o->stop = "malformed";
        return;
    }
    memcpy(&wc, body, sizeof wc);
    if (!wc.has) {
        const KrunkerValue nil = KRUNKER_V_NIL;
        v10_push(o, V10_IN_WARS_CLAN, &nil, 1);
        return;
    }
    const size_t nlen = field_len(body, n, offsetof(NetWarsClanPacket, clan_name), sizeof wc.clan_name);
    const size_t llen = field_len(body, n, offsetof(NetWarsClanPacket, clan_logo), sizeof wc.clan_logo);
    const size_t clen = field_len(body, n, offsetof(NetWarsClanPacket, banner_color), sizeof wc.banner_color);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(wc.clan_id),
        v10_text(o, body + offsetof(NetWarsClanPacket, clan_name), nlen),
        v10_text(o, body + offsetof(NetWarsClanPacket, clan_logo), llen),
        v10_text(o, body + offsetof(NetWarsClanPacket, banner_color), clen),
    };
    v10_push(o, V10_IN_WARS_CLAN, args, 4);
}

/* EXT 0x0801 VOTE_KICK_STATE (NetVoteKickStatePacket, 75 B) -> v10 "vk" [null] or [target, votes, needed, opened, voter] */
void v10_map_vote_kick_state(V10Out *o, const uint8_t *body, size_t n) {
    NetVoteKickStatePacket vk;
    if (n != sizeof vk) {
        o->stop = "malformed";
        return;
    }
    memcpy(&vk, body, sizeof vk);
    if (!vk.active) {
        const KrunkerValue nil = KRUNKER_V_NIL;
        v10_push(o, V10_IN_VOTE_KICK, &nil, 1);
        return;
    }
    const size_t tlen = field_len(body, n, offsetof(NetVoteKickStatePacket, target), sizeof vk.target);
    const size_t vlen = field_len(body, n, offsetof(NetVoteKickStatePacket, voter), sizeof vk.voter);
    const KrunkerValue args[5] = {
        v10_text(o, body + offsetof(NetVoteKickStatePacket, target), tlen),
        KRUNKER_V_NUM(vk.votes),
        KRUNKER_V_NUM(vk.needed),
        KRUNKER_V_BOOL(vk.opened != 0),
        v10_text(o, body + offsetof(NetVoteKickStatePacket, voter), vlen),
    };
    v10_push(o, V10_IN_VOTE_KICK, args, 5);
}

/* EXT 0x0803 KPD_RESPONSE (NetKpdResponsePacket + optional JSON tail) -> v10 "kpd" [code, message, data] */
void v10_map_kpd_response(V10Out *o, const uint8_t *body, size_t n) {
    NetKpdResponsePacket kr;
    if (n < sizeof kr) {
        o->stop = "malformed";
        return;
    }
    memcpy(&kr, body, sizeof kr);
    const size_t mlen = field_len(body, sizeof kr, offsetof(NetKpdResponsePacket, message), sizeof kr.message);
    KrunkerValue data = KRUNKER_V_NIL;
    if (n > sizeof kr) {
        cJSON *j = cJSON_ParseWithLength((const char *)(body + sizeof kr), n - sizeof kr);
        if (j) {
            data = cjson_to_krunker(o, j);
            cJSON_Delete(j);
        }
    }
    const KrunkerValue args[3] = {
        KRUNKER_V_NUM(kr.code),
        v10_text(o, body + offsetof(NetKpdResponsePacket, message), mlen),
        data,
    };
    v10_push(o, V10_IN_KPD_RESPONSE, args, 3);
}

/* EXT 0x0900 MARK_POSITION (NetMarkPositionPacket, 60 B) -> v10 "mpos" [key, {x, y, z}] */
void v10_map_mark_position(V10Out *o, const uint8_t *body, size_t n) {
    NetMarkPositionPacket mp;
    if (n != sizeof mp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&mp, body, sizeof mp);
    const size_t klen = field_len(body, n, offsetof(NetMarkPositionPacket, key), sizeof mp.key);
    static const char *const keys[3] = {"x", "y", "z"};
    const KrunkerValue vals[3] = {KRUNKER_V_NUM(mp.x), KRUNKER_V_NUM(mp.y), KRUNKER_V_NUM(mp.z)};
    const KrunkerValue args[2] = {v10_text(o, body + offsetof(NetMarkPositionPacket, key), klen), v10_obj(o, keys, vals, 3)};
    v10_push(o, V10_IN_MARK_POSITION, args, 2);
}

/* EXT 0x0902 VOTE_FORFEIT (NetVoteForfeitPacket, 44 B) -> v10 "vf" [null] or [initiator, votes, needed, opened, initiator, updateOnly] */
void v10_map_vote_forfeit(V10Out *o, const uint8_t *body, size_t n) {
    NetVoteForfeitPacket vf;
    if (n != sizeof vf) {
        o->stop = "malformed";
        return;
    }
    memcpy(&vf, body, sizeof vf);
    if (!vf.active) {
        const KrunkerValue nil = KRUNKER_V_NIL;
        v10_push(o, V10_IN_VOTE_FORFEIT, &nil, 1);
        return;
    }
    const size_t ilen = field_len(body, n, offsetof(NetVoteForfeitPacket, initiator), sizeof vf.initiator);
    const KrunkerValue init_v = v10_text(o, body + offsetof(NetVoteForfeitPacket, initiator), ilen);
    const KrunkerValue args[6] = {init_v, KRUNKER_V_NUM(vf.votes), KRUNKER_V_NUM(vf.needed),
                                  KRUNKER_V_BOOL(vf.opened != 0), init_v, KRUNKER_V_BOOL(vf.opened == 0)};
    v10_push(o, V10_IN_VOTE_FORFEIT, args, 6);
}

/* EXT 0x0a00 PROP_UPDATE (NetPropUpdatePacket, 9 B) -> v10 "up" [uid, prop_id, skip, switches] */
void v10_map_prop_update(V10Out *o, const uint8_t *body, size_t n) {
    NetPropUpdatePacket pu;
    if (n != sizeof pu) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pu, body, sizeof pu);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(pu.uid),
        KRUNKER_V_NUM(pu.prop_id),
        KRUNKER_V_BOOL(pu.skip != 0),
        pu.switches < 0 ? KRUNKER_V_NIL : KRUNKER_V_NUM(pu.switches),
    };
    v10_push(o, V10_IN_UPDATE_PROP, args, 4);
}

/* EXT 0x0a01 PROP_ROTATION (NetPropRotationPacket, 11 B) -> v10 "prpR" [uid, rot, saved, reset] */
void v10_map_prop_rotation(V10Out *o, const uint8_t *body, size_t n) {
    NetPropRotationPacket pr;
    if (n != sizeof pr) {
        o->stop = "malformed";
        return;
    }
    memcpy(&pr, body, sizeof pr);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(pr.uid),
        KRUNKER_V_BOOL(pr.rot != 0),
        pr.saved_set ? KRUNKER_V_NUM(pr.saved) : KRUNKER_V_NIL,
        KRUNKER_V_BOOL(pr.reset != 0),
    };
    v10_push(o, V10_IN_UPDATE_PROP_ROT, args, 4);
}

/* EXT 0x0b10 TRADE_RESPONSE (NetTradeResponsePacket, >= 5 B) -> v10 "trd" [msg, uid, type] */
void v10_map_trade_response(V10Out *o, const uint8_t *body, size_t n) {
    if (n < offsetof(NetTradeResponsePacket, msg) || n > sizeof(NetTradeResponsePacket)) {
        o->stop = "malformed";
        return;
    }
    uint8_t type = body[0];
    int32_t uid = 0;
    memcpy(&uid, body + 1, sizeof uid);
    const size_t max_msg = n - offsetof(NetTradeResponsePacket, msg);
    const size_t mlen = field_len(body, n, offsetof(NetTradeResponsePacket, msg), max_msg);
    const KrunkerValue args[3] = {
        v10_text(o, body + offsetof(NetTradeResponsePacket, msg), mlen),
        KRUNKER_V_NUM(uid),
        KRUNKER_V_NUM(type),
    };
    v10_push(o, V10_IN_TRADE_RESPONSE, args, 3);
}

/* EXT 0x0b12 TRADE_ITEM (NetTradeItemPacket, 17 B) -> v10 "utrd" [owner_uid, add, skin, copy] */
void v10_map_trade_item(V10Out *o, const uint8_t *body, size_t n) {
    NetTradeItemPacket ti;
    if (n != sizeof ti) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ti, body, sizeof ti);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(ti.owner_uid),
        KRUNKER_V_BOOL(ti.add != 0),
        KRUNKER_V_NUM(ti.skin),
        KRUNKER_V_NUM((double)ti.copy),
    };
    v10_push(o, V10_IN_TRADE_ITEM, args, 4);
}

/* EXT 0x0b13 TRADE_CURRENCY_STATE (NetTradeCurrencyStatePacket, 10 B) -> v10 "utrdc" [owner_uid, action, currency, amount] */
void v10_map_trade_currency_state(V10Out *o, const uint8_t *body, size_t n) {
    NetTradeCurrencyStatePacket tc;
    if (n != sizeof tc) {
        o->stop = "malformed";
        return;
    }
    memcpy(&tc, body, sizeof tc);
    const KrunkerValue args[4] = {
        KRUNKER_V_NUM(tc.owner_uid),
        KRUNKER_V_NUM(tc.action),
        KRUNKER_V_NUM(tc.currency),
        KRUNKER_V_NUM(tc.amount),
    };
    v10_push(o, V10_IN_TRADE_CURRENCY, args, 4);
}

/* EXT 0x0b15 TRADE_CHAT_LINE (NetTradeChatLinePacket, 209 B) -> v10 "tch" [name, msg, type, color] */
void v10_map_trade_chat_line(V10Out *o, const uint8_t *body, size_t n) {
    NetTradeChatLinePacket tc;
    if (n != sizeof tc) {
        o->stop = "malformed";
        return;
    }
    memcpy(&tc, body, sizeof tc);
    const size_t nlen = field_len(body, n, offsetof(NetTradeChatLinePacket, name), sizeof tc.name);
    const size_t mlen = field_len(body, n, offsetof(NetTradeChatLinePacket, msg), sizeof tc.msg);
    const size_t clen = field_len(body, n, offsetof(NetTradeChatLinePacket, color), sizeof tc.color);
    const KrunkerValue args[4] = {
        v10_text(o, body + offsetof(NetTradeChatLinePacket, name), nlen),
        v10_text(o, body + offsetof(NetTradeChatLinePacket, msg), mlen),
        KRUNKER_V_NUM(tc.type),
        v10_text(o, body + offsetof(NetTradeChatLinePacket, color), clen),
    };
    v10_push(o, V10_IN_TRADE_CHAT, args, 4);
}

/* EXT 0x0c00 CAPTCHA (NUL-terminated JSON text) -> v10 "cpt" [challenge] */
void v10_map_captcha(V10Out *o, const uint8_t *body, size_t n) {
    if (!n) {
        o->stop = "malformed";
        return;
    }
    size_t len = n;
    while (len > 0 && body[len - 1] == 0) len--;
    cJSON *j = len ? cJSON_ParseWithLength((const char *)body, len) : NULL;
    KrunkerValue arg;
    if (j) {
        arg = cjson_to_krunker(o, j);
        cJSON_Delete(j);
    } else {
        arg = v10_text(o, body, len);
    }
    v10_push(o, V10_IN_CAPTCHA, &arg, 1);
}

/* EXT 0x8038 KN_OFFICIAL_COUNTDOWN (NetOfficialCountdownPacket, 4 B) -> v10 "gmsg" [null, null, n] */
void v10_map_official_countdown(V10Out *o, const uint8_t *body, size_t n) {
    NetOfficialCountdownPacket cd;
    if (n != sizeof cd) {
        o->stop = "malformed";
        return;
    }
    memcpy(&cd, body, sizeof cd);
    const KrunkerValue args[3] = {KRUNKER_V_NIL, KRUNKER_V_NIL, KRUNKER_V_NUM(cd.n)};
    v10_push(o, V10_IN_UPDATE_GAME_MESSAGE, args, 3);
}

/* EXT 0x8082 KN_OFFICIAL_OBJECT_MOVED (NetObjectMovedPacket, 16 B) -> v10 "objmv" [uid, x, y, z] */
void v10_map_object_moved(V10Out *o, const uint8_t *body, size_t n) {
    NetObjectMovedPacket om;
    if (n != sizeof om) {
        o->stop = "malformed";
        return;
    }
    memcpy(&om, body, sizeof om);
    const KrunkerValue args[4] = {KRUNKER_V_NUM(om.uid), KRUNKER_V_NUM(om.x), KRUNKER_V_NUM(om.y), KRUNKER_V_NUM(om.z)};
    v10_push(o, V10_IN_OBJECT_MOVED, args, 4);
}

void v10_map_death_countdown(V10Out *o, int32_t uid) {
    KrunkerValue args[6] = {KRUNKER_V_NUM(uid), KRUNKER_V_NUM(0), KRUNKER_V_NUM(0), KRUNKER_V_ARRAY(NULL, 0), KRUNKER_V_NIL,
                            KRUNKER_V_BOOL(0)};
    v10_push(o, V10_IN_KILL_PLAYER, args, 6);
}

void v10_map_enter_game(V10Out *o) {
    v10_push(o, V10_IN_ENTER_GAME, (KrunkerValue[]){KRUNKER_V_BOOL(1)}, 1);
}

/* SHOT: NetShotPacket (31 bytes, packed): int32 uid @0, int32 weapon @4, float hit[3] @8, has_normal @20, normal_yaw @21,
 * normal_pitch @25, trail @29, first @30 (mapShot, v10Translate.ts). The tracer "9" is one array argument: [sid, hit x, y, z
 * (0.1), normal yaw, pitch | nil (0.01), trail, shooter x, y, height, z (0.1), bulletType 0, impactType 0]. */
#define SHOT_SIZE 31
void v10_map_shot(V10Out *o, const uint8_t *p, size_t n, const V10Shooter *shooter) {
    if (n != SHOT_SIZE) {
        o->stop = "malformed";
        return;
    }
    const int32_t uid = rd_i32(p, 0);
    const double hit[3] = {r1(rd_f32(p, 8)), r1(rd_f32(p, 12)), r1(rd_f32(p, 16))};
    const int has_normal = p[20] != 0;
    const double normal_yaw = has_normal ? r2(rd_f32(p, 21)) : 0;
    const double normal_pitch = has_normal ? r2(rd_f32(p, 25)) : 0;
    double origin[4] = {hit[0], hit[1], 0, hit[2]}; /* no state: the hit point at height 0 */
    if (shooter) {
        origin[0] = r1(shooter->x);
        origin[1] = r1(shooter->y);
        origin[2] = r1(shooter->height);
        origin[3] = r1(shooter->z);
    }
    const KrunkerValue tracer[13] = {
        KRUNKER_V_NUM(uid), KRUNKER_V_NUM(hit[0]), KRUNKER_V_NUM(hit[1]), KRUNKER_V_NUM(hit[2]),
        has_normal ? KRUNKER_V_NUM(normal_yaw) : KRUNKER_V_NIL, has_normal ? KRUNKER_V_NUM(normal_pitch) : KRUNKER_V_NIL,
        KRUNKER_V_NUM(p[29]), KRUNKER_V_NUM(origin[0]), KRUNKER_V_NUM(origin[1]), KRUNKER_V_NUM(origin[2]), KRUNKER_V_NUM(origin[3]),
        KRUNKER_V_NUM(0), KRUNKER_V_NUM(0),
    };
    v10_push(o, V10_IN_SHOW_TRACER, (KrunkerValue[]){v10_arr(o, tracer, 13)}, 1);
}

/* RECON: NetReconPacket V1 (58 B, pre-WP-C / before HELLO), V2 (72 B, WP-C locks), or V3 (89 B, + grapple)
 * -> the "l" sync array (mapRecon, v10Translate.ts). The inverse of the native client's on_sync_player
 * (krunker_link.c): the 26 slots, by index. */
#define RECON_V1_SIZE 58
#define RECON_V2_SIZE 72
#define RECON_SIZE 89
static KrunkerValue json_value(V10Out *o, const cJSON *j, int depth);

void v10_map_recon(V10Out *o, const uint8_t *p, size_t n) { v10_map_recon_controlled(o, p, n, NULL); }

void v10_map_recon_controlled(V10Out *o, const uint8_t *p, size_t n, const cJSON *controlled) { v10_map_recon_full(o, p, n, NULL, controlled); }

void v10_map_recon_full(V10Out *o, const uint8_t *p, size_t n, const NetPlayerMoveValsPacket *vals, const cJSON *controlled) {
    v10_map_recon_ping(o, p, n, vals, controlled, 0);
}

void v10_map_recon_ping(V10Out *o, const uint8_t *p, size_t n, const NetPlayerMoveValsPacket *vals, const cJSON *controlled,
                        int32_t ping_ms) {
    if (n != RECON_V1_SIZE && n != RECON_V2_SIZE && n != RECON_SIZE) {
        o->stop = "malformed (not a V1/V2/V3 NetReconPacket)";
        return;
    }
    const int flags = p[57];
    const uint16_t wall_jump_c = n >= RECON_V2_SIZE ? rd_u16(p, 58) : 0;
    const double slide_ms = n >= RECON_V2_SIZE ? rd_f64(p, 64) : (double)rd_f32(p, 44) * 1000.0;
    const double can_slide_t_ms = n >= RECON_V2_SIZE ? rd_f32(p, 60) * 1000 : 0;
    KrunkerValue grapple = KRUNKER_V_NIL;
    if (n >= RECON_SIZE && p[72] != 0) {
        const KrunkerValue g[4] = {KRUNKER_V_NUM(rd_f32(p, 73)), KRUNKER_V_NUM(rd_f32(p, 77)), KRUNKER_V_NUM(rd_f32(p, 81)), KRUNKER_V_NUM(rd_f32(p, 85))};
        grapple = v10_arr(o, g, 4);
    }
    KrunkerValue sync[26 + 6 + 1] = {
        KRUNKER_V_NUM(rd_i32(p, 0)), /* inputSN (ack_seq) */
        KRUNKER_V_NUM(ping_ms > 0 ? ping_ms : 0), /* ping from NET_PACKET_PING_RESULT (deob-10.0.3.js:222389, :258311) */
        KRUNKER_V_NUM(rd_f32(p, 4)), KRUNKER_V_NUM(rd_f32(p, 8)), KRUNKER_V_NUM(rd_f32(p, 12)), /* x, y, z */
        KRUNKER_V_NUM(rd_f32(p, 20)), KRUNKER_V_NUM(rd_f32(p, 16)), KRUNKER_V_NUM(rd_f32(p, 24)), /* velY, velX, velZ */
        KRUNKER_V_NUM(rd_f32(p, 28)), /* xDire: the yaw */
        KRUNKER_V_BOOL(flags & 0x01), KRUNKER_V_BOOL(flags & 0x02), KRUNKER_V_BOOL(flags & 0x04), /* onGround, didJump, didJumpW */
        KRUNKER_V_NUM(wall_jump_c), /* wallJumpC */
        KRUNKER_V_NUM(p[56]), /* onWall: the side 1..4, 0 none */
        KRUNKER_V_BOOL(flags & 0x08), /* onLadder */
        KRUNKER_V_NUM(1 - rd_f32(p, 32)), /* aimVal: the inverse of aim_val */
        KRUNKER_V_NUM(rd_f32(p, 36)), /* crouchVal */
        KRUNKER_V_NUM(rd_i32(p, 40)), /* weapon: the loadout index */
        KRUNKER_V_NUM(slide_ms), /* slideTimer, ms */
        KRUNKER_V_BOOL(flags & 0x10), KRUNKER_V_BOOL(flags & 0x20), /* canSlide, onTerrain */
        KRUNKER_V_NUM(rd_f32(p, 48)), KRUNKER_V_NUM(rd_f32(p, 52)), /* xVelC, zVelC */
        grapple,
        KRUNKER_V_NUM(can_slide_t_ms), /* canSlideT, ms */
        KRUNKER_V_NIL, /* protected */
    };
    uint32_t count = 26;
    if (vals && vals->scheme == MOVEMENT_SCHEME_SRM && vals->count == 8) { /* tmpVel goes as one {x, y, z} */
        for (int i = 0; i < 5; i++) sync[count++] = KRUNKER_V_NUM(vals->vals[i]);
        static const char *const xyz[3] = {"x", "y", "z"};
        const KrunkerValue v3[3] = {KRUNKER_V_NUM(vals->vals[5]), KRUNKER_V_NUM(vals->vals[6]), KRUNKER_V_NUM(vals->vals[7])};
        sync[count++] = v10_obj(o, xyz, v3, 3);
    } else if (vals && vals->scheme == MOVEMENT_SCHEME_VEHICLE && vals->count == 3) {
        for (int i = 0; i < 3; i++) sync[count++] = KRUNKER_V_NUM(vals->vals[i]);
    } else {
        vals = NULL;
    }
    if (vals || controlled) sync[count++] = controlled ? json_value(o, controlled, 0) : KRUNKER_V_NUM(0); /* the controlled entity || 0 */
    v10_push(o, V10_IN_SYNC_PLAYER, (KrunkerValue[]){v10_arr(o, sync, count)}, 1);
}

int v10_entity_subtype(const uint16_t subtype) {
    return subtype == NET_EXT_ENTITY_SPAWN || subtype == NET_EXT_ENTITY_REMOVE || subtype == NET_EXT_ENTITY_STATE ||
           subtype == NET_EXT_ENTITY_EVENT || subtype == NET_EXT_ENTITY_ATTACH || subtype == NET_EXT_ENTITY_DETACH ||
           subtype == NET_EXT_KN_OFFICIAL_LIVE_OBJECT || subtype == NET_EXT_KN_OFFICIAL_LIVE_SYNC;
}

void v10_map_entity_record(V10Out *o, const uint16_t subtype, const cJSON *rec) {
    if (!cJSON_IsArray(rec)) {
        o->stop = "malformed (not a JSON array)";
        return;
    }
    const KrunkerValue v = json_value(o, rec, 0);
    const char *label = NULL;
    int spread = 0, wrap = 0, want = 0; /* spread: the record's items are the arguments; wrap: one list of the record */
    switch (subtype) {
    case NET_EXT_ENTITY_SPAWN: label = V10_IN_ENTITY_SPAWN; want = 7; break;
    case NET_EXT_ENTITY_REMOVE: label = V10_IN_ENTITY_REMOVE; spread = 1; want = 2; break;
    case NET_EXT_ENTITY_STATE: label = V10_IN_ENTITY_STATE; wrap = 1; want = 3; break;
    case NET_EXT_ENTITY_EVENT: label = V10_IN_ENTITY_EVENT; spread = 1; want = 4; break;
    case NET_EXT_ENTITY_ATTACH: label = V10_IN_ENTITY_ATTACH; spread = 1; want = 3; break;
    case NET_EXT_ENTITY_DETACH: label = V10_IN_ENTITY_DETACH; spread = 1; want = 2; break;
    case NET_EXT_KN_OFFICIAL_LIVE_OBJECT: label = V10_IN_SYNC_NEW_OBJECTS; wrap = 1; want = 2; break;
    case NET_EXT_KN_OFFICIAL_LIVE_SYNC: label = V10_IN_SYNC_LIVE_OBJECTS; wrap = 1; want = 2; break;
    default: o->stop = "not an entity record"; return;
    }
    if (v.type != KRUNKER_ARRAY || (int)v.len < want) {
        o->stop = "malformed (a short entity record)";
        return;
    }
    if (spread) {
        v10_push(o, label, v.u.items, (uint32_t)want);
    } else if (wrap) {
        const KrunkerValue list = v10_arr(o, &v, 1);
        v10_push(o, label, &list, 1);
    } else {
        v10_push(o, label, &v, 1);
    }
}

/* PICKUP: NetPickupPacket (26 bytes, packed): int32 uid @0, int32 weapon @4 (-1 empty), uint8 active @8, uint8 moved @9,
 * float position[3] @10, int32 ammo @22. The v10 client reads it as the "inat" pickup half (mapPickup, v10Translate.ts). */
void v10_map_pickup(V10Out *o, const uint8_t *p, size_t n) {
    if (n != 26) {
        o->stop = "malformed";
        return;
    }
    /* mapPickup (v10Translate.ts): an empty pickup (weapon -1) has a null weapon (v10.js 173166: void 0 -> nil) and the
     * server's own active flag (173186); the position only when moved */
    const int32_t uid = rd_i32(p, 0);
    const int32_t weapon = rd_i32(p, 4);
    const int empty = weapon < 0;
    const int active = p[8] != 0;
    const int moved = p[9] != 0;
    const KrunkerValue pos[3] = {KRUNKER_V_NUM(rd_f32(p, 10)), KRUNKER_V_NUM(rd_f32(p, 14)), KRUNKER_V_NUM(rd_f32(p, 18))};
    const KrunkerValue args[8] = {
        KRUNKER_V_NUM(-1), KRUNKER_V_NIL, KRUNKER_V_NIL, KRUNKER_V_NUM(uid), empty ? KRUNKER_V_NIL : KRUNKER_V_NUM(weapon),
        KRUNKER_V_BOOL(1), KRUNKER_V_BOOL(active), moved ? v10_arr(o, pos, 3) : KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_PLAYER_INTERACTION, args, 8);
}

/* NetCheatPacket: uint8 flag (NetCheatFlag, shared/include/shared.h), uint8 on. v10 takes the on / off value as the
 * one argument of each label (v10.js 220244 noc, 220262 unl, 220264 fh, 220250 frz). */
int v10_parse_cheat(const uint8_t *p, size_t n, uint8_t *flag, int *on) {
    if (n != 2 || p[1] > 1) return 0;
    *flag = p[0];
    *on = p[1] != 0;
    return 1;
}

const char *v10_cheat_label(uint8_t flag) {
    switch (flag) {
    case 0: return V10_IN_NOCLIP;
    case 1: return V10_IN_UNLIMITED_AMMO;
    case 2: return V10_IN_FORCE_HIDE;
    case 7: return V10_IN_FROZEN;
    default: return NULL; /* borders (3), forcecol (4), third person (5), held (6): no v10 label, the stop names them */
    }
}

/* NetObjectStatePacket: int32 uid, uint8 kind, int32 value (shared.h NetObjectStateKind). */
void v10_map_object_state(V10Out *o, const uint8_t *p, size_t n) {
    if (n != 9) {
        o->stop = "malformed";
        return;
    }
    const int32_t uid = rd_i32(p, 0);
    const uint8_t kind = p[4];
    const int32_t value = rd_i32(p, 5);
    switch (kind) {
    case 0: v10_push(o, V10_IN_DESTROY_GAMEOBJECT, (KrunkerValue[]){KRUNKER_V_NUM(uid)}, 1); break;
    case 1: v10_push(o, V10_IN_RESPAWN_OBJ, (KrunkerValue[]){KRUNKER_V_NUM(uid)}, 1); break;
    case 2: v10_push(o, V10_IN_UPDATE_GATE, (KrunkerValue[]){KRUNKER_V_NUM(uid), KRUNKER_V_BOOL(value != 0)}, 2); break;
    case 3: v10_push(o, V10_IN_UPDATE_BANK, (KrunkerValue[]){KRUNKER_V_NUM(uid), KRUNKER_V_NUM(value)}, 2); break;
    case 4: v10_push(o, V10_IN_TELEPORT_TO_NODE, (KrunkerValue[]){KRUNKER_V_NUM(uid), KRUNKER_V_NUM(value)}, 2); break;
    case 5: v10_push(o, V10_IN_TELEPORT_FROM_NODE, (KrunkerValue[]){KRUNKER_V_NUM(uid)}, 1); break;
    default: {
        char *why = v10_arena(o, 40);
        if (why) snprintf(why, 40, "object kind %d is not mapped", kind);
        o->stop = why ? why : "object kind is not mapped";
    }
    }
}

/* NetGameAnnouncementPacket (the body after the EXT subtype): char message[256], uint8 ranked_queue,
 * char ranked_label[64]. */
void v10_map_game_announcement(V10Out *o, const uint8_t *body, size_t n) {
    if (n != 256 + 1 + 64) {
        o->stop = "malformed";
        return;
    }
    if (body[256] != 0) {
        o->stop = "the ranked-queue action: its v10 label key is not mapped yet";
        return;
    }
    static const char *const keys[2] = {"message", "actions"};
    const KrunkerValue vals[2] = {field_text(o, body, n, 0, 256), v10_arr(o, NULL, 0)};
    v10_push(o, V10_IN_GAME_ANNOUNCEMENT, (KrunkerValue[]){v10_obj(o, keys, vals, 2)}, 1);
}

/* ---- SKINS, SPAWN, the add record, START, LEADERBOARD, LEADER_STATS */

/* NetSkinsPacket (16 bytes) or NetSkinsPacketV2 (40: + PlayerSkinPaints, {color, shader} per slot, patch 6). The paint
 * goes on the add record's weapon slots (v10_player_add_record). */
int v10_parse_skins(const uint8_t *p, size_t n, V10Skins *out) {
    if (n != 16 && n != 40) return 0;
    out->uid = rd_i32(p, 0);
    out->primary = rd_i32(p, 4);
    out->secondary = rd_i32(p, 8);
    out->melee = rd_i32(p, 12);
    out->has_paint = n == 40;
    out->has_copies = out->meta_count = out->style_count = 0; /* a SKINS starts the uid's copies over: its EXTs follow it */
    for (int k = 0; k < 3; k++) {
        out->paint_color[k] = out->has_paint ? rd_i32(p, 16 + 8 * (size_t)k) : -1;
        out->paint_shader[k] = out->has_paint ? rd_i32(p, 20 + 8 * (size_t)k) : -1;
    }
    return 1;
}

int v10_parse_skin_copies(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into) {
    if (n != sizeof(NetSkinCopiesPacket) && n != sizeof(NetSkinCopiesPacketV2)) return 0;
    *uid = rd_i32(body, 0);
    into->has_copies = 1;
    for (int k = 0; k < 3; k++) {
        into->base[k] = rd_i32(body, 4 + 4 * (size_t)k);
        into->seed[k] = rd_i32(body, 16 + 4 * (size_t)k);
        into->copy_wear[k] = n == sizeof(NetSkinCopiesPacketV2) ? rd_f32(body, 28 + 4 * (size_t)k) : -1.0f;
    }
    return 1;
}

int v10_parse_skin_meta(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into) {
    NetSkinMetaPacket m;
    if (n != sizeof m) return 0;
    memcpy(&m, body, sizeof m);
    if (m.count < 0 || m.count > NET_SKIN_META_MAX) return 0;
    *uid = m.uid;
    into->meta_count = m.count;
    for (int i = 0; i < m.count; i++) {
        into->meta[i] = m.e[i];
        into->meta[i].name[NET_SKIN_META_NAME - 1] = 0; /* a name that fills the field is cut, never read past */
    }
    return 1;
}

int v10_parse_skin_styles(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into) {
    NetSkinStylesPacketV2 st;
    if (n != sizeof st.v1 && n != sizeof st) return 0;
    memset(&st, 0, sizeof st);
    memcpy(&st, body, n);
    if (st.v1.count < 0 || st.v1.count > NET_SKIN_STYLES_MAX) return 0;
    *uid = st.v1.uid;
    into->style_count = st.v1.count;
    for (int i = 0; i < st.v1.count; i++) {
        into->style_skin[i] = st.v1.skin[i];
        into->style[i] = st.v1.style[i];
        into->style_wear[i] = n == sizeof st ? st.wear[i] : -1.0f;
    }
    return 1;
}

/* store.skins' counter skins: few (six in v10.0.7's assets), so a short list */
#define V10_COUNTER_MAX 64
static struct {
    int32_t skin;
    int stat; /* index in SKIN_STATS */
} g_counters[V10_COUNTER_MAX];
static int g_counter_count, g_counters_read;

int v10_counter_stats_load(const char *json, size_t n) {
    g_counters_read = 1;
    g_counter_count = 0;
    cJSON *root = json ? cJSON_ParseWithLength(json, n) : NULL;
    if (!cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return 0;
    }
    int index = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, root) {
        const cJSON *attach = cJSON_IsObject(item) ? cJSON_GetObjectItemCaseSensitive(item, "attach") : NULL;
        const cJSON *type = cJSON_IsObject(attach) ? cJSON_GetObjectItemCaseSensitive(attach, "type") : NULL;
        if (cJSON_IsNumber(type) && type->valueint == 1 && g_counter_count < V10_COUNTER_MAX) {
            const cJSON *stat = cJSON_GetObjectItemCaseSensitive(attach, "stat");
            const int si = cJSON_IsString(stat) ? skin_stat_index(stat->valuestring) : -1;
            g_counters[g_counter_count].skin = index;
            g_counters[g_counter_count++].stat = si >= 0 ? si : skin_stat_index("kills");
        }
        index++;
    }
    cJSON_Delete(root);
    return 1;
}

static void counter_stats_read(void) {
    if (g_counters_read) return;
    g_counters_read = 1;
    const char *dir = getenv("KRUNKNATIVE_ASSETS_DIR");
    char path[1024];
    snprintf(path, sizeof path, "%s/skins.json", dir && dir[0] ? dir : "assets");
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[v10-bridge] %s: cannot read it, counter skins carry no count\n", path);
        return;
    }
    char *buf = NULL;
    size_t len = 0, cap = 0, got;
    char chunk[65536];
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) {
        if (len + got > cap) {
            cap = (len + got) * 2;
            char *nb = realloc(buf, cap);
            if (!nb) break;
            buf = nb;
        }
        memcpy(buf + len, chunk, got);
        len += got;
    }
    fclose(f);
    v10_counter_stats_load(buf, len);
    free(buf);
}

const char *v10_counter_stat(int32_t skin) {
    static const char *const stats[SKIN_STAT_COUNT] = SKIN_STATS;
    counter_stats_read();
    for (int i = 0; i < g_counter_count; i++)
        if (g_counters[i].skin == skin) return stats[g_counters[i].stat];
    return NULL;
}

/* One slot of the add record. v10.0.7's getPlayerAddData sends player.skins, meleeIndex and the cosmetic indexes as the
 * server holds them (deob-10.0.7.js:176753): an index, or an owned copy's {i, m} object. The client takes the index from
 * i (iiîiîîî, :24322-24333) and the copy's data from m (iïîìîîï, :24335-24337): m.paint "#rrggbb" or a numeric
 * m.paintShader and m.wear (generateMeshes, :174100-174113 for the melee, :174182-174195 for a weapon; generateMeshData
 * :173593-173651 for a cosmetic, m from :173681-173691), m.seed (iiiíìiî, :24346-24352), m.style (:173602), m[stat] of
 * a counter skin (:173031), m.serial and m.name (the name tag, :176428-176440). A plain index has no m. */
typedef struct {
    int32_t color, shader, seed, serial, style;
    int64_t base;
    float wear;
    const char *name, *stat;
} V10SlotM;

/* A float32 off the wire as the shortest decimal that reads back to it: the account's m.wear is that decimal (0.05,
 * not 0.0500000007) */
static double short_float(float f) {
    char buf[32];
    for (int prec = 6; prec <= 9; prec++) {
        snprintf(buf, sizeof buf, "%.*g", prec, (double)f);
        const double d = strtod(buf, NULL);
        if ((float)d == f) return d;
    }
    return (double)f;
}

static KrunkerValue slot_value(V10Out *o, int32_t index, const V10SlotM *c) {
    if (index < 0) return KRUNKER_V_NUM(index);
    const char *keys[8];
    KrunkerValue vals[8];
    uint32_t n = 0;
    if (c->color >= 0) {
        char hex[8];
        snprintf(hex, sizeof hex, "#%06x", (unsigned)c->color & 0xffffffu);
        keys[n] = "paint";
        vals[n++] = v10_text(o, (const uint8_t *)hex, 7);
    }
    if (c->shader >= 0) { keys[n] = "paintShader"; vals[n++] = KRUNKER_V_NUM(c->shader); }
    if (c->wear >= 0.0f) { keys[n] = "wear"; vals[n++] = KRUNKER_V_NUM(short_float(c->wear)); }
    if (c->serial > 0) { keys[n] = "serial"; vals[n++] = KRUNKER_V_NUM(c->serial); }
    if (c->name && c->name[0]) { keys[n] = "name"; vals[n++] = v10_text(o, (const uint8_t *)c->name, strlen(c->name)); }
    if (c->style > 0) { keys[n] = "style"; vals[n++] = KRUNKER_V_NUM(c->style); }
    /* the seed the server computed (m.seed, else the copy id's hash, skin_copy_seed): as m.seed it reads back the same */
    if (c->seed > 0) { keys[n] = "seed"; vals[n++] = KRUNKER_V_NUM(c->seed); }
    if (c->stat && c->base > 0) { keys[n] = c->stat; vals[n++] = KRUNKER_V_NUM((double)c->base); }
    if (!n) return KRUNKER_V_NUM(index);
    static const char *const slot_keys[2] = {"i", "m"};
    const KrunkerValue slot_vals[2] = {KRUNKER_V_NUM(index), v10_obj(o, keys, vals, n)};
    return v10_obj(o, slot_keys, slot_vals, 2);
}

/* the wear, serial and name tag NET_EXT_KN_SKIN_META gives store index `index` (the copy its slot names, else the
 * plain-index rule's), and the style and wear NET_EXT_KN_SKIN_STYLES gives it */
static void slot_meta(const V10Skins *skins, int32_t index, V10SlotM *c) {
    for (int i = 0; i < skins->meta_count; i++) {
        if (skins->meta[i].skin != index) continue;
        if (c->wear < 0.0f) c->wear = skins->meta[i].wear;
        c->serial = skins->meta[i].serial;
        c->name = skins->meta[i].name;
        break;
    }
    for (int i = 0; i < skins->style_count; i++) {
        if (skins->style_skin[i] != index) continue;
        c->style = skins->style[i];
        if (c->wear < 0.0f) c->wear = skins->style_wear[i];
        break;
    }
}

/* weapon slot k (primary, secondary, melee) */
static KrunkerValue skin_slot(V10Out *o, int32_t index, const V10Skins *skins, int has_skins, int k) {
    if (!has_skins) return KRUNKER_V_NUM(-1);
    V10SlotM c = {.color = -1, .shader = -1, .wear = -1.0f, .base = -1};
    if (skins->has_paint) {
        c.color = skins->paint_color[k];
        c.shader = skins->paint_shader[k];
    }
    if (skins->has_copies) {
        c.seed = skins->seed[k];
        c.wear = skins->copy_wear[k];
        c.base = skins->base[k];
        c.stat = c.base >= 0 ? v10_counter_stat(index) : NULL;
    }
    slot_meta(skins, index, &c);
    return slot_value(o, index, &c);
}

/* a cosmetic slot (hat, body, shoe, waist, face, pet, wrist, back, head) */
static KrunkerValue cosmetic_slot(V10Out *o, int32_t index, const V10Skins *skins, int has_skins) {
    if (!has_skins) return KRUNKER_V_NUM(index);
    V10SlotM c = {.color = -1, .shader = -1, .wear = -1.0f, .base = -1};
    slot_meta(skins, index, &c);
    return slot_value(o, index, &c);
}

/* NetSpawnPacket sizes (shared.h): V2 (106 B, sent before WP-C HELLO), V3 (114 B, WP-C), V4 (150 B, WP-F).
 * V1 (78 B) and truncated sizes are refused. */
#define SPAWN_V2_SIZE 106
#define SPAWN_V3_SIZE 114
#define SPAWN_SIZE 150

int v10_parse_spawn(const uint8_t *p, size_t n, V10Spawn *out) {
    if (n != SPAWN_V2_SIZE && n != SPAWN_V3_SIZE && n != SPAWN_SIZE) return 0;
    out->uid = rd_i32(p, 0);
    out->is_you = p[4] != 0;
    out->active = p[5] != 0;
    out->class_index = rd_i32(p, 6);
    out->team = rd_i32(p, 10);
    out->health = rd_f32(p, 14);
    out->max_health = rd_i32(p, 18);
    for (int k = 0; k < 3; k++) out->position[k] = rd_f32(p, 22 + 4 * (size_t)k);
    for (int k = 0; k < 2; k++) out->direction[k] = rd_f32(p, 34 + 4 * (size_t)k);
    field_copy(p, n, 42, 32, out->name);
    out->secondary_index = rd_i32(p, 74);
    out->skin_color = rd_i32(p, 78);
    out->hair_color = rd_i32(p, 82);
    out->hat = rd_i32(p, 86);
    out->body = rd_i32(p, 90);
    out->waist = rd_i32(p, 94);
    out->face = rd_i32(p, 98);
    out->dye = rd_i32(p, 102);
    if (n >= SPAWN_V3_SIZE) {
        out->attach_index = rd_i32(p, 106);
        out->head_mlt = rd_f32(p, 110);
    } else {
        out->attach_index = -1;
        out->head_mlt = 1.0f;
    }
    if (n >= SPAWN_SIZE) {
        out->head = rd_i32(p, 114);
        out->back = rd_i32(p, 118);
        out->shoe = rd_i32(p, 122);
        out->pet = rd_i32(p, 126);
        out->wrist = rd_i32(p, 130);
        out->charm[0] = rd_i32(p, 134);
        out->charm[1] = rd_i32(p, 138);
        out->player_card = rd_i32(p, 142);
        out->badge = rd_i32(p, 146);
    } else {
        out->head = -1;
        out->back = -1;
        out->shoe = -1;
        out->pet = -1;
        out->wrist = -1;
        out->charm[0] = -1;
        out->charm[1] = -1;
        out->player_card = -1;
        out->badge = -1;
    }
    return 1;
}

KrunkerValue v10_player_add_record(V10Out *o, const V10Spawn *s, const V10Skins *skins, int has_skins, const char *socket_id) {
    char sid[16];
    KrunkerValue f[V10_ADD_RECORD_FIELDS];
    snprintf(sid, sizeof sid, "%d", s->uid);
    const KrunkerValue pair[2] = {skin_slot(o, has_skins ? skins->primary : -1, skins, has_skins, 0),
                                  skin_slot(o, has_skins ? skins->secondary : -1, skins, has_skins, 1)};
    const KrunkerValue charms[2] = {KRUNKER_V_NUM(s->charm[0]), KRUNKER_V_NUM(s->charm[1])};
    const KrunkerValue nil = KRUNKER_V_NIL;

    f[0] = s->is_you ? v10_text(o, (const uint8_t *)socket_id, strlen(socket_id)) : v10_text(o, (const uint8_t *)sid, strlen(sid));
    f[1] = KRUNKER_V_NUM(s->uid);
    f[2] = KRUNKER_V_NUM(js_round(s->position[0]));
    f[3] = KRUNKER_V_NUM(js_round(s->position[1]));
    f[4] = KRUNKER_V_NUM(js_round(s->position[2]));
    f[5] = v10_text(o, (const uint8_t *)s->name, strlen(s->name));
    f[6] = KRUNKER_V_NUM(s->class_index);
    f[7] = KRUNKER_V_NUM(js_round(s->health));
    f[8] = KRUNKER_V_NUM(js_round(s->max_health));
    f[9] = KRUNKER_V_NUM(s->team);
    f[10] = KRUNKER_V_NUM(0); /* level (not in SPAWN) */
    f[11] = KRUNKER_V_NUM(0); /* clan */
    f[12] = v10_arr(o, pair, 2);
    f[13] = cosmetic_slot(o, s->hat, skins, has_skins);
    f[14] = cosmetic_slot(o, s->body, skins, has_skins); /* the v7 ent[4] slot */
    f[15] = s->secondary_index >= 0 ? KRUNKER_V_NUM(s->secondary_index) : nil;
    f[16] = KRUNKER_V_NUM(0); /* hack */
    f[17] = nil;              /* customLoadout */
    f[18] = KRUNKER_V_NUM(s->direction[1]); /* xDire: the yaw (the proxy reads direction[1] the same way) */
    f[19] = skin_slot(o, has_skins ? skins->melee : -1, skins, has_skins, 2);
    f[20] = KRUNKER_V_NUM(s->skin_color < 0 ? -1 : skin_index_from_color(s->skin_color));
    f[21] = KRUNKER_V_NUM(-1); /* propID */
    f[22] = KRUNKER_V_NUM(s->attach_index);
    f[23] = KRUNKER_V_NUM(-1); /* pcStatIndex */
    f[24] = KRUNKER_V_NUM(s->dye);
    f[25] = KRUNKER_V_NUM(0); /* featured */
    f[26] = KRUNKER_V_NUM(-1); /* flg */
    f[27] = KRUNKER_V_NUM(0); /* premium */
    f[28] = f[5];             /* getName */
    f[29] = cosmetic_slot(o, s->shoe, skins, has_skins);
    f[30] = cosmetic_slot(o, s->waist, skins, has_skins);
    f[31] = KRUNKER_V_NUM(0); /* account id */
    if (s->hair_color < 0) {
        f[32] = KRUNKER_V_NUM(0);
    } else {
        char hex[16];
        snprintf(hex, sizeof hex, "#%06llx", (unsigned long long)s->hair_color);
        f[32] = v10_text(o, (const uint8_t *)hex, strlen(hex));
    }
    f[33] = cosmetic_slot(o, s->face, skins, has_skins);
    f[34] = cosmetic_slot(o, s->pet, skins, has_skins);
    f[35] = KRUNKER_V_NUM(s->badge);
    f[36] = cosmetic_slot(o, s->wrist, skins, has_skins);
    f[37] = KRUNKER_V_NUM(0); /* isJuggernaut */
    f[38] = KRUNKER_V_NUM(s->head_mlt);
    f[39] = v10_arr(o, charms, 2);
    f[40] = KRUNKER_V_NUM(0); /* upgrades */
    f[41] = cosmetic_slot(o, s->back, skins, has_skins);
    f[42] = cosmetic_slot(o, s->head, skins, has_skins);
    f[43] = KRUNKER_V_NUM(s->player_card);
    for (int i = 44; i <= 51; i++) f[i] = KRUNKER_V_NUM(0); /* isBot, isBusy, rank, clanId, clanLogo, clan, clanBannerColor, verified */
    f[52] = KRUNKER_V_NUM(-1); /* titleIndex */
    return v10_arr(o, f, V10_ADD_RECORD_FIELDS);
}

void v10_start_game(V10Out *o, const V10Spawn *spawn, int32_t game_timer, int32_t chall_mode, KrunkerValue out[8]) {
    const int32_t s = game_timer > 0 ? game_timer : 0;
    char buf[32];
    const int len = snprintf(buf, sizeof buf, "%02d:%02d", s / 60, s % 60);
    out[0] = v10_text(o, (const uint8_t *)buf, len > 0 ? (size_t)len : 0);
    out[1] = KRUNKER_V_NUM(spawn->team);
    out[2] = KRUNKER_V_NUM(0);
    out[3] = KRUNKER_V_NUM(chall_mode);
    out[4] = KRUNKER_V_NUM(0);
    out[5] = KRUNKER_V_NUM(1);
    out[6] = KRUNKER_V_NIL;
    out[7] = KRUNKER_V_NUM(spawn->class_index);
}

/* NetLeaderboardPacket: uint8 count, then 16 rows of int32 uid, score, kills, deaths (257 bytes). */
#define LEADERBOARD_SIZE (1 + 16 * 16)
#define LEADER_MAX 16 /* syncLeaders' cap: 16 rows (deob-10.0.7.js:176118) */
#define MODE_ID_FFA 0

static size_t key_count(const char *const *keys) {
    size_t n = 0;
    while (keys && keys[n]) n++;
    return n;
}

/* 1: the mode's leaderStats are the LEADERBOARD's own columns (score, kills, deaths), so "7" goes out with it. 0: other
 * columns, carried by the LEADER_STATS that follows. -1: a mode id the table does not have. */
static int leaders_are_board(int32_t mode_index) {
    const char *const *keys = mode_columns_leader_stats(mode_index);
    if (!keys) return -1;
    return key_count(keys) == 3 && !strcmp(keys[0], "score") && !strcmp(keys[1], "kills") && !strcmp(keys[2], "deaths");
}

void v10_map_leaderboard(V10Out *o, const uint8_t *p, size_t n, int32_t mode_index, int32_t *rows, size_t *count) {
    *count = 0;
    if (n != LEADERBOARD_SIZE) {
        o->stop = "malformed";
        return;
    }
    const int board = leaders_are_board(mode_index);
    if (board < 0) {
        o->stop = "a mode with no leaderStats in the mode table";
        return;
    }
    const size_t rc = p[0] < LEADER_MAX ? p[0] : LEADER_MAX;
    KrunkerValue *vals = rc && board ? v10_arena(o, rc * 4 * sizeof *vals) : NULL;
    for (size_t i = 0; i < rc; i++) {
        const size_t at = 1 + i * 16;
        for (int k = 0; k < 4; k++) {
            const int32_t v = rd_i32(p, at + 4 * (size_t)k);
            rows[i * 4 + k] = v;
            if (vals) vals[i * 4 + k] = KRUNKER_V_NUM(v);
        }
    }
    *count = rc * 4;
    if (board) v10_push(o, V10_IN_UPDATE_LEADERS, (KrunkerValue[]){v10_arr(o, vals, (uint32_t)(rc * 4))}, 1);
}

/* NetLeaderStatsPacket: uint8 count, uint8 stat_count, int32 uid[16], int32 values[16][4] (322 bytes). */
#define LEADER_STATS_SIZE (2 + 16 * 4 + 16 * 4 * 4)

void v10_map_leader_stats(V10Out *o, const uint8_t *p, size_t n, int32_t mode_index, const int32_t *rows, size_t row_count,
                          int have_rows) {
    if (n != LEADER_STATS_SIZE) {
        o->stop = "malformed";
        return;
    }
    if (!have_rows) {
        o->stop = "no LEADERBOARD before it";
        return;
    }
    const int board = leaders_are_board(mode_index);
    if (board < 0) {
        o->stop = "a mode with no leaderStats in the mode table";
        return;
    }
    const size_t keys = key_count(mode_columns_leader_stats(mode_index));
    const size_t count = p[0] < LEADER_MAX ? p[0] : LEADER_MAX;
    if (p[1] != keys) {
        o->stop = "the columns differ from the mode's leaderStats";
        return;
    }
    if (row_count != count * 4) {
        o->stop = "the rows differ from the LEADERBOARD";
        return;
    }
    for (size_t i = 0; i < count; i++) {
        if (rd_i32(p, 2 + i * 4) != rows[i * 4]) {
            o->stop = "the rows differ from the LEADERBOARD";
            return;
        }
    }
    if (board) { /* the rows it repeats went out as "7" with the LEADERBOARD */
        for (size_t i = 0; i < count; i++)
            for (size_t k = 0; k < 3; k++)
                if (rd_i32(p, 2 + 16 * 4 + (i * 4 + k) * 4) != rows[i * 4 + 1 + k]) {
                    o->stop = "the values differ from the LEADERBOARD";
                    return;
                }
        return;
    }
    /* syncLeaders (deob-10.0.7.js:176107-176130): flat [sid, then one value per leaderStats key], each key through statForm
     * or the shared formatters, which the server applied (mode_leader_stat_value) */
    KrunkerValue *vals = count ? v10_arena(o, count * (keys + 1) * sizeof *vals) : NULL;
    if (count && !vals) return;
    for (size_t i = 0; i < count; i++) {
        vals[i * (keys + 1)] = KRUNKER_V_NUM(rows[i * 4]);
        for (size_t k = 0; k < keys; k++) vals[i * (keys + 1) + 1 + k] = KRUNKER_V_NUM(rd_i32(p, 2 + 16 * 4 + (i * 4 + k) * 4));
    }
    v10_push(o, V10_IN_UPDATE_LEADERS, (KrunkerValue[]){v10_arr(o, vals, (uint32_t)(count * (keys + 1)))}, 1);
}

/* ---- MODE_SYNC_V7, DOM_UPDATE, AI_SYNC_V7, AI_ADD_V7, STATE, CHAT_V7 */

/* NetModeSyncV7Packet (65 bytes): team_scores[6] @0, rounds_left @24, has_round_wins @28, team_round_wins[6] @29,
 * lockout_ms @53, objective_uid @57, objective_ms @61. */
#define MODE_SYNC_SIZE 65

void v10_map_mode_sync(V10Out *o, const uint8_t *p, size_t n, int objective_weapon) {
    if (n != MODE_SYNC_SIZE) {
        o->stop = "malformed";
        return;
    }
    for (int t = 1; t <= 5; t++) {
        const int32_t score = rd_i32(p, (size_t)t * 4);
        if (score != 0) v10_push(o, V10_IN_TEAM_SCORE, (KrunkerValue[]){KRUNKER_V_NUM(t), KRUNKER_V_NUM(score)}, 2);
    }
    if (rd_i32(p, 24) != 0) {
        o->stop = "rounds: rds with the round flag false is the round switch (it deactivates every player, v10.js 218999); a join needs another flag, not verified";
        return;
    }
    const int32_t lockout = rd_i32(p, 53);
    if (lockout > 0) v10_push(o, V10_IN_UPDATE_LOCKOUT_TIM, (KrunkerValue[]){KRUNKER_V_NUM(lockout)}, 1);
    const int32_t objective = rd_i32(p, 57);
    if (objective >= 0 && !objective_weapon)
        v10_push(o, V10_IN_SET_OBJECTIVE, (KrunkerValue[]){KRUNKER_V_NUM(objective), KRUNKER_V_NUM(rd_i32(p, 61)), KRUNKER_V_BOOL(1)}, 3);
}

/* NetDomUpdatePacket (497 bytes): uint8 count, then 16 zones of 31 bytes (see mapDomUpdate). */
#define DOM_ZONE_SIZE 31
#define DOM_MAX_ZONES 16
#define DOM_UPDATE_SIZE (1 + DOM_MAX_ZONES * DOM_ZONE_SIZE)

void v10_map_dom_update(V10Out *o, const uint8_t *p, size_t n) {
    if (n != DOM_UPDATE_SIZE) {
        o->stop = "malformed";
        return;
    }
    const size_t count = p[0] < DOM_MAX_ZONES ? p[0] : DOM_MAX_ZONES;
    if (count == 0) return;
    for (size_t z = 0; z < count; z++) {
        if (rd_i32(p, 1 + z * DOM_ZONE_SIZE + 27) < 0) {
            o->stop = "a domination zone with no map object id";
            return;
        }
    }
    KrunkerValue *flat = v10_arena(o, count * 6 * sizeof *flat);
    if (!flat) return;
    for (size_t z = 0; z < count; z++) {
        const size_t at = 1 + z * DOM_ZONE_SIZE;
        const int32_t last_team_on = rd_i32(p, at + 12);
        const size_t teams_n = p[at + 16] < 6 ? p[at + 16] : 6;
        KrunkerValue teams[6];
        for (size_t t = 0; t < teams_n; t++) teams[t] = KRUNKER_V_NUM((int8_t)p[at + 17 + t]);
        KrunkerValue *f = flat + z * 6;
        f[0] = KRUNKER_V_NUM(rd_i32(p, at + 27));
        f[1] = KRUNKER_V_NUM(rd_i32(p, at + 4));
        f[2] = KRUNKER_V_NUM(rd_f32(p, at + 8));
        f[3] = last_team_on ? KRUNKER_V_NUM(last_team_on) : KRUNKER_V_NIL;
        f[4] = v10_arr(o, teams, (uint32_t)teams_n);
        f[5] = KRUNKER_V_NUM(or1(rd_f32(p, at + 23)));
    }
    v10_push(o, V10_IN_UPDATE_DOM_ZONE, (KrunkerValue[]){KRUNKER_V_ARRAY(flat, (uint32_t)(count * 6))}, 1);
}

/* NetAISyncV7Packet (498 bytes): uint8 first @0, uint8 count @1, then 16 entries of 31 bytes. */
#define AI_SYNC_ENTRY_SIZE 31
#define AI_SYNC_MAX 16

int v10_parse_bot_sync_chunk(const uint8_t *p, size_t n, V10BotChunk *out) {
    const int count = n >= 2 ? p[1] : -1;
    if (count < 0 || count > AI_SYNC_MAX || n != 2 + (size_t)count * AI_SYNC_ENTRY_SIZE) return 0;
    out->first = p[0] != 0;
    out->count = (size_t)count;
    for (int i = 0; i < count; i++) {
        const size_t at = 2 + (size_t)i * AI_SYNC_ENTRY_SIZE;
        V10BotEntry *e = &out->entries[i];
        e->sid = rd_i32(p, at);
        e->x = r1(rd_f32(p, at + 4));
        e->y = r1(rd_f32(p, at + 8));
        e->z = r1(rd_f32(p, at + 12));
        e->xd = r2(rd_f32(p, at + 16));
        e->yd = r2(rd_f32(p, at + 20));
        e->health = (int32_t)floor((double)rd_i32(p, at + 24));
        e->did_move = p[at + 28] != 0;
        e->team = rd_i16(p, at + 29);
    }
    return 1;
}

KrunkerValue v10_bot_sync_list(V10Out *o, const V10BotEntry *entries, size_t count) {
    KrunkerValue *v = count ? v10_arena(o, count * 9 * sizeof *v) : NULL;
    for (size_t i = 0; i < count; i++) {
        KrunkerValue *f = v + i * 9;
        f[0] = KRUNKER_V_NUM(entries[i].sid);
        f[1] = KRUNKER_V_NUM(entries[i].x);
        f[2] = KRUNKER_V_NUM(entries[i].y);
        f[3] = KRUNKER_V_NUM(entries[i].z);
        f[4] = KRUNKER_V_NUM(entries[i].xd);
        f[5] = KRUNKER_V_NUM(entries[i].yd);
        f[6] = KRUNKER_V_NUM(entries[i].health);
        f[7] = KRUNKER_V_BOOL(entries[i].did_move);
        f[8] = KRUNKER_V_NUM(entries[i].team);
    }
    return KRUNKER_V_ARRAY(v, (uint32_t)(count * 9));
}

/* NetAIAddV7Packet (packed, 237 bytes): see mapBotAdd in v10Translate.ts for the field offsets. */
#define AI_ADD_V7_SIZE 237

void v10_map_bot_add(V10Out *o, const uint8_t *p, size_t n) {
    if (n != AI_ADD_V7_SIZE) {
        o->stop = "malformed";
        return;
    }
    KrunkerValue dat = KRUNKER_V_NUM(0);
    if (p[60] != 0) {
        static const char *const keys[28] = {"hasAnim", "animS", "soundR", "team", "health", "mSize", "mYOff", "mROff",
                                             "hbh", "asset", "idl", "src", "noVis", "tagScale", "lvl", "side",
                                             "opacity", "alphaTest", "texEncode", "noSmooth", "noFog", "fTrans",
                                             "frames", "frameT", "rAnim", "rAnimA", "bobD", "bobS"};
        const KrunkerValue vals[28] = {
            KRUNKER_V_NUM(p[61] ? 1 : 0),
            KRUNKER_V_NUM(rd_f32(p, 68)),
            KRUNKER_V_NUM(rd_f32(p, 72)),
            KRUNKER_V_NUM(rd_i16(p, 66)),
            KRUNKER_V_NUM(rd_f32(p, 76)),
            KRUNKER_V_NUM(rd_f32(p, 80)),
            KRUNKER_V_NUM(rd_f32(p, 84)),
            KRUNKER_V_NUM(rd_f32(p, 88)),
            KRUNKER_V_NUM(r1(or1(rd_f32(p, 92)))),
            field_text(o, p, n, 96, 16),
            KRUNKER_V_NUM(rd_i32(p, 112)),
            field_text(o, p, n, 116, 24),
            KRUNKER_V_NUM(p[62] ? 1 : 0),
            KRUNKER_V_NUM(or1(rd_f32(p, 140))),
            KRUNKER_V_NUM(rd_i16(p, 144)),
            KRUNKER_V_NUM(p[146]),
            KRUNKER_V_NUM(rd_f32(p, 147)),
            KRUNKER_V_NUM(rd_f32(p, 151)),
            KRUNKER_V_NUM(p[155]),
            KRUNKER_V_BOOL(p[65] != 0),
            KRUNKER_V_BOOL(p[63] != 0),
            KRUNKER_V_BOOL(p[64] != 0),
            KRUNKER_V_NUM(p[156]),
            KRUNKER_V_NUM(rd_f32(p, 157)),
            KRUNKER_V_NUM(rd_f32(p, 161)),
            KRUNKER_V_NUM(p[165]),
            KRUNKER_V_NUM(rd_f32(p, 166)),
            KRUNKER_V_NUM(rd_f32(p, 170)),
        };
        dat = v10_obj(o, keys, vals, 28);
    }
    const KrunkerValue args[7] = {
        KRUNKER_V_NUM(rd_i32(p, 0)),
        KRUNKER_V_NUM(rd_i32(p, 4)),
        field_text(o, p, n, 8, 40),
        KRUNKER_V_NUM(r1(rd_f32(p, 48))),
        KRUNKER_V_NUM(r1(rd_f32(p, 52))),
        KRUNKER_V_NUM(r1(rd_f32(p, 56))),
        dat,
    };
    /* one record argument: the client's aai handler takes the AI.getData array (record[6] is dat) */
    const KrunkerValue rec[1] = {v10_arr(o, args, 7)};
    v10_push(o, V10_IN_C_SPAWN, rec, 1);
}

/* NetStatePacket: V1 (57 B, pre-1.4.5 / before HELLO) and V2 (79 B, protocol 1.4.5+).
 * See mapState in v10Translate.ts. */
#define STATE_V1_SIZE 57
#define STATE_SIZE 79

int v10_map_state(const uint8_t *p, size_t n, V10StateRec *out) {
    if (n != STATE_V1_SIZE && n != STATE_SIZE) return 0;
    const double rad = 180.0 / 3.14159265358979323846; /* 180 / Math.PI */
    out->uid = rd_i32(p, 0);
    out->x = r2(rd_f32(p, 13));
    out->y = r2(rd_f32(p, 17));
    out->z = r2(rd_f32(p, 21));
    out->x_dire = js_round(rd_f32(p, 41) * rad); /* the yaw */
    out->y_dire = js_round(rd_f32(p, 37) * rad); /* the pitch */
    out->crouch = js_round(rd_f32(p, 53));
    out->loadout = rd_i32(p, 9);
    out->aim = rd_f32(p, 49) != 0; /* NaN !== 0 is true, as in the TS */
    out->height = 11.0 - 3.0 * rd_f32(p, 53); /* constants_v10.c: player_height 11, crouch_distance 3 */
    if (n == STATE_SIZE) {
        out->step_val = rd_f32(p, 57);
        out->on_ground = p[61] != 0;
        out->grapple_on = p[62] != 0;
        for (int k = 0; k < 3; k++) out->grapple[k] = js_round(rd_f32(p, 63 + 4 * (size_t)k));
        out->ping = js_round(rd_f32(p, 75));
    } else {
        out->step_val = 0;
        out->on_ground = 0;
        out->grapple_on = 0;
        for (int k = 0; k < 3; k++) out->grapple[k] = 0;
        out->ping = 0;
    }
    return 1;
}

KrunkerValue v10_state_record(V10Out *o, const V10StateRec *r) {
    KrunkerValue f[V10_STATE_FIELDS];
    const KrunkerValue grapple[3] = {KRUNKER_V_NUM(r->grapple[0]), KRUNKER_V_NUM(r->grapple[1]), KRUNKER_V_NUM(r->grapple[2])};
    f[0] = KRUNKER_V_NUM(r->uid);
    f[1] = KRUNKER_V_NUM(r->x);
    f[2] = KRUNKER_V_NUM(r->y);
    f[3] = KRUNKER_V_NUM(r->z);
    f[4] = KRUNKER_V_NUM(r->x_dire);
    f[5] = KRUNKER_V_NUM(r->y_dire);
    f[6] = KRUNKER_V_NUM(r->step_val);
    f[7] = KRUNKER_V_NUM(r->on_ground ? 1 : 0);
    f[8] = KRUNKER_V_NUM(r->crouch);
    f[9] = KRUNKER_V_NUM(r->loadout);
    f[10] = KRUNKER_V_NUM(r->aim ? 1 : 0);
    f[11] = r->grapple_on ? v10_arr(o, grapple, 3) : KRUNKER_V_NUM(0);
    f[12] = KRUNKER_V_NUM(r->ping);
    return v10_arr(o, f, V10_STATE_FIELDS);
}

/* CHAT_V7 (330 bytes): int8 channel @0, int32 account @1, then NetChatPacket: int32 uid @5, uint8 kind @9,
 * name[32] @10, text[288] @42. */
#define CHAT_V7_SIZE 330

KrunkerValue v10_escape_html(V10Out *o, const uint8_t *s, size_t n) {
    uint8_t *clean = malloc(3 * n + 1);
    if (!clean) {
        o->oom = 1;
        return KRUNKER_V_NIL;
    }
    const size_t cn = utf8_sanitize(s, n, clean);
    size_t total = 0;
    for (size_t i = 0; i < cn; i++) {
        switch (clean[i]) {
        case '&': total += 5; break;
        case '<': case '>': total += 4; break;
        case '"': total += 6; break;
        case '\'': total += 6; break;
        default: total += 1;
        }
    }
    uint8_t *out = v10_arena(o, total + 1);
    if (out) {
        size_t w = 0;
        for (size_t i = 0; i < cn; i++) {
            const char *rep = NULL;
            switch (clean[i]) {
            case '&': rep = "&amp;"; break;
            case '<': rep = "&lt;"; break;
            case '>': rep = "&gt;"; break;
            case '"': rep = "&quot;"; break;
            case '\'': rep = "&#x27;"; break;
            default: break;
            }
            if (rep) {
                memcpy(out + w, rep, strlen(rep));
                w += strlen(rep);
            } else {
                out[w++] = clean[i];
            }
        }
    }
    KrunkerValue v = out ? KRUNKER_V_STRN((const char *)out, total) : KRUNKER_V_NIL;
    free(clean);
    return v;
}

/* The text of the found-junk line: /^You found \[([0-9]+\.[0-9]{2})\] Junk$/ (the amount is copied). */
static int junk_amount(const uint8_t *s, size_t n, const uint8_t **amount, size_t *alen) {
    static const char pre[] = "You found [";
    static const char post[] = "] Junk";
    const size_t pl = sizeof pre - 1, ql = sizeof post - 1;
    if (n < pl + ql + 4 || memcmp(s, pre, pl) || memcmp(s + n - ql, post, ql)) return 0;
    const uint8_t *a = s + pl;
    const size_t an = n - pl - ql;
    size_t i = 0;
    while (i < an && isdigit(a[i])) i++;
    if (i == 0 || i + 3 != an || a[i] != '.' || !isdigit(a[i + 1]) || !isdigit(a[i + 2])) return 0;
    *amount = a;
    *alen = an;
    return 1;
}

/* chatLine (v10Translate.ts): kinds 3 (found junk) and 4 (ranked) are the lines v10 builds itself; 0 to 2 are the
 * player, game and server lines, with the channel and the account id the packet carried (a v3 line has neither). */
static void chat_line(V10Out *o, uint8_t kind, const uint8_t *raw, size_t raw_len, const uint8_t *name, size_t name_len,
                      int32_t channel, int has_account, int32_t account) {
    if (kind == 3) {
        uint8_t clean[3 * V10_CHAT_TEXT_SIZE];
        const size_t cn = utf8_sanitize(raw, raw_len, clean);
        const uint8_t *amount = NULL;
        size_t alen = 0;
        if (!junk_amount(clean, cn, &amount, &alen)) {
            o->stop = "a found-junk line that is not the v10 form";
            return;
        }
        const char *a = "<span style='color:#fff'>You</span> found <span style='color:#cc51f8'>[";
        const char *b = "]</span> Junk";
        const size_t total = strlen(a) + alen + strlen(b);
        uint8_t *html = v10_arena(o, total + 1);
        if (!html) return;
        memcpy(html, a, strlen(a));
        memcpy(html + strlen(a), amount, alen);
        memcpy(html + strlen(a) + alen, b, strlen(b));
        v10_push(o, V10_IN_ADD_CHAT, (KrunkerValue[]){KRUNKER_V_NUM(-1), KRUNKER_V_NIL, KRUNKER_V_STRN((const char *)html, total), KRUNKER_V_NUM(1)}, 4);
        return;
    }
    if (kind == 4) {
        const KrunkerValue text = v10_escape_html(o, raw, raw_len);
        const KrunkerValue args[5] = {KRUNKER_V_NUM(-1), KRUNKER_V_NIL, text, KRUNKER_V_NUM(2), KRUNKER_V_STR("#5ce05a")};
        v10_push(o, V10_IN_ADD_CHAT, args, 5);
        return;
    }
    if (kind > 2) {
        char *why = v10_arena(o, 40);
        if (why) snprintf(why, 40, "chat kind %d has no v10 kind", kind);
        o->stop = why ? why : "chat kind has no v10 kind";
        return;
    }
    const KrunkerValue nm = kind == 2 ? KRUNKER_V_NIL : v10_escape_html(o, name, name_len);
    const KrunkerValue text = v10_escape_html(o, raw, raw_len);
    const KrunkerValue args[8] = {
        KRUNKER_V_NUM(channel), nm, text, KRUNKER_V_NUM(kind), KRUNKER_V_NIL, KRUNKER_V_NIL,
        has_account ? KRUNKER_V_NUM(account) : KRUNKER_V_NIL, KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_ADD_CHAT, args, 8);
}

/* CHAT_V7 (330 bytes): see the layout in v10Translate.ts (mapChatV7). */
void v10_map_chat_v7(V10Out *o, const uint8_t *p, size_t n) {
    if (n != CHAT_V7_SIZE) {
        o->stop = "malformed";
        return;
    }
    chat_line(o, p[9], p + 42, field_len(p, n, 42, V10_CHAT_TEXT_SIZE), p + 10, field_len(p, n, 10, 32), (int8_t)p[0], 1, rd_i32(p, 1));
}

/* NetChatPacket (325 bytes, the v3 line): int32 uid @0, uint8 kind @4, name[32] @5, text[288] @37. A v7 peer still gets
 * it for the game, server and trigger lines. No channel and no account: channel -1 (all), account null (mapChat). */
#define CHAT_V3_SIZE 325

void v10_map_chat(V10Out *o, const uint8_t *p, size_t n) {
    if (n != CHAT_V3_SIZE) {
        o->stop = "malformed";
        return;
    }
    chat_line(o, p[4], p + 37, field_len(p, n, 37, V10_CHAT_TEXT_SIZE), p + 5, field_len(p, n, 5, 32), -1, 0, 0);
}

/* NetMatchVoteStatePacket (170 bytes): count uint8 @0 (0: no vote), voted int8 @1 (ours, -1 none), entries[4] @2, 42 bytes
 * each: mode_id int32, map_index int32, votes uint16, map_name[32]. v10 "mv" is [vo, mts] (mapMatchVoteState). */
#define MATCH_VOTE_STATE_SIZE 170
#define MATCH_VOTE_ENTRY_SIZE 42
#define NET_MATCH_PICKS 4

void v10_map_match_vote(V10Out *o, const uint8_t *p, size_t n, const char *socket_id) {
    if (n != MATCH_VOTE_STATE_SIZE || p[0] > NET_MATCH_PICKS) {
        o->stop = "malformed";
        return;
    }
    const size_t count = p[0];
    const int voted = (int8_t)p[1];
    KrunkerValue *mts = count ? v10_arena(o, count * sizeof *mts) : NULL;
    KrunkerValue *kv = v10_arena(o, 2 * (2 * count + 1) * sizeof *kv);
    if (!kv || (count && !mts)) return;
    size_t pairs = 0;
    for (size_t i = 0; i < count; i++) {
        const size_t at = 2 + i * MATCH_VOTE_ENTRY_SIZE;
        char option[32];
        snprintf(option, sizeof option, "%d,%d", (int)rd_i32(p, at), (int)rd_i32(p, at + 4));
        const int votes = rd_u16(p, at + 8);
        const int own = voted == (int)i && votes > 0;
        const KrunkerValue opt = v10_text(o, (const uint8_t *)option, strlen(option));
        mts[i] = opt;
        if (own) {
            kv[2 * pairs] = v10_text(o, (const uint8_t *)socket_id, strlen(socket_id));
            kv[2 * pairs + 1] = v10_arr(o, (KrunkerValue[]){opt, KRUNKER_V_NUM(1)}, 2);
            pairs++;
        }
        if (votes - own > 0) {
            char key[24];
            snprintf(key, sizeof key, "vote%zu", i);
            kv[2 * pairs] = v10_text(o, (const uint8_t *)key, strlen(key));
            kv[2 * pairs + 1] = v10_arr(o, (KrunkerValue[]){opt, KRUNKER_V_NUM(votes - own)}, 2);
            pairs++;
        }
    }
    const KrunkerValue args[2] = {KRUNKER_V_MAP(kv, (uint32_t)pairs), v10_arr(o, mts, (uint32_t)count)};
    v10_push(o, V10_IN_UPD_MATCH_VOTE, args, 2);
}

/* NET_PACKET_END: see v10_translate.h. didWin is the v7 "didWin": true for a victory, false for a defeat, -1 no winner. */
#define END_SIZE 330
int v10_parse_end_medals(const uint8_t *p, size_t n, NetEndMedalsPacket *out) {
    NetEndMedalsPacket m;
    if (n != sizeof m) return 0;
    memcpy(&m, p, sizeof m);
    if (m.count > PLAYER_MEDAL_SLOTS) return 0;
    for (int i = 0; i < m.count; i++)
        if (m.medals[i].index >= PROGRESSION_MEDAL_COUNT) return 0;
    *out = m; /* written only when the packet is valid: a refused one leaves out as it was */
    return 1;
}

#define END_BOARD_AT 9        /* NetEndPacket: the board (uint8 count, 16 x {uid, score, kills, deaths}) after result and next_round */
#define END_REWARDS_AT 266     /* NetEndPacket: rewards[16] after the board */
#define MODE_END_MODE_AT 0     /* NetModeEndPacket: mode_id int32 */

int v10_mode_end_is_ffa(const uint8_t *p, size_t n) {
    if (n < 4) return -1;
    return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24) == MODE_ID_FFA;
}

#define MODE_END_SIZE ((size_t)sizeof(NetModeEndPacket))
#define MODE_END_WINNER_AT offsetof(NetModeEndPacket, winner_team)
#define MODE_END_COUNT_AT offsetof(NetModeEndPacket, count)
#define MODE_END_ENTRIES_AT offsetof(NetModeEndPacket, entries)
#define MODE_END_ENTRY_SIZE sizeof(NetModeEndEntry)
#define MODE_END_STATS_AT offsetof(NetModeEndEntry, stats)

int v10_mode_end_id(const uint8_t *p, size_t n) {
    if (n != MODE_END_SIZE) return -1;
    const int32_t id = rd_i32(p, MODE_END_MODE_AT);
    return mode_columns(id) ? id : -1;
}

/* MODE_END's stats of `uid` (NULL: none) */
static const uint8_t *mode_end_entry(const uint8_t *mode_end, int32_t uid) {
    if (!mode_end) return NULL;
    const size_t count = mode_end[MODE_END_COUNT_AT] < NET_MODE_END_MAX ? mode_end[MODE_END_COUNT_AT] : NET_MODE_END_MAX;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *e = mode_end + MODE_END_ENTRIES_AT + i * MODE_END_ENTRY_SIZE;
        if (rd_i32(e, 0) == uid) return e;
    }
    return NULL;
}

static int32_t mode_end_stat(const uint8_t *entry, NetModeStat stat) {
    return entry ? rd_i16(entry, MODE_END_STATS_AT + 2 * (size_t)stat) : 0;
}

/* the MODE_END stat a column reads as is, -1 none: the statForm of obj / objective (objectiveScore || 0), weapon (weaponTier),
 * infected / found (convs), confirms and denies (|| 0), and the plain player fields (deob-10.0.7.js:18315-18355) */
static int end_column_stat(const char *col) {
    static const struct {
        const char *col;
        NetModeStat stat;
    } k[] = {
        {"obj", NET_MODE_STAT_OBJECTIVE},   {"objective", NET_MODE_STAT_OBJECTIVE}, {"caps", NET_MODE_STAT_CAPS},
        {"confirms", NET_MODE_STAT_CONFIRMS}, {"denies", NET_MODE_STAT_DENIES},   {"weapon", NET_MODE_STAT_WEAPON_TIER},
        {"setbacks", NET_MODE_STAT_SETBACKS}, {"melees", NET_MODE_STAT_MELEES},   {"infected", NET_MODE_STAT_CONVS},
        {"found", NET_MODE_STAT_CONVS},       {"lives", NET_MODE_STAT_LIVES},     {"assists", NET_MODE_STAT_ASSISTS},
        {"deposits", NET_MODE_STAT_DEPOSITS}, {"pickups", NET_MODE_STAT_PICKUPS},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (!strcmp(k[i].col, col)) return (int)k[i].stat;
    return -1;
}

/* statForm.time: player.timer || "DNF", Race "MM:SS.t", Raid "MM:SS" (mode_columns_time_text, as the KN client prints it).
 * MODE_END's time is the tenths + 1, 0 for none. */
static KrunkerValue end_time_cell(V10Out *o, int32_t mode_id, int32_t stat) {
    char text[32];
    mode_columns_time_text(mode_id, stat, text, sizeof text);
    return v10_text(o, (const uint8_t *)text, strlen(text));
}

/* one row of the end table, from the END's board and MODE_END (rows 0-15) or from a NET_EXT_KN_END_ROW (rows 16 on) */
typedef struct EndRowIn {
    int32_t uid, score, kills, deaths, reward;
    int has_dmg, has_zombies;
    int32_t dmg, zombies, rounds;
    int has_stats;
    int16_t stats[NET_MODE_STAT_COUNT];
} EndRowIn;

/* the row's cells, one per endStats column; 0 after a stop */
static int end_row_cells(V10Out *o, int32_t mode_id, const char *const *cols, size_t nc, const EndRowIn *r,
                         const V10PlayerName *names, size_t name_n, const V10EndExtras *extras, KrunkerValue *c) {
    int32_t skin = 0;
    for (size_t k = 0; extras && k < extras->skin_n; k++)
        if (extras->skins[k].uid == r->uid) skin = extras->skins[k].skin;
    for (size_t col = 0; col < nc; col++) {
        const char *key = cols[col];
        const int stat = end_column_stat(key);
        if (!strcmp(key, "sid")) c[col] = KRUNKER_V_NUM(r->uid);
        else if (!strcmp(key, "name")) {
            const char *name = "";
            for (size_t k = 0; k < name_n; k++)
                if (names[k].uid == r->uid) { name = names[k].name; break; }
            const KrunkerValue text = v10_text(o, (const uint8_t *)name, strlen(name));
            const KrunkerValue cell_items[2] = {text, text};
            c[col] = v10_arr(o, cell_items, 2);
        } else if (!strcmp(key, "score") || !strcmp(key, "points")) c[col] = KRUNKER_V_NUM(r->score); /* points: score || 0 */
        else if (!strcmp(key, "kills")) c[col] = KRUNKER_V_NUM(r->kills);
        else if (!strcmp(key, "deaths") || !strcmp(key, "downs")) c[col] = KRUNKER_V_NUM(r->deaths); /* downs: deaths || 0 */
        else if (!strcmp(key, "reward")) {
            char kr[64];
            if (r->reward) snprintf(kr, sizeof kr, "<span style='color:#F8C55C'>+%d</span> KR", (int)r->reward);
            else snprintf(kr, sizeof kr, "NONE");
            const KrunkerValue text = v10_text(o, (const uint8_t *)kr, strlen(kr));
            const KrunkerValue pair[2] = {text, KRUNKER_V_NUM(skin)};
            c[col] = skin > 0 ? v10_arr(o, pair, 2) : text;
        } else if (!strcmp(key, "time")) c[col] = end_time_cell(o, mode_id, r->has_stats ? r->stats[NET_MODE_STAT_TIME] : 0);
        else if (!strcmp(key, "dmg")) c[col] = KRUNKER_V_NUM(r->has_dmg ? r->dmg : 0); /* Math.round(dmgDealt || 0) */
        else if (!strcmp(key, "zombies")) c[col] = KRUNKER_V_NUM(r->has_zombies ? r->zombies : 0); /* aiKills || 0 */
        else if (!strcmp(key, "rounds")) c[col] = KRUNKER_V_NUM(r->has_zombies ? r->rounds : 0);
        else if (!strcmp(key, "candy")) c[col] = KRUNKER_V_NUM(mode_columns_candy(r->score)); /* statForm.candy (:106114-106118) */
        else if (stat >= 0) c[col] = KRUNKER_V_NUM(r->has_stats ? r->stats[stat] : 0);
        else {
            o->stop = "an endStats column the bridge does not map";
            return 0;
        }
    }
    return 1;
}

/* endGame builds ed flat (deob-10.0.7.js:195246-195264): for each player in the end order, one value per endStats column,
 * the name column as [getName, getName], every other one through statForm or the shared formatters (:18315-18355), the
 * reward as "<span style='color:#F8C55C'>+N</span> KR" or "NONE", [that, skinReward] when a skin dropped (:195262). The
 * client walks it in steps of endStats.length (:226741-226790). The END's board is the first 16 of the end order
 * (game_end_round), MODE_END lists the same players, and the END_ROWs the rest. */
KrunkerValue v10_end_table(V10Out *o, const uint8_t *p, size_t n, const uint8_t *mode_end, size_t mode_end_n,
                           const V10PlayerName *names, size_t name_n, const V10EndExtras *extras) {
    if (n != END_SIZE) return KRUNKER_V_ARRAY(NULL, 0);
    int32_t mode_id = MODE_ID_FFA;
    if (mode_end) {
        mode_id = v10_mode_end_id(mode_end, mode_end_n);
        if (mode_id < 0) {
            o->stop = "MODE_END: malformed or a mode the table does not have";
            return KRUNKER_V_NIL;
        }
    }
    const char *const *cols = mode_columns_end_stats(mode_id);
    const size_t nc = key_count(cols);
    const size_t board = p[END_BOARD_AT] < LEADER_MAX ? p[END_BOARD_AT] : LEADER_MAX;
    /* the END_ROWs continue a full board only: they are its rows 16 and on */
    const size_t more = board == LEADER_MAX && extras && extras->rows ? extras->row_n : 0;
    const size_t rc = board + more;
    KrunkerValue *cells = rc ? v10_arena(o, rc * nc * sizeof *cells) : NULL;
    if (rc && !cells) return KRUNKER_V_ARRAY(NULL, 0);
    const NetEndStatsPacket *stats = extras ? extras->stats : NULL;
    const NetZombieStatsPacket *zombies = extras ? extras->zombies : NULL;
    for (size_t i = 0; i < rc; i++) {
        EndRowIn r;
        memset(&r, 0, sizeof r);
        if (i < board) {
            const size_t at = END_BOARD_AT + 1 + i * 16;
            r.uid = rd_i32(p, at);
            r.score = rd_i32(p, at + 4);
            r.kills = rd_i32(p, at + 8);
            r.deaths = rd_i32(p, at + 12);
            r.reward = rd_i32(p, END_REWARDS_AT + 4 * i);
            const uint8_t *entry = mode_end_entry(mode_end, r.uid);
            r.has_stats = entry != NULL;
            for (int s = 0; entry && s < NET_MODE_STAT_COUNT; s++) r.stats[s] = (int16_t)mode_end_stat(entry, (NetModeStat)s);
            for (int k = 0; stats && k < stats->count && k < NET_END_STATS_MAX; k++)
                if (stats->entries[k].uid == r.uid) { r.has_dmg = 1; r.dmg = stats->entries[k].dmg; break; }
            for (int k = 0; zombies && k < zombies->count && k < NET_MODE_END_MAX; k++)
                if (zombies->entries[k].uid == r.uid) {
                    r.has_zombies = 1;
                    r.zombies = zombies->entries[k].zombies;
                    r.rounds = zombies->entries[k].rounds;
                    break;
                }
        } else {
            const NetEndRowPacket *row = &extras->rows[i - board];
            r.uid = row->uid;
            r.score = row->score;
            r.kills = row->kills;
            r.deaths = row->deaths;
            r.reward = row->reward;
            r.has_stats = r.has_dmg = r.has_zombies = 1;
            r.dmg = row->dmg;
            r.zombies = row->zombies;
            r.rounds = row->rounds;
            for (int s = 0; s < NET_MODE_STAT_COUNT && s < NET_END_ROW_STATS; s++) r.stats[s] = row->stats[s];
        }
        if (!end_row_cells(o, mode_id, cols, nc, &r, names, name_n, extras, &cells[i * nc])) return KRUNKER_V_NIL;
    }
    return v10_arr(o, cells, (uint32_t)(rc * nc));
}

KrunkerValue v10_end_rows(V10Out *o, const uint8_t *p, size_t n, const V10PlayerName *names, size_t name_n) {
    return v10_end_table(o, p, n, NULL, 0, names, name_n, NULL);
}

#define MODE_END_TEAMS 6 /* MODE_TEAMS: team ids 0..5 (sdm multiTeam) */

/* getTeamScores(true) from NET_EXT_KN_END_STATS: [team, n, teamFlags[team] || null] for each key of teamRoundWins when it is
 * set, else of teamScores (deob-10.0.7.js:193975-193985), the round already counted (mode_end_game, :195051-195053). A
 * teamRoundWins key exists once its team won a round, so it is a count above 0; the teamScores keys are the bitmask. JS lists
 * integer keys in ascending order. */
KrunkerValue v10_end_team_scores_ext(V10Out *o, const NetEndStatsPacket *stats, int teams) {
    if (!teams || !stats) return KRUNKER_V_NIL;
    KrunkerValue rows[MODE_END_TEAMS];
    uint32_t count = 0;
    for (int t = 0; t < MODE_END_TEAMS; t++) {
        const int key = stats->has_round_wins ? stats->team_round_wins[t] > 0 : (stats->team_score_keys >> t) & 1;
        if (!key) continue;
        const int32_t v = stats->has_round_wins ? stats->team_round_wins[t] : stats->team_scores[t];
        const size_t flag_len = strnlen(stats->team_flags[t], sizeof stats->team_flags[t]);
        const KrunkerValue row[3] = {KRUNKER_V_NUM(t), KRUNKER_V_NUM(v),
                                     flag_len ? v10_text(o, (const uint8_t *)stats->team_flags[t], flag_len) : KRUNKER_V_NIL};
        rows[count++] = v10_arr(o, row, 3);
    }
    return v10_arr(o, rows, count);
}

/* getTeamScores(true) at the match end: endData.tms = getTeamScores(!0) (deob-10.0.7.js:195217). getTeamScores
 * (:193975-193985) is null outside a team mode; else [team, n, teamFlags[team] || null] for each key of teamRoundWins when
 * it is set, else of teamScores. endGame counts a round's winner into teamRoundWins before that (:195051-195053; the bestOf
 * branch :195040-195042), so a won round reads the round wins. A key of teamRoundWins exists once its team won a round,
 * so a count above 0 is a key; teamScores keys are the teams that scored (giveTeamScore, :193971-193974), taken here as the
 * nonzero ones (the rule of "ts", v10_map_mode_state). JS lists integer keys in ascending order. */
KrunkerValue v10_end_team_scores(V10Out *o, const uint8_t *mode_end, size_t n, int teams, const int32_t *round_wins,
                                 const char *const *flags) {
    if (n < 16) return KRUNKER_V_NIL;
    if (!teams) return KRUNKER_V_NIL;
    const int32_t winner = rd_i32(mode_end, 4);
    int32_t wins[MODE_END_TEAMS] = {0};
    int has_wins = round_wins != NULL;
    for (int t = 0; has_wins && t < MODE_END_TEAMS; t++) wins[t] = round_wins[t];
    if (winner > 0 && winner < MODE_END_TEAMS) { /* getWinTeam 0 (a draw) counts nothing; KN sends -1 for it */
        wins[winner]++;
        has_wins = 1;
    }
    KrunkerValue rows[MODE_END_TEAMS];
    uint32_t count = 0;
    for (int t = 0; t < MODE_END_TEAMS; t++) {
        const int32_t v = has_wins ? wins[t] : (t == 1 || t == 2) ? rd_i32(mode_end, 4 + 4 * (size_t)t) : 0;
        if (v == 0) continue;
        const char *flag = flags && (t == 1 || t == 2) ? flags[t - 1] : NULL;
        const KrunkerValue row[3] = {KRUNKER_V_NUM(t), KRUNKER_V_NUM(v),
                                     flag && flag[0] ? v10_text(o, (const uint8_t *)flag, strlen(flag)) : KRUNKER_V_NIL};
        rows[count++] = v10_arr(o, row, 3);
    }
    return v10_arr(o, rows, count);
}

void v10_map_end(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed) {
    v10_map_end_tms(o, p, n, medals, ed, NULL);
}

void v10_map_end_tms(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed,
                     const KrunkerValue *tms) {
    v10_map_end_team(o, p, n, medals, ed, tms, -1);
}

void v10_map_end_team(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed,
                      const KrunkerValue *tms, int32_t winner_team) {
    if (n != END_SIZE) {
        o->stop = "malformed";
        return;
    }
    const int8_t result = (int8_t)p[0];
    const KrunkerValue did_win = result == 1 ? KRUNKER_V_BOOL(1) : result == 0 ? KRUNKER_V_BOOL(0) : KRUNKER_V_NUM(-1);
    KrunkerValue mdls[PLAYER_MEDAL_SLOTS * 2];
    uint32_t mdls_n = 0;
    for (int i = 0; medals && i < medals->count; i++) {
        mdls[mdls_n++] = KRUNKER_V_STR(g_progression_medals[medals->medals[i].index]);
        mdls[mdls_n++] = KRUNKER_V_NUM(medals->medals[i].count);
    }
    const char *const keys[5] = {"vo", "mts", "tms", "ed", "mdls"};
    const KrunkerValue vals[5] = {v10_obj(o, NULL, NULL, 0), v10_arr(o, NULL, 0), tms ? *tms : KRUNKER_V_NIL, ed ? *ed : v10_arr(o, NULL, 0),
                                  v10_arr(o, mdls, mdls_n)};
    const KrunkerValue end_data = v10_obj(o, keys, vals, 5);
    /* arg 3: mode.teams && (winner || endIndex == 3) ? winner : -1 (deob-10.0.7.js:195273): the winning team, -1 outside a
     * team mode and for no winner (MODE_END's winner_team is -1 then). arg 4: this.endIndex, null unless endGame(3) ended the
     * match (:195089; only a ranked lobby that failed to fill calls it, :195401-195419). KN has no such end: a ranked leaver's
     * team plays short (accounts.c acc_ranked_on_leave), so every END is a null endIndex. */
    const KrunkerValue args[7] = {KRUNKER_V_NUM(0), did_win, end_data, KRUNKER_V_NUM(winner_team > 0 ? winner_team : -1), KRUNKER_V_NIL,
                                  KRUNKER_V_NIL, KRUNKER_V_NIL};
    v10_push(o, "end", args, 7);
}

/* LOADOUT (NetLoadoutPacket, 48 bytes packed): int32 uid @0, count @4, weapons[4] @8, ammo[4] @24,
 * loadout_index @40, weapon_tier @44. Emits "inat" [uid, weapons, loadoutIndex, nil, nil, false, false]
 * and, for self_uid, "uamo" [ammos, nil] immediately after so updateLoadout's reset does not clobber ammo. */
void v10_map_loadout(V10Out *o, const uint8_t *p, size_t n, int32_t self_uid) {
    NetLoadoutPacket lp;
    if (n != sizeof lp) {
        o->stop = "malformed";
        return;
    }
    memcpy(&lp, p, sizeof lp);
    if (lp.count < 0 || lp.count > NET_LOADOUT_MAX) {
        o->stop = "malformed";
        return;
    }
    KrunkerValue weapons[NET_LOADOUT_MAX];
    KrunkerValue ammos[NET_LOADOUT_MAX];
    for (int32_t i = 0; i < lp.count; i++) {
        weapons[i] = KRUNKER_V_NUM(lp.weapons[i]);
        ammos[i] = KRUNKER_V_NUM(lp.ammo[i]);
    }
    const KrunkerValue inat_args[7] = {
        KRUNKER_V_NUM(lp.uid),
        v10_arr(o, weapons, (uint32_t)lp.count),
        KRUNKER_V_NUM(lp.loadout_index),
        KRUNKER_V_NIL,
        KRUNKER_V_NIL,
        KRUNKER_V_BOOL(0),
        KRUNKER_V_BOOL(0),
    };
    v10_push(o, V10_IN_PLAYER_INTERACTION, inat_args, 7);
    if (lp.uid == self_uid) {
        const KrunkerValue uamo_args[2] = {
            v10_arr(o, ammos, (uint32_t)lp.count),
            KRUNKER_V_NIL,
        };
        v10_push(o, V10_IN_UPDATE_AMMO, uamo_args, 2);
    }
}

/* RESERVE_AMMO (NetReserveAmmoPacket): uint8 count @0 (padded to 4), int32 weapons[8] @4, ammo[8] @36.
 * v10 "uamo" (S3e) overwrites ht.ammos unconditionally, so only emit when cur_count > 0. */
void v10_map_reserve_ammo(V10Out *o, const uint8_t *p, size_t n, const int32_t *cur_ammo, int32_t cur_count) {
    NetReserveAmmoPacket ra;
    if (n != sizeof ra) {
        o->stop = "malformed";
        return;
    }
    memcpy(&ra, p, sizeof ra);
    if (ra.count > PLAYER_RESERVE_MAX) {
        o->stop = "malformed";
        return;
    }
    if (!cur_ammo || cur_count <= 0 || cur_count > NET_LOADOUT_MAX) return;
    KrunkerValue ammos[NET_LOADOUT_MAX];
    KrunkerValue reserve[PLAYER_RESERVE_MAX];
    for (int32_t i = 0; i < cur_count; i++) ammos[i] = KRUNKER_V_NUM(cur_ammo[i]);
    for (uint8_t i = 0; i < ra.count; i++) reserve[i] = KRUNKER_V_NUM(ra.ammo[i]);
    const KrunkerValue args[2] = {
        v10_arr(o, ammos, (uint32_t)cur_count),
        v10_arr(o, reserve, ra.count),
    };
    v10_push(o, V10_IN_UPDATE_AMMO, args, 2);
}

/* EXT 0x8030 OFFICIAL_AMMO (NetOfficialAmmoPacket, 66 bytes packed) -> "uamo" [ammos, reserves|nil].
 * -1 encodes null (melee slot with no ammo count). */
void v10_map_official_ammo(V10Out *o, const uint8_t *p, size_t n) {
    NetOfficialAmmoPacket oa;
    if (n != sizeof oa) {
        o->stop = "malformed";
        return;
    }
    memcpy(&oa, p, sizeof oa);
    if (oa.count > NET_OFFICIAL_AMMO_SLOTS || oa.reserve_count > NET_OFFICIAL_AMMO_SLOTS) {
        o->stop = "malformed";
        return;
    }
    KrunkerValue ammos[NET_OFFICIAL_AMMO_SLOTS];
    KrunkerValue reserves[NET_OFFICIAL_AMMO_SLOTS];
    for (uint8_t i = 0; i < oa.count; i++)
        ammos[i] = oa.ammo[i] < 0 ? KRUNKER_V_NIL : KRUNKER_V_NUM(oa.ammo[i]);
    for (uint8_t i = 0; i < oa.reserve_count; i++)
        reserves[i] = oa.reserve[i] < 0 ? KRUNKER_V_NIL : KRUNKER_V_NUM(oa.reserve[i]);
    const KrunkerValue args[2] = {
        v10_arr(o, ammos, oa.count),
        oa.reserve_count > 0 ? v10_arr(o, reserves, oa.reserve_count) : KRUNKER_V_NIL,
    };
    v10_push(o, V10_IN_UPDATE_AMMO, args, 2);
}
