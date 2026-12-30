/* The X-Forwarded-For / X-Real-IP trust chain: only a trusted peer may speak for the
 * client, the LAST occurrence of the header wins (a client cannot pin the first one),
 * inside a value the right-most comma separated entry wins, X-Real-IP beats
 * X-Forwarded-For, and only a bare IP literal is accepted. */
#include "kn_test.h"
#include "knsvc/http.h"
#include "knsvc/log.h"
#include "knsvc/loop.h"
#include "net_test_util.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

/* ------------------------------------------------------------------ unit level */

static void unit_forwarded_addr(void) {
    char out[64];

    /* a single valid X-Forwarded-For */
    kn_http_forwarded_addr("203.0.113.7", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "203.0.113.7");

    /* the right-most entry of a multi-entry value */
    kn_http_forwarded_addr("198.51.100.1, 203.0.113.7", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "203.0.113.7");
    kn_http_forwarded_addr("198.51.100.1,203.0.113.7,192.0.2.9", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "192.0.2.9");

    /* X-Real-IP wins over X-Forwarded-For */
    kn_http_forwarded_addr("203.0.113.7", "198.51.100.5", out, sizeof out);
    CHECK_EQ_STR(out, "198.51.100.5");

    /* whitespace around a valid literal is stripped */
    kn_http_forwarded_addr("  203.0.113.7  ", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "203.0.113.7");
    kn_http_forwarded_addr("\t203.0.113.7\t", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "203.0.113.7");
    kn_http_forwarded_addr("198.51.100.1,  203.0.113.7  ", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "203.0.113.7");

    /* an IPv6 literal is a valid entry */
    kn_http_forwarded_addr("2001:db8::1", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "2001:db8::1");
    kn_http_forwarded_addr("198.51.100.1, 2001:db8::1", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "2001:db8::1");
    kn_http_forwarded_addr("::1", NULL, out, sizeof out);
    CHECK_EQ_STR(out, "::1");

    /* a port, a zone id, brackets and any other text are refused */
    const char *bad[] = {
        "203.0.113.7:5678",   /* port */
        "203.0.113.7: 5678",  /* port with a space */
        "fe80::1%eth0",       /* zone id */
        "[::1]",              /* brackets */
        "[2001:db8::1]:443",  /* brackets with a port */
        "not-an-ip",
        "203.0.113",          /* short IPv4 */
        "203.0.113.256",      /* out of range */
        "1.2.3.4.5",          /* too many octets */
        "203.0.113.7/32",     /* prefix */
        "0x7f.0.0.1",         /* hex */
        "2130706433",         /* decimal form of 127.0.0.1 */
        "",
        "   ",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        kn_http_forwarded_addr(bad[i], NULL, out, sizeof out);
        if (out[0]) fprintf(stderr, "xff '%s' accepted as '%s'\n", bad[i], out);
        CHECK_EQ_STR(out, "");
    }
    /* the same refusals for X-Real-IP */
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        kn_http_forwarded_addr(NULL, bad[i], out, sizeof out);
        if (out[0]) fprintf(stderr, "xri '%s' accepted as '%s'\n", bad[i], out);
        CHECK_EQ_STR(out, "");
    }

    /* an unusable X-Real-IP does not fall through to X-Forwarded-For: the value the
     * proxy stamped wins or nothing does, exactly like the old code */
    kn_http_forwarded_addr("203.0.113.7", "198.51.100.5:80", out, sizeof out);
    CHECK_EQ_STR(out, "");

    /* absent headers */
    kn_http_forwarded_addr(NULL, NULL, out, sizeof out);
    CHECK_EQ_STR(out, "");

    /* the trusted peer predicate */
    CHECK(kn_http_peer_is_trusted_proxy("127.0.0.1"));
    CHECK(kn_http_peer_is_trusted_proxy("::1"));
    CHECK(kn_http_peer_is_trusted_proxy("::ffff:127.0.0.1"));
    CHECK(kn_http_peer_is_trusted_proxy("10.1.2.3"));
    CHECK(kn_http_peer_is_trusted_proxy("192.168.1.1"));
    CHECK(kn_http_peer_is_trusted_proxy("172.16.0.1"));
    CHECK(kn_http_peer_is_trusted_proxy("172.31.255.254"));
    CHECK(!kn_http_peer_is_trusted_proxy("172.15.0.1"));
    CHECK(!kn_http_peer_is_trusted_proxy("172.32.0.1"));
    CHECK(!kn_http_peer_is_trusted_proxy("203.0.113.7"));
    CHECK(!kn_http_peer_is_trusted_proxy("8.8.8.8"));
    CHECK(!kn_http_peer_is_trusted_proxy("2001:db8::1"));
    CHECK(!kn_http_peer_is_trusted_proxy(""));
    CHECK(!kn_http_peer_is_trusted_proxy(NULL));
}

