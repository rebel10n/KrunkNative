/* Unit test for services/brain/registry.c (v3.1.1 pickBestLobby rules + regions). */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "game_info_fallback.h"
#include "internal_auth.h"
#include "registry.h"
#include "krunker_regions.h" /* the v10.0.3 region table: every id must resolve */

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); g_fail = 1; } } while (0)

static MmNode *add_node(Registry *r, const char *id, const char *region, int custom) {
    char json[256];
    snprintf(json, sizeof(json),
             "{\"nodeId\":\"%s\",\"region\":\"%s\",\"publicHost\":\"h-%s\",\"publicPort\":21015,\"custom\":%s}", id,
             region, id, custom ? "true" : "false");
    cJSON *hello = cJSON_Parse(json);
    MmNode *n = registry_node_hello(r, id, hello, "brainA", "local", 1000);
    cJSON_Delete(hello);
    return n;
}

static void add_lobby(Registry *r, MmNode *n, const char *lid, int players, int max, int cs, const char *v) {
    char json[512];
    snprintf(json, sizeof(json), "[\"%s\",\"%s\",%d,%d,{\"i\":\"Burg\",\"v\":\"%s\",\"cs\":%s,\"modeName\":\"ffa\"}]",
             lid, n->region, players, max, v, cs ? "true" : "false");
    cJSON *t = cJSON_Parse(json);
    CHECK(registry_lobby_upsert(r, n, t) == 0);
    cJSON_Delete(t);
}

static int outdated_aaaa(const MmLobby *l, void *ud) {
    (void) ud;
    const char *c = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(l->tuple, 4), "commit"));
    return c && !strcmp(c, "aaaaaaaaaaaa");
}

/* /mm/ping-list keys are v10 region ids (doc/v10/regions.md): the official client skips any other key
 * (v10.js getRegion: availableRegions), and each KrunkNative node appears under the id it maps to. */
static const char *k_v10_pinged[] = {"de-fra", "us-ca-sv", "au-syd", "jb-hnd", "sgp", "us-nj",
                                      "as-mb", "us-tx", "brz", "me-bhn", "sss", "local"};

static int v10_pinged(const char *id) {
    for (size_t i = 0; i < sizeof(k_v10_pinged) / sizeof(k_v10_pinged[0]); i++) {
        if (!strcmp(id, k_v10_pinged[i])) return 1;
    }
    return 0;
}

static void ping_list_checks(void) {
    static const struct {
        const char *kn, *v10;
    } want[] = {{"SV", "us-ca-sv"}, {"LA", "us-ca-sv"}, {"CH", "us-nj"}, {"VA", "us-nj"}, {"de-fra", "de-fra"}};
    Registry *p = registry_new();
    add_node(p, "CLARA1", "SV", 0);
    add_node(p, "ANGELES1", "LA", 0);
    add_node(p, "CHITOWN1", "CH", 0);
    add_node(p, "ASHBURN1", "VA", 0);
    add_node(p, "FRANK1", "de-fra", 0); /* a v10 id as the region (the federation test's node): listed as itself */
    add_node(p, "NOWHERE1", "XX", 0);   /* no v10 region stands for it: not listed */
    cJSON *o = registry_ping_list(p, NULL, NULL, "http://brain.example:6767", 1);
    CHECK(o != NULL);
    if (!o) {
        registry_free(p);
        return;
    }
    CHECK(cJSON_GetArraySize(o) == 3); /* us-ca-sv, us-nj and de-fra, once each */
    for (const cJSON *k = o->child; k; k = k->next) CHECK(k->string && v10_pinged(k->string));
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        const char *id = registry_v10_region(want[i].kn);
        CHECK(id && !strcmp(id, want[i].v10));
        CHECK(cJSON_GetObjectItemCaseSensitive(o, want[i].v10) != NULL); /* the node is listed under its id */
    }
    CHECK(!cJSON_GetObjectItemCaseSensitive(o, "SV") && !cJSON_GetObjectItemCaseSensitive(o, "CH"));
    CHECK(!cJSON_GetObjectItemCaseSensitive(o, "LA") && !cJSON_GetObjectItemCaseSensitive(o, "VA"));
    CHECK(!cJSON_GetObjectItemCaseSensitive(o, "XX") && registry_v10_region("XX") == NULL);
    const char *host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, "us-nj"));
    CHECK(host && !strcmp(host, "brain.example:6767")); /* no brain.regions entry: the brain's public URL */

    /* registry_lobby_tuple and registry_game_list_pool emit v10 region ("us-nj") for "VA" while keeping gameId */
    MmNode *va_node = registry_node(p, "ASHBURN1");
    CHECK(va_node != NULL);
    if (va_node) {
        add_lobby(p, va_node, "ASHBURN1:abc", 2, 8, 0, "1.0.0");
        const MmLobby *l = registry_lobby_find(p, "ASHBURN1:abc", NULL);
        CHECK(l != NULL);
        if (l) {
            cJSON *tup = registry_lobby_tuple(p, l, 1000);
            CHECK(tup != NULL);
            CHECK(cJSON_IsString(cJSON_GetArrayItem(tup, 0)) && !strcmp(cJSON_GetArrayItem(tup, 0)->valuestring, "ASHBURN1:abc"));
            CHECK(cJSON_IsString(cJSON_GetArrayItem(tup, 1)) && !strcmp(cJSON_GetArrayItem(tup, 1)->valuestring, "us-nj"));
            cJSON_Delete(tup);
        }
        int total = 0;
        cJSON *gl = registry_game_list(p, 1000, &total);
        CHECK(gl != NULL && cJSON_GetArraySize(gl) == 1);
        cJSON *first = cJSON_GetArrayItem(gl, 0);
        CHECK(cJSON_IsString(cJSON_GetArrayItem(first, 1)) && !strcmp(cJSON_GetArrayItem(first, 1)->valuestring, "us-nj"));
        cJSON_Delete(gl);
    }

    /* brain.regions[] ping_host: by the v10 id, else by the KrunkNative code */
    cJSON *regions = cJSON_Parse("[{\"id\":\"us-nj\",\"ping_host\":\"ny.example:6767\"},{\"id\":\"SV\",\"ping_host\":\"sv.example\"}]");
    cJSON *o2 = registry_ping_list(p, NULL, regions, "http://brain.example:6767", 1);
    host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o2, "us-nj"));
    CHECK(host && !strcmp(host, "ny.example:6767"));
    host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o2, "us-ca-sv"));
    CHECK(host && !strcmp(host, "sv.example"));
    cJSON_Delete(o2);
    cJSON_Delete(regions);
    cJSON_Delete(o);
    registry_free(p);
}

/* The four KrunkNative edges, each custom-capable with a lobby with room and spare lobby capacity (a host target;
 * doc/v10/regions.md). */
static Registry *edges_registry(void) {
    Registry *s = registry_new();
    MmNode *clara = add_node(s, "CLARA1", "SV", 1), *angeles = add_node(s, "ANGELES1", "LA", 1);
    MmNode *chi = add_node(s, "CHITOWN1", "CH", 1), *ash = add_node(s, "ASHBURN1", "VA", 1);
    clara->max_lobbies = angeles->max_lobbies = chi->max_lobbies = ash->max_lobbies = 4;
    add_lobby(s, clara, "aaaaa", 3, 8, 0, "1.0");
    add_lobby(s, angeles, "bbbbb", 3, 8, 0, "1.0");
    add_lobby(s, chi, "ccccc", 3, 8, 0, "1.0");
    add_lobby(s, ash, "ddddd", 3, 8, 0, "1.0");
    return s;
}

static int node_is(const MmNode *n, const char *a, const char *b) {
    return n && (!strcmp(n->node_id, a) || (b && b[0] && !strcmp(n->node_id, b)));
}

/* A seek or a host names a region by either id: the KrunkNative code the node announces (SV) or the v10 id
 * the client was given in /mm/ping-list (us-ca-sv). Both sides: the official client (v10 ids) and the native
 * client (its list's ids, or a saved KN code). cross_region is OFF: a hosted region's node is found in its own
 * region, and a region no node serves (de-fra: krunk.io has fewer regions than Krunker) is routed to the
 * nearest hosted one (registry_route_region), never refused. */
