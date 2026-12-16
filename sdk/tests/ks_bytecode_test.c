// Tests and benchmark for KNBC v1 secure bytecode container and KrunkScript VM.
#include "ks.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); g_fail++; } \
} while (0)

typedef struct {
    char buf[4096];
    size_t len;
    int errors;
} LogCapture;

static void capture_log(void *user, int is_error, const char *line)
{
    LogCapture *c = (LogCapture *)user;
    if (is_error) c->errors++;
    size_t n = strlen(line);
    if (c->len + n + 2 < sizeof c->buf) {
        memcpy(c->buf + c->len, line, n);
        c->len += n;
        c->buf[c->len++] = '\n';
        c->buf[c->len] = '\0';
    }
}

static int buf_contains(const uint8_t *hay, size_t hay_len, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0 || nlen > hay_len) return 0;
    for (size_t i = 0; i + nlen <= hay_len; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) return 1;
    }
    return 0;
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

// Finds the byte offset of the bytecode section inside an unsigned, unscrambled KNBC v1 buffer.
static size_t find_code_offset(const uint8_t *buf, size_t len)
{
    if (len < 48 + 28) return 0;
    const uint8_t *p = buf + 48;
    uint32_t num_count = rd_le32(p + 12);
    uint32_t str_count = rd_le32(p + 16);
    uint32_t action_count = rd_le32(p + 20);
    size_t off = 48 + 28 + (size_t)num_count * 8u;
    for (uint32_t i = 0; i < str_count; i++) {
        uint32_t slen = rd_le32(buf + off);
        off += 4u + slen;
    }
    for (uint32_t i = 0; i < action_count; i++) {
        uint32_t nlen = rd_le32(buf + off);
        off += 4u + nlen + 9u;
    }
    return off;
}

static const char *TEST_SCRIPT =
    "num g_acc = 10;\n"
    "str g_secret = \"SUPER_SECRET_CLIENT_KEY_9912\";\n"
    "num action secretHelper(num a, num b) {\n"
    "    num sum = 0;\n"
    "    for (num i = 0; i < a; i++) {\n"
    "        if (i < b) { sum = sum + i * 2; }\n"
    "        else { sum = sum + i; }\n"
    "    }\n"
    "    return sum;\n"
    "}\n"
    "public action start() {\n"
    "    num r = secretHelper(8, 4);\n"
    "    g_acc = g_acc + r;\n"
    "    obj info = {tag: g_secret, val: g_acc};\n"
    "    num[] arr = num[1, 2, 3];\n"
    "    addTo arr r;\n"
    "    GAME.log(info.tag, info.val, lengthOf arr, arr[3]);\n"
    "}\n";

static int run_program_and_capture(const KsProgram *prog, LogCapture *out)
{
    memset(out, 0, sizeof *out);
    KsHost host;
    memset(&host, 0, sizeof host);
    host.side = KS_SIDE_CLIENT;
    host.log = capture_log;
    KsScript *s = ks_script_new(prog, &host, out);
    if (!s || ks_script_failed(s)) {
        if (s) ks_script_free(s);
        return -1;
    }
    int rc = ks_script_call_hook(s, "start", NULL, 0);
    ks_script_free(s);
    return rc;
}

