// v10 <-> native packet mappings (server/bridge/v10_translate.c): the C port of the pure part of
// net-bridge/v10Translate.test.ts's fixtures, the way net-bridge/v10Proxy.test.ts builds them (its
// layout blocks, before its socket part), plus the msgpack codec of the v10 frames against bytes the
// TS codec (net-bridge/utils.ts, msgpack-lite) produced. Each CHECK names the TS assertion it ports.
// Prints "v10_translate_test: N checks, M failed" and exits 1 on any failure.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "krunker_proto.h"
#include "progression.h" /* PROGRESSION_MEDAL_COUNT: the END_MEDALS indexes */
#include "v10_translate.h"
#include "net_ext.h"
#include "weapons.h" /* weapon_shot_trail: the server's NetShotPacket.trail rule (the SHOT trail classes below) */


static int g_checks, g_failures;
#define T_EN_LENGTH_V10 35 // the v10 "en" array (v10.js 208129)

static int32_t rd(const uint8_t *b, size_t at) { return (int32_t)((uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24); }
static float rdf(const uint8_t *b, size_t at) { uint32_t u = (uint32_t)rd(b, at); float f; memcpy(&f, &u, 4); return f; }
static V10Out g_state_out; // keeps the arena of the state records the checks read
static KrunkerValue state_rec_value(const V10StateRec *r) { return v10_state_record(&g_state_out, r); }

#define CHECK(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } \
} while (0)

// ---- expected values, built with the KRUNKER_V_* macros; vequal compares exactly (doubles included)

static KrunkerValue kv_arr(int n, const KrunkerValue *items) {
    KrunkerValue *copy = malloc(sizeof(KrunkerValue) * (size_t)(n ? n : 1));
    if (n) memcpy(copy, items, sizeof(KrunkerValue) * (size_t)n);
    return KRUNKER_V_ARRAY(copy, (uint32_t)n);
}
static KrunkerValue kv_map(int n, const char *const *keys, const KrunkerValue *vals) {
    KrunkerValue *kv = malloc(sizeof(KrunkerValue) * (size_t)(2 * (n ? n : 1)));
    for (int i = 0; i < n; i++) {
        kv[2 * i] = KRUNKER_V_STR(keys[i]);
        kv[2 * i + 1] = vals[i];
    }
    return KRUNKER_V_MAP(kv, (uint32_t)n);
}
#define ARR(...) kv_arr((int)(sizeof((KrunkerValue[]){__VA_ARGS__}) / sizeof(KrunkerValue)), (KrunkerValue[]){__VA_ARGS__})
#define N(x) KRUNKER_V_NUM(x)
#define S(s) KRUNKER_V_STR(s)
#define B(b) KRUNKER_V_BOOL(b)
#define NIL KRUNKER_V_NIL

static int vequal(const KrunkerValue *a, const KrunkerValue *b) {
    if (!a || !b) return a == b;
    if (a->type != b->type) return 0;
    switch ((KrunkerValueType)a->type) {
    case KRUNKER_NIL: return 1;
    case KRUNKER_BOOL: return (a->u.boolean != 0) == (b->u.boolean != 0);
    case KRUNKER_NUM: return a->u.num == b->u.num || (isnan(a->u.num) && isnan(b->u.num));
    case KRUNKER_STR: return a->len == b->len && memcmp(a->u.str, b->u.str, a->len) == 0;
    case KRUNKER_ARRAY:
        if (a->len != b->len) return 0;
        for (uint32_t i = 0; i < a->len; i++)
            if (!vequal(&a->u.items[i], &b->u.items[i])) return 0;
        return 1;
    case KRUNKER_MAP:
        if (a->len != b->len) return 0;
        for (uint32_t i = 0; i < 2 * a->len; i++)
            if (!vequal(&a->u.items[i], &b->u.items[i])) return 0;
        return 1;
    default: return 0;
    }
}

// the message `idx` of o: its label and args equal the expected ones
static int msg_is(const V10Out *o, size_t idx, const char *label, const KrunkerValue *want, uint32_t wantc) {
    if (idx >= o->count) return 0;
    const V10Msg *m = &o->msgs[idx];
    if (strcmp(m->label, label) || m->argc != wantc) return 0;
    for (uint32_t i = 0; i < wantc; i++)
        if (!vequal(&m->args[i], &want[i])) return 0;
    return 1;
}
#define MSG_IS(o, idx, label, ...) do { \
    const KrunkerValue want_[] = {__VA_ARGS__}; \
    CHECK(msg_is((o), (idx), (label), want_, sizeof want_ / sizeof want_[0]), "message %zu is %s with the TS arguments", (size_t)(idx), (label)); \
} while (0)

static const KrunkerValue *map_get_v(const KrunkerValue *m, const char *key) {
    for (uint32_t i = 0; m && m->type == KRUNKER_MAP && i < m->len; i++) {
        const KrunkerValue *k = &m->u.items[2 * i];
        if (k->len == strlen(key) && !memcmp(k->u.str, key, k->len)) return &m->u.items[2 * i + 1];
    }
    return NULL;
}
static int stop_has(const V10Out *o, const char *part) { return o->stop && strstr(o->stop, part) != NULL; }

// ---- the TS buffer builders (v10Proxy.test.ts): little endian, the layouts of shared.h

static void put_i32(uint8_t *b, size_t at, int32_t v) { uint32_t u = (uint32_t)v; for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(u >> (8 * i)); }
static void put_u16(uint8_t *b, size_t at, uint16_t v) { b[at] = (uint8_t)v; b[at + 1] = (uint8_t)(v >> 8); }
static void put_f32(uint8_t *b, size_t at, float v) { uint32_t u; memcpy(&u, &v, 4); put_i32(b, at, (int32_t)u); }
static void put_f64(uint8_t *b, size_t at, double v) { uint64_t u; memcpy(&u, &v, 8); put_i32(b, at, (int32_t)(uint32_t)u); put_i32(b, at + 4, (int32_t)(uint32_t)(u >> 32)); }
static void put_str(uint8_t *b, size_t at, const char *s, size_t cap) { size_t n = strlen(s); if (n > cap) n = cap; memcpy(b + at, s, n); }

typedef struct { int32_t x; } Unused;

static void mode_state(uint8_t *b, int32_t team0, int32_t team1, int32_t lives, int locked, const char *message, int32_t objective,
                       int32_t move_lock, int32_t objective_weapon /* -1 none */) {
    memset(b, 0, 387);
    put_i32(b, 0, 0);
    put_i32(b, 4, team0);
    put_i32(b, 8, team1);
    put_str(b, 12, "AT BASE", 32);
    put_str(b, 44, "AT BASE", 32);
    put_i32(b, 76, objective);
    put_i32(b, 80, objective_weapon);
    b[84] = (uint8_t)move_lock;
    b[85] = (uint8_t)locked;
    put_i32(b, 86, lives);
    put_str(b, 291, message, 96);
}
typedef struct { float x, y, z; int32_t carrier, team, uid; int active; } Flag;
static void mode_state_flags(uint8_t *b, const Flag *flags, int n) {
    b[90] = (uint8_t)n;
    for (int f = 0; f < n; f++) {
        const size_t at = 91 + (size_t)f * 25;
        put_f32(b, at, flags[f].x);
        put_f32(b, at + 4, flags[f].y);
        put_f32(b, at + 8, flags[f].z);
        put_i32(b, at + 12, flags[f].carrier);
        put_i32(b, at + 16, flags[f].team);
        put_i32(b, at + 20, flags[f].uid);
        b[at + 24] = flags[f].active ? 1 : 0;
    }
}
static void object_state(uint8_t *b, int32_t uid, uint8_t kind, int32_t value) { put_i32(b, 0, uid); b[4] = kind; put_i32(b, 5, value); }

typedef struct {
    int32_t uid; int is_you, active, class_index, team; float health; int32_t max_health;
    float pos[3]; float dir[2]; const char *name; int32_t secondary;
    int32_t hat, body, hair, skin_color, dye, waist, face, head, back, shoe, pet, wrist, charm0, charm1, player_card;
    float head_mlt;
} TSpawn;
static void spawn_buf(uint8_t *b, const TSpawn *s) {
    memset(b, 0, 150);
    put_i32(b, 0, s->uid);
    b[4] = s->is_you; b[5] = s->active;
    put_i32(b, 6, s->class_index);
    put_i32(b, 10, s->team);
    put_f32(b, 14, s->health);
    put_i32(b, 18, s->max_health);
    for (int i = 0; i < 3; i++) put_f32(b, 22 + 4 * (size_t)i, s->pos[i]);
    for (int i = 0; i < 2; i++) put_f32(b, 34 + 4 * (size_t)i, s->dir[i]);
    put_str(b, 42, s->name, 32);
    put_i32(b, 74, s->secondary);
    const int32_t cos[7] = {s->skin_color, s->hair, s->hat, s->body, s->waist, s->face, s->dye};
    for (int i = 0; i < 7; i++) put_i32(b, 78 + 4 * (size_t)i, cos[i]);
    put_i32(b, 106, -1);
    put_f32(b, 110, s->head_mlt);
    const int32_t v7[9] = {s->head, s->back, s->shoe, s->pet, s->wrist, s->charm0, s->charm1, s->player_card, -1};
    for (int i = 0; i < 9; i++) put_i32(b, 114 + 4 * (size_t)i, v7[i]);
}
static TSpawn default_spawn(void) {
    TSpawn s;
    memset(&s, 0, sizeof s);
    s.is_you = 0; s.active = 1; s.health = 100; s.max_health = 100; s.head_mlt = 1;
    s.hat = s.body = s.hair = s.skin_color = s.dye = s.waist = s.face = -1;
    s.head = s.back = s.shoe = s.pet = s.wrist = s.charm0 = s.charm1 = s.player_card = -1;
    s.secondary = -1;
    return s;
}


int main(void) {
    // ---- layout of the translated ENT (v10Proxy.test.ts 38-100)
    {
        KrunkerValue en[T_EN_LENGTH_V10];
        for (int i = 0; i < T_EN_LENGTH_V10; i++) en[i] = N(-1);
        en[0] = N(2);                       // EN.CLASS
        en[5] = N(5);                       // SECONDARY
        en[1] = N(7);                       // SPRAY
        en[2] = ARR(N(11), N(12));          // SKINS
        en[9] = N(13);                      // MELEE
        en[11] = N(0.5);                    // LAG_COMP
        en[12] = N(-1);                     // ATTACH
        en[6] = N(0);                       // SPECTATE
        en[7] = N(1);                       // CHALLENGE
        en[19] = N(1);                      // ANON
        en[3] = N(3);                       // HAT
        en[4] = N(4);                       // BODY
        en[14] = N(6);                      // DYE
        en[16] = N(8);                      // WAIST
        en[20] = N(9);                      // FACE
        en[10] = N(10);                     // SKIN_COLOR
        en[17] = N(-1);                     // HAIR
        en[22] = N(1);                      // VERIFIED
        en[23] = N(0);                      // PREMIUM
        en[24] = N(1);                      // CUSTOM_BADGE
        en[15] = N(15);                     // SHOE
        en[21] = N(21);                     // PET
        en[25] = N(25);                     // WRIST
        en[29] = ARR(N(30), N(31));         // CHARMS
        en[30] = N(33);                     // BACK
        en[31] = N(34);                     // HEAD
        en[32] = N(35);                     // PLAYER_CARD
        en[33] = B(0);                      // RANK_BADGE (showRankBadge, deob-10.0.7.js:215052)
        uint8_t ent[V10_ENT_SIZE];
        CHECK(v10_encode_enter(&KRUNKER_V_ARRAY(en, T_EN_LENGTH_V10), ent), "encodeEnter of a v10 array");
        CHECK(V10_ENT_SIZE == 101, "ENT_V9_SIZE is 101");
        CHECK(rd(ent, 0) == 2, "ENT class");
        CHECK(rd(ent, 4) == 5, "ENT secondary");
        CHECK(rd(ent, 16) == 3, "ENT hat (cosmetics block at 8)");
        CHECK(rd(ent, 20) == 4, "ENT body (back slot)");
        CHECK(rd(ent, 24) == 8, "ENT waist");
        CHECK(rd(ent, 28) == 9, "ENT face");
        CHECK(rd(ent, 32) == 6, "ENT dye");
        CHECK(ent[36] == 0, "ENT spectate");
        CHECK(ent[37] == 1, "ENT slidCont: default");
        CHECK(rd(ent, 38) == 7, "ENT spray");
        CHECK(rd(ent, 42) == 11, "ENT primary skin");
        CHECK(rd(ent, 46) == 12, "ENT secondary skin");
        CHECK(rd(ent, 50) == 13, "ENT melee skin");
        CHECK(fabsf(rdf(ent, 54) - 0.5f) < 1e-6f, "ENT lag comp");
        CHECK(rd(ent, 58) == -1, "ENT attach");
        CHECK(ent[62] == 1, "ENT challMode");
        CHECK(ent[63] == 1, "ENT anonMode");
        CHECK(rd(ent, 64) == 34, "ENT v7 head");
        CHECK(rd(ent, 68) == 33, "ENT v7 back (en[30] is 33)");
        CHECK(rd(ent, 72) == 15, "ENT v7 shoe");
        CHECK(rd(ent, 76) == 21, "ENT v7 pet");
        CHECK(rd(ent, 80) == 25, "ENT v7 wrist");
        CHECK(rd(ent, 84) == 30, "ENT v7 charm 0");
        CHECK(rd(ent, 88) == 31, "ENT v7 charm 1");
        CHECK(rd(ent, 92) == 35, "ENT v7 player card");
        CHECK(rd(ent, 96) == -1, "ENT v7 badge");
        CHECK(ent[100] == 0x09, "ENT show badges: verified (bit 0) + custom (bit 3)");
        en[33] = B(1);
        CHECK(v10_encode_enter(&KRUNKER_V_ARRAY(en, T_EN_LENGTH_V10), ent) && ent[100] == 0x0D, "ENT show badges: + rank (bit 2, en[33])");
        en[33] = B(0);

        // v10.0.7 "<copyId>#<index>" slots (ENTER_GAME sends the saved values as they are, deob-10.0.7.js:215052; the server's
        // split iïiíiïí, :24362-24380): the ENT gets the index, NET_EXT_KN_SKIN_COPY_IDS the copy each slot names
        {
            uint8_t ids[V10_SKIN_COPY_IDS_SIZE];
            CHECK(V10_SKIN_COPY_IDS_SIZE == NET_EXT_HEADER_SIZE + sizeof(NetSkinCopyIdsPacket), "the copies EXT is subtype + 128 bytes");
            CHECK(v10_encode_skin_copy_ids(&KRUNKER_V_ARRAY(en, T_EN_LENGTH_V10), ids) && ids[0] == 0xC0 && ids[1] == 0x81,
                  "a plain loadout: the EXT 0x81C0 still goes (a slot that named a copy goes back to 0)");
            int plain = 1;
            for (int k = 0; k < SKIN_COPY_SLOTS; k++) plain &= rd(ids, 2 + 64 + 4 * k) == 0;
            CHECK(plain && rd(ids, 2 + 4 * SKIN_COPY_SLOT_PRIMARY) == 11 && rd(ids, 2 + 4 * SKIN_COPY_SLOT_CARD) == 35 &&
                  rd(ids, 2 + 4 * SKIN_COPY_SLOT_CHARM2) == 31, "a plain loadout: every copy id 0, each slot its index");
            KrunkerValue cen[T_EN_LENGTH_V10];
            memcpy(cen, en, sizeof cen);
            cen[2] = ARR(S("123#11"), N(12));    // SKINS: a copy of 11, the plain 12
            cen[9] = S("7#13");                  // MELEE
            cen[3] = S("55#3");                  // HAT
            cen[16] = S("0#8");                  // WAIST: id 0 is no copy (iîìîiìï writes the index alone)
            cen[20] = S("abc#xyz");              // FACE: parseInt NaN: no item
            cen[14] = S("#6");                   // DYE: no id
            cen[29] = ARR(S("9#30"), S("10#30")); // CHARMS: two copies of one index
            cen[32] = S("77#35");                // PLAYER_CARD
            cen[31] = S(" 4012#34x");            // HEAD: parseInt's whitespace and trailing junk
            CHECK(v10_encode_enter(&KRUNKER_V_ARRAY(cen, T_EN_LENGTH_V10), ent), "encodeEnter of copy slots");
            CHECK(rd(ent, 42) == 11 && rd(ent, 46) == 12 && rd(ent, 50) == 13, "ENT skins: the copies' indices (11, 13), the plain 12");
            CHECK(rd(ent, 16) == 3 && rd(ent, 24) == 8 && rd(ent, 28) == -1 && rd(ent, 32) == 6,
                  "ENT hat 3, waist 8, face none (abc#xyz), dye 6");
            CHECK(rd(ent, 64) == 34 && rd(ent, 84) == 30 && rd(ent, 88) == 30 && rd(ent, 92) == 35, "ENT v7 head 34, charms 30 / 30, card 35");
            CHECK(v10_encode_skin_copy_ids(&KRUNKER_V_ARRAY(cen, T_EN_LENGTH_V10), ids), "the copies of those slots");
#define SKIN_OF(k) rd(ids, 2 + 4 * (k))
#define COPY_OF(k) rd(ids, 2 + 64 + 4 * (k))
            CHECK(SKIN_OF(SKIN_COPY_SLOT_PRIMARY) == 11 && COPY_OF(SKIN_COPY_SLOT_PRIMARY) == 123, "primary: copy 123 of 11");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_SECONDARY) == 12 && COPY_OF(SKIN_COPY_SLOT_SECONDARY) == 0, "secondary: the plain 12");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_MELEE) == 13 && COPY_OF(SKIN_COPY_SLOT_MELEE) == 7, "melee: copy 7 of 13");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_HAT) == 3 && COPY_OF(SKIN_COPY_SLOT_HAT) == 55, "hat: copy 55 of 3");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_WAIST) == 8 && COPY_OF(SKIN_COPY_SLOT_WAIST) == 0, "waist: id 0 is a plain index");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_FACE) == -1 && COPY_OF(SKIN_COPY_SLOT_FACE) == 0, "face: no index, no copy");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_DYE) == 6 && COPY_OF(SKIN_COPY_SLOT_DYE) == 0, "dye: no id before '#'");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_CHARM1) == 30 && COPY_OF(SKIN_COPY_SLOT_CHARM1) == 9 && SKIN_OF(SKIN_COPY_SLOT_CHARM2) == 30 &&
                  COPY_OF(SKIN_COPY_SLOT_CHARM2) == 10, "charms: copies 9 and 10 of 30");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_CARD) == 35 && COPY_OF(SKIN_COPY_SLOT_CARD) == 77, "card: copy 77 of 35");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_HEAD) == 34 && COPY_OF(SKIN_COPY_SLOT_HEAD) == 4012, "head: parseInt reads \" 4012\" and \"34x\"");
            CHECK(SKIN_OF(SKIN_COPY_SLOT_SHOE) == 15 && COPY_OF(SKIN_COPY_SLOT_SHOE) == 0, "shoe: the plain 15");