static void seek_region_checks(void) {
    static const struct {
        const char *region; /* what the seek asks for */
        const char *node_a, *node_b; /* the nodes that may answer */
        int routed;
    } seeks[] = {
        {"SV", "CLARA1", "", 0},          {"us-ca-sv", "CLARA1", "ANGELES1", 0},
        {"LA", "ANGELES1", "", 0},        {"CH", "CHITOWN1", "", 0},
        {"us-nj", "CHITOWN1", "ASHBURN1", 0}, {"VA", "ASHBURN1", "", 0},
        /* unhosted v10 ids, by great circle: Europe / Middle East / Africa / Brazil -> New York (CH or VA),
         * Asia-Pacific / Hawaii / the US west -> Silicon Valley (SV or LA) */
        {"de-fra", "CHITOWN1", "ASHBURN1", 1}, {"gb-lon", "CHITOWN1", "ASHBURN1", 1}, {"me-bhn", "CHITOWN1", "ASHBURN1", 1},
        {"brz", "CHITOWN1", "ASHBURN1", 1},    {"us-il", "CHITOWN1", "ASHBURN1", 1},  {"af-ct", "CHITOWN1", "ASHBURN1", 1},
        {"au-syd", "CLARA1", "ANGELES1", 1},   {"jb-hnd", "CLARA1", "ANGELES1", 1},   {"sgp", "CLARA1", "ANGELES1", 1},
        {"us-wa", "CLARA1", "ANGELES1", 1},    {"us-ca-la", "CLARA1", "ANGELES1", 1}, {"us-hi", "CLARA1", "ANGELES1", 1},
        /* no place to measure from: the first hosted region (registry order: SV's us-ca-sv) */
        {"local", "CLARA1", "ANGELES1", 1}, {"XX", "CLARA1", "ANGELES1", 1},
    };
    MmPolicy p = {.cross_region = 0, .default_max_players = 8};
    for (size_t i = 0; i < sizeof(seeks) / sizeof(seeks[0]); i++) {
        Registry *s = edges_registry();
        MmPick pick;
        MmPickQuery q = {.region = seeks[i].region, .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        const MmPickError e = registry_pick(s, &p, &q, &pick);
        CHECK(e == MM_PICK_OK && pick.node != NULL);
        if (e == MM_PICK_OK && pick.node) {
            const int ok = node_is(pick.node, seeks[i].node_a, seeks[i].node_b);
            CHECK(ok);
            if (!ok) fprintf(stderr, "  seek %s found %s\n", seeks[i].region, pick.node->node_id);
            CHECK(pick.routed == seeks[i].routed);
            if (!seeks[i].routed) CHECK(!strcmp(pick.region, seeks[i].region));
            else CHECK(!strcmp(pick.region, registry_v10_region(pick.node->region)));
        }
        /* the host of a custom game is routed the same way */
        MmNode *host = registry_pick_host_node(s, seeks[i].region, "brainA", 0, 1, 2000, NULL);
        CHECK(node_is(host, seeks[i].node_a, seeks[i].node_b));
        if (!node_is(host, seeks[i].node_a, seeks[i].node_b)) fprintf(stderr, "  host %s found %s\n", seeks[i].region, host ? host->node_id : "(none)");
        registry_free(s);
    }

    /* every region of the v10.0.3 table resolves with cross_region off (the client's picker offers them all) */
    for (size_t i = 0; i < krunker_region_count(); i++) {
        Registry *s = edges_registry();
        MmPick pick;
        MmPickQuery q = {.region = krunker_region_at(i)->id, .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && pick.node != NULL);
        registry_free(s);
    }

    /* the client's measured pings beat geography: a Frankfurt seek whose Silicon Valley ping is the lowest goes
     * there; an unmeasured (-1) region is skipped; a hosted region is itself whatever the pings say */
    {
        Registry *s = edges_registry();
        cJSON *west = cJSON_Parse("{\"us-ca-sv\":41,\"us-nj\":130}"), *east = cJSON_Parse("{\"us-ca-sv\":-1,\"us-nj\":95}");
        MmPick pick;
        MmPickQuery q = {.region = "de-fra", .pings = west, .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && node_is(pick.node, "CLARA1", "ANGELES1") && pick.routed &&
              !strcmp(pick.region, "us-ca-sv"));
        q.pings = east;
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && node_is(pick.node, "CHITOWN1", "ASHBURN1") && !strcmp(pick.region, "us-nj"));
        q.region = "us-ca-sv";
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && node_is(pick.node, "CLARA1", "ANGELES1") && !pick.routed);
        /* a KN code in the pings (an older client's keys) counts for its node's id */
        cJSON *codes = cJSON_Parse("{\"SV\":20,\"CH\":200}");
        q.region = "de-fra";
        q.pings = codes;
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && node_is(pick.node, "CLARA1", "ANGELES1"));
        char out[MM_ID_MAX];
        CHECK(registry_route_region(s, "de-fra", NULL, NULL, out, sizeof(out)) == 1 && !strcmp(out, "us-nj"));
        CHECK(registry_route_region(s, "us-nj", NULL, NULL, out, sizeof(out)) == 0 && !strcmp(out, "us-nj"));
        CHECK(registry_route_region(s, "", NULL, NULL, out, sizeof(out)) == 0 && !out[0]);
        CHECK(registry_route_region(s, NULL, NULL, NULL, out, sizeof(out)) == 0 && !out[0]);
        CHECK(registry_region_hosted(s, "SV", NULL) && registry_region_hosted(s, "us-nj", NULL) && !registry_region_hosted(s, "de-fra", NULL));
        /* another flavor's node does not host a region for this pool */
        CHECK(!registry_region_hosted(s, "us-nj", "strike"));
        cJSON_Delete(west);
        cJSON_Delete(east);
        cJSON_Delete(codes);
        registry_free(s);
    }
    /* no node at all: nothing to route to, the pick says so (not a crash, not a bogus region) */
    {
        Registry *s = registry_new();
        char out[MM_ID_MAX];
        CHECK(registry_route_region(s, "de-fra", NULL, NULL, out, sizeof(out)) == 0 && !strcmp(out, "de-fra"));
        MmPick pick;
        MmPickQuery q = {.region = "de-fra", .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_NONE);
        registry_free(s);
    }
}

static const char *ping_key(const cJSON *o, const char *id) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, id));
}

/* Kyiv (KV) and Miami (MI) (doc/v10/regions.md "Kyiv and Miami"). KV is listed under de-fra: a de-fra seek finds
 * Kyiv instead of being routed across the Atlantic. MI is listed under us-fl (v10 names it Miami but never pings
 * it) and under the alias us-nj while no node of its own holds us-nj, so official clients still measure it. */