/* The two header accessors: the first one is unchanged, the new one takes the last. */
static void unit_last_header(void) {
    kn_http_header h[4];
    kn_http_req req;
    memset(&req, 0, sizeof req);
    memset(h, 0, sizeof h);
    h[0].name = "X-Forwarded-For";
    h[0].value = "1.2.3.4";
    h[1].name = "Host";
    h[1].value = "x";
    h[2].name = "x-forwarded-for"; /* different case: the same header */
    h[2].value = "203.0.113.7";
    h[3].name = "X-Real-IP";
    h[3].value = "198.51.100.5";
    req.headers = h;
    req.header_count = 4;

    /* kn_http_header_get keeps its semantics: the FIRST occurrence */
    CHECK_EQ_STR(kn_http_header_get(&req, "X-Forwarded-For"), "1.2.3.4");
    CHECK_EQ_STR(kn_http_header_get(&req, "x-forwarded-for"), "1.2.3.4");
    /* the new accessor: the LAST occurrence, case-insensitive */
    CHECK_EQ_STR(kn_http_last_header(&req, "X-Forwarded-For"), "203.0.113.7");
    CHECK_EQ_STR(kn_http_last_header(&req, "x-forwarded-for"), "203.0.113.7");
    CHECK_EQ_STR(kn_http_last_header(&req, "X-Real-IP"), "198.51.100.5");
    CHECK(kn_http_last_header(&req, "X-Missing") == NULL);
    CHECK(kn_http_header_get(&req, "X-Missing") == NULL);
}

/* ------------------------------------------------------------------ server level */

static kn_loop *loop;
static int port;
static char seen_ip[64];

static void h_ip(kn_http_req *req, void *ud) {
    snprintf(seen_ip, sizeof seen_ip, "%s", req->remote_addr ? req->remote_addr : "");
    __sync_synchronize();
    kn_http_respond_text(req, 200, "ok");
}

static char resp[4096];

/* Send a request over an already connected socket and wait for the answer. */
static void request_on(int fd, const char *extra) {
    char req[1024];
    snprintf(req, sizeof req, "GET /ip HTTP/1.1\r\nHost: x\r\n%sConnection: close\r\n\r\n", extra);
    send_all(fd, req, strlen(req));
    recv_until(fd, resp, sizeof resp, "ok", 2000);
    __sync_synchronize();
}

/* The header block under test; the caller checks what the server reported. */
static void request_with(const char *extra, const char *expect_ip) {
    int fd = tcp_connect(port);
    if (fd < 0) {
        CHECK(fd >= 0);
        return;
    }
    request_on(fd, extra);
    close(fd);
    if (strcmp(seen_ip, expect_ip) != 0) fprintf(stderr, "headers '%s' -> '%s', expected '%s'\n", extra, seen_ip, expect_ip);
    CHECK_EQ_STR(seen_ip, expect_ip);
}

/* An untrusted peer: a socket whose source address is 127.0.0.2. That is loopback but
 * not the trusted proxy address, so the forwarded headers must be ignored. */
