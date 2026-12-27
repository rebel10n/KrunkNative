/*
 * v10_translate.h - the Krunker v10 client's packets <-> KrunkerBox native (knet TCP) packets.
 *
 * C port of net-bridge/v10Translate.ts (the spec: every mapping and its output, the same field
 * order and the same stop reasons). Pure: no sockets, no clock, no globals. The bridge
 * (v10_bridge.c) owns the sockets, the session state and the order the packets run in.
 *
 * v10 side: msgpack [label, ...args] plus the 2-byte ahNum trailer, through the official codec
 * (shared/include/krunker_proto.h: @msgpack/msgpack's dialect). Native side: shared/include/shared.h
 * NET_PACKET_* frames, [type u8][len u16 BE][payload].
 *
 * A mapping writes the v10 messages of one native packet into a V10Out. When it stops the
 * translation (the TS `stop`), o->stop is set and the messages are not to be sent.
 * Values in a V10Out live in its own arena until v10_out_free(); a message's args are copied
 * into it, so a caller may pass stack arrays.
 */
#ifndef KN_V10_TRANSLATE_H
#define KN_V10_TRANSLATE_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "krunker_proto.h"
#include "shared.h" /* NetInputPacket, NET_INPUT_* (the KN input frame) */
#include "net_ext.h" /* NetPlayerMoveValsPacket (the l sendVals), NetEndStatsPacket */
#include "zombies.h" /* NetZombieStatsPacket (the Zombies end table's zombies / rounds) */

/* ---- v10 labels (v10Translate.ts V10_OUT / V10_IN) */
#define V10_OUT_LOAD "load"
#define V10_OUT_SANDBOX_HOST "sbxh"
#define V10_OUT_ENTER_GAME "en"
#define V10_OUT_CHAT_MESSAGE "ct"
#define V10_OUT_INPUT "q"
#define V10_OUT_PING "po"

#define V10_IN_SOCKET_PING "pi"
#define V10_IN_SOCKET_PING_RESULT "pir"

