#define _GNU_SOURCE

#include <kn_krunkbox.h>

#include <cJSON.h>

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef KRUNKNATIVE_HAVE_TLS
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

/* -------------------------------------------------------------------------
 * Self-contained SHA-256 and SHA-512 (FIPS 180-4)
 * ------------------------------------------------------------------------- */

static const char k_hex_lower[] = "0123456789abcdef";

static inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static inline uint64_t rotr64(uint64_t x, unsigned n) {
    return (x >> n) | (x << (64u - n));
}

static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

static inline uint64_t load_be64(const uint8_t *p) {
    return ((uint64_t) p[0] << 56) | ((uint64_t) p[1] << 48) | ((uint64_t) p[2] << 40) | ((uint64_t) p[3] << 32) |
           ((uint64_t) p[4] << 24) | ((uint64_t) p[5] << 16) | ((uint64_t) p[6] << 8) | (uint64_t) p[7];
}

static inline void store_be64(uint8_t *p, uint64_t v) {
    p[0] = (uint8_t) (v >> 56);
    p[1] = (uint8_t) (v >> 48);
    p[2] = (uint8_t) (v >> 40);
    p[3] = (uint8_t) (v >> 32);
    p[4] = (uint8_t) (v >> 24);
    p[5] = (uint8_t) (v >> 16);
    p[6] = (uint8_t) (v >> 8);
    p[7] = (uint8_t) v;
}

static const uint32_t k_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = load_be32(block + (size_t) i * 4u);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + k_sha256_k[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void kn_kb_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    size_t offset = 0;
    while (len - offset >= 64u) {
        sha256_compress(state, data + offset);
        offset += 64u;
    }

    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - offset;
    if (rem > 0 && data) memcpy(tail, data + offset, rem);
    tail[rem] = 0x80u;
    size_t pad_len = (rem + 1u + 8u <= 64u) ? 64u : 128u;
    uint64_t bit_len = (uint64_t) len * 8u;
    store_be64(tail + pad_len - 8u, bit_len);

    sha256_compress(state, tail);
    if (pad_len == 128u) sha256_compress(state, tail + 64u);

    uint8_t digest[32];
    for (int i = 0; i < 8; i++) {
        store_be32(digest + (size_t) i * 4u, state[i]);
    }
    for (size_t i = 0; i < 32u; i++) {
        out_hex[i * 2u] = k_hex_lower[digest[i] >> 4];
        out_hex[i * 2u + 1u] = k_hex_lower[digest[i] & 0x0Fu];
    }
    out_hex[64] = '\0';
}

static const uint64_t k_sha512_k[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sha512_compress(uint64_t state[8], const uint8_t block[128]) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = load_be64(block + (size_t) i * 8u);
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint64_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 80; i++) {
        uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t t1 = h + s1 + ch + k_sha512_k[i] + w[i];
        uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void kn_kb_sha512_hex(const uint8_t *data, size_t len, char out_hex[129]) {
    uint64_t state[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
    };

    size_t offset = 0;
    while (len - offset >= 128u) {
        sha512_compress(state, data + offset);
        offset += 128u;
    }

    uint8_t tail[256];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - offset;
    if (rem > 0 && data) memcpy(tail, data + offset, rem);
    tail[rem] = 0x80u;
    size_t pad_len = (rem + 1u + 16u <= 128u) ? 128u : 256u;
    uint64_t bit_hi = (uint64_t) len >> 61;
    uint64_t bit_lo = (uint64_t) len << 3;
    store_be64(tail + pad_len - 16u, bit_hi);
    store_be64(tail + pad_len - 8u, bit_lo);

    sha512_compress(state, tail);
    if (pad_len == 256u) sha512_compress(state, tail + 128u);

    uint8_t digest[64];
    for (int i = 0; i < 8; i++) {
        store_be64(digest + (size_t) i * 8u, state[i]);
    }
    for (size_t i = 0; i < 64u; i++) {
        out_hex[i * 2u] = k_hex_lower[digest[i] >> 4];
        out_hex[i * 2u + 1u] = k_hex_lower[digest[i] & 0x0Fu];
    }
    out_hex[128] = '\0';
}

/* -------------------------------------------------------------------------
 * Internal data structures
 * ------------------------------------------------------------------------- */

enum {
    KN_CACHE_SKETCH = 0,
    KN_CACHE_GAME_MIN,
    KN_CACHE_GAME_DEBUG,
    KN_CACHE_GAME_DEOB,
    KN_CACHE_COMPAT,
    KN_CACHE_COUNT
};

static const char *const k_cache_filenames[KN_CACHE_COUNT] = {
    "sketch.user.js",
    "game.min.js",
    "game.debug.js",
    "game.deob.js",
    "compat.txt"
};

typedef struct KnCachedFile {
    int present;
    time_t mtime_sec;
    long mtime_nsec;
    off_t file_size;
    uint8_t *data;
    size_t len;
    char etag_hex[129];
    char last_modified[64];
    char meta[128]; /* parsed @version for sketch.user.js, trimmed text for compat.txt */
} KnCachedFile;

typedef struct KnChecksumSet {
    char **buckets;
    size_t cap;
    size_t count;
} KnChecksumSet;

struct KnKrunkbox {
    char bin_dir[512];
    char proxy_key_path[512];
    int strict_compat;

    pthread_rwlock_t cache_lock;
    KnCachedFile files[KN_CACHE_COUNT];

    pthread_mutex_t cc_mu;
    KnChecksumSet cc_set;

#ifdef KRUNKNATIVE_HAVE_TLS
    pthread_mutex_t key_mu;
    EVP_PKEY *proxy_pkey;
#endif
};

/* -------------------------------------------------------------------------
 * Utility helpers: time, HTTP dates, ETag, query parsing, SemVer
 * ------------------------------------------------------------------------- */

static uint64_t current_unix_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t) ts.tv_sec * 1000ULL + (uint64_t) (ts.tv_nsec / 1000000L);
}

