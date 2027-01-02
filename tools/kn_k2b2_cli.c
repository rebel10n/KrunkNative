/*
 * kn_k2b2_cli.c: CLI for K2B2 x86-64 AVX2/BMI2 LZ77 + 4-way tANS codec.
 *
 * Commands:
 *   kn_k2b2 compress [-l N] [--long N] [-T N] [-b MB] <in|-> <out|->
 *   kn_k2b2 decompress [-T N] <in|-> <out|->
 *   kn_k2b2 test [-T N] <in>
 *   kn_k2b2 bench [-l N] [--long N] [-T N] [-b MB] <file>
 */

#define _POSIX_C_SOURCE 200809L

#include "kn_k2b2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage:\n"
        "  %s compress   [-l 1..19] [--long 0|20..27] [--indep] [-T 1..32] [-b KB|MB] <in|-> <out|->\n"
        "  %s decompress [-T 1..32] <in|-> <out|->\n"
        "  %s test       [-T 1..32] <in>\n"
        "  %s bench      [-l 1..19] [--long 0|20..27] [--indep] [-T 1..32] [-b KB|MB] <file>\n"
        "Backend: %s\n",
        prog, prog, prog, prog, kn_k2b2_backend_name());
}

static int parse_block_size(const char *s, uint32_t *out) {
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (!end || end == s || v == 0) return -1;
    if (*end == 'k' || *end == 'K') v *= 1024ul;
    else if (*end == 'm' || *end == 'M') v *= 1024ul * 1024ul;
    else if (*end != '\0') return -1;
    if (v < 65536ul || v > 128ul * 1024ul * 1024ul) return -1;
    *out = (uint32_t)v;
    return 0;
}