#define V10_IN_IO_INIT "io-init"
#define V10_IN_INIT_LOAD "load"
#define V10_IN_GAME_INSTANCE_ID "inst-id"
#define V10_IN_INIT_GAME "init"
#define V10_IN_UPDATE_GLOBAL_VALUE "gv"
#define V10_IN_CUSTOM_VAL "cv" /* deob-10.0.3.js CUSTOM_VAL: you.custVals[key] = value (:258558) */
#define V10_IN_PLAYER_INTERACTION "inat"
#define V10_IN_UPDATE_AMMO "uamo" /* deob-10.0.3.js:111800, S3e :266652: [ammos, reserveAmmos] */
#define V10_IN_UPD_MATCH_VOTE "mv"
#define V10_IN_REMOVE_PLAYER "2" /* v10.js 97927 REMOVE_PLAYER, the handler _73270: one sid */
#define V10_IN_KILL_PLAYER "3" /* v10.js 97935 KILL_PLAYER, the handler _73275 (220335): the death UI and the respawn countdown */
#define V10_IN_ENTER_GAME "frs" /* v10.js 97956 ENTER_GAME (the server's label), the handler 222318: enterGame(arg) sends "en" */
#define V10_IN_SHOW_TRACER "9" /* v10.js 97902 SHOW_TRACER, the handler 220548 (_73392) */
#define V10_IN_SYNC_PLAYER "l" /* v10.js 220091: the owner's movement state, one argument: the 26-slot array */ /* the pickup half: updatePickup(uid, weapon, null, active, pos) (v10.js 219827) */
#define V10_IN_ADD_PLAYER_SOUND "asnd"
#define V10_IN_PLAYER_SOUND "s"  /* deob-10.0.3.js PLAYER_SOUND (:111186), the handler :257766: game.playerSound */
#define V10_IN_PLAY_SOUND "so"   /* PLAY_SOUND (:111196), the handler :257758: mode 1 is a 2D play */
#define V10_IN_STOP_SOUND "sso"  /* STOP_SOUND (:111197), the handler :257754 */
#define V10_IN_REMOVE_PLAYER_SOUND "rsnd"
#define V10_IN_UPDATE_TIMER "t"
#define V10_IN_GAME_STATE_CHANGED "gsc"
#define V10_IN_ADD_PLAYERS "0"
#define V10_IN_UPDATE_LOCKOUT_TIM "lkt"
#define V10_IN_SET_OBJECTIVE "obj"
#define V10_IN_SET_WEAPON "wep"
#define V10_IN_C_SPAWN "aai"
#define V10_IN_UPDATE_DOM_ZONE "uct"
#define V10_IN_UPDATE_PLAYERS "k"
#define V10_IN_ADD_CHAT "ch"
#define V10_IN_SYNC_ALL_AI "ai"
#define V10_IN_UPDATE_LEADERS "7"
#define V10_IN_START_GAME "start"
#define V10_IN_ENTITY_SPAWN "e+"       /* deob-10.0.3.js ENTITY_SPAWN (:111372): applySpawn(payload) (:261720) */
#define V10_IN_ENTITY_REMOVE "e-"      /* applyRemove(eid, reason) */
#define V10_IN_ENTITY_STATE "es"       /* applyBaselines([[eid, tick, state], ...]) */
#define V10_IN_ENTITY_EVENT "ee"       /* clientEventQueue.push({eid, name, a, b}) */
#define V10_IN_ENTITY_ATTACH "ea+"     /* applyAttach(sid, eid, opts, isYou) */
#define V10_IN_ENTITY_DETACH "ea-"     /* applyDetach(sid, eid) */
#define V10_IN_SYNC_NEW_OBJECTS "lo"   /* liveObjects.syncNewObjects([[id, data], ...]) (:111352) */
#define V10_IN_SYNC_LIVE_OBJECTS "slo" /* liveObjects.syncLiveObjects([[id, "remove"], ...]) */
#define V10_IN_GAME_ANNOUNCEMENT "gameAnnouncement"
#define V10_IN_UPDATE_FLAG "ufl"
#define V10_IN_UPDATE_FLAG_INFO "ufi"
#define V10_IN_TEAM_SCORE "ts"
#define V10_IN_UPDATE_LIVES "lv"
#define V10_IN_LOCK_PLAYER "lock"
#define V10_IN_UPDATE_GAME_MESSAGE "gmsg"
#define V10_IN_DESTROY_GAMEOBJECT "do"
#define V10_IN_RESPAWN_OBJ "ro"
#define V10_IN_UPDATE_GATE "gte"
#define V10_IN_UPDATE_BANK "bnk"
#define V10_IN_TELEPORT_TO_NODE "mo"
#define V10_IN_TELEPORT_FROM_NODE "mf"
#define V10_IN_NOCLIP "noc"
#define V10_IN_UNLIMITED_AMMO "unl"
#define V10_IN_FORCE_HIDE "fh"
#define V10_IN_FROZEN "frz"
#define V10_IN_FAILED_TO_ENTER "fe"
#define V10_IN_SYNC_FAILED "f" /* triggers client input_encoder_forget() so next "q" sets resync=1 */
#define V10_IN_CHANGE_HEALTH "h" /* deob-10.0.3.js CHANGE_HEALTH (:221040): [health, sid|null, srcX, srcZ, noHitMarker, resetMax] */
#define V10_IN_SHOW_PROJECTILE "pr" /* krunker_link.c:2467 SHOW_PROJECTILE: [x, y, z, yaw, pitch, index, sid, isStored, customProj, owner] */
#define V10_IN_END_PROJECTILE "pre" /* krunker_link.c:2529 END_PROJECTILE: [sid|ownShotCnt, isOwn, x, y, z, impact] */
#define V10_IN_HIT_MARKER "4"
#define V10_IN_GET_SCORE "5"
#define V10_IN_KILL_MEDALS "6"
#define V10_IN_ASSIST "10"
#define V10_IN_EXPLOSION "ex"
#define V10_IN_ERROR "error"
#define V10_IN_UPDATE_TEAM "tm"
#define V10_IN_ACTION_FEED "ac"
#define V10_IN_LOCK_MOVE "lm"
#define V10_IN_UNLOCK_MOVE "ulm"
#define V10_IN_ADD_MEDAL "am"
#define V10_IN_REFILL_KNIFE "rfl"
#define V10_IN_KILL_STREAK_M "kst"
#define V10_IN_CHECKPOINT "chp"
#define V10_IN_JUMP_SCARE "scr"
#define V10_IN_GUI_TOGGLE "tgui"
#define V10_IN_CHANGE_AMBIENT "camb"
#define V10_IN_CONFIRM_INTERACT "cnfm"
#define V10_IN_CHANGE_POSITION "chgp"
#define V10_IN_UPDATE_ZONE "zn"
#define V10_IN_SERV_ANIM "ana"
#define V10_IN_UPDATE_OBJECTIVE "uobj"
#define V10_IN_DOM_CAPTURE "cct"
#define V10_IN_UPDATE_ROUNDS "rds"
#define V10_IN_TEXT_POPUP "tx"
#define V10_IN_POWERUP "pwup"
#define V10_IN_ZOMBIE_WAVE "upz"
#define V10_IN_SHARING "sic"
#define V10_IN_AI_REMOVE "rai"
#define V10_IN_EFFECT "pk"
#define V10_IN_STREAK "st"
#define V10_IN_NUKE "n"
#define V10_IN_JUGGERNAUT "jg"
#define V10_IN_AIRDROP_REMOVE "rad"
#define V10_IN_AIRDROP_CLAIM "krp"
#define V10_IN_WEAPON_STREAK "wstk"
#define V10_IN_SCRIPT_MSG "sd"
#define V10_IN_SCRIPT_LOG "ksL"
#define V10_IN_SPRAY "sp"
#define V10_IN_PLAYER_POSE "pz"         /* deob-10.0.3.js PLAYER_POSE [sid, pose || 0] */
#define V10_IN_PLAYER_LOCKS "plk"       /* deob-10.0.3.js PLAYER_LOCKS [disableShooting, disableMelee] */
#define V10_IN_SPEED_BOOST "spb"        /* deob-10.0.3.js SET_SPEED_BOOST [speedBoost, silent] */
#define V10_IN_PLAYER_ANIM "c"          /* deob-10.0.3.js PLAYER_ANIM [sid, clipIndex, reps] */
#define V10_IN_UPDATE_ASSET_ID "uai"    /* deob-10.0.3.js UPDATE_ASSET_ID [sid, assetTxt] */
#define V10_IN_INTER_PROG "p"           /* deob-10.0.3.js INTER_PROG [prog] */
#define V10_IN_INTER_M_PROG "mp"        /* deob-10.0.3.js INTER_M_PROG [prog] */
#define V10_IN_UPDATE_NAMES "00"        /* deob-10.0.3.js UPDATE_NAMES [[id, name, alias], keepOpen] */
#define V10_IN_UNBOX_MESSAGE "unb"      /* deob-10.0.3.js UNBOX_MESSAGE [name, item, kr] */
#define V10_IN_UNBOX_MESSAGE_S "unbS"   /* deob-10.0.3.js UNBOX_MESSSAGE_S [playerId, skinIndex] */
#define V10_IN_LOTTERY_PRIZE "lotWin"   /* deob-10.0.3.js LOTTERY_PRIZE_WON [0, 0, prize, playerId] */
#define V10_IN_SPIN_WHEEL "spinW"       /* deob-10.0.3.js SPIN_WHEEL_RESPONSE [socketId, uid, err, rand, skin, funds] */
#define V10_IN_CHARGE_REQ "chreq"       /* deob-10.0.3.js CHARGE_CONSENT_REQUEST [id, amount, modal] */
#define V10_IN_LATEST_MMR "lrmr"        /* deob-10.0.3.js LATEST_RANKED_MMR_CHANGE [mmrChange, latestRank] */
#define V10_IN_WARS_CLAN "warsClan"     /* deob-10.0.3.js WARS_CLAN [clan_id, clan_name, clan_logo, banner_color] */
#define V10_IN_VOTE_KICK "vk"           /* deob-10.0.3.js VOTE_KICK [alias, votes, needed, isNew, voter] */
#define V10_IN_KPD_RESPONSE "kpd"       /* deob-10.0.3.js KPD_RESPONSE [code, message, data] */
#define V10_IN_KPD_RESET "kpdf"         /* deob-10.0.3.js KPD_RESET [] */
#define V10_IN_MARK_POSITION "mpos"     /* deob-10.0.3.js MARK_POSITION [key, {x, y, z}] */
#define V10_IN_VOTE_FORFEIT "vf"        /* deob-10.0.3.js VOTE_FORFEIT [voter, votes, needed, isNew, initiator, updateOnly] */
#define V10_IN_UPDATE_PROP "up"         /* deob-10.0.3.js UPDATE_PROP [sid, propID, skip, propSwitches] */
#define V10_IN_UPDATE_PROP_ROT "prpR"   /* deob-10.0.3.js UPDATE_PROP_ROT [sid, propRot, propRotSaved, reset] */
#define V10_IN_STALKER_PICKED "stlkpd"  /* deob-10.0.3.js STALKER_PICKED [] */
#define V10_IN_TRADE_RESPONSE "trd"     /* deob-10.0.3.js TRADE_RESPONSE [msg, sid, type] */
#define V10_IN_TRADE_ITEM "utrd"        /* deob-10.0.3.js UPDATE_TRADE_RESPONSE [ownerId, add, skin, copyId] */
#define V10_IN_TRADE_CURRENCY "utrdc"   /* deob-10.0.3.js UPDATE_TRADE_CURRENCY_RESPONSE [ownerId, action, currency, amount] */
#define V10_IN_TRADE_CHAT "tch"         /* deob-10.0.3.js ADD_TRADE_CHAT [name, msg, type, color] */
#define V10_IN_CAPTCHA "cpt"            /* deob-10.0.3.js CAPTCHA [challenge] */
#define V10_IN_CAPTCHA_ANSWER "cptR"    /* deob-10.0.3.js CAPTCHA_ANSWER [] */
#define V10_IN_OBJECT_MOVED "objmv"     /* deob-10.0.3.js OBJECT_MOVED [uid, x, y, z] */