static void format_http_date(time_t t, char out[64]) {
    static const char *const k_days[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const k_months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(out, 64, "%s, %02d %s %04d %02d:%02d:%02d GMT",
             k_days[tm.tm_wday % 7], tm.tm_mday, k_months[tm.tm_mon % 12],
             tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static int parse_http_date(const char *s, time_t *out) {
    if (!s || !out) return 0;
    while (*s && isspace((unsigned char) *s)) s++;
    /* IMF-fixdate: "Wed, 21 Oct 2015 07:28:00 GMT" */
    char day_s[8], mon_s[8], tz_s[8];
    int mday = 0, year = 0, hour = 0, min = 0, sec = 0;
    if (sscanf(s, "%3[A-Za-z], %d %3[A-Za-z] %d %d:%d:%d %3[A-Za-z]",
               day_s, &mday, mon_s, &year, &hour, &min, &sec, tz_s) != 8) {
        return 0;
    }
    static const char *const k_months[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int mon = -1;
    for (int i = 0; i < 12; i++) {
        if (strcasecmp(mon_s, k_months[i]) == 0) {
            mon = i;
            break;
        }
    }
    if (mon < 0 || year < 1970 || mday < 1 || mday > 31) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = year - 1900;
    tm.tm_mon = mon;
    tm.tm_mday = mday;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
    *out = timegm(&tm);
    return 1;
}

static int etag_matches_if_none_match(const char *hdr, const char *expected_hex) {
    if (!hdr || !*hdr || !expected_hex || !*expected_hex) return 0;
    size_t exp_len = strlen(expected_hex);
    const char *p = hdr;
    while (*p) {
        while (*p && (isspace((unsigned char) *p) || *p == ',')) p++;
        if (!*p) break;
        const char *start = p;
        if (*p == '*') {
            p++;
            while (*p && isspace((unsigned char) *p)) p++;
            if (*p == '\0' || *p == ',') return 1;
        }
        /* Skip weak validator prefix W/ */
        if ((p[0] == 'W' || p[0] == 'w') && p[1] == '/') {
            p += 2;
        }
        if (*p == '"') {
            p++;
            const char *tok_start = p;
            while (*p && *p != '"') p++;
            size_t tok_len = (size_t) (p - tok_start);
            if (*p == '"') p++;
            if (tok_len == exp_len && memcmp(tok_start, expected_hex, exp_len) == 0) {
                return 1;
            }
        } else {
            /* Unquoted fallback */
            const char *tok_start = start;
            while (*p && *p != ',') p++;
            const char *tok_end = p;
            while (tok_end > tok_start && isspace((unsigned char) tok_end[-1])) tok_end--;
            size_t tok_len = (size_t) (tok_end - tok_start);
            if (tok_len == exp_len && memcmp(tok_start, expected_hex, exp_len) == 0) {
                return 1;
            }
        }
        while (*p && *p != ',') p++;
    }
    return 0;
}

static int parse_env_truthy(const char *v) {
    if (!v || !*v) return 0;
    if (strcmp(v, "0") == 0 || strcasecmp(v, "false") == 0 ||
        strcasecmp(v, "no") == 0 || strcasecmp(v, "off") == 0) {
        return 0;
    }
    return 1;
}

/* Parse "// @version <semver>" from sketch.user.js header. */
static void parse_userscript_version(const uint8_t *data, size_t len, char out[128]) {
    out[0] = '\0';
    if (!data || len == 0) return;
    const char *p = (const char *) data;
    const char *end = p + len;
    while (p < end) {
        const char *line_start = p;
        const char *nl = memchr(p, '\n', (size_t) (end - p));
        const char *line_end = nl ? nl : end;
        const char *q = line_start;
        while (q < line_end && (*q == ' ' || *q == '\t')) q++;
        if (line_end - q >= 2 && q[0] == '/' && q[1] == '/') {
            q += 2;
            while (q < line_end && (*q == ' ' || *q == '\t')) q++;
            if (line_end - q >= 8 && strncmp(q, "@version", 8) == 0 &&
                (line_end - q == 8 || q[8] == ' ' || q[8] == '\t')) {
                q += 8;
                while (q < line_end && (*q == ' ' || *q == '\t')) q++;
                const char *val_end = line_end;
                while (val_end > q && (val_end[-1] == '\r' || val_end[-1] == ' ' || val_end[-1] == '\t')) {
                    val_end--;
                }
                size_t vlen = (size_t) (val_end - q);
                if (vlen > 0) {
                    if (vlen >= 128u) vlen = 127u;
                    memcpy(out, q, vlen);
                    out[vlen] = '\0';
                    return;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

static void trim_copy(const uint8_t *data, size_t len, char out[128]) {
    out[0] = '\0';
    if (!data || len == 0) return;
    size_t start = 0;
    while (start < len && isspace(data[start])) start++;
    size_t end = len;
    while (end > start && isspace(data[end - 1u])) end--;
    size_t n = end - start;
    if (n >= 128u) n = 127u;
    if (n > 0) memcpy(out, data + start, n);
    out[n] = '\0';
}

typedef struct KnSemver {
    uint64_t major;
    uint64_t minor;
    uint64_t patch;
    char prerelease[64];
    int has_prerelease;
} KnSemver;

static int parse_u64_part(const char **pp, uint64_t *out) {
    const char *p = *pp;
    if (!isdigit((unsigned char) *p)) return 0;
    uint64_t v = 0;
    while (isdigit((unsigned char) *p)) {
        v = v * 10ULL + (uint64_t) (*p - '0');
        p++;
    }
    *pp = p;
    *out = v;
    return 1;
}

static int semver_parse(const char *s, KnSemver *out) {
    if (!s || !out) return 0;
    memset(out, 0, sizeof(*out));
    while (*s && isspace((unsigned char) *s)) s++;
    if (*s == 'v' || *s == 'V') s++;
    const char *p = s;
    if (!parse_u64_part(&p, &out->major)) return 0;
    if (*p == '.') {
        p++;
        if (!parse_u64_part(&p, &out->minor)) return 0;
        if (*p == '.') {
            p++;
            if (!parse_u64_part(&p, &out->patch)) return 0;
        }
    }
    if (*p == '-') {
        p++;
        const char *pre_start = p;
        while (*p && *p != '+' && !isspace((unsigned char) *p)) p++;
        size_t pre_len = (size_t) (p - pre_start);
        if (pre_len == 0) return 0;
        if (pre_len >= sizeof(out->prerelease)) pre_len = sizeof(out->prerelease) - 1u;
        memcpy(out->prerelease, pre_start, pre_len);
        out->prerelease[pre_len] = '\0';
        out->has_prerelease = 1;
    }
    if (*p == '+') {
        while (*p && !isspace((unsigned char) *p)) p++;
    }
    while (*p && isspace((unsigned char) *p)) p++;
    return *p == '\0';
}

static int is_all_digits(const char *s, size_t len) {
    if (len == 0) return 0;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char) s[i])) return 0;
    }
    return 1;
}

static int semver_compare_prerelease(const char *a, const char *b) {
    const char *pa = a;
    const char *pb = b;
    for (;;) {
        if (*pa == '\0' && *pb == '\0') return 0;
        if (*pa == '\0') return -1;
        if (*pb == '\0') return 1;

        const char *da = strchr(pa, '.');
        const char *db = strchr(pb, '.');
        size_t la = da ? (size_t) (da - pa) : strlen(pa);
        size_t lb = db ? (size_t) (db - pb) : strlen(pb);

        int na = is_all_digits(pa, la);
        int nb = is_all_digits(pb, lb);
        if (na && nb) {
            const char *ta = pa;
            const char *tb = pb;
            uint64_t va = 0, vb = 0;
            parse_u64_part(&ta, &va);
            parse_u64_part(&tb, &vb);
            if (va != vb) return va < vb ? -1 : 1;
        } else if (na != nb) {
            return na ? -1 : 1;
        } else {
            size_t min_l = la < lb ? la : lb;
            int cmp = memcmp(pa, pb, min_l);
            if (cmp != 0) return cmp < 0 ? -1 : 1;
            if (la != lb) return la < lb ? -1 : 1;
        }

        pa = da ? da + 1 : pa + la;
        pb = db ? db + 1 : pb + lb;
    }
}

static int semver_compare(const KnSemver *a, const KnSemver *b) {
    if (a->major != b->major) return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
    if (!a->has_prerelease && !b->has_prerelease) return 0;
    if (!a->has_prerelease) return 1;
    if (!b->has_prerelease) return -1;
    return semver_compare_prerelease(a->prerelease, b->prerelease);
}

/* -------------------------------------------------------------------------
 * File I/O and bundle cache
 * ------------------------------------------------------------------------- */

static uint8_t *read_entire_file(const char *path, size_t *len_out) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    uint8_t *buf = malloc((size_t) sz + 1u);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t nread = sz > 0 ? fread(buf, 1, (size_t) sz, fp) : 0;
    fclose(fp);
    if (nread != (size_t) sz) {
        free(buf);
        return NULL;
    }
    buf[nread] = '\0';
    *len_out = nread;
    return buf;
}

static void cached_file_clear(KnCachedFile *cf) {
    free(cf->data);
    memset(cf, 0, sizeof(*cf));
}

static void cached_file_load_locked(KnKrunkbox *kb, int slot, int force) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", kb->bin_dir, k_cache_filenames[slot]);

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        cached_file_clear(&kb->files[slot]);
        return;
    }

    KnCachedFile *cf = &kb->files[slot];
    long nsec =
#if defined(__APPLE__)
        st.st_mtimespec.tv_nsec;
#else
        st.st_mtim.tv_nsec;
#endif
    if (!force && cf->present &&
        cf->mtime_sec == st.st_mtime &&
        cf->mtime_nsec == nsec &&
        cf->file_size == st.st_size) {
        return;
    }

    size_t len = 0;
    uint8_t *data = read_entire_file(path, &len);
    if (!data) {
        cached_file_clear(cf);
        return;
    }

    free(cf->data);
    cf->data = data;
    cf->len = len;
    cf->present = 1;
    cf->mtime_sec = st.st_mtime;
    cf->mtime_nsec = nsec;
    cf->file_size = st.st_size;
    kn_kb_sha512_hex(data, len, cf->etag_hex);
    format_http_date(st.st_mtime, cf->last_modified);

    if (slot == KN_CACHE_SKETCH) {
        parse_userscript_version(data, len, cf->meta);
    } else if (slot == KN_CACHE_COMPAT) {
        trim_copy(data, len, cf->meta);
    } else {
        cf->meta[0] = '\0';
    }
}

/* Acquire cache_lock (rdlock) with fresh stat()-checked slot data. */
static void cache_acquire_slot_rdlock(KnKrunkbox *kb, int slot) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", kb->bin_dir, k_cache_filenames[slot]);

    struct stat st;
    int exists = (stat(path, &st) == 0 && S_ISREG(st.st_mode));
    long nsec = 0;
    if (exists) {
#if defined(__APPLE__)
        nsec = st.st_mtimespec.tv_nsec;
#else
        nsec = st.st_mtim.tv_nsec;
#endif
    }

    pthread_rwlock_rdlock(&kb->cache_lock);
    const KnCachedFile *cf = &kb->files[slot];
    int stale = 0;
    if (exists != cf->present) {
        stale = 1;
    } else if (exists && (cf->mtime_sec != st.st_mtime || cf->mtime_nsec != nsec || cf->file_size != st.st_size)) {
        stale = 1;
    }
    if (!stale) return;

    pthread_rwlock_unlock(&kb->cache_lock);
    pthread_rwlock_wrlock(&kb->cache_lock);
    cached_file_load_locked(kb, slot, 0);
    pthread_rwlock_unlock(&kb->cache_lock);

    pthread_rwlock_rdlock(&kb->cache_lock);
}

/* -------------------------------------------------------------------------
 * CC checksum hash set (FNV-1a open addressing)
 * ------------------------------------------------------------------------- */

static uint64_t fnv1a_str(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    while (*s) {
        h ^= (uint8_t) *s++;
        h *= 1099511628211ULL;
    }
    return h;
}

static void cc_set_free(KnChecksumSet *set) {
    if (!set->buckets) return;
    for (size_t i = 0; i < set->cap; i++) {
        free(set->buckets[i]);
    }
    free(set->buckets);
    set->buckets = NULL;
    set->cap = 0;
    set->count = 0;
}

static int cc_set_grow(KnChecksumSet *set, size_t new_cap) {
    char **nb = calloc(new_cap, sizeof(char *));
    if (!nb) return 0;
    size_t mask = new_cap - 1u;
    for (size_t i = 0; i < set->cap; i++) {
        char *key = set->buckets[i];
        if (!key) continue;
        size_t idx = (size_t) (fnv1a_str(key) & mask);
        while (nb[idx]) idx = (idx + 1u) & mask;
        nb[idx] = key;
    }
    free(set->buckets);
    set->buckets = nb;
    set->cap = new_cap;
    return 1;
}

/* Returns 1 if inserted (was new), 0 if already present, -1 on OOM. */
static int cc_set_insert(KnChecksumSet *set, const char *hex) {
    if (set->cap == 0) {
        if (!cc_set_grow(set, 64u)) return -1;
    } else if ((set->count + 1u) * 10u >= set->cap * 7u) {
        if (!cc_set_grow(set, set->cap * 2u)) return -1;
    }
    size_t mask = set->cap - 1u;
    size_t idx = (size_t) (fnv1a_str(hex) & mask);
    while (set->buckets[idx]) {
        if (strcmp(set->buckets[idx], hex) == 0) return 0;
        idx = (idx + 1u) & mask;
    }
    char *dup = strdup(hex);
    if (!dup) return -1;
    set->buckets[idx] = dup;
    set->count++;
    return 1;
}

static void cc_set_load_file_locked(KnKrunkbox *kb) {
    cc_set_free(&kb->cc_set);
    char path[1024];
    snprintf(path, sizeof(path), "%s/cc_checksums.txt", kb->bin_dir);
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1u] == '\n' || line[len - 1u] == '\r' || line[len - 1u] == ' ')) {
            line[--len] = '\0';
        }
        if (len > 0) cc_set_insert(&kb->cc_set, line);
    }
    fclose(fp);
}