static int read_entire_file(const char *path, uint8_t **out_buf, size_t *out_len) {
    FILE *fp = (strcmp(path, "-") == 0) ? stdin : fopen(path, "rb");
    if (!fp) { perror(path); return -1; }
    size_t cap = 65536u, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) { if (fp != stdin) fclose(fp); return -1; }
    for (;;) {
        if (len == cap) {
            size_t ncap = cap * 2u;
            uint8_t *nb = (uint8_t *)realloc(buf, ncap);
            if (!nb) { free(buf); if (fp != stdin) fclose(fp); return -1; }
            buf = nb;
            cap = ncap;
        }
        size_t got = fread(buf + len, 1, cap - len, fp);
        len += got;
        if (got == 0) {
            if (ferror(fp)) { free(buf); if (fp != stdin) fclose(fp); return -1; }
            break;
        }
    }
    if (fp != stdin) fclose(fp);
    *out_buf = buf;
    *out_len = len;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(argv[0]); return 2; }
    const char *cmd = argv[1];
    kn_k2b2_options_t opts;
    kn_k2b2_default_options(&opts);
    opts.threads = 8;

    int i = 2;
    while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) {
            opts.level = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--long") == 0 && i + 1 < argc) {
            opts.long_log = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--indep") == 0) {
            opts.indep_blocks = 1;
        } else if (strcmp(argv[i], "-T") == 0 && i + 1 < argc) {
            opts.threads = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-b") == 0 && i + 1 < argc) {
            if (parse_block_size(argv[++i], &opts.block_size) != 0) {
                fprintf(stderr, "Invalid block size: %s\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
        i++;
    }

    if (strcmp(cmd, "compress") == 0) {
        if (i + 2 != argc) { usage(argv[0]); return 2; }
        uint64_t raw_b = 0, comp_b = 0;
        uint32_t crc = 0;
        double t0 = now_sec();
        int rc = kn_k2b2_compress_file(argv[i], argv[i + 1], &opts, &raw_b, &comp_b, &crc);
        double dt = now_sec() - t0;
        if (rc != KN_K2B2_OK) {
            fprintf(stderr, "k2b2 compress failed: rc=%d\n", rc);
            return 1;
        }
        double mbs = dt > 0 ? ((double)raw_b / (1024.0 * 1024.0)) / dt : 0.0;
        double ratio = comp_b ? (double)raw_b / (double)comp_b : 0.0;
        fprintf(stderr, "K2B2_COMPRESS raw=%llu comp=%llu ratio=%.2fx enc=%.1f MB/s time=%.3fs crc32=0x%08x backend=%s\n",
                (unsigned long long)raw_b, (unsigned long long)comp_b, ratio, mbs, dt, crc, kn_k2b2_backend_name());
        return 0;
    }

    if (strcmp(cmd, "decompress") == 0) {
        if (i + 2 != argc) { usage(argv[0]); return 2; }
        uint64_t raw_b = 0;
        uint32_t crc = 0;
        double t0 = now_sec();
        int rc = kn_k2b2_decompress_file(argv[i], argv[i + 1], opts.threads, &raw_b, &crc);
        double dt = now_sec() - t0;
        if (rc != KN_K2B2_OK) {
            fprintf(stderr, "k2b2 decompress failed: rc=%d\n", rc);
            return 1;
        }
        double mbs = dt > 0 ? ((double)raw_b / (1024.0 * 1024.0)) / dt : 0.0;
        fprintf(stderr, "K2B2_DECOMPRESS raw=%llu dec=%.1f MB/s time=%.3fs crc32=0x%08x backend=%s\n",
                (unsigned long long)raw_b, mbs, dt, crc, kn_k2b2_backend_name());
        return 0;
    }

    if (strcmp(cmd, "test") == 0) {
        if (i + 1 != argc) { usage(argv[0]); return 2; }
        uint8_t *comp = NULL, *raw = NULL;
        size_t comp_len = 0, raw_len = 0;
        if (read_entire_file(argv[i], &comp, &comp_len) != 0) return 1;
        int rc = kn_k2b2_is_stream(comp, comp_len)
            ? kn_k2b2_decompress_buffer_stream(comp, comp_len, &raw, &raw_len, opts.threads)
            : KN_K2B2_ERR_FORMAT;
        if (rc != KN_K2B2_OK) {
            fprintf(stderr, "k2b2 test FAILED: rc=%d\n", rc);
            free(comp);
            return 1;
        }
        uint32_t crc = kn_k2b2_crc32(0, raw, raw_len);
        fprintf(stdout, "K2B2_TEST_OK raw=%zu comp=%zu crc32=0x%08x\n", raw_len, comp_len, crc);
        free(raw);
        free(comp);
        return 0;
    }

    if (strcmp(cmd, "bench") == 0) {
        if (i + 1 != argc) { usage(argv[0]); return 2; }
        uint8_t *raw = NULL;
        size_t raw_len = 0;
        if (read_entire_file(argv[i], &raw, &raw_len) != 0) return 1;
        uint32_t raw_crc = kn_k2b2_crc32(0, raw, raw_len);

        uint8_t *comp = NULL;
        size_t comp_len = 0;
        double t0 = now_sec();
        int rc = kn_k2b2_compress_buffer_stream(raw, raw_len, &comp, &comp_len, &opts);
        double enc_dt = now_sec() - t0;
        if (rc != KN_K2B2_OK) {
            fprintf(stderr, "k2b2 bench compress failed: rc=%d\n", rc);
            free(raw);
            return 1;
        }

        uint8_t *dec = NULL;
        size_t dec_len = 0;
        double t1 = now_sec();
        rc = kn_k2b2_decompress_buffer_stream(comp, comp_len, &dec, &dec_len, opts.threads);
        double dec_dt = now_sec() - t1;
        if (rc != KN_K2B2_OK || dec_len != raw_len || memcmp(raw, dec, raw_len) != 0) {
            fprintf(stderr, "k2b2 bench ROUNDTRIP FAILED: rc=%d dec_len=%zu raw_len=%zu\n",
                    rc, dec_len, raw_len);
            free(dec); free(comp); free(raw);
            return 1;
        }
        uint32_t dec_crc = kn_k2b2_crc32(0, dec, dec_len);
        double raw_mb = (double)raw_len / (1024.0 * 1024.0);
        printf("K2B2_BENCH level=%d long=%d T=%d blk=%u raw=%zu comp=%zu ratio=%.2fx enc=%.1f MB/s (%.3fs) dec=%.1f MB/s (%.3fs) crc=0x%08x==0x%08x backend=%s diff=0\n",
               opts.level, opts.long_log, opts.threads, opts.block_size,
               raw_len, comp_len, comp_len ? (double)raw_len / (double)comp_len : 0.0,
               enc_dt > 0 ? raw_mb / enc_dt : 0.0, enc_dt,
               dec_dt > 0 ? raw_mb / dec_dt : 0.0, dec_dt,
               raw_crc, dec_crc, kn_k2b2_backend_name());
        free(dec);
        free(comp);
        free(raw);
        return 0;
    }

    usage(argv[0]);
    return 2;
}
