// krunker_kio_routes (client/src/net/krunker_kio_routes.c): the URL of each krunker.io read that v10.0.2 makes while
// krunker.io is the active account backend, built the way its caller builds it (krunker_host_url / krunker_service_url
// from krunker_account.c, included whole with the same doubles as krunker_host_test). The host of every URL is checked
// against v10's own: the Games window's maps and the hub's maps / mods / search and the streams on the data client
// (api.krunker.io), the footer's count on social.krunker.io, the leaderboards on gapi.svc.krunker.io. Nothing is requested.
//   cmake-build-debug/krunker_kio_routes_test
#include "../src/net/krunker_account.c"
#include "../src/net/krunker_kio_routes.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_pass;
#define CHECK(cond, ...) do { if (cond) g_pass++; else { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- doubles: the same as krunker_host_test (krunker_account.c's storage, transfers, captcha and i18n are not reached)
int html_storage_get(const char *key, char *buf, size_t n) { (void) key; (void) buf; (void) n; return -1; }
void html_storage_set(const char *key, const char *value) { (void) key; (void) value; }
HttpStream *http_stream_start(const char *method, const char *url, const char *headers, const char *body,
                              const HttpStreamCallbacks *cb, void *user) {
    (void) method; (void) url; (void) headers; (void) body; (void) cb; (void) user;
    return NULL;
}
HttpStream *http_stream_start_body(const char *method, const char *url, const char *headers, const void *body, size_t body_len,
                                   const char *content_type, const HttpStreamCallbacks *cb, void *user) {
    (void) method; (void) url; (void) headers; (void) body; (void) body_len; (void) content_type; (void) cb; (void) user;
    return NULL;
}
void http_stream_cancel(HttpStream *s) { (void) s; }
void http_stream_poll(void) {}
void krunker_captcha_ask(int attempt, int rejected, KrunkerCaptchaDone done, void *user) { (void) attempt; (void) rejected; (void) done; (void) user; }
void krunker_captcha_close(void) {}
int krunker_captcha_asking(void) { return 0; }
const char *i18n_tr(const char *key, const char *english) { (void) key; return english; }
const char *i18n_trf(char *out, size_t n, const char *key, const char *english, int argc, const char *const *argv) {
    (void) key; (void) argc; (void) argv;
    snprintf(out, n, "%s", english);
    return out;
}
int progression_level(double score, double rank_var) { (void) score; (void) rank_var; return 0; }

static void env_clear(void) {
    unsetenv("KRUNKNATIVE_KRUNKER_API");
    unsetenv("KRUNKNATIVE_KRUNKER_DATA_API");
    unsetenv("KRUNKNATIVE_KRUNKER_GAPI");
    unsetenv("KRUNKNATIVE_KRUNKER_SOCIAL");
    unsetenv("KRUNKNATIVE_KRUNKER_EDITOR");
}

// the host of a URL ("https://api.krunker.io/...") -> "api.krunker.io"
static void host_of(const char *url, char *host, const size_t n) {
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t i = 0;
    while (p[i] && p[i] != '/' && p[i] != '?' && i + 1 < n) {
        host[i] = p[i];
        i++;
    }
    host[i] = 0;
}

// the bases as the callers get them: the data client (Games, hub, streams) and the social service (the footer)
static void data_base(char *out, const size_t n) { krunker_host_url(KRUNKER_HOST_API, "", out, n); }
static void social_base(char *out, const size_t n) { krunker_service_url(KRUNKER_SVC_SOCIAL, "", out, n); }