/* -------------------------------------------------------------------------
 * Optional RSA proxy integrity verification (OpenSSL EVP_DigestVerify)
 * ------------------------------------------------------------------------- */

#ifdef KRUNKNATIVE_HAVE_TLS
static void reload_proxy_key_locked(KnKrunkbox *kb) {
    if (kb->proxy_pkey) {
        EVP_PKEY_free(kb->proxy_pkey);
        kb->proxy_pkey = NULL;
    }
    if (!kb->proxy_key_path[0]) return;
    FILE *fp = fopen(kb->proxy_key_path, "r");
    if (!fp) return;
    kb->proxy_pkey = PEM_read_PUBKEY(fp, NULL, NULL, NULL);
    fclose(fp);
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int verify_proxy_integrity(KnKrunkbox *kb, const char *sig_hex, const char *ts_str) {
    pthread_mutex_lock(&kb->key_mu);
    EVP_PKEY *pkey = kb->proxy_pkey;
    if (!pkey) {
        pthread_mutex_unlock(&kb->key_mu);
        return 1; /* No public key configured */
    }
    if (!ts_str || !*ts_str) {
        pthread_mutex_unlock(&kb->key_mu);
        return 0;
    }
    size_t slen = strlen(sig_hex);
    if (slen == 0 || (slen % 2u) != 0) {
        pthread_mutex_unlock(&kb->key_mu);
        return 0;
    }
    size_t raw_len = slen / 2u;
    uint8_t *raw = malloc(raw_len);
    if (!raw) {
        pthread_mutex_unlock(&kb->key_mu);
        return 0;
    }
    for (size_t i = 0; i < raw_len; i++) {
        int hi = hex_nibble(sig_hex[i * 2u]);
        int lo = hex_nibble(sig_hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            free(raw);
            pthread_mutex_unlock(&kb->key_mu);
            return 0;
        }
        raw[i] = (uint8_t) ((hi << 4) | lo);
    }

    int ok = 0;
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    if (mctx) {
        if (EVP_DigestVerifyInit(mctx, NULL, EVP_sha256(), NULL, pkey) == 1 &&
            EVP_DigestVerify(mctx, raw, raw_len, (const uint8_t *) ts_str, strlen(ts_str)) == 1) {
            ok = 1;
        }
        EVP_MD_CTX_free(mctx);
    }
    free(raw);
    pthread_mutex_unlock(&kb->key_mu);
    return ok;
}
#endif

/* -------------------------------------------------------------------------
 * Lifecycle: init / reload / free
 * ------------------------------------------------------------------------- */

KnKrunkbox *kn_krunkbox_init(const char *host_arg, char *err, size_t err_cap) {
    KnKrunkbox *kb = calloc(1, sizeof(*kb));
    if (!kb) {
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return NULL;
    }

    const char *bin_dir = (host_arg && *host_arg) ? host_arg : getenv("KN_KRUNKBOX_BIN_DIR");
    if (!bin_dir || !*bin_dir) bin_dir = "/opt/krunkbox/bin";
    snprintf(kb->bin_dir, sizeof(kb->bin_dir), "%s", bin_dir);
    /* Strip trailing slash unless root "/" */
    size_t blen = strlen(kb->bin_dir);
    while (blen > 1u && kb->bin_dir[blen - 1u] == '/') {
        kb->bin_dir[--blen] = '\0';
    }

    const char *key_path = getenv("KN_KRUNKBOX_PROXY_KEY");
    if (key_path && *key_path) {
        snprintf(kb->proxy_key_path, sizeof(kb->proxy_key_path), "%s", key_path);
    }

    kb->strict_compat = parse_env_truthy(getenv("KN_KRUNKBOX_STRICT_COMPAT"));

    pthread_rwlock_init(&kb->cache_lock, NULL);
    pthread_mutex_init(&kb->cc_mu, NULL);
#ifdef KRUNKNATIVE_HAVE_TLS
    pthread_mutex_init(&kb->key_mu, NULL);
#endif

    kn_krunkbox_reload(kb, NULL, 0);
    return kb;
}

int kn_krunkbox_reload(KnKrunkbox *kb, char *err, size_t err_cap) {
    (void) err;
    (void) err_cap;
    if (!kb) return -1;

    pthread_rwlock_wrlock(&kb->cache_lock);
    for (int i = 0; i < KN_CACHE_COUNT; i++) {
        cached_file_load_locked(kb, i, 1);
    }
    pthread_rwlock_unlock(&kb->cache_lock);

    pthread_mutex_lock(&kb->cc_mu);
    cc_set_load_file_locked(kb);
    pthread_mutex_unlock(&kb->cc_mu);

#ifdef KRUNKNATIVE_HAVE_TLS
    pthread_mutex_lock(&kb->key_mu);
    reload_proxy_key_locked(kb);
    pthread_mutex_unlock(&kb->key_mu);
#endif

    return 0;
}

void kn_krunkbox_free(KnKrunkbox *kb) {
    if (!kb) return;
    for (int i = 0; i < KN_CACHE_COUNT; i++) {
        cached_file_clear(&kb->files[i]);
    }
    pthread_rwlock_destroy(&kb->cache_lock);

    cc_set_free(&kb->cc_set);
    pthread_mutex_destroy(&kb->cc_mu);

#ifdef KRUNKNATIVE_HAVE_TLS
    if (kb->proxy_pkey) EVP_PKEY_free(kb->proxy_pkey);
    pthread_mutex_destroy(&kb->key_mu);
#endif

    free(kb);
}

/* -------------------------------------------------------------------------
 * HTTP response and query helpers
 * ------------------------------------------------------------------------- */

static void resp_set_ct(KnKrunkboxHttpResp *resp, const char *ct) {
    if (resp->content_type && resp->content_type_cap > 0) {
        snprintf(resp->content_type, resp->content_type_cap, "%s", ct);
    }
}

static void resp_add_hdr(KnKrunkboxHttpResp *resp, const char *line) {
    if (resp->add_header) resp->add_header(resp->ud, line);
}

static void resp_add_cors(KnKrunkboxHttpResp *resp) {
    resp_add_hdr(resp, "Access-Control-Allow-Origin: *");
    resp_add_hdr(resp, "Access-Control-Allow-Headers: cache-control, content-type, accept");
    resp_add_hdr(resp, "Access-Control-Expose-Headers: etag, last-modified, content-length");
    resp_add_hdr(resp, "Access-Control-Max-Age: 86400");
    resp_add_hdr(resp, "Access-Control-Allow-Private-Network: true");
}

static int resp_send_str(KnKrunkboxHttpResp *resp, int status, const char *ct, const char *body) {
    resp->status = status;
    resp_set_ct(resp, ct);
    if (!body) body = "";
    return resp->set_body(resp->ud, body, strlen(body)) == 0 ? 1 : -1;
}

static const char *req_get_hdr(const KnKrunkboxHttpReq *req, const char *name) {
    if (!req->get_header) return NULL;
    return req->get_header(req->header_ud, name);
}

/* Look up a query parameter. Returns 1 if key is present; writes value (if any) into val_out. */
static int query_get_param(const char *query, const char *key, char *val_out, size_t val_cap) {
    if (val_out && val_cap > 0) val_out[0] = '\0';
    if (!query || !*query || !key || !*key) return 0;
    if (*query == '?') query++;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t) (amp - p) : strlen(p);
        const char *eq = memchr(p, '=', seg_len);
        size_t name_len = eq ? (size_t) (eq - p) : seg_len;
        if (name_len == klen && strncasecmp(p, key, klen) == 0) {
            if (eq && val_out && val_cap > 0) {
                size_t vlen = seg_len - name_len - 1u;
                if (vlen >= val_cap) vlen = val_cap - 1u;
                memcpy(val_out, eq + 1, vlen);
                val_out[vlen] = '\0';
            }
            return 1;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static int is_game_route(const char *route, int *default_slot_out) {
    if (strcmp(route, "/game.debug") == 0 || strcmp(route, "/game.debug.js") == 0) {
        if (default_slot_out) *default_slot_out = KN_CACHE_GAME_DEBUG;
        return 1;
    }
    if (strcmp(route, "/game.deob") == 0 || strcmp(route, "/game.deob.js") == 0) {
        if (default_slot_out) *default_slot_out = KN_CACHE_GAME_DEOB;
        return 1;
    }
    if (strcmp(route, "/game") == 0 || strcmp(route, "/game.js") == 0 ||
        strcmp(route, "/game.min") == 0 || strcmp(route, "/game.min.js") == 0 ||
        strcmp(route, "/game.obf") == 0 || strcmp(route, "/game.obf.js") == 0 ||
        strcmp(route, "/game.obfuscated") == 0 || strcmp(route, "/game.obfuscated.js") == 0 ||
        strcmp(route, "/source") == 0 || strcmp(route, "/source.js") == 0) {
        if (default_slot_out) *default_slot_out = KN_CACHE_GAME_MIN;
        return 1;
    }
    return 0;
}

static int is_valid_build_id(const char *s, size_t len) {
    if (len == 0 || len > 128u) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char) s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

/* -------------------------------------------------------------------------
 * Endpoint handlers
 * ------------------------------------------------------------------------- */

static int handle_auth(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    resp_add_hdr(resp, "Cache-Control: no-cache");
#ifdef KRUNKNATIVE_HAVE_TLS
    const char *sig = req_get_hdr(req, "X-Proxy-Integrity-Sig");
    if (sig && *sig) {
        const char *ts = req_get_hdr(req, "X-Proxy-Integrity-Time");
        if (!verify_proxy_integrity(kb, sig, ts)) {
            return resp_send_str(resp, 403, "application/json", "{\"ok\":false,\"error\":\"invalid signature\"}");
        }
    }
#else
    (void) kb;
    (void) req;
#endif
    return resp_send_str(resp, 200, "application/json",
                         "{\"ok\":true,\"userID\":\"bruh\",\"spoofedIP\":\"73.250.99.3\"}");
}

static int handle_sketch_version(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    resp_add_hdr(resp, "Cache-Control: no-cache");
    if (!req->method || strcmp(req->method, "POST") != 0) {
        return resp_send_str(resp, 405, "application/json", "{\"error\":\"method not allowed\"}");
    }

    if (!req->body || req->body_len == 0) {
        return resp_send_str(resp, 400, "application/json", "{\"error\":\"invalid JSON\"}");
    }

    cJSON *root = cJSON_ParseWithLength((const char *) req->body, req->body_len);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return resp_send_str(resp, 400, "application/json", "{\"error\":\"invalid JSON\"}");
    }

    const cJSON *cv_it = cJSON_GetObjectItemCaseSensitive(root, "currentVersion");
    if (!cv_it || !cJSON_IsString(cv_it) || !cv_it->valuestring || !*cv_it->valuestring) {
        cJSON_Delete(root);
        return resp_send_str(resp, 400, "application/json", "{\"error\":\"currentVersion must be a string\"}");
    }
    KnSemver cur_sv;
    if (!semver_parse(cv_it->valuestring, &cur_sv)) {
        cJSON_Delete(root);
        return resp_send_str(resp, 400, "application/json", "{\"error\":\"invalid currentVersion semver\"}");
    }

    const char *supported_game = NULL;
    const cJSON *sg_it = cJSON_GetObjectItemCaseSensitive(root, "supportedGame");
    if (sg_it && !cJSON_IsNull(sg_it)) {
        if (!cJSON_IsString(sg_it) || !sg_it->valuestring) {
            cJSON_Delete(root);
            return resp_send_str(resp, 400, "application/json", "{\"error\":\"supportedGame must be a string\"}");
        }
        supported_game = sg_it->valuestring;
    }

    cache_acquire_slot_rdlock(kb, KN_CACHE_SKETCH);
    int sketch_present = kb->files[KN_CACHE_SKETCH].present;
    char latest_str[128];
    snprintf(latest_str, sizeof(latest_str), "%s", kb->files[KN_CACHE_SKETCH].meta);
    pthread_rwlock_unlock(&kb->cache_lock);

    if (!sketch_present || !latest_str[0]) {
        cJSON_Delete(root);
        return resp_send_str(resp, 425, "application/json", "{\"error\":\"sketch.user.js unavailable\"}");
    }

    KnSemver latest_sv;
    if (!semver_parse(latest_str, &latest_sv)) {
        cJSON_Delete(root);
        return resp_send_str(resp, 425, "application/json", "{\"error\":\"invalid latest sketch version\"}");
    }

    cache_acquire_slot_rdlock(kb, KN_CACHE_COMPAT);
    int compat_present = kb->files[KN_CACHE_COMPAT].present;
    char compat_str[128];
    snprintf(compat_str, sizeof(compat_str), "%s", kb->files[KN_CACHE_COMPAT].meta);
    pthread_rwlock_unlock(&kb->cache_lock);

    int outdated = semver_compare(&cur_sv, &latest_sv) < 0;
    int sketch_updated = 1;
    if (compat_present && compat_str[0]) {
        if (supported_game && *supported_game) {
            sketch_updated = (strcmp(supported_game, compat_str) == 0);
        }
    } else if (kb->strict_compat) {
        sketch_updated = 0;
    }

    uint64_t now_ms = req->now_ms ? req->now_ms : current_unix_ms();
    char update_url[64];
    snprintf(update_url, sizeof(update_url), "sketch.user.js?%llu", (unsigned long long) now_ms);

    cJSON *out = cJSON_CreateObject();
    cJSON_AddBoolToObject(out, "outdated", outdated);
    cJSON_AddStringToObject(out, "latestVersion", latest_str);
    cJSON_AddBoolToObject(out, "sketchUpdated", sketch_updated);
    cJSON_AddStringToObject(out, "updateURL", update_url);
    char *printed = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    cJSON_Delete(root);

    if (!printed) return -1;
    int rc = resp_send_str(resp, 200, "application/json", printed);
    free(printed);
    return rc;
}

static int handle_sketch_userscript(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    int is_head = (req->method && strcmp(req->method, "HEAD") == 0);
    int is_get = (!req->method || strcmp(req->method, "GET") == 0);
    if (!is_get && !is_head) {
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 405, "text/plain", "method not allowed");
    }

    cache_acquire_slot_rdlock(kb, KN_CACHE_SKETCH);
    const KnCachedFile *cf = &kb->files[KN_CACHE_SKETCH];
    if (!cf->present) {
        pthread_rwlock_unlock(&kb->cache_lock);
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 404, "text/plain", "not found");
    }

    char etag_hdr[256];
    snprintf(etag_hdr, sizeof(etag_hdr), "ETag: \"%s\"", cf->etag_hex);
    resp_add_hdr(resp, "Cache-Control: no-cache");
    resp_add_hdr(resp, "Content-Disposition: attachment; filename=\"sketch.user.js\"");
    resp_add_hdr(resp, etag_hdr);
    resp_set_ct(resp, "application/javascript");

    const char *inm = req_get_hdr(req, "If-None-Match");
    if (inm && etag_matches_if_none_match(inm, cf->etag_hex)) {
        pthread_rwlock_unlock(&kb->cache_lock);
        resp->status = 304;
        resp->set_body(resp->ud, "", 0);
        return 1;
    }

    resp->status = 200;
    int rc = 0;
    if (is_head) {
        rc = resp->set_body(resp->ud, "", 0);
    } else {
        rc = resp->set_body(resp->ud, cf->data, cf->len);
    }
    pthread_rwlock_unlock(&kb->cache_lock);
    return rc == 0 ? 1 : -1;
}