/* ---- sizes (the TS constants; the layouts are checked against shared.h in the tests) */
#define V10_ENT_SIZE 101        /* ENT_V9_SIZE: NetEntPacket with the v7 cosmetics and show_badges */
#define V10_SKIN_COPY_IDS_SIZE (NET_EXT_HEADER_SIZE + 128) /* EXT NET_EXT_KN_SKIN_COPY_IDS: subtype + NetSkinCopyIdsPacket */
#define V10_CHAT_TEXT_SIZE 288  /* NET_CHAT_TEXT_SIZE */
#define V10_ADD_RECORD_FIELDS 53
#define V10_INIT_ARGS 20
#define V10_STATE_FIELDS 13
#define V10_SKIN_COLORS_N 5

/* HELLO payload: protocol 1.4.4 and the Krunker v10 ruleset bit (the TS HELLO_PAYLOAD). */
#define V10_HELLO_PAYLOAD_SIZE 4
void v10_hello_payload(uint8_t out[V10_HELLO_PAYLOAD_SIZE]);

/* ---- messages of one native packet */

typedef struct V10Msg {
    const char *label;
    KrunkerValue *args; /* owned by the V10Out's arena */
    uint32_t argc;
} V10Msg;

typedef struct V10Block V10Block;

typedef struct V10Out {
    V10Block *blocks;   /* arena for values, strings and arrays (freed by v10_out_free) */
    V10Msg *msgs;
    size_t count, cap;
    const char *stop;   /* NULL: translated; else why the packet stops the translation (TS mapped.stop) */
    int oom;            /* an allocation failed: the caller treats it as a stop */
} V10Out;

void v10_out_init(V10Out *o);
void v10_out_free(V10Out *o);
/* Append a message; its args are copied. 0 ok, -1 out of memory (o->oom set). */
int v10_push(V10Out *o, const char *label, const KrunkerValue *args, uint32_t argc);
/* Arena storage (zeroed); NULL on out of memory. */
void *v10_arena(V10Out *o, size_t n);
/* Arena copies: an array of values, a map (string keys) and a text (UTF-8 sanitised). */
KrunkerValue v10_arr(V10Out *o, const KrunkerValue *items, uint32_t n);
KrunkerValue v10_obj(V10Out *o, const char *const *keys, const KrunkerValue *vals, uint32_t n);
KrunkerValue v10_text(V10Out *o, const uint8_t *s, size_t n);

/* JavaScript truthiness of a decoded value (NULL: undefined). */
int v10_truthy(const KrunkerValue *v);

/* ---- client -> bridge (v10 labels) */

/* The KN ENT (V9) for an "en" array (v10Translate encodeEnter). 0 when `en` is not the v10 shape. A loadout slot sent
 * as v10.0.7's "<copyId>#<index>" (an owned copy, deob-10.0.7.js:215052) gives the ENT its index. */
int v10_encode_enter(const KrunkerValue *en, uint8_t out[V10_ENT_SIZE]);
/* The EXT payload (subtype NET_EXT_KN_SKIN_COPY_IDS, then NetSkinCopyIdsPacket) that goes right before that ENT: the
 * copy each "<copyId>#<index>" slot of `en` names, as a native client sends it (client_send_skin_copies). Every slot
 * holds the store index the ENT gets (-1 none) and the copy id, 0 for a plain index. 0 when `en` is not the v10 shape. */
int v10_encode_skin_copy_ids(const KrunkerValue *en, uint8_t out[V10_SKIN_COPY_IDS_SIZE]);
/* The KN CHAT_SEND text for a "ct" text (encodeChat): bytes written to out (NUL-terminated), 0 when
 * the text is not a string or is blank (out needs V10_CHAT_TEXT_SIZE bytes). */
size_t v10_encode_chat(const KrunkerValue *text, uint8_t out[V10_CHAT_TEXT_SIZE]);

/* ---- native -> v10: the map, the config and the network data (before the INIT) */

typedef struct V10MapInfo {
    int32_t map_index;
    uint32_t hash;
    uint32_t size;
    char name[100]; /* UTF-8, sanitised: up to 32 bytes raw */
} V10MapInfo;
int v10_parse_map_info(const uint8_t *p, size_t n, V10MapInfo *out);
/* MAP_REQUEST payload: the map hash (encodeMapRequest). */
void v10_encode_map_request(uint32_t hash, uint8_t out[4]);
/* MAP_DATA: hash, offset, data (the chunk's bytes inside p). 0 when malformed. */
int v10_parse_map_data(const uint8_t *p, size_t n, uint32_t *hash, uint32_t *offset, const uint8_t **data, size_t *dlen);
/* GAME_CONFIG chunk: total, offset, data. 0 when malformed. */
int v10_parse_game_config_chunk(const uint8_t *p, size_t n, uint32_t *total, uint32_t *offset, const uint8_t **data, size_t *dlen);

typedef struct V10Network {
    uint16_t snf, tf, sf;
} V10Network;
int v10_parse_network_data(const uint8_t *p, size_t n, V10Network *out);

/* GLOBAL_VALUE (NetValuePacket): reset flag, key (NUL-terminated copy, at most 71 bytes), value. */
typedef struct V10GlobalValue {
    int reset;
    char key[220]; /* UTF-8, sanitised: up to 71 bytes raw */
    double value;
} V10GlobalValue;
int v10_parse_global_value(const uint8_t *p, size_t n, V10GlobalValue *out);

