#ifndef KN_BRAIN_GAME_INFO_FALLBACK_H
#define KN_BRAIN_GAME_INFO_FALLBACK_H

#include <stddef.h>

/* 1 if game_id names a kr-server room ("VA:<id>" or legacy "SSS:<id>") with safe URL characters. */
int brain_kr_server_is_room_id(const char *game_id);

/* Loopback kr-server host:port from KN_KR_SERVER_ADDR (default "127.0.0.1:8084"); NULL when disabled ("none" or ""). */
const char *brain_kr_server_addr(void);

/* Fetch GET /game-info?game=<id> from kr-server at addr (host:port) with a short timeout.
 * Returns 0 and writes the validated JSON 5-tuple array to out on HTTP 200, else -1. */
int brain_kr_server_fetch_game_info(const char *addr, const char *game_id, char *out, size_t out_cap);

#endif