static int handle_game_bundle(KnKrunkbox *kb, int default_slot, const char *query, const KnKrunkboxHttpReq *req,
                              KnKrunkboxHttpResp *resp) {
    int is_head = (req->method && strcmp(req->method, "HEAD") == 0);
    int is_get = (!req->method || strcmp(req->method, "GET") == 0);
    if (!is_get && !is_head) {
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 405, "text/plain", "method not allowed");
    }

    int slot = default_slot;
    char val[64];
    if (query_get_param(query, "type", val, sizeof(val))) {
        if (strcasecmp(val, "debug") == 0) slot = KN_CACHE_GAME_DEBUG;
        else if (strcasecmp(val, "deob") == 0) slot = KN_CACHE_GAME_DEOB;
        else if (strcasecmp(val, "obfuscated") == 0 || strcasecmp(val, "obf") == 0 || strcasecmp(val, "min") == 0) {
            slot = KN_CACHE_GAME_MIN;
        }
    } else if (query_get_param(query, "debug", val, sizeof(val)) && (!val[0] || parse_env_truthy(val))) {
        slot = KN_CACHE_GAME_DEBUG;
    } else if (query_get_param(query, "deob", val, sizeof(val)) && (!val[0] || parse_env_truthy(val))) {
        slot = KN_CACHE_GAME_DEOB;
    } else if ((query_get_param(query, "obf", val, sizeof(val)) && (!val[0] || parse_env_truthy(val))) ||
               (query_get_param(query, "obfuscated", val, sizeof(val)) && (!val[0] || parse_env_truthy(val)))) {
        slot = KN_CACHE_GAME_MIN;
    }

    int immutable = query_get_param(query, "v", NULL, 0) ||
                    query_get_param(query, "hash", NULL, 0) ||
                    query_get_param(query, "build", NULL, 0);

    cache_acquire_slot_rdlock(kb, slot);
    const KnCachedFile *cf = &kb->files[slot];
    if (!cf->present) {
        pthread_rwlock_unlock(&kb->cache_lock);
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 404, "text/plain", "not found");
    }

    char etag_hdr[256];
    char lm_hdr[128];
    snprintf(etag_hdr, sizeof(etag_hdr), "ETag: \"%s\"", cf->etag_hex);
    snprintf(lm_hdr, sizeof(lm_hdr), "Last-Modified: %s", cf->last_modified);

    resp_add_hdr(resp, etag_hdr);
    resp_add_hdr(resp, lm_hdr);
    resp_add_hdr(resp, "Cross-Origin-Resource-Policy: cross-origin");
    resp_add_hdr(resp, immutable ? "Cache-Control: public, max-age=31536000, immutable"
                                 : "Cache-Control: public, no-cache");
    resp_set_ct(resp, "application/javascript");

    const char *inm = req_get_hdr(req, "If-None-Match");
    int not_modified = 0;
    if (inm && *inm) {
        not_modified = etag_matches_if_none_match(inm, cf->etag_hex);
    } else {
        const char *ims = req_get_hdr(req, "If-Modified-Since");
        time_t ims_t = 0;
        if (ims && parse_http_date(ims, &ims_t) && cf->mtime_sec <= ims_t) {
            not_modified = 1;
        }
    }

    if (not_modified) {
        pthread_rwlock_unlock(&kb->cache_lock);
        resp->status = 304;
        resp->set_body(resp->ud, "", 0);
        return 1;
    }

    resp->status = 200;
    int rc = 0;
    if (is_head) {
        rc = resp->set_body(resp->ud, "", 0);
    } else {
        rc = resp->set_body(resp->ud, cf->data, cf->len);
    }
    pthread_rwlock_unlock(&kb->cache_lock);
    return rc == 0 ? 1 : -1;
}

