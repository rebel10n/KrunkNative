/*
 * services/brain/game_info_fallback.c - loopback fallback to kr-server for VA:/SSS: /game-info lookups.
 *
 * coordinator.krunk.io routes /game-info and /mm/game-info to kn-brain-coord (127.0.0.1:8083),
 * which only tracks ASHBURN* lobbies registered with the brain. kr-server (127.0.0.1:8084) owns
 * VA:* rooms and already proxies ASHBURN* lookups to kn-brain-coord. This fallback lets
 * coordinator.krunk.io answer VA:/SSS: game-info queries with the same 5-tuple.
 */
#include "game_info_fallback.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "knsvc/json.h"

#define KR_SERVER_DEFAULT_ADDR "127.0.0.1:8084"
#define KR_SERVER_TIMEOUT_MS   250

static int is_safe_room_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == ':' || c == '_' || c == '-';
}

int brain_kr_server_is_room_id(const char *game_id) {
    if (!game_id || !game_id[0]) return 0;
    const char *suffix = NULL;
    if (strncasecmp(game_id, "VA:", 3) == 0) suffix = game_id + 3;
    else if (strncasecmp(game_id, "SSS:", 4) == 0) suffix = game_id + 4;
    else return 0;
    if (!suffix[0]) return 0;
    for (const char *p = game_id; *p; p++) {
        if (!is_safe_room_char((unsigned char)*p)) return 0;
    }
    return 1;
}

const char *brain_kr_server_addr(void) {
    const char *env = getenv("KN_KR_SERVER_ADDR");
    if (!env) return KR_SERVER_DEFAULT_ADDR;
    if (!env[0] || strcasecmp(env, "none") == 0) return NULL;
    return env;
}

static int parse_host_port(const char *addr, struct sockaddr_in *sa) {
    const char *colon = strrchr(addr, ':');
    if (!colon || colon == addr || !colon[1]) return -1;
    char host[64];
    size_t hlen = (size_t)(colon - addr);
    if (hlen >= sizeof(host)) return -1;
    memcpy(host, addr, hlen);
    host[hlen] = '\0';
    char *end = NULL;
    long port = strtol(colon + 1, &end, 10);
    if (!end || *end != '\0' || port <= 0 || port > 65535) return -1;
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &sa->sin_addr) != 1) return -1;
    return 0;
}

static int decode_chunked_body(const char *in, size_t in_len, char *out, size_t out_cap) {
    size_t pos = 0, w = 0;
    while (pos < in_len) {
        const char *crlf = NULL;
        for (size_t i = pos; i + 1 < in_len; i++) {
            if (in[i] == '\r' && in[i + 1] == '\n') {
                crlf = in + i;
                break;
            }
        }
        if (!crlf) return -1;
        size_t line_len = (size_t)(crlf - (in + pos));
        char hex[32];
        if (line_len == 0 || line_len >= sizeof(hex)) return -1;
        memcpy(hex, in + pos, line_len);
        hex[line_len] = '\0';
        char *semi = strchr(hex, ';');
        if (semi) *semi = '\0';
        char *end = NULL;
        unsigned long chunk_len = strtoul(hex, &end, 16);
        if (!end || *end != '\0') return -1;
        pos = (size_t)(crlf - in) + 2;
        if (chunk_len == 0) {
            if (w >= out_cap) return -1;
            out[w] = '\0';
            return 0;
        }
        if (pos + chunk_len > in_len || w + chunk_len >= out_cap) return -1;
        memcpy(out + w, in + pos, chunk_len);
        w += chunk_len;
        pos += chunk_len;
        if (pos + 2 <= in_len && in[pos] == '\r' && in[pos + 1] == '\n') pos += 2;
    }
    return -1;
}

