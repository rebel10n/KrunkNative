#ifndef KRUNKNATIVE_KRUNKBOX_H
#define KRUNKNATIVE_KRUNKBOX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct KnKrunkbox KnKrunkbox;

typedef struct KnKrunkboxHttpReq {
    const char *method;
    const char *path;
    const char *query;
    const char *(*get_header)(void *ud, const char *name);
    void *header_ud;
    const uint8_t *body;
    size_t body_len;
    uint64_t now_ms;
} KnKrunkboxHttpReq;

typedef struct KnKrunkboxHttpResp {
    int status;
    char *content_type;
    size_t content_type_cap;
    int (*add_header)(void *ud, const char *line);
    int (*set_body)(void *ud, const void *data, size_t len);
    void *ud;
} KnKrunkboxHttpResp;

/*
 * Initialize krunkbox HTTP handler state.
 * bin_dir resolution: host_arg (if non-empty) -> KN_KRUNKBOX_BIN_DIR -> "/opt/krunkbox/bin".
 * Optional env vars: KN_KRUNKBOX_PROXY_KEY (PEM RSA public key path),
 *                    KN_KRUNKBOX_STRICT_COMPAT (truthy enables strict compat.txt matching).
 */
KnKrunkbox *kn_krunkbox_init(const char *host_arg, char *err, size_t err_cap);

/* Reload cached bundles, compat.txt, cc checksums, and optional proxy key from disk. */
int kn_krunkbox_reload(KnKrunkbox *kb, char *err, size_t err_cap);

/*
 * Handle a krunkbox HTTP request (supports both /beta/<route> and /<route>).
 * Returns 1 if handled, 0 to pass through, -1 on internal error.
 */
int kn_krunkbox_handle_http(KnKrunkbox *kb, const KnKrunkboxHttpReq *req, KnKrunkboxHttpResp *resp);

/* Free all krunkbox resources. */
void kn_krunkbox_free(KnKrunkbox *kb);

/* Self-contained SHA-256 and SHA-512 helpers (exposed for unit tests if needed). */
void kn_kb_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);
void kn_kb_sha512_hex(const uint8_t *data, size_t len, char out_hex[129]);

#ifdef __cplusplus
}
#endif

#endif /* KRUNKNATIVE_KRUNKBOX_H */
