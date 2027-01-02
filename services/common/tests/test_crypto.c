/* Crypto vectors: SHA-1/256 (FIPS 180), HMAC (RFC 4231), PBKDF2 (RFC 7914 / RFC 6070-style),
 * base64 (RFC 4648), WebSocket accept (RFC 6455), JWT HS256 (jwt.io sample), password hashing. */
#include "kn_test.h"
#include "knsvc/crypto.h"
#include "knsvc/ws.h"

#include <time.h>

static void hex(const uint8_t *d, size_t n, char *out) { kn_hex_encode(d, n, out, n * 2 + 1); }

static void test_digests(void) {
    uint8_t d[64];
    char h[129];
    kn_sha256("abc", 3, d);
    hex(d, 32, h);
    CHECK_EQ_STR(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    kn_sha1("abc", 3, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "a9993e364706816aba3e25717850c26c9cd0d89d");
    uint8_t key[20];
    memset(key, 0x0b, sizeof key);
    kn_hmac_sha256(key, sizeof key, "Hi There", 8, d);
    hex(d, 32, h);
    CHECK_EQ_STR(h, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    kn_hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, d);
    hex(d, 32, h);
    CHECK_EQ_STR(h, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    char hx[65];
    CHECK(kn_hmac_sha256_hex("Jefe", "what do ya want for nothing?", 28, hx) == 0);
    CHECK_EQ_STR(hx, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    kn_pbkdf2_sha256("passwd", 6, (const uint8_t *)"salt", 4, 1, d, 64);
    hex(d, 64, h);
    CHECK_EQ_STR(h, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                    "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    kn_pbkdf2_sha256("password", 8, (const uint8_t *)"salt", 4, 4096, d, 32);
    hex(d, 32, h);
    CHECK_EQ_STR(h, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
}

static void test_encodings(void) {
    static const char *in[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    static const char *out[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    char b[32];
    uint8_t raw[32];
    for (int i = 0; i < 7; i++) {
        CHECK(kn_base64_encode(in[i], strlen(in[i]), b, sizeof b, 0, 1) == (int)strlen(out[i]));
        CHECK_EQ_STR(b, out[i]);
        int n = kn_base64_decode(out[i], strlen(out[i]), raw, sizeof raw);
        CHECK(n == (int)strlen(in[i]) && memcmp(raw, in[i], (size_t)n) == 0);
        /* unpadded form decodes too */
        kn_base64_encode(in[i], strlen(in[i]), b, sizeof b, 1, 0);
        CHECK_EQ_INT(kn_base64_decode(b, strlen(b), raw, sizeof raw), strlen(in[i]));
    }
    uint8_t bytes[3] = {0xfb, 0xff, 0xfe};
    kn_base64_encode(bytes, 3, b, sizeof b, 1, 0);
    CHECK_EQ_STR(b, "-__-");
    kn_base64_encode(bytes, 3, b, sizeof b, 0, 0);
    CHECK_EQ_STR(b, "+//+");
    CHECK(kn_base64_decode("Zg=x", 4, raw, sizeof raw) < 0);
    CHECK(kn_base64_decode("Z", 1, raw, sizeof raw) < 0);
    CHECK(kn_base64_decode("Zh", 2, raw, sizeof raw) < 0); /* non-canonical trailing bits */
    CHECK(kn_base64_encode("foobar", 6, b, 8, 0, 1) < 0);   /* too small */
    CHECK_EQ_INT(kn_hex_decode("00ffA0", 6, raw, sizeof raw), 3);
    CHECK(raw[1] == 0xff && raw[2] == 0xa0);
    CHECK(kn_hex_decode("0g", 2, raw, sizeof raw) < 0);
    CHECK(kn_hex_decode("abc", 3, raw, sizeof raw) < 0);
    {
        uint8_t all[256];
        char hx[513];
        char ref[513];
        static const char digits[] = "0123456789abcdef";
        for (int i = 0; i < 256; i++) {
            all[i] = (uint8_t)i;
            ref[2 * i] = digits[i >> 4];
            ref[2 * i + 1] = digits[i & 15];
        }
        ref[512] = 0;
        CHECK_EQ_INT(kn_hex_encode(NULL, 0, hx, 1), 0);
        CHECK(hx[0] == 0);
        CHECK(kn_hex_encode(all, 1, hx, 2) < 0);
        CHECK(kn_hex_encode(all, 1, hx, 0) < 0);
        CHECK_EQ_INT(kn_hex_encode(all, 256, hx, sizeof hx), 512);
        CHECK_EQ_STR(hx, ref);
        CHECK(hx[512] == 0);

        /* hex_decode roundtrip, uppercase, invalid chars, odd length, cap, and len=0. */
        uint8_t dec[256];
        CHECK_EQ_INT(kn_hex_decode(NULL, 0, NULL, 0), 0);
        CHECK_EQ_INT(kn_hex_decode(hx, 2, dec, 0), -1);
        CHECK_EQ_INT(kn_hex_decode(hx, 3, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_hex_decode(NULL, 2, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_hex_decode(hx, 2, NULL, 1), -1);
        CHECK_EQ_INT(kn_hex_decode(hx, 512, dec, sizeof dec), 256);
        CHECK(memcmp(dec, all, 256) == 0);
        for (int i = 0; i < 512; i++) {
            if (hx[i] >= 'a' && hx[i] <= 'f') hx[i] = (char)(hx[i] - 'a' + 'A');
        }
        CHECK_EQ_INT(kn_hex_decode(hx, 512, dec, sizeof dec), 256);
        CHECK(memcmp(dec, all, 256) == 0);
        hx[131] = 'G';
        CHECK_EQ_INT(kn_hex_decode(hx, 512, dec, sizeof dec), -1);

        /* base64_encode lengths 0..131 with padding, cap check, and NUL terminator. */
        char b64[200];
        CHECK_EQ_INT(kn_base64_encode(NULL, 0, b64, 1, 0, 1), 0);
        CHECK(b64[0] == 0);
        CHECK_EQ_INT(kn_base64_encode(all, 1, b64, 0, 0, 1), -1);
        CHECK_EQ_INT(kn_base64_encode(all, 1, b64, 4, 0, 1), -1);
        CHECK_EQ_INT(kn_base64_encode(all, 3, b64, 5, 0, 0), 4);
        CHECK(b64[4] == 0);
        CHECK_EQ_INT(kn_base64_encode(NULL, 4, b64, sizeof b64, 0, 1), -1);
        for (size_t n = 0; n <= 131; n++) {
            size_t expect = ((n + 2) / 3) * 4;
            int got = kn_base64_encode(all, n, b64, sizeof b64, 0, 1);
            CHECK_EQ_INT(got, (int)expect);
            CHECK(b64[expect] == 0);
            int dlen = kn_base64_decode(b64, expect, dec, sizeof dec);
            CHECK(dlen == (int)n && memcmp(dec, all, n) == 0);
            /* URL-safe unpadded decode path through crypto.c. */
            int ulen = kn_base64_encode(all, n, b64, sizeof b64, 1, 0);
            CHECK(ulen >= 0);
            dlen = kn_base64_decode(b64, (size_t)ulen, dec, sizeof dec);
            CHECK(dlen == (int)n && memcmp(dec, all, n) == 0);
        }

        /* base64_decode NULL/len=0, cap, invalid chars (with and without -/_), and 64 KiB roundtrip. */
        CHECK_EQ_INT(kn_base64_decode(NULL, 0, NULL, 0), 0);
        CHECK_EQ_INT(kn_base64_decode(NULL, 4, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("AAAA", 4, NULL, 3), -1);
        CHECK_EQ_INT(kn_base64_decode("AAAA", 4, dec, 2), -1);
        CHECK_EQ_INT(kn_base64_decode("Zg==!", 5, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("-_!_", 4, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("-_-", 3, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("-__=", 4, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("-_==", 4, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA!", 33, dec, sizeof dec), -1);
        CHECK_EQ_INT(kn_base64_decode("----------------_---------------!", 33, dec, sizeof dec), -1);
        {
            const size_t big_n = 65536;
            uint8_t *big_in = (uint8_t *)malloc(big_n);
            char *big_b64 = (char *)malloc(((big_n + 2) / 3) * 4 + 4);
            uint8_t *big_out = (uint8_t *)malloc(big_n + 2);
            CHECK(big_in && big_b64 && big_out);
            for (size_t i = 0; i < big_n; i++) big_in[i] = (uint8_t)((i * 37u + 13u) & 0xffu);
            int blen = kn_base64_encode(big_in, big_n, big_b64 + 1, ((big_n + 2) / 3) * 4 + 2, 0, 1);
            CHECK_EQ_INT(blen, (int)(((big_n + 2) / 3) * 4));
            big_out[0] = 0x5Au;
            big_out[big_n + 1] = 0xA5u;
            CHECK_EQ_INT(kn_base64_decode(big_b64 + 1, (size_t)blen, big_out + 1, big_n), (int)big_n);
            CHECK(big_out[0] == 0x5Au && big_out[big_n + 1] == 0xA5u);
            CHECK(memcmp(big_in, big_out + 1, big_n) == 0);
            /* Corrupt one byte inside the 64 KiB stream. */
            big_b64[1 + 1000] = '@';
            CHECK_EQ_INT(kn_base64_decode(big_b64 + 1, (size_t)blen, big_out + 1, big_n), -1);

            /* 64 KiB URL-safe roundtrip (unpadded and padded) + single-byte corruption. */
            int ublen = kn_base64_encode(big_in, big_n, big_b64 + 1, ((big_n + 2) / 3) * 4 + 2, 1, 0);
            CHECK(ublen > 0);
            big_out[0] = 0x5Au;
            big_out[big_n + 1] = 0xA5u;
            CHECK_EQ_INT(kn_base64_decode(big_b64 + 1, (size_t)ublen, big_out + 1, big_n), (int)big_n);
            CHECK(big_out[0] == 0x5Au && big_out[big_n + 1] == 0xA5u);
            CHECK(memcmp(big_in, big_out + 1, big_n) == 0);
            big_b64[1 + 1000] = '!';
            CHECK_EQ_INT(kn_base64_decode(big_b64 + 1, (size_t)ublen, big_out + 1, big_n), -1);
            /* Mixed std+url alphabet fallback check matching existing b64val() behavior. */
            CHECK_EQ_INT(kn_base64_decode("+-_/", 4, dec, sizeof dec), 3);
            CHECK(dec[0] == 0xfbu && dec[1] == 0xefu && dec[2] == 0xffu);
            free(big_in); free(big_b64); free(big_out);
        }
    }
    char acc[29];
    CHECK(kn_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", acc) == 0);
    CHECK_EQ_STR(acc, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

static void test_random(void) {
    char a[65], b[65], t[64];
    CHECK(kn_random_hex(a, sizeof a, 32) == 0 && strlen(a) == 64);
    CHECK(kn_random_hex(b, sizeof b, 32) == 0);
    CHECK(strcmp(a, b) != 0);
    CHECK(kn_random_hex(a, 10, 32) != 0);
    CHECK(kn_random_token(t, sizeof t, 24) == 0 && strlen(t) == 32);
    CHECK(strspn(t, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == 32);
    CHECK(kn_random_u64() != kn_random_u64());
    CHECK(kn_ct_equal("abc", "abc", 3) && !kn_ct_equal("abc", "abd", 3));
    CHECK(kn_ct_streq("token", "token") && !kn_ct_streq("token", "tokens") && !kn_ct_streq("", "x"));
    CHECK(kn_ct_streq("", "") && !kn_ct_streq(NULL, "x"));
}

static void test_passwords(void) {
    kn_password_set_iterations(20000);
    char h1[KN_PASSWORD_HASH_MAX], h2[KN_PASSWORD_HASH_MAX];
    CHECK(kn_password_hash("correct horse", h1, sizeof h1) == 0);
    CHECK(kn_password_hash("correct horse", h2, sizeof h2) == 0);
    CHECK(strncmp(h1, "$pbkdf2-sha256$i=20000$", 23) == 0);
    CHECK(strcmp(h1, h2) != 0); /* per-hash salt */
    CHECK(strlen(h1) < KN_PASSWORD_HASH_MAX);
    CHECK_EQ_INT(kn_password_verify("correct horse", h1), 1);
    CHECK_EQ_INT(kn_password_verify("correct horsf", h1), 0);
    CHECK_EQ_INT(kn_password_verify("", h1), 0);
    CHECK_EQ_INT(kn_password_verify("x", "garbage"), -1);
    CHECK_EQ_INT(kn_password_verify("x", "$pbkdf2-sha256$i=abc$x$y"), -1);
    CHECK_EQ_INT(kn_password_needs_rehash(h1), 0);
    kn_password_set_iterations(30000);
    CHECK_EQ_INT(kn_password_needs_rehash(h1), 1);
    CHECK_EQ_INT(kn_password_verify("correct horse", h1), 1); /* old cost still verifies */
    kn_password_set_iterations(5);
    CHECK_EQ_INT(kn_password_get_iterations(), 10000);
    /* known-answer: salt "saltsaltsaltsalt" (b64 c2FsdHNhbHRzYWx0c2FsdA), 10000 iterations */
    char known[KN_PASSWORD_HASH_MAX];
    uint8_t dk[32];
    char dk64[64];
    kn_pbkdf2_sha256("hunter2", 7, (const uint8_t *)"saltsaltsaltsalt", 16, 10000, dk, 32);
    kn_base64_encode(dk, 32, dk64, sizeof dk64, 0, 0);
    snprintf(known, sizeof known, "$pbkdf2-sha256$i=10000$c2FsdHNhbHRzYWx0c2FsdA$%s", dk64);
    CHECK_EQ_INT(kn_password_verify("hunter2", known), 1);
#ifdef __linux__
    /* crypt(3) formats (when libcrypt was linked; -1 otherwise) */
    int y = kn_password_verify("hunter2", "$y$j9T$saltsaltsaltsalt$pQKob88sNg1.ktD6ni0OAUKcK4w22JpXSbU9UtU38wC");
    int s6 = kn_password_verify("hunter2", "$6$saltsalt$8iYtNHxjWRl.NF6oNZ5tF.iKFlQREaXBLlSmZKP6dy9l5z3vsooWNW0/GZ6Nej73/TFug6pIPSqbJoCT6dfnj.");
    CHECK(y == 1 || y == -1);
    CHECK(s6 == 1 || s6 == -1);
    if (y == 1) {
        CHECK_EQ_INT(kn_password_verify("hunter3", "$y$j9T$saltsaltsaltsalt$pQKob88sNg1.ktD6ni0OAUKcK4w22JpXSbU9UtU38wC"), 0);
        CHECK_EQ_INT(kn_password_needs_rehash("$y$j9T$saltsaltsaltsalt$pQKob88sNg1.ktD6ni0OAUKcK4w22JpXSbU9UtU38wC"), 1);
    }
    printf("crypt(3) support: yescrypt=%d sha512crypt=%d\n", y, s6);
#endif
}

static void test_tokens(void) {
    /* jwt.io sample */
    const char *jwt = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjM0NTY3ODkwIiwibmFtZSI6IkpvaG4gRG9lIiwiaWF0IjoxNTE2MjM5MDIyfQ.SflKxwRJSMeKKF2QT4fwpMeJf36POk6yJV_adQssw5c";
    char err[64];
    cJSON *c = kn_signed_token_verify("your-256-bit-secret", jwt, 0, err, sizeof err);
    CHECK(c != NULL);
    CHECK_EQ_STR(cJSON_GetObjectItem(c, "name") ? cJSON_GetObjectItem(c, "name")->valuestring : NULL, "John Doe");
    cJSON_Delete(c);
    CHECK(kn_signed_token_verify("wrong", jwt, 0, err, sizeof err) == NULL);
    CHECK_EQ_STR(err, "bad signature");

    cJSON *claims = cJSON_CreateObject();
    cJSON_AddStringToObject(claims, "sid", "lobby-7");
    cJSON_AddNumberToObject(claims, "uid", 42);
    char *tok = kn_signed_token_create("s3cret", claims, 60);
    CHECK(tok != NULL);
    cJSON *v = kn_signed_token_verify("s3cret", tok, 0, err, sizeof err);
    CHECK(v != NULL);
    CHECK_EQ_STR(cJSON_GetObjectItem(v, "sid")->valuestring, "lobby-7");
    CHECK_EQ_INT(cJSON_GetObjectItem(v, "uid")->valuedouble, 42);
    CHECK(cJSON_GetObjectItem(v, "exp") && cJSON_GetObjectItem(v, "iat"));
    cJSON_Delete(v);
    /* expired */
    CHECK(kn_signed_token_verify("s3cret", tok, (int64_t)time(NULL) + 120, err, sizeof err) == NULL);
    CHECK_EQ_STR(err, "token expired");
    /* tampered payload */
    char *bad = strdup(tok);
    char *dot = strchr(bad, '.');
    dot[3] = dot[3] == 'A' ? 'B' : 'A';
    CHECK(kn_signed_token_verify("s3cret", bad, 0, err, sizeof err) == NULL);
    /* alg none / malformed */
    CHECK(kn_signed_token_verify("s3cret", "eyJhbGciOiJub25lIn0.e30.", 0, err, sizeof err) == NULL);
    CHECK(kn_signed_token_verify("s3cret", "a.b", 0, err, sizeof err) == NULL);
    CHECK(kn_signed_token_verify("s3cret", "a.b.c.d", 0, err, sizeof err) == NULL);
    CHECK(kn_signed_token_create("", claims, 10) == NULL);
    free(bad);
    free(tok);
    cJSON_Delete(claims);
}

/* RFC 4648 base32, RFC 2202 HMAC-SHA1, RFC 6238 TOTP (SHA-1 vectors, last 6 of the 8 digits) */
static void test_totp(void) {
    char out[64];
    uint8_t raw[64];
    CHECK(kn_base32_encode("foobar", 6, out, sizeof out) == 10);
    CHECK_EQ_STR(out, "MZXW6YTBOI");
    CHECK(kn_base32_encode("f", 1, out, sizeof out) == 2);
    CHECK_EQ_STR(out, "MY");
    CHECK(kn_base32_decode("mzxw-6ytb oi======", 18, raw, sizeof raw) == 6 && !memcmp(raw, "foobar", 6));
    CHECK(kn_base32_decode("MZ1W", 4, raw, sizeof raw) == -1);
    uint8_t d[KN_SHA1_LEN];
    char hx[41];
    CHECK(kn_hmac_sha1("Jefe", 4, "what do ya want for nothing?", 28, d) == 0);
    kn_hex_encode(d, sizeof d, hx, sizeof hx);
    CHECK_EQ_STR(hx, "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
    const uint8_t *key = (const uint8_t *)"12345678901234567890";
    static const struct { long long t; const char *code; } v[] = {
        {59, "287082"}, {1111111109, "081804"}, {1111111111, "050471"}, {1234567890, "005924"}, {2000000000, "279037"}};
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        CHECK(kn_totp_code(key, 20, v[i].t / 30, out, sizeof out) == 0);
        CHECK_EQ_STR(out, v[i].code);
    }
    int64_t last = 0;
    CHECK(kn_totp_check(key, 20, "005924", 1234567890, 1, &last) == 1);
    CHECK_EQ_INT(last, 1234567890 / 30);
    CHECK(kn_totp_check(key, 20, "005924", 1234567890, 1, &last) == 0);      /* replay */
    last = 0;
    CHECK(kn_totp_check(key, 20, "005924", 1234567890 + 30, 1, &last) == 1); /* one step late: ok */
    last = 0;
    CHECK(kn_totp_check(key, 20, "005924", 1234567890 + 90, 1, &last) == 0); /* too late */
    CHECK(kn_totp_check(key, 20, "00592", 1234567890, 1, NULL) == 0);
    CHECK(kn_totp_check(key, 20, "00592a", 1234567890, 1, NULL) == 0);
}

static void test_seal(void) {
    const char *msg = "access-token-1234";
    char *s = kn_seal("material-a", "twitch.access", msg, strlen(msg));
    CHECK(s != NULL && strncmp(s, "v1.", 3) == 0);
    CHECK(strstr(s, msg) == NULL);
    size_t len = 0;
    char *p = kn_unseal("material-a", "twitch.access", s, &len);
    CHECK(p != NULL && len == strlen(msg) && strcmp(p, msg) == 0);
    free(p);
    CHECK(kn_unseal("material-b", "twitch.access", s, NULL) == NULL);   /* another key */
    CHECK(kn_unseal("material-a", "twitch.refresh", s, NULL) == NULL);  /* another label */
    char *t = strdup(s);
    t[strlen(t) - 2] = t[strlen(t) - 2] == 'A' ? 'B' : 'A';             /* tampered tag */
    CHECK(kn_unseal("material-a", "twitch.access", t, NULL) == NULL);
    free(t);
    char *s2 = kn_seal("material-a", "twitch.access", msg, strlen(msg));
    CHECK(s2 != NULL && strcmp(s, s2) != 0);                             /* a fresh nonce each time */
    free(s2);
    free(s);
    char *e = kn_seal("material-a", "x", "", 0);                         /* empty plaintext */
    p = kn_unseal("material-a", "x", e, &len);
    CHECK(p != NULL && len == 0 && p[0] == 0);
    free(p);
    free(e);
    CHECK(kn_seal("", "x", "a", 1) == NULL);                             /* no key material */
    CHECK(kn_unseal("material-a", "x", "v1.!!", NULL) == NULL);
    CHECK(kn_unseal("material-a", "x", "plain", NULL) == NULL);
}

int main(void) {
    test_seal();
    test_digests();
    test_encodings();
    test_random();
    test_passwords();
    test_tokens();
    test_totp();
    TEST_DONE("knsvc_crypto");
}