#undef SKIN_OF
#undef COPY_OF
            CHECK(!v10_encode_skin_copy_ids(&KRUNKER_V_ARRAY(cen, 2), ids), "a short array: no copies EXT");
        }

        // PICKUP (128): NetPickupPacket (26 bytes) -> inat [-1, null, null, uid, weapon|null, true, active, pos|null]
        {
            uint8_t pk[26];
            memset(pk, 0, sizeof pk);
            put_i32(pk, 0, 7); put_i32(pk, 4, 3); pk[8] = 1; pk[9] = 1;
            put_f32(pk, 10, 1.5f); put_f32(pk, 14, 2); put_f32(pk, 18, -3); put_i32(pk, 22, 12);
            V10Out po;
            v10_out_init(&po);
            v10_map_pickup(&po, pk, 26);
            MSG_IS(&po, 0, "inat", N(-1), NIL, NIL, N(7), N(3), B(1), B(1), ARR(N(1.5), N(2), N(-3)));
            v10_out_free(&po);
            put_i32(pk, 4, -1); pk[8] = 0; pk[9] = 0;
            v10_out_init(&po);
            v10_map_pickup(&po, pk, 26);
            MSG_IS(&po, 0, "inat", N(-1), NIL, NIL, N(7), NIL, B(1), B(0), NIL); /* an empty pickup: null weapon (173166) */
            v10_out_free(&po);
            v10_out_init(&po);
            v10_map_pickup(&po, pk, 25);
            CHECK(stop_has(&po, "malformed"), "a short pickup is malformed");
            v10_out_free(&po);
            put_i32(pk, 0, -1); /* mapPickup has no uid check: the message goes as it is */
            v10_out_init(&po);
            v10_map_pickup(&po, pk, 26);
            CHECK(!po.stop && po.count == 1, "a pickup with uid -1 is sent as the TS sends it");
            v10_out_free(&po);
        }

        // NET 9 (NetChatPacket, 325 bytes): the kinds of the v7 line, channel -1 and account null (mapChat)
        {
            uint8_t c9[325];
            V10Out co;
            memset(c9, 0, sizeof c9);
            c9[4] = 2;
            put_str(c9, 37, "Round 2 starts", 288);
            v10_out_init(&co);
            v10_map_chat(&co, c9, 325);
            MSG_IS(&co, 0, "ch", N(-1), NIL, S("Round 2 starts"), N(2), NIL, NIL, NIL, NIL);
            v10_out_free(&co);
            memset(c9, 0, sizeof c9);
            put_i32(c9, 0, 3);
            c9[4] = 0;
            put_str(c9, 5, "Ada", 32);
            put_str(c9, 37, "hi <b>", 288);
            v10_out_init(&co);
            v10_map_chat(&co, c9, 325);
            MSG_IS(&co, 0, "ch", N(-1), S("Ada"), S("hi &lt;b&gt;"), N(0), NIL, NIL, NIL, NIL);
            v10_out_free(&co);
            memset(c9, 0, sizeof c9);
            c9[4] = 3;
            put_str(c9, 37, "You found [1.25] Junk", 288);
            v10_out_init(&co);
            v10_map_chat(&co, c9, 325);
            MSG_IS(&co, 0, "ch", N(-1), NIL, S("<span style='color:#fff'>You</span> found <span style='color:#cc51f8'>[1.25]</span> Junk"), N(1));
            v10_out_free(&co);
            c9[4] = 7;
            v10_out_init(&co);
            v10_map_chat(&co, c9, 325);
            CHECK(stop_has(&co, "chat kind 7"), "an unknown NET 9 kind stops");
            v10_out_free(&co);
            v10_out_init(&co);
            v10_map_chat(&co, c9, 324);
            CHECK(stop_has(&co, "malformed"), "a short NET 9 chat is malformed");
            v10_out_free(&co);
        }

        // MATCH_VOTE_STATE (170 bytes): mv [vo, mts]; ours under the socket id, the others under vote<i> (mapMatchVoteState)
        {
            uint8_t mv[170];
            V10Out mo;
            memset(mv, 0, sizeof mv);
            mv[0] = 2; mv[1] = 1;
            put_i32(mv, 2, 0); put_i32(mv, 6, 5); put_u16(mv, 10, 2);
            put_i32(mv, 44, 1); put_i32(mv, 48, 9); put_u16(mv, 52, 1);
            v10_out_init(&mo);
            v10_map_match_vote(&mo, mv, 170, "sock");
            CHECK(!mo.stop && mo.count == 1, "mv translates");
            if (mo.count == 1) {
                const KrunkerValue vote0 = ARR(S("0,5"), N(2));
                const KrunkerValue sock = ARR(S("1,9"), N(1));
                const KrunkerValue mts_want = ARR(S("0,5"), S("1,9"));
                const KrunkerValue *vo = &mo.msgs[0].args[0];
                CHECK(vo->len == 2 && vequal(map_get_v(vo, "vote0"), &vote0) && vequal(map_get_v(vo, "sock"), &sock), "mv: vote0 and sock");
                CHECK(vequal(&mo.msgs[0].args[1], &mts_want), "mv: the option list mts");
            }
            v10_out_free(&mo);
            memset(mv, 0, sizeof mv);
            mv[0] = 1; mv[1] = 0;
            put_i32(mv, 2, 2); put_i32(mv, 6, 3); put_u16(mv, 10, 4);
            v10_out_init(&mo);
            v10_map_match_vote(&mo, mv, 170, "sock");
            if (mo.count == 1) {
                const KrunkerValue ours = ARR(S("2,3"), N(1));
                const KrunkerValue rest = ARR(S("2,3"), N(3));
                const KrunkerValue *vo = &mo.msgs[0].args[0];
                CHECK(vequal(map_get_v(vo, "sock"), &ours) && vequal(map_get_v(vo, "vote0"), &rest), "mv: ours is 1, the rest of the weight is vote0");
            }
            v10_out_free(&mo);
            memset(mv, 0, sizeof mv);
            v10_out_init(&mo);
            v10_map_match_vote(&mo, mv, 170, "sock");
            CHECK(mo.count == 1 && mo.msgs[0].args[0].len == 0 && mo.msgs[0].args[1].len == 0, "no vote clears the cards: {} and []");
            v10_out_free(&mo);
            mv[0] = 5;
            v10_out_init(&mo);
            v10_map_match_vote(&mo, mv, 170, "sock");
            CHECK(stop_has(&mo, "malformed"), "more than 4 cards is malformed");
            v10_out_free(&mo);
        }

        // LEAVE (20, NetLeavePacket, 4 bytes) -> "2" [uid] (REMOVE_PLAYER, one sid)
        {
            uint8_t lv[4];
            V10Out lo;
            put_i32(lv, 0, 9);
            v10_out_init(&lo);
            v10_map_leave(&lo, lv, 4);
            MSG_IS(&lo, 0, "2", N(9));
            v10_out_free(&lo);
            v10_out_init(&lo);
            v10_map_leave(&lo, lv, 3);
            CHECK(stop_has(&lo, "malformed"), "a short leave is malformed");
            v10_out_free(&lo);
        }

        // a joiner waiting to spawn: KILL_PLAYER "3" [uid, 0, 0, [], nil, false] (v10.js 220335, the respawn countdown)
        {
            V10Out dc;
            v10_out_init(&dc);
            v10_map_death_countdown(&dc, 1);
            MSG_IS(&dc, 0, "3", N(1), N(0), N(0), ARR(), NIL, B(0));
            v10_out_free(&dc);
        }

        // then "frs" [true], the server's ENTER_GAME: the client's handler calls enterGame(true), which sends "en"
        {
            V10Out eg;
            v10_out_init(&eg);
            v10_map_enter_game(&eg);
            MSG_IS(&eg, 0, "frs", B(1));
            v10_out_free(&eg);
        }

        // SHOT (21, NetShotPacket, 31 bytes) -> the tracer "9": [sid, hit (0.1), normal (0.01) | nil, trail, origin (0.1), 0, 0]
        {
            uint8_t sh[31];
            V10Out so;
            V10Shooter known = {9, 1.26, 2, 3, 9.2};
            memset(sh, 0, sizeof sh);
            put_i32(sh, 0, 9);
            put_f32(sh, 8, 10.44f); put_f32(sh, 12, 2); put_f32(sh, 16, -5.06f);
            sh[20] = 1;
            put_f32(sh, 21, 0.5f); put_f32(sh, 25, 1.2f);
            sh[29] = 1;
            v10_out_init(&so);
            v10_map_shot(&so, sh, 31, &known);
            CHECK(!so.stop && so.count == 1 && !strcmp(so.msgs[0].label, "9") && so.msgs[0].argc == 1, "shot -> the tracer \"9\", one array argument");
            const KrunkerValue want[13] = {N(9), N(10.4), N(2), N(-5.1), N(0.5), N(1.2), N(1), N(1.3), N(2), N(9.2), N(3), N(0), N(0)};
            if (so.count == 1 && so.msgs[0].args[0].type == KRUNKER_ARRAY && so.msgs[0].args[0].len == 13) {
                for (int i = 0; i < 13; i++) CHECK(vequal(&so.msgs[0].args[0].u.items[i], &want[i]), "tracer slot %d", i);
            } else {
                CHECK(0, "the tracer has 13 slots");
            }
            v10_out_free(&so);
            memset(sh + 20, 0, 1);
            sh[20] = 0;
            put_f32(sh, 8, 4); put_f32(sh, 12, 5); put_f32(sh, 16, 6);
            sh[29] = 0;
            v10_out_init(&so);
            v10_map_shot(&so, sh, 31, &known);
            if (so.count == 1 && so.msgs[0].args[0].type == KRUNKER_ARRAY) {
                CHECK(so.msgs[0].args[0].u.items[4].type == KRUNKER_NIL && so.msgs[0].args[0].u.items[5].type == KRUNKER_NIL,
                      "no normal: nil angles");
            }
            v10_out_free(&so);
            v10_out_init(&so);
            v10_map_shot(&so, sh, 31, NULL);
            if (so.count == 1 && so.msgs[0].args[0].type == KRUNKER_ARRAY) {
                const KrunkerValue *t = so.msgs[0].args[0].u.items;
                CHECK(vequal(&t[7], &KRUNKER_V_NUM(4)) && vequal(&t[8], &KRUNKER_V_NUM(5)) && vequal(&t[9], &KRUNKER_V_NUM(0)) && vequal(&t[10], &KRUNKER_V_NUM(6)),
                      "an unknown shooter: the hit point is the origin, height 0");
            }
            v10_out_free(&so);
            v10_out_init(&so);
            v10_map_shot(&so, sh, 30, &known);
            CHECK(stop_has(&so, "malformed"), "a short shot is malformed");
            v10_out_free(&so);
        }

        // SHOT trail per weapon class: the value the server writes into NetShotPacket.trail (weapon_shot_trail, the Krunker v10
        // shoot() rule) is the tracer's slot 6 as the bridge maps it. The trail classes are the Sniper Rifle (weapon.trail: 1 on
        // every shot; the AWP Blaster upgrade copies it), the Charge Rifle (weapon.trailChrg: 2 on a full-charge shot, 0 on a
        // normal one) and a weapon with no trail (0). The flags are the shared/src/weapons data (checked by weapons_v10_test).
        // Before the server wrote the trail byte every shot sent 0, so the two trail classes fail on that tree.
        {
            static const struct { const char *cls; int trail, trail_charge, full, want; } shot_trail[] = {
                {"Sniper Rifle, normal shot", 1, 0, 0, 1},
                {"Sniper Rifle, full-charge flag", 1, 0, 1, 1},
                {"Charge Rifle, normal shot", 0, 1, 0, 0},
                {"Charge Rifle, full-charge shot", 0, 1, 1, 2},
                {"no trail (Assault Rifle), full-charge flag", 0, 0, 1, 0},
            };
            for (size_t c = 0; c < sizeof shot_trail / sizeof shot_trail[0]; c++) {
                Weapon w;
                memset(&w, 0, sizeof w);
                w.trail = (unsigned char) shot_trail[c].trail;
                w.trail_charge = (unsigned char) shot_trail[c].trail_charge;
                uint8_t sh[31];
                V10Out so;
                memset(sh, 0, sizeof sh);
                put_i32(sh, 0, 9);
                put_f32(sh, 8, 3); put_f32(sh, 12, 1); put_f32(sh, 16, -2);
                sh[29] = weapon_shot_trail(&w, shot_trail[c].full);
                v10_out_init(&so);
                v10_map_shot(&so, sh, 31, NULL);
                if (so.count == 1 && so.msgs[0].args[0].type == KRUNKER_ARRAY && so.msgs[0].args[0].len == 13) {
                    const KrunkerValue *slot = &so.msgs[0].args[0].u.items[6];
                    CHECK(slot->type == KRUNKER_NUM && slot->u.num == shot_trail[c].want,
                          "%s: the tracer's trail is %g, the official value %d", shot_trail[c].cls,
                          slot->type == KRUNKER_NUM ? slot->u.num : -1.0, shot_trail[c].want);
                } else {
                    CHECK(0, "%s: the shot maps to one tracer with 13 slots", shot_trail[c].cls);
                }
                v10_out_free(&so);
            }
        }

        // EXT 0x8120 (NetServerLinePacket, 324 bytes): the template's first "$" is the name, a server line (mapServerLine)
        {
            uint8_t sl[324];
            V10Out so;
            memset(sl, 0, sizeof sl);
            put_i32(sl, 0, 3);
            put_str(sl, 4, "Ada", 32);
            put_str(sl, 36, "$ joined the game", 288);
            v10_out_init(&so);
            v10_map_server_line(&so, sl, 324);
            MSG_IS(&so, 0, "ch", N(-1), NIL, S("Ada joined the game"), N(2), NIL, NIL, NIL, NIL);
            v10_out_free(&so);
            memset(sl + 36, 0, 288);
            put_str(sl, 36, "Round starts", 288);
            v10_out_init(&so);
            v10_map_server_line(&so, sl, 324);
            MSG_IS(&so, 0, "ch", N(-1), NIL, S("Round starts"), N(2), NIL, NIL, NIL, NIL);
            v10_out_free(&so);
            v10_out_init(&so);
            v10_map_server_line(&so, sl, 323);
            CHECK(stop_has(&so, "malformed"), "a short server line is malformed");
            v10_out_free(&so);
        }

        // RECON (110, NetReconPacket, 89 bytes) -> l, one argument: the 26-slot sync array (mapRecon, v10Translate.ts)
        {
            uint8_t rc[89];
            V10Out ro;
            memset(rc, 0, sizeof rc);
            put_i32(rc, 0, 12);
            put_f32(rc, 4, 1.5f); put_f32(rc, 8, 2.25f); put_f32(rc, 12, -3);
            put_f32(rc, 16, 0.5f); put_f32(rc, 20, -1); put_f32(rc, 24, 2);
            put_f32(rc, 28, 0.75f);
            put_f32(rc, 32, 0.25f);
            put_f32(rc, 36, 0.5f);
            put_i32(rc, 40, 2);
            put_f32(rc, 44, 0.5f);
            put_f32(rc, 48, 3); put_f32(rc, 52, 4);
            rc[56] = 1;
            rc[57] = 0x01 | 0x10 | 0x20;
            put_u16(rc, 58, 3);
            put_f32(rc, 60, 0.25f);
            put_f64(rc, 64, 420);
            rc[72] = 0;
            v10_out_init(&ro);
            v10_map_recon(&ro, rc, 89);
            CHECK(!ro.stop && ro.count == 1 && !strcmp(ro.msgs[0].label, "l") && ro.msgs[0].argc == 1, "recon -> l, one argument");
            const KrunkerValue want[26] = {N(12), N(0), N(1.5), N(2.25), N(-3), N(-1), N(0.5), N(2), N(0.75), B(1), B(0), B(0),
                                           N(3), N(1), B(0), N(0.75), N(0.5), N(2), N(420), B(1), B(1), N(3), N(4), NIL, N(250), NIL};
            if (ro.count == 1 && ro.msgs[0].argc == 1 && ro.msgs[0].args[0].type == KRUNKER_ARRAY && ro.msgs[0].args[0].len == 26) {
                for (int i = 0; i < 26; i++) CHECK(vequal(&ro.msgs[0].args[0].u.items[i], &want[i]), "l slot %d", i);
            } else {
                CHECK(0, "the recon array has 26 slots");
            }
            v10_out_free(&ro);
            v10_out_init(&ro);
            v10_map_recon(&ro, rc, 58);
            CHECK(!ro.stop && ro.count == 1 && !strcmp(ro.msgs[0].label, "l") && ro.msgs[0].argc == 1,
                  "V1 RECON (58 B) -> l, one argument");
            const KrunkerValue want_v1[26] = {N(12), N(0), N(1.5), N(2.25), N(-3), N(-1), N(0.5), N(2), N(0.75), B(1), B(0), B(0),
                                              N(0), N(1), B(0), N(0.75), N(0.5), N(2), N(500), B(1), B(1), N(3), N(4), NIL, N(0), NIL};
            if (ro.count == 1 && ro.msgs[0].argc == 1 && ro.msgs[0].args[0].type == KRUNKER_ARRAY && ro.msgs[0].args[0].len == 26) {
                for (int i = 0; i < 26; i++) CHECK(vequal(&ro.msgs[0].args[0].u.items[i], &want_v1[i]), "V1 l slot %d", i);
            } else {
                CHECK(0, "the V1 recon array has 26 slots");
            }
            v10_out_free(&ro);
            v10_out_init(&ro);
            v10_map_recon(&ro, rc, 72);
            CHECK(!ro.stop && ro.count == 1 && !strcmp(ro.msgs[0].label, "l") && ro.msgs[0].argc == 1 &&
                      ro.msgs[0].args[0].type == KRUNKER_ARRAY && ro.msgs[0].args[0].len == 26 &&
                      vequal(&ro.msgs[0].args[0].u.items[12], &want[12]) &&
                      vequal(&ro.msgs[0].args[0].u.items[18], &want[18]) &&
                      ro.msgs[0].args[0].u.items[23].type == KRUNKER_NIL &&
                      vequal(&ro.msgs[0].args[0].u.items[24], &want[24]),
                  "V2 RECON (72 B) keeps WP-C locks and defaults grapple to nil");
            v10_out_free(&ro);
            v10_out_init(&ro);
            v10_map_recon(&ro, rc, 57);
            CHECK(stop_has(&ro, "malformed"), "a 57-byte recon is malformed");
            v10_out_free(&ro);
            rc[72] = 1;
            put_f32(rc, 73, 10); put_f32(rc, 77, 11); put_f32(rc, 81, 12); put_f32(rc, 85, 13);
            v10_out_init(&ro);
            v10_map_recon(&ro, rc, 89);
            CHECK(ro.count == 1 && ro.msgs[0].args[0].u.items[23].len == 4 && vequal(&ro.msgs[0].args[0].u.items[23].u.items[3], &KRUNKER_V_NUM(13)),
                  "a grapple: its point and range");
            v10_out_free(&ro);
            // v10.0.3: the controlled entity [eid, tick, state] as the array's slot 26 (deob-10.0.3.js:222404-222405, :258296)
            cJSON *ctl = cJSON_Parse("[9,40,{\"x\":3.5}]");
            v10_out_init(&ro);
            v10_map_recon_controlled(&ro, rc, 89, ctl);
            const KrunkerValue *slot = ro.count == 1 && ro.msgs[0].args[0].len == 27 ? &ro.msgs[0].args[0].u.items[26] : NULL;
            CHECK(slot && slot->type == KRUNKER_ARRAY && slot->len == 3 && vequal(&slot->u.items[0], &KRUNKER_V_NUM(9)) &&
                      vequal(&slot->u.items[1], &KRUNKER_V_NUM(40)) && slot->u.items[2].type == KRUNKER_MAP,
                  "l: the controlled entity in slot 26");
            v10_out_free(&ro);
            // the movement schemes' sendVals before it: Vehicle's three numbers at 26..28, the controlled entity || 0 last
            const NetPlayerMoveValsPacket veh = {.ack_seq = 12, .scheme = MOVEMENT_SCHEME_VEHICLE, .count = 3, .vals = {0.5f, 0.25f, -2}};
            v10_out_init(&ro);
            v10_map_recon_full(&ro, rc, 89, &veh, NULL);
            const KrunkerValue *arr = ro.count == 1 ? &ro.msgs[0].args[0] : NULL;
            CHECK(arr && arr->len == 30 && vequal(&arr->u.items[26], &KRUNKER_V_NUM(0.5)) && vequal(&arr->u.items[28], &KRUNKER_V_NUM(-2)) &&
                      vequal(&arr->u.items[29], &KRUNKER_V_NUM(0)),
                  "l: Vehicle's sendVals, then 0 for no controlled entity");
            v10_out_free(&ro);
            const NetPlayerMoveValsPacket srm = {.ack_seq = 12, .scheme = MOVEMENT_SCHEME_SRM, .count = 8, .vals = {1, 2, 0, 30, 0, 0.5f, 0.25f, -1}};
            v10_out_init(&ro);
            v10_map_recon_full(&ro, rc, 89, &srm, ctl);
            arr = ro.count == 1 ? &ro.msgs[0].args[0] : NULL;
            CHECK(arr && arr->len == 33 && arr->u.items[31].type == KRUNKER_MAP && arr->u.items[31].len == 3 && arr->u.items[32].type == KRUNKER_ARRAY,
                  "l: SRM's five values, tmpVel {x, y, z}, then the controlled entity");
            v10_out_free(&ro);
            cJSON_Delete(ctl);
        }

        // INPUT (q, v10.js 221577): the window's frames field by field (decodeInputBatch in v10Translate.ts)
        {
            static const char *const keys[11] = {"0-4", "0-5", "0-6", "0-7", "0-8", "0-9", "0-10", "0-11", "0-12", "0-13", "0-14"};
            /* a window of one frame: field `field` set to `value`, the others 0 (move -> the move index, so 0 is direction 7) */
            NetInputPacket f1;
            #define INPUT_ONE(field, value) do { \
                V10Input in_ = {0}; v10_input_init(&in_); \
                KrunkerValue vals_[11]; for (int i_ = 0; i_ < 11; i_++) vals_[i_] = N(0); \
                vals_[(field) - 4] = N(value); \
                KrunkerValue ch_ = kv_map(11, keys, vals_); \
                KrunkerValue args_[6] = {N(1), N(1), S("16"), N(2), ARR(N(0), N(0)), ch_}; \
                size_t n_ = 0; NetInputPacket *fr_ = v10_decode_input(&in_, args_, 6, &n_); \
                CHECK(fr_ && n_ == 1, "one frame for field %d", (field)); \
                f1 = fr_ ? fr_[0] : f1; free(fr_); v10_input_free(&in_); \
            } while (0)
            INPUT_ONE(4, -1);
            CHECK(f1.move_dir == -1, "move index -1: no move direction (moveLock)");
            INPUT_ONE(4, 0);
            CHECK(f1.move_dir == 7, "move index 0 is direction 7 (movDirs order)");
            INPUT_ONE(4, 3);
            CHECK(f1.move_dir == 2, "move index 3 is direction 2");
            INPUT_ONE(4, 8);
            CHECK(f1.move_dir == -1, "a move index past the eight directions is no direction");
            INPUT_ONE(5, 1);
            CHECK(f1.flags == NET_INPUT_SHOOT, "fire (shoot) is field 5");
            INPUT_ONE(6, 1);
            CHECK(f1.flags == NET_INPUT_SCOPE, "ADS (scope) is field 6");
            INPUT_ONE(7, 1);
            CHECK(f1.flags == NET_INPUT_JUMP, "jump is field 7");
            INPUT_ONE(8, 1);
            CHECK(f1.flags == NET_INPUT_RELOAD, "reload is field 8");
            INPUT_ONE(9, 1);
            CHECK(f1.flags == NET_INPUT_CROUCH, "crouch is field 9");
            INPUT_ONE(10, -1);
            CHECK(f1.scroll == -1, "scroll is field 10");
            INPUT_ONE(11, 1);
            CHECK(f1.swap == 1, "weapon swap 1 (swapSecondary) is field 11");
            INPUT_ONE(11, 2);
            CHECK(f1.swap == 2, "weapon swap 2 (swapMelee) is preserved");
            INPUT_ONE(11, 3);
            CHECK(f1.swap == 3, "weapon swap 3 (primary) is preserved");
            INPUT_ONE(11, 4);
            CHECK(f1.swap == 4, "weapon swap 4 (swapEquipment) is preserved");
            INPUT_ONE(11, 5);
            CHECK(f1.swap == 0, "weapon swap out of range (>4) becomes 0");
            INPUT_ONE(11, -1);
            CHECK(f1.swap == 0, "weapon swap negative becomes 0");
            INPUT_ONE(12, 0.5);
            CHECK(f1.slowdown == 5, "the slowdown (1 - speedLmt, tenths) is field 12");
            INPUT_ONE(13, 1);
            CHECK(f1.flags == NET_INPUT_RESET_START, "reset 1 is reset to start");
            INPUT_ONE(13, 2);
            CHECK(f1.flags == NET_INPUT_RESET_LAST, "reset 2 is reset to last");
            INPUT_ONE(14, 1);
            CHECK(f1.flags == NET_INPUT_INTERACT, "interact is field 14");
            #undef INPUT_ONE
        }
        {
            /* the official window: seq 5 and 6, dt 16, pitch 0.1 and yaw -0.2 then the deltas 5 and 2, shoot on frame 0 */
            static const char *const keys[11] = {"0-4", "0-5", "0-6", "0-7", "0-8", "0-9", "0-10", "0-11", "0-12", "0-13", "0-14"};
            KrunkerValue vals[11] = {N(3), N(1), N(0), N(0), N(0), N(0), N(0), N(0), N(0), N(0), N(0)};
            KrunkerValue args[6] = {N(0), N(5), S("1616"), N(2), ARR(N(100), N(-200), N(5), N(2)), kv_map(11, keys, vals)};
            V10Input in;
            v10_input_init(&in);
            size_t n = 0;
            NetInputPacket *fr = v10_decode_input(&in, args, 6, &n);
            CHECK(fr && n == 2, "a two-frame window");
            if (fr && n == 2) {
                CHECK(fr[0].seq == 5 && fr[1].seq == 6, "sequence 5 and 6 (firstIsn + j)");
                CHECK(fabs(fr[0].delta - 0.016) < 1e-6 && fabs(fr[1].delta - 0.016) < 1e-6, "dt 16 ms is 0.016 s");
                CHECK(fabs(fr[0].x_dir - 0.1) < 1e-6 && fabs(fr[1].x_dir - 0.105) < 1e-6, "x_dir is the pitch, accumulated from the deltas");
                CHECK(fabs(fr[0].y_dir + 0.2) < 1e-6 && fabs(fr[1].y_dir + 0.198) < 1e-6, "y_dir is the yaw, accumulated from the deltas");
                CHECK(fr[0].flags == NET_INPUT_SHOOT && fr[1].flags == NET_INPUT_SHOOT, "shoot holds across the frames");
            }
            free(fr);
            /* a window with no angles keeps the window before's; a resync restarts the fields */
            KrunkerValue args2[6] = {N(0), N(7), S("16"), N(2), N(0), kv_map(0, NULL, NULL)};
            fr = v10_decode_input(&in, args2, 6, &n);
            CHECK(fr && n == 1 && fabs(fr[0].x_dir - 0.1) < 1e-6 && fr[0].flags == NET_INPUT_SHOOT, "no angles: the last ones, the shoot carries");
            free(fr);
            KrunkerValue args3[6] = {N(1), N(9), S("16"), N(2), N(0), kv_map(0, NULL, NULL)};
            fr = v10_decode_input(&in, args3, 6, &n);
            CHECK(fr && n == 1 && fr[0].flags == 0 && fr[0].move_dir == -1, "a resync restarts the fields: no shoot, no move");
            free(fr);
            KrunkerValue bad[6] = {N(0), N(1), N(0), N(0), N(0), N(0)};
            CHECK(v10_decode_input(&in, bad, 6, &n) == NULL, "a number for the dt list is malformed");
            KrunkerValue empty_w[6] = {N(0), N(1), S(""), N(0), N(0), N(0)};
            fr = v10_decode_input(&in, empty_w, 6, &n);
            CHECK(fr && n == 0, "an empty window has no frames");
            free(fr);
            v10_input_free(&in);
            /* the payload: count, then 24 bytes per frame (NetInputPacket) */
            NetInputPacket two[2];
            memset(two, 0, sizeof two);
            two[0].seq = 5; two[1].seq = 6; two[0].flags = NET_INPUT_SHOOT;
            uint8_t payload[1 + 24 * 2];
            CHECK(v10_encode_input_batch(two, 2, payload) == 1 + 24 * 2 && payload[0] == 2, "the batch: count 2, 1 + 24 bytes per frame");
            CHECK(rd(payload, 1) == 5 && rd(payload, 1 + 24) == 6 && payload[1 + 20] == NET_INPUT_SHOOT, "the frames' seq and flags");
        }

        // CHEAT (60): [flag, on], the on / off byte 0 or 1; the flags with a v10 label (noc, unl, fh, frz)
        uint8_t cflag = 0;
        int con = 0;
        const uint8_t c_ok[2] = {1, 0};
        const uint8_t c_bad[2] = {1, 2};
        CHECK(v10_parse_cheat(c_ok, 2, &cflag, &con) && cflag == 1 && con == 0, "CHEAT [1, 0] parses: flag 1, off");
        CHECK(!v10_parse_cheat(c_bad, 2, &cflag, &con), "CHEAT with an on byte past 1 is malformed");
        CHECK(!v10_parse_cheat(c_ok, 1, &cflag, &con), "a one-byte CHEAT is malformed");
        CHECK(v10_cheat_label(0) && !strcmp(v10_cheat_label(0), "noc") && !strcmp(v10_cheat_label(1), "unl") &&
              !strcmp(v10_cheat_label(2), "fh") && !strcmp(v10_cheat_label(7), "frz"), "CHEAT labels noc, unl, fh, frz");
        CHECK(v10_cheat_label(3) == NULL && v10_cheat_label(4) == NULL && v10_cheat_label(5) == NULL && v10_cheat_label(6) == NULL,
              "borders, forcecol, third person and held have no label");

        KrunkerValue short_en[2] = {N(1), N(2)};
        uint8_t junk[V10_ENT_SIZE];
        CHECK(!v10_encode_enter(&KRUNKER_V_ARRAY(short_en, 2), junk), "encodeEnter refuses a short array");
        KrunkerValue blank = S("   ");
        uint8_t chat[V10_CHAT_TEXT_SIZE];
        CHECK(v10_encode_chat(&blank, chat) == 0, "encodeChat of blank text is null");
        KrunkerValue hi = S("hello there");
        CHECK(v10_encode_chat(&hi, chat) == 12 && !memcmp(chat, "hello there\0", 12), "encodeChat keeps the text, NUL-terminated");
        KrunkerValue num_text = N(5);
        CHECK(v10_encode_chat(&num_text, chat) == 0, "encodeChat of a non-string is null");
    }

    // ---- MODE_STATE and OBJECT_STATE (v10Proxy.test.ts 181-215)
    {
        uint8_t b[387];
        V10Out o;
        mode_state(b, 5, 7, 3, 1, "wt", -1, 0, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(!o.stop, "mode state translates");
        CHECK(o.count == 5, "mode state: 5 messages");
        MSG_IS(&o, 0, "ts", N(1), N(5));
        MSG_IS(&o, 1, "ts", N(2), N(7));
        MSG_IS(&o, 2, "lv", N(3));
        MSG_IS(&o, 3, "lock", B(1));
        MSG_IS(&o, 4, "gmsg", S("wt"));
        v10_out_free(&o);

        // a free-for-all's team scores are zero: no "ts" (the client has no team score table there, so one is a TypeError)
        mode_state(b, 0, 0, 3, 1, "wt", -1, 0, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(o.count == 3, "zero team scores: no ts, 3 messages");
        MSG_IS(&o, 0, "lv", N(3));
        MSG_IS(&o, 1, "lock", B(1));
        MSG_IS(&o, 2, "gmsg", S("wt"));
        v10_out_free(&o);

        // a team that scored: its ts only (the other team is zero)
        mode_state(b, 0, 4, -1, 0, "", -1, 0, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(o.count == 1, "one scored team: one ts");
        MSG_IS(&o, 0, "ts", N(2), N(4));
        v10_out_free(&o);

        mode_state(b, 0, 0, -1, 0, "", -1, 0, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(o.count == 0, "quiet mode state: no lives, not locked, no message, no team scores");
        v10_out_free(&o);

        // flags in play: ufl(uid, x, y, z, carrier || 0) after the team lines; a flag not in play is skipped
        mode_state(b, 1, 1, -1, 0, "", -1, 0, -1);
        const Flag fl[2] = {{1, 2, 3, -1, 1, 7, 1}, {4, 5, 6, 42, 2, 9, 0}};
        mode_state_flags(b, fl, 2);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(o.count == 5, "flagged mode state: 5 messages");
        MSG_IS(&o, 2, "ufi", N(1), S("AT BASE"));
        MSG_IS(&o, 3, "ufi", N(2), S("AT BASE"));
        MSG_IS(&o, 4, "ufl", N(7), N(1), N(2), N(3), N(0));
        v10_out_free(&o);

        mode_state(b, 1, 1, -1, 0, "", -1, 0, -1);
        const Flag carried[1] = {{0.5f, 2, 3, 42, 2, 9, 1}};
        mode_state_flags(b, carried, 1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        MSG_IS(&o, 4, "ufl", N(9), N(0.5), N(2), N(3), N(42));
        v10_out_free(&o);

        mode_state(b, 1, 1, 0, 0,"", -1, 0, -1);
        const Flag nameless[1] = {{0, 0, 0, -1, 1, -1, 1}};
        mode_state_flags(b, nameless, 1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(stop_has(&o, "map object id"), "an active flag with no map object id stops");
        v10_out_free(&o);

        // an active objective is sent by MODE_SYNC_V7 (with its time): MODE_STATE sends none of it
        mode_state(b, 1, 1, 0, 0,"", 2, 0, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(!o.stop && o.count == 3, "objective: no obj in the mode state");
        MSG_IS(&o, 2, "lv", N(0));
        v10_out_free(&o);

        // a weapon objective is a wep (the objective weapon's uid)
        mode_state(b, 1, 1, -1, 0, "", 2, 0, 2);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(o.count == 3, "weapon objective: wep");
        MSG_IS(&o, 2, "wep", N(2));
        v10_out_free(&o);

        mode_state(b, 1, 1, 0, 0,"", -1, 1, -1);
        v10_out_init(&o);
        v10_map_mode_state(&o, b, 387);
        CHECK(stop_has(&o, "lock"), "a move lock stops (lm needs a position)");
        v10_out_free(&o);

        uint8_t short_buf[10] = {0};
        v10_out_init(&o);
        v10_map_mode_state(&o, short_buf, 10);
        CHECK(o.stop != NULL, "a short mode state is malformed");
        v10_out_free(&o);

        uint8_t ob[9];
        const struct { uint8_t kind; int32_t value; const char *label; } kinds[] = {
            {0, 0, "do"}, {1, 0, "ro"}, {2, 0, "gte"}, {2, 1, "gte"}, {3, 5, "bnk"}, {4, 4, "mo"}, {5, 0, "mf"},
        };
        for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
            object_state(ob, 7, kinds[k].kind, kinds[k].value);
            v10_out_init(&o);
            v10_map_object_state(&o, ob, 9);
            CHECK(o.count == 1 && !strcmp(o.msgs[0].label, kinds[k].label), "object kind %u -> %s", kinds[k].kind, kinds[k].label);
            v10_out_free(&o);
        }
        object_state(ob, 7, 2, 0);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        MSG_IS(&o, 0, "gte", N(7), B(0));
        v10_out_free(&o);
        object_state(ob, 7, 2, 1);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        MSG_IS(&o, 0, "gte", N(7), B(1));
        v10_out_free(&o);
        object_state(ob, 7, 3, 5);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        MSG_IS(&o, 0, "bnk", N(7), N(5));
        v10_out_free(&o);
        object_state(ob, 7, 4, 4);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        MSG_IS(&o, 0, "mo", N(7), N(4));
        v10_out_free(&o);
        object_state(ob, 7, 5, 0);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        MSG_IS(&o, 0, "mf", N(7));
        v10_out_free(&o);
        object_state(ob, 7, 9, 0);
        v10_out_init(&o); v10_map_object_state(&o, ob, 9);
        CHECK(stop_has(&o, "kind"), "an unknown object kind stops");
        v10_out_free(&o);
    }

    // ---- SKINS, SPAWN, LEADERBOARD (v10Proxy.test.ts 217-242)
    {
        uint8_t sk[16];
        int32_t vals[4] = {2, 7, 8, 9};
        for (int i = 0; i < 4; i++) put_i32(sk, (size_t)i * 4, vals[i]);
        V10Skins skins;
        CHECK(v10_parse_skins(sk, 16, &skins) && skins.uid == 2 && skins.primary == 7 && skins.secondary == 8 && skins.melee == 9,
              "SKINS parse");

        TSpawn other_s = default_spawn();
        other_s.uid = 2; other_s.is_you = 0; other_s.class_index = 3; other_s.team = 1; other_s.health = 87.6f; other_s.max_health = 100;
        other_s.pos[0] = 10.4f; other_s.pos[1] = 20.6f; other_s.pos[2] = -5; other_s.dir[0] = 1.5f; other_s.dir[1] = 0.25f;
        other_s.name = "Ada"; other_s.secondary = 4; other_s.hat = 3; other_s.body = 5; other_s.hair = 0x112233; other_s.skin_color = -1;
        other_s.dye = 8; other_s.waist = 6; other_s.face = 7; other_s.head = 15; other_s.back = 16; other_s.shoe = 17; other_s.pet = 18;
        other_s.wrist = 19; other_s.charm0 = 20; other_s.charm1 = 21; other_s.player_card = 22; other_s.head_mlt = 1;
        uint8_t buf[150];
        spawn_buf(buf, &other_s);
        V10Spawn other;
        CHECK(v10_parse_spawn(buf, 150, &other), "SPAWN parse");
        V10Skins sk2 = {.uid = 2, .primary = 7, .secondary = 8, .melee = 9};
        V10Out o;
        v10_out_init(&o);
        const KrunkerValue rec = v10_player_add_record(&o, &other, &sk2, 1, "SOCKET");
        const KrunkerValue want[53] = {
            S("2"), N(2), N(10), N(21), N(-5), S("Ada"), N(3), N(88), N(100), N(1), N(0), N(0), ARR(N(7), N(8)), N(3), N(5), N(4),
            N(0), NIL, N(0.25), N(9), N(-1), N(-1), N(-1), N(-1), N(8), N(0), N(-1), N(0), S("Ada"), N(17), N(6), N(0),
            S("#112233"), N(7), N(18), N(-1), N(19), N(0), N(1), ARR(N(20), N(21)), N(0), N(16), N(15), N(22), N(0), N(0), N(0),
            N(0), N(0), N(0), N(0), N(0), N(-1),
        };
        CHECK(rec.type == KRUNKER_ARRAY && rec.len == 53, "the add record has 53 fields");
        for (uint32_t i = 0; i < 53 && rec.type == KRUNKER_ARRAY; i++) {
            if (!vequal(&rec.u.items[i], &want[i])) {
                printf("  field %u differs\n", i);
                CHECK(0, "add record field %u as the TS test", i);
            }
        }
        v10_out_free(&o);

        // SKINS V2 (40 bytes, patch 6): each worn skin's paint goes on the add record's weapon slots as v10.0.7's owned copy
        // {i, m} (getPlayerAddData sends player.skins / meleeIndex as held, deob-10.0.7.js:176753; the client reads i and
        // m.paint / m.paintShader, :24322-24337, :174190-174195); an unpainted slot stays the plain index
        {
            uint8_t v2[40];
            const int32_t v2vals[10] = {2, 7, 8, 9, 0x112233, -1, -1, -1, -1, 3};
            for (int i = 0; i < 10; i++) put_i32(v2, (size_t)i * 4, v2vals[i]);
            V10Skins painted = {.uid = -1};
            CHECK(v10_parse_skins(v2, 40, &painted) && painted.has_paint && painted.paint_color[0] == 0x112233 &&
                      painted.paint_shader[0] == -1 && painted.paint_color[2] == -1 && painted.paint_shader[2] == 3,
                  "SKINS V2 parse: the paint of each slot");
            CHECK(v10_parse_skins(sk, 16, &skins) && !skins.has_paint, "SKINS V1 parse: no paint");
            v10_out_init(&o);
            const KrunkerValue prec = v10_player_add_record(&o, &other, &painted, 1, "SOCKET");
            static const char *const im[2] = {"i", "m"};
            static const char *const paint_key[1] = {"paint"}, *const shader_key[1] = {"paintShader"};
            const KrunkerValue primary_m = kv_map(1, paint_key, (KrunkerValue[]){S("#112233")});
            const KrunkerValue melee_m = kv_map(1, shader_key, (KrunkerValue[]){N(3)});
            const KrunkerValue want_pair = ARR(kv_map(2, im, (KrunkerValue[]){N(7), primary_m}), N(8));
            const KrunkerValue want_melee = kv_map(2, im, (KrunkerValue[]){N(9), melee_m});
            CHECK(prec.type == KRUNKER_ARRAY && prec.len == 53 && vequal(&prec.u.items[12], &want_pair),
                  "a painted primary is {i: 7, m: {paint: \"#112233\"}}, the unpainted secondary the index 8");
            CHECK(prec.type == KRUNKER_ARRAY && prec.len == 53 && vequal(&prec.u.items[19], &want_melee),
                  "a shader-painted melee is {i: 9, m: {paintShader: 3}}");
            v10_out_free(&o);
            v10_out_init(&o);
            const KrunkerValue urec = v10_player_add_record(&o, &other, &skins, 1, "SOCKET");
            CHECK(urec.type == KRUNKER_ARRAY && urec.len == 53 && vequal(&urec.u.items[12], &want[12]) && vequal(&urec.u.items[19], &want[19]),
                  "a V1 SKINS keeps the plain indices");
            v10_out_free(&o);
        }

        TSpawn mine_s = default_spawn();
        mine_s.uid = 1; mine_s.is_you = 1; mine_s.class_index = 4; mine_s.team = 0; mine_s.name = "me";
        uint8_t mbuf[150];
        spawn_buf(mbuf, &mine_s);
        V10Spawn mine;
        CHECK(v10_parse_spawn(mbuf, 150, &mine), "our SPAWN parse");
        v10_out_init(&o);
        const KrunkerValue mrec = v10_player_add_record(&o, &mine, NULL, 0, "SOCKET");
        CHECK(vequal(&mrec.u.items[0], &KRUNKER_V_STR("SOCKET")), "our id is the socket id");
        KrunkerValue start[8];
        v10_start_game(&mine, 300, 1, start);
        const KrunkerValue want_start[8] = {N(300), N(0), N(0), N(1), N(0), N(1), NIL, N(4)};
        CHECK(memcmp(start, want_start, 0) == 0 && vequal(&start[0], &want_start[0]) && vequal(&start[3], &want_start[3]) &&
                  vequal(&start[7], &want_start[7]) && start[6].type == KRUNKER_NIL, "buildStartGame(mine, 300, 1)");
        v10_out_free(&o);
        CHECK(!v10_parse_spawn(buf, 78, &other), "a short SPAWN is refused");
        {
            V10Spawn v2;
            CHECK(v10_parse_spawn(buf, 106, &v2), "V2 SPAWN (106 B) parses");
            CHECK(v2.uid == other.uid && v2.attach_index == -1 && v2.head_mlt == 1.0f &&
                      v2.head == -1 && v2.back == -1 && v2.shoe == -1 && v2.pet == -1 &&
                      v2.wrist == -1 && v2.charm[0] == -1 && v2.charm[1] == -1 &&
                      v2.player_card == -1 && v2.badge == -1,
                  "V2 SPAWN defaults WP-C and WP-F tail fields");
            V10Spawn v3;
            CHECK(v10_parse_spawn(buf, 114, &v3), "V3 SPAWN (114 B) parses");
            CHECK(v3.attach_index == other.attach_index && v3.head_mlt == other.head_mlt &&
                      v3.head == -1 && v3.badge == -1,
                  "V3 SPAWN keeps WP-C and defaults WP-F tail fields");
        }

        uint8_t board[257];
        memset(board, 0, sizeof board);
        board[0] = 2;
        const int32_t rows_in[8] = {1, 40, 3, 1, 2, 10, 0, 4};
        for (int i = 0; i < 8; i++) put_i32(board, 1 + (size_t)i * 4, rows_in[i]);
        int32_t rows[64];
        size_t row_count = 0;
        v10_out_init(&o);
        v10_map_leaderboard(&o, board, 257, 0, rows, &row_count);
        MSG_IS(&o, 0, "7", ARR(N(1), N(40), N(3), N(1), N(2), N(10), N(0), N(4)));
        v10_out_free(&o);
        /* LEADER_STATS after it repeats the rows (stat_count 3, score / kills / deaths): checked, nothing sent */
        uint8_t stats[322];
        memset(stats, 0, sizeof stats);
        stats[0] = 2;
        stats[1] = 3;
        put_i32(stats, 2, 1); put_i32(stats, 6, 2);
        const int32_t skd[8] = {40, 3, 1, 0, 10, 0, 4, 0}; /* values[16][4]: 3 used per row */
        for (int i = 0; i < 8; i++) put_i32(stats, 66 + (size_t)i * 4, skd[i]);
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 0, rows, row_count, 1);
        CHECK(!o.stop && o.count == 0, "a free-for-all's LEADER_STATS repeats the \"7\" rows: no message");
        v10_out_free(&o);
        put_i32(stats, 66, 41);
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 0, rows, row_count, 1);
        CHECK(stop_has(&o, "values differ"), "a LEADER_STATS value other than the LEADERBOARD's stops");
        v10_out_free(&o);

        /* Team Deathmatch's leaderStats are score, kills, deaths too (deob-10.0.7.js:106137): "7" from the board */
        v10_out_init(&o);
        v10_map_leaderboard(&o, board, 257, 1, rows, &row_count);
        MSG_IS(&o, 0, "7", ARR(N(1), N(40), N(3), N(1), N(2), N(10), N(0), N(4)));
        v10_out_free(&o);

        /* Capture the Flag: leaderStats ["caps", "score"] (:106145). The LEADERBOARD only keeps the rows, the LEADER_STATS
         * that follows is "7" [sid, caps, score] per row */
        v10_out_init(&o);
        v10_map_leaderboard(&o, board, 257, 3, rows, &row_count);
        CHECK(!o.stop && o.count == 0 && row_count == 8, "a CTF LEADERBOARD keeps its rows and sends nothing");
        v10_out_free(&o);
        memset(stats, 0, sizeof stats);
        stats[0] = 2;
        stats[1] = 2;
        put_i32(stats, 2, 1); put_i32(stats, 6, 2);
        put_i32(stats, 66, 3); put_i32(stats, 70, 40); /* uid 1: 3 caps, 40 score */
        put_i32(stats, 82, 0); put_i32(stats, 86, 10); /* uid 2: 0 caps, 10 score */
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 3, rows, row_count, 1);
        MSG_IS(&o, 0, "7", ARR(N(1), N(3), N(40), N(2), N(0), N(10)));
        v10_out_free(&o);
        stats[1] = 3;
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 3, rows, row_count, 1);
        CHECK(stop_has(&o, "columns differ"), "a LEADER_STATS whose column count is not the mode's leaderStats stops");
        v10_out_free(&o);
        stats[1] = 2;
        put_i32(stats, 6, 9);
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 3, rows, row_count, 1);
        CHECK(stop_has(&o, "rows differ"), "a LEADER_STATS of other players stops");
        v10_out_free(&o);
        v10_out_init(&o);
        v10_map_leader_stats(&o, stats, 322, 3, rows, row_count, 0);
        CHECK(stop_has(&o, "no LEADERBOARD"), "a LEADER_STATS with no LEADERBOARD before it stops");
        v10_out_free(&o);

        /* Zombies: four columns, points, zombies, downs, dmg (:105897) */
        memset(stats, 0, sizeof stats);
        stats[0] = 1;
        stats[1] = 4;
        put_i32(stats, 2, 1);
        put_i32(stats, 66, 300); put_i32(stats, 70, 25); put_i32(stats, 74, 2); put_i32(stats, 78, 1880);
        board[0] = 1;
        v10_out_init(&o);
        v10_map_leaderboard(&o, board, 257, 35, rows, &row_count);
        v10_map_leader_stats(&o, stats, 322, 35, rows, row_count, 1);
        CHECK(o.count == 1, "Zombies: one \"7\", from the LEADER_STATS");
        MSG_IS(&o, 0, "7", ARR(N(1), N(300), N(25), N(2), N(1880)));
        v10_out_free(&o);

        v10_out_init(&o);
        v10_map_leaderboard(&o, board, 257, 99, rows, &row_count);
        CHECK(stop_has(&o, "no leaderStats"), "a mode id outside the mode table stops");
        v10_out_free(&o);
    }

    // ---- MODE_SYNC_V7, DOM_UPDATE, AI_SYNC_V7, the bot add (v10Proxy.test.ts 244-329)
    {
        uint8_t sync[65];
        V10Out o;
        // scores, rounds, lockout, objective (uid, ms)
        memset(sync, 0, 65);
        // scores [0, 4, 0, 9, 0, 0]: team_scores[t] at t * 4 (the TS fixture's writeInt32LE(v, t * 4))
        put_i32(sync, 4, 4); put_i32(sync, 12, 9);
        put_i32(sync, 53, 0); put_i32(sync, 57, -1); put_i32(sync, 61, 0);
        v10_out_init(&o);
        v10_map_mode_sync(&o, sync, 65, 0);
        CHECK(o.count == 2, "mode sync: the scored teams");
        MSG_IS(&o, 0, "ts", N(1), N(4));
        MSG_IS(&o, 1, "ts", N(3), N(9));
        v10_out_free(&o);

        // a free-for-all's zero team scores send no "ts"
        memset(sync, 0, 65);
        put_i32(sync, 53, 0); put_i32(sync, 57, -1); put_i32(sync, 61, 0);
        v10_out_init(&o); v10_map_mode_sync(&o, sync, 65, 0);
        CHECK(o.count == 0 && !o.stop, "zero team scores in a mode sync: no ts");
        v10_out_free(&o);

        memset(sync, 0, 65);
        put_i32(sync, 53, 1500); put_i32(sync, 57, -1);
        v10_out_init(&o); v10_map_mode_sync(&o, sync, 65, 0);
        MSG_IS(&o, 0, "lkt", N(1500));
        v10_out_free(&o);

        memset(sync, 0, 65);
        put_i32(sync, 53, 0); put_i32(sync, 57, 3); put_i32(sync, 61, 4000);
        v10_out_init(&o); v10_map_mode_sync(&o, sync, 65, 0);
        MSG_IS(&o, 0, "obj", N(3), N(4000), B(1));
        v10_out_free(&o);
        v10_out_init(&o); v10_map_mode_sync(&o, sync, 65, 1);
        CHECK(o.count == 0 && !o.stop, "a weapon objective: wep was sent");
        v10_out_free(&o);

        memset(sync, 0, 65);
        put_i32(sync, 24, 2);
        v10_out_init(&o); v10_map_mode_sync(&o, sync, 65, 0);
        CHECK(stop_has(&o, "rounds"), "rounds stop the mode sync");
        v10_out_free(&o);

        // DOM_UPDATE (142): one flat uct list of [object id, capturedBy, captureT, lastTeamOn, teamsOn, mlt] per zone
        uint8_t dom[497];
        memset(dom, 0, sizeof dom);
        dom[0] = 2;
        put_i32((uint8_t *)dom, 1 + 0 * 31 + 0, 0);
        put_i32(dom, 1 + 0 * 31 + 4, 1);
        put_f32(dom, 1 + 0 * 31 + 8, 250);
        put_i32(dom, 1 + 0 * 31 + 12, 0);
        dom[1 + 0 * 31 + 16] = 1;
        dom[1 + 0 * 31 + 17] = 1;
        put_f32(dom, 1 + 0 * 31 + 23, 1.5f);
        put_i32(dom, 1 + 0 * 31 + 27, 42);
        put_i32(dom, 1 + 1 * 31 + 27, 57);
        v10_out_init(&o);
        v10_map_dom_update(&o, dom, 497);
        MSG_IS(&o, 0, "uct", ARR(N(42), N(1), N(250), NIL, ARR(N(1)), N(1.5), N(57), N(0), N(0), NIL, kv_arr(0, NULL), N(1)));
        v10_out_free(&o);
        put_i32(dom, 1 + 1 * 31 + 27, -1);
        v10_out_init(&o); v10_map_dom_update(&o, dom, 497);
        CHECK(stop_has(&o, "map object id"), "a zone with no map object id stops");
        v10_out_free(&o);

        // AI_SYNC_V7 (161): one chunk of bots -> the list of 9 values per bot; a short chunk ends the sync
        uint8_t one[2 + 31];
        memset(one, 0, sizeof one);
        one[0] = 1; one[1] = 1;
        put_i32(one, 2, 5);
        put_f32(one, 6, 1.26f); put_f32(one, 10, 2.04f); put_f32(one, 14, -3.5f);
        put_f32(one, 18, 0.123f); put_f32(one, 22, -0.5f);
        put_i32(one, 26, 88);
        one[30] = 1;
        put_u16(one, 31, 2);
        V10BotChunk chunk;
        CHECK(v10_parse_bot_sync_chunk(one, sizeof one, &chunk), "AI_SYNC chunk parse");
        CHECK(chunk.first == 1 && chunk.count == 1, "AI_SYNC: first chunk of 1 bot");
        CHECK(chunk.entries[0].sid == 5 && chunk.entries[0].x == 1.3 && chunk.entries[0].y == 2 && chunk.entries[0].z == -3.5 &&
              chunk.entries[0].xd == 0.12 && chunk.entries[0].yd == -0.5 && chunk.entries[0].health == 88 &&
              chunk.entries[0].did_move == 1 && chunk.entries[0].team == 2,
              "AI_SYNC entry: sid, x 1.3, y 2, z -3.5, xD 0.12, yD -0.5, health 88, didMov true, team 2");
        uint8_t empty_chunk[2] = {0, 0};
        CHECK(v10_parse_bot_sync_chunk(empty_chunk, 2, &chunk) && chunk.count == 0, "an empty AI_SYNC chunk is a chunk");
        CHECK(v10_parse_bot_sync_chunk(empty_chunk, 1, &chunk) == 0, "a one-byte AI_SYNC is malformed");
        v10_out_init(&o);
        v10_map_mode_sync(&o, sync, 10, 0);
        CHECK(stop_has(&o, "malformed"), "a short mode sync is malformed");
        v10_out_free(&o);

        // AI_ADD_V7 (162): the v7 bot record -> aai [sid, index, name, x, y, z, dat]
        uint8_t bot[237];
        memset(bot, 0, sizeof bot);
        put_i32(bot, 0, 9); put_i32(bot, 4, 4);
        put_str(bot, 8, "Bot", 40);
        put_f32(bot, 48, 1.5f); put_f32(bot, 52, 2); put_f32(bot, 56, 3);
        bot[60] = 1; bot[61] = 1; bot[62] = 1;
        put_u16(bot, 66, 2);
        put_f32(bot, 68, 0.5f); put_f32(bot, 72, 30); put_f32(bot, 76, 100); put_f32(bot, 80, 1.5f);
        put_f32(bot, 84, 0.25f); put_f32(bot, 88, 0.5f); put_f32(bot, 92, 0);
        put_str(bot, 96, "46544e", 16);
        put_i32(bot, 112, 7);
        put_str(bot, 116, "a/b.glb", 24);
        put_f32(bot, 140, 1.25f);
        put_u16(bot, 144, 3);
        bot[146] = 1;
        put_f32(bot, 147, 0.5f); put_f32(bot, 151, 0.5f);
        bot[155] = 2; bot[156] = 4;
        put_f32(bot, 157, 0.25f); put_f32(bot, 161, 0.75f); bot[165] = 1;
        put_f32(bot, 166, 0.125f); put_f32(bot, 170, 2);
        bot[63] = 0; bot[64] = 1; bot[65] = 1;
        v10_out_init(&o);
        v10_map_bot_add(&o, bot, 237);
        CHECK(o.count == 1 && !strcmp(o.msgs[0].label, "aai") && o.msgs[0].argc == 1, "bot add -> aai (one record argument)");
        const KrunkerValue head6[6] = {N(9), N(4), S("Bot"), N(1.5), N(2), N(3)};
        for (int i = 0; i < 6 && o.count; i++) CHECK(vequal(&o.msgs[0].args[0].u.items[i], &head6[i]), "aai head field %d", i);
        const char *dk[28] = {"hasAnim", "animS", "soundR", "team", "health", "mSize", "mYOff", "mROff", "hbh", "asset", "idl", "src",
                              "noVis", "tagScale", "lvl", "side", "opacity", "alphaTest", "texEncode", "noSmooth", "noFog", "fTrans",
                              "frames", "frameT", "rAnim", "rAnimA", "bobD", "bobS"};
        const KrunkerValue dv[28] = {N(1), N(0.5), N(30), N(2), N(100), N(1.5), N(0.25), N(0.5), N(1), S("46544e"), N(7), S("a/b.glb"),
                                     N(1), N(1.25), N(3), N(1), N(0.5), N(0.5), N(2), B(1), B(0), B(1), N(4), N(0.25), N(0.75), N(1),
                                     N(0.125), N(2)};
        KrunkerValue want_dat = kv_map(28, dk, dv);
        if (o.count) CHECK(vequal(&o.msgs[0].args[0].u.items[6], &want_dat), "aai dat: the TS object");
        v10_out_free(&o);
        bot[60] = 0;
        v10_out_init(&o); v10_map_bot_add(&o, bot, 237);
        CHECK(o.count == 1 && vequal(&o.msgs[0].args[0].u.items[6], &KRUNKER_V_NUM(0)), "a bot with no data: dat 0");
        v10_out_free(&o);
    }

    // ---- the per-tick state record (v10Proxy.test.ts 586-606), the chat kinds (575-586), the native STATE
    {
        uint8_t st[79];
        memset(st, 0, sizeof st);
        put_i32(st, 0, 4);
        put_f32(st, 13, 1.256f);
        put_f32(st, 17, 2);
        put_f32(st, 21, -3.5f);
        put_f32(st, 37, 0.5f);
        put_f32(st, 41, 1);
        put_f32(st, 57, 0.25f);
        st[61] = 1;
        put_f32(st, 53, 0.6f);
        put_i32(st, 9, 2);
        put_f32(st, 49, 1);
        st[62] = 1;
        put_f32(st, 63, 1); put_f32(st, 67, 2); put_f32(st, 71, 3);
        put_f32(st, 75, 42.4f);
        V10StateRec rec;
        CHECK(v10_map_state(st, 79, &rec), "STATE parse");
        KrunkerValue rv = state_rec_value(&rec);
        const KrunkerValue want[13] = {N(4), N(1.26), N(2), N(-3.5), N(57), N(29), N(0.25), N(1), N(1), N(2), N(1), ARR(N(1), N(2), N(3)), N(42)};
        CHECK(rv.type == KRUNKER_ARRAY && rv.len == 13, "the state record has 13 fields");
        for (uint32_t i = 0; i < 13 && rv.type == KRUNKER_ARRAY; i++) CHECK(vequal(&rv.u.items[i], &want[i]), "state field %u as the TS record", i);
        CHECK(!v10_map_state(st, 53, &rec), "a short STATE is malformed");
        V10StateRec rec_v1;
        CHECK(v10_map_state(st, 57, &rec_v1), "V1 STATE (57 B) parse");
        KrunkerValue rv1 = state_rec_value(&rec_v1);
        const KrunkerValue want_v1[13] = {N(4), N(1.26), N(2), N(-3.5), N(57), N(29), N(0), N(0), N(1), N(2), N(1), N(0), N(0)};
        CHECK(rv1.type == KRUNKER_ARRAY && rv1.len == 13, "the V1 state record has 13 fields");
        for (uint32_t i = 0; i < 13 && rv1.type == KRUNKER_ARRAY; i++) CHECK(vequal(&rv1.u.items[i], &want_v1[i]), "V1 state field %u", i);
        CHECK(fabs(rec_v1.height - (11.0 - 3.0 * (double)0.6f)) < 1e-6, "V1 state height uses crouch_val");

        uint8_t junk[330];
        memset(junk, 0, sizeof junk);
        junk[9] = 3;
        put_str(junk, 42, "You found [1.25] Junk", 288);
        V10Out o;
        v10_out_init(&o);
        v10_map_chat_v7(&o, junk, 330);
        MSG_IS(&o, 0, "ch", N(-1), NIL, S("<span style='color:#fff'>You</span> found <span style='color:#cc51f8'>[1.25]</span> Junk"), N(1));
        v10_out_free(&o);
        put_str(junk, 42, "You found [1.2] Junk x", 288);
        v10_out_init(&o); v10_map_chat_v7(&o, junk, 330);
        CHECK(stop_has(&o, "found-junk"), "a found-junk line that is not the v10 form stops");
        v10_out_free(&o);

        uint8_t ranked_chat[330];
        memset(ranked_chat, 0, sizeof ranked_chat);
        ranked_chat[9] = 4;
        put_str(ranked_chat, 42, "Queued for ranked", 288);
        v10_out_init(&o); v10_map_chat_v7(&o, ranked_chat, 330);
        MSG_IS(&o, 0, "ch", N(-1), NIL, S("Queued for ranked"), N(2), S("#5ce05a"));
        v10_out_free(&o);

        uint8_t chat[330];
        memset(chat, 0, sizeof chat);
        chat[0] = 0;
        put_i32(chat, 1, 7);
        put_i32(chat, 5, 3);
        chat[9] = 0;
        put_str(chat, 10, "Ada", 32);
        put_str(chat, 42, "hi <b>", 288);
        v10_out_init(&o); v10_map_chat_v7(&o, chat, 330);
        MSG_IS(&o, 0, "ch", N(0), S("Ada"), S("hi &lt;b&gt;"), N(0), NIL, NIL, N(7), NIL);
        v10_out_free(&o);
        v10_out_init(&o); v10_map_chat_v7(&o, chat, 329);
        CHECK(stop_has(&o, "malformed"), "a short CHAT_V7 is malformed");
        v10_out_free(&o);
    }

    // ---- the native INIT / MAP / CONFIG / NETWORK layouts (v10Translate.ts: parseMapInfo, parseMapData, ...)
    {
        uint8_t info[44];
        memset(info, 0, sizeof info);
        put_i32(info, 0, 3);
        put_i32(info, 4, (int32_t)0xc0ffee);
        put_i32(info, 8, 723);
        put_str(info, 12, "Test Map", 32);
        V10MapInfo mi;
        CHECK(v10_parse_map_info(info, 44, &mi) && mi.map_index == 3 && mi.hash == 0xc0ffee && mi.size == 723 &&
              !strcmp(mi.name, "Test Map"), "MAP_INFO parse");
        uint8_t req[4];
        v10_encode_map_request(0xc0ffee, req);
        CHECK(req[0] == 0xee && req[1] == 0xff && req[2] == 0xc0 && req[3] == 0, "MAP_REQUEST is the hash");
        uint8_t md[10 + 4] = {0};
        put_i32(md, 0, (int32_t)0xc0ffee); put_i32(md, 4, 0); put_u16(md, 8, 4);
        memcpy(md + 10, "abcd", 4);
        uint32_t h, off; const uint8_t *data; size_t dl;
        CHECK(v10_parse_map_data(md, 14, &h, &off, &data, &dl) && dl == 4 && h == 0xc0ffee && off == 0, "MAP_DATA parse");
        CHECK(!v10_parse_map_data(md, 13, &h, &off, &data, &dl), "a MAP_DATA with a short tail is refused");
        uint8_t netd[10];
        put_u16(netd, 0, 10); put_u16(netd, 2, 30); put_u16(netd, 4, 1);
        V10Network net;
        CHECK(v10_parse_network_data(netd, 10, &net) && net.snf == 10 && net.tf == 30 && net.sf == 1, "NETWORK_DATA parse");
        uint8_t init[18];
        memset(init, 0, sizeof init);
        init[0] = 1; init[1] = 4; init[2] = 2;
        put_i32(init, 3, 3); put_i32(init, 7, 0); put_u16(init, 11, 30); put_i32(init, 13, 1); init[17] = 3;
        V10Init vi;
        CHECK(v10_parse_init(init, 18, &vi) && vi.map_index == 3 && vi.mode_index == 0 && vi.tick_rate == 30 &&
              vi.client_id == 1 && vi.ruleset == 3, "INIT parse with the ruleset byte");
        CHECK(v10_parse_init(init, 16, &vi) == 0, "a short INIT is malformed");
        uint8_t gv[80];
        memset(gv, 0, sizeof gv);
        gv[0] = 0x01;
        V10GlobalValue g;
        CHECK(v10_parse_global_value(gv, 80, &g) && g.reset == 1 && g.key[0] == 0, "a reset-only gv parses with no key");
        gv[0] = 0;
        memcpy(gv + 1, "score_limit", 11);
        put_f64(gv, 72, 2.5);
        CHECK(v10_parse_global_value(gv, 80, &g) && g.reset == 0 && !strcmp(g.key, "score_limit") && g.value == 2.5, "gv parse");
        uint8_t snd[39];
        memset(snd, 0, sizeof snd);
        put_i32(snd, 0, 2); snd[4] = 1; snd[6] = 1; put_f32(snd, 7, 0.5f); put_f32(snd, 11, 1.25f); put_str(snd, 15, "footstep", 24);
        V10PlayerSound ps;
        CHECK(v10_parse_player_sound(snd, 39, &ps) && ps.uid == 2 && ps.add && ps.loop && !ps.force && ps.volume == 0.5 &&
              ps.rate == 1.25 && !strcmp(ps.name, "footstep"), "PLAYER_SOUND parse");
        /* patch 7 (shared.h NET_PROTOCOL_PATCH_SOUND_V2): the 64-byte name, which the bridge's own HELLO asks for */
        uint8_t snd2[79];
        memset(snd2, 0, sizeof snd2);
        memcpy(snd2, snd, 15);
        put_str(snd2, 15, "inspect_monte_carlo_spin", 64);
        CHECK(v10_parse_player_sound(snd2, 79, &ps) && ps.uid == 2 && ps.add && !strcmp(ps.name, "inspect_monte_carlo_spin"),
              "PLAYER_SOUND V2 parse (%s)", ps.name);
        CHECK(!v10_parse_player_sound(snd2, 78, &ps) && !v10_parse_player_sound(snd2, 40, &ps), "PLAYER_SOUND: other lengths");
        CHECK(sizeof(NetSoundPacket) == 88 && sizeof(NetStopSoundPacket) == 65 && sizeof(NetPlayerSoundPacket) == 79 &&
                  NET_SOUND_NAME_SIZE == 64 && NET_SOUND_NAME_SIZE_V1 == 24,
              "the sound packet layouts the bridge reads are shared.h's");

        /* SOUND (NetSoundPacket 88 / 48) -> "s" / "so", the sound as its config.networkSounds id (game.playSound) */
        {
            uint8_t so[88];
            V10Out oo;
            memset(so, 0, sizeof so);
            put_str(so, 0, "weapon_1", 64);
            put_i32(so, 64, 7);
            put_f32(so, 68, 1.5f); put_f32(so, 72, 2); put_f32(so, 76, -3); put_f32(so, 80, 0.5f); put_f32(so, 84, 1.25f);
            v10_out_init(&oo);
            v10_map_sound(&oo, so, 88);
            MSG_IS(&oo, 0, "s", N(5), N(7), N(1.5), N(2), N(-3), N(0.5), N(1.25), NIL, NIL, B(0), B(0)); /* networkSounds[5] at sid 7 */
            v10_out_free(&oo);
            memset(so, 0, 64);
            put_str(so, 0, "nuke_0", 64); /* an emitterSounds name the network list lacks: sent as the name */
            put_i32(so, 64, -1);
            v10_out_init(&oo);
            v10_map_sound(&oo, so, 88);
            MSG_IS(&oo, 0, "s", S("nuke_0"), N(0), N(1.5), N(2), N(-3), N(0.5), N(1.25), NIL, NIL, B(1), B(0)); /* forcePos */
            v10_out_free(&oo);
            memset(so, 0, 64);
            put_str(so, 0, "asset:30001", 64);
            put_i32(so, 64, -2);
            v10_out_init(&oo);
            v10_map_sound(&oo, so, 88);
            MSG_IS(&oo, 0, "so", N(30001), N(0.5), N(1), N(0), N(0), N(0), N(1.25), NIL, NIL, B(1)); /* 2D, a user asset */
            v10_out_free(&oo);
            memset(so, 0, 64);
            put_str(so, 0, "inspect_monte_carlo_spin", 64);
            put_i32(so, 64, 7);
            v10_out_init(&oo);
            v10_map_sound(&oo, so, 88);
            MSG_IS(&oo, 0, "s", N(267), N(7), N(1.5), N(2), N(-3), N(0.5), N(1.25), NIL, NIL, B(0), B(0)); /* the longest name */
            v10_out_free(&oo);
            uint8_t s1[48]; /* a server before patch 7: the 24-byte name */
            memset(s1, 0, sizeof s1);
            put_str(s1, 0, "taunt_0", 24);
            put_i32(s1, 24, 3);
            put_f32(s1, 40, 0.25f); put_f32(s1, 44, 1);
            v10_out_init(&oo);
            v10_map_sound(&oo, s1, 48);
            MSG_IS(&oo, 0, "s", N(1), N(3), N(0), N(0), N(0), N(0.25), N(1), NIL, NIL, B(0), B(0));
            v10_out_free(&oo);
            v10_out_init(&oo);
            v10_map_sound(&oo, s1, 47);
            CHECK(stop_has(&oo, "malformed"), "a short SOUND is malformed");
            v10_out_free(&oo);
            memset(s1, 0, 24);
            v10_out_init(&oo);
            v10_map_sound(&oo, s1, 48);
            CHECK(!oo.stop && oo.count == 0, "a SOUND without a name plays nothing");
            v10_out_free(&oo);

            /* STOP_SOUND (NetStopSoundPacket 65 / 25) -> "sso" [sound, isAsset] */
            uint8_t st[65];
            memset(st, 0, sizeof st);
            put_str(st, 0, "30001", 64);
            st[64] = 1;
            v10_out_init(&oo);
            v10_map_stop_sound(&oo, st, 65);
            MSG_IS(&oo, 0, "sso", N(30001), B(1));
            v10_out_free(&oo);
            uint8_t st1[25];
            memset(st1, 0, sizeof st1);
            put_str(st1, 0, "scare_0", 24);
            v10_out_init(&oo);
            v10_map_stop_sound(&oo, st1, 25);
            MSG_IS(&oo, 0, "sso", S("scare_0"), B(0));
            v10_out_free(&oo);
            memset(st1, 0, 24);
            put_str(st1, 0, "spray", 24);
            v10_out_init(&oo);
            v10_map_stop_sound(&oo, st1, 25);
            MSG_IS(&oo, 0, "sso", N(0), B(0));
            v10_out_free(&oo);
            v10_out_init(&oo);
            v10_map_stop_sound(&oo, st1, 26);
            CHECK(stop_has(&oo, "malformed"), "a STOP_SOUND of another length is malformed");
            v10_out_free(&oo);
        }
        uint8_t tm[5];
        put_i32(tm, 0, 300); tm[4] = 0;
        V10Timer tt;
        CHECK(v10_parse_timer(tm, 5, &tt) && tt.seconds == 300 && !tt.end, "TIMER parse");
    }

    // ---- the config (buildConfig) and the INIT_GAME arguments
    {
        const char *text = "{\"host\":1,\"settings\":{\"hitBoxPad\":1,\"timeLimit\":5},\"classes\":[1,2]}";
        cJSON *root = v10_config_parse((const uint8_t *)text, strlen(text));
        CHECK(root != NULL, "the config is JSON");
        V10Out o;
        v10_out_init(&o);
        const KrunkerValue cfg = v10_config_value(&o, root);
        const char *ck[3] = {"hitBoxPad", "timeLimit", "classes"};
        const KrunkerValue cv[3] = {N(1), N(5), ARR(N(1), N(2))};
        KrunkerValue want_cfg = kv_map(3, ck, cv);
        CHECK(vequal(&cfg, &want_cfg), "buildConfig: the settings, then the classes");
        v10_out_free(&o);
        cJSON_Delete(root);
        CHECK(v10_config_parse((const uint8_t *)"null", 4) == NULL, "a null config is refused (buildConfig throws)");
        CHECK(v10_config_parse((const uint8_t *)"{", 1) == NULL, "a config that is not JSON is refused");

        V10Out o2;
        v10_out_init(&o2);
        V10Init init = {3, 0, 30, 1, 3};
        const char *map = "{\"name\":\"Test Map\"}";
        V10Network net = {10, 30, 1};
        const KrunkerValue nv = v10_network_value(&o2, &net);
        const KrunkerValue cfg2 = KRUNKER_V_MAP(NULL, 0);
        v10_init_game(&o2, &init, (const uint8_t *)map, strlen(map), cfg2, nv, 0);
        CHECK(o2.count == 1 && !strcmp(o2.msgs[0].label, "init") && o2.msgs[0].argc == 20, "INIT_GAME has 20 arguments");
        if (o2.count) {
            const V10Msg *m = &o2.msgs[0];
            CHECK(vequal(&m->args[0], &KRUNKER_V_NUM(3)), "init arg 0 is the map index");
            CHECK(vequal(&m->args[1], &KRUNKER_V_NUM(0)), "init arg 1 is the mode");
            CHECK(m->args[9].type == KRUNKER_MAP && m->args[9].u.items[1].len == strlen(map) &&
                  !memcmp(m->args[9].u.items[1].u.str, map, strlen(map)), "init arg 9: the map JSON text in customMapData.data");
            CHECK(m->args[12].type == KRUNKER_MAP, "init arg 12: the networking object");
            CHECK(vequal(&m->args[13], &KRUNKER_V_BOOL(1)), "init arg 13 is true");
            CHECK(vequal(&m->args[16], &KRUNKER_V_BOOL(0)), "init arg 16 is isRanked");
            CHECK(m->args[11].type == KRUNKER_MAP && m->args[11].len == 1 && vequal(&m->args[11].u.items[1], &KRUNKER_V_NUM(1)),
                  "init arg 11 is the sync data {gor: 1} (the v10 init reads it)");
        }
        v10_out_free(&o2);

        // An official map (HQ is Krunker's mapIndex 34; the native list numbers it 26): the client has every
        // official map by mapIndex (GET /maps/<index>), so its INIT carries that index and no custom map
        // (arg 9 nil; a custom game's map is inline). A custom map with the same name and another object
        // count keeps the native index and its inline map.
        {
            const size_t cap = 64 + 1465 * 4;
            char *hq = malloc(cap);
            CHECK(hq != NULL, "a buffer for the HQ map JSON");
            if (hq) {
                size_t len = (size_t) snprintf(hq, cap, "{\"name\":\"HQ\",\"objects\":[");
                for (int i = 0; i < 1465; i++) len += (size_t) snprintf(hq + len, cap - len, i ? ",{}" : "{}");
                len += (size_t) snprintf(hq + len, cap - len, "]}");
                const V10Init hq_init = {26, 0, 30, 1, 3};
                const KrunkerValue cfg3 = KRUNKER_V_MAP(NULL, 0);

                V10Out o3;
                v10_out_init(&o3);
                const KrunkerValue nv3 = v10_network_value(&o3, &net);
                v10_init_game(&o3, &hq_init, (const uint8_t *)hq, len, cfg3, nv3, 0);
                CHECK(o3.count == 1 && o3.msgs[0].argc == 20, "the official map's INIT_GAME has 20 arguments");
                if (o3.count) {
                    CHECK(vequal(&o3.msgs[0].args[0], &KRUNKER_V_NUM(34)),
                          "an official map's init arg 0 is its Krunker mapIndex (HQ 34, not the native list's 26)");
                    CHECK(vequal(&o3.msgs[0].args[9], &KRUNKER_V_NIL),
                          "an official map's init arg 9 is nil (no custom map: the client loads it from its catalogue)");
                }
                v10_out_free(&o3);

                const char *named = "{\"name\":\"HQ\",\"objects\":[{}]}";
                V10Out o4;
                v10_out_init(&o4);
                const KrunkerValue nv4 = v10_network_value(&o4, &net);
                v10_init_game(&o4, &hq_init, (const uint8_t *)named, strlen(named), cfg3, nv4, 0);
                if (o4.count) {
                    CHECK(vequal(&o4.msgs[0].args[0], &KRUNKER_V_NUM(26)), "a custom map named HQ keeps the native mapIndex");
                    CHECK(o4.msgs[0].args[9].type == KRUNKER_MAP, "a custom map named HQ keeps its inline map (arg 9)");
                }
                v10_out_free(&o4);
                free(hq);
            }
        }
    }

    // ---- chunk assembly (ChunkAssembly): in order, refused out of order or overlong
    {
        V10Chunks c;
        CHECK(v10_chunks_init(&c, 4) == 0, "a chunk assembly of 4");
        CHECK(!v10_chunks_add(&c, 2, (const uint8_t *)"ab", 2), "an out-of-order chunk is refused");
        CHECK(v10_chunks_add(&c, 0, (const uint8_t *)"ab", 2) && v10_chunks_add(&c, 2, (const uint8_t *)"cd", 2), "in-order chunks");
        CHECK(v10_chunks_complete(&c) && !memcmp(c.buf, "abcd", 4), "the assembled bytes");
        CHECK(!v10_chunks_add(&c, 4, (const uint8_t *)"e", 1), "an overlong chunk is refused");
        v10_chunks_free(&c);
    }

    // ---- JS value semantics that the ENT and the INIT rely on
    {
        KrunkerValue arr_one_hex = ARR(S("#ABCDEF"));
        CHECK(v10_truthy(&arr_one_hex), "an array is truthy");
        CHECK(!v10_truthy(&KRUNKER_V_NUM(0)) && v10_truthy(&KRUNKER_V_NUM(2)), "numbers: 0 is falsy");
        CHECK(!v10_truthy(&KRUNKER_V_STR("")) && v10_truthy(&KRUNKER_V_STR("x")), "strings");
    }

    // ---- the msgpack frames of the v10 client (krunker_proto: the official codec) against the TS codec's bytes
    // (net-bridge/utils.ts: msgpack-lite + the 2-byte ahNum trailer). Fixtures from /tmp generated by the TS codec.
    {
        // msgpack-lite writes integers >= 2^32 as float64; the official dialect writes them as uint64 / int64: the
        // values decode the same, so those are compared as values, not bytes.
        static const struct { const char *name; const char *hex; } fx[] = {
            {"io_init", "92a7696f2d696e6974ac6162636465666768696a6b6c0000"},
            {"load", "93a46c6f6164cd4e20ac6162636465666768696a6b6c0000"},
            {"inst_id", "92a7696e73742d6964a84b4e3a6c6f63616c0000"},
            {"k_record", "94a16b919d09cb3ff428f5c28f5c290203391dcb3fd000000000000001010201002a0acd04d20000"},
            {"ts_pair", "93a2747301050000"},
            {"gv", "93a26776ab73636f72655f6c696d6974cb40040000000000000000"},
            {"lv", "92a26c76030000"},
            {"sync_empty", "92a26169000000"},
        };
        (void)fx;
        // the frame of label + args with trailer 0 (encode_ah(0)): the bytes of the TS frame
        struct { const char *hex; const char *label; KrunkerValue args[8]; uint32_t argc; } cases[] = {
            {"92a7696f2d696e6974ac6162636465666768696a6b6c0000", "io-init", {S("abcdefghijkl")}, 1},
            {"93a46c6f6164cd4e20ac6162636465666768696a6b6c0000", "load", {N(20000), S("abcdefghijkl")}, 2},
            {"92a7696e73742d6964a84b4e3a6c6f63616c0000", "inst-id", {S("KN:local")}, 1},
            {"93a2747301050000", "ts", {N(1), N(5)}, 2},
            {"93a26776ab73636f72655f6c696d6974cb40040000000000000000", "gv", {S("score_limit"), N(2.5)}, 2},
            {"92a26c76030000", "lv", {N(3)}, 1},
            {"92a26169000000", "ai", {N(0)}, 1},
        };
        for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
            KrunkerBuf buf = {0};
            CHECK(krunker_proto_encode_ah(0, cases[c].label, cases[c].args, cases[c].argc, &buf) == 0, "encode %s", cases[c].label);
            uint8_t want[256];
            size_t wn = strlen(cases[c].hex) / 2;
            for (size_t i = 0; i < wn; i++) {
                unsigned v = 0;
                sscanf(cases[c].hex + 2 * i, "%2x", &v);
                want[i] = (uint8_t)v;
            }
            CHECK(buf.len == wn && !memcmp(buf.data, want, wn), "%s frame bytes = the TS codec's", cases[c].label);
            krunker_buf_free(&buf);
        }

        // k with one player record: [[13 fields]], sendRate 10, server time 1234 (the TS "k" frame)
        {
            KrunkerValue rec[13] = {N(9), N(1.26), N(2), N(3), N(57), N(29), N(0.25), N(1), N(1), N(2), N(1), N(0), N(42)};
            KrunkerValue recs = kv_arr(1, (KrunkerValue[]){kv_arr(13, rec)});
            KrunkerValue args[3] = {recs, N(10), N(1234)};
            KrunkerBuf buf = {0};
            CHECK(krunker_proto_encode_ah(0, "k", args, 3, &buf) == 0, "encode k");
            const char *hex = "94a16b919d09cb3ff428f5c28f5c290203391dcb3fd000000000000001010201002a0acd04d20000";
            size_t wn = strlen(hex) / 2;
            int same = buf.len == wn;
            for (size_t i = 0; same && i < wn; i++) {
                unsigned v = 0;
                sscanf(hex + 2 * i, "%2x", &v);
                same = buf.data[i] == v;
            }
            CHECK(same, "the k frame bytes = the TS codec's (its trailer is the ahNum bytes of the fixture)");
            krunker_buf_free(&buf);
        }

        // the 53-field add record: the same bytes as the TS codec's frame (the record of the TS test)
        {
            KrunkerValue f[53] = {
                S("2"), N(2), N(10), N(21), N(-5), S("Ada"), N(3), N(88), N(100), N(1), N(0), N(0), ARR(N(7), N(8)), N(3), N(5), N(4),
                N(0), NIL, N(0.25), N(9), N(-1), N(-1), N(-1), N(-1), N(8), N(0), N(-1), N(0), S("Ada"), N(17), N(6), N(0),
                S("#112233"), N(7), N(18), N(-1), N(19), N(0), N(1), ARR(N(20), N(21)), N(0), N(16), N(15), N(22), N(0), N(0), N(0),
                N(0), N(0), N(0), N(0), N(0), N(-1),
            };
            KrunkerValue args[2] = {kv_arr(53, f), N(1)};
            KrunkerBuf buf = {0};
            CHECK(krunker_proto_encode_ah(0, "0", args, 2, &buf) == 0, "encode the add record");
            const char *hex = "93a130dc0035a132020a15fba341646103586401000092070803050400c0cb3fd000000000000009ffffffff0800ff00a3416461110600a7233131323233330712ff13000192141500100f160000000000000000ff010000";
            size_t wn = strlen(hex) / 2;
            int same = buf.len == wn;
            for (size_t i = 0; i < wn && same; i++) {
                unsigned v = 0;
                sscanf(hex + 2 * i, "%2x", &v);
                same = buf.data[i] == v;
            }
            CHECK(same, "the add record frame bytes = the TS codec's");
            krunker_buf_free(&buf);
        }

        // the integers past 2^32 decode to the TS values (msgpack-lite's float64 frame, the official dialect's uint64)
        {
            KrunkerValue big[6] = {N(4294967296.0), N(-2147483649.0), N(9007199254740991.0), N(-9007199254740991.0), N(0.5), N(0)};
            KrunkerBuf buf = {0};
            CHECK(krunker_proto_encode_ah(0, "x", big, 6, &buf) == 0, "encode the big integers");
            KrunkerFrame fr;
            memset(&fr, 0, sizeof fr);
            CHECK(krunker_proto_decode(buf.data, buf.len, 0, &fr) == 0, "decode the big integers");
            CHECK(fr.argc == 6, "six values back");
            const double want_big[6] = {4294967296.0, -2147483649.0, 9007199254740991.0, -9007199254740991.0, 0.5, 0};
            for (uint32_t i = 0; i < fr.argc && i < 6; i++) CHECK(fr.args[i].type == KRUNKER_NUM && fr.args[i].u.num == want_big[i], "big value %u", i);
            krunker_frame_free(&fr);
            krunker_buf_free(&buf);
        }

        // client frames (ahNum 0x2a in the trailer): en and ct decode to the TS args
        {
            const char *en_hex = "98a2656e9304ffff1012c2c3a0c0020a";
            uint8_t fr_bytes[64];
            size_t n = strlen(en_hex) / 2;
            for (size_t i = 0; i < n; i++) { unsigned v = 0; sscanf(en_hex + 2 * i, "%2x", &v); fr_bytes[i] = (uint8_t)v; }
            KrunkerFrame fr;
            memset(&fr, 0, sizeof fr);
            CHECK(krunker_proto_decode(fr_bytes, n, 0, &fr) == 0, "decode the en frame");
            CHECK(fr.ah_echo == 0x2a && !strcmp(fr.name, "en") && fr.argc == 7, "en: ahNum 42, label, seven args");
            if (fr.argc == 7) {
                CHECK(fr.args[0].type == KRUNKER_ARRAY && fr.args[0].len == 3, "en arg 0: the join array");
                CHECK(vequal(&fr.args[1], &KRUNKER_V_NUM(16)), "en arg 1 is 16");
                CHECK(vequal(&fr.args[3], &KRUNKER_V_BOOL(0)), "en arg 3 is false");
                CHECK(vequal(&fr.args[4], &KRUNKER_V_BOOL(1)), "en arg 4 is true");
            }
            krunker_frame_free(&fr);
            const char *ct_hex = "92a26374ab68656c6c6f207468657265020a";
            n = strlen(ct_hex) / 2;
            for (size_t i = 0; i < n; i++) { unsigned v = 0; sscanf(ct_hex + 2 * i, "%2x", &v); fr_bytes[i] = (uint8_t)v; }
            memset(&fr, 0, sizeof fr);
            CHECK(krunker_proto_decode(fr_bytes, n, 0, &fr) == 0 && !strcmp(fr.name, "ct") && fr.ah_echo == 0x2a, "decode the ct frame");
            KrunkerValue chat = fr.args[0];
            uint8_t text[V10_CHAT_TEXT_SIZE];
            CHECK(v10_encode_chat(&chat, text) == 12 && !memcmp(text, "hello there\0", 12), "ct text -> CHAT_SEND bytes");
            krunker_frame_free(&fr);
        }

        // a frame too short for a trailer and a non-array payload are refused
        {
            KrunkerFrame fr;
            uint8_t two[2] = {0x92, 0x00};
            CHECK(krunker_proto_decode(two, 2, 0, &fr) != 0, "a 2-byte frame is refused");
            uint8_t not_array[3] = {0x01, 0x00, 0x00};
            CHECK(krunker_proto_decode(not_array, 3, 0, &fr) != 0, "a non-array frame is refused");
        }
    }

    /* ---- NET_PACKET_END (16, 330 bytes): end [endType, didWin, endData, winner, endIndex, reward, tmpBPData];
     * endData has an empty vo and mts (the client's map pick takes the fallback when mts is empty) and the player's
     * medals as the flat mdls [name, count, ...] (NET_PACKET_END_MEDALS, 243, right before the END) */
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1; /* a victory */
        V10Out o;
        v10_out_init(&o);
        v10_map_end(&o, endp, 330, NULL, NULL);
        {
            const KrunkerValue kv[10] = {S("vo"), KRUNKER_V_MAP(NULL, 0), S("mts"), KRUNKER_V_ARRAY(NULL, 0), S("tms"), NIL, S("ed"), KRUNKER_V_ARRAY(NULL, 0),
                                         S("mdls"), KRUNKER_V_ARRAY(NULL, 0)};
            const KrunkerValue end_data = KRUNKER_V_MAP(kv, 5);
            const KrunkerValue want[] = {N(0), B(1), end_data, N(-1), NIL, NIL, NIL}; /* arg 4: endIndex, null for a clock end (:195089) */
            CHECK(msg_is(&o, 0, "end", want, 7), "END -> end [0, true, endData with an empty vo, mts and mdls, -1, null, null, null]");
        }
        v10_out_free(&o);
        endp[0] = 0xff; /* a draw */
        v10_out_init(&o);
        v10_map_end(&o, endp, 330, NULL, NULL);
        CHECK(o.count == 1 && o.msgs[0].args[1].type == KRUNKER_NUM && o.msgs[0].args[1].u.num == -1, "END with result -1 is a draw (didWin -1)");
        v10_out_free(&o);
        v10_out_init(&o);
        v10_map_end(&o, endp, 329, NULL, NULL);
        CHECK(o.stop != NULL, "a short END stops the translation");
        v10_out_free(&o);
    }

    /* ---- NET_PACKET_END_MEDALS (243, NetEndMedalsPacket): parsed as the struct, refused when the size or an index is wrong,
     * and the END that follows carries them as endData.mdls in overlay.medalsList order (the names of the indexes) */
    {
        NetEndMedalsPacket medals;
        memset(&medals, 0, sizeof medals);
        medals.count = 2;
        medals.medals[0].index = 2; /* First Blood */
        medals.medals[0].count = 1;
        medals.medals[1].index = 9; /* Headshot */
        medals.medals[1].count = 300;
        uint8_t wire[sizeof medals];
        memcpy(wire, &medals, sizeof medals);
        NetEndMedalsPacket got;
        memset(&got, 0, sizeof got);
        CHECK(v10_parse_end_medals(wire, sizeof wire, &got) && got.count == 2 && got.medals[1].index == 9 && got.medals[1].count == 300,
              "END_MEDALS parses (%zu bytes: count, then index and count)", sizeof wire);
        CHECK(!v10_parse_end_medals(wire, sizeof wire - 1, &got), "a short END_MEDALS is refused");
        NetEndMedalsPacket bad = medals;
        bad.count = PLAYER_MEDAL_SLOTS + 1;
        uint8_t wire_bad[sizeof bad];
        memcpy(wire_bad, &bad, sizeof bad);
        CHECK(!v10_parse_end_medals(wire_bad, sizeof wire_bad, &got), "an END_MEDALS count over the medal list is refused");
        bad = medals;
        bad.medals[0].index = PROGRESSION_MEDAL_COUNT; /* not a medal */
        memcpy(wire_bad, &bad, sizeof bad);
        CHECK(!v10_parse_end_medals(wire_bad, sizeof wire_bad, &got), "an END_MEDALS index outside overlay.medalsList is refused");

        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        V10Out m;
        v10_out_init(&m);
        v10_map_end(&m, endp, 330, &got, NULL);
        {
            const KrunkerValue mdls[4] = {S("First Blood"), N(1), S("Headshot"), N(300)};
            const KrunkerValue kv[10] = {S("vo"), KRUNKER_V_MAP(NULL, 0), S("mts"), KRUNKER_V_ARRAY(NULL, 0), S("tms"), NIL, S("ed"), KRUNKER_V_ARRAY(NULL, 0),
                                         S("mdls"), KRUNKER_V_ARRAY(mdls, 4)};
            const KrunkerValue end_data = KRUNKER_V_MAP(kv, 5);
            const KrunkerValue want[] = {N(0), B(1), end_data, N(-1), NIL, NIL, NIL};
            CHECK(msg_is(&m, 0, "end", want, 7), "END after END_MEDALS: endData.mdls = [name, count, ...] in overlay.medalsList order");
        }
        v10_out_free(&m);
    }

    /* ---- NET 51 MODE_END after an END (a free-for-all): the end table is the END's endData.ed rows */
    CHECK(v10_mode_end_is_ffa((const uint8_t[]){0, 0, 0, 0, 0}, 5) == 1 && v10_mode_end_is_ffa((const uint8_t[]){1, 0, 0, 0}, 4) == 0 &&
          v10_mode_end_is_ffa((const uint8_t[]){0}, 1) == -1, "MODE_END: mode 0 is free-for-all, mode 1 is not, a short one is malformed");
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        endp[9] = 2; /* the board: two rows {uid, score, kills, deaths} */
        put_i32(endp, 10, 3); put_i32(endp, 14, 40); put_i32(endp, 18, 5); put_i32(endp, 22, 1);
        put_i32(endp, 26, 7); put_i32(endp, 30, 12); put_i32(endp, 34, 2); put_i32(endp, 38, 9);
        put_i32(endp, 266, 25); put_i32(endp, 270, 0); /* rewards */
        V10PlayerName names[1];
        memset(names, 0, sizeof names);
        names[0].uid = 3;
        snprintf(names[0].name, sizeof names[0].name, "Ann");
        V10Out e;
        v10_out_init(&e);
        const KrunkerValue ed = v10_end_rows(&e, endp, 330, names, 1);
        v10_map_end(&e, endp, 330, NULL, &ed);
        {
            const KrunkerValue cell1[2] = {S("Ann"), S("Ann")};
            const KrunkerValue cell2[2] = {S(""), S("")};
            /* flat, one value per endStats column (deob-10.0.7.js:195246-195264), the reward through its formatter (:18316-18318) */
            const KrunkerValue cells[12] = {N(3), KRUNKER_V_ARRAY(cell1, 2), N(40), N(5), N(1), S("<span style='color:#F8C55C'>+25</span> KR"),
                                            N(7), KRUNKER_V_ARRAY(cell2, 2), N(12), N(2), N(9), S("NONE")};
            const KrunkerValue kv[10] = {S("vo"), KRUNKER_V_MAP(NULL, 0), S("mts"), KRUNKER_V_ARRAY(NULL, 0), S("tms"), NIL, S("ed"), KRUNKER_V_ARRAY(cells, 12),
                                         S("mdls"), KRUNKER_V_ARRAY(NULL, 0)};
            const KrunkerValue end_data = KRUNKER_V_MAP(kv, 5);
            const KrunkerValue want[] = {N(0), B(1), end_data, N(-1), NIL, NIL, NIL};
            CHECK(msg_is(&e, 0, "end", want, 7), "END with MODE_END's table: endData.ed is flat, uid, [name, name], score, kills, deaths, formatted reward");
        }
        v10_out_free(&e);
    }

    /* ---- endData.tms: getTeamScores(true) after endGame counted the round (deob-10.0.7.js:195217, :193975-193985,
     * :195051-195053): null outside a team mode, else [team, n, teamFlags[team] || null] over teamRoundWins once a round
     * was won, else over teamScores */
    {
        uint8_t mend[16];
        memset(mend, 0, sizeof mend);
        put_i32(mend, 0, 1);  /* mode 1, Team Deathmatch */
        put_i32(mend, 4, 2);  /* team 2 won */
        put_i32(mend, 8, 30); /* team_scores */
        put_i32(mend, 12, 45);
        V10Out t;
        v10_out_init(&t);
        KrunkerValue got = v10_end_team_scores(&t, mend, 16, 0, NULL, NULL);
        CHECK(got.type == KRUNKER_NIL, "tms outside a team mode is null");
        got = v10_end_team_scores(&t, mend, 16, 1, NULL, NULL);
        KrunkerValue want = ARR(ARR(N(2), N(1), NIL));
        CHECK(vequal(&got, &want), "a won round of a first match: teamRoundWins {2: 1}, not the team scores");
        put_i32(mend, 4, -1); /* a draw: getWinTeam 0 counts no round */
        got = v10_end_team_scores(&t, mend, 16, 1, NULL, NULL);
        want = ARR(ARR(N(1), N(30), NIL), ARR(N(2), N(45), NIL));
        CHECK(vequal(&got, &want), "a draw with no round won yet: the team scores");
        const int32_t prior[6] = {0, 1, 2, 0, 0, 0};
        got = v10_end_team_scores(&t, mend, 16, 1, prior, NULL);
        want = ARR(ARR(N(1), N(1), NIL), ARR(N(2), N(2), NIL));
        CHECK(vequal(&got, &want), "a draw after won rounds: the round wins as they were");
        put_i32(mend, 4, 1);
        got = v10_end_team_scores(&t, mend, 16, 1, prior, NULL);
        want = ARR(ARR(N(1), N(2), NIL), ARR(N(2), N(2), NIL));
        CHECK(vequal(&got, &want), "team 1 wins the last round: its count goes up first (1 + 1, 2)");
        const char *const flags[2] = {"AT BASE", ""};
        got = v10_end_team_scores(&t, mend, 16, 1, NULL, flags);
        want = ARR(ARR(N(1), N(1), S("AT BASE")));
        CHECK(vequal(&got, &want), "a flag mode: teamFlags[team] rides along, \"\" is null");
        memset(mend + 4, 0, 12); /* a 0 - 0 draw */
        put_i32(mend, 4, -1);
        got = v10_end_team_scores(&t, mend, 16, 1, NULL, NULL);
        CHECK(got.type == KRUNKER_ARRAY && got.len == 0, "a 0 - 0 draw: an empty list (teamScores {}), not null");
        got = v10_end_team_scores(&t, mend, 15, 1, NULL, NULL);
        CHECK(got.type == KRUNKER_NIL, "a short MODE_END gives null");

        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        const KrunkerValue tms = ARR(ARR(N(1), N(3), NIL), ARR(N(2), N(1), NIL));
        v10_map_end_tms(&t, endp, 330, NULL, NULL, &tms);
        const KrunkerValue *end_data = t.count == 1 && t.msgs[0].argc == 7 ? &t.msgs[0].args[2] : NULL;
        CHECK(end_data && vequal(map_get_v(end_data, "tms"), &tms), "v10_map_end_tms puts the list in endData.tms");
        v10_map_end(&t, endp, 330, NULL, NULL);
        end_data = t.count == 2 && t.msgs[1].argc == 7 ? &t.msgs[1].args[2] : NULL;
        CHECK(end_data && map_get_v(end_data, "tms") && map_get_v(end_data, "tms")->type == KRUNKER_NIL,
              "v10_map_end (free-for-all) keeps tms null");
        v10_out_free(&t);
    }

    /* ---- the end table of every mode (v10_end_table): one cell per endStats column of MODE_END's mode, through statForm or
     * the shared formatters (deob-10.0.7.js:18315-18355, :195246-195264), with NET_EXT_KN_END_STATS, ZOMBIE_STATS and
     * END_REWARD for what END and MODE_END lack */
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        endp[9] = 2; /* board: {uid 3, score 125, kills 5, deaths 1}, {uid 7, score -15, kills 2, deaths 9} */
        put_i32(endp, 10, 3); put_i32(endp, 14, 125); put_i32(endp, 18, 5); put_i32(endp, 22, 1);
        put_i32(endp, 26, 7); put_i32(endp, 30, -15); put_i32(endp, 34, 2); put_i32(endp, 38, 9);
        put_i32(endp, 266, 25); put_i32(endp, 270, 0);
        V10PlayerName names[2];
        memset(names, 0, sizeof names);
        names[0].uid = 3;
        snprintf(names[0].name, sizeof names[0].name, "Ann");
        names[1].uid = 7;
        snprintf(names[1].name, sizeof names[1].name, "Bo");
        NetModeEndPacket me;
        memset(&me, 0, sizeof me);
        me.winner_team = -1;
        me.count = 2;
        me.entries[0].uid = 7; /* MODE_END is looked up by uid, its order is the END's */
        me.entries[1].uid = 3;
        me.entries[1].stats[NET_MODE_STAT_OBJECTIVE] = 44;
        me.entries[0].stats[NET_MODE_STAT_OBJECTIVE] = 6;
        uint8_t mend[sizeof me];
        NetEndStatsPacket es;
        memset(&es, 0, sizeof es);
        es.count = 2;
        es.entries[0] = (NetEndStatsEntry){3, 1234};
        es.entries[1] = (NetEndStatsEntry){7, 88};
        const V10EndSkin skins[1] = {{3, 412}};
        V10EndExtras extras = {.stats = &es, .skins = skins, .skin_n = 1};
        const KrunkerValue a = ARR(S("Ann"), S("Ann")), b = ARR(S("Bo"), S("Bo"));

        /* Hardpoint (2): sid, name, score, kills, deaths, obj, dmg, reward (:104771); a dropped skin makes the reward cell
         * [text, skin] (:195262) */
        me.mode_id = 2;
        memcpy(mend, &me, sizeof me);
        V10Out e;
        v10_out_init(&e);
        CHECK(v10_mode_end_id(mend, sizeof mend) == 2 && v10_mode_end_id(mend, sizeof mend - 1) == -1, "MODE_END's mode id, -1 for a short one");
        KrunkerValue ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        KrunkerValue want = ARR(N(3), a, N(125), N(5), N(1), N(44), N(1234), ARR(S("<span style='color:#F8C55C'>+25</span> KR"), N(412)),
                                N(7), b, N(-15), N(2), N(9), N(6), N(88), S("NONE"));
        CHECK(!e.stop && vequal(&ed, &want), "Hardpoint's end table: obj from MODE_END, dmg from END_STATS, [reward, skin]");
        extras.stats = NULL;
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        CHECK(ed.type == KRUNKER_ARRAY && ed.len == 16 && vequal(&ed.u.items[6], &KRUNKER_V_NUM(0)),
              "an older server's end (no END_STATS): dmg reads round(dmgDealt || 0) of nothing, 0");
        extras.stats = &es;

        /* Race (7): sid, name, score, time (:104848); timer is the clock text with tenths, or "DNF" (:18319-18321) */
        me.mode_id = 7;
        me.entries[1].stats[NET_MODE_STAT_TIME] = 623 + 1; /* 62.3 s */
        me.entries[0].stats[NET_MODE_STAT_TIME] = 0;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        want = ARR(N(3), a, N(125), S("01:02.3"), N(7), b, N(-15), S("DNF"));
        CHECK(vequal(&ed, &want), "Race's end table: time \"01:02.3\" and \"DNF\"");
        /* Raid (23): sid, name, score, time, dmg, reward (:105229); onEnd's timer is getTime(ms), no tenths (:105253) */
        me.mode_id = 23;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        want = ARR(N(3), a, N(125), S("01:02"), N(1234), ARR(S("<span style='color:#F8C55C'>+25</span> KR"), N(412)),
                   N(7), b, N(-15), S("DNF"), N(88), S("NONE"));
        CHECK(vequal(&ed, &want), "Raid's end table: time \"01:02\", dmg");

        /* Zombies (35): sid, name, score, zombies, downs, rounds, reward (:105896); zombies / rounds come in ZOMBIE_STATS,
         * downs is deaths (:18349-18351) */
        NetZombieStatsPacket zs;
        memset(&zs, 0, sizeof zs);
        zs.count = 2;
        zs.entries[0] = (NetZombieStatsEntry){7, 4, 2};
        zs.entries[1] = (NetZombieStatsEntry){3, 31, 6};
        extras.zombies = &zs;
        extras.skin_n = 0;
        me.mode_id = 35;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        want = ARR(N(3), a, N(125), N(31), N(1), N(6), S("<span style='color:#F8C55C'>+25</span> KR"),
                   N(7), b, N(-15), N(4), N(9), N(2), S("NONE"));
        CHECK(vequal(&ed, &want), "Zombies' end table: zombies and rounds from ZOMBIE_STATS, downs = deaths");

        /* Candy Heist (37): sid, name, candy, reward; statForm.candy = Math.floor(score / 10) (:106112-106118) */
        me.mode_id = 37;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        want = ARR(N(3), a, N(12), S("<span style='color:#F8C55C'>+25</span> KR"), N(7), b, N(-2), S("NONE"));
        CHECK(vequal(&ed, &want), "Candy Heist's end table: candy = floor(score / 10), -15 -> -2");

        /* Gun Game (10): sid, name, weapon, kills, melees, setbacks, reward (:106298) */
        me.mode_id = 10;
        me.entries[1].stats[NET_MODE_STAT_WEAPON_TIER] = 9;
        me.entries[1].stats[NET_MODE_STAT_MELEES] = 2;
        me.entries[1].stats[NET_MODE_STAT_SETBACKS] = 1;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        CHECK(ed.type == KRUNKER_ARRAY && ed.len == 14 && vequal(&ed.u.items[2], &KRUNKER_V_NUM(9)) && vequal(&ed.u.items[3], &KRUNKER_V_NUM(5)) &&
                  vequal(&ed.u.items[4], &KRUNKER_V_NUM(2)) && vequal(&ed.u.items[5], &KRUNKER_V_NUM(1)),
              "Gun Game's end table: weapon, kills, melees, setbacks");

        me.mode_id = 99;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, names, 2, &extras);
        CHECK(stop_has(&e, "MODE_END"), "a MODE_END of a mode outside the table stops");
        v10_out_free(&e);

        /* the FFA table from the END alone is the default endStats (:18314) */
        v10_out_init(&e);
        ed = v10_end_rows(&e, endp, 330, names, 2);
        want = ARR(N(3), a, N(125), N(5), N(1), S("<span style='color:#F8C55C'>+25</span> KR"), N(7), b, N(-15), N(2), N(9), S("NONE"));
        CHECK(vequal(&ed, &want), "v10_end_rows: the free-for-all table");
        v10_out_free(&e);
    }

    /* ---- endData.tms from NET_EXT_KN_END_STATS (getTeamScores(true), deob-10.0.7.js:193975-193985): every team id, the
     * teamScores keys exact (a team that scored and is back at 0 keeps its key, :193971-193974), teamFlags */
    {
        NetEndStatsPacket es;
        memset(&es, 0, sizeof es);
        es.team_scores[1] = 0;
        es.team_scores[2] = 5;
        es.team_score_keys = 1u << 1 | 1u << 2;
        V10Out t;
        v10_out_init(&t);
        KrunkerValue got = v10_end_team_scores_ext(&t, &es, 1);
        KrunkerValue want = ARR(ARR(N(1), N(0), NIL), ARR(N(2), N(5), NIL));
        CHECK(vequal(&got, &want), "a draw: teamScores keys, team 1's 0 included");
        es.team_score_keys = 1u << 2;
        got = v10_end_team_scores_ext(&t, &es, 1);
        want = ARR(ARR(N(2), N(5), NIL));
        CHECK(vequal(&got, &want), "a team with no key is left out");
        es.has_round_wins = 1;
        es.team_round_wins[3] = 1;
        es.team_round_wins[4] = 2;
        snprintf(es.team_flags[4], sizeof es.team_flags[4], "AWAY");
        got = v10_end_team_scores_ext(&t, &es, 1);
        want = ARR(ARR(N(3), N(1), NIL), ARR(N(4), N(2), S("AWAY")));
        CHECK(vequal(&got, &want), "Squad Deathmatch's teams 3 and 4 by round wins, teamFlags[4]");
        got = v10_end_team_scores_ext(&t, &es, 0);
        CHECK(got.type == KRUNKER_NIL, "outside a team mode tms is null");

        /* END argument 3: mode.teams && winner ? winner : -1 (:195273) */
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        v10_map_end_team(&t, endp, 330, NULL, NULL, &got, 2);
        v10_map_end_team(&t, endp, 330, NULL, NULL, &got, -1);
        CHECK(t.count == 2 && vequal(&t.msgs[0].args[3], &KRUNKER_V_NUM(2)) && vequal(&t.msgs[1].args[3], &KRUNKER_V_NUM(-1)),
              "END's winner team is argument 3");
        v10_out_free(&t);
    }

    // ---- a 40-player end: endData.ed has every player (deob-10.0.7.js:195244-195264, no cap); the END's board holds the
    // first 16 and NET_EXT_KN_END_ROW the rest
    {
        uint8_t endp[330];
        memset(endp, 0, sizeof endp);
        endp[0] = 1;
        endp[9] = 16;
        for (int i = 0; i < 16; i++) {
            put_i32(endp, 10 + 16 * i, 100 + i);   /* uid */
            put_i32(endp, 14 + 16 * i, 1000 - i); /* score */
        }
        NetEndRowPacket rows[24];
        memset(rows, 0, sizeof rows);
        for (int i = 0; i < 24; i++) {
            rows[i].index = 16 + i;
            rows[i].uid = 200 + i;
            rows[i].score = 500 - i;
            rows[i].kills = i;
            rows[i].deaths = 1;
            rows[i].reward = i == 23 ? 7 : 0;
            rows[i].dmg = 30 + i;
            rows[i].stats[NET_MODE_STAT_OBJECTIVE] = (int16_t)(i + 2);
        }
        NetModeEndPacket me;
        memset(&me, 0, sizeof me);
        me.winner_team = -1;
        me.count = 16;
        for (int i = 0; i < 16; i++) me.entries[i].uid = 100 + i;
        uint8_t mend[sizeof me];
        memcpy(mend, &me, sizeof me);
        V10EndExtras extras = {.rows = rows, .row_n = 24};
        V10Out e;
        v10_out_init(&e);
        KrunkerValue ed = v10_end_table(&e, endp, 330, mend, sizeof mend, NULL, 0, &extras);
        CHECK(!e.stop && ed.type == KRUNKER_ARRAY && ed.len == 40 * 6, "a 40-player FFA end table: 40 rows of 6 (%u cells)", ed.len);
        if (ed.len == 40 * 6) {
            const KrunkerValue *r16 = &ed.u.items[16 * 6], *r39 = &ed.u.items[39 * 6];
            CHECK(vequal(&ed.u.items[15 * 6], &KRUNKER_V_NUM(115)) && vequal(&r16[0], &KRUNKER_V_NUM(200)) &&
                      vequal(&r16[2], &KRUNKER_V_NUM(500)) && vequal(&r39[0], &KRUNKER_V_NUM(223)) && vequal(&r39[3], &KRUNKER_V_NUM(23)) &&
                      vequal(&r39[5], &S("<span style='color:#F8C55C'>+7</span> KR")) && vequal(&r16[5], &S("NONE")),
                  "rows 16..39 follow the board in the end order with their score, kills and reward");
        }
        /* Hardpoint's columns for a row past 16: obj and dmg from its END_ROW */
        me.mode_id = MODE_ID_POINT;
        memcpy(mend, &me, sizeof me);
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, NULL, 0, &extras);
        CHECK(ed.type == KRUNKER_ARRAY && ed.len == 40 * 8 && vequal(&ed.u.items[39 * 8 + 5], &KRUNKER_V_NUM(25)) &&
                  vequal(&ed.u.items[39 * 8 + 6], &KRUNKER_V_NUM(53)),
              "Hardpoint's row 39: obj and dmg from NET_EXT_KN_END_ROW");
        /* rows past 16 continue a full board only */
        endp[9] = 15;
        ed = v10_end_table(&e, endp, 330, mend, sizeof mend, NULL, 0, &extras);
        CHECK(ed.type == KRUNKER_ARRAY && ed.len == 15 * 8, "a board of 15 takes no END_ROW (%u cells)", ed.len);
        v10_out_free(&e);
    }

    // ---- v10.0.3 KrunkScript entities and live objects (v10_map_entity_record): the handlers' arguments (:261720-261742)
    {
        struct { uint16_t subtype; const char *json; const char *label; uint32_t argc; } cases[] = {
            {NET_EXT_ENTITY_SPAWN, "[7,1,0,{\"x\":4},\"t\",\"sim\",50]", "e+", 1},
            {NET_EXT_ENTITY_REMOVE, "[7,\"script\"]", "e-", 2},
            {NET_EXT_ENTITY_STATE, "[7,30,{\"x\":5}]", "es", 1},
            {NET_EXT_ENTITY_EVENT, "[7,\"hop\",1.5,2]", "ee", 4},
            {NET_EXT_ENTITY_ATTACH, "[2,7,{\"o\":[0,1,0],\"lk\":1,\"ctl\":0,\"soft\":0,\"nd\":0}]", "ea+", 3},
            {NET_EXT_ENTITY_DETACH, "[2,7]", "ea-", 2},
            {NET_EXT_KN_OFFICIAL_LIVE_OBJECT, "[0,{\"type\":\"asset\",\"aid\":\"46802\"}]", "lo", 1},
            {NET_EXT_KN_OFFICIAL_LIVE_SYNC, "[0,\"remove\"]", "slo", 1},
        };
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            cJSON *rec = cJSON_Parse(cases[c].json);
            V10Out eo;
            v10_out_init(&eo);
            v10_map_entity_record(&eo, cases[c].subtype, rec);
            CHECK(!eo.stop && eo.count == 1 && !strcmp(eo.msgs[0].label, cases[c].label) && eo.msgs[0].argc == cases[c].argc,
                  "entity record -> %s (%u args)", cases[c].label, cases[c].argc);
            if (!eo.stop && eo.count == 1 && cases[c].subtype == NET_EXT_ENTITY_STATE)
                CHECK(eo.msgs[0].args[0].type == KRUNKER_ARRAY && eo.msgs[0].args[0].len == 1 && eo.msgs[0].args[0].u.items[0].len == 3,
                      "es: one list of baselines");
            if (!eo.stop && eo.count == 1 && cases[c].subtype == NET_EXT_ENTITY_SPAWN)
                CHECK(eo.msgs[0].args[0].type == KRUNKER_ARRAY && eo.msgs[0].args[0].len == 7, "e+: the spawn payload");
            if (!eo.stop && eo.count == 1 && cases[c].subtype == NET_EXT_ENTITY_EVENT)
                CHECK(vequal(&eo.msgs[0].args[2], &KRUNKER_V_NUM(1.5)) && eo.msgs[0].args[1].type == KRUNKER_STR, "ee: eid, name, a, b");
            CHECK(v10_entity_subtype(cases[c].subtype), "a mapped entity subtype");
            v10_out_free(&eo);
            cJSON_Delete(rec);
        }
        cJSON *bad = cJSON_Parse("[7]");
        V10Out eo;
        v10_out_init(&eo);
        v10_map_entity_record(&eo, NET_EXT_ENTITY_EVENT, bad);
        CHECK(eo.stop != NULL, "a short entity record stops");
        v10_out_free(&eo);
        cJSON_Delete(bad);
        CHECK(!v10_entity_subtype(NET_EXT_ENTITY_SEED) && !v10_entity_subtype(NET_EXT_ENTITY_CONTROLLED), "the seed and the l tail are the bridge's");
        // the init's syncData carries entSeed when the server sent one (:220292)
        const V10Init seed_init = {3, 0, 30, 1, 3};
        const char *seed_map = "{\"name\":\"SeedMap\",\"objects\":[]}";
        for (int with = 0; with < 2; with++) {
            v10_out_init(&eo);
            v10_init_game_seed(&eo, &seed_init, (const uint8_t *)seed_map, strlen(seed_map), KRUNKER_V_NIL, KRUNKER_V_NIL, 0, with, -12345);
            const KrunkerValue *sync = eo.count == 1 && eo.msgs[0].argc > 11 ? &eo.msgs[0].args[11] : NULL;
            int found = 0;
            for (uint32_t k = 0; sync && sync->type == KRUNKER_MAP && k < sync->len; k++) {
                const KrunkerValue *key = &sync->u.items[2 * k];
                if (key->type == KRUNKER_STR && key->len == 7 && !memcmp(key->u.str, "entSeed", 7))
                    found = vequal(&sync->u.items[2 * k + 1], &KRUNKER_V_NUM(-12345)) ? 1 : -1;
            }
            CHECK(with ? found == 1 : found == 0, "init syncData.entSeed %s", with ? "present" : "absent without a seed");
            v10_out_free(&eo);
        }
    }
    printf("v10_translate_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