/* The sound packets carry a 64-byte name since protocol patch 7 (shared.h NET_PROTOCOL_PATCH_SOUND_V2), a 24-byte one
 * before: the bridge announces this build's patch and reads both (an older server sends 24). */
#define V10_SOUND_NAME_MAX (3 * 64 + 1) /* UTF-8, sanitised */
typedef struct V10PlayerSound {
    int32_t uid;
    int add, force, loop;
    double volume, rate;
    char name[V10_SOUND_NAME_MAX];
} V10PlayerSound;
int v10_parse_player_sound(const uint8_t *p, size_t n, V10PlayerSound *out); /* 39 or 79 bytes */

/* SOUND (NetSoundPacket, 48 / 88 bytes): game.playSound's "s" / "so" (see v10_map_sound). */
typedef struct V10Sound {
    char name[V10_SOUND_NAME_MAX];
    int32_t uid; /* a player (playerSound sid), -1 at the position, -2 a 2D sound */
    double position[3];
    double volume, rate;
} V10Sound;
int v10_parse_sound(const uint8_t *p, size_t n, V10Sound *out);
/* STOP_SOUND (NetStopSoundPacket, 25 / 65 bytes): the trigger's "sso" name (an asset's id digits) and isAsset. */
typedef struct V10StopSound {
    char name[V10_SOUND_NAME_MAX];
    int asset;
} V10StopSound;
int v10_parse_stop_sound(const uint8_t *p, size_t n, V10StopSound *out);
/* SOUND as v10's server sends it (game.playSound, deob-10.0.3.js:216760-216770, sent as networkSounds.indexOf(name)):
 * uid >= 0 "s" [sound, sid, x, y, z, vol, rate, null, null, false, isAsset] (played at that player), uid -1 the same
 * with forcePos true (at x y z), uid -2 "so" [sound, vol, 1, 0, 0, 0, rate, null, null, isAsset] (2D). The sound is
 * its config.networkSounds id (shared/include/network_sounds.h) when the list has the name, a user asset's id with
 * isAsset for "asset:<id>", else the name (an emitterSounds name: the client plays a string as it is, :257767). */
void v10_map_sound(V10Out *o, const uint8_t *p, size_t n);
/* STOP_SOUND: "sso" [sound, isAsset], the sound as v10_map_sound picks it (an asset's id as a number). */
void v10_map_stop_sound(V10Out *o, const uint8_t *p, size_t n);

typedef struct V10Timer {
    int32_t seconds;
    int end;
} V10Timer;
int v10_parse_timer(const uint8_t *p, size_t n, V10Timer *out);

/* INIT (NetInitPacket): the 17 bytes before the ruleset, and the ruleset (0 when absent). */
typedef struct V10Init {
    int32_t map_index, mode_index;
    uint16_t tick_rate;
    int32_t client_id;
    uint8_t ruleset;
} V10Init;
int v10_parse_init(const uint8_t *p, size_t n, V10Init *out);

/* The Krunker mapIndex of a native map JSON when it is an official map, -1 for a community map. The
 * native server numbers its own list (HQ is 26 there, 34 on Krunker's list), and 25 community maps share
 * an official name, so a map is official when its name and object count are those of one entry of
 * shared/include/krunker_maps.h. */
int v10_official_map_index(const uint8_t *map, size_t map_len);

/* The INIT_GAME message (v10 server's 20 arguments, buildInitArgs). `config` and `network` are
 * values from the caller's V10Out (v10_config_value / v10_network_value). An official map's INIT carries its
 * Krunker mapIndex and no custom map (arg 9 nil): the client loads it by index from its catalogue (GET
 * /maps/<index>). A community map's INIT carries the map JSON inline in arg 9 and the native index. */
void v10_init_game(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len,
                   KrunkerValue config, KrunkerValue network, int ranked);
/* The same with the entities' match seed in the init's sync data (syncData.entSeed, deob-10.0.3.js:220292: the client's
 * entities.setup(sharedScript, entSeed), :256976-256979) when has_seed. */
void v10_init_game_seed(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len, KrunkerValue config,
                        KrunkerValue network, int ranked, int has_seed, double seed);
/* Full INIT_GAME builder allowing custom/sandbox host_id (arg 5) and is_official flag (arg 13). */
void v10_init_game_ex(V10Out *o, const V10Init *init, const uint8_t *map, size_t map_len, KrunkerValue config,
                      KrunkerValue network, int ranked, int has_seed, double seed, const char *host_id,
                      int is_official);
/* The networkData object of the init (snf, tf, sf). */
KrunkerValue v10_network_value(V10Out *o, const V10Network *net);

/* The config of a GAME_CONFIG JSON text (buildConfig): the parsed root, NULL when the text is not
 * JSON or is the null value (TS: msg.settings throws). Free with cJSON_Delete. */
cJSON *v10_config_parse(const uint8_t *text, size_t len);
/* The config object: the root's settings (an object or an array, as the spread takes them), then
 * the classes array when the root has one (buildConfig). */
KrunkerValue v10_config_value(V10Out *o, const cJSON *root);

/* A chunk assembly (ChunkAssembly): the chunks of one text, in order. */
typedef struct V10Chunks {
    uint8_t *buf;
    size_t total, end;
} V10Chunks;
int v10_chunks_init(V10Chunks *c, size_t total); /* 0 ok, -1 too large or out of memory */
void v10_chunks_free(V10Chunks *c);
int v10_chunks_add(V10Chunks *c, uint32_t offset, const uint8_t *data, size_t n); /* 1 ok, 0 refused */
int v10_chunks_complete(const V10Chunks *c);

/* ---- MODE_STATE, OBJECT_STATE, GAME_ANNOUNCEMENT */

void v10_map_mode_state(V10Out *o, const uint8_t *p, size_t n);
void v10_map_object_state(V10Out *o, const uint8_t *p, size_t n);
/* MATCH_VOTE_STATE (NetMatchVoteStatePacket, 170 bytes): the match cards' votes as "mv" [vo, mts]. */
void v10_map_match_vote(V10Out *o, const uint8_t *p, size_t n, const char *socket_id);
/* NET_PACKET_END (16, 330 bytes): result int8 @0, next_round int32 @1, winner int32 @5, board (257 bytes) @9, rewards[16] @266.
 * As v10 "end" [endType, didWin, endData, winnerTeam, endIndex, reward, tmpBPData] (v7 game.js 4699). endData has an
 * empty vo and mts: the client picks the next map from mts when it is not empty, and the join must not depend on it. */
