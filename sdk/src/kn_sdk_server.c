#include <kn_sdk.h>

#include <ai.h>
#include <bot_chat.h>
#include <bots.h>
#include <cJSON.h>
#include <game_config.h>
#include <knet.h>
#include <ks.h>
#include <ks_api.h>
#include <ks_game.h>
#include <ks_server.h>
#include <modes.h>
#include <object_manager.h>
#include <server.h>
#include <server_accounts.h>
#include <server_config.h>
#include <server_demo.h>
#include <server_log.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KN_SDK_FD_BASE (NET_LOOPBACK_FD_BASE + 1024)
#define KN_SDK_QUEUE_MAX (16u * 1024u * 1024u)
#define KN_SDK_CUSTOM_WEAPONS_MAX 32
#define KN_SDK_WEAPON_ID_MAX 1024
#define KN_SDK_EVENT_RING_CAP 512

typedef struct {
    uint8_t *data;
    size_t len, cap;
} SdkQueue;

typedef struct {
    unsigned char used:1;
    unsigned char added:1;
    unsigned char server_closed:1;
    unsigned char client_closed:1;
    int fd;
    int last_uid;
    SdkQueue rx; // client -> server
    SdkQueue tx; // server -> client
} SdkLink;

struct KnSdkServer {
    Server server;
    cJSON *map_doc;
    double clock_s;
    double started_at;
    int tick_rate;
    uint16_t max_players;

    KnSdkEventFn event_cb;
    void *event_user;
    KnSdkDamageFilterFn damage_filter;
    void *damage_user;

    SdkLink links[KN_SDK_MAX_CLIENTS];

    // Custom weapon storage owned by this server instance
    Weapon custom_weapons[KN_SDK_CUSTOM_WEAPONS_MAX];
    char custom_weapon_names[KN_SDK_CUSTOM_WEAPONS_MAX][64];
    int custom_weapon_count;

    // Optional standalone KrunkScript runtime attached via kn_sdk_ks_eval()
    KsProgram *ks_prog;
    KsScript *ks;

    // In-memory event ring buffer drained via kn_sdk_server_drain_events()
    KnSdkEvent event_ring[KN_SDK_EVENT_RING_CAP];
    int event_head;
    int event_count;
};

static KN_SERVER_TLS KnSdkServer *g_sdk;

// ------------------------------------------------------------------ queues

static int q_push(SdkQueue *q, const uint8_t *data, size_t len) {
    if (!len) return 1;
    if (len > KN_SDK_QUEUE_MAX || q->len > KN_SDK_QUEUE_MAX - len) return 0;
    if (q->len + len > q->cap) {
        size_t cap = q->cap ? q->cap * 2 : 4096;
        while (cap < q->len + len) cap *= 2;
        uint8_t *grown = realloc(q->data, cap);
        if (!grown) return 0;
        q->data = grown;
        q->cap = cap;
    }
    memcpy(q->data + q->len, data, len);
    q->len += len;
    return 1;
}

static size_t q_pop(SdkQueue *q, uint8_t *out, size_t cap) {
    const size_t n = q->len < cap ? q->len : cap;
    if (!n) return 0;
    memcpy(out, q->data, n);
    q->len -= n;
    if (q->len) memmove(q->data, q->data + n, q->len);
    return n;
}

static void q_free(SdkQueue *q) {
    free(q->data);
    *q = (SdkQueue) {0};
}

static SdkLink *link_for_fd(KnSdkServer *s, int fd) {
    if (!s || fd < KN_SDK_FD_BASE) return NULL;
    const int idx = fd - KN_SDK_FD_BASE;
    if (idx < 0 || idx >= KN_SDK_MAX_CLIENTS) return NULL;
    return s->links[idx].used ? &s->links[idx] : NULL;
}

// ------------------------------------------------------------------ event helpers

static void sdk_emit(KnSdkServer *s, const KnSdkEvent *ev) {
    if (!s || !ev) return;

    // Push a self-contained copy into the ring buffer for non-reentrant host draining.
    const int tail = (s->event_head + s->event_count) % KN_SDK_EVENT_RING_CAP;
    KnSdkEvent *slot = &s->event_ring[tail];
    *slot = *ev;
    if (ev->type == KN_EV_KS_HOST_EVENT) {
        size_t copy_len = ev->data.ks_event.payload ? ev->data.ks_event.payload_len : 0;
        if (copy_len > KN_SDK_EVENT_PAYLOAD_MAX) copy_len = KN_SDK_EVENT_PAYLOAD_MAX;
        if (copy_len > 0) {
            memcpy(slot->data.ks_event.inline_payload, ev->data.ks_event.payload, copy_len);
        }
        slot->data.ks_event.payload_len = copy_len;
        slot->data.ks_event.payload = NULL;
    }
    if (s->event_count == KN_SDK_EVENT_RING_CAP) {
        s->event_head = (s->event_head + 1) % KN_SDK_EVENT_RING_CAP;
    } else {
        s->event_count++;
    }

    if (s->event_cb) s->event_cb(s->event_user, ev);
}

static int hook_allow_damage(const Game *game, const Player *attacker, const Player *victim, int weapon_id) {
    (void) game;
    if (!g_sdk || !g_sdk->damage_filter) return 1;
    return g_sdk->damage_filter(g_sdk->damage_user, attacker ? attacker->uid : -1, victim ? victim->uid : -1, weapon_id);
}