int main(void) {
    char base[256], url[640], query[320], host[128];

    // 1. the Games window's Community / All search: searchMap (v10:131908) on the data client
    env_clear();
    data_base(base, sizeof(base));
    CHECK(!strcmp(base, "https://api.krunker.io"), "the data client's base is %s (v10's API_URI)", base);
    CHECK(krunker_kio_search_query(query, sizeof(query), "kanji", -1) && !strcmp(query, "val=kanji&cat=-1"),
          "the search query is %s (cat -1 = All)", query);
    CHECK(krunker_kio_webhook_url(url, sizeof(url), base, "maps/search", query) &&
              !strcmp(url, "https://api.krunker.io/webhooks/general/maps/search?val=kanji&cat=-1"),
          "the Community search URL is %s", url);
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(host, "api.krunker.io"), "the Community search is asked of %s, not kn_brain", host);
    CHECK(krunker_kio_search_query(query, sizeof(query), "a b&c", 3) && !strcmp(query, "val=a+b%26c&cat=3"),
          "a space is '+' and '&' is %%26 (URLSearchParams): %s", query);

    // 2. the Games window's tabs: listMaps (v10:131895), with the account id only once the game server gave it
    krunker_kio_webhook_url(url, sizeof(url), base, "maps/list", "index=3&pos=42&accountId=7");
    CHECK(!strcmp(url, "https://api.krunker.io/webhooks/general/maps/list?index=3&pos=42&accountId=7"), "the tab list URL is %s", url);
    krunker_kio_webhook_url(url, sizeof(url), base, "maps/list", "index=0&pos=0");
    CHECK(!strcmp(url, "https://api.krunker.io/webhooks/general/maps/list?index=0&pos=0"), "the tab list without an account id: %s", url);

    // 3. the hub's stand-in for the brain's /api routes: maps, mods and search (listMods, searchMod: v10:131922-131941)
    CHECK(!strcmp(krunker_kio_webhook_group("/maps", NULL), "maps/list"), "hub /maps is maps/list");
    CHECK(!strcmp(krunker_kio_webhook_group("/mods", NULL), "mods/list"), "hub /mods is mods/list");
    CHECK(!strcmp(krunker_kio_webhook_group("/search", "map"), "maps/search"), "hub /search type map is maps/search");
    CHECK(!strcmp(krunker_kio_webhook_group("/search", "mod"), "mods/search"), "hub /search type mod is mods/search");
    CHECK(krunker_kio_webhook_group("/search", "creator") == NULL, "an unknown search type is no webhook");
    CHECK(krunker_kio_webhook_group("/players", NULL) == NULL, "a brain-only hub route is no webhook");
    krunker_kio_webhook_url(url, sizeof(url), base, "mods/search", "val=gun&type=mod");
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(host, "api.krunker.io") && !strcmp(url, "https://api.krunker.io/webhooks/general/mods/search?val=gun&type=mod"),
          "the hub's mod search: %s", url);

    // 4. the streams of the Home screen (v10 getTopStreams, v10:25991): the data client, not gapi (404 there)
    krunker_kio_streams_url(url, sizeof(url), base);
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(url, "https://api.krunker.io/streams/top?cb=2") && !strcmp(host, "api.krunker.io"), "the streams URL is %s", url);

    // 5. the Servers footer's "on Social" count (v10 loadData, v10:211170): social.krunker.io/player-count
    social_base(base, sizeof(base));
    CHECK(!strcmp(base, "https://social.krunker.io/"), "krunker_service_url leaves its trailing slash: %s", base);
    krunker_kio_player_count_url(url, sizeof(url), base);
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(url, "https://social.krunker.io/player-count") && !strcmp(host, "social.krunker.io"), "the player count URL is %s", url);
    // the editor's count (v10 loadData's second fetch, EDITOR_URI): editor.krunker.io/player-count
    char editor_base[256];
    krunker_service_url(KRUNKER_SVC_EDITOR, "", editor_base, sizeof(editor_base));
    krunker_kio_player_count_url(url, sizeof(url), editor_base);
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(url, "https://editor.krunker.io/player-count") && !strcmp(host, "editor.krunker.io"), "the editor count URL is %s", url);

    // 6. the leaderboards (v10's leaderboards client, _10449 = gapi, v10:26987-27036): the gapi path, then gapi's host
    char gpath[320];
    CHECK(krunker_kio_gapi_leaderboard_path(gpath, sizeof(gpath), "/api/leaderboards/player_kills") != 0 &&
              !strcmp(gpath, "/leaderboards/player_kills"),
          "the players board's gapi path: %s", gpath);
    krunker_service_url(KRUNKER_SVC_API, gpath, url, sizeof(url)); // what v10_gapi_http sends (krunker_account_api)
    host_of(url, host, sizeof(host));
    CHECK(!strcmp(url, "https://gapi.svc.krunker.io/leaderboards/player_kills") && !strcmp(host, "gapi.svc.krunker.io"),
          "the players board is asked of %s", url);
    CHECK(krunker_kio_gapi_leaderboard_path(gpath, sizeof(gpath), "/api/leaderboards/raids/18/monthly?month=2026-10&sort=best_time") != 0 &&
              !strcmp(gpath, "/leaderboards/raids/18/monthly?month=2026-10&sort=best_time"),
          "a raid board keeps its query: %s", gpath);
    CHECK(krunker_kio_gapi_leaderboard_path(gpath, sizeof(gpath), "/mm/ranked/leaderboard?season=1") == 0 && gpath[0] == 0,
          "a ranked board of KN's brain has no gapi route (nothing is sent)");

    // 6b. Turf Wars and the clan reads: the brain's JSON paths map to v10's gapi paths (v10:26670-26806), the rest has none
    const struct {
        const char *kn, *gapi;
    } gapi_cases[] = {
        {"/api/territorial-wars/status", "/territorial-wars/status"},
        {"/api/territorial-wars/clan/42/players?day=3&map_id=2", "/territorial-wars/clan/42/players?day=3&map_id=2"},
        {"/api/territorial-wars/leaderboards/top-grossing-clans?clan_name=dev", "/territorial-wars/leaderboards/top-grossing-clans?clan_name=dev"},
        {"/api/territorial-wars/player/Some%20One/contributions?day=2", "/territorial-wars/player/Some%20One/contributions?day=2"},
        {"/api/clans/recruitment?page=1&limit=20&region=EU", "/clans/recruitment?page=1&limit=20&region=EU"},
        {"/api/clans/by-name/dev", "/clans/by-name/dev"},
        {"/api/clans/77/recruitment", "/clans/77/recruitment"},
        {"/api/clans/my-applications", "/clans/my-applications"}, // v10.0.7 getMyApplications (deob-10.0.7.js:26907)
        {"/api/leaderboards/krunkcup/teams/4/contributors", "/leaderboards/krunkcup/teams/4/contributors"},
        {"/api/lottery/3", "/lottery/3"}, // the lottery's view (v10 lottery.getLottery, v10:26566)
        {"/api/lottery/12?x=1", "/lottery/12?x=1"},
    };
    for (size_t i = 0; i < sizeof(gapi_cases) / sizeof(gapi_cases[0]); i++) {
        CHECK(krunker_kio_gapi_path(gpath, sizeof(gpath), gapi_cases[i].kn) != 0 && !strcmp(gpath, gapi_cases[i].gapi),
              "%s maps to %s (got '%s')", gapi_cases[i].kn, gapi_cases[i].gapi, gpath);
    }
    // no route: the caller sends nothing. Box Office's my-applications and token reads, the clan writes, the clan's
    // non-recruitment reads with no gapi counterpart here, and anything with a token
    const char *no_route[] = {"/api/clans/my-applications?token=abc", "/api/clans/by-name/", "/api/clans/12/apply?token=x",
                              "/api/clans/recruitment2", "/api/clans/x/recruitment", "/api/territorial-wars/status?token=x",
                              "/api/shop/displays?tag=limited", "/mm/ranked/leaderboard?season=1", "/api/lottery/3?token=abc",
                              "/api/lottery/3/participate", "/api/lottery/", "/api/lottery/x", NULL};
    for (size_t i = 0; no_route[i]; i++) {
        const int got = krunker_kio_gapi_path(gpath, sizeof(gpath), no_route[i]);
        CHECK(got == 0 && gpath[0] == 0, "%s has no gapi route (got '%s')", no_route[i], gpath);
    }
    CHECK(krunker_kio_gapi_path(gpath, sizeof(gpath), NULL) == 0, "a NULL path has no gapi route");

    // 6c. the clan writes a krunker.io account sends to gapi: exactly v10.0.7's (deob-10.0.7.js:26838-26924)
    const struct {
        const char *method, *path;
    } writes[] = {{"PUT", "/clans/9001/motd"},         {"DELETE", "/clans/9001/motd"},        {"PUT", "/clans/9001/loot-config"},
                  {"POST", "/clans/9001/banner-color"}, {"DELETE", "/clans/9001/logo"},        {"POST", "/clans/9001/recruitment"},
                  {"DELETE", "/clans/9001/recruitment"}, {"POST", "/clans/4242/apply"}};
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++)
        CHECK(krunker_kio_gapi_write(writes[i].method, writes[i].path), "%s %s is a v10.0.7 clan write", writes[i].method, writes[i].path);
    // not: the multipart logo upload (krunker_kio_gapi_upload, 6d), wrong methods, the transfer (a socket rpc in v10), a query, a non-numeric id, reads
    const struct {
        const char *method, *path;
    } refused[] = {{"POST", "/clans/9001/logo"},         {"POST", "/clans/9001/motd"},          {"GET", "/clans/9001/motd"},
                   {"DELETE", "/clans/9001/loot-config"}, {"PUT", "/clans/9001/recruitment"},  {"DELETE", "/clans/9001/apply"},
                   {"POST", "/clans/9001/transfer"},     {"POST", "/clans/9001/apply?x=1"},     {"POST", "/clans/abc/apply"},
                   {"POST", "/clans//apply"},            {"POST", "/clans/9001/apply/"},        {"POST", "/api/clans/9001/apply"},
                   {"POST", "/clans/recruitment"},       {"POST", "/social/posts"},             {NULL, "/clans/9001/motd"},
                   {"PUT", NULL}};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
        CHECK(!krunker_kio_gapi_write(refused[i].method, refused[i].path), "%s %s is not sent", refused[i].method ? refused[i].method : "(null)",
              refused[i].path ? refused[i].path : "(null)");

    // 6d. the punish popup's Chat Ban on gapi (deob-10.0.7.js:27208-27217): exactly chatBan and getChatBan
    CHECK(krunker_kio_gapi_write("POST", "/moderation/chat"), "POST /moderation/chat is chatBan");
    CHECK(krunker_kio_gapi_write("GET", "/moderation/chat/StubFoe"), "GET /moderation/chat/<name> is getChatBan");
    CHECK(krunker_kio_gapi_write("GET", "/moderation/chat/a%20b"), "an encoded name is one segment");
    const struct {
        const char *method, *path;
    } mod_refused[] = {{"GET", "/moderation/chat"},          {"PUT", "/moderation/chat"},          {"POST", "/moderation/chat/x"},
                       {"DELETE", "/moderation/chat/x"},     {"GET", "/moderation/chat/"},         {"GET", "/moderation/chat/a/b"},
                       {"GET", "/moderation/chat/a?x=1"},    {"POST", "/moderation/chat?x=1"},     {"GET", "/moderation/flag"},
                       {"GET", "/moderation/chat/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}};
    for (size_t i = 0; i < sizeof(mod_refused) / sizeof(mod_refused[0]); i++)
        CHECK(!krunker_kio_gapi_write(mod_refused[i].method, mod_refused[i].path), "%s %s is not sent", mod_refused[i].method, mod_refused[i].path);

    // 6e. the one FormData write: uploadLogo, POST /clans/<id>/logo (deob-10.0.7.js:26859, :96104); nothing else
    CHECK(krunker_kio_gapi_upload("POST", "/clans/9001/logo"), "POST /clans/9001/logo is v10.0.7's multipart upload");
    const struct {
        const char *method, *path;
    } not_upload[] = {{"PUT", "/clans/9001/logo"},  {"DELETE", "/clans/9001/logo"}, {"POST", "/clans/9001/logo/"}, {"POST", "/clans/abc/logo"},
                      {"POST", "/clans/9001/logo?x=1"}, {"POST", "/clans/9001/motd"}, {"POST", "/api/clans/9001/logo"}, {"POST", "/account/avatar"},
                      {NULL, "/clans/9001/logo"}, {"POST", NULL}};
    for (size_t i = 0; i < sizeof(not_upload) / sizeof(not_upload[0]); i++)
        CHECK(!krunker_kio_gapi_upload(not_upload[i].method, not_upload[i].path), "%s %s is not an upload",
              not_upload[i].method ? not_upload[i].method : "(null)", not_upload[i].path ? not_upload[i].path : "(null)");

    // 6f. the Notifications panel's web push on gapi (deob-10.0.7.js:26455-26483): exactly the webpush client's four POSTs
    const char *const webpush[] = {"/webpush/subscribe", "/webpush/unsubscribe", "/webpush/status", "/webpush/subscription-change"};
    for (size_t i = 0; i < sizeof(webpush) / sizeof(webpush[0]); i++) {
        CHECK(krunker_kio_gapi_write("POST", webpush[i]), "POST %s is a v10.0.7 webpush write", webpush[i]);
        CHECK(!krunker_kio_gapi_write("GET", webpush[i]), "GET %s is not sent", webpush[i]);
    }
    const char *const push_refused[] = {"/webpush/subscribe?x=1", "/webpush/subscribe/", "/webpush", "/webpush/", "/webpush/vapid-key",
                                        "/api/push/subscribe", "/webpush/subscription-changes"};
    for (size_t i = 0; i < sizeof(push_refused) / sizeof(push_refused[0]); i++)
        CHECK(!krunker_kio_gapi_write("POST", push_refused[i]), "POST %s is not sent", push_refused[i]);

    // 6g. the Social hub's writes on gapi (deob-10.0.7.js:27219-27225, 27263-27311, 27384-27405): followPlayer, reportPlayer,
    // giftKR, verifyPlayer, flagUser, createPost, votePost, commentPost; POSTs only, one name segment, a digits post id
    const char *const social[] = {"/players/KioFriendAlpha/follow", "/players/KioFriendAlpha/report", "/players/KioFriendAlpha/gift",
                                  "/players/a%20b/verify",          "/moderation/flag",               "/social/post",
                                  "/social/post/123/vote",          "/social/post/123/comment"};
    for (size_t i = 0; i < sizeof(social) / sizeof(social[0]); i++) {
        CHECK(krunker_kio_gapi_write("POST", social[i]), "POST %s is a v10.0.7 social write", social[i]);
        CHECK(!krunker_kio_gapi_write("GET", social[i]), "GET %s is not a write", social[i]);
        CHECK(!krunker_kio_gapi_write("DELETE", social[i]), "DELETE %s is not sent", social[i]);
    }
    const char *const social_refused[] = {"/players//follow",          "/players/a/b/follow",       "/players/a?x=1/follow", "/players/a/follow/",
                                          "/players/a/follow?x=1",     "/players/a/followers",      "/players/a",            "/players/a/sales",
                                          "/social/post/abc/vote",     "/social/post//vote",        "/social/post/1/vote/",  "/social/post/1",
                                          "/social/post/1/like",       "/social/feed",              "/moderation/flag/x",
                                          "/players/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/follow"};
    for (size_t i = 0; i < sizeof(social_refused) / sizeof(social_refused[0]); i++)
        CHECK(!krunker_kio_gapi_write("POST", social_refused[i]), "POST %s is not sent", social_refused[i]);

    // 7. a mirror moves the data client: the webhooks and the streams follow KRUNKNATIVE_KRUNKER_DATA_API
    env_clear();
    setenv("KRUNKNATIVE_KRUNKER_DATA_API", "http://127.0.0.1:9101/api/", 1);
    data_base(base, sizeof(base));
    krunker_kio_webhook_url(url, sizeof(url), base, "maps/search", "val=x&cat=-1");
    CHECK(!strcmp(url, "http://127.0.0.1:9101/api/webhooks/general/maps/search?val=x&cat=-1"), "a data override moves the search: %s", url);
    env_clear();

    // 8. the two sockets that carry the account's token follow the API mirror (as gapi does), so a run against a stub
    // never opens krunker.io's with the stub's token; their own variable still wins, and without a mirror they are v10's
    krunker_service_url(KRUNKER_SVC_EVENT_BUS, "ws?at=t", url, sizeof(url));
    CHECK(!strcmp(url, "wss://event-bus.svc.krunker.io/ws?at=t"), "no mirror: the event bus is v10's EVENT_BUS_URI: %s", url);
    social_base(base, sizeof(base));
    CHECK(!strcmp(base, "https://social.krunker.io/"), "no mirror: the social socket is v10's SOCIAL_URI: %s", base);
    setenv("KRUNKNATIVE_KRUNKER_API", "http://127.0.0.1:9102", 1);
    krunker_service_url(KRUNKER_SVC_EVENT_BUS, "ws?at=t", url, sizeof(url));
    CHECK(!strcmp(url, "ws://127.0.0.1:9102/ws?at=t"), "an http API mirror moves the event bus to ws://: %s", url);
    social_base(base, sizeof(base));
    CHECK(!strcmp(base, "http://127.0.0.1:9102/"), "an API mirror moves the social socket: %s", base);
    setenv("KRUNKNATIVE_KRUNKER_API", "https://kio.example.test", 1);
    krunker_service_url(KRUNKER_SVC_EVENT_BUS, "ws", url, sizeof(url));
    CHECK(!strcmp(url, "wss://kio.example.test/ws"), "an https API mirror moves the event bus to wss://: %s", url);
    setenv("KRUNKNATIVE_KRUNKER_EVENT_BUS", "ws://127.0.0.1:9103", 1);
    setenv("KRUNKNATIVE_KRUNKER_SOCIAL", "http://127.0.0.1:9104/social", 1);
    krunker_service_url(KRUNKER_SVC_EVENT_BUS, "ws", url, sizeof(url));
    CHECK(!strcmp(url, "ws://127.0.0.1:9103/ws"), "KRUNKNATIVE_KRUNKER_EVENT_BUS wins over the mirror: %s", url);
    social_base(base, sizeof(base));
    CHECK(!strcmp(base, "http://127.0.0.1:9104/social/"), "KRUNKNATIVE_KRUNKER_SOCIAL wins over the mirror: %s", base);
    unsetenv("KRUNKNATIVE_KRUNKER_EVENT_BUS");
    env_clear();

    printf("krunker_kio_routes_test: %d/%d\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