/* NET_PACKET_END_MEDALS (243, NetEndMedalsPacket: uint8 count, then {uint8 index, uint16 count} x count, the index
 * into overlay.medalsList): the player's medals before its END. v10_parse_end_medals checks the size and the indexes (0: malformed). */
int v10_parse_end_medals(const uint8_t *p, size_t n, NetEndMedalsPacket *out);
/* END with the player's medals (NULL: none). endData.mdls is a flat [name, count, name, count, ...] in overlay.medalsList
 * order: the end screen reads it in pairs (v10.js 219, the mdls loop). */
/* The name a uid's SPAWN gave (the end table's name cell). */
typedef struct {
    int32_t uid;
    char name[100];
} V10PlayerName;
/* The end table (endData.ed) of a free-for-all round from its END (NetEndPacket: board rows and rewards), flat as endGame
 * pushes it (deob-10.0.7.js:195246-195264): per board entry the default endStats columns (sid, name, score, kills, deaths,
 * reward, :18314) as uid, [name, name], score, kills, deaths and the formatted reward ("<span style='color:#F8C55C'>+N</span>
 * KR", "NONE" for 0, :18316-18318). names: the SPAWN names (an unknown uid gets ""). */
KrunkerValue v10_end_rows(V10Out *o, const uint8_t *p, size_t n, const V10PlayerName *names, size_t name_n);
/* NET 51 MODE_END (NetModeEndPacket): 1 when it is a free-for-all's, 0 another mode's, -1 malformed. */
int v10_mode_end_is_ffa(const uint8_t *p, size_t n);
/* MODE_END's mode id, -1 when the packet is not NetModeEndPacket's size or the mode table lacks the id. */
int v10_mode_end_id(const uint8_t *p, size_t n);
/* A skin endGame dropped for a player (NET_EXT_KN_END_REWARD): its reward cell is [reward text, skin]. */
typedef struct V10EndSkin {
    int32_t uid, skin;
} V10EndSkin;
/* What the server sends with an end besides END and MODE_END, each NULL / 0 when it did not come. */
typedef struct V10EndExtras {
    const NetEndStatsPacket *stats;      /* NET_EXT_KN_END_STATS, right before MODE_END: dmg, team scores and keys */
    const NetZombieStatsPacket *zombies; /* NET_PACKET_ZOMBIE_STATS (Zombies' onPreEnd, before the ENDs): zombies, rounds */
    const V10EndSkin *skins;
    size_t skin_n;
    const NetEndRowPacket *rows; /* NET_EXT_KN_END_ROW: rows 16 .. of the end order, in that order */
    size_t row_n;
} V10EndExtras;
/* endData.ed of any mode: every player in the end order (v10 has no cap, deob-10.0.7.js:195244-195264): the END's board
 * (16 at most), then the END_ROWs, one cell per endStats column of MODE_END's mode (mode_columns.h), each as statForm or the
 * shared formatters give it (:18315-18355). mode_end NULL: a free-for-all's table from the END alone. Stops (NIL) for a
 * malformed MODE_END or a column it does not map. */
KrunkerValue v10_end_table(V10Out *o, const uint8_t *p, size_t n, const uint8_t *mode_end, size_t mode_end_n,
                           const V10PlayerName *names, size_t name_n, const V10EndExtras *extras);
/* END with the player's medals (NULL: none) and the end table (NULL: an empty ed, the table comes with a MODE_END).
 * endData.tms is null (getTeamScores outside a team mode) and the winner team -1. */
void v10_map_end(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed);
/* The same with endData.tms given (NULL: null), for a team mode's end (v10_end_team_scores). */
void v10_map_end_tms(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed,
                     const KrunkerValue *tms);
/* The same with END's winner team (argument 3, MODE_END's winner_team; -1 none). */
void v10_map_end_team(V10Out *o, const uint8_t *p, size_t n, const NetEndMedalsPacket *medals, const KrunkerValue *ed,
                      const KrunkerValue *tms, int32_t winner_team);
/* endData.tms from NET_EXT_KN_END_STATS: exact keys, every team (0..5) and teamFlags. teams: the mode's `teams` (0: null). */
KrunkerValue v10_end_team_scores_ext(V10Out *o, const NetEndStatsPacket *stats, int teams);
/* endData.tms of the round's MODE_END (NetModeEndPacket: mode_id, winner_team, team_scores[2] @8): getTeamScores(true)
 * after endGame counted the round's winner. teams: the mode's `teams`. round_wins: teamRoundWins before this end by team
 * id (MODE_TEAMS entries, the last rds / MODE_SYNC_V7 numbers), NULL while it is null. flags: teamFlags[1] and [2] (the
 * "ufi" texts), NULL or "" none. NIL for a malformed MODE_END. */
KrunkerValue v10_end_team_scores(V10Out *o, const uint8_t *mode_end, size_t n, int teams, const int32_t *round_wins,
                                 const char *const *flags);
/* NET 9 CHAT (NetChatPacket, 325 bytes): a v3 chat line as "ch" (mapChat). */
void v10_map_chat(V10Out *o, const uint8_t *p, size_t n);
/* ---- INPUT (q): the official client's input window -> NET_PACKET_INPUT_BATCH (111). Mirrors decodeInputBatch and
 * encodeInputBatch in v10Translate.ts (the fields, the deltas, the resync; the NetInputPacket of shared.h). */
typedef struct V10Input {
    double *angles;     /* the last window's angles: pitch, yaw of the first frame, then each frame's delta */
    size_t angle_count, angle_cap;
    double vals[15];    /* fields 4..14 as the window last set them (index = field) */
} V10Input;
void v10_input_init(V10Input *in);
void v10_input_free(V10Input *in);
/* The frames of one q (args: resync, firstIsn, dts, dtLen, angles?, changes?, syncTimes?): a malloc'd array of
 * *count frames (free it), NULL when the q is malformed. */
NetInputPacket *v10_decode_input(V10Input *in, const KrunkerValue *args, uint32_t argc, size_t *count);
/* The NET_PACKET_INPUT_BATCH payload of n frames (n <= NET_INPUT_BATCH_MAX): count, then the frames. Returns its length. */
size_t v10_encode_input_batch(const NetInputPacket *frames, size_t n, uint8_t *out);