static void hook_on_damage(const Game *game, const Player *attacker, const Player *victim,
                           int weapon_id, float damage, int crit, float remaining_hp) {
    (void) game;
    if (!g_sdk) return;
    KnSdkEvent ev = {.type = KN_EV_PLAYER_DAMAGE};
    ev.data.damage.attacker_uid = attacker ? attacker->uid : -1;
    ev.data.damage.victim_uid = victim ? victim->uid : -1;
    ev.data.damage.weapon_id = weapon_id;
    ev.data.damage.damage = damage;
    ev.data.damage.headshot = crit ? 1 : 0;
    ev.data.damage.remaining_hp = remaining_hp;
    sdk_emit(g_sdk, &ev);
}

static void hook_on_kill(const Game *game, const Player *killer, const Player *victim, int weapon_id, int headshot) {
    (void) game;
    if (!g_sdk) return;
    KnSdkEvent ev = {.type = KN_EV_PLAYER_KILL};
    ev.data.kill.killer_uid = killer ? killer->uid : -1;
    ev.data.kill.victim_uid = victim ? victim->uid : -1;
    ev.data.kill.weapon_id = weapon_id;
    ev.data.kill.headshot = headshot ? 1 : 0;
    sdk_emit(g_sdk, &ev);
}

static void hook_on_trigger(const Game *game, const Player *player, int kind,
                            int object_index, int trigger_id, const char *tag) {
    (void) game;
    if (!g_sdk) return;
    KnSdkEvent ev = {.type = kind == 0 ? KN_EV_TRIGGER_ENTER : kind == 1 ? KN_EV_TRIGGER_EXIT : KN_EV_INTERACT};
    ev.data.trigger.uid = player ? player->uid : -1;
    ev.data.trigger.object_index = object_index;
    ev.data.trigger.trigger_id = trigger_id;
    if (tag) snprintf(ev.data.trigger.tag, sizeof(ev.data.trigger.tag), "%s", tag);
    sdk_emit(g_sdk, &ev);
}

static void hook_on_round_end(const Game *game, int winner_uid, int winning_team, int mode_id) {
    (void) game;
    if (!g_sdk) return;
    KnSdkEvent ev = {.type = KN_EV_ROUND_END};
    ev.data.round_end.winner_uid = winner_uid;
    ev.data.round_end.winning_team = winning_team;
    ev.data.round_end.mode_id = mode_id;
    sdk_emit(g_sdk, &ev);
}

// ------------------------------------------------------------------ ServerTransport

static double sdk_clock(void) {
    return g_sdk ? g_sdk->clock_s : 0.0;
}

static void sdk_log_sink(void *user, const char *line, int is_error) {
    (void) user;
    (void) line;
    (void) is_error;
}

static int sdk_transport_poll(ClientConnection *client) {
    if (!g_sdk) return 0;
    SdkLink *link = link_for_fd(g_sdk, client->fd);
    if (!link || link->client_closed) {
        if (link) link->added = 0;
        KnSdkEvent ev = {.type = KN_EV_PLAYER_LEAVE};
        ev.data.player.uid = client->player ? client->player->uid : -1;
        ev.data.player.client_fd = client->fd;
        if (client->player) snprintf(ev.data.player.name, sizeof(ev.data.player.name), "%s", client->player->name);
        sdk_emit(g_sdk, &ev);
        net_remove_client(client);
        // Client already disconnected and will not call pop_tx again; reclaim link slot and queues now.
        if (link) {
            q_free(&link->rx);
            q_free(&link->tx);
            link->used = 0;
        }
        return 0;
    }

    // Drain framed packets: [type u8][len_hi u8][len_lo u8][payload...]
    while (link->rx.len >= 3) {
        const uint8_t type = link->rx.data[0];
        const uint16_t plen = (uint16_t) (((uint16_t) link->rx.data[1] << 8) | link->rx.data[2]);
        const size_t total = 3u + (size_t) plen;
        if (link->rx.len < total) break;

        NetPacket pkt;
        pkt.type = type;
        pkt.length = plen;
        if (plen > 0 && plen <= NET_MAX_PAYLOAD) {
            memcpy(pkt.payload, link->rx.data + 3, plen);
        }
        link->rx.len -= total;
        if (link->rx.len) memmove(link->rx.data, link->rx.data + total, link->rx.len);

        if (plen > NET_MAX_PAYLOAD) continue;
        const int alive = net_handle_packet(client, &pkt);
        if (!alive) return 0;
    }
    return 1;
}

static void sdk_transport_send(int fd, const uint8_t *frames, size_t length) {
    if (!g_sdk) return;
    SdkLink *link = link_for_fd(g_sdk, fd);
    if (!link || link->client_closed || link->server_closed) return;
    q_push(&link->tx, frames, length);
}

static void sdk_transport_close(int fd) {
    if (!g_sdk) return;
    SdkLink *link = link_for_fd(g_sdk, fd);
    if (!link) return;
    link->server_closed = 1;
    link->added = 0;
}

static double sdk_transport_rx_at(int fd) {
    (void) fd;
    return g_sdk ? g_sdk->clock_s : 0.0;
}