static void kyiv_miami_checks(void) {
    CHECK(registry_v10_region("KV") && !strcmp(registry_v10_region("KV"), "de-fra"));
    CHECK(registry_v10_region("MI") && !strcmp(registry_v10_region("MI"), "us-fl"));
    CHECK(registry_v10_alias("MI") && !strcmp(registry_v10_alias("MI"), "us-nj"));
    CHECK(!registry_v10_alias("KV") && !registry_v10_alias("CH") && !registry_v10_alias(NULL));
    /* Amsterdam (AM) and Johannesburg (JN), 2026-11-13: AM shares de-fra with Kyiv; JN is af-ct (South Africa, a
     * name only) with the pinged alias me-bhn, as Miami */
    CHECK(registry_v10_region("AM") && !strcmp(registry_v10_region("AM"), "de-fra") && !registry_v10_alias("AM"));
    CHECK(registry_v10_region("JN") && !strcmp(registry_v10_region("JN"), "af-ct"));
    CHECK(registry_v10_alias("JN") && !strcmp(registry_v10_alias("JN"), "me-bhn"));
    CHECK(krunker_region("us-fl") && !krunker_region_pinged("us-fl") && krunker_region_pinged("us-nj"));

    /* with the old fleet still up: us-nj is CH's (the alias stays out), us-fl is Miami's own */
    Registry *s = edges_registry();
    MmNode *kyiv = add_node(s, "KYIV1", "KV", 1), *miami = add_node(s, "MIAMI1", "MI", 1);
    kyiv->max_lobbies = miami->max_lobbies = 4;
    add_lobby(s, kyiv, "eeeee", 3, 8, 0, "1.0");
    add_lobby(s, miami, "fffff", 3, 8, 0, "1.0");

    cJSON *regions = cJSON_Parse("[{\"id\":\"MI\",\"ping_host\":\"mia.example\"}]");
    cJSON *o = registry_ping_list(s, NULL, regions, "http://brain.example:6767", 1);
    CHECK(o && cJSON_GetArraySize(o) == 4); /* us-ca-sv, us-nj, de-fra, us-fl */
    CHECK(o && !cJSON_GetObjectItemCaseSensitive(o, "KV") && !cJSON_GetObjectItemCaseSensitive(o, "MI"));
    CHECK(o && ping_key(o, "us-fl") && !strcmp(ping_key(o, "us-fl"), "mia.example"));
    CHECK(o && ping_key(o, "us-nj") && !strcmp(ping_key(o, "us-nj"), "brain.example:6767")); /* CH's, not Miami's */
    cJSON_Delete(o);

    CHECK(registry_region_hosted(s, "de-fra", NULL) && registry_region_hosted(s, "KV", NULL));
    CHECK(registry_region_hosted(s, "MI", NULL) && registry_region_hosted(s, "us-fl", NULL));
    MmPolicy p = {.cross_region = 0, .default_max_players = 8};
    static const struct {
        const char *region, *node_a, *node_b;
        int routed;
    } seeks[] = {
        {"KV", "KYIV1", "", 0},
        {"de-fra", "KYIV1", "", 0}, /* hosted now: Frankfurt is Kyiv's id */
        {"gb-lon", "KYIV1", "", 1}, /* unhosted Europe: nearest hosted is de-fra (Kyiv), no longer New York */
        {"me-bhn", "KYIV1", "", 1},
        {"MI", "MIAMI1", "", 0},
        {"us-fl", "MIAMI1", "", 0},
        {"brz", "MIAMI1", "", 1},   /* Brazil: Miami is nearer than New York */
    };
    for (size_t i = 0; i < sizeof(seeks) / sizeof(seeks[0]); i++) {
        MmPick pick;
        MmPickQuery q = {.region = seeks[i].region, .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        const MmPickError e = registry_pick(s, &p, &q, &pick);
        CHECK(e == MM_PICK_OK && node_is(pick.node, seeks[i].node_a, seeks[i].node_b));
        if (e == MM_PICK_OK && !node_is(pick.node, seeks[i].node_a, seeks[i].node_b))
            fprintf(stderr, "  seek %s found %s\n", seeks[i].region, pick.node ? pick.node->node_id : "(none)");
        CHECK(e == MM_PICK_OK && pick.routed == seeks[i].routed);
    }
    /* us-nj is CH's and VA's, and Miami's alias: a New York seek may land on any of the three */
    {
        MmPick pick;
        MmPickQuery q = {.region = "us-nj", .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(s, &p, &q, &pick) == MM_PICK_OK && !pick.routed &&
              (node_is(pick.node, "CHITOWN1", "ASHBURN1") || node_is(pick.node, "MIAMI1", NULL)));
    }
    registry_free(s);

    /* after the cutover, Miami and Kyiv alone: Miami also holds us-nj, with its own host */
    s = registry_new();
    add_node(s, "MIAMI1", "MI", 0);
    add_node(s, "KYIV1", "KV", 0);
    cJSON *ny = cJSON_Parse("[{\"id\":\"us-nj\",\"ping_host\":\"ny.example\"},{\"id\":\"MI\",\"ping_host\":\"mia.example\"}]");
    o = registry_ping_list(s, NULL, ny, "http://brain.example:6767", 1);
    CHECK(o && cJSON_GetArraySize(o) == 3); /* us-fl, de-fra, then the alias us-nj */
    CHECK(o && ping_key(o, "us-fl") && !strcmp(ping_key(o, "us-fl"), "mia.example"));
    CHECK(o && ping_key(o, "us-nj") && !strcmp(ping_key(o, "us-nj"), "mia.example")); /* Miami's, not us-nj's entry */
    CHECK(o && o->child && !strcmp(o->child->string, "us-fl")); /* the primary first */
    cJSON_Delete(o);
    o = registry_ping_list(s, NULL, ny, "http://brain.example:6767", 0); /* the native client: no alias */
    CHECK(o && cJSON_GetArraySize(o) == 2 && !cJSON_GetObjectItemCaseSensitive(o, "us-nj"));
    cJSON_Delete(o);
    cJSON_Delete(ny);

    CHECK(registry_region_hosted(s, "us-nj", NULL)); /* the official client's New York seek finds Miami */
    char out[32];
    CHECK(registry_route_region(s, "us-nj", NULL, NULL, out, sizeof(out)) == 0 && !strcmp(out, "us-nj"));
    /* an official client measured Miami under the alias: a Singapore seek (unhosted) goes to the lower ping */
    cJSON *pings = cJSON_Parse("{\"us-nj\":40,\"de-fra\":190}");
    CHECK(registry_route_region(s, "sgp", NULL, pings, out, sizeof(out)) == 1 && !strcmp(out, "us-fl"));
    cJSON_Delete(pings);
    pings = cJSON_Parse("{\"us-nj\":240,\"de-fra\":60}");
    CHECK(registry_route_region(s, "sgp", NULL, pings, out, sizeof(out)) == 1 && !strcmp(out, "de-fra"));
    cJSON_Delete(pings);
    registry_free(s);
    cJSON_Delete(regions);
}

typedef struct KrStubCtx {
    int listen_fd;
    int served;
} KrStubCtx;

static void *kr_stub_thread(void *arg) {
    KrStubCtx *ctx = arg;
    for (int i = 0; i < 3; i++) {
        int cfd = accept(ctx->listen_fd, NULL, NULL);
        if (cfd < 0) break;
        char req[1024];
        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n > 0) {
            req[n] = '\0';
            ctx->served++;
            const char *resp;
            if (strstr(req, "GET /game-info?game=VA%3Afyz64 ") ||
                strstr(req, "GET /game-info?game=SSS%3Afyz64 ")) {
                resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                       "[\"VA:fyz64\",\"us-nj\",0,8,{\"c\":0,\"m\":0,\"g\":0,\"cm\":0,\"i\":\"Burg\",\"v\":\"0QqL4WfzFekBNWPZM9Pkjy5yhF6y0ZOP\"}]";
            } else {
                resp = "HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
                       "{\"error\":\"not found\"}";
            }
            (void)send(cfd, resp, strlen(resp), 0);
        }
        close(cfd);
    }
    return NULL;
}

static void kr_server_game_info_fallback_checks(void) {
    /* Room ID classification and injection guard */
    CHECK(brain_kr_server_is_room_id("VA:fyz64"));
    CHECK(brain_kr_server_is_room_id("va:fyz64"));
    CHECK(brain_kr_server_is_room_id("SSS:fyz64"));
    CHECK(!brain_kr_server_is_room_id("ASHBURN1:abc"));
    CHECK(!brain_kr_server_is_room_id("BOGUS:123"));
    CHECK(!brain_kr_server_is_room_id("VA:"));
    CHECK(!brain_kr_server_is_room_id("VA:a\r\nb"));
    CHECK(!brain_kr_server_is_room_id(""));
    CHECK(!brain_kr_server_is_room_id(NULL));

    /* Addr env override */
    unsetenv("KN_KR_SERVER_ADDR");
    const char *def_addr = brain_kr_server_addr();
    CHECK(def_addr && strcmp(def_addr, "127.0.0.1:8084") == 0);
    setenv("KN_KR_SERVER_ADDR", "none", 1);
    CHECK(brain_kr_server_addr() == NULL);
    setenv("KN_KR_SERVER_ADDR", "127.0.0.1:9999", 1);
    CHECK(brain_kr_server_addr() && strcmp(brain_kr_server_addr(), "127.0.0.1:9999") == 0);
    unsetenv("KN_KR_SERVER_ADDR");

    /* Loopback stub reproducing coordinator -> kr-server fallback for VA:/SSS: rooms */
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(lfd >= 0);
    if (lfd < 0) return;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    CHECK(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    CHECK(listen(lfd, 4) == 0);
    socklen_t slen = sizeof(sa);
    CHECK(getsockname(lfd, (struct sockaddr *)&sa, &slen) == 0);
    char addr[64];
    snprintf(addr, sizeof(addr), "127.0.0.1:%u", (unsigned)ntohs(sa.sin_port));

    KrStubCtx ctx = {.listen_fd = lfd, .served = 0};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, kr_stub_thread, &ctx) == 0);

    char buf[1024];
    /* Non-kr-server room IDs must never connect to kr-server */
    CHECK(brain_kr_server_fetch_game_info(addr, "ASHBURN1:abc", buf, sizeof(buf)) == -1);
    CHECK(brain_kr_server_fetch_game_info(addr, "BOGUS:123", buf, sizeof(buf)) == -1);
    CHECK(ctx.served == 0);

    /* VA:fyz64 returns the 5-tuple JSON from kr-server */
    CHECK(brain_kr_server_fetch_game_info(addr, "VA:fyz64", buf, sizeof(buf)) == 0);
    CHECK(strstr(buf, "\"VA:fyz64\"") != NULL && strstr(buf, "\"us-nj\"") != NULL);

    /* Legacy SSS:fyz64 alias resolves to VA:fyz64 tuple */
    CHECK(brain_kr_server_fetch_game_info(addr, "SSS:fyz64", buf, sizeof(buf)) == 0);
    CHECK(strstr(buf, "\"VA:fyz64\"") != NULL);

    /* Missing VA room returns -1 so brain emits 404 InvalidGameId */
    CHECK(brain_kr_server_fetch_game_info(addr, "VA:missing", buf, sizeof(buf)) == -1);

    pthread_join(th, NULL);
    close(lfd);
    CHECK(ctx.served == 3);
}