static int handle_loader(KnKrunkbox *kb, const char *route, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    int is_head = (req->method && strcmp(req->method, "HEAD") == 0);
    int is_get = (!req->method || strcmp(req->method, "GET") == 0);
    if (!is_get && !is_head) {
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 405, "text/plain", "method not allowed");
    }

    char disk_path[1024];
    const char *ct = "application/octet-stream";
    int immutable = 0;

    if (strcmp(route, "/loader/current.json") == 0) {
        snprintf(disk_path, sizeof(disk_path), "%s/loader/current.json", kb->bin_dir);
        ct = "application/json";
        immutable = 0;
    } else {
        /* Expect /loader/<build>/(manifest.json|keystream.bin|source.js) */
        const char *rest = route + 8; /* skip "/loader/" */
        const char *slash = strchr(rest, '/');
        if (!slash || strchr(slash + 1, '/') != NULL) {
            resp_add_hdr(resp, "Cache-Control: no-cache");
            return resp_send_str(resp, 404, "text/plain", "not found");
        }
        size_t build_len = (size_t) (slash - rest);
        if (!is_valid_build_id(rest, build_len)) {
            resp_add_hdr(resp, "Cache-Control: no-cache");
            return resp_send_str(resp, 404, "text/plain", "not found");
        }
        const char *artifact = slash + 1;
        if (strcmp(artifact, "manifest.json") == 0) {
            ct = "application/json";
        } else if (strcmp(artifact, "keystream.bin") == 0) {
            ct = "application/octet-stream";
        } else if (strcmp(artifact, "source.js") == 0) {
            ct = "application/javascript";
        } else {
            resp_add_hdr(resp, "Cache-Control: no-cache");
            return resp_send_str(resp, 404, "text/plain", "not found");
        }
        snprintf(disk_path, sizeof(disk_path), "%s/loader/%.*s/%s",
                 kb->bin_dir, (int) build_len, rest, artifact);
        immutable = 1;
    }

    size_t len = 0;
    uint8_t *data = read_entire_file(disk_path, &len);
    if (!data) {
        resp_add_hdr(resp, "Cache-Control: no-cache");
        return resp_send_str(resp, 404, "text/plain", "not found");
    }

    char sha256_hex[65];
    kn_kb_sha256_hex(data, len, sha256_hex);

    char etag_hdr[128];
    snprintf(etag_hdr, sizeof(etag_hdr), "ETag: \"%s\"", sha256_hex);
    resp_add_hdr(resp, etag_hdr);
    resp_add_hdr(resp, "Cross-Origin-Resource-Policy: cross-origin");
    resp_add_hdr(resp, immutable ? "Cache-Control: public, max-age=31536000, immutable"
                                 : "Cache-Control: no-cache");
    resp_set_ct(resp, ct);

    const char *inm = req_get_hdr(req, "If-None-Match");
    if (inm && etag_matches_if_none_match(inm, sha256_hex)) {
        free(data);
        resp->status = 304;
        resp->set_body(resp->ud, "", 0);
        return 1;
    }

    resp->status = 200;
    int rc = is_head ? resp->set_body(resp->ud, "", 0) : resp->set_body(resp->ud, data, len);
    free(data);
    return rc == 0 ? 1 : -1;
}