static const ServerTransport g_sdk_transport = {
    .name = "kn_sdk",
    .poll = sdk_transport_poll,
    .send_frames = sdk_transport_send,
    .close = sdk_transport_close,
    .pong_received_at = sdk_transport_rx_at,
    .input_received_at = sdk_transport_rx_at,
    .flush = NULL,
};

static int sdk_loopback_send(int fd, uint8_t type, const void *payload, uint16_t length) {
    uint8_t hdr[3] = {type, (uint8_t) (length >> 8), (uint8_t) (length & 0xff)};
    sdk_transport_send(fd, hdr, sizeof(hdr));
    if (length > 0 && payload) sdk_transport_send(fd, (const uint8_t *) payload, length);
    return (int) (3u + length);
}

static void sdk_ks_server_host_event_cb(const char *channel, const uint8_t *payload, size_t len, void *user) {
    KnSdkServer *s = (KnSdkServer *) user;
    if (!s || s != g_sdk || !channel) return;
    kn_sdk_emit_host_event(s, -1, channel, payload, len);
}

// ------------------------------------------------------------------ lifecycle

KnSdkServer *kn_sdk_server_create(const KnSdkServerConfig *cfg) {
    if (!cfg || !cfg->map_json || g_sdk) return NULL;
    const size_t mlen = cfg->map_json_len ? cfg->map_json_len : strlen(cfg->map_json);
    cJSON *map_doc = cJSON_ParseWithLength(cfg->map_json, mlen);
    if (!map_doc) return NULL;

    KnSdkServer *s = calloc(1, sizeof(*s));
    if (!s) {
        cJSON_Delete(map_doc);
        return NULL;
    }
    s->map_doc = map_doc;
    s->tick_rate = cfg->tick_rate > 0 ? cfg->tick_rate : 60;
    s->max_players = (uint16_t) (cfg->max_players > 0 && cfg->max_players <= 64 ? cfg->max_players : 16);
    s->clock_s = 1.0;
    s->started_at = s->clock_s;

    g_sdk = s;
    g_server = &s->server;
    g_server->config.max_players = s->max_players;
    g_server->config.idle_timeout = 0.0f;
    g_server->config.idle_menu_timeout = 0.0f;
    g_server->config.idle_move_threshold = 0.0f;
    g_server->config.perms = 0;
    g_server->config.cheats_open = 0;
    g_server->game.lag_comp = 1;
    g_server->game.is_sandbox = 0;
    g_server->next_client_id = 0;
    pthread_mutex_init(&g_server->lock, NULL);

    const cJSON **maps = malloc(sizeof(*maps));
    int *modes = malloc(sizeof(*modes));
    if (!maps || !modes) {
        free(maps);
        free(modes);
        pthread_mutex_destroy(&g_server->lock);
        g_server = NULL;
        g_sdk = NULL;
        cJSON_Delete(map_doc);
        free(s);
        return NULL;
    }
    maps[0] = map_doc;
    modes[0] = cfg->mode_id >= 0 && mode_config(cfg->mode_id) ? cfg->mode_id : MODE_ID_FFA;

    server_set_clock(sdk_clock);
    net_set_loopback_send(sdk_loopback_send);
    server_log_set_writer(sdk_log_sink, NULL);

    g_server->game.server = g_server;
    game_configure(&g_server->game, NULL, maps, 1, modes, 1, NULL, 0, NULL, 0);
    // Mark SDK lobbies as custom-hosted so map.config (settings, cls, weps, knTPCam, customOnly weapons) applies.
    game_config_host(&g_server->game, NULL, GAME_HOST_CUSTOM);
    game_init(&g_server->game, 0, 0, 0);

    pthread_mutex_lock(&g_server->lock);
    net_install_game_hooks();
    g_server->game.hooks.sdk_allow_damage = hook_allow_damage;
    g_server->game.hooks.sdk_on_damage = hook_on_damage;
    g_server->game.hooks.sdk_on_kill = hook_on_kill;
    g_server->game.hooks.sdk_on_trigger = hook_on_trigger;
    g_server->game.hooks.sdk_on_round_end = hook_on_round_end;
    g_server->game.load_in_timer = 0.0f;
    if (g_server->game.bots && !cfg->enable_bots) g_server->game.bots->quota = 0;
    ks_server_round_init();
    ks_server_set_host_event_cb(sdk_ks_server_host_event_cb, s);
    accounts_init();
    // accounts_init() resets max_players from g_gs_config; restore the SDK instance's configured cap.
    g_server->config.max_players = s->max_players;
    g_server->game.config.max_players = s->max_players;
    pthread_mutex_unlock(&g_server->lock);

    if (!g_server->game.ready) {
        kn_sdk_server_destroy(s);
        return NULL;
    }
    return s;
}

static void sdk_free_player(Player *p) {
    if (!p) return;
    free(p->loadout);
    free(p->ammo);
    free(p->reloads);
    free(p->input_queue);
    free(p);
}

