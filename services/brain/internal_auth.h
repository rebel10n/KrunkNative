/*
 * services/brain/internal_auth.h - pure decision logic for mm_internal_authorized().
 *
 * Separates authenticated loopback service-to-service upgrades (gameservers arriving
 * through the local reverse proxy on 127.0.0.1 with a valid strong bearer) from
 * unauthenticated, weak-secret, and non-loopback requests so co-located nodes do not
 * share or starve behind the 30/min per-IP auth-attempt bucket.
 */
#ifndef KN_BRAIN_INTERNAL_AUTH_H
#define KN_BRAIN_INTERNAL_AUTH_H

#include <stdint.h>

#include "auth_state.h"

#define MM_INTERNAL_TRIES_PER_MIN 30
#define MM_INTERNAL_MIN_SECRET 16

typedef enum MmInternalAuthResult {
    MM_INTERNAL_AUTH_OK = 0,
    MM_INTERNAL_AUTH_401 = 401,
    MM_INTERNAL_AUTH_403 = 403,
    MM_INTERNAL_AUTH_429 = 429,
} MmInternalAuthResult;

typedef int (*MmSharedLimitFn)(const char *bucket, const char *key, int limit, int window_s, int local_ok);

int mm_addr_is_loopback(const char *addr);
int mm_internal_secret_weak(const char *secret);
MmInternalAuthResult mm_internal_auth_decide(const char *secret, const char *bearer, const char *ip,
                                             int has_proxy_headers, AuthLimiter *tries, uint64_t now_ms,
                                             MmSharedLimitFn shared_limit);

#endif /* KN_BRAIN_INTERNAL_AUTH_H */