static void untrusted_peer(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        CHECK(fd >= 0);
        return;
    }
    struct sockaddr_in src;
    memset(&src, 0, sizeof src);
    src.sin_family = AF_INET;
    src.sin_addr.s_addr = htonl(0x7F000002); /* 127.0.0.2 */
    if (bind(fd, (struct sockaddr *)&src, sizeof src) != 0) {
        close(fd);
        CHECK(0);
        return;
    }
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port = htons((uint16_t)port);
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&dst, sizeof dst) != 0) {
        close(fd);
        CHECK(0);
        return;
    }
    request_on(fd, "X-Forwarded-For: 203.0.113.7\r\nX-Real-IP: 198.51.100.5\r\n");
    close(fd);
    /* the headers of an untrusted peer are ignored: the peer address is reported */
    CHECK_EQ_STR(seen_ip, "127.0.0.2");
}

/* ------------------------------------------------------------------ client thread */

static void *client_main(void *arg) {
    /* no forwarded headers at all: the peer address */
    request_with("", "127.0.0.1");

    /* a single valid X-Forwarded-For */
    request_with("X-Forwarded-For: 203.0.113.7\r\n", "203.0.113.7");

    /* the spoofed first header must not win over the later real one */
    request_with("X-Forwarded-For: 1.2.3.4\r\nX-Forwarded-For: 203.0.113.7\r\n", "203.0.113.7");
    /* the last occurrence wins, so a spoofed last line is what is believed */
    request_with("X-Forwarded-For: 203.0.113.7\r\nX-Forwarded-For: 1.2.3.4\r\n", "1.2.3.4");

    /* the right-most entry of a multi-entry value */
    request_with("X-Forwarded-For: 198.51.100.1, 203.0.113.7\r\n", "203.0.113.7");
    request_with("X-Forwarded-For: 198.51.100.1, 203.0.113.7, 192.0.2.9\r\n", "192.0.2.9");

    /* X-Real-IP beats X-Forwarded-For */
    request_with("X-Forwarded-For: 203.0.113.7\r\nX-Real-IP: 198.51.100.5\r\n", "198.51.100.5");
    /* the last X-Real-IP occurrence wins too */
    request_with("X-Real-IP: 198.51.100.5\r\nX-Real-IP: 198.51.100.6\r\n", "198.51.100.6");
    /* a spoofed X-Real-IP line does not win over the real one */
    request_with("X-Real-IP: 1.2.3.4\r\nX-Real-IP: 198.51.100.5\r\n", "198.51.100.5");

    /* a port, a zone id and brackets are refused: the peer address stays */
    request_with("X-Forwarded-For: 203.0.113.7:5678\r\n", "127.0.0.1");
    request_with("X-Forwarded-For: fe80::1%eth0\r\n", "127.0.0.1");
    request_with("X-Forwarded-For: [::1]\r\n", "127.0.0.1");
    request_with("X-Real-IP: 203.0.113.7:5678\r\n", "127.0.0.1");

    /* an IPv6 forwarded value */
    request_with("X-Forwarded-For: 2001:db8::1\r\n", "2001:db8::1");

    /* whitespace around the literal is stripped */
    request_with("X-Forwarded-For:   203.0.113.7   \r\n", "203.0.113.7");

    untrusted_peer();

    kn_loop_stop(loop);
    return NULL;
}

/* ------------------------------------------------------------------ main */

int main(void) {
    kn_log_init("test");
    kn_log_set_level(KN_LOG_ERROR);
    unit_forwarded_addr();
    unit_last_header();

    loop = kn_loop_new();
    kn_http_config cfg = {0};
    cfg.host = "127.0.0.1";
    cfg.port = 0;
    cfg.trust_proxy = 1;
    kn_http_server *srv = kn_http_server_new(loop, &cfg);
    kn_http_route(srv, "GET", "/ip", h_ip, NULL);
    CHECK(kn_http_server_listen(srv) == 0);
    port = kn_http_server_port(srv);
    CHECK(port > 0);

    pthread_t th;
    pthread_create(&th, NULL, client_main, NULL);
    kn_timer_id guard = kn_loop_add_timer(loop, 30000, 0, (kn_timer_cb)kn_loop_stop, NULL);
    kn_loop_run(loop);
    pthread_join(th, NULL);
    kn_loop_cancel_timer(loop, guard);
    kn_http_server_free(srv);
    kn_loop_free(loop);
    TEST_DONE("knsvc_forwarded");
}