void kn_sdk_server_destroy(KnSdkServer *s) {
    if (!s || s != g_sdk) return;

    pthread_mutex_lock(&g_server->lock);
    accounts_shutdown();
    demo_rec_stop();
    while (g_server->client_count) net_remove_client(&g_server->clients[0]);
    ks_server_set_host_event_cb(NULL, NULL);
    ks_server_shutdown();
    pthread_mutex_unlock(&g_server->lock);

    if (s->ks) {
        ks_script_free(s->ks);
        s->ks = NULL;
    }
    if (s->ks_prog) {
        ks_program_free(s->ks_prog);
        s->ks_prog = NULL;
    }

    Game *game = &g_server->game;
    for (size_t i = 0; i < game->player_count; i++) sdk_free_player(game->players[i]);
    free(game->players);
    game->players = NULL;
    game->player_count = 0;
    game_bots_free(game);
    bot_chat_free(game);
    game_ai_free(game);
    object_manager_restore_map(game);
    if (game->map) map_fini(game->map);
    if (game->mode) mode_fini(game->mode);
    free(game->vote_kick);
    free((void *) game->maps);
    free(game->modes);
    game_config_free(game);
    free(game->weapons);
    free(game->classes);

    pthread_mutex_destroy(&g_server->lock);
    for (int i = 0; i < KN_SDK_MAX_CLIENTS; i++) {
        q_free(&s->links[i].rx);
        q_free(&s->links[i].tx);
    }
    cJSON_Delete(s->map_doc);
    server_log_set_writer(NULL, NULL);
    net_set_loopback_send(NULL);
    server_set_clock(NULL);
    g_server = NULL;
    g_sdk = NULL;
    free(s);
}

void kn_sdk_server_set_event_cb(KnSdkServer *s, KnSdkEventFn fn, void *user) {
    if (!s) return;
    s->event_cb = fn;
    s->event_user = user;
}

void kn_sdk_server_set_damage_filter(KnSdkServer *s, KnSdkDamageFilterFn fn, void *user) {
    if (!s) return;
    s->damage_filter = fn;
    s->damage_user = user;
}

int kn_sdk_server_drain_events(KnSdkServer *s, KnSdkEvent *out, int max_events) {
    if (!s || !out || max_events <= 0) return 0;
    int drained = 0;
    while (drained < max_events && s->event_count > 0) {
        out[drained] = s->event_ring[s->event_head];
        if (out[drained].type == KN_EV_KS_HOST_EVENT) {
            out[drained].data.ks_event.payload =
                out[drained].data.ks_event.payload_len > 0 ? out[drained].data.ks_event.inline_payload : NULL;
        }
        s->event_head = (s->event_head + 1) % KN_SDK_EVENT_RING_CAP;
        s->event_count--;
        drained++;
    }
    return drained;
}