/* EXT 0x8120 (NetServerLinePacket, 324 bytes): a join or leave line about a player, formatted as a server line (mapServerLine). */
void v10_map_server_line(V10Out *o, const uint8_t *body, size_t n);
/* A player's last position and height: the origin of its shots (mapShot). */
typedef struct V10Shooter {
    int32_t uid;
    double x, y, z, height;
} V10Shooter;

/* EXT 0x0200..0x0208 player state extensions (net_ext.h) */
void v10_map_player_pose(V10Out *o, const uint8_t *body, size_t n);
void v10_map_player_locks(V10Out *o, const uint8_t *body, size_t n);
void v10_map_speed_boost(V10Out *o, const uint8_t *body, size_t n);
void v10_map_player_anim(V10Out *o, const uint8_t *body, size_t n);
void v10_map_player_asset_id(V10Out *o, const uint8_t *body, size_t n);
void v10_map_inter_prog(V10Out *o, const uint8_t *body, size_t n);

/* EXT sweep two: remaining S->C extensions (net_ext.h, live_trade.h) */
void v10_map_player_name(V10Out *o, const uint8_t *body, size_t n, int32_t self_uid, const char *socket_id);
void v10_map_unbox_message(V10Out *o, const uint8_t *body, size_t n);
void v10_map_lottery_prize(V10Out *o, const uint8_t *body, size_t n);
void v10_map_spin_wheel(V10Out *o, const uint8_t *body, size_t n, const char *socket_id);
void v10_map_charge_consent_request(V10Out *o, const uint8_t *body, size_t n);
void v10_map_latest_ranked_mmr(V10Out *o, const uint8_t *body, size_t n);
void v10_map_wars_clan(V10Out *o, const uint8_t *body, size_t n);
void v10_map_vote_kick_state(V10Out *o, const uint8_t *body, size_t n);
void v10_map_kpd_response(V10Out *o, const uint8_t *body, size_t n);
void v10_map_mark_position(V10Out *o, const uint8_t *body, size_t n);
void v10_map_vote_forfeit(V10Out *o, const uint8_t *body, size_t n);
void v10_map_prop_update(V10Out *o, const uint8_t *body, size_t n);
void v10_map_prop_rotation(V10Out *o, const uint8_t *body, size_t n);
void v10_map_trade_response(V10Out *o, const uint8_t *body, size_t n);
void v10_map_trade_item(V10Out *o, const uint8_t *body, size_t n);
void v10_map_trade_currency_state(V10Out *o, const uint8_t *body, size_t n);
void v10_map_trade_chat_line(V10Out *o, const uint8_t *body, size_t n);
void v10_map_captcha(V10Out *o, const uint8_t *body, size_t n);
void v10_map_official_countdown(V10Out *o, const uint8_t *body, size_t n);
void v10_map_object_moved(V10Out *o, const uint8_t *body, size_t n);
/* LEAVE (NetLeavePacket, 4 bytes): another player disconnected, the "2" (mapLeave, v10Translate.ts). */
void v10_map_leave(V10Out *o, const uint8_t *p, size_t n);
/* HEALTH (NetHealthPacket, 17 bytes): a player's health update as v10 "h" [health, sid|null, srcX, srcZ, noHitMarker, resetMax]. */
void v10_map_health(V10Out *o, const uint8_t *p, size_t n, int32_t self_uid);
/* KILL (NetKillPacket, 35 bytes): a kill event as v10 "3" [victimSid, victimDeaths, killerSid, [], killInfo, hideFeed]. */
void v10_map_kill(V10Out *o, const uint8_t *p, size_t n);
/* PROJECTILE (NetProjectilePacket, 46 bytes): a projectile launch as v10 "pr" [x, y, z, yaw, pitch, index, sid, isStored, customProj, owner]. */
void v10_map_projectile(V10Out *o, const uint8_t *p, size_t n);
/* PROJECTILE_END (NetProjectileEndPacket, 17 bytes): a projectile end as v10 "pre" [sid|ownShotCnt, isOwn, x, y, z, impact]. */
void v10_map_projectile_end(V10Out *o, const uint8_t *p, size_t n);
/* Full native S->C packet sweep translators (shared/include/shared.h, ai.h, zombies.h, social_v7.h, ks_net.h) */
void v10_map_hit(V10Out *o, const uint8_t *p, size_t n);
void v10_map_score(V10Out *o, const uint8_t *p, size_t n);
void v10_map_explosion(V10Out *o, const uint8_t *p, size_t n);
void v10_map_error(V10Out *o, const uint8_t *p, size_t n);
void v10_map_game_message(V10Out *o, const uint8_t *p, size_t n);
void v10_map_team(V10Out *o, const uint8_t *p, size_t n);
void v10_map_team_score(V10Out *o, const uint8_t *p, size_t n);
void v10_map_objective(V10Out *o, const uint8_t *p, size_t n);
void v10_map_lives(V10Out *o, const uint8_t *p, size_t n);
void v10_map_action(V10Out *o, const uint8_t *p, size_t n);
void v10_map_lock(V10Out *o, const uint8_t *p, size_t n);
void v10_map_medal(V10Out *o, const uint8_t *p, size_t n);
void v10_map_kill_medals(V10Out *o, const uint8_t *p, size_t n);
void v10_map_kill_streak(V10Out *o, const uint8_t *p, size_t n);
void v10_map_checkpoint(V10Out *o, const uint8_t *p, size_t n);
void v10_map_jump_scare(V10Out *o, const uint8_t *p, size_t n);
void v10_map_popup(V10Out *o, const uint8_t *p, size_t n);
void v10_map_gui_toggle(V10Out *o, const uint8_t *p, size_t n);
void v10_map_ambient_change(V10Out *o, const uint8_t *p, size_t n);
void v10_map_confirm_interact(V10Out *o, const uint8_t *p, size_t n);
void v10_map_change_position(V10Out *o, const uint8_t *p, size_t n);
void v10_map_zone(V10Out *o, const uint8_t *p, size_t n);
void v10_map_object_anim(V10Out *o, const uint8_t *p, size_t n);
void v10_map_objective_v7(V10Out *o, const uint8_t *p, size_t n);
void v10_map_objective_occupancy(V10Out *o, const uint8_t *p, size_t n);
void v10_map_dom_capture(V10Out *o, const uint8_t *p, size_t n);
void v10_map_rounds(V10Out *o, const uint8_t *p, size_t n);
void v10_map_lockout(V10Out *o, const uint8_t *p, size_t n);
void v10_map_text_popup(V10Out *o, const uint8_t *p, size_t n);
void v10_map_powerup(V10Out *o, const uint8_t *p, size_t n);
void v10_map_zombie_wave(V10Out *o, const uint8_t *p, size_t n);
void v10_map_sharing(V10Out *o, const uint8_t *p, size_t n);
void v10_map_ai_remove(V10Out *o, const uint8_t *p, size_t n);
void v10_map_ai_anim(V10Out *o, const uint8_t *p, size_t n);
void v10_map_effect(V10Out *o, const uint8_t *p, size_t n);
void v10_map_streak(V10Out *o, const uint8_t *p, size_t n);
void v10_map_nuke(V10Out *o, const uint8_t *p, size_t n);
void v10_map_juggernaut(V10Out *o, const uint8_t *p, size_t n);
void v10_map_airdrop_remove(V10Out *o, const uint8_t *p, size_t n);
void v10_map_airdrop_claim(V10Out *o, const uint8_t *p, size_t n);
void v10_map_weapon_streak(V10Out *o, const uint8_t *p, size_t n);
void v10_map_script_msg_body(V10Out *o, const uint8_t *body, size_t len);
void v10_map_script_log(V10Out *o, const uint8_t *p, size_t n);
void v10_map_script_chat(V10Out *o, const uint8_t *p, size_t n);
void v10_map_spray_v7(V10Out *o, const uint8_t *p, size_t n);
/* A joiner waiting to spawn (our own SPAWN, not active): KILL_PLAYER [uid, 0, 0, [], nil, false], the death that
 * starts the respawn countdown (see mapDeathCountdown in net-bridge/v10Translate.ts). */