static int handle_cc(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    resp_add_hdr(resp, "Cache-Control: no-cache");
    if (!req->method || strcmp(req->method, "POST") != 0) {
        return resp_send_str(resp, 405, "text/plain", "method not allowed");
    }

    const uint8_t *body = req->body ? req->body : (const uint8_t *) "";
    size_t body_len = req->body ? req->body_len : 0;

    char sha512_hex[129];
    kn_kb_sha512_hex(body, body_len, sha512_hex);

    pthread_mutex_lock(&kb->cc_mu);
    int inserted = cc_set_insert(&kb->cc_set, sha512_hex);
    if (inserted == 1) {
        char list_path[1024];
        snprintf(list_path, sizeof(list_path), "%s/cc_checksums.txt", kb->bin_dir);
        FILE *lfp = fopen(list_path, "a");
        if (lfp) {
            fprintf(lfp, "%s\n", sha512_hex);
            fclose(lfp);
        }

        char cc_dir[1024];
        snprintf(cc_dir, sizeof(cc_dir), "%s/cc", kb->bin_dir);
        (void) mkdir(cc_dir, 0755);

        char raw_path[1100];
        snprintf(raw_path, sizeof(raw_path), "%s/cc_%.12s.raw.js", cc_dir, sha512_hex);
        FILE *rfp = fopen(raw_path, "wb");
        if (rfp) {
            if (body_len > 0) fwrite(body, 1, body_len, rfp);
            fclose(rfp);
        }
    }
    pthread_mutex_unlock(&kb->cc_mu);

    resp->status = 200;
    resp_set_ct(resp, "text/plain");
    return resp->set_body(resp->ud, body, body_len) == 0 ? 1 : -1;
}