void kn_sdk_server_step(KnSdkServer *s, double dt_s) {
    if (!s || s != g_sdk || !isfinite(dt_s) || dt_s <= 0.0) return;
    if (dt_s > 0.25) dt_s = 0.25;
    s->clock_s += dt_s;
    const float now = (float) (s->clock_s - s->started_at);

    KnSdkEvent uid_evs[KN_SDK_MAX_CLIENTS];
    int uid_ev_count = 0;

    pthread_mutex_lock(&g_server->lock);
    g_server->config.max_players = s->max_players;
    net_poll_clients();
    server_core_tick(now, (float) dt_s, s->clock_s);
    g_server->config.max_players = s->max_players;
    // Re-emit playerJoin whenever a client spawns or switches player uid so host bridges
    // keep staff keys in sync with ks_server_host.c's player->uid sender string.
    for (int i = 0; i < KN_SDK_MAX_CLIENTS && uid_ev_count < KN_SDK_MAX_CLIENTS; i++) {
        SdkLink *link = &s->links[i];
        if (!link->used || !link->added || link->client_closed || link->server_closed) continue;
        for (size_t c = 0; c < g_server->client_count; c++) {
            const ClientConnection *cc = &g_server->clients[c];
            if (cc->fd != link->fd) continue;
            const int cur_uid = cc->player ? cc->player->uid : cc->id;
            if (cur_uid >= 0 && cur_uid != link->last_uid) {
                link->last_uid = cur_uid;
                KnSdkEvent ev = {.type = KN_EV_PLAYER_JOIN};
                ev.data.player.uid = cur_uid;
                ev.data.player.client_fd = link->fd;
                uid_evs[uid_ev_count++] = ev;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_server->lock);

    for (int i = 0; i < uid_ev_count; i++) {
        sdk_emit(s, &uid_evs[i]);
    }
}

// ------------------------------------------------------------------ virtual clients

int kn_sdk_server_client_connect(KnSdkServer *s, const char *remote_ip) {
    if (!s || s != g_sdk) return -1;
    for (int i = 0; i < KN_SDK_MAX_CLIENTS; i++) {
        SdkLink *link = &s->links[i];
        if (link->used) continue;
        memset(link, 0, sizeof(*link));
        link->used = 1;
        link->fd = KN_SDK_FD_BASE + i;

        ClientConnection conn = {0};
        conn.fd = link->fd;
        conn.addr.sin_family = AF_INET;
        if (!remote_ip || inet_pton(AF_INET, remote_ip, &conn.addr.sin_addr) != 1) {
            conn.addr.sin_addr.s_addr = htonl(0x7f000001);
        }
        conn.transport = &g_sdk_transport;

        pthread_mutex_lock(&g_server->lock);
        g_server->config.max_players = s->max_players;
        link->added = 1;
        net_add_client(&conn);
        if (link->server_closed || !link->added) {
            q_free(&link->rx);
            q_free(&link->tx);
            link->used = 0;
            pthread_mutex_unlock(&g_server->lock);
            return -1;
        }
        const int joined_uid = g_server->client_count > 0
                                   ? (g_server->clients[g_server->client_count - 1].player
                                          ? g_server->clients[g_server->client_count - 1].player->uid
                                          : g_server->clients[g_server->client_count - 1].id)
                                   : -1;
        link->last_uid = joined_uid;
        pthread_mutex_unlock(&g_server->lock);

        KnSdkEvent ev = {.type = KN_EV_PLAYER_JOIN};
        ev.data.player.uid = joined_uid;
        ev.data.player.client_fd = link->fd;
        sdk_emit(s, &ev);
        return link->fd;
    }
    return -1;
}

int kn_sdk_server_client_uid(KnSdkServer *s, int fd) {
    if (!s || s != g_sdk || fd < 0) return -1;
    pthread_mutex_lock(&g_server->lock);
    int uid = -1;
    for (size_t i = 0; i < g_server->client_count; i++) {
        if (g_server->clients[i].fd == fd) {
            uid = g_server->clients[i].player ? g_server->clients[i].player->uid : g_server->clients[i].id;
            break;
        }
    }
    pthread_mutex_unlock(&g_server->lock);
    return uid;
}

int kn_sdk_server_client_set_staff(KnSdkServer *s, int fd, int is_staff) {
    if (!s || s != g_sdk || fd < 0) return 0;
    int found = 0;
    pthread_mutex_lock(&g_server->lock);
    for (size_t i = 0; i < g_server->client_count; i++) {
        ClientConnection *cc = &g_server->clients[i];
        if (cc->fd != fd) continue;
        cc->host_staff = is_staff ? 1 : 0;
        cc->host_staff_synced_uid = -1;
        const int cur_uid = cc->player ? cc->player->uid : cc->id;
        KsScript *ks = s->ks ? s->ks : ks_game_script(&g_server->game);
        if (ks && cur_uid >= 0 && ks_script_has_hook(ks, "hostSetStaff")) {
            char staff_arg[32];
            snprintf(staff_arg, sizeof(staff_arg), "%d|%d", cur_uid, is_staff ? 1 : 0);
            KsValue staff_val = ks_str(ks, staff_arg, strlen(staff_arg));
            if (ks_script_call_hook(ks, "hostSetStaff", &staff_val, 1) == 0) {
                cc->host_staff_synced_uid = is_staff ? cur_uid : -1;
            }
        }
        found = 1;
        break;
    }
    pthread_mutex_unlock(&g_server->lock);
    return found;
}

void kn_sdk_server_client_disconnect(KnSdkServer *s, int fd) {
    SdkLink *link = link_for_fd(s, fd);
    if (!link) return;
    link->client_closed = 1;
    if (!link->added) {
        q_free(&link->rx);
        q_free(&link->tx);
        link->used = 0;
    }
}

int kn_sdk_server_client_push_rx(KnSdkServer *s, int fd, const uint8_t *data, size_t len) {
    SdkLink *link = link_for_fd(s, fd);
    if (!link || link->client_closed || link->server_closed) return 0;
    return q_push(&link->rx, data, len);
}

int kn_sdk_server_client_pop_tx(KnSdkServer *s, int fd, uint8_t *out, size_t cap) {
    SdkLink *link = link_for_fd(s, fd);
    if (!link) return -1;
    if (cap > 0 && !out) return -1;
    if (link->tx.len > 0) return (int) q_pop(&link->tx, out, cap);
    if (link->server_closed) {
        q_free(&link->rx);
        q_free(&link->tx);
        link->used = 0;
        return -1;
    }
    return 0;
}

// ------------------------------------------------------------------ host controls

int kn_sdk_teleport_player(KnSdkServer *s, int uid, float x, float y, float z, float yaw, float pitch) {
    if (!s || s != g_sdk) return 0;
    if (!isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(yaw) || !isfinite(pitch)) return 0;
    pthread_mutex_lock(&g_server->lock);
    Player *p = game_find_player(&g_server->game, uid);
    if (p) {
        p->position = (vec3) {x, y, z};
        p->velocity = (vec3) {0.0f, 0.0f, 0.0f};
        p->direction = (vec2) {player_clamp_pitch(pitch), player_wrap_yaw(yaw)};
    }
    pthread_mutex_unlock(&g_server->lock);
    return p != NULL;
}

int kn_sdk_set_player_flags(KnSdkServer *s, int uid, uint32_t flags) {
    if (!s || s != g_sdk) return 0;
    pthread_mutex_lock(&g_server->lock);
    Player *p = game_find_player(&g_server->game, uid);
    if (p) {
        const unsigned char next_noclip = (unsigned char) ((flags & KN_PFLAG_NOCLIP) != 0);
        p->noclip = next_noclip;
        p->frozen = (unsigned char) ((flags & KN_PFLAG_FROZEN) != 0);
        p->lock_shooting = (unsigned char) ((flags & KN_PFLAG_LOCK_SHOOTING) != 0);
        p->lock_melee = (unsigned char) ((flags & KN_PFLAG_LOCK_MELEE) != 0);
        for (size_t i = 0; i < g_server->client_count; i++) {
            ClientConnection *client = &g_server->clients[i];
            if (client->player != p) continue;
            client->keep.set |= PLAYER_KEEP_NOCLIP;
            client->keep.noclip = next_noclip;
            const NetCheatPacket packet = {.flag = (uint8_t) NET_CHEAT_NOCLIP, .on = next_noclip};
            net_send_packet(client->fd, NET_PACKET_CHEAT, &packet, sizeof(packet));
            break;
        }
    }
    pthread_mutex_unlock(&g_server->lock);
    return p != NULL;
}

int kn_sdk_register_weapon(KnSdkServer *s, const KnSdkWeaponDef *def) {
    if (!s || s != g_sdk || !def || def->id < 0 || def->id > KN_SDK_WEAPON_ID_MAX) return 0;

    pthread_mutex_lock(&g_server->lock);
    Game *game = &g_server->game;
    const size_t target = (size_t) def->id;

    // Reuse the existing custom slot when re-registering the same custom weapon id.
    int slot = -1;
    if (target < game->weapon_count && game->weapons[target] >= &s->custom_weapons[0] &&
        game->weapons[target] < &s->custom_weapons[s->custom_weapon_count]) {
        slot = (int) (game->weapons[target] - &s->custom_weapons[0]);
    } else {
        if (s->custom_weapon_count >= KN_SDK_CUSTOM_WEAPONS_MAX) {
            pthread_mutex_unlock(&g_server->lock);
            return 0;
        }
        slot = s->custom_weapon_count;
    }

    if (target >= game->weapon_count) {
        const size_t next = target + 1;
        Weapon **grown = realloc(game->weapons, next * sizeof(*grown));
        if (!grown) {
            pthread_mutex_unlock(&g_server->lock);
            return 0;
        }
        for (size_t i = game->weapon_count; i < next; i++) grown[i] = NULL;
        game->weapons = grown;
        game->weapon_count = next;
    }

    if (slot == s->custom_weapon_count) s->custom_weapon_count++;
    Weapon *w = &s->custom_weapons[slot];
    if (game->weapons[target] && game->weapons[target] != w) *w = *game->weapons[target];
    else if (!game->weapons[target]) *w = g_pistol;

    snprintf(s->custom_weapon_names[slot], sizeof(s->custom_weapon_names[slot]), "%s", def->name ? def->name : "Custom");
    w->name = s->custom_weapon_names[slot];
    w->melee = (unsigned char) (def->kind == KN_WEP_MELEE);
    w->projectile = (unsigned char) (def->kind == KN_WEP_PROJECTILE);
    w->type = (unsigned char) (def->kind == KN_WEP_MELEE ? 2 : 0);
    w->damage = def->damage;
    w->headshot_mlt = def->head_multiplier > 0.0f ? def->head_multiplier : 1.5f;
    w->shots = (unsigned int) (def->pellets > 0 ? def->pellets : 1);
    w->spread = def->spread_rad;
    w->ammo = (unsigned int) (def->magazine_rounds > 0 ? def->magazine_rounds : 0);
    w->reload_time = def->reload_ms > 0.0f ? def->reload_ms / 1000.0f : 1.0f;
    w->rate = def->cooldown_ms > 0.0f ? def->cooldown_ms / 1000.0f : 0.15f;
    w->range = def->range > 0.0f ? def->range : 500.0f;
    w->damage_drop = def->damage_drop;
    game->weapons[target] = w;
    pthread_mutex_unlock(&g_server->lock);
    return 1;
}

void kn_sdk_emit_host_event(KnSdkServer *s, int uid, const char *channel, const uint8_t *payload, size_t len) {
    if (!s) return;
    KnSdkEvent ev = {.type = KN_EV_KS_HOST_EVENT};
    ev.data.ks_event.uid = uid;
    if (channel) snprintf(ev.data.ks_event.channel, sizeof(ev.data.ks_event.channel), "%s", channel);
    ev.data.ks_event.payload = payload;
    ev.data.ks_event.payload_len = payload ? len : 0;
    sdk_emit(s, &ev);
}

// ------------------------------------------------------------------ KrunkScript bridge

static double sdk_ks_now_ms(void *user) {
    const KnSdkServer *s = (const KnSdkServer *) user;
    return s ? s->clock_s * 1000.0 : 0.0;
}

static void sdk_ks_log(void *user, int is_error, const char *line) {
    KnSdkServer *s = (KnSdkServer *) user;
    if (!s || !line) return;
    kn_sdk_emit_host_event(s, -1, is_error ? "ks.error" : "ks.log",
                           (const uint8_t *) line, strlen(line));
}

static KsValue sdk_ks_emit_common(KsScript *ks, void *user, const KsValue *args, int argc, int has_uid_arg) {
    KnSdkServer *s = (KnSdkServer *) user;
    if (!s || argc < 1) return ks_bool(0);

    char channel[64] = "";
    ks_to_string(ks, args[0], channel, sizeof(channel));
    if (!channel[0]) return ks_bool(0);

    int uid = -1;
    if (has_uid_arg && argc >= 3 && args[2].tag == KS_NUM) {
        uid = (int) ks_to_number(args[2]);
    }

    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    char payload_buf[KN_SDK_EVENT_PAYLOAD_MAX];
    if (argc >= 2 && args[1].tag != KS_UNDEF && args[1].tag != KS_NULL) {
        size_t slen = 0;
        const char *str = ks_str_utf8(args[1], &slen);
        if (str) {
            payload = (const uint8_t *) str;
            payload_len = slen;
        } else {
            payload_len = ks_to_string(ks, args[1], payload_buf, sizeof(payload_buf));
            if (payload_len >= sizeof(payload_buf)) payload_len = sizeof(payload_buf) - 1;
            payload = (const uint8_t *) payload_buf;
        }
    }

    kn_sdk_emit_host_event(s, uid, channel, payload, payload_len);
    return ks_bool(1);
}

static KsValue sdk_ks_host_emit(KsScript *ks, void *user, const KsValue *args, int argc) {
    return sdk_ks_emit_common(ks, user, args, argc, 1);
}

static KsValue sdk_ks_network_send(KsScript *ks, void *user, const KsValue *args, int argc) {
    return sdk_ks_emit_common(ks, user, args, argc, 1);
}

static KsValue sdk_ks_network_broadcast(KsScript *ks, void *user, const KsValue *args, int argc) {
    return sdk_ks_emit_common(ks, user, args, argc, 0);
}

static KsValue sdk_ks_scene_set_gate(KsScript *ks, void *user, const KsValue *args, int argc) {
    KnSdkServer *s = (KnSdkServer *) user;
    if (!s || !g_server || !g_server->game.map || !game_is_authority(&g_server->game) || argc < 2) {
        return ks_bool(0);
    }
    char tag[128];
    ks_to_string(ks, args[0], tag, sizeof(tag));
    if (!tag[0]) return ks_bool(0);
    const KsValue active_val = args[1];
    int active = 1;
    if (active_val.tag == KS_BOOL) active = active_val.as.b != 0;
    else if (active_val.tag == KS_NUM) active = active_val.as.num != 0.0 && !isnan(active_val.as.num);
    else if (active_val.tag == KS_NULL || active_val.tag == KS_UNDEF) active = 0;
    return ks_bool(game_set_gate_by_tag(&g_server->game, tag, active) > 0);
}

static KsApiImpl g_sdk_ks_api[KS_API_COUNT];
static pthread_once_t g_sdk_ks_api_once = PTHREAD_ONCE_INIT;

static void sdk_ks_api_init_once(void) {
    memset(g_sdk_ks_api, 0, sizeof(g_sdk_ks_api));
    g_sdk_ks_api[KS_API_NETWORK_SEND].fn = sdk_ks_network_send;
    g_sdk_ks_api[KS_API_NETWORK_BROADCAST].fn = sdk_ks_network_broadcast;
    g_sdk_ks_api[KS_API_SCENE_SETGATE].fn = sdk_ks_scene_set_gate;
#ifdef KS_API_HOST_EMIT
    g_sdk_ks_api[KS_API_HOST_EMIT].fn = sdk_ks_host_emit;
#else
    const int host_emit_id = ks_api_find("HOST.emit");
    if (host_emit_id >= 0 && host_emit_id < KS_API_COUNT) g_sdk_ks_api[host_emit_id].fn = sdk_ks_host_emit;
#endif
}

static const KsApiImpl *sdk_ks_api_table(void) {
    pthread_once(&g_sdk_ks_api_once, sdk_ks_api_init_once);
    return g_sdk_ks_api;
}

static int sdk_ks_attach_program(KnSdkServer *s, KsProgram *prog, char *err_buf, size_t err_cap) {
    static KN_SERVER_TLS KsHost host = {
        .side = KS_SIDE_SERVER,
        .log = sdk_ks_log,
        .now_ms = sdk_ks_now_ms,
        .api = NULL,
    };
    host.api = sdk_ks_api_table();
    KsScript *next_ks = ks_script_new(prog, &host, s);
    if (!next_ks || ks_script_failed(next_ks)) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "ks_script_new failed");
        if (next_ks) ks_script_free(next_ks);
        ks_program_free(prog);
        return 0;
    }
    if (s->ks) {
        ks_script_free(s->ks);
        s->ks = NULL;
    }
    if (s->ks_prog) {
        ks_program_free(s->ks_prog);
        s->ks_prog = NULL;
    }
    s->ks_prog = prog;
    s->ks = next_ks;
    if (ks_script_has_hook(s->ks, "start")) ks_script_call_hook(s->ks, "start", NULL, 0);
    return 1;
}