void v10_map_death_countdown(V10Out *o, int32_t uid);
/* The server's ENTER_GAME to a joiner waiting to spawn, right after the countdown starts: frs [true] (mapEnterGame). */
void v10_map_enter_game(V10Out *o);
/* SHOT (NetShotPacket, 31 bytes): one hitscan ray of another player's shot as the tracer "9" (mapShot, v10Translate.ts).
 * shooter: that player's last state or spawn, NULL when the bridge has none (the origin is then the hit point at height 0). */
void v10_map_shot(V10Out *o, const uint8_t *p, size_t n, const V10Shooter *shooter);
/* RECON (NetReconPacket, 89 bytes): the owner's movement state as the "l" sync array (mapRecon in v10Translate.ts). */
void v10_map_recon(V10Out *o, const uint8_t *p, size_t n);
/* The same with SYNC_PLAYER's controlled entity [eid, tick, state] (NET_EXT_ENTITY_CONTROLLED right before the RECON) as
 * the array's last element, at 26 (no movement-scheme sendVals: v10_map_recon_full below; deob-10.0.3.js:222404-222405,
 * the client reads it at 26 + sendVals, :258296). NULL: the plain 26 slots. */
void v10_map_recon_controlled(V10Out *o, const uint8_t *p, size_t n, const cJSON *controlled);
/* The whole v10.0.3 tail (:222397-222405): after the 26 slots the movement scheme's sendVals (NET_EXT_PLAYER_MOVE_VALS of the
 * same ack: SRM's onGroundFrames, onWallFrames, wishDash, dashTimer, walldashTimer and tmpVel {x, y, z}; Vehicle's
 * forwardV, reverseV, angVel), then the controlled entity or 0. vals NULL and controlled NULL: the plain 26 slots. */
void v10_map_recon_full(V10Out *o, const uint8_t *p, size_t n, const NetPlayerMoveValsPacket *vals, const cJSON *controlled);
/* Same as v10_map_recon_full, placing ping_ms (from NET_PACKET_PING_RESULT) into slot 1 of "l" (syncState[1]). */
void v10_map_recon_ping(V10Out *o, const uint8_t *p, size_t n, const NetPlayerMoveValsPacket *vals, const cJSON *controlled,
                        int32_t ping_ms);
/* v10.0.3 KrunkScript entities and live objects (shared/include/ks_entities.h): one native record of `subtype` (the
 * JSON array of a NET_EXT_ENTITY_* / NET_EXT_KN_OFFICIAL_LIVE_* EXT) as its v10 message, the handlers' arguments
 * (deob-10.0.3.js:261720-261742): "e+" [payload], "e-" eid reason, "es" [[eid, tick, state]], "ee" eid name a b,
 * "ea+" sid eid opts, "ea-" sid eid, "lo" [[id, data]], "slo" [[id, op]]. Sets o->stop for any other subtype or shape. */
void v10_map_entity_record(V10Out *o, uint16_t subtype, const cJSON *rec);
/* 1 for the subtypes v10_map_entity_record maps (the seed and the controlled entity are the bridge's to place) */
int v10_entity_subtype(uint16_t subtype);
/* PICKUP (NetPickupPacket, 26 bytes): one pickup's state as the "inat" message (mapPickup in v10Translate.ts). */
void v10_map_pickup(V10Out *o, const uint8_t *p, size_t n);
/* CHEAT (NetCheatPacket: uint8 flag, uint8 on): 0 when malformed. */
int v10_parse_cheat(const uint8_t *p, size_t n, uint8_t *flag, int *on);
/* The v10 label of a cheat flag (noc, unl, fh, frz), NULL when the flag has none (borders, forcecol, ...). */
const char *v10_cheat_label(uint8_t flag);
void v10_map_game_announcement(V10Out *o, const uint8_t *body, size_t n);

/* ---- SKINS, SPAWN, the add record, START, LEADERBOARD, LEADER_STATS */

/* What a player's worn copies carry, kept by uid for its next add record: SKINS (or V2 with each worn skin's paint,
 * patch 6: paint_color 0xRRGGBB and paint_shader per slot, primary, secondary, melee, -1 none), then the EXTs the server
 * sends with it (net.c net_send_skins / net_send_spawn): NET_EXT_KN_SKIN_COPIES (each weapon slot's counter base, -1
 * none, seed, 0 none, and wear, -1 none), NET_EXT_KN_SKIN_META (the wear, serial and name tag of each worn store index)
 * and NET_EXT_KN_SKIN_STYLES (each worn cosmetic's style and wear). A zeroed struct carries none of them (the has_
 * flags and counts are 0). */
