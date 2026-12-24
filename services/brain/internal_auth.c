/*
 * services/brain/internal_auth.c - pure decision logic for mm_internal_authorized().
 */
#include "internal_auth.h"

#include <string.h>

#include "knsvc/crypto.h"

int mm_addr_is_loopback(const char *addr) {
    return addr && (!strncmp(addr, "127.", 4) || !strcmp(addr, "::1") || !strncmp(addr, "::ffff:127.", 11));
}

int mm_internal_secret_weak(const char *secret) {
    return !secret || !strcmp(secret, "kn-dev-secret") || strlen(secret) < MM_INTERNAL_MIN_SECRET;
}

MmInternalAuthResult mm_internal_auth_decide(const char *secret, const char *bearer, const char *ip,
                                             int has_proxy_headers, AuthLimiter *tries, uint64_t now_ms,
                                             MmSharedLimitFn shared_limit) {
    const char *addr = ip ? ip : "";
    const int valid_bearer = secret && secret[0] && bearer && kn_ct_streq(bearer, secret);
    const int weak = mm_internal_secret_weak(secret);

    /* Co-located gameservers all connect via 127.0.0.1 through the local proxy after a brain
     * restart. Charging valid strong loopback bearers against the 30/min per-IP bucket starves
     * node 31+ into a 429 retry loop. Keep the strict limiter on all non-loopback calls, weak
     * secrets, and bad or missing bearer attempts. */
    if (!(valid_bearer && !weak && mm_addr_is_loopback(addr))) {
        const int local_ok = auth_limiter_hit(tries, addr, now_ms);
        const int allowed = shared_limit
                                ? shared_limit("internal_auth", addr, MM_INTERNAL_TRIES_PER_MIN, 60, local_ok)
                                : local_ok;
        if (!allowed) return MM_INTERNAL_AUTH_429;
    }

    if (!valid_bearer) return MM_INTERNAL_AUTH_401;

    /* The development default is public (it is in the repository): it only admits a direct
     * connection from this machine with no proxy headers in between. */
    if (weak && (!mm_addr_is_loopback(addr) || has_proxy_headers)) return MM_INTERNAL_AUTH_403;

    return MM_INTERNAL_AUTH_OK;
}