int kn_sdk_ks_eval(KnSdkServer *s, const char *source, char *err_buf, size_t err_cap) {
    if (!s || !source) return 0;
    KsDiag diag = {0};
    KsProgram *prog = ks_compile(source, strlen(source), KS_SIDE_SERVER, &diag, NULL, 0, NULL);
    if (!prog) {
        if (err_buf && err_cap) ks_diag_format(&diag, err_buf, err_cap);
        return 0;
    }
    return sdk_ks_attach_program(s, prog, err_buf, err_cap);
}

size_t kn_sdk_ks_compile_bytecode(const char *source, int side,
                                  const uint8_t *hmac_key, size_t key_len,
                                  uint32_t scramble_seed,
                                  uint8_t *out, size_t cap,
                                  char *err_buf, size_t err_cap) {
    if (!source) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "missing KrunkScript source");
        return 0;
    }
    const KsSide ks_side = side == 0 ? KS_SIDE_CLIENT : side == 2 ? KS_SIDE_SHARED : KS_SIDE_SERVER;
    KsDiag diag = {0};
    KsProgram *prog = ks_compile(source, strlen(source), ks_side, &diag, NULL, 0, NULL);
    if (!prog) {
        if (err_buf && err_cap) ks_diag_format(&diag, err_buf, err_cap);
        return 0;
    }
    const size_t n = ks_program_serialize(prog, hmac_key, key_len, scramble_seed, out, cap);
    ks_program_free(prog);
    if (n == 0 && err_buf && err_cap) snprintf(err_buf, err_cap, "ks_program_serialize failed");
    return n;
}