static void internal_auth_rate_limit_checks(void) {
    const char *strong = "0123456789abcdef0123456789abcdef";
    const char *bad = "wrong-secret-0123456789abcdef012";
    AuthLimiter *tries = auth_limiter_new(MM_INTERNAL_TRIES_PER_MIN, 60000);
    CHECK(tries != NULL);

    /* 64 (> 47) simultaneous authenticated internal upgrades from 127.0.0.1 all succeed. */
    for (int i = 0; i < 64; i++) {
        CHECK(mm_internal_auth_decide(strong, strong, "127.0.0.1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_OK);
    }
    /* IPv6 and IPv4-mapped loopback behave identically. */
    for (int i = 0; i < 47; i++) {
        CHECK(mm_internal_auth_decide(strong, strong, "::1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_OK);
        CHECK(mm_internal_auth_decide(strong, strong, "::ffff:127.0.0.1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_OK);
    }

    /* A flood of unauthenticated/bad-bearer requests from 127.0.0.1 still hits 429 after 30. */
    for (int i = 0; i < MM_INTERNAL_TRIES_PER_MIN; i++) {
        CHECK(mm_internal_auth_decide(strong, bad, "127.0.0.1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_401);
    }
    for (int i = 0; i < 10; i++) {
        CHECK(mm_internal_auth_decide(strong, bad, "127.0.0.1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_429);
    }

    /* Even while the 127.0.0.1 bad-auth bucket is saturated, 47 valid loopback upgrades succeed. */
    for (int i = 0; i < 47; i++) {
        CHECK(mm_internal_auth_decide(strong, strong, "127.0.0.1", 1, tries, 1000, NULL) == MM_INTERNAL_AUTH_OK);
    }

    /* Non-loopback requests with even a valid bearer remain rate-limited at 30/min per IP. */
    for (int i = 0; i < MM_INTERNAL_TRIES_PER_MIN; i++) {
        CHECK(mm_internal_auth_decide(strong, strong, "203.0.113.10", 0, tries, 1000, NULL) == MM_INTERNAL_AUTH_OK);
    }
    for (int i = 0; i < 5; i++) {
        CHECK(mm_internal_auth_decide(strong, strong, "203.0.113.10", 0, tries, 1000, NULL) == MM_INTERNAL_AUTH_429);
    }

    /* Weak secrets remain gated (403 on proxy headers) and rate-limited at 30/min. */
    AuthLimiter *weak_tries = auth_limiter_new(MM_INTERNAL_TRIES_PER_MIN, 60000);
    for (int i = 0; i < MM_INTERNAL_TRIES_PER_MIN; i++) {
        CHECK(mm_internal_auth_decide("kn-dev-secret", "kn-dev-secret", "127.0.0.1", 1, weak_tries, 1000, NULL) ==
              MM_INTERNAL_AUTH_403);
    }
    CHECK(mm_internal_auth_decide("kn-dev-secret", "kn-dev-secret", "127.0.0.1", 1, weak_tries, 1000, NULL) ==
          MM_INTERNAL_AUTH_429);
    auth_limiter_free(weak_tries);
    auth_limiter_free(tries);
}

int main(void) {
    ping_list_checks();
    seek_region_checks();
    kyiv_miami_checks();
    Registry *r = registry_new();
    MmPolicy p = {.cross_region = 1, .default_max_players = 8};
    MmPick pick;

    MmPickQuery q0 = {.region = "us-nj", .auto_change = 1, .now_ms = 2000};
    CHECK(registry_pick(r, &p, &q0, &pick) == MM_PICK_NONE);

    MmNode *a = add_node(r, "NY", "us-nj", 0);
    MmNode *b = add_node(r, "NY2", "us-nj", 1);
    MmNode *c = add_node(r, "FRA", "de-fra", 1);
    CHECK(a && b && c);
    CHECK(!registry_valid_node_id("bad:id"));
    add_lobby(r, a, "aaaaa", 3, 8, 0, "1.0");
    add_lobby(r, b, "bbbbb", 5, 8, 0, "1.0");
    add_lobby(r, c, "ccccc", 7, 8, 0, "1.0");
    add_lobby(r, c, "custm", 1, 8, 1, "1.0");

    /* namespacing */
    MmNode *owner = NULL;
    MmLobby *l = registry_lobby(r, "NY:aaaaa", &owner);
    CHECK(l && owner == a && !strcmp(l->local_id, "aaaaa"));
    CHECK(!strcmp(cJSON_GetArrayItem(l->tuple, 0)->valuestring, "NY:aaaaa"));

    /* most populated with room in the region */
    CHECK(registry_pick(r, &p, &q0, &pick) == MM_PICK_OK && pick.lobby == registry_lobby(r, "NY2:bbbbb", NULL));
    /* region de-fra: the public one, never the custom */
    MmPickQuery qf = {.region = "de-fra", .auto_change = 1, .now_ms = 2000};
    CHECK(registry_pick(r, &p, &qf, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "FRA:ccccc"));
    /* reservations count: fill FRA:ccccc */
    registry_reserve(r, "j1", "FRA:ccccc", 5000);
    CHECK(registry_pick(r, &p, &qf, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY2:bbbbb")); /* cross region */
    p.cross_region = 0;
    CHECK(registry_pick(r, &p, &qf, &pick) == MM_PICK_NONE);
    p.cross_region = 1;
    registry_expire(r, 6000);
    MmPickQuery qf2 = {.region = "de-fra", .auto_change = 1, .now_ms = 6000};
    CHECK(registry_pick(r, &p, &qf2, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "FRA:ccccc"));

    /* excludeGame (v10 Quick Match): another lobby with room first (cross region included), the
     * excluded one only when nothing else has room */
    MmPickQuery qx = {.region = "us-nj", .auto_change = 1, .now_ms = 6000, .exclude_game = "NY2:bbbbb"};
    CHECK(registry_pick(r, &p, &qx, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa"));
    qx.exclude_game = "NY:aaaaa";
    CHECK(registry_pick(r, &p, &qx, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY2:bbbbb"));
    MmPickQuery qxf = {.region = "de-fra", .auto_change = 1, .now_ms = 6000, .exclude_game = "FRA:ccccc"};
    CHECK(registry_pick(r, &p, &qxf, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY2:bbbbb"));
    p.cross_region = 0;
    /* the excluded lobby is the only one with room in the region: never answered, NoOtherLobby */
    CHECK(registry_pick(r, &p, &qxf, &pick) == MM_PICK_NO_OTHER_LOBBY);
    p.cross_region = 1;
    /* excludeRecent (the lobbies before it, recent_lobbies.h): skipped too, so F4 never bounces
     * between the last two; when nothing else has room they come back before the one it leaves */
    MmPickQuery qr = {.region = "us-nj", .auto_change = 1, .now_ms = 6000, .exclude_game = "NY2:bbbbb", .exclude_recent = "NY:aaaaa"};
    CHECK(registry_pick(r, &p, &qr, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "FRA:ccccc"));
    qr.exclude_recent = "FRA:ccccc,NY:aaaaa";
    CHECK(registry_pick(r, &p, &qr, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa")); /* a recent one, not the current */
    qr.exclude_recent = "NY:aaaa,Y:aaaaa,"; /* whole ids only */
    CHECK(registry_pick(r, &p, &qr, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa"));
    MmPickQuery qr2 = {.region = "de-fra", .auto_change = 1, .now_ms = 6000, .exclude_recent = "FRA:ccccc"}; /* no excludeGame */
    CHECK(registry_pick(r, &p, &qr2, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY2:bbbbb"));
    p.cross_region = 0;
    CHECK(registry_pick(r, &p, &qr2, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "FRA:ccccc")); /* the only one */
    p.cross_region = 1;

    /* requested game */
    MmPickQuery qg = {.region = "us-nj", .game_id = "FRA:custm", .auto_change = 0, .now_ms = 2000};
    CHECK(registry_pick(r, &p, &qg, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "FRA:custm") && !pick.changed);
    MmPickQuery qbad = {.region = "us-nj", .game_id = "NOPE:x", .auto_change = 0, .now_ms = 2000};
    CHECK(registry_pick(r, &p, &qbad, &pick) == MM_PICK_INVALID_GAME);
    qbad.auto_change = 1;
    CHECK(registry_pick(r, &p, &qbad, &pick) == MM_PICK_OK && pick.changed);
    add_lobby(r, a, "fulll", 8, 8, 0, "1.0");
    MmPickQuery qfull = {.region = "us-nj", .game_id = "NY:fulll", .auto_change = 0, .now_ms = 2000};
    CHECK(registry_pick(r, &p, &qfull, &pick) == MM_PICK_GAME_FULL);
    qfull.force = 1;
    CHECK(registry_pick(r, &p, &qfull, &pick) == MM_PICK_OK);

    /* mode caps + soft cap */
    cJSON *caps = cJSON_Parse("{\"FFA\":5}");
    p.mode_caps = caps;
    CHECK(registry_pick(r, &p, &q0, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa"));
    p.mode_caps = NULL;
    cJSON_Delete(caps);
    p.soft_cap = 4;
    CHECK(registry_pick(r, &p, &q0, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa"));
    p.soft_cap = 0;

    /* version filter */
    MmPickQuery qv = {.region = "us-nj", .auto_change = 1, .version = "9.9", .now_ms = 2000};
    CHECK(registry_pick(r, &p, &qv, &pick) == MM_PICK_NO_MATCH);

    /* draining nodes are skipped */
    b->draining = 1;
    CHECK(registry_pick(r, &p, &q0, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "NY:aaaaa"));
    b->draining = 0;

    /* host target: custom-capable with spare capacity, own brain first */
    MmNode *h = registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 2000, NULL);
    CHECK(h == NULL); /* NY2 has a lobby with players and max_lobbies 1; NY is not custom */
    registry_lobby_remove(r, b, "bbbbb");
    h = registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 2000, NULL);
    CHECK(h == b);
    add_lobby(r, b, "bbbbb", 0, 8, 0, "1.0");
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 2000, NULL) == b); /* idle lobby */
    registry_reserve(r, "j2", "NY2:bbbbb", 3000);
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 2000, NULL) == NULL); /* seat in flight */
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 3500, NULL) == b);

    /* a Host Game in flight or answered but not listed yet takes the node's slot (MmNode.host_hold_*): two
     * near-simultaneous host-games, or one before another brain persists the new lobby, never get the same
     * idle node (federation_test "second host-game ... -> 503") */
    registry_host_hold(b, 9000);
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 3500, NULL) == NULL); /* in flight */
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 9500, NULL) == b);    /* hold expired */
    registry_host_hold(b, 9000);
    registry_host_release(b); /* the host failed: free at once */
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 3500, NULL) == b);
    registry_host_hosted(b, "NY2:ccccc", 3500 + MM_HOST_HOLD_MS);
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 4000, NULL) == NULL); /* hosted, not listed yet */
    registry_lobby_remove(r, b, "bbbbb");
    add_lobby(r, b, "ccccc", 0, 8, 1, "1.0"); /* the node lists the hosted custom game: busy on its own */
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 4000, NULL) == NULL);
    registry_lobby_remove(r, b, "ccccc");
    add_lobby(r, b, "bbbbb", 0, 8, 0, "1.0"); /* the custom game ended: the listed game cleared the hold */
    CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 4000, NULL) == b);
    {
        /* a node with room for more lobbies keeps hosting while one host is pending */
        const int max = b->max_lobbies;
        b->max_lobbies = 3;
        registry_host_hold(b, 9000);
        CHECK(registry_pick_host_node(r, "us-nj", "brainA", 1, 0, 4000, NULL) == b);
        registry_host_release(b);
        b->max_lobbies = max;
    }

    /* online_mode + password protected nodes (hello.onlineMode / hello.password) */
    {
        Registry *o = registry_new();
        MmPolicy po = {.cross_region = 1, .default_max_players = 8};
        cJSON *h1 = cJSON_Parse("{\"region\":\"us-nj\",\"publicHost\":\"chitown-1\",\"publicPort\":21015,"
                                "\"custom\":true,\"onlineMode\":1}");
        cJSON *h2 = cJSON_Parse("{\"region\":\"us-nj\",\"publicHost\":\"chitown-2\",\"publicPort\":21016,\"custom\":true}");
        cJSON *h3 = cJSON_Parse("{\"region\":\"us-nj\",\"publicHost\":\"chitown-3\",\"publicPort\":21017,"
                                "\"custom\":true,\"onlineMode\":0,\"password\":true}");
        MmNode *on = registry_node_hello(o, "CHITOWN1", h1, "brainA", "local", 1000);
        MmNode *off = registry_node_hello(o, "CHITOWN2", h2, "brainA", "local", 1000); /* old server_bin: no field */
        MmNode *pw = registry_node_hello(o, "CHITOWN3", h3, "brainA", "local", 1000);
        cJSON_Delete(h1);
        cJSON_Delete(h2);
        cJSON_Delete(h3);
        CHECK(on && on->online_mode && off && !off->online_mode && pw && pw->password);
        add_lobby(o, on, "onl", 6, 8, 0, "1.0");  /* the most populated: an authed player's pick */
        add_lobby(o, off, "off", 2, 8, 0, "1.0");
        add_lobby(o, pw, "pwd", 7, 8, 0, "1.0");  /* fuller still, but password protected */
        MmLobby *lon = registry_lobby(o, "CHITOWN1:onl", NULL);
        CHECK(lon && lon->online_mode && registry_lobby_needs_account(on, lon));
        CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(lon->tuple, 4), "onlineMode"))); /* federated */

        MmPickQuery guest = {.region = "us-nj", .auto_change = 1, .now_ms = 2000};
        MmPickQuery authed = {.region = "us-nj", .auto_change = 1, .authed = 1, .now_ms = 2000};
        /* a guest is never routed to an online_mode node, whatever the population */
        for (int i = 0; i < 4; i++) {
            CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_OK && pick.node == off);
            registry_reserve(o, i == 0 ? "g0" : i == 1 ? "g1" : i == 2 ? "g2" : "g3", "CHITOWN2:off", 9000);
        }
        CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_OK && pick.node == off); /* 6/8 taken */
        registry_reserve(o, "g4", "CHITOWN2:off", 9000);
        registry_reserve(o, "g5", "CHITOWN2:off", 9000);
        CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_NONE); /* off full: not into onl / pwd */
        registry_expire(o, 9500);
        /* an authed player can be: the most populated eligible lobby, never the password one */
        CHECK(registry_pick(o, &po, &authed, &pick) == MM_PICK_OK && pick.node == on && !strcmp(pick.lobby->game_id, "CHITOWN1:onl"));
        /* requested online lobby: the authed player gets it, a guest is moved or refused */
        MmPickQuery gq = {.region = "us-nj", .game_id = "CHITOWN1:onl", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(o, &po, &gq, &pick) == MM_PICK_ACCOUNT_REQUIRED);
        gq.auto_change = 1;
        CHECK(registry_pick(o, &po, &gq, &pick) == MM_PICK_OK && pick.node == off && pick.changed);
        gq.authed = 1;
        gq.auto_change = 0;
        CHECK(registry_pick(o, &po, &gq, &pick) == MM_PICK_OK && pick.node == on && !pick.changed);
        /* the password lobby only by id */
        MmPickQuery pq = {.region = "us-nj", .game_id = "CHITOWN3:pwd", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(o, &po, &pq, &pick) == MM_PICK_OK && pick.node == pw);
        /* pr in the lobby meta (sv_password set later) also protects */
        off->password = 0;
        cJSON *t = cJSON_Parse("[\"off\",\"us-nj\",2,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"pr\":true}]");
        registry_lobby_upsert(o, off, t);
        cJSON_Delete(t);
        CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_NONE);
        /* a private game (v7 host config "private") too */
        t = cJSON_Parse("[\"off\",\"us-nj\",2,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"private\":true}]");
        registry_lobby_upsert(o, off, t);
        cJSON_Delete(t);
        CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_NONE);
        add_lobby(o, off, "off", 2, 8, 0, "1.0");
        /* remote copy (federation): the flag comes from the tuple meta only */
        registry_remote_begin(o);
        MmNode *rem = registry_remote_node(o, "CLARA1");
        CHECK(rem != NULL);
        snprintf(rem->region, sizeof(rem->region), "us-nj");
        cJSON *rt = cJSON_Parse("[\"CLARA1:x\",\"us-nj\",7,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"onlineMode\":true}]");
        CHECK(registry_lobby_upsert(o, rem, rt) == 0);
        cJSON_Delete(rt);
        registry_remote_end(o);
        CHECK(registry_pick(o, &po, &guest, &pick) == MM_PICK_OK && pick.node == off);
        CHECK(registry_pick(o, &po, &authed, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "CLARA1:x"));
        /* hosting: never on a password node; online_mode nodes for signed-in hosts only */
        registry_lobby_remove(o, on, "onl");
        registry_lobby_remove(o, off, "off");
        registry_lobby_remove(o, pw, "pwd");
        CHECK(registry_pick_host_node(o, "us-nj", "brainA", 1, 0, 2000, NULL) == off);
        registry_node_remove(o, "CHITOWN2");
        CHECK(registry_pick_host_node(o, "us-nj", "brainA", 1, 0, 2000, NULL) == NULL);
        CHECK(registry_pick_host_node(o, "us-nj", "brainA", 1, 1, 2000, NULL) == on);
        /* an old server_bin reconnecting with the same id drops back to offline */
        cJSON *h1b = cJSON_Parse("{\"region\":\"us-nj\",\"publicHost\":\"chitown-1\",\"publicPort\":21015}");
        CHECK(registry_node_hello(o, "CHITOWN1", h1b, "brainA", "local", 3000) == on && !on->online_mode);
        cJSON_Delete(h1b);
        registry_free(o);
    }

    /* ci-release: protocol majors never cross (meta.proto, ?proto=), outdated lobbies lose ties */
    {
        Registry *v = registry_new();
        MmPolicy pv = {.cross_region = 1, .default_max_players = 8};
        MmNode *n1 = add_node(v, "EDGE1", "CH", 0);
        MmNode *n2 = add_node(v, "EDGE2", "CH", 0);
        MmNode *n3 = add_node(v, "EDGE3", "CH", 0);
        cJSON *t1 = cJSON_Parse("[\"old\",\"CH\",6,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"proto\":\"1.3\",\"commit\":\"aaaaaaaaaaaa\"}]");
        cJSON *t2 = cJSON_Parse("[\"new\",\"CH\",2,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"proto\":\"1.3\",\"commit\":\"bbbbbbbbbbbb\"}]");
        cJSON *t3 = cJSON_Parse("[\"two\",\"CH\",7,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"proto\":\"2.0\"}]");
        CHECK(registry_lobby_upsert(v, n1, t1) == 0 && registry_lobby_upsert(v, n2, t2) == 0 && registry_lobby_upsert(v, n3, t3) == 0);
        cJSON_Delete(t1);
        cJSON_Delete(t2);
        cJSON_Delete(t3);
        CHECK(registry_lobby(v, "EDGE3:two", NULL)->proto_major == 2);
        /* a 1.x client: never the 2.0 lobby although it is the fullest */
        MmPickQuery q1 = {.region = "CH", .auto_change = 1, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(v, &pv, &q1, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "EDGE1:old"));
        /* outdated EDGE1 (commit aaaa...) loses to the up-to-date one even with fewer players */
        q1.outdated = outdated_aaaa;
        CHECK(registry_pick(v, &pv, &q1, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "EDGE2:new"));
        /* only outdated lobbies left with room: still matched (preference, not exclusion) */
        registry_lobby_remove(v, n2, "new");
        CHECK(registry_pick(v, &pv, &q1, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "EDGE1:old"));
        /* asking for the 2.0 lobby by id */
        MmPickQuery qid = {.region = "CH", .game_id = "EDGE3:two", .auto_change = 0, .now_ms = 2000, .proto_major = 1};
        CHECK(registry_pick(v, &pv, &qid, &pick) == MM_PICK_INCOMPATIBLE);
        qid.auto_change = 1;
        CHECK(registry_pick(v, &pv, &qid, &pick) == MM_PICK_OK && pick.changed && !strcmp(pick.lobby->game_id, "EDGE1:old"));
        /* only incompatible lobbies: no match */
        registry_lobby_remove(v, n1, "old");
        CHECK(registry_pick(v, &pv, &q1, &pick) == MM_PICK_NO_MATCH);
        /* a 2.x client, and no client protocol (0 = any) */
        MmPickQuery q2 = {.region = "CH", .auto_change = 1, .now_ms = 2000, .proto_major = 2};
        CHECK(registry_pick(v, &pv, &q2, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "EDGE3:two"));
        MmPickQuery qany = {.region = "CH", .auto_change = 1, .now_ms = 2000};
        CHECK(registry_pick(v, &pv, &qany, &pick) == MM_PICK_OK);
        registry_free(v);
    }

    /* Krunker v10.0.3 is the only version: quick join (?ruleset=v10 or none) skips a lobby that
     * announces another one (a version-toggle server on v7.1.4); one that announces none is fine;
     * by id any lobby joins */
    {
        Registry *v = registry_new();
        MmPolicy pv = {.cross_region = 1, .default_max_players = 8};
        MmNode *n1 = add_node(v, "RS1", "CH", 0);
        MmNode *n2 = add_node(v, "RS2", "CH", 0);
        cJSON *t1 = cJSON_Parse("[\"seven\",\"CH\",6,8,{\"i\":\"Burg\",\"cs\":false,\"ruleset\":\"v7\"}]");
        cJSON *t2 = cJSON_Parse("[\"ten\",\"CH\",2,8,{\"i\":\"Burg\",\"cs\":false,\"ruleset\":\"v10\"}]");
        CHECK(registry_lobby_upsert(v, n1, t1) == 0 && registry_lobby_upsert(v, n2, t2) == 0);
        cJSON_Delete(t1);
        cJSON_Delete(t2);
        CHECK(!strcmp(registry_lobby(v, "RS1:seven", NULL)->ruleset, "v7") && !strcmp(registry_lobby(v, "RS2:ten", NULL)->ruleset, "v10"));
        MmPickQuery qnone = {.region = "CH", .auto_change = 1, .now_ms = 2000};
        CHECK(registry_pick(v, &pv, &qnone, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "RS2:ten")); /* no ?ruleset= = v10 */
        MmPickQuery q10 = {.region = "CH", .auto_change = 1, .now_ms = 2000, .ruleset = "v10"};
        CHECK(registry_pick(v, &pv, &q10, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "RS2:ten"));
        MmPickQuery qid = {.region = "CH", .game_id = "RS1:seven", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(v, &pv, &qid, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "RS1:seven"));
        registry_lobby_remove(v, n2, "ten");
        CHECK(registry_pick(v, &pv, &q10, &pick) == MM_PICK_NO_MATCH); /* only a v7 lobby left */
        cJSON *t3 = cJSON_Parse("[\"old\",\"CH\",1,8,{\"i\":\"Burg\",\"cs\":false}]");
        CHECK(registry_lobby_upsert(v, n2, t3) == 0);
        cJSON_Delete(t3);
        CHECK(!registry_lobby(v, "RS2:old", NULL)->ruleset[0]);
        CHECK(registry_pick(v, &pv, &q10, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "RS2:old")); /* none announced: fine */
        registry_free(v);
    }

    /* short game ids (shared/src/server_names.c): ?game=CH2:kz862 is CHITOWN2:kz862 */
    {
        Registry *s = registry_new();
        MmPolicy ps = {.cross_region = 1, .default_max_players = 8};
        MmNode *ch1 = add_node(s, "CHITOWN1", "CH", 0);
        MmNode *ch2 = add_node(s, "CHITOWN2", "CH", 0);
        MmNode *sv1 = add_node(s, "CLARA1", "SV", 0);
        MmNode *ny = add_node(s, "NY", "us-nj", 1);              /* a short community node id */
        MmNode *club = add_node(s, "KRUNKCLUB1", "local", 1);    /* a long one: KRU1 */
        MmNode *bob = add_node(s, "BOBSERVER1", "CH", 1);        /* community node in an edge region: CH1 */
        CHECK(ch1 && ch2 && sv1 && ny && club && bob);
        add_lobby(s, ch1, "aaaaa", 1, 8, 0, "1.0");
        add_lobby(s, ch2, "kz862", 2, 8, 0, "1.0");
        add_lobby(s, sv1, "kz862", 3, 8, 0, "1.0");              /* same lobby id, other node */
        add_lobby(s, ny, "nnnnn", 0, 8, 1, "1.0");
        add_lobby(s, club, "ccccc", 0, 8, 1, "1.0");
        add_lobby(s, bob, "bbbbb", 0, 8, 1, "1.0");
        MmNode *owner = NULL;
        /* canonical ids still resolve (old links) */
        CHECK(registry_lobby_find(s, "CHITOWN2:kz862", &owner) && owner == ch2);
        /* short form: region code + instance number; the lobby id picks between nodes */
        owner = NULL;
        MmLobby *sl = registry_lobby_find(s, "CH2:kz862", &owner);
        CHECK(sl && owner == ch2 && !strcmp(sl->game_id, "CHITOWN2:kz862"));
        CHECK(registry_lobby_find(s, "SV1:kz862", &owner) && owner == sv1);
        CHECK(registry_lobby_find(s, "ch2:kz862", &owner) && owner == ch2); /* typed lowercase */
        CHECK(registry_lobby_find(s, "CH1:aaaaa", &owner) && owner == ch1);
        CHECK(registry_lobby_find(s, "CH1:bbbbb", &owner) && owner == bob);
        CHECK(registry_lobby_find(s, "NY:nnnnn", &owner) && owner == ny);
        CHECK(registry_lobby_find(s, "KRU1:ccccc", &owner) && owner == club);
        /* wrong node, wrong lobby, no lobby part: unknown */
        CHECK(registry_lobby_find(s, "CH1:kz862", NULL) == NULL);
        CHECK(registry_lobby_find(s, "LA2:kz862", NULL) == NULL);
        CHECK(registry_lobby_find(s, "CH2:zzzzz", NULL) == NULL);
        CHECK(registry_lobby_find(s, "CH2:", NULL) == NULL);
        CHECK(registry_lobby_find(s, "kz862", NULL) == NULL);
        /* registry_lobby stays exact (reservations, federation rows) */
        CHECK(registry_lobby(s, "CH2:kz862", NULL) == NULL);
        /* seek-game ?game=<short>: the canonical lobby, not a quick-join replacement */
        MmPickQuery qs = {.region = "SV", .game_id = "CH2:kz862", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(s, &ps, &qs, &pick) == MM_PICK_OK && pick.node == ch2 && !pick.changed &&
              !strcmp(pick.lobby->game_id, "CHITOWN2:kz862"));
        qs.game_id = "CH2:gone1";
        CHECK(registry_pick(s, &ps, &qs, &pick) == MM_PICK_INVALID_GAME);
        /* a lobby whose tuple names another region than its node's hello: both match */
        cJSON *t = cJSON_Parse("[\"rrrrr\",\"LA\",0,8,{\"i\":\"Burg\"}]");
        CHECK(registry_lobby_upsert(s, ch1, t) == 0);
        cJSON_Delete(t);
        CHECK(registry_lobby_find(s, "LA1:rrrrr", &owner) && owner == ch1);
        CHECK(registry_lobby_find(s, "CH1:rrrrr", &owner) && owner == ch1);
        registry_free(s);
    }

    /* mm-fill: populated lobbies fill before empty ones; ties on round time, then node load */
    {
        Registry *f = registry_new();
        MmPolicy pf = {.cross_region = 1, .default_max_players = 8};
        MmNode *e1 = add_node(f, "E1", "eu", 0), *e2 = add_node(f, "E2", "eu", 0), *e3 = add_node(f, "E3", "eu", 0);
        MmNode *us = add_node(f, "US", "us", 0);
        add_lobby(f, e1, "a", 0, 8, 0, "1.0");
        add_lobby(f, e2, "b", 0, 8, 0, "1.0");
        add_lobby(f, e3, "c", 2, 8, 0, "1.0");
        add_lobby(f, us, "d", 6, 8, 0, "1.0");
        MmPickQuery qe = {.region = "eu", .auto_change = 1, .now_ms = 2000};
        /* the populated lobby (2 players, last in order) over the empty ones; never the fuller one
         * of another region while the region has room */
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        /* a lobby one seat from full is still preferred, a full one is skipped */
        add_lobby(f, e3, "c", 7, 8, 0, "1.0");
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        add_lobby(f, e3, "c", 8, 8, 0, "1.0");
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E1:a"));
        /* the region full: the fullest lobby with room anywhere (cross_region) */
        add_lobby(f, e1, "a", 8, 8, 0, "1.0");
        add_lobby(f, e2, "b", 8, 8, 0, "1.0");
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "US:d"));

        /* equal population: more round time left wins (the end screen last), unknown is not penalised */
        cJSON *t;
        t = cJSON_Parse("[\"a\",\"eu\",3,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"timeLeft\":40}]");
        registry_lobby_upsert(f, e1, t);
        cJSON_Delete(t);
        t = cJSON_Parse("[\"b\",\"eu\",3,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"timeLeft\":200}]");
        registry_lobby_upsert(f, e2, t);
        cJSON_Delete(t);
        t = cJSON_Parse("[\"c\",\"eu\",3,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"timeLeft\":0}]");
        registry_lobby_upsert(f, e3, t);
        cJSON_Delete(t);
        CHECK(registry_lobby(f, "E2:b", NULL)->time_left == 200 && registry_lobby(f, "E1:a", NULL)->time_left == 40);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E2:b"));
        /* population beats round time: one more player in the lobby about to end */
        t = cJSON_Parse("[\"c\",\"eu\",4,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"timeLeft\":0}]");
        registry_lobby_upsert(f, e3, t);
        cJSON_Delete(t);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        /* equal population and time: the less loaded node (E1 also runs a busy lobby) */
        add_lobby(f, e1, "a", 3, 8, 0, "1.0");
        add_lobby(f, e2, "b", 3, 8, 0, "1.0");
        add_lobby(f, e3, "c", 8, 8, 0, "1.0");
        add_lobby(f, e1, "a2", 8, 8, 0, "1.0");
        CHECK(registry_lobby(f, "E1:a", NULL)->time_left == -1);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E2:b"));
        registry_lobby_remove(f, e1, "a2");
        /* all equal: the first in order (stable) */
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E1:a"));

        /* v7.1.4 ServerManager.seek: sk === false (AUTO_SEEK off) is never quick-joined, only by id */
        t = cJSON_Parse("[\"a\",\"eu\",5,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false,\"sk\":false}]");
        registry_lobby_upsert(f, e1, t);
        cJSON_Delete(t);
        CHECK(registry_lobby(f, "E1:a", NULL)->no_seek);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E2:b"));
        MmPickQuery qid = {.region = "eu", .game_id = "E1:a", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(f, &pf, &qid, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E1:a"));
        add_lobby(f, e1, "a", 0, 8, 0, "1.0");
        add_lobby(f, e2, "b", 0, 8, 0, "1.0");
        add_lobby(f, e3, "c", 0, 8, 0, "1.0");
        CHECK(!registry_lobby(f, "E1:a", NULL)->no_seek);

        /* concurrent seekers (no report in between): each issued seat counts, so all of them
         * land together until the lobby is full, then the next empty one fills */
        for (int i = 0; i < 8; i++) {
            char jti[16];
            snprintf(jti, sizeof(jti), "c%d", i);
            CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E1:a"));
            registry_reserve(f, jti, pick.lobby->game_id, 30000);
        }
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E2:b"));
        for (int i = 0; i < 8; i++) {
            char jti[16];
            snprintf(jti, sizeof(jti), "c%d", i);
            registry_release(f, jti);
        }

        /* stale counts: a player is in E3:c (joined by id), the node has not reported it yet */
        registry_reserve(f, "s1", "E3:c", 30000);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        /* ticket auth: the node does not count the player yet; the seat stays (shortened) */
        registry_ticket_authed(f, "s1", 2000 + MM_AUTH_GRACE_MS);
        CHECK(registry_reserved(f, "E3:c", 2000) == 1);
        CHECK(registry_reserved(f, "E3:c", 2000 + MM_AUTH_GRACE_MS) == 0); /* refused: freed soon */
        /* player-join: still counted until the node reports the lobby (debounced lobby-up) */
        registry_arrive(f, "s1", NULL, 2100, MM_ARRIVE_GRACE_MS);
        CHECK(registry_reserved(f, "E3:c", 2200) == 1);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        /* a second seeker within the same second: lands there too, before any report */
        registry_reserve(f, "s2", "E3:c", 30000);
        CHECK(registry_lobby_taken(f, registry_lobby(f, "E3:c", NULL), 2200) == 2);
        /* a report of another lobby settles nothing */
        add_lobby(f, e1, "a", 0, 8, 0, "1.0");
        CHECK(registry_reserved(f, "E3:c", 2200) == 2);
        /* the report counting s1: s1 settles (no double count), s2 is still in flight */
        add_lobby(f, e3, "c", 1, 8, 0, "1.0");
        CHECK(registry_reserved(f, "E3:c", 2300) == 1);
        CHECK(registry_lobby_taken(f, registry_lobby(f, "E3:c", NULL), 2300) == 2);
        CHECK(registry_pick(f, &pf, &qe, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "E3:c"));
        /* no report after a player-join: the seat counts for the arrival grace only */
        registry_arrive(f, "s2", NULL, 2400, MM_ARRIVE_GRACE_MS);
        CHECK(registry_reserved(f, "E3:c", 2400 + MM_ARRIVE_GRACE_MS - 1) == 1);
        CHECK(registry_reserved(f, "E3:c", 2400 + MM_ARRIVE_GRACE_MS) == 0);
        /* a later report does not settle an already counted seat twice */
        registry_arrive(f, "s2", NULL, 2500, MM_ARRIVE_GRACE_MS);
        add_lobby(f, e3, "c", 2, 8, 0, "1.0");
        CHECK(registry_reserved(f, "E3:c", 2600) == 0);
        /* federation: settled seats of a node are handed over once (their rows go after the persist) */
        char jtis[4][40];
        CHECK(registry_take_settled(f, "E1", jtis, 4) == 0);
        size_t ns = registry_take_settled(f, "E3", jtis, 4);
        CHECK(ns == 2 && ((!strcmp(jtis[0], "s1") && !strcmp(jtis[1], "s2")) || (!strcmp(jtis[0], "s2") && !strcmp(jtis[1], "s1"))));
        CHECK(registry_take_settled(f, "E3", jtis, 4) == 0);
        /* a ticket another brain issued (its row counts the seat there): recorded, never counted
         * here, released after the report */
        registry_arrive(f, "far", "E2:b", 3000, MM_ARRIVE_GRACE_MS);
        CHECK(registry_reserved(f, "E2:b", 3000) == 0);
        registry_arrive(f, "nogame", NULL, 3000, MM_ARRIVE_GRACE_MS); /* no federation: nothing */
        CHECK(registry_take_settled(f, "E2", jtis, 4) == 0);
        add_lobby(f, e2, "b", 1, 8, 0, "1.0");
        CHECK(registry_take_settled(f, "E2", jtis, 4) == 1 && !strcmp(jtis[0], "far"));
        /* node ids that prefix each other ("E1" / "E1X") stay apart */
        MmNode *e1x = add_node(f, "E1X", "eu", 0);
        add_lobby(f, e1x, "x", 0, 8, 0, "1.0");
        registry_reserve(f, "x1", "E1X:x", 30000);
        registry_arrive(f, "x1", NULL, 3000, MM_ARRIVE_GRACE_MS);
        add_lobby(f, e1x, "x", 1, 8, 0, "1.0");
        CHECK(registry_take_settled(f, "E1", jtis, 4) == 0 && registry_take_settled(f, "E1X", jtis, 4) == 1);
        /* a remote (federated) copy of a lobby never settles this brain's seats */
        registry_reserve(f, "r1", "FAR:z", 30000);
        registry_arrive(f, "r1", NULL, 3000, MM_ARRIVE_GRACE_MS);
        registry_remote_begin(f);
        MmNode *far = registry_remote_node(f, "FAR");
        cJSON *rt = cJSON_Parse("[\"FAR:z\",\"eu\",0,8,{\"i\":\"Burg\",\"v\":\"1.0\",\"cs\":false}]");
        CHECK(far && registry_lobby_upsert(f, far, rt) == 0);
        cJSON_Delete(rt);
        registry_remote_end(f);
        CHECK(registry_reserved(f, "FAR:z", 3000) == 1);
        registry_expire(f, 100000);
        CHECK(f->res_count == 0);
        registry_free(f);
    }

    /* mm-token: v10 seek_modes / seek_maps (dataQuery dsmo / dsma) */
    {
        Registry *m = registry_new();
        MmPolicy pm = {.cross_region = 1, .default_max_players = 8};
        MmNode *a = add_node(m, "MA", "eu", 0), *b = add_node(m, "MB", "eu", 0);
        cJSON *ta = cJSON_Parse("[\"x\",\"eu\",3,8,{\"i\":\"Burg\",\"mode\":0,\"mapIndex\":0}]");
        cJSON *tb = cJSON_Parse("[\"y\",\"eu\",1,8,{\"i\":\"Sandstorm\",\"mode\":1,\"mapIndex\":5}]");
        CHECK(registry_lobby_upsert(m, a, ta) == 0 && registry_lobby_upsert(m, b, tb) == 0);
        cJSON_Delete(ta);
        cJSON_Delete(tb);
        CHECK(registry_lobby(m, "MB:y", NULL)->map_index == 5);
        const int tdm[] = {1}, burg[] = {0}, none[] = {7}, either[] = {9, 0};
        MmPickQuery qm = {.region = "eu", .auto_change = 1, .now_ms = 2000};
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "MA:x")); /* fuller */
        qm.modes = tdm, qm.mode_count = 1;
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "MB:y"));
        qm.maps = burg, qm.map_count = 1; /* mode 1 and map 0: nothing plays both */
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_NO_PREF_MATCH);
        qm.modes = NULL, qm.mode_count = 0;
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "MA:x"));
        qm.maps = either, qm.map_count = 2;
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "MA:x"));
        qm.maps = none, qm.map_count = 1;
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_NO_PREF_MATCH);
        MmPickQuery qid = qm; /* a requested game is never filtered */
        qid.game_id = "MB:y";
        CHECK(registry_pick(m, &pm, &qid, &pick) == MM_PICK_OK && !strcmp(pick.lobby->game_id, "MB:y") && !pick.changed);
        /* every lobby full: no seat at all, whatever the prefs (Servers are at Max Capacity) */
        cJSON *fa = cJSON_Parse("[\"x\",\"eu\",8,8,{\"i\":\"Burg\",\"mode\":0,\"mapIndex\":0}]");
        cJSON *fb = cJSON_Parse("[\"y\",\"eu\",8,8,{\"i\":\"Sandstorm\",\"mode\":1,\"mapIndex\":5}]");
        CHECK(registry_lobby_upsert(m, a, fa) == 0 && registry_lobby_upsert(m, b, fb) == 0);
        cJSON_Delete(fa);
        cJSON_Delete(fb);
        CHECK(registry_pick(m, &pm, &qm, &pick) == MM_PICK_NONE);
        registry_free(m);
    }

    /* remote refresh */
    /* Product flavor pools (shared/include/flavor.h): Krunker Box Office and the Krunker Strike app
     * share this coordinator, never a lobby. A Strike node says hello.flavor "strike" (its lobbies'
     * meta then carry it), a base node says nothing. */
    {
        Registry *f = registry_new();
        MmPolicy pf = {.cross_region = 1, .default_max_players = 8};
        MmNode *base = add_node(f, "CHITOWN1", "CH", 1);
        cJSON *sh = cJSON_Parse("{\"region\":\"CH\",\"publicHost\":\"h-s\",\"publicPort\":21115,\"custom\":true,"
                                "\"maxPlayers\":10,\"flavor\":\"strike\"}");
        MmNode *strike = registry_node_hello(f, "CHITOWNSTRIKE1", sh, "brainA", "local", 1000);
        cJSON_Delete(sh);
        CHECK(strike && !strcmp(strike->flavor, "strike") && !base->flavor[0]);
        add_lobby(f, base, "kz862", 5, 8, 0, "1");
        add_lobby(f, strike, "kz862", 2, 10, 0, "1"); /* same local id: CH1:kz862 names both */
        MmLobby *bl = registry_lobby(f, "CHITOWN1:kz862", NULL), *sl = registry_lobby(f, "CHITOWNSTRIKE1:kz862", NULL);
        CHECK(bl && sl && !bl->flavor[0] && !strcmp(sl->flavor, "strike"));
        /* the node's flavor rides the tuple (federation); a base tuple is untouched */
        CHECK(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(sl->tuple, 4), "flavor")), "strike"));
        CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(bl->tuple, 4), "flavor") == NULL);
        CHECK(registry_flavor_match("", NULL) && registry_flavor_match("", "base") && registry_flavor_match("", "BASE"));
        CHECK(!registry_flavor_match("strike", NULL) && !registry_flavor_match("strike", "") && registry_flavor_match("strike", "Strike"));
        CHECK(!registry_flavor_match("", "strike") && registry_flavor_match("strike", "all") && registry_flavor_match("", "*"));

        /* a Box Office seek (no ?flavor=) takes the base lobby, a Strike seek the Strike one, even
         * though the Strike lobby is emptier and the base one fuller */
        MmPickQuery qb = {.region = "CH", .auto_change = 1, .now_ms = 2000};
        CHECK(registry_pick(f, &pf, &qb, &pick) == MM_PICK_OK && pick.node == base);
        MmPickQuery qbb = {.region = "CH", .auto_change = 1, .now_ms = 2000, .flavor = "base"};
        CHECK(registry_pick(f, &pf, &qbb, &pick) == MM_PICK_OK && pick.node == base);
        MmPickQuery qs = {.region = "CH", .auto_change = 1, .now_ms = 2000, .flavor = "strike"};
        CHECK(registry_pick(f, &pf, &qs, &pick) == MM_PICK_OK && pick.node == strike);
        /* other regions too (cross_region): still the app's own pool */
        MmPickQuery qsx = {.region = "LA", .auto_change = 1, .now_ms = 2000, .flavor = "strike"};
        CHECK(registry_pick(f, &pf, &qsx, &pick) == MM_PICK_OK && pick.node == strike);
        /* by id: another pool's lobby is not found (InvalidGameId), never handed out */
        MmPickQuery qid = {.region = "CH", .game_id = "CHITOWNSTRIKE1:kz862", .auto_change = 0, .now_ms = 2000};
        CHECK(registry_pick(f, &pf, &qid, &pick) == MM_PICK_INVALID_GAME);
        qid.auto_change = 1;
        CHECK(registry_pick(f, &pf, &qid, &pick) == MM_PICK_OK && pick.node == base && pick.changed);
        MmPickQuery qsid = {.region = "CH", .game_id = "CHITOWN1:kz862", .auto_change = 0, .now_ms = 2000, .flavor = "strike"};
        CHECK(registry_pick(f, &pf, &qsid, &pick) == MM_PICK_INVALID_GAME);
        qsid.game_id = "CHITOWNSTRIKE1:kz862";
        CHECK(registry_pick(f, &pf, &qsid, &pick) == MM_PICK_OK && pick.node == strike && !pick.changed);
        /* the short link CH1:kz862 resolves inside each app's pool */
        MmNode *owner = NULL;
        CHECK(registry_lobby_find_pool(f, "CH1:kz862", NULL, &owner) == bl && owner == base);
        CHECK(registry_lobby_find_pool(f, "CH1:kz862", "strike", &owner) == sl && owner == strike);
        CHECK(registry_lobby_find_pool(f, "CHITOWN1:kz862", "strike", &owner) == NULL && owner == NULL);
        /* hosting: a Strike custom game only on a Strike node, a Box Office one on a base node */
        CHECK(registry_pick_host_node(f, "CH", "brainA", 1, 1, 2000, "strike") == NULL); /* its lobby is not idle */
        CHECK(registry_pick_host_node(f, "CH", "brainA", 1, 1, 2000, NULL) == NULL);
        add_lobby(f, strike, "kz862", 0, 10, 0, "1");
        add_lobby(f, base, "kz862", 0, 8, 0, "1");
        CHECK(registry_pick_host_node(f, "CH", "brainA", 1, 1, 2000, "strike") == strike);
        CHECK(registry_pick_host_node(f, "CH", "brainA", 1, 1, 2000, NULL) == base);
        CHECK(registry_pick_host_node(f, "CH", "brainA", 1, 1, 2000, "base") == base);
        /* the game lists: one pool each, "all" both */
        int tot = 0;
        cJSON *gl = registry_game_list_pool(f, 2000, NULL, &tot);
        CHECK(cJSON_GetArraySize(gl) == 1 && !strcmp(cJSON_GetArrayItem(cJSON_GetArrayItem(gl, 0), 0)->valuestring, "CHITOWN1:kz862"));
        cJSON_Delete(gl);
        gl = registry_game_list_pool(f, 2000, "strike", &tot);
        CHECK(cJSON_GetArraySize(gl) == 1 && !strcmp(cJSON_GetArrayItem(cJSON_GetArrayItem(gl, 0), 0)->valuestring, "CHITOWNSTRIKE1:kz862"));
        cJSON_Delete(gl);
        gl = registry_game_list(f, 2000, &tot);
        CHECK(cJSON_GetArraySize(gl) == 2);
        cJSON_Delete(gl);
        /* only Strike lobbies left for a Box Office seek: nothing (never a Strike lobby) */
        registry_node_remove(f, "CHITOWN1");
        CHECK(registry_pick(f, &pf, &qb, &pick) == MM_PICK_NONE);
        CHECK(registry_pick(f, &pf, &qs, &pick) == MM_PICK_OK && pick.node == strike);
        /* a remote Strike node (federation: no hello, the flavor comes from its lobbies' tuples) */
        registry_remote_begin(f);
        MmNode *rs = registry_remote_node(f, "ANGELESSTRIKE1");
        snprintf(rs->region, sizeof(rs->region), "LA");
        rs->custom = 1;
        cJSON *rt = cJSON_Parse("[\"ANGELESSTRIKE1:qqqqq\",\"LA\",3,10,{\"i\":\"Burg\",\"cs\":false,\"flavor\":\"strike\"}]");
        CHECK(registry_lobby_upsert(f, rs, rt) == 0);
        cJSON_Delete(rt);
        registry_remote_end(f);
        CHECK(!strcmp(registry_node_flavor(rs), "strike"));
        MmPickQuery qla = {.region = "LA", .auto_change = 1, .now_ms = 2000, .flavor = "strike"};
        CHECK(registry_pick(f, &pf, &qla, &pick) == MM_PICK_OK && pick.node == rs);
        MmPickQuery qlab = {.region = "LA", .auto_change = 1, .now_ms = 2000};
        CHECK(registry_pick(f, &pf, &qlab, &pick) == MM_PICK_NONE);
        registry_free(f);
    }
    registry_remote_begin(r);
    MmNode *rm = registry_remote_node(r, "SGP");
    CHECK(rm != NULL);
    snprintf(rm->region, sizeof(rm->region), "sgp");
    CHECK(registry_remote_node(r, "NY") == NULL); /* local stays local */
    registry_remote_end(r);
    CHECK(registry_node(r, "SGP") != NULL);
    registry_remote_begin(r);
    registry_remote_end(r);
    CHECK(registry_node(r, "SGP") == NULL);

    int total = 0;
    cJSON *list = registry_game_list(r, 2000, &total);
    CHECK(cJSON_GetArraySize(list) == 5);
    CHECK(total == 3 + 8 + 7 + 1 + 0);
    cJSON_Delete(list);

    registry_node_remove(r, "NY");
    CHECK(registry_lobby(r, "NY:aaaaa", NULL) == NULL);
    registry_free(r);
    kr_server_game_info_fallback_checks();
    internal_auth_rate_limit_checks();
    if (!g_fail) printf("brain registry: OK\n");
    return g_fail;
}