static void test_roundtrip(void)
{
    KsDiag err;
    KsProgram *orig = ks_compile(TEST_SCRIPT, strlen(TEST_SCRIPT), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
    CHECK(orig != NULL, "compile TEST_SCRIPT");
    if (!orig) {
        fprintf(stderr, "compile error: %s\n", err.message);
        return;
    }

    LogCapture expected;
    CHECK(run_program_and_capture(orig, &expected) == 0, "run original program");
    CHECK(expected.errors == 0 && expected.len > 0, "original program produced log with no errors");

    static const uint8_t key[32] = {
        0x10, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01,
        0x12, 0x23, 0x34, 0x45, 0x56, 0x67, 0x78, 0x89,
        0x9a, 0xab, 0xbc, 0xcd, 0xde, 0xef, 0xf0, 0x5a
    };

    // 1. Plain (unsigned, unscrambled)
    {
        size_t need = ks_program_serialize(orig, NULL, 0, 0, NULL, 0);
        CHECK(need > 48, "plain size query > 48");
        uint8_t small[16];
        CHECK(ks_program_serialize(orig, NULL, 0, 0, small, sizeof small) == need, "small cap returns required size");
        uint8_t *buf = malloc(need);
        CHECK(ks_program_serialize(orig, NULL, 0, 0, buf, need) == need, "plain serialize");
        KsProgram *loaded = ks_program_verify_and_load(buf, need, NULL, 0, &err);
        CHECK(loaded != NULL, "plain verify_and_load");
        if (loaded) {
            LogCapture got;
            CHECK(run_program_and_capture(loaded, &got) == 0, "run plain loaded program");
            CHECK(strcmp(got.buf, expected.buf) == 0, "plain output matches original");
            ks_program_free(loaded);
        }
        free(buf);
    }

    // 2. Scrambled only
    {
        uint32_t seed = 0xC0FFEE42u;
        size_t need = ks_program_serialize(orig, NULL, 0, seed, NULL, 0);
        uint8_t *buf = malloc(need);
        CHECK(ks_program_serialize(orig, NULL, 0, seed, buf, need) == need, "scrambled serialize");
        CHECK(!buf_contains(buf, need, "SUPER_SECRET_CLIENT_KEY_9912"), "scrambled hides secret string literal");
        CHECK(!buf_contains(buf, need, "secretHelper"), "scrambled hides action name");
        KsProgram *loaded = ks_program_verify_and_load(buf, need, NULL, 0, &err);
        CHECK(loaded != NULL, "scrambled verify_and_load");
        if (loaded) {
            LogCapture got;
            CHECK(run_program_and_capture(loaded, &got) == 0, "run scrambled loaded program");
            CHECK(strcmp(got.buf, expected.buf) == 0, "scrambled output matches original");
            ks_program_free(loaded);
        }
        free(buf);
    }

    // 3. Signed + Scrambled
    {
        uint32_t seed = 0x91827364u;
        size_t need = ks_program_serialize(orig, key, sizeof key, seed, NULL, 0);
        uint8_t *buf = malloc(need);
        CHECK(ks_program_serialize(orig, key, sizeof key, seed, buf, need) == need, "signed+scrambled serialize");
        CHECK(!buf_contains(buf, need, "SUPER_SECRET_CLIENT_KEY_9912"), "signed+scrambled hides secret string");
        KsProgram *loaded = ks_program_verify_and_load(buf, need, key, sizeof key, &err);
        CHECK(loaded != NULL, "signed+scrambled verify_and_load");
        if (loaded) {
            LogCapture got;
            CHECK(run_program_and_capture(loaded, &got) == 0, "run signed+scrambled loaded program");
            CHECK(strcmp(got.buf, expected.buf) == 0, "signed+scrambled output matches original");
            ks_program_free(loaded);
        }
        free(buf);
    }

    ks_program_free(orig);
}

static void test_security_rejections(void)
{
    KsDiag err;
    KsProgram *orig = ks_compile(TEST_SCRIPT, strlen(TEST_SCRIPT), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
    CHECK(orig != NULL, "compile for security tests");
    if (!orig) return;

    static const uint8_t key[16] = "krunk-secret-key";
    static const uint8_t bad_key[16] = "wrong-secret-key";

    // Build signed + scrambled container
    size_t slen = ks_program_serialize(orig, key, sizeof key, 0x12345678u, NULL, 0);
    uint8_t *sbuf = malloc(slen);
    ks_program_serialize(orig, key, sizeof key, 0x12345678u, sbuf, slen);

    // 1. Tampered payload byte fails HMAC
    {
        uint8_t *tmp = malloc(slen);
        memcpy(tmp, sbuf, slen);
        tmp[slen - 1] ^= 0x01u;
        KsProgram *p = ks_program_verify_and_load(tmp, slen, key, sizeof key, &err);
        CHECK(p == NULL, "tampered payload byte rejected by HMAC");
        if (p) ks_program_free(p);
        free(tmp);
    }

    // 2. Tampered header byte (scramble_seed) fails HMAC
    {
        uint8_t *tmp = malloc(slen);
        memcpy(tmp, sbuf, slen);
        tmp[8] ^= 0x01u;
        KsProgram *p = ks_program_verify_and_load(tmp, slen, key, sizeof key, &err);
        CHECK(p == NULL, "tampered header byte rejected by HMAC");
        if (p) ks_program_free(p);
        free(tmp);
    }

    // 3. Wrong HMAC key rejected
    {
        KsProgram *p = ks_program_verify_and_load(sbuf, slen, bad_key, sizeof bad_key, &err);
        CHECK(p == NULL, "wrong HMAC key rejected");
        if (p) ks_program_free(p);
    }

    // 4. Signed container with NULL key rejected
    {
        KsProgram *p = ks_program_verify_and_load(sbuf, slen, NULL, 0, &err);
        CHECK(p == NULL, "signed container without key rejected");
        if (p) ks_program_free(p);
    }

    // 5. Truncated payload and truncated header rejected
    {
        KsProgram *p1 = ks_program_verify_and_load(sbuf, 20, key, sizeof key, &err);
        CHECK(p1 == NULL, "truncated header rejected");
        if (p1) ks_program_free(p1);

        KsProgram *p2 = ks_program_verify_and_load(sbuf, slen - 1, key, sizeof key, &err);
        CHECK(p2 == NULL, "truncated payload rejected");
        if (p2) ks_program_free(p2);
    }

    // 6. Bad magic and bad version rejected
    {
        uint8_t *tmp = malloc(slen);
        memcpy(tmp, sbuf, slen);
        tmp[0] = 'X';
        KsProgram *p = ks_program_verify_and_load(tmp, slen, key, sizeof key, &err);
        CHECK(p == NULL, "bad magic rejected");
        if (p) ks_program_free(p);

        memcpy(tmp, sbuf, slen);
        tmp[4] = 99;
        p = ks_program_verify_and_load(tmp, slen, key, sizeof key, &err);
        CHECK(p == NULL, "unsupported version rejected");
        if (p) ks_program_free(p);
        free(tmp);
    }
    free(sbuf);

    // Build unsigned, unscrambled container for structural validator tests
    size_t plen = ks_program_serialize(orig, NULL, 0, 0, NULL, 0);
    uint8_t *pbuf = malloc(plen);
    ks_program_serialize(orig, NULL, 0, 0, pbuf, plen);

    // 7. Unsigned container rejected when HMAC key is supplied
    {
        KsProgram *p = ks_program_verify_and_load(pbuf, plen, key, sizeof key, &err);
        CHECK(p == NULL, "unsigned container rejected when key provided");
        if (p) ks_program_free(p);
    }

    size_t code_off = find_code_offset(pbuf, plen);
    uint32_t code_len = rd_le32(pbuf + 48 + 24);
    CHECK(code_off > 48 && code_off + code_len == plen, "located bytecode section in plain container");

    // 8. Invalid opcode rejected
    {
        uint8_t *tmp = malloc(plen);
        memcpy(tmp, pbuf, plen);
        tmp[code_off] = 0xFFu;
        KsProgram *p = ks_program_verify_and_load(tmp, plen, NULL, 0, &err);
        CHECK(p == NULL, "invalid opcode 0xFF rejected");
        if (p) ks_program_free(p);
        free(tmp);
    }

    // 9. Excessive allocation count rejected cleanly
    {
        uint8_t *tmp = malloc(plen);
        memcpy(tmp, pbuf, plen);
        wr_le32(tmp + 48 + 12, 0x7FFFFFFFu); // num_count
        KsProgram *p = ks_program_verify_and_load(tmp, plen, NULL, 0, &err);
        CHECK(p == NULL, "excessive num_count rejected");
        if (p) ks_program_free(p);
        free(tmp);
    }

    // 10. Out-of-bounds jump target rejected
    {
        // Compile a minimal script with a jump (if/else)
        const char *jmp_src = "public action start() { if (true) { GAME.log(1); } }";
        KsProgram *jp = ks_compile(jmp_src, strlen(jmp_src), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
        CHECK(jp != NULL, "compile jump script");
        if (jp) {
            size_t jlen = ks_program_serialize(jp, NULL, 0, 0, NULL, 0);
            uint8_t *jbuf = malloc(jlen);
            ks_program_serialize(jp, NULL, 0, 0, jbuf, jlen);
            size_t jcode_off = find_code_offset(jbuf, jlen);
            uint32_t jcode_len = rd_le32(jbuf + 48 + 24);

            // Scan for JF (KS_OPC_JF = 27) or JMP (26) and corrupt its i32 offset to +99999
            int patched = 0;
            for (uint32_t i = 0; i + 5 <= jcode_len; i++) {
                uint8_t op = jbuf[jcode_off + i];
                if (op == 26 || op == 27) { // JMP or JF
                    wr_le32(jbuf + jcode_off + i + 1, 99999u);
                    patched = 1;
                    break;
                }
            }
            CHECK(patched == 1, "found jump instruction to corrupt");
            KsProgram *bad = ks_program_verify_and_load(jbuf, jlen, NULL, 0, &err);
            CHECK(bad == NULL, "out-of-bounds jump target rejected");
            if (bad) ks_program_free(bad);
            free(jbuf);
            ks_program_free(jp);
        }
    }

    // 11. Out-of-bounds constant number index rejected
    {
        const char *num_src = "public action start() { num x = 42; GAME.log(x); }";
        KsProgram *np = ks_compile(num_src, strlen(num_src), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
        CHECK(np != NULL, "compile num const script");
        if (np) {
            size_t nlen = ks_program_serialize(np, NULL, 0, 0, NULL, 0);
            uint8_t *nbuf = malloc(nlen);
            ks_program_serialize(np, NULL, 0, 0, nbuf, nlen);
            size_t ncode_off = find_code_offset(nbuf, nlen);
            uint32_t ncode_len = rd_le32(nbuf + 48 + 24);

            // Scan for KS_OPC_NUM (4) and set const index to 9999
            int patched = 0;
            for (uint32_t i = 0; i + 5 <= ncode_len; i++) {
                if (nbuf[ncode_off + i] == 4) {
                    wr_le32(nbuf + ncode_off + i + 1, 9999u);
                    patched = 1;
                    break;
                }
            }
            CHECK(patched == 1, "found NUM instruction to corrupt");
            KsProgram *bad = ks_program_verify_and_load(nbuf, nlen, NULL, 0, &err);
            CHECK(bad == NULL, "out-of-bounds const num index rejected");
            if (bad) ks_program_free(bad);
            free(nbuf);
            ks_program_free(np);
        }
    }

    // 12. Out-of-bounds local slot rejected
    {
        const char *loc_src = "public action start() { num x = 1; num y = x + 2; GAME.log(y); }";
        KsProgram *lp = ks_compile(loc_src, strlen(loc_src), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
        CHECK(lp != NULL, "compile local slot script");
        if (lp) {
            size_t llen = ks_program_serialize(lp, NULL, 0, 0, NULL, 0);
            uint8_t *lbuf = malloc(llen);
            ks_program_serialize(lp, NULL, 0, 0, lbuf, llen);
            size_t lcode_off = find_code_offset(lbuf, llen);
            uint32_t lcode_len = rd_le32(lbuf + 48 + 24);

            // Scan for KS_OPC_GET_LOCAL (9) and set slot to 500
            int patched = 0;
            for (uint32_t i = 0; i + 3 <= lcode_len; i++) {
                if (lbuf[lcode_off + i] == 9 && rd_le16(lbuf + lcode_off + i + 1) < 10) {
                    lbuf[lcode_off + i + 1] = 0xF4u;
                    lbuf[lcode_off + i + 2] = 0x01u;
                    patched = 1;
                    break;
                }
            }
            CHECK(patched == 1, "found GET_LOCAL instruction to corrupt");
            KsProgram *bad = ks_program_verify_and_load(lbuf, llen, NULL, 0, &err);
            CHECK(bad == NULL, "out-of-bounds local slot rejected");
            if (bad) ks_program_free(bad);
            free(lbuf);
            ks_program_free(lp);
        }
    }

    free(pbuf);
    ks_program_free(orig);
}

static double now_sec(void)
{
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#else
    return (double)clock() / (double)CLOCKS_PER_SEC;
#endif
}

static void run_vm_benchmark(void)
{
    // Tight numeric loop: exercises GET_LOCAL, SET_LOCAL, NUM, ADD, SUB, MUL, DIV, LT, JF, JMP, LOOP, INC
    const char *bench_src =
        "public num action bench(num n) {\n"
        "    num acc = 0;\n"
        "    num i = 0;\n"
        "    while (i < n) {\n"
        "        acc = acc + (i * 3 - 1) / 2;\n"
        "        i = i + 1;\n"
        "    }\n"
        "    return acc;\n"
        "}\n";

    KsDiag err;
    KsProgram *prog = ks_compile(bench_src, strlen(bench_src), KS_SIDE_CLIENT, &err, NULL, 0, NULL);
    CHECK(prog != NULL, "compile benchmark script");
    if (!prog) return;

    // Round-trip through signed+scrambled KNBC before benchmarking
    static const uint8_t key[16] = "bench-hmac-key!!";
    size_t blen = ks_program_serialize(prog, key, sizeof key, 0xBEEF1337u, NULL, 0);
    uint8_t *bbuf = malloc(blen);
    ks_program_serialize(prog, key, sizeof key, 0xBEEF1337u, bbuf, blen);
    ks_program_free(prog);

    prog = ks_program_verify_and_load(bbuf, blen, key, sizeof key, &err);
    free(bbuf);
    CHECK(prog != NULL, "load benchmark script from KNBC");
    if (!prog) return;

    KsHost host;
    memset(&host, 0, sizeof host);
    host.side = KS_SIDE_CLIENT;
    KsScript *s = ks_script_new(prog, &host, NULL);
    CHECK(s != NULL && !ks_script_failed(s), "init benchmark script");
    if (!s) { ks_program_free(prog); return; }

    const int n_iters = 200000;
    const int n_runs = 20;
    // Per iteration: LOOP, GET_LOCAL i, GET_LOCAL n, LT, JF,
    // GET_LOCAL acc, GET_LOCAL i, NUM 3, MUL, NUM 1, SUB, NUM 2, DIV, ADD, SET_LOCAL acc,
    // GET_LOCAL i, NUM 1, ADD, SET_LOCAL i, JMP = 20 VM ops/iter
    const double ops_per_iter = 20.0;

    // Reference sum: sum_{i=0}^{n-1} (3*i - 1)/2
    double expected = 0.0;
    for (int i = 0; i < n_iters; i++) expected += ((double)i * 3.0 - 1.0) / 2.0;

    KsValue arg = ks_num((double)n_iters);
    KsValue res = ks_undef();

    // Warmup
    CHECK(ks_script_call_hook_value(s, "bench", &arg, 1, &res) == 0, "benchmark warmup");
    CHECK(res.tag == KS_NUM && fabs(res.as.num - expected) < 1e-3, "benchmark result matches reference");

    double t0 = now_sec();
    for (int r = 0; r < n_runs; r++) {
        if (ks_script_call_hook_value(s, "bench", &arg, 1, &res) != 0) {
            CHECK(0, "benchmark run failed");
            break;
        }
    }
    double t1 = now_sec();
    double elapsed = t1 - t0;
    double total_iters = (double)n_iters * (double)n_runs;
    double total_ops = total_iters * ops_per_iter;
    double mops = (elapsed > 0.0) ? (total_ops / elapsed) / 1e6 : 0.0;

    printf("ks_vm benchmark: %d runs x %d iters = %.0f VM ops in %.2f ms (%.2f M ops/sec)\n",
           n_runs, n_iters, total_ops, elapsed * 1000.0, mops);

    ks_script_free(s);
    ks_program_free(prog);
}

int main(void)
{
    test_roundtrip();
    test_security_rejections();
    run_vm_benchmark();
    printf("ks_bytecode_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