int kn_sdk_ks_verify_bytecode(const uint8_t *buf, size_t len,
                              const uint8_t *hmac_key, size_t key_len,
                              char *err_buf, size_t err_cap) {
    if (!buf || len == 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "invalid bytecode buffer");
        return 0;
    }
    KsDiag diag = {0};
    KsProgram *prog = ks_program_verify_and_load(buf, len, hmac_key, key_len, &diag);
    if (!prog) {
        if (err_buf && err_cap) {
            if (diag.message[0]) ks_diag_format(&diag, err_buf, err_cap);
            else snprintf(err_buf, err_cap, "bytecode verification failed");
        }
        return 0;
    }
    ks_program_free(prog);
    return 1;
}

int kn_sdk_ks_load_bytecode(KnSdkServer *s, const uint8_t *buf, size_t len,
                            const uint8_t *hmac_key, size_t key_len,
                            char *err_buf, size_t err_cap) {
    if (!s || !buf || len == 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "invalid bytecode buffer");
        return 0;
    }
    KsDiag diag = {0};
    KsProgram *prog = ks_program_verify_and_load(buf, len, hmac_key, key_len, &diag);
    if (!prog) {
        if (err_buf && err_cap) {
            if (diag.message[0]) ks_diag_format(&diag, err_buf, err_cap);
            else snprintf(err_buf, err_cap, "bytecode verification failed");
        }
        return 0;
    }
    return sdk_ks_attach_program(s, prog, err_buf, err_cap);
}

