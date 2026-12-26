// NET_EXT_KN_BOT_PATH body (shared/include/bot_path_net.h): fill on the authority, decode on
// the client. The route comes from bot_path_current() (module bots-nav, bot_path.h): point 0
// is the bot's feet (segment 0's `from`), every further point a segment's `to`, with the
// segment's kind / flags on the point it ends at.
#include <bot_path_net.h>
#include <bot_path.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(NetBotPathPoint) == 16, "NetBotPathPoint wire size");
_Static_assert(offsetof(NetBotPathPacket, points) == 60, "NetBotPathPacket header wire size");

static void wr_u32_le(uint8_t *dst, const uint32_t v) {
    dst[0] = (uint8_t) (v & 0xffu);
    dst[1] = (uint8_t) ((v >> 8) & 0xffu);
    dst[2] = (uint8_t) ((v >> 16) & 0xffu);
    dst[3] = (uint8_t) ((v >> 24) & 0xffu);
}

static void wr_i32_le(uint8_t *dst, const int32_t v) { wr_u32_le(dst, (uint32_t) v); }

static void wr_f32_le(uint8_t *dst, const float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    wr_u32_le(dst, bits);
}

static uint32_t rd_u32_le(const uint8_t *src) {
    return (uint32_t) src[0] | ((uint32_t) src[1] << 8) | ((uint32_t) src[2] << 16) | ((uint32_t) src[3] << 24);
}

static int32_t rd_i32_le(const uint8_t *src) { return (int32_t) rd_u32_le(src); }