/* -------------------------------------------------------------------------
 * Main HTTP router
 * ------------------------------------------------------------------------- */

int kn_krunkbox_handle_http(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp) {
    if (!kb || !req || !resp || !req->path) return 0;

    /* Split embedded ?query from path if caller passed it in req->path */
    char path_buf[512];
    const char *raw_path = req->path;
    const char *query = req->query;
    const char *qmark = strchr(raw_path, '?');
    if (qmark) {
        size_t plen = (size_t) (qmark - raw_path);
        if (plen >= sizeof(path_buf)) plen = sizeof(path_buf) - 1u;
        memcpy(path_buf, raw_path, plen);
        path_buf[plen] = '\0';
        raw_path = path_buf;
        if (!query || !*query) query = qmark + 1;
    }

    /* Strip optional /beta prefix */
    const char *route = raw_path;
    if (strncmp(route, "/beta/", 6) == 0) {
        route = route + 5;
    }

    /* Check route membership before touching resp */
    int game_slot = KN_CACHE_GAME_MIN;
    int is_auth = (strcmp(route, "/auth") == 0);
    int is_sv = (strcmp(route, "/sketchVersion") == 0);
    int is_userscript = (strcmp(route, "/sketch.user.js") == 0);
    int is_game = is_game_route(route, &game_slot);
    int is_loader = (strncmp(route, "/loader/", 8) == 0);
    int is_cc = (strcmp(route, "/cc") == 0);

    if (!is_auth && !is_sv && !is_userscript && !is_game && !is_loader && !is_cc) {
        return 0;
    }

    resp_add_cors(resp);

    if (req->method && strcmp(req->method, "OPTIONS") == 0) {
        resp_add_hdr(resp, "Cache-Control: no-cache");
        resp->status = 204;
        resp->set_body(resp->ud, "", 0);
        return 1;
    }

    if (is_auth) return handle_auth(kb, req, resp);
    if (is_sv) return handle_sketch_version(kb, req, resp);
    if (is_userscript) return handle_sketch_userscript(kb, req, resp);
    if (is_game) return handle_game_bundle(kb, game_slot, query, req, resp);
    if (is_loader) return handle_loader(kb, route, req, resp);
    if (is_cc) return handle_cc(kb, req, resp);

    return 0;
}