int kn_sdk_ks_call(KnSdkServer *s, const char *fn_name, const char *payload_json) {
    if (!s || s != g_sdk || !fn_name) return 0;
    pthread_mutex_lock(&g_server->lock);
    KsScript *ks = s->ks ? s->ks : ks_game_script(&g_server->game);
    int ok = 0;
    if (ks && ks_script_has_hook(ks, fn_name)) {
        if (payload_json) {
            KsValue arg = ks_str(ks, payload_json, strlen(payload_json));
            ok = ks_script_call_hook(ks, fn_name, &arg, 1) == 0;
        } else {
            ok = ks_script_call_hook(ks, fn_name, NULL, 0) == 0;
        }
    }
    pthread_mutex_unlock(&g_server->lock);
    return ok;
}

// ------------------------------------------------------------------ snapshot & queries

size_t kn_sdk_server_snapshot_json(KnSdkServer *s, char *out, size_t cap) {
    if (!s || s != g_sdk || !out || cap < 2) return 0;
    pthread_mutex_lock(&g_server->lock);
    const Game *game = &g_server->game;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "now", game->now);
    cJSON_AddNumberToObject(root, "clients", (double) g_server->client_count);
    cJSON *players = cJSON_AddArrayToObject(root, "players");
    for (size_t i = 0; i < game->player_count; i++) {
        const Player *p = game->players[i];
        if (!p) continue;
        cJSON *po = cJSON_CreateObject();
        cJSON_AddNumberToObject(po, "uid", p->uid);
        cJSON_AddStringToObject(po, "name", p->name);
        cJSON_AddBoolToObject(po, "active", p->active != 0);
        cJSON_AddNumberToObject(po, "hp", p->health);
        cJSON *pos = cJSON_AddArrayToObject(po, "pos");
        cJSON_AddItemToArray(pos, cJSON_CreateNumber(p->position.x));
        cJSON_AddItemToArray(pos, cJSON_CreateNumber(p->position.y));
        cJSON_AddItemToArray(pos, cJSON_CreateNumber(p->position.z));
        cJSON *dir = cJSON_AddArrayToObject(po, "dir");
        cJSON_AddItemToArray(dir, cJSON_CreateNumber(p->direction.x));
        cJSON_AddItemToArray(dir, cJSON_CreateNumber(p->direction.y));
        cJSON_AddItemToArray(players, po);
    }
    pthread_mutex_unlock(&g_server->lock);

    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return 0;
    const size_t n = strlen(printed);
    if (n >= cap) {
        free(printed);
        return 0;
    }
    memcpy(out, printed, n + 1);
    free(printed);
    return n;
}

int kn_sdk_server_player_count(const KnSdkServer *s) {
    if (!s || s != g_sdk) return 0;
    return (int) g_server->game.player_count;
}

int kn_sdk_server_client_count(const KnSdkServer *s) {
    if (!s || s != g_sdk) return 0;
    return (int) g_server->client_count;
}