static int validate_game_info_tuple(const char *body, const char *game_id) {
    size_t len = strlen(body);
    cJSON *arr = kn_json_parse(body, len);
    if (!arr || !cJSON_IsArray(arr) || cJSON_GetArraySize(arr) < 5) {
        cJSON_Delete(arr);
        return 0;
    }
    const char *ret_id = cJSON_GetStringValue(cJSON_GetArrayItem(arr, 0));
    int ok = 0;
    if (ret_id) {
        if (strcmp(ret_id, game_id) == 0) {
            ok = 1;
        } else {
            /* Legacy SSS:<suffix> resolves to VA:<suffix> on kr-server. */
            const char *want_sfx = strchr(game_id, ':');
            const char *got_sfx = strchr(ret_id, ':');
            if (want_sfx && got_sfx && strcmp(want_sfx, got_sfx) == 0) ok = 1;
        }
    }
    cJSON_Delete(arr);
    return ok;
}

static int header_is_chunked(const char *hdr, size_t hdr_len) {
    const char *p = hdr;
    const char *end = hdr + hdr_len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t line_len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (line_len >= 18 && strncasecmp(p, "Transfer-Encoding:", 18) == 0) {
            for (size_t i = 18; i + 7 <= line_len; i++) {
                if (strncasecmp(p + i, "chunked", 7) == 0) return 1;
            }
        }
        p = nl ? nl + 1 : end;
    }
    return 0;
}

int brain_kr_server_fetch_game_info(const char *addr, const char *game_id, char *out, size_t out_cap) {
    if (!addr || !out || out_cap < 16 || !brain_kr_server_is_room_id(game_id)) return -1;

    struct sockaddr_in sa;
    if (parse_host_port(addr, &sa) != 0) return -1;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (rc < 0) {
        if (errno != EINPROGRESS) {
            close(fd);
            return -1;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        if (poll(&pfd, 1, KR_SERVER_TIMEOUT_MS) <= 0) {
            close(fd);
            return -1;
        }
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 || so_err != 0) {
            close(fd);
            return -1;
        }
    }

    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags);
    struct timeval tv = {.tv_sec = 0, .tv_usec = KR_SERVER_TIMEOUT_MS * 1000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    const char *colon = strchr(game_id, ':');
    char req[512];
    int req_len;
    if (colon) {
        req_len = snprintf(req, sizeof(req),
                           "GET /game-info?game=%.*s%%3A%s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Connection: close\r\n"
                           "Accept: application/json\r\n\r\n",
                           (int)(colon - game_id), game_id, colon + 1, addr);
    } else {
        close(fd);
        return -1;
    }
    if (req_len <= 0 || (size_t)req_len >= sizeof(req)) {
        close(fd);
        return -1;
    }

    size_t sent = 0;
    while (sent < (size_t)req_len) {
        ssize_t n = send(fd, req + sent, (size_t)req_len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            close(fd);
            return -1;
        }
        sent += (size_t)n;
    }

    char raw[16384];
    size_t total = 0;
    while (total < sizeof(raw) - 1) {
        ssize_t n = recv(fd, raw + total, sizeof(raw) - 1 - total, 0);
        if (n > 0) {
            total += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            close(fd);
            return -1;
        }
    }
    close(fd);
    raw[total] = '\0';

    const char *sep = strstr(raw, "\r\n\r\n");
    if (!sep) return -1;
    size_t hdr_len = (size_t)(sep - raw);
    const char *sp = memchr(raw, ' ', hdr_len);
    if (!sp || strncmp(sp + 1, "200", 3) != 0) return -1;

    const char *body = sep + 4;
    size_t body_len = total - (size_t)(body - raw);
    if (header_is_chunked(raw, hdr_len)) {
        if (decode_chunked_body(body, body_len, out, out_cap) != 0) return -1;
    } else {
        if (body_len >= out_cap) return -1;
        memcpy(out, body, body_len);
        out[body_len] = '\0';
    }

    if (!validate_game_info_tuple(out, game_id)) return -1;
    return 0;
}