typedef struct V10Skins {
    int32_t uid, primary, secondary, melee;
    int32_t paint_color[3], paint_shader[3];
    int has_paint;
    int has_copies;
    int32_t base[3], seed[3];
    float copy_wear[3];
    int meta_count;
    NetSkinMetaEntry meta[NET_SKIN_META_MAX];
    int style_count;
    int32_t style_skin[NET_SKIN_STYLES_MAX], style[NET_SKIN_STYLES_MAX];
    float style_wear[NET_SKIN_STYLES_MAX];
} V10Skins;
int v10_parse_skins(const uint8_t *p, size_t n, V10Skins *out);
/* The bodies (after the EXT subtype) of NET_EXT_KN_SKIN_COPIES (28 or 40 bytes), NET_EXT_KN_SKIN_META (440) and
 * NET_EXT_KN_SKIN_STYLES (72 or 104): *uid is the player, and only that packet's fields of `into` are written (the rest
 * stay as the SKINS left them). 0 for a malformed body (nothing written). */
int v10_parse_skin_copies(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into);
int v10_parse_skin_meta(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into);
int v10_parse_skin_styles(const uint8_t *body, size_t n, int32_t *uid, V10Skins *into);
/* The stat a counter skin counts (store.skins attach type 1: attach.stat when it is one of SKIN_STATS, else "kills",
 * deob-10.0.7.js:106684-106686), NULL for another skin. Read once from <KRUNKNATIVE_ASSETS_DIR or assets>/skins.json, or from
 * the text given to v10_counter_stats_load first. */
const char *v10_counter_stat(int32_t skin);
int v10_counter_stats_load(const char *json, size_t n); /* 1 read, 0 not JSON (no counter skins then) */

typedef struct V10Spawn {
    int32_t uid;
    int is_you, active;
    int32_t class_index, team;
    double health;
    int32_t max_health;
    double position[3];
    double direction[2];
    char name[100]; /* UTF-8, sanitised: up to 32 bytes raw */
    int32_t secondary_index;
    int32_t skin_color, hair_color, hat, body, waist, face, dye;
    int32_t attach_index;
    double head_mlt;
    int32_t head, back, shoe, pet, wrist, charm[2], player_card, badge;
} V10Spawn;
int v10_parse_spawn(const uint8_t *p, size_t n, V10Spawn *out);

/* The add record (ADD_PLAYERS "0" arguments: the record, then 1). socket_id is our own player's id. A weapon slot (skins
 * [12] and melee [19]) or a cosmetic slot whose copy carries anything is v10's {i: index, m}, m with the copy's paint /
 * paintShader, seed, wear, serial, name, style and counter stat; the plain index otherwise. */
KrunkerValue v10_player_add_record(V10Out *o, const V10Spawn *spawn, const V10Skins *skins, int has_skins, const char *socket_id);
/* START_GAME ("start") for our own spawn: formatted MM:SS gameTimer, team, spectating, challMode, moveLock, 1, null, classIndex. */
void v10_start_game(V10Out *o, const V10Spawn *spawn, int32_t game_timer, int32_t chall_mode, KrunkerValue out[8]);

/* LEADERBOARD: the rows (uid, score, kills, deaths) are copied into `rows` (room for 64 int32), the count via *count. A
 * mode whose leaderStats are score, kills, deaths (mode_columns.h) gets "7" here, flat [uid, score, kills, deaths] per row;
 * any other mode's columns come with the LEADER_STATS that follows. A mode id the table lacks stops. */
void v10_map_leaderboard(V10Out *o, const uint8_t *p, size_t n, int32_t mode_index, int32_t *rows, size_t *count);
/* LEADER_STATS (NetLeaderStatsPacket) after that LEADERBOARD: the same uids, one value per leaderStats key. For the board's
 * columns it is checked against the rows and sends nothing; for the others it is "7", flat [uid, ...values] per row
 * (syncLeaders, deob-10.0.7.js:176107-176130). */
void v10_map_leader_stats(V10Out *o, const uint8_t *p, size_t n, int32_t mode_index, const int32_t *rows, size_t row_count,
                          int have_rows);

/* ---- MODE_SYNC_V7, DOM_UPDATE, AI_SYNC_V7, AI_ADD_V7, STATE, CHAT_V7 */

void v10_map_mode_sync(V10Out *o, const uint8_t *p, size_t n, int objective_weapon);
void v10_map_dom_update(V10Out *o, const uint8_t *p, size_t n);

typedef struct V10BotEntry {
    int32_t sid;
    double x, y, z, xd, yd;
    int32_t health;
    int did_move;
    int32_t team;
} V10BotEntry;
typedef struct V10BotChunk {
    int first;
    size_t count;
    V10BotEntry entries[16];
} V10BotChunk;
int v10_parse_bot_sync_chunk(const uint8_t *p, size_t n, V10BotChunk *out);
/* The "ai" list: 9 values per bot (sid, x, y, z, xD, yD, floor(health), didMov, team), arena array. */
KrunkerValue v10_bot_sync_list(V10Out *o, const V10BotEntry *entries, size_t count);

void v10_map_bot_add(V10Out *o, const uint8_t *p, size_t n);

typedef struct V10StateRec {
    int32_t uid;
    double x, y, z;
    double x_dire, y_dire;
    double step_val;
    int on_ground;
    double crouch;
    int32_t loadout;
    int aim;
    int grapple_on;
    double grapple[3];
    double ping;
    double height; /* the shooter's height: player_height - crouch_val * crouch_distance (the tracer's origin) */
} V10StateRec;

int v10_map_state(const uint8_t *p, size_t n, V10StateRec *out);
/* The 13-field "k" record (V10_STATE_FIELDS values, arena). */
KrunkerValue v10_state_record(V10Out *o, const V10StateRec *r);

/* LOADOUT (NetLoadoutPacket, 48 bytes packed) -> "inat" [uid, weapons, loadoutIndex, nil, nil, false, false]
 * and, when uid == self_uid, "uamo" [ammos, nil] so the client HUD syncs ammo and clears reloadMsg. */
void v10_map_loadout(V10Out *o, const uint8_t *p, size_t n, int32_t self_uid);
/* RESERVE_AMMO (NetReserveAmmoPacket) -> "uamo" [cur_ammo, reserve] when cur_count > 0. */
void v10_map_reserve_ammo(V10Out *o, const uint8_t *p, size_t n, const int32_t *cur_ammo, int32_t cur_count);
/* EXT 0x8030 OFFICIAL_AMMO (NetOfficialAmmoPacket, 66 bytes packed) -> "uamo" [ammos, reserves|nil]. */
void v10_map_official_ammo(V10Out *o, const uint8_t *p, size_t n);

void v10_map_chat_v7(V10Out *o, const uint8_t *p, size_t n);

/* HTML escape of UTF-8 text (EV.escapeHtml), into the arena. */
KrunkerValue v10_escape_html(V10Out *o, const uint8_t *s, size_t n);

#endif