static float rd_f32_le(const uint8_t *src) {
    const uint32_t bits = rd_u32_le(src);
    float v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static void wr_vec3_le(uint8_t *dst, const vec3 v) {
    wr_f32_le(dst + 0, v.x);
    wr_f32_le(dst + 4, v.y);
    wr_f32_le(dst + 8, v.z);
}

static void rd_vec3_le(const uint8_t *src, float out[3]) {
    out[0] = rd_f32_le(src + 0);
    out[1] = rd_f32_le(src + 4);
    out[2] = rd_f32_le(src + 8);
}

uint16_t bot_path_packet_fill(Game *game, const GameBot *bot, NetBotPathPacket *out) {
    if (!bot || !out || !bot->player) return 0;
    memset(out, 0, sizeof(*out));
    uint8_t *wire = (uint8_t *) out;
    int32_t target_sid = -1;
    uint8_t flags = 0;
    uint8_t n = 0;

    wr_i32_le(wire + offsetof(NetBotPathPacket, bot_sid), bot->uid);
    wire[offsetof(NetBotPathPacket, state)] = (uint8_t) bot->state;
    snprintf((char *) (wire + offsetof(NetBotPathPacket, state_name)), NET_BOT_PATH_STATE_SIZE, "%s", bot_state_name(bot->state));
    if (bot->player->active) flags |= NET_BOT_PATH_ACTIVE;

    vec3 goal;
    if (bot_path_goal(bot, &goal)) {
        flags |= NET_BOT_PATH_HAS_GOAL;
        wr_vec3_le(wire + offsetof(NetBotPathPacket, goal), goal);
    }
    if (bot->path_stranded) flags |= NET_BOT_PATH_STRANDED;

    if (bot->target_uid >= 0) {
        target_sid = bot->target_uid;
        const Player *target = game ? game_find_player(game, bot->target_uid) : NULL;
        if (target) {
            flags |= NET_BOT_PATH_HAS_TARGET;
            wr_vec3_le(wire + offsetof(NetBotPathPacket, target), target->position);
            if (bot->sees_target) flags |= NET_BOT_PATH_SEES_TARGET;
        }
    }
    wr_i32_le(wire + offsetof(NetBotPathPacket, target_sid), target_sid);
    if (bot->have_seen || bot->target_uid >= 0) {
        flags |= NET_BOT_PATH_HAS_LAST_KNOWN;
        wr_vec3_le(wire + offsetof(NetBotPathPacket, last_known), bot->last_known);
    }

    BotPathSegment segments[BOT_PATH_SEGMENTS_MAX];
    const int count = bot_path_current(bot, segments, BOT_PATH_SEGMENTS_MAX);
    if (count > 0) {
        const int shown = count < NET_BOT_PATH_POINTS_MAX - 1 ? count : NET_BOT_PATH_POINTS_MAX - 1;
        if (shown < count) flags |= NET_BOT_PATH_TRUNCATED;
        uint8_t *pt = wire + offsetof(NetBotPathPacket, points);
        wr_vec3_le(pt, segments[0].from);
        pt[offsetof(NetBotPathPoint, kind)] = BOT_PATH_WALK;
        pt[offsetof(NetBotPathPoint, flags)] = 0;
        for (int i = 0; i < shown; i++) {
            pt = wire + offsetof(NetBotPathPacket, points) + (size_t) (i + 1) * sizeof(NetBotPathPoint);
            wr_vec3_le(pt, segments[i].to);
            pt[offsetof(NetBotPathPoint, kind)] = segments[i].kind;
            pt[offsetof(NetBotPathPoint, flags)] = segments[i].flags;
        }
        n = (uint8_t) (shown + 1);
        if (segments[count - 1].flags & BOT_PATH_FLAG_PARTIAL) flags |= NET_BOT_PATH_PARTIAL;
    }
    wire[offsetof(NetBotPathPacket, flags)] = flags;
    wire[offsetof(NetBotPathPacket, n)] = n;
    return (uint16_t) NET_BOT_PATH_SIZE(n);
}

int bot_path_packet_decode(const void *body, const uint16_t length, NetBotPathPacket *out) {
    if (!body || !out || length < NET_BOT_PATH_SIZE(0)) return 0;
    const uint8_t *src = (const uint8_t *) body;
    memset(out, 0, sizeof(*out));
    const uint8_t n = src[offsetof(NetBotPathPacket, n)];
    if (n > NET_BOT_PATH_POINTS_MAX || length < NET_BOT_PATH_SIZE(n)) return 0;

    out->bot_sid = rd_i32_le(src + offsetof(NetBotPathPacket, bot_sid));
    out->target_sid = rd_i32_le(src + offsetof(NetBotPathPacket, target_sid));
    out->state = src[offsetof(NetBotPathPacket, state)];
    out->flags = src[offsetof(NetBotPathPacket, flags)];
    out->n = n;
    out->reserved = src[offsetof(NetBotPathPacket, reserved)];
    memcpy(out->state_name, src + offsetof(NetBotPathPacket, state_name), NET_BOT_PATH_STATE_SIZE);
    out->state_name[NET_BOT_PATH_STATE_SIZE - 1] = 0;
    rd_vec3_le(src + offsetof(NetBotPathPacket, goal), out->goal);
    rd_vec3_le(src + offsetof(NetBotPathPacket, target), out->target);
    rd_vec3_le(src + offsetof(NetBotPathPacket, last_known), out->last_known);
    for (int i = 0; i < n; i++) {
        const uint8_t *pt = src + offsetof(NetBotPathPacket, points) + (size_t) i * sizeof(NetBotPathPoint);
        out->points[i].x = rd_f32_le(pt + offsetof(NetBotPathPoint, x));
        out->points[i].y = rd_f32_le(pt + offsetof(NetBotPathPoint, y));
        out->points[i].z = rd_f32_le(pt + offsetof(NetBotPathPoint, z));
        out->points[i].kind = pt[offsetof(NetBotPathPoint, kind)];
        out->points[i].flags = pt[offsetof(NetBotPathPoint, flags)];
        out->points[i].reserved[0] = pt[offsetof(NetBotPathPoint, reserved)];
        out->points[i].reserved[1] = pt[offsetof(NetBotPathPoint, reserved) + 1];
    }
    return 1;
}
