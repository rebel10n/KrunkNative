// In-game HUD over the DOM-ops API (client/include/html_dom.h): the C port of Krunker
// v7.1.4's HUD JavaScript (src/index.js io_* handlers, src/libs/UI.js toggleGameUI /
// toggleControlUI, src/data/players.js updatePlayerAmmo / weapon rack, src/ui/game.js
// GUI.endScreen); no JS runs natively.
//
// client_hud_html_tick() samples the game every frame (writes change-gated, fps every
// 100 ms) and writes v7's #inGameUI markup directly: one DOM write group per changed value
// group. Every write mirrors what the real v7.1.4 client does with default settings
// (DOM of its sandbox game, tools/uidiff capture):
//   UI.toggleGameUI/toggleControlUI -> which holders are shown (hud_apply_visibility)
//   updatePlayerAmmo / reloadUIAnim -> #ammoVal/#ammoMax, #ammoHolder background-size "N%  100%"
//   io_changeHealth: #bottomLeftHealth = ceil(hp), #bottomLeftHealthBar .nHealthBarSeg x segs
//   map load: #matchInfo = mode + "<div style='color:rgba(255,255,255,0.6)'>on " + map + "</div>"
//   KrunkNative has no minimap (v7 src/libs/Minimap.js): the top-left shows Minimap.toggle(false)'s
//     layout, #timerHolder/#timerInner/#timerIcon/#timerVal/#matchInfo with .topLeftOld
//   #pingText "-" while the ping is unknown (coloured by COLORS.ping), #fpsDisplay per showFPS
//   #weapHolder: one .weapItem per loadout slot (key name, weapon name, 0.5 opacity when holstered)
//   chat: "<name> joined the game" rows; v7 rows carry data-tab (chat channel). The map's welMsg is
//     the menu's line (menu_ui.c #mapWelcome), not a chat row
//   f2024: <div id='feed_N'><div class='killfeedItem'><span class='killfeedMsg'>..</span></div><br>
//   f1985 (leaderType 1): #centerLeaderDisplay table while the scoreboard key is held
//   game-overlay default crosshair (type 1): four 4x21 bars on a square of
//     max(58, spread * 1.1 * uiHeight / 693), opacity = 1 - aimVal, hidden while reloading
//   game-overlay showHit(): four 7x25 bars at 45deg, spacing 37 (+0.14/ms), fading 0.0062/ms,
//     advanced before each draw (the first frame shows one frame of it)
// Krunker draws the last two on its <canvas id="game-overlay">; the page builds them from
// divs inside #inGameUI (ui/css/hud.css) so they scale with #uiBase like the canvas.
//
// Test hooks (`?kn_autoplay_spectate=1` / KRUNKNATIVE_AUTOPLAY_SPECTATE=1 makes the
// autoplay enter as a spectator): `?kn_autoplay=1` (native: KRUNKNATIVE_AUTOPLAY=1) spawns through
// client_enter_game() as soon as the page and the game are ready, so a headless
// browser can screenshot the HUD without clicking Play; `?kn_hud_demo=1`
// (KRUNKNATIVE_HUD_DEMO=1) adds kill-feed rows and hit markers on a loop.
#include <player_accounts.h>
#include <ranked.h> // ranked_rank_icon: the board's and the end table's rankedRank
#include "account_flags.h" // account_flag_code: the end table's flagIndex
#include "klog.h"
#include <backend_ui.h> // active_account: the local player's clan in the player list
#include <backend.h>    // backend_http_request / backend_social_send_text: the punish popup's Flag and Chat Ban
#include <v10_social.h> // v10_gapi: a krunker.io account's Chat Ban (krunker.io's gapi)
#include <client.h>

// Game-event entry points (prototypes belong in client/include/ui_logic.h):
//   hud_ui_add_killfeed: one kill-feed row; killer/victim are player names, weapon_icon
//     is the Weapon.icon stem ("icon_2") or NULL/"" for a text-only row.
//   hud_ui_hit: restarts the hit-marker animation (kill = red, 1.2x bars).
void hud_ui_add_killfeed(Client*, const char *killer, const char *victim, const char *weapon_icon, int is_headshot);
void hud_ui_hit(Client*, int kill);

#include <html_ui.h>
#include <html_dom.h>
#include <ui_logic.h>
#include <bots.h> // BOT_DEBUG_FLAG_*: the DEV Bot Debugging popup
#include <kio_checkout.h> // kio_checkout_game_init
#include <bhop_toast.h>
#include <v10_notify.h> // S5: chat emoji (v10_emoji_append_chat)
#include <third_person.h>
#include <class_camera.h> // v10.0.3 class camera: the crosshair, scope and aim dot rules
#include <hud_map.h> // part 2a: minimap layout
#include <render_settings.h>
#include "../viewer/viewer_store.h" // store.skins: the melee skin icon
#include <skin_meta.h> // a worn copy's name tag: .weapNametag (deob-10.0.7.js:176440)
#include <streamer.h>
#include <spectate.h>
#include <ui_mobile.h>
#include <hud_gui.h> // map-G: the map's custom GUI (hud_gui.c)
#include <lobby_ui.h> // WP-E: the end screen's match vote cards (net/lobby_events.c)
#include <v10_menu.h> // v10 INIT gates: the Invite / Host cards (hud_ui_match_gate)
#include <badges.h>   // WP-E: v7 badges on the boards
#include <progression.h> // WP-E part 2c: overlay.medalsList (the Medals tab)
#include <hud_social.h> // WP-E part 2b: mute lists, chat channels
#include <stalker_client.h> // v10 Stalker: its controls, the leap timer, #hiddenMsg
#include <online_mode.h> // online_mode_server_rights: the player list's staff buttons
#include <krunker_net.h> // krunker_net_is_host: the host of an official custom lobby (its staff buttons)
#include <net_ext.h>     // NET_RIGHTS_*
#include <voice_chat.h> // voice_is_speaking: the player list speaker icon
#include <input_script.h> // input_script_delta: KRUNKNATIVE_FIXED_DELTA frames
#include <audio.h>       // switchChat's playSelect(0.1)
#include <i18n.h>        // hud_ui_add_official_name_line: the official line's template
#include <console.h>     // ui_console_on_server_line: the official line in the developer console
#include "vic_title.h" // overlay.vicTitle (GL/DOM-free, client/tests/vic_title_test.c)
#include "v10_loading.h" // #loadingBg: the v10.0.4 map card (client/tests/v10_loading_test.c)
#include <end_share.h> // the end table's share / report buttons
#include <game_config.h> // game_config_is_custom: the card's accent is #fff in a custom game
#include <scene_warm.h> // the card waits for the warm frames (scene_warm_active)
#include "hud_format.h" // String(n) of the HUD's numbers (GL/DOM-free, client/tests/hud_format_test.c)
#include "chat_filter.h" // v10.0.7 profanity Filter.clean: Chat Filter / streamer mode on the chat and kill-feed names
#include <candy_heist.h> // Candy Heist: candy_heist_is_mode / candy_heist_candy for the team slot (hud_render_team)
#include <kn_sdk_client.h>
#include <cJSON.h>
#include <limits.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h> // strcasecmp: getClanCol compares lowercased
#include <ruleset.h>
#include <hud_v10.h>
#include <hud_modes.h> // hud_modes_end_table_html: the live #endTable rows (hud_end_leaderboard_html)
#include <map_catalog.h> // map_catalog_map_index_of_json: the loading card's map picture
#include <game_time.h>   // the top-right game time tile (hud_gametime_step): the v7 mod timer
#include <client_settings.h> // client_settings_game_time: Display > Interface > Show Game Time
#include <hud_endscreen_v10.h> // v10 end-of-match components (hud_endscreen_v10.c): one call each below
#include <player_names.h>  // Hide player names: the names, clans and the local player shown (player_names.h)
#include <strike_ui.h>   // strike_ui_active(): Krunker Strike's round end is its own banner and lean screen (strike_hud.c)
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define HUD_UI_MIN_INTERVAL 0.0    // HUD sampled every frame like index.js gameLoop; writes stay change-gated
#define HUD_UI_LOADOUT_MAX 3       // Player.loadout slots mirrored into #weapDisplay
#define HUD_NAMETAG_LEN 24         // m.name, UTF-8 (kn_brain allows 20 characters / 23 bytes)
// KrunkNative Object Manager: with extra loadout weapons every slot shows (a compact rack)
#define HUD_UI_LOADOUT_ALL (NET_LOADOUT_MAX + 1 + PLAYER_EXTRA_WEAPONS_MAX)

// Krunker colors (13.js): killFeed, hudHealth, ping, chat server messages, xp bar.
#define FEED_COLOR_ENEMY "#eb5656"
#define FEED_COLOR_ALLY "#9eeb56"
#define FEED_COLOR_YOU "#fff"
#define HEALTH_COLOR_LOW "#eb5656"
#define HEALTH_COLOR_HIGH "#9eeb56"
#define PING_COLOR_LOW "rgb(158, 235, 86)"    // COLORS.ping (v3.1.1 src/data/colors.js)
#define PING_COLOR_MEDIUM "rgb(255, 213, 66)"
#define PING_COLOR_HIGH "rgb(255, 75, 66)"
#define SERVER_MSG_COLOR "#fc03ec"
#define SCORE_COLOR "#ffea78"      // settings.interface.scoreColor default (kill card +score)

#define FEED_LIMIT 8               // settings.editing.feedLimit default
#define FEED_MAX 64                // rows kept at most: feedLimit (<= 10) in #killFeed + chatListLength in #chatList
#define FEED_LIFE_MS 4000.0        // gE(): life = 4e3 in #killFeed, chatTimer * 1e3 in #chatList (0 = never)
#define FEED_DELTA_MAX_MS 33.0     // config.dltMx = round(1000 / 30): the clamped loop delta that ages bR rows
#define CHAT_LIST_LENGTH 35        // config.chatListLength
#define CHAT_BG_OPACITY_DEFAULT 0.2f // settings.chat.chatBGOp default: rows get no inline background then

#define UI_DESIGN_HEIGHT 693.0     // scaleBase: crosshairScale = viewportHeight / scale / 693
#define UI_DEFAULT_HEIGHT 1147.5   // #uiBase height before scaleBase ran
#define CROSS_MIN 58.0             // game-overlay crosshair type 1
#define CROSS_MLT 0.85 // UI.updateCrosshair(max(58, 0.85 * spread * crosshairScale)) (v10.0.2 render loop)
#define HIT_THICK 7.0              // settings.hitmarker defaults
#define HIT_LEN 25.0
#define HIT_SPACING 37.0
#define HIT_INC 0.14               // spacing px per ms
#define HIT_FADE 0.0062            // opacity per ms
#define HIT_DELTA_MAX_MS 33.0      // config.dltMx: the overlay's delta clamp
#define HIT_KILL_MLT 1.2
#define HIT_COLOR "#ffffff"
#define HIT_KILL_COLOR "#ff0000"

#define LEADER_MAX 10              // updateLeaderboard (FFA): rows stop once the counter passes 10
#define HIT_LIFE_MS 2000.0         // config.hitLife: damage-direction indicator lifetime
#define DMG_HEIGHT 83.0            // game-overlay am(): indicator rect height (overlay px)
#define DMG_COLOR "255,63,63"      // game-overlay hitColor
#define DMG_MAX 8                  // indicator elements kept (Krunker reuses dead aV.hits entries)
#define DMG_NUM_MAX 16             // damage numbers kept (Krunker reuses dead dmgNums entries)
#define DMG_NUM_LIFE_MS 1000.0     // NJ2(): life = 1000
#define SPEED_UPDATE_MS 100.0      // speedometer value refresh (Qp9.update = 100)
#define HUD_SEED_WAIT_SAMPLES 40   // HUD samples (20 Hz) the chat seed waits for the server name
#define END_ANIM_MS 5000.0         // config.endAnim: title animation before the results (fu())
#define END_TITLE_W 768.0          // img/vic.png, def.png, dra.png
#define END_TITLE_H 512.0

#define LRM "\xE2\x80\x8E"         // U+200E, UTILS.fixStr wraps names so RTL text cannot reorder a row


// config.suicides (1.js): "<victim> committed <random entry>" kill-feed rows.
static const char *const SUICIDES[] = {"uninstall life", "toaster bath", "alt f4", "not alive", "neck rope", "scooter ankle", "death.exe"};

// Values sampled next to HtmlHudState (client.h): crosshair spread, aim fade,
// scoreboard key, weapon list.
typedef struct {
    int spread;                       // Krunker player.spread (crosshair size), rounded
    int aim_pct;                      // aim_val * 100 (crosshair fade), rounded
    int scoreboard;                   // Tab held while the game owns the input
    int loadout_index;
    int loadout_size;
    int loadout_base;                 // Object Manager: slots from here on are extra weapons (number keys)
    const Weapon *loadout[HUD_UI_LOADOUT_ALL];
    const ViewerSkin *skin[HUD_UI_LOADOUT_ALL]; // the skin worn on each slot (getSkinForLoadout / meleeIndex), NULL none
    char nametag[HUD_UI_LOADOUT_ALL][HUD_NAMETAG_LEN]; // the worn copy's m.name (.weapNametag), "" none
    int can_throw;                    // player.canThrow: melee slot shows the knife, else fists (thrown)
    int throw_cross;                  // the throwing crosshair (crosshair*M) replaces the crosshair: fully aimed, knife in hand
    int melee_icon;                   // store.skins[meleeIndex].id || 0: melee/icon_<id> of the melee skin
} HudUiExtra;

// One gE() row (Krunker's bR entry): #feed_N in #killFeed, or #chatMsg_N in #chatList
// with Old Scoreboard (leaderType 0). Removed outright when its life runs out (no fade).
typedef struct {
    HtmlElem row;
    double life_ms;          // > 0 counts down; 0 = lives until evicted (chatTimer 0)
    int chat;                // row lives in #chatList (Old Scoreboard)
} FeedRow;

// One overlay dmgNums entry (NJ2) and its DOM element.
typedef struct {
    HtmlElem el;
    double life_ms;          // > 0 while alive
    float x, y, z, dir;      // world position (drifts up and sideways), drift direction
    double value;            // Math.abs(dmg), after dmgType's ceil
    int crit;
    int heal;                // dmg < 0: healColor #03fc30 (deob-10.0.7.js:228137, :162286)
    int shown;
} DamageNum;

// One aV.hits entry (damage-direction indicator) and its DOM element.
typedef struct {
    HtmlElem el;             // 0 until created
    double life_ms;          // > 0 while alive (config.hitLife countdown)
    float x, z;              // dealer position (Krunker "h" packet)
    int shown;               // last written display (block/none)
} DamageHit;

typedef struct {
    int visible;             // last applied visibility: -1 never applied
    int in_game;             // last applied #uiBase.onGame
    int in_game_was;         // client->in_game of the previous tick (session edge -> chat seed)
    int chat_seeded;         // join messages written for this session
    int chat_seq;            // next chatMsg_N
    int feed_seq;            // next feed_N
    HudUiExtra extra;        // last written extra values
    float ui_height;         // #uiBase layout height (crosshair scale)
    int cross_dirty;         // #uiBase resized: rewrite the crosshair
    int cross_shown;         // last written #knCrosshair display (-1 unknown)
    char cross_size[24];     // last written --kn-cross-size
    char cross_opacity[16];  // last written #knCrossCus opacity (custom layers)
    char cross_def_opacity[16]; // last written #knCrossDef opacity (default bars)
    char cross_sig[512];     // crosshair settings the #knCrosshair markup was built for
    char cross_opts[64];     // crosshairAlways/UseOpacity/Opacity last applied
    HtmlElem cross_def;      // #knCrossDef: default bars (crosshairSho 1/3)
    HtmlElem cross_cus;      // #knCrossCus: custom/image/precision layers (crosshairSho 2..5)
    HtmlElem crosshair;      // #knCrosshair (0 until created)
    HtmlElem hitmarker;      // #knHitmarker (0 until created)
    int hit_active;
    double hit_start_ms;
    double hit_frame_ms, hit_frame_dt; // clock of the last hud_hit_step and the frame interval before it
    double hit_opacity, hit_spacing, hit_inc, hit_fade; // hitSet values captured by hud_ui_hit
    int hit_custom;          // customHitmarker: the marker is the #hitmarker image (animateDiv), not knHitmarker
    char hit_custom_src[RS_URL_MAX]; // the src last written to #hitmarker
    FeedRow feed[FEED_MAX];
    int feed_count;
    double feed_last_ms;     // previous hud_feed_step clock (< 0: none yet)
    int autoplay_checked;
    int autoplay;
    int autoplay_done;
    int demo;                // kn_hud_demo: feed rows + hit marker every few seconds (test only)
    double demo_next;
    int ping;                // last written #pingText value (-1 = "-", INT_MIN = never written)
    int reloading;           // crosshair hidden while reloading (Krunker: aimVal * (reloading ? 0 : 1))
    int inspecting;          // crosshair hidden while inspecting (Krunker: * (inspecting ? 0 : 1))
    int chat_shown;          // last applied #chatUI display (-1 never applied)
    int dead;                // death card up (UI.toggleGameUI(false) applied, hud_ui_show_death)
    int round_switch;        // official "rds" Switching Sides until our respawn: the popups still show (v10's textPopup)
    int ended;               // end screen up (UI.showEndScreen, hud_ui_show_end_screen)
    int end_title_only;      // a dead player's round end: the result title alone (hud_ui_show_end_title), no end screen
    int board_shown;         // #newLeaderDisplay last written shown state (-1 unknown)
    int old_board;           // last applied oldScoreboard (-1 unknown): .topRightCounters width
    int rack_can_throw;      // canThrow the #weapDisplay melee icon shows (lastThrow)
    unsigned old_board_hash; // hash of the last #leaderContainer markup written (0 = none)
    unsigned board_hash;     // hash of the last #leaderContainerD markup written
    DamageHit dmg[DMG_MAX];
    double dmg_last_ms;      // HUD clock of the previous indicator step, < 0 = not stepping
    DamageNum nums[DMG_NUM_MAX];
    double nums_last_ms;     // previous damage-number step, < 0 = not stepping
    HtmlElem speed;          // #knSpeed (0 until created)
    int speed_shown;         // last written #knSpeed display
    int speed_cur, speed_max;// speedometer values (units / s)
    double speed_next_ms;    // next value refresh
    char speed_sig[160];     // speed settings the element was styled for
    int show_ui;             // showUI last applied to the visibility (-1 unknown)
    int seed_wait;           // samples the chat seed waited for the server name
    int end_phase;           // 0 none, 1 title animation (aV.vicTitle), 2 results (fu())
    double end_start_ms;     // HUD clock of the END
    HtmlElem end_title;      // #knVicTitle (0 until created)
    char end_title_key[64];  // last written title layer state
    VicTitle vic;            // overlay.vicTitle, stepped once per frame like overlay.render
    double tick_last_ms;     // HUD clock of the previous client_hud_html_tick (< 0 = none yet)
    double tick_jump_ms;     // scenario mode: the part of a pinned-clock jump still to replay
    int hide_default;        // KrunkScript game.ui.hidden (hud_ui_hide_default)
    int streak;              // last written #streakVal
} HudUi;

static unsigned g_combat_hash; // hud_combat_step: FNV-1a of the last written perks / streaks state, 0 = rewrite

// The top-right game time tile (#gameTimeCount, hud_gametime_step): the v7.1.4 mod timer; a signed-in account's time played, else this device's.
static GameTime g_game_time;
static GameTimeAccount g_gt_account; // a signed-in account's time: its time played + the play since (game_time.h)
static int g_gt_loaded;          // the stored total is read (the first HUD frame)
static int g_gt_shown = -1;      // #gameTimeCount's display last written (-1 never)
static long long g_gt_sec = -1;  // the seconds last written to #gameTimeVal

static HudUi g_hud_ui = {.visible = -1, .in_game = -1, .cross_shown = -1, .ping = INT_MIN, .chat_shown = -1, .board_shown = -1, .old_board = -1, .feed_last_ms = -1.0, .hit_frame_ms = -1.0, .dmg_last_ms = -1.0, .nums_last_ms = -1.0, .speed_shown = -1, .show_ui = -1,
                         .vic = {0.0, 0.05, 2.5, 0.005, 0.01}, .tick_last_ms = -1.0};

// Scenario values (client_bin --render-scenario, ui_scenario.c) that replace what the
// tick samples from the game; both NULL outside scenario mode.
typedef struct {
    cJSON *hud;         // owned copy of the scenario `state.hud` object
    cJSON *scoreboard;  // owned copy of `state.scoreboard` rows [{rank, name, score, me?}]
} HudUiOverride;

static HudUiOverride g_hud_override;
static double g_hud_clock_s = -1.0; // hud_ui_set_clock(): < 0 follows the caller's (GLFW) clock

/* ------------------------------------------------------------ strings */

// Bounded printf-append: keeps `*len` and never overflows `size`.
static void hb_append(char *buf, const size_t size, size_t *len, const char *fmt, ...) {
    if (*len >= size) return;

    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(buf + *len, size - *len, fmt, args);
    va_end(args);

    if (n < 0) return;
    *len = (size_t) n >= size - *len ? size - 1 : *len + (size_t) n;
}

// HTML-escape &<>"' (hud.js esc()).
static void hb_append_escaped(char *buf, const size_t size, size_t *len, const char *text) {
    for (const char *p = text ? text : ""; *p; p++) {
        switch (*p) {
            case '&': hb_append(buf, size, len, "&amp;"); break;
            case '<': hb_append(buf, size, len, "&lt;"); break;
            case '>': hb_append(buf, size, len, "&gt;"); break;
            case '"': hb_append(buf, size, len, "&quot;"); break;
            case '\'': hb_append(buf, size, len, "&#39;"); break;
            default: hb_append(buf, size, len, "%c", *p); break;
        }
    }
}

// UTILS.fixStr: escaped and wrapped in U+200E marks.
static void hb_append_fixed(char *buf, const size_t size, size_t *len, const char *text) {
    hb_append(buf, size, len, LRM);
    hb_append_escaped(buf, size, len, text);
    hb_append(buf, size, len, LRM);
}

// String(+x.toFixed(3)): three decimals, trailing zeros and dot dropped ("1", "0.25").
static void fmt_opacity(const double value, char *out, const size_t size) {
    snprintf(out, size, "%.3f", value);

    char *dot = strchr(out, '.');
    if (!dot) return;

    char *end = out + strlen(out);
    while (end > dot && end[-1] == '0') *--end = 0;
    if (end == dot + 1) *dot = 0;
}

/* ------------------------------------------------------------ markup (pure) */

// utils.getTime: "MM:SS" of a whole number of seconds.
static void hud_timer_text(const int total_seconds, char *out, const size_t size) {
    const int total = total_seconds > 0 ? total_seconds : 0;
    snprintf(out, size, "%02d:%02d", total / 60, total % 60);
}

// io_changeHealth: #bottomLeftHealthBar.innerHTML = `segs` .nHealthBarSeg, each filled by the
// segment's share of hp/max, hudHealthLow once at most 3 segments worth of health are left
// (the colour also goes into `color`, which the CSS uses for the glow).
static void hud_health_bar_html(int hp, int max, int segs, char *out, const size_t size) {
    hp = hp < 0 ? 0 : hp;
    max = max < 1 ? (hp > 0 ? hp : 1) : max;
    segs = segs < 1 ? 1 : segs;

    const ClientRenderSettings *rs = client_render_settings();
    const double left = (double) segs * ((double) hp / (double) max); // segments worth of health left
    const char *color = left <= 3.0 ? (rs->hud_health_low[0] ? rs->hud_health_low : HEALTH_COLOR_LOW)
                                    : (rs->hud_health_high[0] ? rs->hud_health_high : HEALTH_COLOR_HIGH);
    size_t len = 0;
    out[0] = 0;

    for (int i = 0; i < segs; i++) {
        const double v = left - (double) i;
        char width[32];
        hud_format_number((v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v) * 100.0, width, sizeof(width));
        hb_append(out, size, &len, "<div class='nHealthBarSeg'><div class='nHpBSeg' style='width:%s%%;background-color:%s;color:%s'></div></div>",
                  width, color, color);
    }
}

// .weapIcon: `canThrow && melee` -> the melee skin icon (default knife: melee/icon_0),
// else weaponConfig.icon; a thrown knife (canThrow false) leaves the melee slot on the
// Combat Knife's own icon_0, the fists, until refillKnife / respawn.
static const char *hud_weapon_icon_src(const Weapon *slot, const int can_throw, const int melee_icon, char *out, const size_t size) {
    if (slot && slot->melee && can_throw && melee_icon > 0) {
        char path[64]; // a skin's icon lives with the game assets, not in the page's textures/
        snprintf(path, sizeof(path), "textures/melee/icon_%d.png", melee_icon);
        html_dom_asset_url(path, out, size);
    } else if (slot && slot->melee && can_throw) snprintf(out, size, "textures/melee/icon_0.png");
    else snprintf(out, size, "textures/weapons/%s.png", slot && slot->icon ? slot->icon : "icon_0");
    return out;
}

// weaponConfig index of `w` (the default table; maps / custom games reuse its ids), 0 unknown.
static int weapon_index_of(const Weapon *w) {
    for (int i = 0; i < WEAPON_TABLE_COUNT; i++) { // KrunkNative-only weapons too (the Piss)
        if (rules_weapon(i) == w) return i;
    }
    return 0;
}

// The key name printed on slot `i` > 0 (v7 players.js swapWeapon): the melee bind for a melee
// weapon, the equipment bind for equipment, else the swap bind (UTILS.getKeyName).
static const char *hud_weapon_key(const Weapon *w, char *out, const size_t size) {
    const int id = w && w->melee ? UI_CONTROL_MELEE : w && w->equipment ? UI_CONTROL_EQUIP : UI_CONTROL_SWAP;
    return ui_controls_key_name(ui_controls_bind(id), out, size);
}

// #weapHolder.innerHTML (players.js swapWeapon, isYou): one .weapItem per slot, the held one
// at opacity 1, holstered ones at 0.5; inside .weapItemInner the key name (slots > 0), the
// label (the worn copy's name in .weapNametag quotes when m.name is set, else the worn skin's name in its
// rarity colour, else the weapon name in #fff), the per-weapon kill streak (hidden at 0) and the icon.
// Only #weapItem_N's opacity changes on a swap.
// v10's label (:176440): m.name -> <span class='weapNametag'>"name"</span>; else class weapSkin
// (+ whiteShad on rarity 5), style color = rarities[rarity || 0].color, text = skin.name || weapon.name.
static void hud_weapon_rack_html(const Weapon *const *loadout, const ViewerSkin *const *skins,
                                 const char nametag[][HUD_NAMETAG_LEN], const int count, const int base, const int index, const int can_throw, const int melee_icon,
                                 char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;

    for (int i = 0; i < count && i < HUD_UI_LOADOUT_ALL; i++) {
        const Weapon *w = loadout[i];
        const ViewerSkin *skin = skins[i];
        char src[256], key[32];
        hb_append(out, size, &len, "<div class='weapItem' id='weapItem_%d' style='opacity:%s'><div class=\"weapItemInner\">", i, i == index ? "1" : "0.5");
        if (i >= base && i < 9) { // Object Manager extra slot: its number key (ui_controls.c)
            hb_append(out, size, &len, "<div class='weapKey'>%d</div>", i + 1);
        } else if (i && i < base) {
            hb_append(out, size, &len, "<div class='weapKey'>");
            hb_append_escaped(out, size, &len, hud_weapon_key(w, key, sizeof(key)));
            hb_append(out, size, &len, "</div>");
        }
        if (nametag && nametag[i][0]) { // iïîìîîï(skin).name (:176428, :176440); the shared </span> closes it
            hb_append(out, size, &len, "<span class='weapNametag'>\"");
            hb_append_escaped(out, size, &len, nametag[i]);
            hb_append(out, size, &len, "\"");
        } else if (skin && skin->name) {
            const int rarity = skin->rarity >= 0 && skin->rarity < g_viewer_rarity_count ? skin->rarity : 0;
            const char *color = g_viewer_rarities[rarity].color ? g_viewer_rarities[rarity].color : "#fff";
            hb_append(out, size, &len, "<span class='weapSkin%s' style='color:%s'>", skin->rarity == 5 ? " whiteShad" : "", color);
            hb_append_escaped(out, size, &len, skin->name);
        } else {
            hb_append(out, size, &len, "<span class='weapSkin' style='color:#fff'>");
            hb_append_escaped(out, size, &len, w && w->name ? w->name : "");
        }
        hb_append(out, size, &len, "</span><div class='weapStreakHolder' data-weapon-index='%d' style='display:none'><div class='weapStreakInner'>"
                                   "<span class='weapStreak'>0</span><span style='color: var(--yellow)'>KS</span></div></div>",
                  w ? weapon_index_of(w) : 0);
        hb_append(out, size, &len, "<img class='weapIcon' src='%s' %s/></div></div>",
            hud_weapon_icon_src(w, can_throw, melee_icon, src, sizeof(src)), w && w->melee ? "id='weapIconMel' " : "");
    }
}

// curGameInfo.innerHTML
static void hud_game_info_html(const char *mode, const char *map, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    hb_append_escaped(out, size, &len, mode);
    hb_append(out, size, &len, "<div style='color:rgba(255,255,255,0.6)'>on ");
    hb_append_escaped(out, size, &len, map);
    hb_append(out, size, &len, "</div>");
}

static int hud_chat_filtered(const char *in, char *out, size_t size);

// io_addChat -> f2018: the inner markup of a #chatMsg_N row. A `name` makes a player line
// (fixStr(name) + ": " + message), else a `color` makes a server line (type 2), else a
// plain game line (type 1, .chatMsg default color). chatTextOutline / chatBGOp style the
// .chatItem like v7's (v12018 / v12017). Chat Filter / streamer mode clean the message first
// (deob-10.0.7.js:228050, every kind but the trade request): 0 when the Filter throws (no word
// character in it), and v10 shows no line then.
static int g_chat_actions_row = -1; // the row NET_EXT_KN_CHAT_ACTIONS applies to: the last one added, -1 once used

static int hud_chat_row_html(const char *name, const char *msg, const char *color, char *out, const size_t size) {
    const ClientRenderSettings *rs = client_render_settings();
    size_t len = 0;
    out[0] = 0;
    char clean[NET_CHAT_TEXT_SIZE * 2];
    if (!hud_chat_filtered(msg, clean, sizeof(clean))) return 0;
    msg = clean;
    hb_append(out, size, &len, "<div class='chatItem%s'", rs->chat_text_outline ? " chatTextOutline" : "");
    if (fabsf(rs->chat_bg_opacity - CHAT_BG_OPACITY_DEFAULT) > 1e-4f)
        hb_append(out, size, &len, " style='background-color: rgba(0, 0, 0, %g)'", (double) rs->chat_bg_opacity);
    hb_append(out, size, &len, ">");
    if (name && name[0]) {
        char shown[PLAYER_NAME_SIZE];
        // a named line's colour is its name's (v10 addChat kind 0: nameColor wraps the sender)
        if (color && color[0]) {
            hb_append(out, size, &len, "<span style='color:");
            hb_append_escaped(out, size, &len, color);
            hb_append(out, size, &len, "'>");
        }
        hb_append_fixed(out, size, &len, streamer_name(name, shown, sizeof(shown))); // addChat: scrambleS(sender) in streamer mode
        if (color && color[0]) hb_append(out, size, &len, "</span>");
        hb_append(out, size, &len, ": <span class='chatMsg'>");
    } else if (color && color[0]) {
        hb_append(out, size, &len, "<span class='chatMsg' style='color:");
        hb_append_escaped(out, size, &len, color);
        hb_append(out, size, &len, "'>");
    } else {
        hb_append(out, size, &len, "<span class='chatMsg'>");
    }
    v10_emoji_append_chat(out, size, &len, msg); // fixStr(msg) with :name: -> the emoji's <img> (v10_notify.c)
    hb_append(out, size, &len, "</span></div><br>");
    return 1;
}

// aU.formatNum(n, 2): "" + n below 1000, else n / 1000^p with two decimals + k/m/b.
static void hud_format_num(const int value, char *out, const size_t size) {
    const double v = value;
    const int p = value ? (int) floor(log(fabs(v)) / log(1000.0)) : 0;
    if (p >= 1 && p <= 3) snprintf(out, size, "%.2f%c", v / pow(1000.0, p), "kmb"[p - 1]);
    else snprintf(out, size, "%d", value);
}

// The board columns: the mode's leaderStats (v7 gameModes/*.js, default ["score"]; FFA/TDM
// ["score", "kills", "deaths"], Zombies ["points", "zombies", "downs", "dmg"]), headed
// UTILS.capFirst(key). The values come from NET_PACKET_LEADER_STATS (v7 "7"), else from the
// local Player fields (mode_leader_stat_value).
#define BOARD_STAT_MAX NET_LEADER_STATS_MAX
static const char *const BOARD_DEFAULT_STATS[] = {"score", NULL};

static const char *const *hud_board_keys(const Client *client, int *count) {
    const char *const *keys = client && client->game.mode && client->game.mode->config.leader_stats ? client->game.mode->config.leader_stats
                                                                                                    : BOARD_DEFAULT_STATS;
    int n = 0;
    while (keys[n] && n < BOARD_STAT_MAX) n++;
    *count = n;
    return keys;
}

// The last NET_PACKET_LEADER_STATS (hud_ui_set_leader_stats): board order + column values.
static NetLeaderStatsPacket g_leader_stats;
static int g_leader_stats_valid;

void hud_ui_set_leader_stats(const NetLeaderStatsPacket *packet) {
    if (!packet) {
        g_leader_stats_valid = 0;
        return;
    }
    g_leader_stats = *packet;
    if (g_leader_stats.count > GAME_LEADERBOARD_MAX) g_leader_stats.count = GAME_LEADERBOARD_MAX;
    if (g_leader_stats.stat_count > NET_LEADER_STATS_MAX) g_leader_stats.stat_count = NET_LEADER_STATS_MAX;
    g_leader_stats_valid = 1;
}

// v10.0.7 getClanCol(clan, fallback) (deob-10.0.7.js:104139): the staff clans (compared lowercased) are #FBC02D,
// any other clan the fallback.
static const char *hud_clan_col(const char *clan, const char *fallback) {
    static const char *const staff[] = {"arae", "lain", "scte", "fame", "kpd", "jump", "art", "dev", "mmok", "nl", "nv"};
    for (size_t k = 0; clan && k < sizeof(staff) / sizeof(staff[0]); k++)
        if (!strcasecmp(clan, staff[k])) return "#FBC02D";
    return fallback;
}

const char *hud_ui_clan_col(const char *clan, const char *fallback) {
    return hud_clan_col(clan, fallback);
}

// The " [clan]" tag of a board row, a kill-feed name or the end table: "<span style='color:" +
// getClanCol(clan, fallback) + "'> [" + clan + "]</span>" (deob-10.0.7.js:227507, :227638, :226761).
static void hb_append_clan(char *out, const size_t size, size_t *len, const char *clan, const char *fallback) {
    clan = player_names_clan(clan); // Hide player names: no clan tag
    if (!clan || !clan[0]) return;
    const char *col = hud_clan_col(clan, fallback);
    hb_append(out, size, len, "<span style='color:%s'> [", col);
    hb_append_escaped(out, size, len, clan);
    hb_append(out, size, len, "]</span>");
}

// creatorBadge "verified" (#993299, v10:219640 / 220512), premiumT "beenhere" / featured
// "check_circle" icons and the custom badge image of a board row (acc: the player's account from
// NET_PACKET_PLAYER_INFO, NULL for guests; badge: badgeIndex, -1 none). They are flex items of
// .leaderItem (f1984) / .newLeaderItem (f1985), so each one is centred with align-self:center
// (a margin-top would push it down rather than centre it).
static void hb_append_badges(char *out, const size_t size, size_t *len, const NetPlayerInfoPacket *acc, const int badge) {
    if (acc && acc->account_id > 0 && (acc->flags & NET_PLAYER_INFO_CREATOR))
        hb_append(out, size, len, " <i class='material-icons' style='color:#993299;align-self:center;font-size:23px;'>verified</i>");
    if (acc && acc->account_id > 0 && (acc->flags & NET_PLAYER_INFO_PREMIUM))
        hb_append(out, size, len, " <i class='material-icons' style='color:#FBC02D;align-self:center;font-size:23px;'>beenhere</i>");
    if (acc && acc->account_id > 0 && (acc->flags & NET_PLAYER_INFO_VERIFIED))
        hb_append(out, size, len, " <i class='material-icons' style='color:#40C4FF;align-self:center;font-size:23px;'>check_circle</i>");
    char tex[64], url[160];
    if (!badge_get(badge)) return;
    html_dom_asset_url(badge_texture(badge, tex, sizeof(tex)), url, sizeof(url)); // Game.badges[i].url (asset host)
    hb_append(out, size, len, "<img src='%s' style='align-self:center;font-size:28px;height:21px;margin-left:2px;'>", url);
}

// One board entry, sampled from the game or a scenario row.
typedef struct {
    const char *name;
    char name_buf[PLAYER_NAME_SIZE]; // name's storage: the name shown (Hide player names may replace it)
    int stats[BOARD_STAT_MAX];    // one per hud_board_keys() column
    int is_you, is_ally, team;
    int badge;                    // badgeIndex, -1 none
    int rank;                     // rankedRank (NET_EXT_KN_PLAYER_RANK_FLAG), 0 none
    int title;                    // titleIndex (NET_EXT_KN_PLAYER_TITLE), -1 none
    const NetPlayerInfoPacket *acc;
    int hide_stats;               // another player's stats are blank (Hide player names)
    NetPlayerInfoPacket acc_buf;  // a scenario row's account (verified / premium flags), for acc
} BoardRow;

// f1984 (Old Scoreboard, #leaderContainer): one .leaderItem per player, at most LEADER_MAX.
static void hud_old_board_row_html(char *out, const size_t size, size_t *len, const int rank, const BoardRow *r) {
    char num[32], shown[PLAYER_NAME_SIZE];
    if (r->hide_stats) num[0] = 0; // Hide player names: the others' stats are not shown
    else hud_format_num(r->stats[0], num, sizeof(num));
    hb_append(out, size, len, "<div class='leaderItem'><div class='leaderCounter'>%d.</div>", rank);
    hb_append_badges(out, size, len, r->acc, r->badge);
    hb_append(out, size, len, "<div class='leaderName%s'>", r->is_you ? "M" : r->is_ally ? "F" : "");
    hb_append_escaped(out, size, len, streamer_name(r->name && r->name[0] ? r->name : "Guest", shown, sizeof(shown))); // streamMode ? scrambleS(alias)
    hb_append_clan(out, size, len, r->acc && r->acc->account_id > 0 ? r->acc->clan : NULL, "#fff");
    hb_append(out, size, len, "</div><div class='leaderScore'>%s</div></div>", num);
}

// iiiiìïí(titleIndex, !isUsingRankedNames()) (deob-10.0.7.js:227597-227603): the title's tag after the name and clan,
// <span class='leaderTitle' style='<iiiíîíî: its colour, a Contraband outline>'><its name, escaped></span>, nothing
// for -1 or an id the titles catalogue (assets/titles.json, v10's GET /titles map) does not have
static void hb_append_title(char *out, const size_t size, size_t *len, const int title) {
    const cJSON *t = title >= 0 ? v10_customize_title_get(title) : NULL;
    if (!t) return;
    StrBuf style = {0};
    v10_customize_title_style(&style, t);
    char *css = sb_finish(&style);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(t, "name"));
    hb_append(out, size, len, "<span class='leaderTitle' style='%s'>", css ? css : "");
    hb_append_escaped(out, size, len, name ? name : "");
    hb_append(out, size, len, "</span>");
    free(css);
}

// f1985's row of the #centerLeaderDisplay table.
static void hud_center_board_row_html(char *out, const size_t size, size_t *len, const int rank, const BoardRow *r, const int columns) {
    char shown[PLAYER_NAME_SIZE];
    hb_append(out, size, len, "<tr><td><div class='newLeaderItem'><div class='newLeaderCounter'>%d.</div>", rank);
    hb_append_badges(out, size, len, r->acc, r->badge);
    // `!isUsingRankedNames() && rankedRank` (deob-10.0.7.js:227637): its icon (iîíìíîì, :98188-98191) after the badges
    if (r->rank > 0) {
        char url[160];
        html_dom_asset_url(ranked_rank_icon(r->rank), url, sizeof(url));
        hb_append(out, size, len, "<div class=\"newLeaderRanked\"><img src=\"%s\" alt=\"Rank\" class=\"newLeaderRankedIcon\"></div>", url);
    }
    hb_append(out, size, len, "<div class='newLeaderName%s'>", r->is_you ? "M" : r->is_ally ? "F" : "");
    hb_append_escaped(out, size, len, streamer_name(r->name && r->name[0] ? r->name : "Guest", shown, sizeof(shown)));
    hb_append_clan(out, size, len, r->acc && r->acc->account_id > 0 ? r->acc->clan : NULL, "#fff");
    hb_append_title(out, size, len, r->title); // the worn title last in .newLeaderName (:227638)
    hb_append(out, size, len, "</div></div></td>");
    for (int i = 0; i < columns; i++) {
        char num[32];
        if (r->hide_stats) num[0] = 0; // Hide player names: the others' stats are not shown
        else hud_format_num(r->stats[i], num, sizeof(num));
        hb_append(out, size, len, "<td>%s</td>", num);
    }
    hb_append(out, size, len, "</tr>");
}

// A player's name as the server knows it (SPAWN "Guest_N"; the menu name for us, "Guest" for an unnamed one).
static const char *hud_raw_player_name(const Client *client, const Player *player) {
    if (player->name[0]) return player->name;
    return player == client->me ? client->menu_name : "Guest";
}

// The name a row, popup or board shows for a player (Hide player names: player_names.h). `out` holds it when replaced.
static const char *hud_player_name(const Client *client, const Player *player, char *out, const size_t size) {
    return player_names_shown(player->uid, player == client->me, hud_raw_player_name(client, player), out, size);
}

// The local player's name as the server knows it (SPAWN "Guest_N"), else the menu name.
static const char *hud_raw_my_name(const Client *client) {
    if (!client) return "";
    return client->me ? hud_raw_player_name(client, client->me) : client->menu_name;
}

// The local player's name as shown: "Player" while names are hidden (player_names.h).
static const char *hud_my_name(const Client *client) {
    static char shown[PLAYER_NAME_SIZE];
    if (!client) return "";
    return player_names_shown(client->me ? client->me->uid : -1, 1, hud_raw_my_name(client), shown, sizeof(shown));
}

// The server's player list (client->game.players, LEADERBOARD packets) sorted by score,
// highest first; equal scores keep the list order (Krunker sorts server side).
static int hud_sorted_players(const Client *client, const Player **out, const int max) {
    int n = 0;
    for (size_t i = 0; i < client->game.player_count && n < max; i++) {
        const Player *player = client->game.players[i];
        if (!player) continue;
        int at = n++;
        while (at > 0 && out[at - 1]->score < player->score) {
            out[at] = out[at - 1];
            at--;
        }
        out[at] = player;
    }
    return n;
}

#define HUD_BOARD_PLAYERS_MAX 128

static int hud_team_mode(const Client *client) {
    return client->game.mode && client->game.mode->config.teams && !client->game.mode->config.fake_names;
}

// leaderName "M" (you), else "F" when Game.mode.fakeNames or a team mate, else plain.
static int hud_board_ally(const Client *client, const int is_you, const int team, const int my_team) {
    if (is_you) return 0;
    if (client->game.mode && client->game.mode->config.fake_names) return 1;
    return team && team == my_team;
}

// One live row: the player's name, team, account, badge and the column values (the server's
// NET_PACKET_LEADER_STATS values when it sent some for this player, else the local fields).
static void hud_board_fill(const Client *client, const Player *p, const int32_t *values, const int value_count, BoardRow *r) {
    int columns;
    const char *const *keys = hud_board_keys(client, &columns);
    const int my_team = client->me ? client->me->team : 0;
    memset(r, 0, sizeof(*r));
    r->name = hud_player_name(client, p, r->name_buf, sizeof(r->name_buf));
    for (int k = 0; k < columns; k++) r->stats[k] = values && k < value_count ? values[k] : mode_leader_stat_value(p, keys[k]);
    r->team = p->team;
    r->is_you = p == client->me;
    r->is_ally = hud_board_ally(client, r->is_you, r->team, my_team);
    r->acc = player_accounts_get(p->uid);
    r->badge = p->cosmetics_v7.badge;
    r->rank = player_accounts_ranked_rank(p->uid);
    r->title = player_accounts_title(p->uid);
    r->hide_stats = player_names_extras_hidden(r->is_you); // Hide player names: no stats, badges or level of the others
    // v10 isUsingRankedNames (a ranked match up to WARMUP): both boards draw no badge, rank, clan or title
    // (deob-10.0.7.js:227607, :227632-227638)
    if (r->hide_stats || game_names_masked(&client->game)) {
        r->acc = NULL;
        r->badge = -1;
        r->rank = 0;
        r->title = -1;
    }
}

// The board rows: scenario rows [{rank?, name, score, kills?, deaths?, <leaderStat>?, me?, team?}]
// when a scenario supplies them, else the server's board order (NET_PACKET_LEADER_STATS: the
// mode's leaderSort, at most 16 rows), else every known player sorted by score, else just the
// local player.
static int hud_board_rows(const Client *client, const cJSON *rows, BoardRow *out, const int max) {
    int n = 0, columns;
    const char *const *keys = hud_board_keys(client, &columns);
    const char *my_name = hud_raw_my_name(client); // the server's name: the rows' names are the raw ones here
    const int my_team = client->me ? client->me->team : 0;
    if (cJSON_IsArray(rows)) {
        const int count = cJSON_GetArraySize(rows);
        const cJSON *row;
        cJSON_ArrayForEach(row, rows) {
            if (n >= max) break;
            const cJSON *name = cJSON_GetObjectItemCaseSensitive(row, "name");
            const cJSON *me = cJSON_GetObjectItemCaseSensitive(row, "me");
            BoardRow *r = &out[n++];
            memset(r, 0, sizeof(*r));
            const char *raw = cJSON_IsString(name) ? name->valuestring : "";
            // an FFA board always lists the local player: a single row is them
            r->is_you = cJSON_IsBool(me) ? cJSON_IsTrue(me) : count == 1 || (my_name[0] && !strcmp(raw, my_name));
            r->name = player_names_shown(-1, r->is_you, raw, r->name_buf, sizeof(r->name_buf)); // Hide player names
#define ROW_INT(key) (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, key)) ? cJSON_GetObjectItemCaseSensitive(row, key)->valueint : 0)
            for (int k = 0; k < columns; k++) r->stats[k] = ROW_INT(keys[k]);
            r->team = ROW_INT("team");
            r->badge = cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, "badge")) ? ROW_INT("badge") : -1;
            r->rank = ROW_INT("rankedRank") > 0 ? ROW_INT("rankedRank") : 0; // a scenario row's rankedRank ("rank" is its place)
            r->title = cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, "titleIndex")) ? ROW_INT("titleIndex") : -1;
            if (ROW_INT("verified") || ROW_INT("premium") || ROW_INT("creator")) { // a scenario row's account flags
                r->acc_buf.account_id = 1;
                r->acc_buf.flags = (uint8_t) ((ROW_INT("premium") ? NET_PLAYER_INFO_PREMIUM : 0) | (ROW_INT("verified") ? NET_PLAYER_INFO_VERIFIED : 0) |
                                              (ROW_INT("creator") ? NET_PLAYER_INFO_CREATOR : 0));
                r->acc = &r->acc_buf;
            }
            r->hide_stats = player_names_extras_hidden(r->is_you); // Hide player names
            if (r->hide_stats || game_names_masked(&client->game)) {
                r->acc = NULL;
                r->badge = -1;
                r->rank = 0;
                r->title = -1;
            }
#undef ROW_INT
            r->is_ally = hud_board_ally(client, r->is_you, r->team, my_team);
        }
        return n;
    }
    if (g_leader_stats_valid && client->game.players) {
        for (int i = 0; i < g_leader_stats.count && n < max; i++) {
            const Player *p = game_find_player((Game *) &client->game, g_leader_stats.uid[i]);
            if (p) hud_board_fill(client, p, g_leader_stats.values[i], g_leader_stats.stat_count, &out[n++]); // findBySid: gone players drop out
        }
        if (n) return n;
    }
    const Player *players[HUD_BOARD_PLAYERS_MAX];
    const int count = client->game.players ? hud_sorted_players(client, players, HUD_BOARD_PLAYERS_MAX) : 0;
    for (int i = 0; i < count && n < max; i++) hud_board_fill(client, players[i], NULL, 0, &out[n++]);
    if (n == 0 && max > 0) {
        BoardRow *r = &out[n++];
        memset(r, 0, sizeof(*r));
        r->name = hud_my_name(client);
        for (int k = 0; k < columns; k++) r->stats[k] = client->me ? mode_leader_stat_value(client->me, keys[k]) : 0;
        r->team = my_team;
        r->is_you = 1;
        r->badge = client->me ? client->me->cosmetics_v7.badge : -1;
        r->title = -1;
    }
    return n;
}

// f1984: the Old Scoreboard's #leaderContainer markup ("" = "Empty Lobby").
static void hud_old_board_html(const Client *client, const cJSON *rows, char *out, const size_t size) {
    BoardRow board[HUD_BOARD_PLAYERS_MAX];
    const int n = hud_board_rows(client, rows, board, HUD_BOARD_PLAYERS_MAX);
    size_t len = 0;
    out[0] = 0;
    for (int i = 0; i < n && i < LEADER_MAX; i++) hud_old_board_row_html(out, size, &len, i + 1, &board[i]);
}

// f1985: the #centerLeaderDisplay markup. Team modes (mode.teams && !fakeNames) get one
// .centerLeaderContainer per team with its .newLeaderTeam header (team name + score).
static void hud_scoreboard_html(const Client *client, const cJSON *rows, char *out, const size_t size) {
    BoardRow board[HUD_BOARD_PLAYERS_MAX];
    const int n = hud_board_rows(client, rows, board, HUD_BOARD_PLAYERS_MAX);
    const int teams = hud_team_mode(client);
    int columns;
    const char *const *keys = hud_board_keys(client, &columns);
    size_t len = 0;
    out[0] = 0;
    // v10 (v10:220499): the header rows in <thead>, the players in <tbody>
    for (int group = 0; group < (teams ? 2 : 1); group++) {
        int rank = 1;
        for (int i = 0; i < n; i++) {
            if (teams && board[i].team - 1 != group) continue;
            if (rank == 1) {
                hb_append(out, size, &len, "<div class=\"centerLeaderContainer\"><div class=\"centerLeaderContainerInner\">");
                if (teams) {
                    // #teamNm<n>'s text (deob-10.0.7.js:227618): teamOptions, else the host's nameTeam, else Alpha / Bravo
                    const char *team_name = mode_team_name(&client->game, group + 1);
                    hb_append(out, size, &len, "<div class='newLeaderTeam'>");
                    hb_append_escaped(out, size, &len, team_name);
                    hb_append(out, size, &len, "<div class='newLeaderTeamScore'>%d</div></div>", client->game.mode->team_scores[group + 1]);
                }
                hb_append(out, size, &len, "<table id='ingameTable'><thead><tr><th>Name</th>");
                for (int k = 0; k < columns; k++) // UTILS.capFirst(key)
                    hb_append(out, size, &len, "<th>%c%s</th>", toupper((unsigned char) keys[k][0]), keys[k] + 1);
                hb_append(out, size, &len, "</tr><tr height='10px;'></tr></thead><tbody>");
            }
            hud_center_board_row_html(out, size, &len, rank++, &board[i], columns);
        }
        if (rank > 1) hb_append(out, size, &len, "</tbody></table></div></div>");
    }
}

// windows[22] "Player List" (showWindow(23), opened by pListKey; v10.0.2 genList, game.deob.js
// :214284-214310): the header with the player count and the search box, then .pListTable rows:
// the local player first, then every player in Game.players.list (config.isProd hides the local
// player there). A row: the ping icon, the profile link (openPlayerProfile; right click copyUser),
// the speaker icon, then the actions v10 shows: chat / voice mute (players with an account,
// level >= 1), the K.P.D call (this account at level >= 5), Votekick (an account, not ranked, not a
// custom lobby, one vote at a time: hud_votekick.c) and the staff buttons (Kill, TP2, TPME, the
// punish popup) for DEV / the host, which run the server's own chat commands (/kill, /tp, /bring,
// /kick, /ban). A K.P.D officer's case (hud_votekick.c kpdData) puts the suspect first in a red
// row. In a canTrade mode (Trade) every row starts with Trade Player (requestTrade -> "strd", the live
// trade: trade_ui.c). Kick Spec (the local row, host or canGlobalKick) is punishPlayer(null, 2).
// FREEZE (another row, isDev) is punishPlayer(id, 6). Not ported: the bots popup.
static char g_plist_search[64]; // windows[22].playerSearch

typedef struct {
    int uid;
    char name[PLAYER_NAME_SIZE * 2];  // the name shown (Hide player names)
    char raw[PLAYER_NAME_SIZE];      // the server's name: what the server actions and the vote take
    char clan[16];
    int ping;
    int account_id;  // 0 guest (v10 level 0: no mute buttons)
    int level;
    int hacker;      // isHacker: the red name
    int host;        // game.host == id: the star
    int speaking;    // voiceChatQueues[alias]
    int chat_muted, voice_muted; // scenario only (live rows ask hud_social)
} PlistRow;

static int hud_plist_contains(const char *name, const char *query) {
    char a[PLAYER_NAME_SIZE * 2], q[sizeof(g_plist_search)];
    size_t i;
    for (i = 0; name[i] && i + 1 < sizeof(a); i++) a[i] = (char) tolower((unsigned char) name[i]);
    a[i] = 0;
    for (i = 0; query[i] && i + 1 < sizeof(q); i++) q[i] = (char) tolower((unsigned char) query[i]);
    q[i] = 0;
    return strstr(a, q) != NULL;
}

// windows[22].searchMatches (deob-10.0.7.js:221106-221108): the search, lowercased, inside the player's name or its
// alias. A KrunkNative player has one name: the row's shown one (Hide player names) and the server's (raw) stand for them.
static int hud_plist_matches(const PlistRow *row) {
    if (!g_plist_search[0]) return 1;
    return hud_plist_contains(row->name, g_plist_search) || hud_plist_contains(row->raw, g_plist_search);
}

static void hud_plist_clan(StrBuf *sb, const char *clan) {
    clan = player_names_clan(clan); // Hide player names: no clan tag
    if (!clan || !clan[0]) return;
    // v10 COLORS.getClanCol(clan, "#353535") (game.deob.js:4306488): the staff clans are #FBC02D, any
    // other clan (VIP, CMD, ...) the #353535 default. The list is lowercased in v10.
    // deob-10.0.5.js:103946 (10.0.5 adds "nv")
    static const char *const staff[] = {"arae", "lain", "scte", "fame", "kpd", "jump", "art", "dev", "mmok", "nl", "nv"};
    int gold = 0;
    char low[32];
    size_t i;
    for (i = 0; clan[i] && i + 1 < sizeof(low); i++) low[i] = (char) tolower((unsigned char) clan[i]);
    low[i] = 0;
    for (size_t k = 0; k < sizeof(staff) / sizeof(staff[0]); k++) gold |= !strcmp(low, staff[k]);
    const char *col = gold ? "#FBC02D" : "#353535";
    sb_appendf(sb, "<span style='color:%s'> [", col);
    sb_append_esc(sb, clan);
    sb_append(sb, "]</span>");
}

// The staff rights v10 checks, of the active account (krunk.io's DEV / moderator flags, or what the
// official game server's "a" says of the krunker.io account): `dev` = account.isDev, which alone gives
// Kill, TPAll and (canTeleport = isDev) TP2 / TPME; `kick` = canGlobalKick / canGlobalBan /
// canGlobalFlag = isDev || isMod, the punish popup (v10 Account.updatePerms, game.deob.js:114461-114474;
// genList :214291-214305). A moderator is not a DEV: no Kill / teleport buttons (the server refuses
// them to it too). isHost also gets the punish popup: on a KrunkerNative server the server says so
// (NET_EXT_KN_ACCOUNT_RIGHTS HOST), on an official custom lobby our socket is the host (krunker_link_is_host:
// init arg 5 / "uh" names it, the official isHost = host == socketId). Running the offline sandbox is
// neither (v10's own sandbox shows no staff buttons and no host star either); the server checks every
// command again anyway.
static int hud_plist_staff(const Client *client, int *dev, int *kick, int *host) {
    const AccountInfo *acc = active_account();
    *dev = acc && acc->is_dev;
    *kick = acc && (acc->is_dev || acc->is_mod);
    *host = (client && !client->offline && (online_mode_server_rights() & NET_RIGHTS_HOST) != 0) || krunker_net_is_host();
    return *kick || *host;
}

static void hud_plist_focus(StrBuf *sb, const PlistRow *r) {
    if (!spectate_active()) return;
    sb_appendf(sb, "<span onmouseenter='playTick()' title='Focus Player' class='punishButton' onclick='focusPlayer(\"%d\", this)'>"
                   "<span class='takeAction material-icons'>%s</span></span>", r->uid, spectate_focused_uid() == r->uid ? "visibility_off" : "visibility");
}

static const char *hud_plist_ping_color(const int ping) {
    return ping >= 150 ? PING_COLOR_HIGH : ping >= 50 ? PING_COLOR_MEDIUM : ping <= 0 ? "#fff" : PING_COLOR_LOW; // COLORS.ping
}

// A row's names: the name shown (Hide player names) and the server's raw one for the actions and the vote
static void hud_plist_set_names(PlistRow *r, const int uid, const int self, const char *raw) {
    char shown[PLAYER_NAME_SIZE];
    snprintf(r->raw, sizeof(r->raw), "%s", raw ? raw : "");
    snprintf(r->name, sizeof(r->name), "%s", player_names_shown(uid, self, r->raw, shown, sizeof(shown)));
}

// The name's link: openPlayerProfile(name) opens the profile of the name shown, so none while names are hidden
static void hud_plist_name_link(StrBuf *sb, const PlistRow *r, const char *cls) {
    sb_appendf(sb, "<a href='javascript:void(0)' class='%s'", cls);
    if (!player_names_hidden()) {
        sb_append(sb, " onclick='openPlayerProfile(\"");
        sb_append_esc(sb, r->name);
        sb_append(sb, "\")'");
    }
    sb_appendf(sb, " oncontextmenu='copyUser(this, &quot;%d&quot;)'>", r->uid);
}

// v10 genList's first row for a K.P.D officer: the suspect (kpdData.sus) in a red frame, the name red
static void hud_plist_suspect_row(StrBuf *sb, const Client *client, const PlistRow *r) {
    int dev = 0, kick = 0, host = 0;
    hud_plist_staff(client, &dev, &kick, &host);
    sb_append(sb, "<tr style='border:solid 2px red'><td class='pListName'>");
    hud_plist_focus(sb, r);
    sb_appendf(sb, "<span class='pListPing material-icons' style='color:%s' title='%dms'>signal_cellular_alt</span>", hud_plist_ping_color(r->ping), r->ping > 0 ? r->ping : 0);
    hud_plist_name_link(sb, r, "red");
    sb_append_esc(sb, r->name);
    hud_plist_clan(sb, r->clan);
    sb_append(sb, "</a></td></td><td class='pListActions'>"); // v10's own markup (the stray </td> included)
    if (kick || host)
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton kick' onclick='punishPopup(\"%d\")'>"
                       "<span class='takeAction material-icons'>construction</span></span>", r->uid);
    sb_append(sb, "</td></tr>");
}

static void hud_plist_row(StrBuf *sb, const Client *client, const PlistRow *r, const int scenario) {
    int dev = 0, kick = 0, host = 0;
    hud_plist_staff(client, &dev, &kick, &host);
    sb_append(sb, "<tr><td class='pListName'>");
    hud_plist_focus(sb, r);
    if (r->host) sb_append(sb, "<i class='material-icons' style='font-size:25px'>stars</i>"); // iíïïiìï == id: the lobby's host
    sb_appendf(sb, "<span class='pListPing material-icons' style='color:%s' title='%dms'>signal_cellular_alt</span>", hud_plist_ping_color(r->ping), r->ping > 0 ? r->ping : 0);
    hud_plist_name_link(sb, r, r->hacker ? "red" : "");
    sb_append_esc(sb, r->name);
    hud_plist_clan(sb, r->clan);
    sb_append(sb, "</a>");
    if (r->speaking) sb_append(sb, "<span class='pListVoice material-icons'>volume_up</span>");
    sb_append(sb, "</td><td class='pListActions'>");
    if (client && client->game.mode && client->game.mode->config.can_trade) // "Trade Player" (deob-10.0.3.js:250341, trade_ui.c)
        sb_appendf(sb, "<span onmouseenter='playTick()' title='Trade Player' class='punishButton' onclick='requestTrade(\"%d\", this)'>"
                       "<span class='takeAction material-icons'>store</span></span>", r->uid);
    if (r->account_id > 0 || r->level >= 1) { // level >= 1: the buttons show mutedChat / VoiceAccountIds
        const int chat_muted = scenario ? r->chat_muted : social_chat_muted(r->account_id);
        const int voice_muted = scenario ? r->voice_muted : social_voice_muted(r->account_id);
        sb_appendf(sb, "<span title='Chat mute/unmute' onmouseenter='playTick()' class='muteUserBtn material-icons' onclick='muteUser(this, `%d`, 0)'>%s</span>",
                   r->uid, chat_muted ? "speaker_notes_off" : "chat");
        sb_appendf(sb, "<span title='Voice mute/unmute' onmouseenter='playTick()' class='muteUserBtn material-icons' onclick='muteUser(this, `%d`, 1)'>%s</span>",
                   r->uid, voice_muted ? "voice_over_off" : "record_voice_over");
    }
    if (hud_votekick_kpd_row_allowed(client)) {
        sb_append(sb, "<span onmouseenter='playTick()' class='punishButton kdf' onclick='confirmPolice(`");
        sb_append_esc(sb, r->raw);
        sb_appendf(sb, "`,`%d`)'><img src='./img/police.png' style='height:25px;vertical-align:middle;margin-top:-6px'></span>", r->uid);
    }
    if (hud_votekick_row_allowed(client, r->raw, 1))
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton vote' onclick='kickVote(\"%d\")'>Votekick</span>", r->uid);
    if (dev) sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton kill' onclick='punishPlayer(\"%d\", 3)'>Kill</span>", r->uid);
    if (dev) { // account.canTeleport: staff (the host teleports with /tp and /bring)
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton tp2' onclick='punishPlayer(\"%d\", 4)'>TP2</span>", r->uid);
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton tpme' onclick='punishPlayer(\"%d\", 5)'>TPME</span>", r->uid);
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton tpme' onclick='punishPlayer(\"%d\", 6)'>FREEZE</span>", r->uid);
    }
    if (kick || host) // isHost || account.canGlobalKick / canSilentKick / canGlobalBan / canGlobalFlag
        sb_appendf(sb, "<span onmouseenter='playTick()' class='punishButton kick' onclick='punishPopup(\"%d\")'>"
                       "<span class='takeAction material-icons'>construction</span></span>", r->uid);
    sb_append(sb, "</td></tr>");
}

static void hud_plist_row_json(PlistRow *r, const cJSON *o) {
    memset(r, 0, sizeof(*r));
    const cJSON *v;
    r->uid = cJSON_IsNumber(v = cJSON_GetObjectItem(o, "uid")) ? v->valueint : 0;
    hud_plist_set_names(r, r->uid, 0, cJSON_IsString(v = cJSON_GetObjectItem(o, "name")) ? v->valuestring : "");
    snprintf(r->clan, sizeof(r->clan), "%s", cJSON_IsString(v = cJSON_GetObjectItem(o, "clan")) ? v->valuestring : "");
    r->ping = cJSON_IsNumber(v = cJSON_GetObjectItem(o, "ping")) ? v->valueint : 0;
    r->account_id = cJSON_IsNumber(v = cJSON_GetObjectItem(o, "account")) ? v->valueint : 0;
    r->level = cJSON_IsNumber(v = cJSON_GetObjectItem(o, "level")) ? v->valueint : r->account_id > 0;
    r->hacker = cJSON_IsTrue(cJSON_GetObjectItem(o, "hacker"));
    r->host = cJSON_IsTrue(cJSON_GetObjectItem(o, "host"));
    r->speaking = cJSON_IsTrue(cJSON_GetObjectItem(o, "speaking"));
    r->chat_muted = cJSON_IsTrue(cJSON_GetObjectItem(o, "chatMuted"));
    r->voice_muted = cJSON_IsTrue(cJSON_GetObjectItem(o, "voiceMuted"));
}

static void hud_plist_row_of(const Client *client, const Player *p, PlistRow *row) {
    const NetPlayerInfoPacket *info = player_accounts_get(p->uid);
    memset(row, 0, sizeof(*row));
    row->uid = p->uid;
    hud_plist_set_names(row, p->uid, p == client->me, hud_raw_player_name(client, p));
    if (info && info->account_id > 0) snprintf(row->clan, sizeof(row->clan), "%s", info->clan);
    row->ping = p->ping;
    row->account_id = info ? info->account_id : 0;
    row->level = info ? info->level : 0;
    row->hacker = info && (info->flags & NET_PLAYER_INFO_HACKER);
    row->host = info && (info->flags & NET_PLAYER_INFO_HOST);
    row->speaking = voice_is_speaking(p->name);
}

static char *hud_plist_rows(void) {
    const Client *client = menu_ui()->client;
    const size_t count = client && client->game.players ? client->game.player_count : 0;
    StrBuf sb = {0};
    // overflow-y: auto, not scroll: the bar shows only while the rows overflow the list
    sb_append(&sb, "<table class='pListTable' style='margin-top: 8px;overflow-y: auto;height: calc(100% - 75px);'><tbody>");
    // isLobbyHost: this client runs the game (offline / hosted), like menu_ui.c's idle kick
    const int remote = client && client->net_connected && !client->offline && !client->game.is_local;
    const char *host = client ? client->net_address : "";
    // config.isProd (game.deob.js:16406: the page is not served from 127.0.0.1 / localhost / 192.168.*):
    // an official game is krunker.io's own, always prod there, so our player is only the first row
    const int prod = account_backend() == ACCOUNT_BACKEND_KRUNKER ||
                     (remote && host[0] && strcmp(host, "127.0.0.1") && strcmp(host, "localhost") && strncmp(host, "192.168.", 8));
    const Player *me = client ? client->me : NULL;
    const cJSON *scenario = hud_votekick_override(); // --render-scenario state.playerList
    int dev = 0, kick = 0, is_host = 0;
    hud_plist_staff(client, &dev, &kick, &is_host);
    PlistRow row;
    // the K.P.D officer's suspect first (kpdData.sus; a scenario row with "sus": true)
    int sus = hud_votekick_kpd_sus(client);
    if (scenario) {
        const cJSON *o;
        sus = -1;
        cJSON_ArrayForEach(o, scenario) {
            if (!cJSON_IsTrue(cJSON_GetObjectItem(o, "sus"))) continue;
            hud_plist_row_json(&row, o);
            sus = row.uid;
            hud_plist_suspect_row(&sb, client, &row);
            break;
        }
    } else if (sus >= 0) {
        const Player *p = NULL;
        for (size_t i = 0; i < count && !p; i++) {
            if (client->game.players[i] && client->game.players[i]->uid == sus) p = client->game.players[i];
        }
        if (p) {
            hud_plist_row_of(client, p, &row);
            hud_plist_suspect_row(&sb, client, &row);
        } else sus = -1;
    }
    if (me || scenario) {
        sb_append(&sb, "<tr><td class='pListName'>");
        if (is_host) sb_append(&sb, "<i class='material-icons' style='font-size:25px'>stars</i>"); // isHost
        const NetPlayerInfoPacket *info = me ? player_accounts_get(me->uid) : NULL;
        const AccountInfo *acc = active_account();
        // the local row is the account's alias when signed in (v10 Game.players alias of the account)
        char own[PLAYER_NAME_SIZE];
        sb_append_esc(&sb, acc ? player_names_account(acc->name) : me ? hud_player_name(client, me, own, sizeof(own)) : client ? player_names_account(client->menu_name) : "");
        hud_plist_clan(&sb, info && info->account_id > 0 ? info->clan : acc ? acc->clan : NULL);
        sb_append(&sb, "</td><td class='pListActions'>");
        if (spectate_active()) sb_append(&sb, "<span onmouseenter='playTick()' title='Clear Focus' class='punishButton kick' onclick='clearFocus()'>Clear Focus</span>");
        if (kick || is_host) // Fd || canGlobalKick: punishPlayer(null, 2) (deob-10.0.7.js:264659)
            sb_append(&sb, "<span onmouseenter='playTick()' class='punishButton kick' onclick='punishPlayer(null, 2)'>Kick Spec</span>");
        if (dev && me) sb_appendf(&sb, "<span onmouseenter='playTick()' class='punishButton kill' onclick='punishPlayer(\"%d\", 3)'>Kill</span>", me->uid);
        if (dev) sb_append(&sb, "<span onmouseenter='playTick()' class='punishButton tpall' onclick='punishPlayer(null, 9)'>TPAll</span>");
        // isDev: the Bot Debugging popup (deob-10.0.7.js:221123)
        if (dev) sb_append(&sb, "<span onmouseenter='playTick()' class='punishButton kick' onclick='botsPopup();'><span class='takeAction material-icons'>smart_toy</span></span>");
        sb_append(&sb, "</td></tr>");
    }
    if (scenario) {
        const cJSON *o;
        cJSON_ArrayForEach(o, scenario) {
            hud_plist_row_json(&row, o);
            if (row.uid != sus && hud_plist_matches(&row)) hud_plist_row(&sb, client, &row, 1);
        }
    }
    const int bots_as_ai = client && client->game.mode && client->game.mode->config.bots_as_ai;
    for (size_t i = 0; !scenario && i < count; i++) {
        const Player *p = client->game.players[i];
        if (!p || (prod && p == me)) continue; // Game.players.list.filter(ho => !config.isProd || !ho.isYou)
        if (p->uid == sus || (p->is_bot && bots_as_ai)) continue; // the suspect's row is above; botsAsAI: bots are AIs
        hud_plist_row_of(client, p, &row);
        if (!hud_plist_matches(&row)) continue;
        hud_plist_row(&sb, client, &row, 0);
    }
    sb_append(&sb, "</tbody></table>");
    return sb_finish(&sb);
}

// The alias of player `uid` (Game.players.findById(id).alias), NULL when not in the game
static const char *hud_plist_alias(const int uid);
// The name of player `uid` as a popup shows it (Hide player names); hud_plist_alias is the server's
static const char *hud_plist_shown_alias(const int uid, char *out, const size_t size) {
    const Client *client = menu_ui()->client;
    for (size_t i = 0; client && client->game.players && i < client->game.player_count; i++) {
        const Player *p = client->game.players[i];
        if (p && p->uid == uid) return hud_player_name(client, p, out, size);
    }
    const char *alias = hud_plist_alias(uid);
    return alias ? player_names_shown(uid, 0, alias, out, size) : NULL;
}

static const char *hud_plist_alias(const int uid) {
    const Client *client = menu_ui()->client;
    for (size_t i = 0; client && client->game.players && i < client->game.player_count; i++) {
        const Player *p = client->game.players[i];
        if (p && p->uid == uid) return hud_raw_player_name(client, p); // the server's alias: the actions take it
    }
    // --render-scenario state.playerList stands in for the lobby's players (their rows have no Game.players entry)
    const cJSON *scenario = hud_votekick_override();
    const cJSON *o;
    cJSON_ArrayForEach(o, scenario) {
        const cJSON *id = cJSON_GetObjectItem(o, "uid"), *name = cJSON_GetObjectItem(o, "name");
        if (cJSON_IsNumber(id) && id->valueint == uid && cJSON_IsString(name)) return name->valuestring;
    }
    return NULL;
}

char *hud_ui_player_list_html(void) {
    const Client *client = menu_ui()->client;
    const size_t count = client && client->game.players ? client->game.player_count : 0;
    size_t listed = 0;
    for (size_t i = 0; i < count; i++) listed += client->game.players[i] != NULL;
    // --render-scenario state.playerList stands in for the lobby's players: v10's list.length counts them
    const cJSON *scenario = hud_votekick_override();
    if (scenario) listed = (size_t) cJSON_GetArraySize(scenario) + 1; // + the local player's row
    StrBuf sb = {0};
    if (listed) {
        sb_appendf(&sb, "<div id='playerSearchH' class='setHed'>%s [%zu]<div id='plySearchH'><input id='plySearch' type='text' ",
                   I18N("windows.players.header", "Player List"), listed);
        if (g_plist_search[0]) {
            sb_append(&sb, "value='");
            sb_append_esc(&sb, g_plist_search);
            sb_append(&sb, "' ");
        }
        sb_append(&sb, "placeholder='Search Player' oninput='windows[22].searchPlayers(this)'></div></div>");
    } else {
        sb_appendf(&sb, "<div style='margin-top:0px;' class='setHed'><center>%s<center></div>", I18N("windows.players.none", "No players currently..."));
    }
    char *rows = hud_plist_rows();
    sb_append(&sb, "<div id='playerListH'>");
    sb_append(&sb, rows);
    sb_append(&sb, "</div>");
    free(rows);
    return sb_finish(&sb);
}

// FNV-1a over the board markup: rewrite #leaderContainerD only when it changed.
static unsigned hud_hash(const char *text) {
    unsigned h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *) text; *p; p++) h = (h ^ *p) * 16777619u;
    return h;
}

static int hud_feed_in_chat(void);

// (tmp.streamMode || tmp.chatFilter) && filter.clean(text) (deob-10.0.7.js:228050, :228087): Settings > Chat
// "Chat Filter" or streamer mode. 0 when the Filter would throw (no word character: v10 drops the line).
static int hud_chat_filtered(const char *in, char *out, const size_t size) {
    const ClientRenderSettings *rs = client_render_settings();
    if (!rs->stream_mode && !rs->chat_filter) {
        snprintf(out, size, "%s", in ? in : "");
        return 1;
    }
    if (!in || !in[0]) { // iîiííií(text) ? clean(text) : ""
        out[0] = 0;
        return 1;
    }
    return chat_filter_clean(in, out, size);
}

// One kill-feed name (deob-10.0.7.js:227507-227508): "You" in #fff, else the alias (scrambled in streamer mode)
// in #9eeb56 for the local team, else #eb5656, then " [clan]" in getClanCol(clan, "#fff") with the new scoreboard
// (leaderType 1). The Filter cleans the whole span (:228087): its markup words are never on the list, so cleaning
// the name and the clan alone gives the same text.
static void hud_feed_name_span(char *out, const size_t size, size_t *len, const char *name, const int is_you, const int is_ally,
                               const char *clan) {
    if (is_you) {
        hb_append(out, size, len, "<span style='color:" FEED_COLOR_YOU "'>You</span>");
        return;
    }
    hb_append(out, size, len, "<span style='color:%s'>", is_ally ? FEED_COLOR_ALLY : FEED_COLOR_ENEMY);
    char shown[PLAYER_NAME_SIZE], clean[PLAYER_NAME_SIZE * 2];
    const char *alias = streamer_name(name, shown, sizeof(shown)); // fixStr(streamMode ? scrambleS(alias) : alias)
    hb_append_fixed(out, size, len, hud_chat_filtered(alias, clean, sizeof(clean)) ? clean : alias);
    if (clan && clan[0] && !hud_feed_in_chat()) { // leaderType 1
        char cc[32];
        if (!hud_chat_filtered(clan, cc, sizeof(cc))) snprintf(cc, sizeof(cc), "%s", clan);
        hb_append_clan(out, size, len, cc, "#fff");
    }
    hb_append(out, size, len, "</span>");
}

// v7 weaponConfig icnPad by icon (src/data/weapons.js; margin-right of the .weaponChatIcon);
// icon_0 is the Combat Knife, a melee weapon: f2024 shows the killer's melee skin icon
// (default knife = melee icon_0, vA653[0] = 5 px) as .meleeChatIcon instead.
static const struct {
    const char *icon;
    int pad;
} FEED_ICON_PAD[] = {
    {"icon_1", 9}, {"icon_2", 5}, {"icon_3", -15}, {"icon_4", 0}, {"icon_5", -10}, {"icon_6", 10}, {"icon_7", 10},
    {"icon_8", 10}, {"icon_9", 10}, {"icon_10", -4}, {"icon_11", -10}, {"icon_12", -8}, {"icon_14", 9},
    {"icon_15", 9}, {"icon_16", 10}, {"icon_17", -10}, {"icon_18", 9}, {"icon_19", 5}, {"icon_20", 9},
    {"icon_21", -10}, {"icon_22", -10}, {"icon_23", 10}, {"icon_24", -15}, {"icon_25", -15}, {"icon_26", 10},
    {"icon_27", 10}, {"icon_28", -4}, {"icon_29", 9},
    {"icon_30", 9}, {"icon_31", 10}, // v10.0.2 Boulder / Compressor icnPad (v10:101851, 101940)
};
#define FEED_MELEE_ICON "icon_0"

static int hud_feed_icon_pad(const char *icon) {
    for (size_t i = 0; i < sizeof(FEED_ICON_PAD) / sizeof(FEED_ICON_PAD[0]); i++) {
        if (!strcmp(FEED_ICON_PAD[i].icon, icon)) return FEED_ICON_PAD[i].pad;
    }
    return 0; // gC.icnPad || 0
}

// f2024: "<div class='killfeedItem'><span class='killfeedMsg'>" in #killFeed; with Old
// Scoreboard (`chat`) "<div class='chatItem[ chatTextOutline]'[ style='background-color:
// rgba(0, 0, 0, op)']><span class='chatMsg'>" (chatTextOutline / chatBGOp).
static void hud_feed_open(char *out, const size_t size, size_t *len, const int chat) {
    const ClientRenderSettings *rs = client_render_settings();
    if (!chat) {
        hb_append(out, size, len, "<div class='killfeedItem'><span class='killfeedMsg'>");
        return;
    }
    hb_append(out, size, len, "<div class='chatItem%s'", rs->chat_text_outline ? " chatTextOutline" : "");
    if (fabsf(rs->chat_bg_opacity - CHAT_BG_OPACITY_DEFAULT) > 1e-4f)
        hb_append(out, size, len, " style='background-color: rgba(0, 0, 0, %g)'", (double) rs->chat_bg_opacity);
    hb_append(out, size, len, "><span class='chatMsg'>");
}

// v10.0.7's melee kill-feed margin by melee skin id (iïïiìîï, deob-10.0.7.js:228069): margin-right of the
// .meleeChatIcon; an id past the table is "undefinedpx" there (an invalid value: no margin)
static const int FEED_MELEE_PADS[] = {5, -10, 5, -7, 2, 5, 0, 2, 6, 6, 7, 5, 5, 0, -8, 10, 0, -6, 7, -28, -28, 5, 5, -5, 5, 5, 5, 5};

// iìïìîîï(killer, info, killerHtml, victimHtml) (deob-10.0.7.js:228070-228127): inner markup of a kill row. A self
// kill has no killer name (hC = ""): only the weapon and the victim. The weapon slot is the streak's icon (info.stk,
// "package/<pkg>" for stk 1 with a pkg), the fists (info.fs), the killer's melee skin icon (a melee weapon; info.pj
// adds the thrown icon first) or the weapon's; info.wb then info.hs follow whatever the slot holds.
static void hud_feed_row_html(const int chat, const HudFeedKill *k, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    hud_feed_open(out, size, &len, chat);
    if (k->killer || k->killer_is_you) hud_feed_name_span(out, size, &len, k->killer ? k->killer : "", k->killer_is_you, k->killer_ally, k->killer_clan);
    const char *icon = k->weapon_icon;
    if (k->streak >= 0) { // info.stk != null: <img class='streakChatIcon' src='/img/streaks/<stk>.png' />
        if (k->streak == 1 && k->package > 0) // `stk == 1 && pkg` (a pkg 0 is falsy)
            hb_append(out, size, &len, "<img class='streakChatIcon' src='img/streaks/package/%d.png' />", k->package);
        else
            hb_append(out, size, &len, "<img class='streakChatIcon' src='img/streaks/%d.png' />", k->streak);
    } else if (k->flags & HUD_FEED_FISTS) { // info.fs: the fists icon instead of the weapon's
        hb_append(out, size, &len, "<img class='fistChatIcon' src='textures/weapons/icon_0.png' />");
    } else if (k->melee) {
        if (k->flags & HUD_FEED_THROWN) hb_append(out, size, &len, "<img class='thrownChatIcon' src='./img/thrown_0.png'>"); // info.pj
        const int id = k->melee_skin_id > 0 ? k->melee_skin_id : 0;
        const int pads = (int) (sizeof(FEED_MELEE_PADS) / sizeof(FEED_MELEE_PADS[0]));
        if (id < pads) hb_append(out, size, &len, "<img style='opacity:0.7;margin-right:%dpx;' class='meleeChatIcon' ", FEED_MELEE_PADS[id]);
        else hb_append(out, size, &len, "<img style='opacity:0.7;margin-right:undefinedpx;' class='meleeChatIcon' ");
        hb_append(out, size, &len, "src='textures/melee/icon_%d.png' />", id);
    } else if (icon && icon[0]) {
        hb_append(out, size, &len, "<img style='opacity:0.7;margin-right:%dpx;' class='weaponChatIcon' src='textures/weapons/",
                  k->weapon_pad != INT_MIN ? k->weapon_pad : hud_feed_icon_pad(icon));
        hb_append_escaped(out, size, &len, icon);
        hb_append(out, size, &len, ".png' />");
    } else {
        hb_append(out, size, &len, " "); // unknown weapon (no weaponConfig icon): keep the names apart
    }
    // after any icon: info.wb, then info.hs (deob-10.0.7.js:228122-228123)
    if (k->flags & HUD_FEED_WALLBANG) hb_append(out, size, &len, "<img class='headShotChatIcon' src='./img/wallbang_0.png'>");
    if (k->headshot) hb_append(out, size, &len, "<img class='headShotChatIcon' src='./img/headshot_0.png'>");
    hud_feed_name_span(out, size, &len, k->victim ? k->victim : "", k->victim_is_you, k->victim_ally, k->victim_clan);
    hb_append(out, size, &len, "</span></div><br>");
}

// The suicide row (no killer): iìïìîîï(null, null, null, victim + " committed " + fixStr(suicide)) (:227509).
static void hud_feed_suicide_html(const int chat, const HudFeedKill *k, const char *what, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    hud_feed_open(out, size, &len, chat);
    hud_feed_name_span(out, size, &len, k->victim ? k->victim : "", k->victim_is_you, k->victim_ally, k->victim_clan);
    hb_append(out, size, &len, " committed ");
    hb_append_fixed(out, size, &len, what);
    hb_append(out, size, &len, "</span></div><br>");
}

// UI.updateCrosshair size: max(58, spread * 1.1 * crosshairScale).
static double hud_cross_size(const int spread, const double ui_height) {
    const double size = (double) spread * CROSS_MLT * (ui_height > 0.0 ? ui_height : UI_DEFAULT_HEIGHT) / UI_DESIGN_HEIGHT;
    return size > CROSS_MIN ? size : CROSS_MIN;
}

/* ------------------------------------------------------------ dom helpers */

static void dom_display(const char *id, const char *value) {
    const HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_display(el, value);
}

static void dom_text(const char *id, const char *value) {
    const HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_text(el, value);
}

static void dom_text_int(const char *id, const int value) {
    char text[16];
    snprintf(text, sizeof(text), "%d", value);
    dom_text(id, text);
}

static void dom_style(const char *id, const char *prop, const char *value) {
    const HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_style(el, prop, value);
}

/* ------------------------------------------------------------ value sources */

static int hud_in_game(const Client *client) {
    return client->in_game && client->me && client->me->active;
}

static int hud_connected(const Client *client) {
    return client->game.is_local || client->offline || client->net_connected;
}

static const char *hud_map_name(const Client *client) {
    if (!client->game.map || !client->game.map->raw_data) return "";
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(client->game.map->raw_data, "name");
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

// Only FFA is wired up as a mode so far.
// The running mode's display name (GameMode config, same source as the menu's top bar).
static const char *hud_mode_name(const Client *client) {
    if (!client->game.mode) return "";
    return client->game.mode->config.name ? client->game.mode->config.name : "";
}

// Krunker shows the server's match clock as "MM:SS" (utils.getTime): the round clock
// from the server (TIMER) once one arrived, else the configured match length.
static void hud_timer(const Client *client, char *out, const size_t size) {
    if (client->net_round_seconds >= 0) {
        hud_timer_text(client->net_round_seconds, out, size);
        return;
    }
    hud_timer_text(client->game.config.game_time > 0 ? client->game.config.game_time * 60 : 0, out, size);
}

// reloadUIAnim (deob-10.0.7.js:174660): ammoHolder background-size = max(reloadTimer / (reload * (reSpd || 1) *
// attributes.reload * (perk 2 ? 0.5 : 1) * (isKranked ? bonuses.reload : 1) * (mode.reloadMlt ?? 1)) * 100, 0),
// rounded: the same product players.reload started the timer with (shared/src/player.c player_reload).
static int hud_reload_percent(const Player *me, const Game *game) {
    if (!me->weapon || me->reload_timer <= 0.0f || me->weapon->reload_time <= 0.0f) return 0;

    const float reload_speed = game->config.reload_speed > 0.0f ? game->config.reload_speed : 1.0f;
    const float full = me->weapon->reload_time * reload_speed * player_attr_reload(me) * mode_reload_mlt(game, me);
    if (full <= 0.0f) return 0;
    const float progress = me->reload_timer / full;

    return (int) lroundf(CLAMP(progress, 0.0f, 1.0f) * 100.0f);
}

// Krunker player.spread: max(minSpread, (weapon.spread - crouch term + recoil term +
// spreadPlus) * aimVal) with aimVal 1 = hip, 0 = aimed. shared/src/player.c does
// not update Player.spread yet (TODO there), so the resting part of the formula is
// evaluated here; the movement/recoil terms follow once player.c tracks them.
static float hud_spread(const Player *me) {
    const Weapon *weapon = me->weapon;
    if (!weapon || weapon->no_spread) return 0.0f;
    if (me->spread > 0.0f) return me->spread;

    const float hip = 1.0f - CLAMP(me->aim_val, 0.0f, 1.0f);
    return fmaxf(weapon->min_spread, weapon->spread * hip);
}

// The skin a loadout slot wears (players.js getSkinForLoadout(slot), the melee skin on the melee
// weapon): player.skins matched to the slot's weapon, the rule player_mesh.c player_slot_skin uses
// for the model. NULL when none.
static const ViewerSkin *hud_slot_skin(const Player *me, const int slot, const Weapon *weapon) {
    if (!weapon) return NULL;
    if (weapon->melee) {
        const ViewerSkin *skin = viewer_skin(me->skins.melee);
        return skin && skin->type == 3 ? skin : NULL;
    }
    const ViewerSkin *skin = viewer_skin(slot == 0 ? me->skins.primary : slot == 1 ? me->skins.secondary : -1);
    return skin && skin->type == 0 && me->loadout && skin->weapon - 1 == me->loadout[slot] ? skin : NULL;
}

// The store index a weapon slot wears (getSkinForLoadout's match / meleeIndex), -1 none.
static int hud_slot_store(const Player *me, const int slot, const Weapon *weapon) {
    if (!me || !weapon) return -1;
    if (weapon->melee) return me->skins.melee;
    if (slot == 0) return me->skins.primary;
    if (slot == 1) return me->skins.secondary;
    return -1;
}

// The copy that slot names ("<copyId>#<index>"): the menu preview's saved pick, else the ENT's
// (player_mesh.c player_own_copy). 0 = a plain index, which has no m.name.
static int hud_slot_copy(const Player *me, const int store) {
    if (!me || store < 0) return 0;
    if (me->own_copies) return ui_loadout_worn_copy(store);
    if (me->is_you) return net_skin_copy_id_of(ui_loadout_ent_copies(), -1, store);
    return 0;
}

// The match's NET_EXT_KN_SKIN_META name, else the local account's copy. Spectators have the
// extension and not the other player's account.
static void hud_slot_nametag(char *out, const size_t n, const Player *me, const int store) {
    if (!out || n < 2) return;
    out[0] = 0;
    SkinCopyMeta meta;
    if (me && store >= 0 && skin_meta_of(me->uid, store, &meta) && meta.name[0]) {
        snprintf(out, n, "%s", meta.name);
        return;
    }
    if (me) ui_loadout_copy_name(store, hud_slot_copy(me, store), out, n);
}

static void hud_loadout(const Player *me, HudUiExtra *extra) {
    const Game *game = me->game;
    const size_t weapon_count = game->weapon_count ? game->weapon_count : rules_weapon_count();
    const Weapon **weapons = game->weapons ? (const Weapon**) game->weapons : (const Weapon**) rules_weapons();

    extra->loadout_size = 0;
    extra->loadout_index = me->loadout_index;
    extra->can_throw = me->can_throw;
    memset(extra->nametag, 0, sizeof extra->nametag);
    const ViewerSkin *melee = viewer_skin(me->skins.melee);
    extra->melee_icon = melee && melee->type == 3 && melee->id > 0 ? melee->id : 0;
    extra->loadout_base = player_loadout_base(me);
    const int shown = extra->loadout_base < me->loadout_size ? HUD_UI_LOADOUT_ALL : HUD_UI_LOADOUT_MAX; // every slot with extras
    for (int i = 0; i < me->loadout_size && i < shown; i++) {
        const int id = me->loadout ? me->loadout[i] : -1;
        const Weapon *weapon = id >= 0 && (size_t) id < weapon_count ? weapons[id] : NULL;
        extra->skin[extra->loadout_size] = hud_slot_skin(me, i, weapon);
        hud_slot_nametag(extra->nametag[extra->loadout_size], HUD_NAMETAG_LEN, me, hud_slot_store(me, i, weapon));
        extra->loadout[extra->loadout_size++] = weapon;
    }
}

static int hud_scoreboard_key(const Client *client) {
    // Krunker shows #newLeaderDisplay while sBoardKey (Tab by default) is held; the
    // keybinds (ui_controls.c) track the rebindable key and ignore it while typing in chat.
    return client->window && !html_ui_is_menu_open() && ui_controls_scoreboard_held();
}

static int hud_ammo(const Player *me) {
    if (!me->ammo || me->loadout_index < 0 || me->loadout_index >= me->loadout_size) return 0;
    return (int) me->ammo[me->loadout_index];
}

static int hud_health_segments(const Client *client, const Player *me) {
    const Game *game = &client->game;
    const ClassConfig *class = game->classes && me->class_index >= 0 && (size_t) me->class_index < game->class_count ? &game->classes[me->class_index] : NULL;
    return class && class->health_segments > 0 ? class->health_segments : 1;
}

// v10.js:221350 gameLoop: currentFps = frames in the last 1000 ms (sliding window, counted by
// client_render_fps), and ingameFPS is rewritten once `now - last >= tmp.fpsRate` (ms, default 100).
static void hud_sample_fps(HtmlHudState *hud, const double now, int *changed) {
    const double interval = client_render_settings()->fps_rate / 1000.0;
    if (hud->fps_window_start > 0.0 && now - hud->fps_window_start < interval) return;
    const int fps = client_render_fps();
    if (!fps) return; // `currentFps &&`
    hud->fps_window_start = now;
    if (fps != hud->fps) *changed = 1;
    hud->fps = fps;
}

/* ------------------------------------------------------------ crosshair / hit marker */

static void on_ui_base_resize(const HtmlElem base, void *user) {
    (void) user;
    g_hud_ui.ui_height = html_dom_offset_height(base);
    g_hud_ui.cross_dirty = 1;
}

// #uiBase is scaled to fit the viewport (menu scaleBase); its layout height is what
// Krunker's overlay canvas math works in.
static float hud_ui_height(void) {
    const HtmlElem base = html_dom_by_id("uiBase");
    char text[32];
    float height = 0.0f;

    if (base && html_dom_get_style(base, "height", text, sizeof(text)) > 0) height = strtof(text, NULL);
    if (base && height <= 0.0f) height = html_dom_offset_height(base);
    return height > 0.0f ? height : (float) UI_DEFAULT_HEIGHT;
}

static HtmlElem hud_ensure_part(HtmlElem *cache, const char *id, const char *arm_class, const char *const sides[4]) {
    if (*cache) return *cache;

    HtmlElem el = html_dom_by_id(id);
    if (!el) {
        const HtmlElem host = html_dom_by_id("inGameUI");
        if (!host) return 0;

        el = html_dom_create("div", id);
        for (int i = 0; sides && i < 4; i++) {
            char cls[64];
            snprintf(cls, sizeof(cls), "%s %s-%s", arm_class, arm_class, sides[i]);
            const HtmlElem arm = html_dom_create("div", NULL);
            html_dom_set_attr(arm, "class", cls);
            html_dom_append(el, arm);
        }
        html_dom_append(host, el);
    }
    *cache = el;
    return el;
}

// #knCrosshair; its layers are (re)built by hud_crosshair_build() from the settings.
// It is a child of #uiBase, not #inGameUI: v10 draws it on the overlay canvas, which stays up when
// ESC opens the menu (the HUD holders hide). A child of #inGameUI would hide with that parent.
static HtmlElem hud_ensure_crosshair(void) {
    if (g_hud_ui.crosshair) return g_hud_ui.crosshair;
    HtmlElem el = html_dom_by_id("knCrosshair");
    if (!el) {
        const HtmlElem host = html_dom_by_id("uiBase");
        if (!host) return 0;
        el = html_dom_create("div", "knCrosshair");
        html_dom_append(host, el);
    }
    g_hud_ui.crosshair = el;
    return el;
}

static HtmlElem hud_ensure_hitmarker(void) {
    static const char *const sides[4] = {"t", "b", "l", "r"};
    return hud_ensure_part(&g_hud_ui.hitmarker, "knHitmarker", "knHitBar", sides);
}

// "#rgb" / "#rrggbb" -> r, g, b (aU.hexToRGB); 0 when `hex` is something else.
static int hud_hex_rgb(const char *hex, int rgb[3]) {
    if (!hex || hex[0] != '#') return 0;
    const size_t n = strlen(hex + 1);
    unsigned v[6];
    for (size_t i = 0; i < n && i < 6; i++) {
        const char c = hex[1 + i];
        if (c >= '0' && c <= '9') v[i] = (unsigned) (c - '0');
        else if (c >= 'a' && c <= 'f') v[i] = (unsigned) (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v[i] = (unsigned) (c - 'A' + 10);
        else return 0;
    }
    for (int i = 0; i < 3; i++) {
        if (n == 3) rgb[i] = (int) (v[i] * 17);
        else if (n == 6) rgb[i] = (int) (v[2 * i] * 16 + v[2 * i + 1]);
        else return 0;
    }
    return 1;
}

// A colour setting as a CSS colour with `alpha` (the overlay's globalAlpha *= 0.5 shadow).
static void hud_css_color(const char *hex, const double alpha, char *out, const size_t size) {
    int rgb[3];
    if (hud_hex_rgb(hex, rgb)) {
        if (alpha >= 1.0) snprintf(out, size, "rgb(%d,%d,%d)", rgb[0], rgb[1], rgb[2]);
        else snprintf(out, size, "rgba(%d,%d,%d,%g)", rgb[0], rgb[1], rgb[2], alpha);
        return;
    }
    size_t len = 0;
    out[0] = 0;
    hb_append_escaped(out, size, &len, hex && hex[0] ? hex : "#fff");
}

// One filled rect (overlay px, relative to the screen centre).
static void hud_cross_rect(char *out, const size_t size, size_t *len, const double x, const double y, const double w, const double h, const char *color) {
    hb_append(out, size, len, "<div style='position:absolute;left:%gpx;top:%gpx;width:%gpx;height:%gpx;background-color:%s'></div>", x, y, w, h, color);
}

// One stroked or filled square/ellipse of half-size `r` (canvas stroke centred on the path).
static void hud_cross_shape(char *out, const size_t size, size_t *len, const double r, const double line, const int ellipse, const int fill, const char *color) {
    const char *radius = ellipse ? "border-radius:50%;" : "";
    if (fill) {
        hb_append(out, size, len, "<div style='position:absolute;left:%gpx;top:%gpx;width:%gpx;height:%gpx;%sbackground-color:%s'></div>",
            -r, -r, 2.0 * r, 2.0 * r, radius, color);
        return;
    }
    const double outer = r + line / 2.0;
    hb_append(out, size, len, "<div style='position:absolute;box-sizing:border-box;left:%gpx;top:%gpx;width:%gpx;height:%gpx;%sborder:%gpx solid %s'></div>",
        -outer, -outer, 2.0 * outer, 2.0 * outer, radius, line, color);
}

// game-overlay ao(): one precision-crosshair bar (or the dot) with the optional shadow stroke
// (canvas lineWidth `sw` centred on the edge -> an sw px border on a box sw px larger).
static void hud_cross_bar_w(char *out, const size_t size, size_t *len, const double x, const double y, const double w, const double h,
                            const char *color, const char *stroke, const double sw) {
    if (!stroke || sw <= 0.0) {
        hud_cross_rect(out, size, len, x, y, w, h, color);
        return;
    }
    hb_append(out, size, len, "<div style='position:absolute;box-sizing:border-box;left:%gpx;top:%gpx;width:%gpx;height:%gpx;background-color:%s;border:%gpx solid %s'></div>",
        x - sw / 2.0, y - sw / 2.0, w + sw, h + sw, color, sw, stroke);
}

static void hud_cross_bar(char *out, const size_t size, size_t *len, const double x, const double y, const double w, const double h,
                          const char *color, const char *stroke) {
    hud_cross_bar_w(out, size, len, x, y, w, h, color, stroke, 1.0);
}

// Settings the crosshair markup depends on (rebuild when any changes); `throw_cross`: the throwing set.
static void hud_cross_sig(const ClientRenderSettings *rs, const int throw_cross, char *out, const size_t size) {
    if (throw_cross) {
        snprintf(out, size, "M|%d|%d|%s|%s|%s|%s|%s|%g|%g|%g|%g|%g|%g", rs->crosshair_type_m, rs->crosshair_style_m, rs->crosshair_color,
            rs->crosshair_shadow, rs->crosshair_color_m, rs->crosshair_shadow_m, rs->crosshair_image_m, rs->crosshair_image_w_m,
            rs->crosshair_image_h_m, rs->crosshair_shadow_thickness_m, rs->crosshair_thick_m, rs->crosshair_len_m, rs->crosshair_gap_m);
        return;
    }
    snprintf(out, size, "%d|%d|%s|%s|%s|%g|%g|%g|%g|%d|%g|%g", rs->crosshair_type, rs->crosshair_style, rs->crosshair_color,
        rs->crosshair_shadow, rs->crosshair_image, rs->crosshair_shadow_thickness, rs->crosshair_thick,
        rs->crosshair_len, rs->crosshair_gap, rs->crosshair_dot, rs->crosshair_image_w, rs->crosshair_image_h);
}

// An image crosshair centred on the point: drawImage(img, x - w / 2, y - h / 2, w, h) with w = W || its width.
static void hud_cross_image(char *out, const size_t size, size_t *len, const char *src, const float w, const float h) {
    hb_append(out, size, len, "<img style='position:absolute;left:0;top:0;transform:translate(-50%%,-50%%)");
    if (w > 0.0f) hb_append(out, size, len, ";width:%gpx", w);
    if (h > 0.0f) hb_append(out, size, len, ";height:%gpx", h);
    hb_append(out, size, len, "' src='");
    hb_append_escaped(out, size, len, src);
    hb_append(out, size, len, "'>");
}

// The throwing crosshair (v10.js:160506..160545, while fully aimed with an unthrown Combat Knife):
//   1  the crosshairStyleM preset of an() with crosshairThickM / LenM / ShadowThicknessM, in the
//      normal crosshairColor / crosshairShadow (an() reads only those)
//   2  crosshairImageM at crosshairImageWM x HM (0: its own size)
//   3  precision bars (v10.js:160877 _57065 through _57074 with crosshairColorM / ShadowM): the dot,
//      0.8 x LenM arms left / right, 1.5 x LenM up / down (down with GapM + 1), stroked ShadowThicknessM
static void hud_crosshair_build_m(const ClientRenderSettings *rs, char *html, const size_t size, size_t *len) {
    const double bm = rs->crosshair_thick_m, bn = rs->crosshair_len_m, sw = rs->crosshair_shadow_thickness_m;
    char color[64], shadow[64];
    if (rs->crosshair_type_m == 1) {
        hud_css_color(rs->crosshair_color, 1.0, color, sizeof(color));
        hud_css_color(rs->crosshair_shadow, 0.5, shadow, sizeof(shadow));
        const int shadow_on = sw != 0.0f;
        if (rs->crosshair_style_m == 0) {
            if (shadow_on) hud_cross_rect(html, size, len, -bm * 0.5 - 2.0, -bn - 2.0, bm + 4.0, bn * 2.0 + 4.0, shadow);
            hud_cross_rect(html, size, len, -bm * 0.5, -bn, bm, bn * 2.0, color);
            if (shadow_on) hud_cross_rect(html, size, len, -bn - 2.0, -bm / 2.0 - 2.0, bn * 2.0 + 4.0, bm + 4.0, shadow);
            hud_cross_rect(html, size, len, -bn, -bm / 2.0, bn * 2.0, bm, color);
            hud_cross_rect(html, size, len, -bm * 0.5, -bn, bm, bn * 2.0, color);
        } else {
            const int style = rs->crosshair_style_m;
            if (shadow_on) hud_cross_shape(html, size, len, bn + 2.0, bm / 2.0, style == 1 || style == 2, style == 2 || style == 4, shadow);
            hud_cross_shape(html, size, len, bn, bm / 2.0, style == 1 || style == 2, style == 2 || style == 4, color);
        }
    } else if (rs->crosshair_type_m == 2 && rs->crosshair_image_m[0]) {
        hud_cross_image(html, size, len, rs->crosshair_image_m, rs->crosshair_image_w_m, rs->crosshair_image_h_m);
    } else if (rs->crosshair_type_m == 3) {
        hud_css_color(rs->crosshair_color_m, 1.0, color, sizeof(color));
        hud_css_color(rs->crosshair_shadow_m, 1.0, shadow, sizeof(shadow));
        const double m = bm / 10.0 * 19.0, lh = bn * 0.8 / 10.0 * 19.0, lv = bn * 1.5 / 10.0 * 19.0;
        const double gap = rs->crosshair_gap_m * 1.0 + 3.0, gap_down = (rs->crosshair_gap_m + 1.0) * 1.0 + 3.0;
        const char *stroke = sw != 0.0f ? shadow : NULL;
        hud_cross_rect(html, size, len, -m / 2.0, -m / 2.0, m, m, color);                              // the dot: no stroke
        hud_cross_bar_w(html, size, len, m / 2.0 + gap, -m / 2.0, lh, m, color, stroke, sw);           // 90
        hud_cross_bar_w(html, size, len, -(m / 2.0 + gap + lh), -m / 2.0, lh, m, color, stroke, sw);   // -90
        hud_cross_bar_w(html, size, len, -m / 2.0, -(m / 2.0 + gap + lv), m, lv, color, stroke, sw);   // 0
        hud_cross_bar_w(html, size, len, -m / 2.0, m / 2.0 + gap_down, m, lv, color, stroke, sw);      // 180
    }
}

// The overlay's crosshair (91.js, `crosshairType > 0` branch) as DOM layers in #uiBase
// px, centred on #knCrosshair:
//   #knCrossDef  type 1/3: the default four 4x21 bars on the edges of a square of
//                crosshairScale (--kn-cross-size, ui/css/hud.css) with an() shadows
//   #knCrossCus  type 2/3: style 0 cross (bm x 2bn bars), 1 circle, 2 filled circle,
//                3 square, 4 filled square (an(), lineWidth bm / 2); type 4: the image
//                at its natural size; type 5: precision ao() bars (+ dot)
// Colours: crosshairColor; shadows crosshairShadow at 0.5 alpha (an()) or full alpha (ao()),
// drawn only when crosshairShadowThickess is non-zero (the overlay only tests it).
static void hud_crosshair_build(const ClientRenderSettings *rs, const int throw_cross) {
    HudUi *ui = &g_hud_ui;
    const HtmlElem ch = ui->crosshair;
    if (!ch) return;
    if (throw_cross) {
        char html[4096];
        size_t len = 0;
        html[0] = 0;
        hb_append(html, sizeof(html), &len, "<div id='knCrossDef' style='position:absolute;left:0;top:0'></div>"
                                            "<div id='knCrossCus' style='position:absolute;left:0;top:0'>");
        hud_crosshair_build_m(rs, html, sizeof(html), &len);
        hb_append(html, sizeof(html), &len, "</div>");
        html_dom_set_html(ch, html);
        html_dom_set_style(ch, "opacity", "1");
        ui->cross_def = html_dom_by_id("knCrossDef");
        ui->cross_cus = html_dom_by_id("knCrossCus");
        ui->cross_opacity[0] = ui->cross_def_opacity[0] = ui->cross_size[0] = 0;
        return;
    }

    const int type = rs->crosshair_type;
    const int shadow_on = rs->crosshair_shadow_thickness != 0.0f;
    const double bm = rs->crosshair_thick, bn = rs->crosshair_len;
    char color[64], shadow[64], stroke[64], html[4096];
    size_t len = 0;
    html[0] = 0;
    hud_css_color(rs->crosshair_color, 1.0, color, sizeof(color));
    hud_css_color(rs->crosshair_shadow, 0.5, shadow, sizeof(shadow));
    hud_css_color(rs->crosshair_shadow, 1.0, stroke, sizeof(stroke));

    // default bars (type 1, and under the custom layer for type 3)
    hb_append(html, sizeof(html), &len, "<div id='knCrossDef' style='position:absolute;left:0;top:0'>");
    if (type == 1 || type == 3) {
        // crosshairDot (default on): the 6x6 centre square, no shadow stroke (render.js type 1 / 3)
        if (rs->crosshair_dot) hb_append(html, sizeof(html), &len, "<div class='knCrossDot' style='background-color:%s'></div>", color);
        static const char *const sides[4] = {"t", "r", "b", "l"};
        for (int i = 0; i < 4; i++) {
            hb_append(html, sizeof(html), &len, "<div class='knCrossArm knCrossArm-%s' style='background-color:%s;box-shadow:", sides[i], color);
            // v10 strokes its 6x23 bars 1px (ui/css/hud.css)
            if (shadow_on) hb_append(html, sizeof(html), &len, "0 0 0 1px %s'></div>", shadow);
            else hb_append(html, sizeof(html), &len, "none'></div>");
        }
    }
    hb_append(html, sizeof(html), &len, "</div><div id='knCrossCus' style='position:absolute;left:0;top:0'>");
    if (type == 2 || type == 3) {
        const int style = rs->crosshair_style;
        if (style == 0) {
            // an(V, shadow), an(H, shadow), an(V, no shadow)
            if (shadow_on) hud_cross_rect(html, sizeof(html), &len, -bm * 0.5 - 2.0, -bn - 2.0, bm + 4.0, bn * 2.0 + 4.0, shadow);
            hud_cross_rect(html, sizeof(html), &len, -bm * 0.5, -bn, bm, bn * 2.0, color);
            if (shadow_on) hud_cross_rect(html, sizeof(html), &len, -bn - 2.0, -bm / 2.0 - 2.0, bn * 2.0 + 4.0, bm + 4.0, shadow);
            hud_cross_rect(html, sizeof(html), &len, -bn, -bm / 2.0, bn * 2.0, bm, color);
            hud_cross_rect(html, sizeof(html), &len, -bm * 0.5, -bn, bm, bn * 2.0, color);
        } else {
            const int ellipse = style == 1 || style == 2;
            const int fill = style == 2 || style == 4;
            if (shadow_on) hud_cross_shape(html, sizeof(html), &len, bn + 2.0, bm / 2.0, ellipse, fill, shadow);
            hud_cross_shape(html, sizeof(html), &len, bn, bm / 2.0, ellipse, fill, color);
        }
    } else if (type == 4 && rs->crosshair_image[0]) {
        hud_cross_image(html, sizeof(html), &len, rs->crosshair_image, rs->crosshair_image_w, rs->crosshair_image_h); // v10.js:160545
    } else if (type == 5) {
        const double m = bm / 10.0 * 19.0;              // ao(): aq
        const double l = bn / 10.0 * 19.0;              // |ar|
        const double gap = rs->crosshair_gap * 1.0 + 3.0; // as
        const char *bar_stroke = shadow_on ? stroke : NULL;
        if (rs->crosshair_dot) hud_cross_bar(html, sizeof(html), &len, -m / 2.0, -m / 2.0, m, m, color, NULL);
        hud_cross_bar(html, sizeof(html), &len, m / 2.0 + gap, -m / 2.0, l, m, color, bar_stroke);        // 90
        hud_cross_bar(html, sizeof(html), &len, -(m / 2.0 + gap + l), -m / 2.0, l, m, color, bar_stroke); // -90
        hud_cross_bar(html, sizeof(html), &len, -m / 2.0, -(m / 2.0 + gap + l), m, l, color, bar_stroke); // 0
        hud_cross_bar(html, sizeof(html), &len, -m / 2.0, m / 2.0 + gap, m, l, color, bar_stroke);        // 180
    }
    hb_append(html, sizeof(html), &len, "</div>");

    html_dom_set_html(ch, html);
    html_dom_set_style(ch, "opacity", "1");
    ui->cross_def = html_dom_by_id("knCrossDef");
    ui->cross_cus = html_dom_by_id("knCrossCus");
    ui->cross_opacity[0] = 0;
    ui->cross_def_opacity[0] = 0;
    ui->cross_size[0] = 0;
}

static void hud_cross_set_opacity(const HtmlElem el, const double opacity, char *cache, const size_t size) {
    char op[16];
    fmt_opacity(opacity, op, sizeof(op));
    if (el && strcmp(op, cache) != 0) {
        html_dom_set_style(el, "opacity", op);
        snprintf(cache, size, "%s", op);
    }
}

// UI.updateCrosshair(max(58, spread * 1.1 * crosshairScale), aimVal * (inspecting ? 0 : 1) * ... * (reloading ? 0 : 1))
// (index.js LqKL1 call); `reloading` here is "reloading or inspecting":
// the default bars fade with that opacity; the custom layers use it too unless
// crosshairAlways (1) or crosshairUseOpacity (crosshairOpacity) replace it (type > 1).
// The overlay skips the crosshair while #newLeaderDisplay is inline-block.
static void hud_render_crosshair(const HudUiExtra *extra, const int reloading) {
    HudUi *ui = &g_hud_ui;
    const HtmlElem ch = hud_ensure_crosshair();
    if (!ch) return;

    const ClientRenderSettings *rs = client_render_settings();
    char sig[sizeof(ui->cross_sig)];
    hud_cross_sig(rs, extra->throw_cross, sig, sizeof(sig));
    if (strcmp(sig, ui->cross_sig) != 0 || !ui->cross_cus) {
        hud_crosshair_build(rs, extra->throw_cross);
        snprintf(ui->cross_sig, sizeof(ui->cross_sig), "%s", sig);
    }

    if (ui->cross_dirty || ui->ui_height <= 0.0f) {
        ui->ui_height = hud_ui_height();
        ui->cross_dirty = 0;
    }

    const int type = extra->throw_cross ? rs->crosshair_type_m : rs->crosshair_type;
    const double aim = CLAMP(extra->aim_pct, 0, 100) / 100.0;
    double aim_opacity = (1.0 - aim) * (reloading ? 0.0 : 1.0);
    double opacity = aim_opacity;
    if (extra->throw_cross) {
        // the throwing set: alpha 1, or crosshairOpacityM with its switch; no aim / reload fade
        opacity = type > 0 && rs->crosshair_use_opacity_m ? rs->crosshair_opacity_m : 1.0;
        aim_opacity = 0.0;
    } else {
        if (type > 1 && rs->crosshair_always) opacity = 1.0;
        if (type > 1 && rs->crosshair_use_opacity) opacity = rs->crosshair_opacity;
    }
    const int shown = !kn_sdk_client_hide_crosshair() && type > 0 && !extra->scoreboard && opacity > 0.0 && !ui->dead && !ui->ended; // overlay canvas hidden

    char size[24];
    snprintf(size, sizeof(size), "%.1fpx", hud_cross_size(extra->spread, ui->ui_height));
    if (strcmp(size, ui->cross_size) != 0) {
        html_dom_set_style(ch, "--kn-cross-size", size);
        strcpy(ui->cross_size, size);
    }
    hud_cross_set_opacity(ui->cross_def, aim_opacity, ui->cross_def_opacity, sizeof(ui->cross_def_opacity));
    hud_cross_set_opacity(ui->cross_cus, opacity, ui->cross_opacity, sizeof(ui->cross_opacity));
    if (shown != ui->cross_shown) {
        html_dom_set_display(ch, shown ? "block" : "none");
        ui->cross_shown = shown;
    }
    // Playing: full white. ESC pause (hud_pause_crosshair) halves this afterwards. v10's overlay
    // crosshair under the open menu reads ~128 before the class vignette (the pause capture's bars
    // are 120 on the same vignette that leaves a full-white bar at 224).
    html_dom_set_style(ch, "opacity", "1");
}

static void hud_apply_override(const Client *client, HtmlHudState *next, HudUiExtra *extra, int *ping, int *reloading);

// ESC pause: the HUD holders hide, the overlay crosshair stays (v10's #game-overlay / #aimRecticle).
static void hud_pause_crosshair(Client *client) {
    HudUiExtra extra = g_hud_ui.extra;
    const Player *me = client ? client->me : NULL;
    if (me) {
        extra.spread = (int) lroundf(hud_spread(me));
        extra.aim_pct = (int) lroundf(CLAMP(me->aim_val, 0.0f, 1.0f) * 100.0f);
        extra.throw_cross = 0;
        extra.scoreboard = 0;
    }
    int ping = 0, reloading = 0;
    HtmlHudState dummy;
    memset(&dummy, 0, sizeof dummy);
    if (client && g_hud_override.hud) hud_apply_override(client, &dummy, &extra, &ping, &reloading);
    hud_render_crosshair(&extra, reloading);
    if (g_hud_ui.crosshair) html_dom_set_style(g_hud_ui.crosshair, "opacity", "0.5");
}

// #knCrosshair down (the overlay canvas skips it); hud_render_crosshair shows it again.
static void hud_hide_crosshair(void) {
    if (g_hud_ui.cross_shown == 0) return;
    if (g_hud_ui.crosshair) html_dom_set_display(g_hud_ui.crosshair, "none");
    g_hud_ui.cross_shown = 0;
}

// The HUD clock in ms: the scenario clock (hud_ui_set_clock), else GLFW's.
static double hud_hit_now_ms(const Client *client) {
    return (g_hud_clock_s >= 0.0 ? g_hud_clock_s : client && client->window ? glfwGetTime() : 0.0) * 1000.0;
}

static void hud_hide_hit(void) {
    if (g_hud_ui.hitmarker) html_dom_set_display(g_hud_ui.hitmarker, "none");
    if (g_hud_ui.hit_custom) dom_display("hitmarker", "none");
    g_hud_ui.hit_active = 0;
    g_hud_ui.hit_custom = 0;
}

// The overlay's frame clock (client_hud_html_tick, every frame): the last frame interval.
static void hud_hit_frame(const double now_ms) {
    HudUi *ui = &g_hud_ui;
    if (now_ms <= ui->hit_frame_ms) return;
    ui->hit_frame_dt = ui->hit_frame_ms >= 0.0 ? now_ms - ui->hit_frame_ms : 0.0;
    ui->hit_frame_ms = now_ms;
}

// A custom hitmarker image (customHitmarker, v10.js:221015 / 205594): animateDiv(hitmarker, 350, 100,
// 105), a 105 x 105 image centred on the screen for 350 ms whose opacity is life / 100 over its last
// 100 ms (the overlay's divs loop, v10.js:160794; the DOM UI.animateDiv for non-PNG images is the same).
#define HIT_CUSTOM_LIFE_MS 350.0
#define HIT_CUSTOM_FADE_MS 100.0
#define HIT_CUSTOM_SIZE "105px"

// game-overlay showHit() per frame: spacing grows hitSet.inc per ms while the opacity
// drops hitSet.fadeOut per ms. hitSet.speed (hitmAnimS) only lowers the marker's own copy of
// `inc`, which the spacing never reads (v10.js:160624: spacing += hitSet.inc * dt): no effect
// in v10 either, so nothing reads hitmarker_anim_speed.
static void hud_hit_step(const double now_ms) {
    HudUi *ui = &g_hud_ui;
    if (ui->hit_active && ui->hit_custom) {
        const double life = HIT_CUSTOM_LIFE_MS - (now_ms - ui->hit_start_ms);
        if (life <= 0.0) {
            hud_hide_hit();
            return;
        }
        char text[24];
        fmt_opacity(life <= HIT_CUSTOM_FADE_MS ? life / HIT_CUSTOM_FADE_MS : 1.0, text, sizeof(text));
        dom_style("hitmarker", "opacity", text);
        return;
    }
    if (!ui->hit_active || !ui->hitmarker) return;

    const double t = now_ms - ui->hit_start_ms;
    const double opacity = ui->hit_opacity - ui->hit_fade * t;
    if (opacity <= 0.0) {
        hud_hide_hit();
        return;
    }

    char text[24];
    snprintf(text, sizeof(text), "%.3f", opacity);
    html_dom_set_style(ui->hitmarker, "opacity", text);
    snprintf(text, sizeof(text), "%.1fpx", ui->hit_spacing + ui->hit_inc * t);
    html_dom_set_style(ui->hitmarker, "--kn-hit-spacing", text);
}

void hud_ui_hit(Client *client, const int kill) {
    HudUi *ui = &g_hud_ui;
    if (!html_ui_available() || ui->visible != 1) return;
    // Dead (a hit credited after the death: a projectile, the kill shot's HIT behind the KILL):
    // v7's game-overlay draws the marker on the overlay canvas, which the death card hides, and
    // its fade runs out before a respawn. #knHitmarker would stay on the death screen instead.
    if (client && !hud_in_game(client)) return;

    // showHit(): hitSet (Display tab hitmarker settings, 134.js hitm*)
    const ClientRenderSettings *rs = client_render_settings();
    const double now_ms = hud_hit_now_ms(client);
    if (rs->custom_hitmarker[0]) { // v10.js:221015: hitmarker.custom / .image -> animateDiv, not showHit
        if (ui->hitmarker) html_dom_set_display(ui->hitmarker, "none");
        if (strcmp(ui->hit_custom_src, rs->custom_hitmarker)) {
            snprintf(ui->hit_custom_src, sizeof(ui->hit_custom_src), "%s", rs->custom_hitmarker);
            const HtmlElem img = html_dom_by_id("hitmarker");
            if (img) html_dom_set_attr(img, "src", ui->hit_custom_src);
        }
        dom_style("hitmarker", "width", HIT_CUSTOM_SIZE);
        dom_style("hitmarker", "height", HIT_CUSTOM_SIZE);
        dom_style("hitmarker", "opacity", "1");
        dom_display("hitmarker", "block");
        ui->hit_active = 1;
        ui->hit_custom = 1;
        ui->hit_start_ms = now_ms - fmin(ui->hit_frame_dt, HIT_DELTA_MAX_MS); // advanced once before drawn
        hud_hit_step(now_ms);
        return;
    }
    if (ui->hit_custom) hud_hide_hit(); // the setting was cleared while one showed
    if (!rs->hitmarker) return;

    const HtmlElem hm = hud_ensure_hitmarker();
    if (!hm) return;

    char text[64];
    ui->hit_opacity = rs->hitmarker_opacity;
    ui->hit_spacing = rs->hitmarker_spacing;
    ui->hit_inc = rs->hitmarker_anim_size;
    ui->hit_fade = rs->hitmarker_fade;
    snprintf(text, sizeof(text), "%gpx", rs->hitmarker_length * (kill ? HIT_KILL_MLT : 1.0));
    html_dom_set_style(hm, "--kn-hit-len", text);
    snprintf(text, sizeof(text), "%gpx", rs->hitmarker_thickness);
    html_dom_set_style(hm, "--kn-hit-thick", text);
    hud_css_color(kill ? rs->hitmarker_kill_color : rs->hitmarker_color, 1.0, text, sizeof(text));
    html_dom_set_style(hm, "--kn-hit-color", text);
    snprintf(text, sizeof(text), "%gpx", rs->hitmarker_spacing);
    html_dom_set_style(hm, "--kn-hit-spacing", text);
    fmt_opacity(ui->hit_opacity, text, sizeof(text));
    html_dom_set_style(hm, "opacity", text);
    html_dom_set_display(hm, "block");

    // v10's overlay advances the marker before drawing it (spacing += inc * delta, opacity -=
    // fadeOut * delta, v10.js:160624, delta = the loop's clamped frame time, dltMx 33 ms), so the
    // first frame that shows a hit already has one frame of fade and spread: start one frame back.
    ui->hit_active = 1;
    ui->hit_start_ms = now_ms - fmin(ui->hit_frame_dt, HIT_DELTA_MAX_MS);
    hud_hit_step(now_ms);
}

/* ------------------------------------------------------------ damage direction (aV.hits) */

// game-overlay am(): a (overlay height / 2) x 83 rect centred on the screen and rotated
// by radToDeg(mfD9(hit.x, hit.z, me.x, me.z) + xDr); its horizontal gradient is clear up
// to 85 % and fades rgba(255,63,63,.8) -> 0 over the outer 15 %, drawn at alpha
// life / hitLife. Krunker paints it on <canvas id="overlay">; like the crosshair it is a
// div inside #inGameUI here, so overlay px are #uiBase px.
static HtmlElem hud_dmg_element(const int index) {
    DamageHit *hit = &g_hud_ui.dmg[index];
    if (hit->el) return hit->el;

    const HtmlElem host = html_dom_by_id("inGameUI");
    if (!host) return 0;

    char id[32], text[32];
    snprintf(id, sizeof(id), "knDamageHit_%d", index);
    const HtmlElem el = html_dom_create("div", id);
    html_dom_set_style(el, "position", "absolute");
    html_dom_set_style(el, "left", "50%");
    html_dom_set_style(el, "top", "50%");
    snprintf(text, sizeof(text), "%gpx", DMG_HEIGHT);
    html_dom_set_style(el, "height", text);
    snprintf(text, sizeof(text), "%gpx", -DMG_HEIGHT / 2.0);
    html_dom_set_style(el, "margin-top", text);
    html_dom_set_style(el, "pointer-events", "none");
    html_dom_set_style(el, "z-index", "4");
    // background: hud_dmg_set_color() when the hit is shown
    html_dom_set_display(el, "none");
    html_dom_append(host, el);
    hit->el = el;
    hit->shown = 0;
    return el;
}

// hitColor (hexToRGB) into the am() gradient.
static void hud_dmg_set_color(const HtmlElem el) {
    int rgb[3] = {255, 63, 63}; // hitColor default #FF3F3F
    hud_hex_rgb(client_render_settings()->hit_color, rgb);
    char bg[160];
    snprintf(bg, sizeof(bg), "linear-gradient(to right, rgba(0,0,0,0) 85%%, rgba(%d,%d,%d,0.8) 85%%, rgba(%d,%d,%d,0) 100%%)",
        rgb[0], rgb[1], rgb[2], rgb[0], rgb[1], rgb[2]);
    html_dom_set_style(el, "background", bg);
}

static void hud_dmg_hide_all(void) {
    for (int i = 0; i < DMG_MAX; i++) {
        DamageHit *hit = &g_hud_ui.dmg[i];
        if (hit->el && hit->shown) html_dom_set_display(hit->el, "none");
        hit->shown = 0;
    }
    g_hud_ui.dmg_last_ms = -1.0; // hits only age while drawn (Krunker: `at && at.active`)
}

// aV.hits.length = 0 (new round / spawn).
static void hud_dmg_clear(void) {
    hud_dmg_hide_all();
    for (int i = 0; i < DMG_MAX; i++) g_hud_ui.dmg[i].life_ms = 0.0;
}

// Per frame while the HUD is up and the local player alive: age and redraw every hit.
static void hud_dmg_step(const Client *client, const double now_ms) {
    HudUi *ui = &g_hud_ui;
    if (!client_render_settings()->show_hit_ind) { // showHitInd.set(false): hits.length = 0
        if (ui->dmg_last_ms >= 0.0) hud_dmg_clear();
        return;
    }
    double dt = ui->dmg_last_ms >= 0.0 ? now_ms - ui->dmg_last_ms : 0.0;
    if (dt < 0.0) dt = 0.0;
    ui->dmg_last_ms = now_ms;

    const Player *me = client->me;
    const float height = ui->ui_height > 0.0f ? ui->ui_height : hud_ui_height();
    char text[48];

    for (int i = 0; i < DMG_MAX; i++) {
        DamageHit *hit = &ui->dmg[i];
        if (hit->life_ms <= 0.0) continue;

        hit->life_ms -= dt;
        if (hit->life_ms <= 0.0) {
            hit->life_ms = 0.0;
            if (hit->el && hit->shown) html_dom_set_display(hit->el, "none");
            hit->shown = 0;
            continue;
        }

        const HtmlElem el = hud_dmg_element(i);
        if (!el) continue;
        const double deg = (atan2(hit->z - me->position.z, hit->x - me->position.x) + me->direction.y) * 180.0 / M_PI;
        snprintf(text, sizeof(text), "%.2fpx", height / 2.0);
        html_dom_set_style(el, "width", text);
        snprintf(text, sizeof(text), "%.2fpx", -height / 4.0);
        html_dom_set_style(el, "margin-left", text);
        snprintf(text, sizeof(text), "rotate(%.2fdeg)", deg);
        html_dom_set_style(el, "transform", text);
        fmt_opacity(hit->life_ms / HIT_LIFE_MS, text, sizeof(text));
        html_dom_set_style(el, "opacity", text);
        if (!hit->shown) {
            hud_dmg_set_color(el);
            html_dom_set_display(el, "block");
        }
        hit->shown = 1;
    }
}

// The local player took damage from a dealer at x/z (Krunker "h" packet -> aV.hits):
// reuse the first dead entry, else the one closest to expiry.
void hud_ui_damage_from(Client *client, const float x, const float z) {
    (void) client;
    HudUi *ui = &g_hud_ui;
    if (!client_render_settings()->show_hit_ind) return; // showHits off
    int slot = 0;
    for (int i = 0; i < DMG_MAX; i++) {
        if (ui->dmg[i].life_ms <= 0.0) {
            slot = i;
            break;
        }
        if (ui->dmg[i].life_ms < ui->dmg[slot].life_ms) slot = i;
    }
    ui->dmg[slot].life_ms = HIT_LIFE_MS;
    ui->dmg[slot].x = x;
    ui->dmg[slot].z = z;
}

/* ------------------------------------------------------------ damage numbers (dmgNums) */

// World point -> #uiBase fraction (0..1, y down) through the scene camera (row-major
// matrices like vfx.c); 0 when it is outside the view frustum.
static int hud_project(const Client *client, const float x, const float y, const float z, double *sx, double *sy) {
    const Camera *camera = &client->camera;
    const float p[4] = {x, y, z, 1.0f};
    float view[4], clip[4];
    for (int r = 0; r < 4; r++) {
        view[r] = camera->world_inverse_matrix[r * 4] * p[0] + camera->world_inverse_matrix[r * 4 + 1] * p[1] +
                  camera->world_inverse_matrix[r * 4 + 2] * p[2] + camera->world_inverse_matrix[r * 4 + 3] * p[3];
    }
    for (int r = 0; r < 4; r++) {
        clip[r] = camera->projection_matrix[r * 4] * view[0] + camera->projection_matrix[r * 4 + 1] * view[1] +
                  camera->projection_matrix[r * 4 + 2] * view[2] + camera->projection_matrix[r * 4 + 3] * view[3];
    }
    if (clip[3] <= 0.0f) return 0;
    const double nx = clip[0] / clip[3], ny = clip[1] / clip[3], nz = clip[2] / clip[3];
    if (nx < -1.0 || nx > 1.0 || ny < -1.0 || ny > 1.0 || nz < -1.0 || nz > 1.0) return 0; // frustum.containsPoint
    *sx = (nx + 1.0) / 2.0;
    *sy = 1.0 - (ny + 1.0) / 2.0;
    return 1;
}

static void hud_nums_hide_all(void) {
    for (int i = 0; i < DMG_NUM_MAX; i++) {
        DamageNum *num = &g_hud_ui.nums[i];
        if (num->el && num->shown) html_dom_set_display(num->el, "none");
        num->shown = 0;
    }
    g_hud_ui.nums_last_ms = -1.0;
}

// game-overlay NJ2(x, y, z, value, crit): a damage number at the hit point that drifts
// up 0.022 / ms and sideways 0.013 / ms for 1 s, drawn in dmgScale * 30 px GameFont,
// critColor or dmgColor, with a 5px #2e2e2e stroke (text-shadow ring here).
void hud_ui_damage_number(Client *client, const float x, const float y, const float z, const double value, const int crit) {
    (void) client;
    HudUi *ui = &g_hud_ui;
    if (!client_render_settings()->show_dmg) return; // showDMG
    int slot = 0;
    for (int i = 0; i < DMG_NUM_MAX; i++) {
        if (ui->nums[i].life_ms <= 0.0) {
            slot = i;
            break;
        }
        if (ui->nums[i].life_ms < ui->nums[slot].life_ms) slot = i;
    }
    DamageNum *num = &ui->nums[slot];
    num->life_ms = DMG_NUM_LIFE_MS;
    num->x = x;
    num->y = y + 7.0f;
    num->z = z;
    num->dir = (float) (((double) rand() / RAND_MAX) * 2.0 * M_PI - M_PI); // randFloat(-PI, PI)
    // dmgType (v10.js:221015): 0 "Default" draws Math.ceil(dmg), 1 "Float" the exact dmg.round(1)
    // (the server's NET_EXT_KN_HIT_DAMAGE; without it the HIT's whole number); dmgVal keeps Math.abs
    const double shown = client_render_settings()->dmg_type == 0 ? ceil(value) : value;
    num->value = fabs(shown);
    num->heal = shown < 0.0; // doDamage: dmgVal(.., dmg, crit, dmg < 0), dmg after dmgType's ceil
    num->crit = crit;
    if (num->el && num->shown) html_dom_set_display(num->el, "none");
    num->shown = 0;
}

static HtmlElem hud_num_element(const int index) {
    DamageNum *num = &g_hud_ui.nums[index];
    if (num->el) return num->el;
    const HtmlElem host = html_dom_by_id("inGameUI");
    if (!host) return 0;

    char id[32];
    snprintf(id, sizeof(id), "knDmgNum_%d", index);
    const HtmlElem el = html_dom_create("div", id);
    html_dom_set_style(el, "position", "absolute");
    html_dom_set_style(el, "pointer-events", "none");
    html_dom_set_style(el, "z-index", "4");
    html_dom_set_style(el, "white-space", "nowrap");
    html_dom_set_style(el, "font-family", "gamefont");
    html_dom_set_style(el, "transform", "translate(-50%, -75%)"); // centred on the point, alphabetic baseline
    html_dom_set_style(el, "text-shadow", "2px 0 #2e2e2e, -2px 0 #2e2e2e, 0 2px #2e2e2e, 0 -2px #2e2e2e, "
        "2px 2px #2e2e2e, -2px -2px #2e2e2e, 2px -2px #2e2e2e, -2px 2px #2e2e2e");
    html_dom_set_display(el, "none");
    html_dom_append(host, el);
    num->el = el;
    num->shown = 0;
    return el;
}

static void hud_nums_step(const Client *client, const double now_ms) {
    HudUi *ui = &g_hud_ui;
    const ClientRenderSettings *rs = client_render_settings();
    double dt = ui->nums_last_ms >= 0.0 ? now_ms - ui->nums_last_ms : 0.0;
    if (dt < 0.0) dt = 0.0;
    ui->nums_last_ms = now_ms;

    for (int i = 0; i < DMG_NUM_MAX; i++) {
        DamageNum *num = &ui->nums[i];
        if (num->life_ms <= 0.0) continue;
        num->life_ms -= dt;
        double sx = 0.0, sy = 0.0;
        int visible = 0;
        if (num->life_ms <= 0.0) {
            num->life_ms = 0.0;
        } else {
            num->y += (float) (dt * 0.022);
            num->x += (float) (dt * 0.013 * cos(num->dir));
            num->z += (float) (dt * 0.013 * sin(num->dir));
            visible = rs->show_dmg && hud_project(client, num->x, num->y, num->z, &sx, &sy);
        }
        if (!visible) {
            if (num->el && num->shown) html_dom_set_display(num->el, "none");
            num->shown = 0;
            continue;
        }
        const HtmlElem el = hud_num_element(i);
        if (!el) continue;
        char text[64];
        snprintf(text, sizeof(text), "%.3f%%", sx * 100.0);
        html_dom_set_style(el, "left", text);
        snprintf(text, sizeof(text), "%.3f%%", sy * 100.0);
        html_dom_set_style(el, "top", text);
        if (!num->shown) {
            snprintf(text, sizeof(text), "%gpx", rs->dmg_scale * 30.0);
            html_dom_set_style(el, "font-size", text);
            // heal ? healColor : crit ? critColor : dmgColor (deob-10.0.7.js:162286; healColor #03fc30 :161686)
            html_dom_set_style(el, "color", num->heal ? "#03fc30" : num->crit ? rs->crit_color : rs->dmg_color);
            hud_format_number(num->value, text, sizeof(text)); // String(val): "24", "23.4" (two decimals at most)
            html_dom_set_text(el, text);
            html_dom_set_display(el, "block");
            num->shown = 1;
        }
    }
}

/* ------------------------------------------------------------ speedometer (Qp9) */

// game-overlay Qp9 (showSpeed): "<speed> <max>" centred at speedOffX * 10 % / speedOffY *
// 10 % of the overlay, speedScale * 10 px GameFont at speedOpacity, speedColor / speedColorMax.
// The speed is the 3D velocity length * 1000 (units / s), refreshed every 100 ms; 0 while
// dead or move-locked. Max resets each spawn (aV.Qp9.max = 0).
static void hud_speed_step(const Client *client, const double now_ms) {
    HudUi *ui = &g_hud_ui;
    const ClientRenderSettings *rs = client_render_settings();
    const int on = rs->show_speed && ui->visible == 1 && !ui->dead && !ui->ended;
    if (!on) {
        if (ui->speed && ui->speed_shown) html_dom_set_display(ui->speed, "none");
        ui->speed_shown = 0;
        return;
    }
    if (!ui->speed) {
        const HtmlElem host = html_dom_by_id("inGameUI");
        if (!host) return;
        ui->speed = html_dom_create("div", "knSpeed");
        html_dom_set_html(ui->speed, "<span id='knSpeedCur'>0</span><span id='knSpeedMax' style='margin-left:5px'>0</span>");
        html_dom_set_style(ui->speed, "position", "absolute");
        html_dom_set_style(ui->speed, "pointer-events", "none");
        html_dom_set_style(ui->speed, "z-index", "4");
        html_dom_set_style(ui->speed, "white-space", "nowrap");
        html_dom_set_style(ui->speed, "font-family", "gamefont");
        html_dom_set_style(ui->speed, "transform", "translate(-50%, -50%)"); // textBaseline middle, centred
        html_dom_append(host, ui->speed);
        ui->speed_sig[0] = 0;
        ui->speed_cur = ui->speed_max = -1;
    }
    char sig[sizeof(ui->speed_sig)];
    snprintf(sig, sizeof(sig), "%g|%g|%g|%g|%s|%s", rs->speed_off_x, rs->speed_off_y, rs->speed_scale, rs->speed_opacity, rs->speed_color, rs->speed_color_max);
    if (strcmp(sig, ui->speed_sig) != 0) {
        char text[48];
        snprintf(text, sizeof(text), "%g%%", rs->speed_off_x * 10.0);
        html_dom_set_style(ui->speed, "left", text);
        snprintf(text, sizeof(text), "%g%%", rs->speed_off_y * 10.0);
        html_dom_set_style(ui->speed, "top", text);
        snprintf(text, sizeof(text), "%gpx", rs->speed_scale * 10.0);
        html_dom_set_style(ui->speed, "font-size", text);
        fmt_opacity(rs->speed_opacity, text, sizeof(text));
        html_dom_set_style(ui->speed, "opacity", text);
        dom_style("knSpeedCur", "color", rs->speed_color);
        dom_style("knSpeedMax", "color", rs->speed_color_max);
        snprintf(ui->speed_sig, sizeof(ui->speed_sig), "%s", sig);
    }
    if (!ui->speed_shown) {
        html_dom_set_display(ui->speed, "block");
        ui->speed_shown = 1;
    }
    if (now_ms < ui->speed_next_ms) return;
    ui->speed_next_ms = now_ms + SPEED_UPDATE_MS;

    const Player *me = client->me;
    int cur = 0;
    if (me && me->active && !client->game.move_lock) {
        cur = (int) lround(sqrt(me->velocity.x * me->velocity.x + me->velocity.y * me->velocity.y + me->velocity.z * me->velocity.z) * 1000.0);
    }
    const int max = cur > ui->speed_max ? cur : ui->speed_max;
    if (cur != ui->speed_cur) dom_text_int("knSpeedCur", cur);
    if (max != ui->speed_max) dom_text_int("knSpeedMax", max);
    ui->speed_cur = cur;
    ui->speed_max = max;
}

/* ------------------------------------------------------------ kill feed */

static void hud_feed_drop(const int index, const int remove_node) {
    HudUi *ui = &g_hud_ui;
    FeedRow *slot = &ui->feed[index];
    if (remove_node && slot->row) html_dom_remove(slot->row);
    memmove(slot, slot + 1, (size_t) (ui->feed_count - index - 1) * sizeof(*slot));
    ui->feed_count--;
}

static int hud_feed_find(const HtmlElem row) {
    for (int i = 0; i < g_hud_ui.feed_count; i++) {
        if (g_hud_ui.feed[i].row == row) return i;
    }
    return -1;
}

// One more bR entry (iìiïíìí): a #killFeed row (life 4 s) or a #chatList line (life 1000 * chatTimer, 0 = none); the
// game loop removes it when its life runs out (hud_feed_step).
static void hud_feed_track(const HtmlElem row, const double life_ms, const int chat) {
    HudUi *ui = &g_hud_ui;
    while (ui->feed_count >= FEED_MAX) hud_feed_drop(0, 1);
    FeedRow *slot = &ui->feed[ui->feed_count++];
    slot->row = row;
    slot->life_ms = life_ms;
    slot->chat = chat;
}

// window.updateChatTimer(v) (Settings > Chat "Chat Timer", deob-10.0.7.js:214838-214844): every bR entry's life drops
// by 1000 * v, a row without a timer too (its life goes below 0, so the next pass removes it).
void hud_ui_update_chat_timer(const double seconds) {
    for (int i = 0; i < g_hud_ui.feed_count; i++) g_hud_ui.feed[i].life_ms -= 1000.0 * seconds;
}

// Settings > Chat "Chat BG Opacity" / "Chat Text Outline" set() (deob-10.0.7.js:211792-211822): every .chatItem now
// on the page takes the new background (written even at the 0.2 default) / the chatTextOutline class.
void hud_ui_restyle_chat(const int bg, const int outline) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    const ClientRenderSettings *rs = client_render_settings();
    HtmlElem items[256];
    const int n = html_dom_query_all(0, ".chatItem", items, (int) (sizeof(items) / sizeof(items[0])));
    char value[64];
    snprintf(value, sizeof(value), "rgba(0, 0, 0, %g)", (double) rs->chat_bg_opacity);
    for (int i = 0; i < n; i++) {
        if (bg) html_dom_set_style(items[i], "background-color", value);
        if (outline) html_dom_set_class(items[i], "chatTextOutline", rs->chat_text_outline);
    }
}

static void hud_feed_clear(const int remove_nodes) {
    while (g_hud_ui.feed_count > 0) hud_feed_drop(0, remove_nodes);
    g_hud_ui.feed_last_ms = -1.0;
}

// The game loop's bR pass: every row's life drops by the frame delta, clamped to
// config.dltMx like Krunker's, and the row is removed (elm.remove(), no fade) at 0.
// io_nukeUpdate(1): #imgFlash display block, opacity 1, no background image; the game loop then
// takes gameTimeDiff * 0.002 off the opacity each frame (gone after 500 ms) and hides it at 0.
#define NUKE_FLASH_FADE_PER_MS 0.002
static double g_nuke_flash; // the opacity, 0 = hidden

void hud_ui_nuke_flash(void) {
    const HtmlElem el = html_ui_available() ? html_dom_by_id("imgFlash") : 0;
    if (!el) return;
    html_dom_set_style(el, "background-image", "");
    html_dom_set_style(el, "opacity", "1");
    html_dom_set_display(el, "block");
    g_nuke_flash = 1.0;
}

void hud_ui_nuke_flash_step(const float delta) {
    if (g_nuke_flash <= 0.0) return;
    g_nuke_flash -= (double) delta * 1000.0 * NUKE_FLASH_FADE_PER_MS;
    const HtmlElem el = html_ui_available() ? html_dom_by_id("imgFlash") : 0;
    if (!el) return;
    if (g_nuke_flash <= 0.0) {
        g_nuke_flash = 0.0;
        html_dom_set_style(el, "opacity", "0");
        html_dom_set_display(el, "none");
        return;
    }
    char value[16];
    snprintf(value, sizeof(value), "%.3f", g_nuke_flash);
    html_dom_set_style(el, "opacity", value);
}

static void hud_feed_step(const double now_ms) {
    HudUi *ui = &g_hud_ui;
    double dt = ui->feed_last_ms >= 0.0 ? now_ms - ui->feed_last_ms : 0.0;
    ui->feed_last_ms = now_ms;
    if (dt <= 0.0) return;
    if (dt > FEED_DELTA_MAX_MS) dt = FEED_DELTA_MAX_MS;
    for (int i = 0; i < ui->feed_count;) {
        FeedRow *slot = &ui->feed[i];
        if (slot->life_ms != 0.0 && (slot->life_ms -= dt) <= 0.0) { // `life && (life -= dt, life <= 0 && remove)`
            hud_feed_drop(i, 1);
            continue;
        }
        i++;
    }
}

void hud_ui_add_killfeed(Client *client, const char *killer, const char *victim, const char *weapon_icon, const int is_headshot) {
    // TODO: "You"/ally coloring by uid/team once kill events carry them; name match for now.
    const char *you = hud_my_name(client);
    const int killer_is_you = killer && you[0] && strcmp(killer, you) == 0;
    const int victim_is_you = victim && you[0] && strcmp(victim, you) == 0;
    hud_ui_add_killfeed_ex(client, killer, killer_is_you, victim, victim_is_you, weapon_icon, is_headshot, -1, 0.0);
}

// Old Scoreboard (oldScoreboard -> switchLeaderboard(0), leaderType 0): gE() writes kill
// lines into #chatList instead of #killFeed.
// settings.tmp.leaderType == 0: Use Classic io Scoreboard (oldScoreboard; v10's default on phones),
// or a mode whose custUI forces it (zom: switchLeaderboard(true, true), mode.forceOldScoreboard).
static int hud_old_scoreboard(const Client *client) {
    const GameMode *mode = client ? client->game.mode : NULL;
    return client_render_settings()->old_scoreboard || (mode && mode->config.force_old_scoreboard);
}

// gE(): kill-feed rows go to #chatList with the old scoreboard, else to #killFeed.
static int hud_feed_in_chat(void) {
    return hud_old_scoreboard(menu_ui()->client);
}

// Evicts the oldest children of `list` (and their bR entries) until fewer than `limit` remain.
static void hud_feed_evict(const HtmlElem list, const int limit) {
    for (int guard = 0; guard < 256 && html_dom_child_count(list) >= limit; guard++) {
        const HtmlElem first = html_dom_first_child(list);
        if (!first) break;
        const int index = hud_feed_find(first);
        if (index >= 0) hud_feed_drop(index, 1);
        else html_dom_remove(first);
    }
}

// gE(): appends one row, `age_ms` into its life. #killFeed: feed_N, life 4 s, feedLimit
// rows; #chatList (Old Scoreboard): chatMsg_N, life chatTimer s (0 = no expiry),
// chatListLength rows shared with the chat lines, scrolled to the bottom.
static void hud_feed_insert(const int chat, const char *html, double age_ms) {
    HudUi *ui = &g_hud_ui;
    if (!html_ui_available() || !html_ui_is_ready()) return;
    const ClientRenderSettings *rs = client_render_settings();
    const double life = chat ? (double) rs->chat_timer * 1000.0 : FEED_LIFE_MS;
    if (age_ms < 0.0) age_ms = 0.0;
    if (life > 0.0 && age_ms >= life) return; // already gone

    const HtmlElem list = html_dom_by_id(chat ? "chatList" : "killFeed");
    if (!list) return;

    if (chat) {
        hud_feed_evict(list, CHAT_LIST_LENGTH);
    } else {
        // feedLimit: the oldest rows go first
        hud_feed_evict(list, CLAMP(rs->feed_limit, 1, FEED_MAX));
    }
    while (ui->feed_count >= FEED_MAX) hud_feed_drop(0, 1);

    char id[32];
    if (chat) g_chat_actions_row = ui->chat_seq;
    if (chat) snprintf(id, sizeof(id), "chatMsg_%d", ui->chat_seq++);
    else snprintf(id, sizeof(id), "feed_%d", ui->feed_seq++);

    const HtmlElem row = html_dom_create("div", id);
    html_dom_set_html(row, html);
    html_dom_append(list, row);
    if (chat) html_dom_scroll_to_bottom(list);

    hud_feed_track(row, life > 0.0 ? life - age_ms : 0.0, chat);
}

static void hud_h2h_count(const char *killer, int killer_is_you, const char *victim, int victim_is_you);

int hud_ui_local_team(const Client *client) {
    if (client && client->me && client->me->team) return client->me->team;
    return spectate_active() ? 1 : 0;
}

void hud_ui_add_killfeed_kill(Client *client, const HudFeedKill *k) {
    (void) client;
    if (!k) return;
    if (k->suicide) {
        if (!client_render_settings()->show_kills) return; // tmp.showKills
        const int chat = hud_feed_in_chat();
        char html[1024];
        const int count = (int) (sizeof(SUICIDES) / sizeof(SUICIDES[0]));
        hud_feed_suicide_html(chat, k, SUICIDES[rand() % count], html, sizeof(html)); // iíïïìiî(0, len - 1)
        hud_feed_insert(chat, html, k->age_ms);
        return;
    }
    hud_h2h_count(k->killer, k->killer_is_you, k->victim, k->victim_is_you); // player.killedBy (death screen)
    if (k->flags & HUD_FEED_HIDDEN) return;                // "3" hideFeed
    if (!client_render_settings()->show_kills) return; // SETTINGS.tmp.showKills
    const int chat = hud_feed_in_chat();
    char html[1536];
    hud_feed_row_html(chat, k, html, sizeof(html));
    hud_feed_insert(chat, html, k->age_ms);
}

static void hud_killfeed_row(const char *killer, const int killer_is_you, const char *victim, const int victim_is_you,
                             const char *weapon_icon, const int is_headshot, const int streak, const int flags, const double age_ms) {
    const HudFeedKill k = {.killer = killer, .killer_is_you = killer_is_you, .victim = victim, .victim_is_you = victim_is_you,
                           .weapon_icon = weapon_icon, .weapon_pad = INT_MIN,
                           .melee = weapon_icon && !strcmp(weapon_icon, FEED_MELEE_ICON), .headshot = is_headshot,
                           .streak = streak, .package = -1, .flags = flags, .age_ms = age_ms};
    hud_ui_add_killfeed_kill(menu_ui()->client, &k);
}

void hud_ui_add_killfeed_ex(Client *client, const char *killer, const int killer_is_you, const char *victim, const int victim_is_you,
                            const char *weapon_icon, const int is_headshot, const int streak, const double age_ms) {
    (void) client;
    hud_killfeed_row(killer, killer_is_you, victim, victim_is_you, weapon_icon, is_headshot, streak, 0, age_ms);
}

void hud_ui_add_killfeed_flags(Client *client, const char *killer, const int killer_is_you, const char *victim, const int victim_is_you,
                               const char *weapon_icon, const int is_headshot, const int streak, const int flags) {
    (void) client;
    hud_killfeed_row(killer, killer_is_you, victim, victim_is_you, weapon_icon, is_headshot, streak, flags, 0.0);
}

void hud_ui_add_killfeed_suicide(Client *client, const char *victim, const int victim_is_you) {
    const HudFeedKill k = {.victim = victim, .victim_is_you = victim_is_you, .suicide = 1, .streak = -1, .package = -1};
    hud_ui_add_killfeed_kill(client, &k);
}

// killStreakMessage (g3, "kst"): gB(null, t("player.killstreak", who, fixStr(streak)), 1), a
// plain game line (gy: chatItem + chatMsg, chatBGOp / chatTextOutline, chatListLength,
// chatTimer). who = "You're" (#fff) or the alias (scrambled in streamer mode, ally/enemy
// colour) + " is"; "{0} on a {1} Kill Streak".
void hud_ui_kill_streak(Client *client, const int uid, const int streak) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    Player *player = game_find_player(&client->game, uid);
    if (!player) return;
    char html[1024], who[512], num[16], line[768];
    size_t len = 0, wlen = 0;
    html[0] = who[0] = 0;
    hud_feed_open(html, sizeof(html), &len, 1);
    if (player == client->me) {
        hb_append(who, sizeof(who), &wlen, "<span style='color:" FEED_COLOR_YOU "'>You're</span>"); // v10: English in every language
    } else {
        const int team = hud_ui_local_team(client); // deob-10.0.7.js:227584: the local team green, the rest red
        const int ally = team && team == player->team;
        char pname[PLAYER_NAME_SIZE];
        hud_feed_name_span(who, sizeof(who), &wlen, hud_player_name(client, player, pname, sizeof(pname)), 0, ally, NULL);
        hb_append(who, sizeof(who), &wlen, " is");
    }
    snprintf(num, sizeof(num), "%d", streak);
    I18N_F(line, "player.killstreak", "{0} on a {1} Kill Streak", who, num);
    hb_append(html, sizeof(html), &len, "%s</span></div><br>", line);
    hud_feed_insert(1, html, 0.0);
}

/* ------------------------------------------------------------ chat */

// The chat channel of the local player (v7 vLN02023: 0 global, 1 team; #chatSwitch).
static int g_chat_channel;

// f2018's data-tab/display of a row on `channel` (-1 = every channel).
static void hud_chat_row_channel(const HtmlElem row, const int channel) {
    char tab[8];
    snprintf(tab, sizeof(tab), "%d", channel);
    html_dom_set_attr(row, "data-tab", tab);
    html_dom_set_display(row, channel == g_chat_channel || channel == -1 ? "" : "none");
}

static int hud_chat_teams(const Client *client) {
    return client && client->game.mode && client->game.mode->config.teams;
}

// The channel of an incoming player line: io_addChat forces -1 outside team modes. The v3 chat
// packet (older servers) has no channel, so its team-mode lines are global (0); v7 servers send
// NET_PACKET_CHAT_V7 with the channel (hud_ui_add_chat_channel).
static int hud_chat_line_channel(const Client *client, const int player_line) {
    return hud_chat_teams(client) && player_line ? 0 : -1;
}

// The uid of the player whose stored name is `name` among the players this match knows (the players, the numbered
// players who left); -1 when none. The players are numbered by uid (player_names.h), so a uid is the key.
static int hud_chat_uid_of_name(const Client *client, const char *name) {
    for (size_t i = 0; client && i < client->game.player_count; i++) {
        const Player *p = client->game.players[i];
        if (p && !strcmp(p->name, name)) return p->uid;
    }
    for (int i = 0;; i++) {
        int uid = -1;
        const char *entry = NULL;
        if (!player_names_entry(i, &uid, &entry)) break;
        if (uid >= 0 && entry && !strcmp(entry, name)) return uid;
    }
    return -1;
}

// The name a player shows in an official server's named line (hud_ui_add_official_name_line). The line carries the
// name only, no uid: the argument is matched whole against the players this match knows (the local player, the players,
// the numbered players who left, a scenario's scoreboard), and the player is shown as its uid is. v10's hidden form
// "Player_<sid>" (getName with no viewer account) names the sid, which is the uid on an official server
// (client/src/net/krunker_link.c). Any other name is numbered by itself. The template is never searched: a name equal to
// one of its words cannot garble it, and the name is never shown raw while names are hidden.
static void hud_chat_shown_player_name(const char *field, char *out, const size_t size) {
    const char *raw = field ? field : "";
    const Client *client = menu_ui()->client;
    int uid = -1, self = 0;
    char real[PLAYER_NAME_SIZE];
    snprintf(real, sizeof(real), "%s", raw);
    if (client && raw[0]) {
        if (client->me && !strcmp(client->me->name, raw)) {
            uid = client->me->uid;
            self = 1;
        }
        if (uid < 0) uid = hud_chat_uid_of_name(client, raw);
        if (uid < 0 && cJSON_IsArray(g_hud_override.scoreboard)) { // a scenario's scoreboard: its row named `raw` (me: you)
            const cJSON *row;
            cJSON_ArrayForEach(row, g_hud_override.scoreboard) {
                const cJSON *n = cJSON_GetObjectItemCaseSensitive(row, "name"), *me = cJSON_GetObjectItemCaseSensitive(row, "me");
                if (cJSON_IsString(n) && !strcmp(n->valuestring, raw) && cJSON_IsTrue(me)) self = 1;
            }
        }
        const size_t len = strlen(raw);
        if (uid < 0 && !self && len > 7 && len <= 16 && !strncmp(raw, "Player_", 7) && raw[7] >= '0' && raw[7] <= '9') {
            char *end = NULL;
            const long sid = strtol(raw + 7, &end, 10);
            if (end && !*end && sid >= 0 && sid <= INT_MAX) uid = (int) sid;
            if (uid >= 0 && client->me && uid == client->me->uid) self = 1;
            // the stored name of that uid (player_names_shown keeps its newest name): the sid is never stored over it
            for (size_t i = 0; uid >= 0 && i < client->game.player_count; i++) {
                const Player *p = client->game.players[i];
                if (p && p->uid == uid && p->name[0]) snprintf(real, sizeof(real), "%s", p->name);
            }
            for (int i = 0; uid >= 0; i++) {
                int entry_uid = -1;
                const char *entry = NULL;
                if (!player_names_entry(i, &entry_uid, &entry)) break;
                if (entry_uid == uid && entry && entry[0]) snprintf(real, sizeof(real), "%s", entry);
            }
        }
    }
    char shown[PLAYER_NAME_SIZE];
    const char *name = player_names_shown(uid, self, real, shown, sizeof(shown));
    snprintf(out, size, "%s", name ? name : "");
}

// f2018: appends one #chatMsg_N row (see hud_chat_row_html for the three kinds) on `channel`; the oldest rows go first
// beyond config.chatListLength. data-kind of a row: "human" (any player line, human or bot, so the DOM does not leak bots)
// hidden while Show Player Messages is off), "line" (a system line). Each row lives 1000 * chatTimer ms (0: no timer).
// The row is written as it is: `name` and every name in `msg` are already shown (Hide player names, player_names.h), by
// uid, never rewritten by their text here.
static void hud_add_chat_row_shown(const char *name, const char *msg, const char *color, const int channel, const char *kind) {
    const HtmlElem list = html_dom_by_id("chatList");
    if (!list || !msg || !msg[0]) return;

    char id[32], html[1024];
    if (!hud_chat_row_html(name, msg, color, html, sizeof(html))) return; // the Filter threw: no line
    hud_feed_evict(list, CHAT_LIST_LENGTH);
    g_chat_actions_row = g_hud_ui.chat_seq;
    snprintf(id, sizeof(id), "chatMsg_%d", g_hud_ui.chat_seq++);

    const HtmlElem row = html_dom_create("div", id);
    hud_chat_row_channel(row, channel);
    html_dom_set_attr(row, "data-kind", kind);
    html_dom_set_html(row, html);
    html_dom_append(list, row);
    html_dom_scroll_to_bottom(list);
    hud_feed_track(row, (double) client_render_settings()->chat_timer * 1000.0, 1); // life = 1000 * chatTimer (:227991)
}

static void hud_add_chat_row(const char *name, const char *msg, const char *color) {
    hud_add_chat_row_shown(name, msg, color, hud_chat_line_channel(menu_ui()->client, name && name[0]), "line");
}

// A server line whose names are already shown (hud_ui_add_official_name_line): the row as it is, on the channel
// hud_ui_add_chat_line_on would give it.
static void hud_ui_add_chat_line_shown(const char *msg, const char *color, const int channel) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    hud_add_chat_row_shown(NULL, msg, color, hud_chat_teams(menu_ui()->client) ? channel : -1, "line");
}

// An official server's named line ("chi" [key, name, ...] of a join, leave, kick, ban, vote kick, arrest or ranked
// leave: the player's name is the first argument): the name as its player shows it (hud_chat_shown_player_name), the
// template translated (i18n_format), and the row shown as it is, in the chat and the developer console. 0 for any
// other key: the caller shows that line as it did.
int hud_ui_add_official_name_line(const char *key, const char *const *args, const int argc, const char *color, const int channel) {
    // the keys whose first argument is a player's name: the join, leave, kick, ban, vote kick, arrest, ranked, hosted and
    // queued lines, and the Egg hunt's found / completed lines (v10 "chi" ["event.easter.found.new", name, n, total], :190368)
    static const char *const named[] = {"server.message.join", "server.message.left", "server.message.kicked",
                                        "server.message.banned", "server.message.votekicked", "server.message.arrested",
                                        "server.message.ranked", "server.message.hosted", "server.message.queued",
                                        "event.easter.found.new", "event.easter.completed"};
    if (!key || !args || argc < 1 || !args[0]) return 0;
    int is_named = 0;
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) is_named |= !strcmp(key, named[i]);
    if (!is_named) return 0;
    const int n = argc < 16 ? argc : 16;
    const char *argv[16];
    char shown[PLAYER_NAME_SIZE], text[NET_CHAT_TEXT_SIZE];
    hud_chat_shown_player_name(args[0], shown, sizeof(shown));
    argv[0] = shown;
    for (int i = 1; i < n; i++) argv[i] = args[i];
    i18n_format(text, sizeof(text), key, n, argv);
    ui_console_on_server_line(text);
    hud_ui_add_chat_line_shown(text, color, channel);
    return 1;
}

// A player's line (a sender name). human: the sender is not a bot (player_accounts_is_bot). No player line, a bot's
// too, is shown while Show Player Messages is off (addChat kind 0: `(kind || tmp.showMessages)`, deob-10.0.7.js:228050).
void hud_ui_add_player_chat(const char *name, const char *msg, const int human) {
    (void) human;
    if (!html_ui_available() || !html_ui_is_ready()) return;
    if (!client_render_settings()->show_messages) return;
    hud_add_chat_row_shown(name, msg, NULL, hud_chat_line_channel(menu_ui()->client, 1), "human");
}

// io_addChat(channel, ...) of a v7 "ch": the channel is forced to -1 outside team modes.
void hud_ui_add_chat_line_on(const char *msg, const char *color, const int channel) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    hud_add_chat_row_shown(NULL, msg, color, hud_chat_teams(menu_ui()->client) ? channel : -1, "line");
}

void hud_ui_add_chat_channel(const char *name, const char *msg, const char *color, const int channel, const int human) {
    (void) human;
    if (!html_ui_available() || !html_ui_is_ready()) return;
    if (!client_render_settings()->show_messages) return; // kind 0: Show Player Messages (bots' lines too)
    hud_add_chat_row_shown(name, msg, color, hud_chat_teams(menu_ui()->client) ? channel : -1, "human");
}

// index.js (per menu update): the team channel switches back to global when the mode has no teams
// (switchChat(chatSwitch) without its chat line). The comp lobby's team channel: hud_reset_page.
static void hud_chat_channel_check(const Client *client) {
    if (g_chat_channel != CHAT_CHANNEL_TEAM || hud_chat_teams(client)) return;
    audio_play("select_0", 0.1f, 0, 1.0f); // v10's switchChat call here plays playSelect(0.1) too
    g_chat_channel = CHAT_CHANNEL_GLOBAL;
    const HtmlElem sw = html_dom_by_id("chatSwitch");
    if (sw) html_dom_set_attr(sw, "data-tab", "public");
    const HtmlElem list = html_dom_by_id("chatList");
    for (HtmlElem row = list ? html_dom_first_child(list) : 0; row; row = html_dom_next(row)) {
        char ch[8] = "";
        html_dom_get_attr(row, "data-tab", ch, sizeof(ch));
        const int c = atoi(ch);
        html_dom_set_display(row, c == g_chat_channel || c == -1 ? "" : "none");
    }
}

// window.switchChat(#chatSwitch) (v10.0.3 deob-10.0.3.js:259568, doc/v10/chat-globe.md): toggles the
// text & voice channel (team modes only; forced to global elsewhere), shows the rows of that channel
// and says so in the chat. A click always plays select_0 at 0.1 (playSelect(0.1)), even when it changes nothing.
static void hud_switch_chat(void) {
    audio_play("select_0", 0.1f, 0, 1.0f);
    const Client *client = menu_ui()->client;
    const HtmlElem sw = html_dom_by_id("chatSwitch");
    if (!sw) return;
    char tab[16] = "";
    html_dom_get_attr(sw, "data-tab", tab, sizeof(tab));
    int next = strcmp(tab, "public") == 0 ? 0 : 1; // the attribute names the channel after the switch
    const int teams = client && client->game.mode && client->game.mode->config.teams;
    if (!teams) next = 1;
    html_dom_set_attr(sw, "data-tab", next ? "public" : "groups");
    g_chat_channel = !next;
    const HtmlElem list = html_dom_by_id("chatList");
    for (HtmlElem row = list ? html_dom_first_child(list) : 0; row; row = html_dom_next(row)) {
        char ch[8] = "";
        html_dom_get_attr(row, "data-tab", ch, sizeof(ch));
        const int c = atoi(ch);
        html_dom_set_display(row, c == g_chat_channel || c == -1 ? "" : "none");
    }
    if (teams)
        hud_add_chat_row(NULL, g_chat_channel ? I18N("kn.chat.teamChannel", "Team Text & Voice Chat") : I18N("kn.chat.globalChannel", "Global Text & Voice Chat"),
                         SERVER_MSG_COLOR);
}

int hud_ui_chat_channel(void) { return g_chat_channel; }

// addChat(msg) for a server line.
static void hud_add_server_chat(const char *msg, const char *color) {
    hud_add_chat_row(NULL, msg, color);
}

// NET_EXT_KN_CHAT_ACTIONS: addChat's actions of a kind-2 line (deob-10.0.7.js:228050): after the row's .chatMsg, one
// <span class="chatMsgAction" onclick="handleChatMsgAction(this, id)" style="color: C;"> [label]</span> for each action
// whose req passes. v10.0.7 defines one, 0 "Join Queue" (#5ce05a, :228042-228048); an unknown id shows nothing.
void hud_ui_chat_actions(const uint8_t *ids, const int count) {
    const int seq = g_chat_actions_row;
    g_chat_actions_row = -1;
    hud_ui_chat_actions_row(seq, ids, count);
}

int hud_ui_chat_last_row(void) { return g_chat_actions_row; }

void hud_ui_chat_actions_row(const int seq, const uint8_t *ids, const int count) {
    if (!html_ui_available() || !html_ui_is_ready() || seq < 0 || !ids) return;
    char id[32];
    snprintf(id, sizeof(id), "chatMsg_%d", seq);
    const HtmlElem row = html_dom_by_id(id);
    const HtmlElem msg = row ? html_dom_query(row, ".chatMsg") : 0;
    if (!msg) return;
    char html[512] = "";
    size_t len = 0;
    for (int i = 0; i < count; i++)
        if (ids[i] == NET_CHAT_ACTION_JOIN_QUEUE && ranked_ui_chat_join_shown() && len + 128 < sizeof(html))
            len += (size_t) snprintf(html + len, sizeof(html) - len,
                                     "<span class=\"chatMsgAction\" onclick=\"handleChatMsgAction(this, %d)\" style=\"color: #5ce05a;\"> [Join Queue]</span>",
                                     ids[i]);
    if (html[0]) html_dom_insert_html(msg, HTML_INSERT_AFTER_END, html);
}

void hud_ui_add_chat(const char *name, const char *msg, const char *color) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    hud_add_chat_row(name, msg, color); // a system line (name NULL) or a scenario's named line: never gated
}

// A server line whose player names are already shown (events_server_line, events_server_names: the name by uid, Player_<n>
// while hidden): the row as it is.
void hud_ui_add_server_line(const char *msg, const char *color) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    hud_add_chat_row_shown(NULL, msg, color, hud_chat_line_channel(menu_ui()->client, 0), "line");
}

// io_addChat(-1, null, html, 1): a system line whose message is markup (UTILS.fixStr only wraps it)
static void hud_add_chat_markup(const char *markup) {
    const HtmlElem list = html_dom_by_id("chatList");
    if (!list || !markup || !markup[0]) return;
    hud_feed_evict(list, CHAT_LIST_LENGTH);
    const ClientRenderSettings *rs = client_render_settings();
    char id[32], html[1024];
    size_t len = 0;
    html[0] = 0;
    g_chat_actions_row = g_hud_ui.chat_seq;
    snprintf(id, sizeof(id), "chatMsg_%d", g_hud_ui.chat_seq++);
    hb_append(html, sizeof(html), &len, "<div class='chatItem%s'", rs->chat_text_outline ? " chatTextOutline" : "");
    if (fabsf(rs->chat_bg_opacity - CHAT_BG_OPACITY_DEFAULT) > 1e-4f)
        hb_append(html, sizeof(html), &len, " style='background-color: rgba(0, 0, 0, %g)'", (double) rs->chat_bg_opacity);
    hb_append(html, sizeof(html), &len, "><span class='chatMsg'>" LRM "%s" LRM "</span></div><br>", markup);
    const HtmlElem row = html_dom_create("div", id);
    hud_chat_row_channel(row, -1);
    html_dom_set_html(row, html);
    html_dom_append(list, row);
    html_dom_scroll_to_bottom(list);
    hud_feed_track(row, (double) rs->chat_timer * 1000.0, 1); // life = 1000 * chatTimer (:227991)
}

// v10's "Items Found" cards (skinReward's card list, v10.js _72338): each .skinRewCard goes to the top
// of #skinRewList for 10 s (life 10000); #skinRewardHolder shows while any card lives.
#define SKIN_REWARD_CARDS 8
#define SKIN_REWARD_LIFE_MS 10000.0
static struct {
    int timer; // html timer of the live card, 0 = a free slot
    int serial;
} g_skin_cards[SKIN_REWARD_CARDS];
static int g_skin_card_serial;

static void hud_skin_card_id(const int slot, char *out, const size_t n) { snprintf(out, n, "knSkinRew%d_%d", slot, g_skin_cards[slot].serial); }

static void hud_skin_reward_expire(void *user) {
    const int slot = (int) (intptr_t) user;
    if (slot < 0 || slot >= SKIN_REWARD_CARDS) return;
    char id[32];
    hud_skin_card_id(slot, id, sizeof(id));
    g_skin_cards[slot].timer = 0;
    const HtmlElem card = html_dom_by_id(id);
    if (card) html_dom_remove(card);
    int live = 0;
    for (int i = 0; i < SKIN_REWARD_CARDS; i++) live += g_skin_cards[i].timer != 0;
    const HtmlElem holder = html_dom_by_id("skinRewardHolder");
    if (!live && holder) html_dom_set_display(holder, "none");
}

static void hud_skin_reward_card(const int skin_index, const int rainbow, const char *color, const char *name) {
    const HtmlElem holder = html_dom_by_id("skinRewardHolder"), list = html_dom_by_id("skinRewList");
    if (!holder || !list) return;
    int slot = 0; // a free slot, else the oldest card makes room (its element goes)
    for (int i = 0; i < SKIN_REWARD_CARDS; i++) {
        if (!g_skin_cards[i].timer) { slot = i; break; }
        if (g_skin_cards[i].serial < g_skin_cards[slot].serial) slot = i;
    }
    if (g_skin_cards[slot].timer) {
        html_timer_cancel(g_skin_cards[slot].timer);
        char old[32];
        hud_skin_card_id(slot, old, sizeof(old));
        const HtmlElem el = html_dom_by_id(old);
        if (el) html_dom_remove(el);
    }
    g_skin_cards[slot].serial = ++g_skin_card_serial;
    char id[32], thumb[256], card[1024];
    hud_skin_card_id(slot, id, sizeof(id));
    store_skin_preview(skin_index, thumb, sizeof(thumb));
    snprintf(card, sizeof(card), "<div id='%s' class='skinRewCard' onmouseenter='playTick()' onclick='openSales(%d)'><img class='skinRewImg%s' src='%s' "
                                 "style='border: 2px solid %s' /><div class='skinRewRight'>%s</div></div>",
             id, skin_index, rainbow ? " rainbowBorder" : "", thumb, color, name);
    html_dom_set_display(holder, "block");
    html_dom_insert_html(list, HTML_INSERT_AFTER_BEGIN, card);
    g_skin_cards[slot].timer = html_timer_add(SKIN_REWARD_LIFE_MS, hud_skin_reward_expire, (void *) (intptr_t) slot);
}

// season-system: NET_PACKET_SKIN_FOUND. The finder: v10 skinReward ("skin": account.addSkin, an
// "Items Found" card in #skinRewardHolder > #skinRewList for 10 s, "You found [name]",
// matchRewardSummary.skins); the others: skinFound ("skinF": "<name> found [skin]" with Show
// Findings on).
void hud_ui_skin_found(Client *client, const int uid, const int skin_index) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    const ViewerSkin *skin = viewer_skin(skin_index);
    const Player *player = game_find_player(&client->game, uid);
    const int rarity = skin && skin->rarity >= 0 && skin->rarity < g_viewer_rarity_count ? skin->rarity : 0;
    const int rainbow = skin && skin->rarity == 6 && !client_render_settings()->disable_rarity_anim; // RENDER.rarityAnim && rarities[r].animate
    char name[256] = "", markup[768];
    size_t len = 0;
    if (skin) hb_append_escaped(name, sizeof(name), &len, skin->name ? skin->name : "");
    if (player && player == client->me) {
        account_add_skin(skin_index);
        if (!hud_endscreen_v10_offer_skin(skin_index)) hud_ui_add_reward_skin(skin_index); // held for Collect Rewards
        if (!skin) return;
        hud_skin_reward_card(skin_index, rainbow, g_viewer_rarities[rarity].color, name);
        char found[160];
        I18N_F(found, "kn.chat.youFound", "{0}You{1} found", "<span style='color:#fff'>", "</span>");
        snprintf(markup, sizeof(markup), "%s <span class='click%s' style='color:%s' onclick='viewItem(%d)'>[" LRM "%s" LRM "]</span>",
                 found, rainbow ? " rainbowText" : "", g_viewer_rarities[rarity].color, skin_index, name);
        hud_add_chat_markup(markup);
        return;
    }
    // v10.0.2 gates the line on Settings > Game > Chat "Show Findings" (showFindings; v7 used showUnboxings)
    if (!skin || !player || ui_setting_is_false("showFindings")) return;
    char who[PLAYER_NAME_SIZE * 2], shown[PLAYER_NAME_SIZE];
    size_t wlen = 0;
    who[0] = 0;
    char pname[PLAYER_NAME_SIZE];
    hb_append_escaped(who, sizeof(who), &wlen, streamer_name(hud_player_name(client, player, pname, sizeof(pname)), shown, sizeof(shown)));
    // i18n "windows.store.found" = "{0}{1} found": "<span style='color:#fff'>" + fixStr(name) + "</span> found"
    char lrm_who[sizeof(who) + 8], found[sizeof(who) + 128];
    snprintf(lrm_who, sizeof(lrm_who), LRM "%s" LRM, who);
    I18N_F(found, "windows.store.found", "{0}{1} found", lrm_who, "</span>");
    snprintf(markup, sizeof(markup), "<span style='color:#fff'>%s <span class='click%s' style='color:%s' onclick='viewItem(%d)'>[" LRM "%s" LRM "]</span>",
             found, rainbow ? " rainbowText" : "", g_viewer_rarities[rarity].color, skin_index, name);
    hud_add_chat_markup(markup);
}

static double g_end_junk; // matchRewardSummary.junk: this match's found Junk (deob-10.0.7.js:215210)

// v7 io_foundJunk's line: io_addChat(-1, null, "<span style='color:#fff'>You</span> found <span
// style='color:#cc51f8'>[" + amount + "]</span> Junk", 1). `line` is the server's plain
// "You found [x.xx] Junk"; anything else shows as a plain game line.
void hud_ui_found_junk(const char *line) {
    if (!line) return;
    static const char prefix[] = "You found [";
    const char *amount = !strncmp(line, prefix, sizeof(prefix) - 1) ? line + sizeof(prefix) - 1 : NULL;
    const char *end = amount ? strchr(amount, ']') : NULL;
    // matchRewardSummary.junk += parseFloat(amount) (deob-10.0.7.js:215210): the end screen's Rewards tab
    if (end && !strcmp(end, "] Junk")) g_end_junk += strtod(amount, NULL);
    if (!html_ui_available() || !html_ui_is_ready()) return;
    if (!end || strcmp(end, "] Junk") != 0) {
        hud_ui_add_chat(NULL, line, NULL);
        return;
    }
    char raw[32], value[64], markup[256];
    size_t len = 0;
    value[0] = 0;
    snprintf(raw, sizeof(raw), "%.*s", (int) (end - amount), amount);
    hb_append_escaped(value, sizeof(value), &len, raw);
    I18N_F(markup, "kn.chat.foundJunk", "{0}You{1} found {2}[{3}]{4} Junk", "<span style='color:#fff'>", "</span>", "<span style='color:#cc51f8'>",
           value, "</span>");
    hud_add_chat_markup(markup);
}

// " <span class='click[ rainbowText]' style='color:<rarity>'[ onclick='viewItem(i)']>[" + fixStr(name) + "]</span>": the
// store item of an unbox / raffle line (v10 RENDER.rarityAnim && rarities[r].animate: only Unobtainable, 6, animates)
static void hud_store_item_span(char *out, const size_t size, size_t *len, const int rarity, const int view_item, const char *name) {
    const int r = rarity >= 0 && rarity < g_viewer_rarity_count ? rarity : 0;
    const int rainbow = r == 6 && !client_render_settings()->disable_rarity_anim;
    hb_append(out, size, len, " <span class='click%s' style='color:%s'", rainbow ? " rainbowText" : "", g_viewer_rarities[r].color);
    if (view_item >= 0) hb_append(out, size, len, " onclick='viewItem(%d)'", view_item);
    hb_append(out, size, len, ">[");
    hb_append_fixed(out, size, len, name);
    hb_append(out, size, len, "]</span>");
}

// fixStr(streamMode ? scrambleS(name) : name), the unboxer / winner of a line
static void hud_line_who(const Client *client, const int uid, const char *name, char *out, const size_t size) {
    const Player *player = uid >= 0 ? game_find_player((Game *) &client->game, uid) : NULL;
    char shown[PLAYER_NAME_SIZE * 2];
    size_t len = 0;
    out[0] = 0;
    hb_append_fixed(out, size, &len, streamer_name(player ? player->name : name ? name : "", shown, sizeof(shown)));
}

// v10 "unb" (iíïîiìí, deob-10.0.3.js:254321) / "unbS" (iíiíïíi :254331), shown only with Settings > Chat > Show
// Unboxings on (showUnboxings, default on, :238450): "<span style='color:#fff'>" + t("windows.store.unboxed", who,
// "</span>") + the item. unb's Free KR item is store.freeKR[item] (:116375: {kr: [5], rarity: 0}, [10] 1, [20] 2,
// [500] 3) named "<kr> KR", without viewItem; unbS (a map prize wheel's stop) names a player of the game
// (players.findById, the line needs both it and the skin). v10's line is chat type 4 (1 for unb while the spin
// window is closed): both draw the same plain row.
void hud_ui_unboxed(Client *client, const int uid, const char *name, const int item, const int kr) {
    if (!client || !html_ui_available() || !html_ui_is_ready() || ui_setting_is_false("showUnboxings")) return;
    char item_name[256] = "";
    int rarity, view_item = -1;
    if (kr > 0) {
        if (item < 0 || item > 3) return; // store.freeKR[item].rarity of a missing entry throws
        rarity = item;
        snprintf(item_name, sizeof(item_name), "%d KR", kr);
    } else {
        const ViewerSkin *skin = viewer_skin(item);
        if (!skin) return;
        rarity = skin->rarity;
        view_item = item;
        snprintf(item_name, sizeof(item_name), "%s", skin->name ? skin->name : "");
    }
    if (uid >= 0 && !game_find_player(&client->game, uid)) return;
    char who[PLAYER_NAME_SIZE * 4], unboxed[sizeof(who) + 64], markup[1024];
    hud_line_who(client, uid, name, who, sizeof(who));
    I18N_F(unboxed, "windows.store.unboxed", "{0}{1} unboxed", who, "</span>");
    size_t len = 0;
    markup[0] = 0;
    hb_append(markup, sizeof(markup), &len, "<span style='color:#fff'>%s", unboxed);
    hud_store_item_span(markup, sizeof(markup), &len, rarity, view_item, item_name);
    hud_add_chat_markup(markup);
}

// `${n}` of a number: a whole one without decimals
static void hud_js_number(const double v, char *out, const size_t size) {
    if (v == floor(v) && fabs(v) < 1e15) snprintf(out, size, "%.0f", v);
    else snprintf(out, size, "%.17g", v);
}

// v10 "lotWin" (iíiìïïi, deob-10.0.3.js:255154): "<span style='color:#fff'>" + who + "</span> won" + prize + " in the
// raffle!" (chat type 4; no setting gates it). A skin the store has: its span (parseInt(ref) || 0); one it does not:
// " Nx Skin ref". Currency: " N Krunkies" / " N Junk" / " N Ranked Points" (ref 1 / 2 / 3), else " N Currency ref".
// Subscription: " N days of ref". Deliberate difference: v10 writes the server's ref into the line as markup, this
// line escapes it.
void hud_ui_raffle_won(Client *client, const int uid, const int type, const char *ref, const double quantity) {
    if (!client || !html_ui_available() || !html_ui_is_ready() || !game_find_player(&client->game, uid)) return;
    char qty[32], prize[512] = "", text[160];
    size_t len = 0;
    hud_js_number(quantity, qty, sizeof(qty));
    if (!ref) ref = "";
    if (type == NET_PRIZE_SKIN) {
        const int index = (int) strtol(ref, NULL, 10); // parseInt(ref) || 0
        const ViewerSkin *skin = viewer_skin(index >= 0 ? index : 0);
        if (skin) hud_store_item_span(prize, sizeof(prize), &len, skin->rarity, index >= 0 ? index : 0, skin->name ? skin->name : "");
        else {
            snprintf(text, sizeof(text), " %sx Skin %s", qty, ref);
            hb_append_escaped(prize, sizeof(prize), &len, text);
        }
    } else if (type == NET_PRIZE_CURRENCY) {
        const char *currency = !strcmp(ref, "1") ? "Krunkies" : !strcmp(ref, "2") ? "Junk" : !strcmp(ref, "3") ? "Ranked Points" : NULL;
        if (currency) snprintf(text, sizeof(text), " %s %s", qty, currency);
        else snprintf(text, sizeof(text), " %s Currency %s", qty, ref);
        hb_append_escaped(prize, sizeof(prize), &len, text);
    } else if (type == NET_PRIZE_SUBSCRIPTION) {
        snprintf(text, sizeof(text), " %s days of %s", qty, ref);
        hb_append_escaped(prize, sizeof(prize), &len, text);
    }
    char who[PLAYER_NAME_SIZE * 4], markup[1024];
    hud_line_who(client, uid, NULL, who, sizeof(who));
    snprintf(markup, sizeof(markup), "<span style='color:#fff'>%s</span> won%s in the raffle!", who, prize);
    hud_add_chat_markup(markup);
}

// Empties #chatList and marks the session's join lines as written (a scenario brings
// its own chat history).
void hud_ui_clear_chat(void) {
    const HtmlElem list = html_dom_by_id("chatList");
    if (list) html_dom_set_html(list, "");
    for (int i = g_hud_ui.feed_count - 1; i >= 0; i--) {
        if (g_hud_ui.feed[i].chat) hud_feed_drop(i, 0); // their nodes went with the list
    }
    g_hud_ui.chat_seq = 0;
    g_hud_ui.chat_seeded = 1;
}

static void hud_seed_chat(const Client *client) {
    HudUi *ui = &g_hud_ui;
    if (ui->chat_seeded) return;
    // krunker.io's server sends the joiner its own "joined the game" line at the first spawn (v3.1.1's lobbies show
    // a lone player's), so an official game gets no seed: the line would read twice. Box Office's server skips
    // the joiner (net.c), so its seed stays.
    if (client->game.is_official) {
        ui->chat_seeded = 1;
        return;
    }
    // The join line names the player like the server does ("Guest_1"): wait for SPAWN's
    // name, then fall back to the menu name.
    if (client->me && !client->me->name[0] && ui->seed_wait++ < HUD_SEED_WAIT_SAMPLES) return;
    ui->chat_seeded = 1;
    ui->seed_wait = 0;

    const char *name = hud_my_name(client);
    if (name[0]) {                                                   // config.serverMessages[0]
        char msg[PLAYER_NAME_SIZE + sizeof(client->menu_name) + 32];
        snprintf(msg, sizeof(msg), "%s joined the game", name);
        hud_add_server_chat(msg, SERVER_MSG_COLOR);
    }
}

/* ------------------------------------------------------------ render groups */

static void hud_render_health(const HtmlHudState *hud) {
    char html[2048];
    HtmlElem el;

    // io_changeHealth: bottomLeftHealth.textContent = Math.ceil(hp)
    dom_text_int("bottomLeftHealth", hud->health < 0 ? 0 : hud->health);
    if ((el = html_dom_by_id("bottomLeftHealthBar"))) {
        hud_health_bar_html(hud->health, hud->max_health, hud->health_segments, html, sizeof(html));
        html_dom_set_html(el, html);
    }
}

static void hud_render_ammo(const HtmlHudState *hud) {
    char text[32];

    if (hud->ammo) snprintf(text, sizeof(text), "%d", hud->ammo);
    else snprintf(text, sizeof(text), "%s", hud->melee ? "-" : "0");
    dom_text("ammoVal", text);

    // updatePlayerAmmo (deob-10.0.7.js:174679-174685): mode.noReloads -> ""; else "| " + (ammoLimit != null ? "-" :
    // weapon.ammo || "-")
    if (hud->no_reloads) text[0] = 0;
    else if (hud->ammo_limit || hud->ammo_max <= 0) snprintf(text, sizeof(text), "| -");
    else snprintf(text, sizeof(text), "| %d", hud->ammo_max);
    dom_text("ammoMax", text);
    dom_display("ammoHolder", "inline-block");

    // reloadUIAnim: ammoHolder.style.backgroundSize = round(pct) + "%  100%", so the blank_2 fill
    // keeps the full box height and only its width drains; resetReloadUIAnim writes "0%".
    if (hud->reload_percent > 0) snprintf(text, sizeof(text), "%d%% 100%%", hud->reload_percent);
    else snprintf(text, sizeof(text), "0%%");
    dom_style("ammoHolder", "background-size", text);

    // #reloadMsg: a magazine, empty, ammoLimit == null, and the mode reloads at all (!noReloads)
    const int need_reload = !hud->melee && hud->ammo_max > 0 && hud->ammo <= 0 && !hud->ammo_limit && !hud->no_reloads;
    dom_display("reloadMsg", need_reload ? "block" : "none");
}

static void hud_render_timer(const char *timer_text) {
    dom_text("timerVal", timer_text);
}

// f1773: #bottomLeftClassImg = f1772(classIndex) = textures/classes/icon_<classIndex>.png
static void hud_render_class(const int class_index) {
    const HtmlElem img = html_dom_by_id("bottomLeftClassImg");
    if (!img) return;

    char src[64];
    snprintf(src, sizeof(src), "textures/classes/icon_%d.png", class_index < 0 ? 0 : class_index);
    html_dom_set_attr(img, "src", src);
}

// Team type / name of the player card (io_addPlayers / io_updateTeam, isYou): "FFA" without
// teams, else "Team" + the team's name in its mode colour.
static void hud_render_team(const Client *client) {
    const GameMode *mode = client->game.mode;
    if (mode && candy_heist_is_mode(mode->config.key)) { // Candy Heist: the candy count in the team slot (the score / 10)
        char count[16];
        snprintf(count, sizeof(count), "%d", candy_heist_candy(client->me ? (double) client->me->score : 0.0));
        dom_text("bottomLeftTeamType", "Candy");
        dom_text("bottomLeftTeamName", count);
        dom_style("bottomLeftTeamName", "color", "#ffb347");
        return;
    }
    const int teams = mode && (mode->config.teams || mode->config.team_options[0]);
    const int team = client->me ? client->me->team : 0;
    const char *name = "";
    if (teams && team >= 1 && team <= 2) name = mode->config.team_options[team - 1] ? mode->config.team_options[team - 1] : team == 2 ? "Bravo" : "Alpha";
    dom_text("bottomLeftTeamType", teams ? "Team" : "FFA");
    dom_text("bottomLeftTeamName", name);
    dom_style("bottomLeftTeamName", "color", teams && team >= 1 && team <= 2 && mode->config.team_colors[team - 1] ? mode->config.team_colors[team - 1] : "#fff");
}

void hud_ui_render_team(const Client *client) {
    hud_render_team(client);
}

static void hud_render_scope(const int scoped) {
    dom_style("aimRecticle", "opacity", scoped ? "1" : "0");
}

// players.js resetAim() (kill() -> toggleAim(player, 0)): the scope (#aimRecticle) and the
// sight reticle (#aimDot) go to opacity 0; the RENDER.zoom(1) half is game_events.c's.
// The HUD state follows so the next pass after a respawn only rewrites what changed.
static void hud_reset_aim(Client *client) {
    dom_style("aimRecticle", "opacity", "0");
    dom_style("aimDot", "opacity", "0");
    if (!client) return;
    client->hud_html.scoped = 0;
    client->hud_html.aim_dot = 0;
}

// f1777: pingText = ping == -1 ? "-" : ping, coloured by COLORS.ping.
static void hud_render_ping(const int ping) {
    char text[16];
    if (ping < 0) snprintf(text, sizeof(text), "-");
    else snprintf(text, sizeof(text), "%d", ping);
    dom_text("pingText", text);
    dom_style("pingText", "color", ping >= 150 ? PING_COLOR_HIGH : ping >= 50 ? PING_COLOR_MEDIUM : PING_COLOR_LOW);
}

// The weapon rack bottom-right: rebuilt when the list changes, only the items' opacities
// (and the melee icon after a throw) when the held slot changes.
static void hud_render_loadout(const HudUiExtra *extra, const int rebuild) {
    const HtmlElem host = html_dom_by_id("weapHolder");
    if (!host) return;

    if (rebuild) {
        g_combat_hash = 0; // the new .weapStreakHolder counters start at 0: hud_combat_step rewrites them
        static char html[32768]; // up to HUD_UI_LOADOUT_ALL slots
        const int base = extra->loadout_base > 0 && extra->loadout_base < extra->loadout_size ? extra->loadout_base : extra->loadout_size;
        hud_weapon_rack_html(extra->loadout, extra->skin, extra->nametag, extra->loadout_size, base, extra->loadout_index, extra->can_throw,
                             extra->melee_icon, html, sizeof(html));
        html_dom_set_class(host, "knManyWeaps", extra->loadout_size > 4); // Object Manager: the compact rack
        html_dom_set_html(host, html);
        g_hud_ui.rack_can_throw = extra->can_throw;
        return;
    }
    const int throw_changed = extra->can_throw != g_hud_ui.rack_can_throw; // lastThrow != canThrow
    g_hud_ui.rack_can_throw = extra->can_throw;

    for (int i = 0; i < extra->loadout_size; i++) {
        char id[32];
        snprintf(id, sizeof(id), "weapItem_%d", i);
        const HtmlElem item = html_dom_by_id(id);
        if (!item) continue;
        html_dom_set_style(item, "opacity", i == extra->loadout_index ? "1" : "0.5");
        if (!throw_changed || !extra->loadout[i] || !extra->loadout[i]->melee) continue;
        const HtmlElem inner = html_dom_first_child(item); // .weapItemInner; the <img> is its last child
        HtmlElem img = inner ? html_dom_first_child(inner) : 0;
        for (HtmlElem next = img; next; next = html_dom_next(next)) img = next;
        if (img) {
            char src[256];
            html_dom_set_attr(img, "src", hud_weapon_icon_src(extra->loadout[i], extra->can_throw, extra->melee_icon, src, sizeof(src)));
        }
    }
}

// #matchInfo (top-left, next to the timer; v7 data/map.js): mode name, "on <map>".
static void hud_render_game_info(const Client *client) {
    const HtmlElem info = html_dom_by_id("matchInfo");
    const char *mode = hud_mode_name(client);
    if (!info || !mode[0]) return;

    char html[512];
    hud_game_info_html(mode, hud_map_name(client), html, sizeof(html));
    html_dom_set_html(info, html);
    hud_render_team(client);
}

// switchLeaderboard(old): Old Scoreboard (leaderType 0) shows #leaderboardHolder, whose
// #leaderContainer f1984 keeps filled with .leaderItem rows ("Empty Lobby" without players),
// and sets .topRightCounters to 400px wide (auto for leaderType 1); #killFeed shows only
// with the new board (and showKills).
static void hud_old_board_step(const Client *client) {
    HudUi *ui = &g_hud_ui;
    const ClientRenderSettings *rs = client_render_settings();
    const int old = hud_old_scoreboard(client);
    // v10 shows and fills #leaderboardHolder whatever the leaderType (hud_v10.c)
    const int board = 1;
    if (old != ui->old_board) {
        const HtmlElem counters = html_dom_query(0, ".topRightCounters"); // getElementsByClassName(..)[0]
        if (counters) html_dom_set_style(counters, "width", old ? "400px" : "auto");
        dom_display("leaderboardHolder", board ? "block" : "none");
        dom_display("killFeed", !old && rs->show_kills ? "inline-grid" : "none");
        ui->old_board = old;
        ui->old_board_hash = 0;
    }
    if (!board) return;
    char html[4096];
    hud_old_board_html(client, g_hud_override.scoreboard, html, sizeof(html));
    if (!html[0]) snprintf(html, sizeof(html), "%s", I18N("leaderboard.empty", "Empty Lobby"));
    const unsigned hash = hud_hash(html);
    if (hash == ui->old_board_hash) return;
    const HtmlElem c = html_dom_by_id("leaderContainer");
    if (c) html_dom_set_html(c, html);
    ui->old_board_hash = hash;
}

// f1987 / f1985: #centerLeaderDisplay is "inline-grid" while the scoreboard key is held;
// `html` is the hud_scoreboard_html() markup (ignored while hidden).
static void hud_render_scoreboard(const int shown, const char *html) {
    HudUi *ui = &g_hud_ui;
    const HtmlElem d = html_dom_by_id("centerLeaderDisplay");
    if (!d) return;

    if (shown) {
        const unsigned hash = hud_hash(html);
        if (ui->board_shown != 1 || hash != ui->board_hash) {
            html_dom_set_html(d, html);
            ui->board_hash = hash;
        }
    }
    if (shown != ui->board_shown) html_dom_set_display(d, shown ? "inline-grid" : "none");
    ui->board_shown = shown;
}

/* ------------------------------------------------------------ death screen / end screen */

static void hud_toggle_game_ui(int on);
static void hud_end_screen_dom(int start);
static void hud_combat_reset(void);
static double hud_now_ms(const Client *client);
static const Weapon *hud_weapon_by_name(const Game *game, const char *name);

static int g_end_result;        // io_gameEnd: 1 victory, 0 defeat, -1 draw
static int g_end_no_winner;     // the match's mode.noWinner: a defeat is "end" (ENDED), deob-10.0.4.js:223533
static char g_end_timer[32];    // "Next Round in <time>" (i18n timer.end)
static int g_end_clock_state;    // an official "t" state (hud_ui_set_end_clock_state): 2 Match Over, 3 Match Abandoned, else 0

// #endTimer: "Next Round in <time>", or v10's "t" state 2 / 3 text (generic.matchover / matchaband, :220235)
static void hud_end_timer_text(void) {
    char text[128];
    if (g_end_clock_state == 2) I18N_F(text, "generic.matchover", "MATCH OVER");
    else if (g_end_clock_state == 3) I18N_F(text, "generic.matchaband", "MATCH ABANDONED");
    else if (g_end_timer[0]) I18N_F(text, "timer.end", "Next Round in {0}", g_end_timer);
    else return;
    dom_text("endTimer", text);
}

void hud_ui_set_end_clock_state(const int state) {
    g_end_clock_state = state == 2 || state == 3 ? state : 0;
    if (html_ui_available() && html_ui_is_ready() && (g_end_clock_state || g_end_timer[0])) hud_end_timer_text();
}

// UI.toggleGameUI(j) (v7 src/libs/UI.js) while not spectating: the holders the death screen
// swaps out (j = false) and back (j = true).
static int g_hud_layout_epoch; // bumps on every pass that re-applies the HUD defaults (hud_v7modes.c follows)

static void hud_toggle_game_ui(const int on) {
    const char *block = on ? "block" : "none";
    g_hud_layout_epoch++;
    dom_display("spectateUI", "none");
    dom_display("mobileUI", on && ui_mobile_active() ? "block" : "none");
    dom_display("gameMessage", block);
    dom_display("roundMessage", block);
    dom_display("topLeftMain", on ? "inline-block" : "none");
    dom_display("topLeftMap", block);
    dom_display("topLeftMatchData", block);
    dom_display("topLeftData", on ? "inline-block" : "none");
    dom_display("topLeftBottom", block);
    dom_display("topRight", block);
    if (!on) dom_display("reloadMsg", "none"); // on: hud_render_ammo decides (valid = 0 rewrites it)
    dom_display("bottomLeftHolder", block);
    dom_display("weapHolder", on && !ui_mobile_active() ? "grid" : "none");
    dom_display("bottomRight", block);
    dom_display("deathUIHolder", on ? "none" : "block");
    dom_style("speakerDisplay", "right", on ? "380px" : "20px");
    dom_display("overlay", block);
    dom_display("vignette", block);
    dom_display("interactMsg", "none");
    // (.onGame is toggleControlUI's, not toggleGameUI's: hud_apply_visibility and its cache own it)
    // Krunker's crosshair and hit marker live on the overlay canvas hidden above.
    if (!on) {
        hud_hide_crosshair();
        hud_hide_hit();
        hud_dmg_hide_all();
    }
}

// Head-to-head counts of the death screen (player.killedBy[id], counted from the kill feed
// events: v7 counts them in io_killPlayer the same way) and the life the stats describe.
#define H2H_MAX 64
static struct {
    char name[PLAYER_NAME_SIZE];
    int they_killed_me, i_killed_them;
} g_h2h[H2H_MAX];
static int g_h2h_count;
static double g_life_start_ms = -1.0; // HUD clock of the spawn (Time Survived)
static int g_life_kills, g_life_score_start;

static int hud_h2h_find(const char *name, const int create) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < g_h2h_count; i++) {
        if (!strcmp(g_h2h[i].name, name)) return i;
    }
    if (!create || g_h2h_count >= H2H_MAX) return -1;
    snprintf(g_h2h[g_h2h_count].name, sizeof(g_h2h[0].name), "%s", name);
    g_h2h[g_h2h_count].they_killed_me = g_h2h[g_h2h_count].i_killed_them = 0;
    return g_h2h_count++;
}

// Kills by the local player (kill feed events); our deaths count in hud_ui_show_death, where
// io_killPlayer does `player.killedBy[otherPlayer.id]++` right before f1975.
static void hud_h2h_count(const char *killer, const int killer_is_you, const char *victim, const int victim_is_you) {
    (void) killer;
    if (killer_is_you && !victim_is_you) {
        const int i = hud_h2h_find(victim, 1);
        if (i >= 0) g_h2h[i].i_killed_them++;
        g_life_kills++;
    }
}

// f1974: the death screen's weapon art, img/death-ui/<weaponConfig.icon>.png (melee: icon_0_1,
// fists: icon_0).
static const char *hud_death_weapon_img(const Weapon *w, const char *icon, char *out, const size_t size) {
    if ((w && w->melee) || (icon && !strcmp(icon, FEED_MELEE_ICON))) snprintf(out, size, "./img/death-ui/icon_0_1.png");
    else snprintf(out, size, "./img/death-ui/%s.png", w && w->icon ? w->icon : icon && icon[0] ? icon : "icon_0");
    return out;
}

// iííìïïï(ms, true, null, true) (deob-10.0.7.js:23957): "<y>y <d>d <h>h <m>m <s>s " with the zero parts dropped;
// under a second it is "" (the stat row shows it empty, not "Unknown").
static void hud_readable_time(const int ms, char *out, const size_t size) {
    const long secs = ms > 0 ? ms / 1000 : 0, mins = secs / 60, hours = mins / 60, days_all = hours / 24;
    const long years = days_all / 365, days = days_all % 365;
    size_t len = 0;
    out[0] = 0;
    if (years) hb_append(out, size, &len, "%ldy ", years);
    if (days) hb_append(out, size, &len, "%ldd ", days);
    if (hours % 24) hb_append(out, size, &len, "%ldh ", hours % 24);
    if (mins % 60) hb_append(out, size, &len, "%ldm ", mins % 60);
    if (secs % 60) hb_append(out, size, &len, "%lds ", secs % 60);
}

// f1975: the death screen (#deathUIHolder). With a killer: the VS layout, the killer's card
// left (weapon [skin] name in its rarity colour and art, his kills on us, the player card
// banner, class icon, "lvl N" from the "3" class stat, alias and the picked player card stat)
// and ours right (banner, class level of our account, name), "[key] to Report" in between;
// without one "You Died". Below, the life's stats (Time Survived, Shots Fired, Accuracy, Kills,
// Score) from NET_PACKET_DEATH_INFO; a value the server did not send shows v7's "Unknown".
// The killer's [name] is rainbowText when that skin's rarity animates and rarityAnim is on
// (deob-10.0.7.js:273175: Unobtainable only, same as the kill-feed unbox line).
static void hud_death_banner(char *out, const size_t size, size_t *len, const char *url) {
    if (!url || !url[0]) return;
    hb_append(out, size, len, "<img class=\"death-row-bottom-bg\" src=\"");
    hb_append_escaped(out, size, len, url);
    hb_append(out, size, len, "\">");
}

static void hud_death_html(const Client *client, const HudKillCard *card, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    char stats[1024];
    size_t slen = 0;
    stats[0] = 0;
    if (card && card->stats) {
        static const char *const names[5] = {"Time Survived", "Shots Fired", "Accuracy", "Kills", "Score"};
        char vals[5][32];
        hud_readable_time(card->time_alive_ms, vals[0], sizeof(vals[0]));
        snprintf(vals[1], sizeof(vals[1]), "%s", card->shots >= 0 ? "" : "Unknown");
        if (card->shots >= 0) snprintf(vals[1], sizeof(vals[1]), "%d", card->shots);
        snprintf(vals[2], sizeof(vals[2]), "%s", card->accuracy && card->accuracy[0] ? card->accuracy : "Unknown");
        snprintf(vals[3], sizeof(vals[3]), "%d", card->kills);
        snprintf(vals[4], sizeof(vals[4]), "%d", card->life_score);
        for (int i = 0; i < 5; i++) {
            hb_append(stats, sizeof(stats), &slen, "<div class=\"death-stats-row\">\n\t\t\t%s : <span style=\"color:rgba(255, 255, 255, 0.7)\">",
                      names[i]);
            hb_append_escaped(stats, sizeof(stats), &slen, vals[i]); // the time survived is sent: "" under a second
            hb_append(stats, sizeof(stats), &slen, "</span>\n\t\t</div>");
        }
    }
    const int by = card && card->killer && card->killer[0];
    if (!by) {
        hb_append(out, size, &len, "<div class=\"death-ui-bottom-empty\">\n\t\t\t<div class=\"death-column-empty\"></div>\n\t\t\t<div class=\"death-column\" style=\"justify-content: center;\">"
                                   "\n\t\t\t\t<div class=\"death-row-center-self\">You</div>\n\t\t\t\t<div class=\"death-row-center-self\">Died</div>\n\t\t\t</div>"
                                   "\n\t\t\t<div class=\"death-stats\">%s</div>\n\t\t</div>", stats);
        return;
    }
    const Player *me = client->me;
    const Weapon *my_weapon = me ? me->weapon : NULL;
    char killer_img[96], my_img[96], shown[PLAYER_NAME_SIZE];
    hud_death_weapon_img(NULL, card->weapon_icon, killer_img, sizeof(killer_img));
    hud_death_weapon_img(my_weapon, NULL, my_img, sizeof(my_img));
    const int h2h = hud_h2h_find(card->killer, 0);
    const int my_class = me ? me->class_index : client->menu_class_index;
    const char *color = card->weapon_color && card->weapon_color[0] ? card->weapon_color : "rgba(255,255,255,0.7)";
    const int rainbow = card->weapon_rainbow && !client_render_settings()->disable_rarity_anim;
    hb_append(out, size, &len, "\n\t\t\t<div class=\"death-ui-bottom\" id='deathUIBottom'>\n\t\t\t\t<div class=\"death-column-empty\"></div>"
                               "\n\t\t\t\t<div class=\"death-column\" style=\"justify-content: end;\">\n\t\t\t\t\t<div class=\"death-row-left\">"
                               "\n\t\t\t\t\t\t<div class=\"death-row-weapon\">\n\t\t\t\t\t\t\t<div class=\"death-row-weapon-text%s\" style=\"color:",
              rainbow ? " rainbowText" : "");
    hb_append_escaped(out, size, &len, color);
    hb_append(out, size, &len, "\">["); // v10.0.7: no "Thrown " (its info.pj is read off a boolean, :227490)
    hb_append_escaped(out, size, &len, card->weapon ? card->weapon : "");
    hb_append(out, size, &len, "]</div>\n\t\t\t\t\t\t\t<div class=\"death-row-weapon-img\" style=\"background-image:url(%s)\"></div>\n\t\t\t\t\t\t</div>"
                               "\n\t\t\t\t\t\t<div class=\"death-row-kills\">%d</div>\n\t\t\t\t\t</div>\n\t\t\t\t\t<div class=\"death-row-bottom\">\n\t\t\t\t\t\t",
              killer_img, h2h >= 0 ? g_h2h[h2h].they_killed_me : 0);
    hud_death_banner(out, size, &len, card->killer_card_url);
    char killer_level[24] = ""; // the killer's level: none for another player while names are hidden (player_names.h)
    if (!card->hide_extras) snprintf(killer_level, sizeof(killer_level), "lvl %d", card->level > 1 ? card->level : 1);
    hb_append(out, size, &len, "\n\t\t\t\t\t\t<div class=\"death-row-class\">\n\t\t\t\t\t\t\t<img class=\"death-row-class-img\" src=\"textures/classes/icon_%d.png\">"
                               "\n\t\t\t\t\t\t\t<div class=\"death-row-class-level\">%s</div>\n\t\t\t\t\t\t</div>\n\t\t\t\t\t\t<div class=\"death-row-user\">"
                               "\n\t\t\t\t\t\t\t<div class=\"death-row-user-text\">",
              card->class_index < 0 ? 0 : card->class_index, killer_level);
    hb_append_escaped(out, size, &len, streamer_name(card->killer, shown, sizeof(shown))); // streamMode ? scrambleS(alias)
    hb_append(out, size, &len, "</div>\n\t\t\t\t\t\t\t");
    if (card->pc_stat_name && card->pc_stat_name[0]) { // "3" [2]: [pcStatIndex, value]
        hb_append(out, size, &len, "<div class=\"death-row-user-stat\">\n\t\t\t\t\t\t\t\t");
        hb_append_escaped(out, size, &len, card->pc_stat_value ? card->pc_stat_value : "");
        hb_append(out, size, &len, " <span style=\"color:#fff\">");
        hb_append_escaped(out, size, &len, card->pc_stat_name);
        hb_append(out, size, &len, "</span>\n\t\t\t\t\t\t\t</div>");
    }
    hb_append(out, size, &len, "\n\t\t\t\t\t\t</div>\n\t\t\t\t\t</div>\n\t\t\t\t</div>"
                               "\n\t\t\t\t<div class=\"death-column\" style=\"justify-content: center;\">\n\t\t\t\t\t<div class=\"death-row-center\">-</div>"
                               "\n\t\t\t\t\t<div class=\"death-row-center death-row-center-bottom\">VS</div>\n\t\t\t\t</div>"
                               "\n\t\t\t\t<div class=\"death-column\" style=\"justify-content: start;\">\n\t\t\t\t\t");
    // v10.0.7 puts '' where v10.0.x had "[key] to Report" (deob-10.0.7.js:227493)
    hb_append(out, size, &len, "\n\t\t\t\t\t<div class=\"death-row-right\">"
                               "\n\t\t\t\t\t\t<div class=\"death-row-kills\">%d</div>\n\t\t\t\t\t\t<div class=\"death-row-weapon\">"
                               "\n\t\t\t\t\t\t\t<div class=\"death-row-weapon-text\" style=\"color:rgba(255,255,255,0.7)\">[",
              h2h >= 0 ? g_h2h[h2h].i_killed_them : 0);
    hb_append_escaped(out, size, &len, my_weapon && my_weapon->name ? my_weapon->name : "");
    const AccountInfo *acc = active_account();
    hb_append(out, size, &len, "]</div>\n\t\t\t\t\t\t\t<div class=\"death-row-weapon-img-right\" style=\"background-image:url(%s)\"></div>\n\t\t\t\t\t\t</div>"
                               "\n\t\t\t\t\t</div>\n\t\t\t\t\t<div class=\"death-row-bottom\">\n\t\t\t\t\t\t", my_img);
    hud_death_banner(out, size, &len, card->my_card_url);
    hb_append(out, size, &len, "\n\t\t\t\t\t\t<div class=\"death-row-class\">"
                               "\n\t\t\t\t\t\t\t<img class=\"death-row-class-img\" src=\"textures/classes/icon_%d.png\">\n\t\t\t\t\t\t\t<div class=\"death-row-class-level\">lvl %d</div>"
                               "\n\t\t\t\t\t\t</div>\n\t\t\t\t\t\t<div class=\"death-row-user\">\n\t\t\t\t\t\t\t<div class=\"death-row-user-text\">",
              my_class < 0 ? 0 : my_class, card->my_level > 1 ? card->my_level : 1);
    hb_append_escaped(out, size, &len, acc ? player_names_account(acc->premium && !ui_setting_is_false("premiumBadge") && acc->alias[0] ? acc->alias : acc->name) : hud_my_name(client)); // premiumT > 0 && tmp.premiumBadge ? alias : name (deob-10.0.7.js:227493)
    hb_append(out, size, &len, "</div>\n\t\t\t\t\t\t</div>\n\t\t\t\t\t</div>\n\t\t\t\t</div>\n\t\t\t\t<div class=\"death-stats\">%s</div>\n\t\t\t</div>\n\t\t", stats);
}

// io_killPlayer for the local player: f1975's #deathUIHolder, uiBase.onDeathScrn and
// UI.toggleGameUI(false). `card` NULL (or no killer) is the "You Died" variant.
void hud_ui_show_death(Client *client, const HudKillCard *card) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    hud_reset_aim(client); // kill(): toggleAim(player, 0) for the local player
    HudKillCard local = card ? *card : (HudKillCard) {0};
    if (local.killer && local.killer[0]) { // player.killedBy[killer.id]++
        const int i = hud_h2h_find(local.killer, 1);
        if (i >= 0) g_h2h[i].they_killed_me++;
    }
    if (!local.weapon_icon && local.weapon) { // the killer's weapon art from its name
        const Weapon *w = hud_weapon_by_name(&client->game, local.weapon);
        if (w) local.weapon_icon = w->melee ? FEED_MELEE_ICON : w->icon;
    }
    if (!local.stats && g_life_start_ms >= 0.0) { // the life the stats describe, sampled here (the kill packet has no stats array yet)
        local.stats = 1;
        local.time_alive_ms = (int) (hud_now_ms(client) - g_life_start_ms);
        local.shots = -1;
        local.kills = g_life_kills;
        local.life_score = client->me ? client->me->score - g_life_score_start : 0;
    }
    char *html = malloc(8192);
    if (html) {
        hud_death_html(client, &local, html, 8192);
        const HtmlElem holder = html_dom_by_id("deathUIHolder");
        if (holder) html_dom_set_html(holder, html);
        free(html);
    }
    dom_display("reloadMsg", "none");
    hud_combat_reset();             // perkHolder.innerHTML = ""
    dom_text("zPerksHolder", "");
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_set_class(base, "onDeathScrn", 1);
    g_hud_ui.dead = 1;
    hud_toggle_game_ui(0);
    dom_display("deathUIHolder", "block");
}

// Official "rds" Switching Sides (game.deob.js:219253-219256): toggleGameUI(false), the death card
// hidden, uiBase.onDeathScrn; the next spawn undoes it (hud_ui_hide_death)
void hud_ui_round_switch(Client *client) {
    (void) client;
    if (!html_ui_available() || !html_ui_is_ready()) return;
    g_hud_ui.dead = 1;
    g_hud_ui.round_switch = 1;
    hud_toggle_game_ui(0);
    dom_display("deathUIHolder", "none");
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_set_class(base, "onDeathScrn", 1);
}

// Respawn: toggleGameUI(true) (toggleMenuHider drops onDeathScrn).
void hud_ui_hide_death(Client *client) {
    g_hud_ui.round_switch = 0;
    if (!g_hud_ui.dead) return;
    g_hud_ui.dead = 0;
    hud_dmg_clear();
    g_hud_ui.speed_max = 0;   // aV.Qp9.max = 0
    g_hud_ui.speed_cur = -1;
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_set_class(base, "onDeathScrn", 0);
    hud_toggle_game_ui(1);
    client->hud_html.valid = 0; // rewrite every value group (and the crosshair)
    g_hud_ui.cross_shown = -1;
}

// UI.showEndScreen(false) -> UI.hideUI(false) (incl. toggleMenu(false)), plus the
// results' #endInfo once they show. `start` (the END): showEndScreen's resets of the results'
// parts (#endMidHolder, the vote cards, the team totals, #endInfo), which the results
// (hud_end_results) fill and show later. Without it (the menu closed over the end screen:
// UI.toggleEndScreen) only #endUI and the page around it come back, like v7, whose
// toggleMenu(true) hides #endUI alone and leaves the results' parts as they were.
static void hud_end_screen_dom(const int start) {
    if (start) { // showEndScreen(false)
        dom_display("endMidHolder", "none");
        dom_display("matchVoteHolder", "none");
        dom_display("teamTotal0", "none");
        dom_display("teamTotal1", "none");
        dom_display("endInfo", "none");
        dom_display("matchEndSignupIncentives", "none"); // v10.0.2 showEndScreen
    }
    dom_display("endUI", "");
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) {
        html_dom_set_class(base, "onEndScrn", 1);
        // hideUI(false) -> toggleMenu(false) -> toggleMenuHider(false)
        html_dom_set_class(base, "onMenu", 0);
        html_dom_set_class(base, "onDeathScrn", 0);
    }
    dom_display("menuHolder", "none");
    dom_display("speakerDisplay", "block");
    dom_display("menuHider", "none");
    dom_display("gameNameHolder", "none");
    dom_display("spectButton", "none");
    html_dom_set_class(html_dom_root(), "kn-hud-visible", 0); // its !important rule would keep #inGameUI up (ui/css/hud.css)
    dom_display("inGameUI", "none");
    dom_display("customGUIHolder", "none");
    dom_display("overlay", "none");
    dom_display("vignette", "none");
    dom_display("spectateUI", "none");
    dom_display("aimRecticle", "none");
    dom_display("instructionHolder", "none");
    dom_display("baseLinks", "none");
    dom_style("speakerDisplay", "right", "20px");
    dom_display("purchaseHolder", "none");
    dom_display("consentBlock", "none");
    // io_gameEnd: victorySub.src = "./img/" + (vic|def|dra) + ".png"; shown by f1913 after the
    // end animation (the animated title itself is overlay.vicTitle, #knVicTitle here)
    const HtmlElem sub = html_dom_by_id("victorySub");
    if (sub) {
        char src[32];
        snprintf(src, sizeof(src), "./img/%s.png", vic_title_type(g_end_result, g_end_no_winner)); // io_gameEnd: victorySub.src
        html_dom_set_attr(sub, "src", src);
        html_dom_set_display(sub, g_hud_ui.end_phase == 2 ? "" : "none");
    }
    if (g_hud_ui.end_phase == 2) dom_display("endInfo", "block");
    hud_end_timer_text();
    hud_hide_crosshair();
    hud_hide_hit();
    hud_dmg_hide_all();
}

// The HUD clock: the --render-scenario clock, else under KRUNKNATIVE_FIXED_DELTA the summed frame
// steps (so a slow host replays the same timers at the scripted pace), else the wall clock.
static double g_hud_fixed_ms;
static double g_hud_fixed_last_s = -1.0;
static void hud_fixed_clock_advance(const double now_s) {
    if (g_hud_fixed_last_s < 0.0) g_hud_fixed_last_s = now_s;
    g_hud_fixed_ms += input_script_delta((float) (now_s - g_hud_fixed_last_s)) * 1000.0;
    g_hud_fixed_last_s = now_s;
}

static double hud_now_ms(const Client *client) {
    if (g_hud_clock_s >= 0.0) return g_hud_clock_s * 1000.0;
    if (input_script_fixed_delta()) return g_hud_fixed_ms;
    return client && client->window ? glfwGetTime() * 1000.0 : 0.0;
}

double hud_ui_now_ms(const Client *client) { return hud_now_ms(client); }

int hud_ui_project(const Client *client, const float x, const float y, const float z, double *sx, double *sy) {
    return hud_project(client, x, y, z, sx, sy);
}

// #knVicTitle: overlay.vicTitle on the #game-overlay canvas (below #uiBase): a full-screen
// rgba(0,0,0,.33) fill and img/<vic|def|dra>.png centred at its natural size x scale, both
// at globalAlpha = the title opacity. Created next to #game-overlay so it stacks like the
// canvas, at page ready: game-overlay.js loads the three images at startup and only draws one
// once it isReady, so on the web they must not start loading at the END (behind a CDN round
// trip the whole zoom ran before the image arrived). One <img> per type, the shown one by display.
static const char *const END_TITLE_TYPES[4] = {"vic", "def", "dra", "end"}; // "end": v10.0.4 ENDED (img/end.png)

static HtmlElem hud_end_title(void) {
    HudUi *ui = &g_hud_ui;
    if (ui->end_title) return ui->end_title;
    HtmlElem el = html_dom_by_id("knVicTitle");
    if (!el) {
        const HtmlElem canvas = html_dom_by_id("game-overlay");
        if (!canvas) return 0;
        char html[1024];
        size_t len = 0;
        hb_append(html, sizeof(html), &len, "<div id='knVicTitle' style='position:absolute;left:0;top:0;width:100%%;height:100%%;z-index:1;"
                                            "pointer-events:none;background-color:rgba(0,0,0,0.33);display:none'>");
        for (int i = 0; i < 4; i++) {
            hb_append(html, sizeof(html), &len, "<img id='knVicTitle_%s' src='./img/%s.png' style='position:absolute;left:50%%;top:50%%;"
                                                "transform:translate(-50%%,-50%%);display:none'>", END_TITLE_TYPES[i], END_TITLE_TYPES[i]);
        }
        hb_append(html, sizeof(html), &len, "</div>");
        html_dom_insert_html(canvas, HTML_INSERT_AFTER_END, html);
        el = html_dom_by_id("knVicTitle");
    }
    ui->end_title = el;
    ui->end_title_key[0] = 0;
    return el;
}

static void hud_end_title_hide(void) {
    HudUi *ui = &g_hud_ui;
    if (ui->end_title) html_dom_set_display(ui->end_title, "none");
    ui->end_title_key[0] = 0;
}

// One overlay.render frame of the title (vic_title.c): `show` = #endUI up with vicTitle.show,
// `dt_ms` = the frame's gameTimeDiff. Hidden: v7's reset branch, and the layer goes away.
static void hud_end_title_frame(const int show, const double dt_ms) {
    HudUi *ui = &g_hud_ui;
    double opacity = 0.0, scale = 1.0;
    if (!vic_title_frame(&ui->vic, show, dt_ms, &opacity, &scale)) {
        if (ui->end_title_key[0]) hud_end_title_hide();
        return;
    }
    const HtmlElem title = hud_end_title();
    if (!title) return;

    // overlay px -> CSS px: the canvas is scaled by c7 = innerHeight / #uiBase height
    float vw = 0.0f, vh = 0.0f, dpr = 1.0f;
    html_dom_viewport(&vw, &vh, &dpr);
    const float base_h = hud_ui_height();
    const double c7 = base_h > 0.0f && vh > 0.0f ? vh / base_h : 1.0;
    const char *type_name = vic_title_type(g_end_result < 0 ? -1 : g_end_result, g_end_no_winner); // io_gameEnd: vicTitle.type
    int type = 0;
    while (type < 3 && strcmp(END_TITLE_TYPES[type], type_name)) type++;
    // over an open menu (a dead player's death menu covers the page at its round end) the title goes above
    // #menuHolder (z-index 10): the animation shows there too. Otherwise it stays under the HUD as v10's canvas
    const int over_menu = html_ui_is_menu_open();
    char key[64], text[48];
    snprintf(key, sizeof(key), "%.3f|%.3f|%.4f|%d|%d", opacity, scale, c7, type, over_menu);
    if (!strcmp(key, ui->end_title_key)) return;
    html_dom_set_style(title, "z-index", over_menu ? "11" : "1");
    snprintf(ui->end_title_key, sizeof(ui->end_title_key), "%s", key);

    for (int i = 0; i < 4; i++) {
        char id[32];
        snprintf(id, sizeof(id), "knVicTitle_%s", END_TITLE_TYPES[i]);
        const HtmlElem img = html_dom_by_id(id);
        if (!img) continue;
        html_dom_set_display(img, i == type ? "block" : "none");
        if (i != type) continue;
        snprintf(text, sizeof(text), "%.2fpx", END_TITLE_W * scale * c7);
        html_dom_set_style(img, "width", text);
        snprintf(text, sizeof(text), "%.2fpx", END_TITLE_H * scale * c7);
        html_dom_set_style(img, "height", text);
    }
    fmt_opacity(opacity, text, sizeof(text));
    html_dom_set_style(title, "opacity", text);
    html_dom_set_display(title, "block");
}

// iíìííìì(accid) (deob-10.0.7.js:24307-24312): the account's picture on the user-assets host, v = the hour
static void hud_pfp_url(const int account_id, char *out, const size_t size) {
    const double v = floor((double) time(NULL) * 1000.0 / 3600000.0) * 3600000.0;
    if (account_backend() == ACCOUNT_BACKEND_KRUNKER || !backend_url()[0])
        snprintf(out, size, "https://user-assets.krunker.io/p%d/profile.png?v=%.0f", account_id, v);
    else
        snprintf(out, size, "%s/user-assets/p%d/profile.png?v=%.0f", backend_url(), account_id, v);
}

// GUI.endScreen (v7 src/ui/game.js): tab ids/names in their order.
#define END_TAB_COUNT 4
static const char *const END_TABS[END_TAB_COUNT][2] = {{"leaderboard", "Leaderboard"}, {"performance", "Performance"}, {"medals", "Medals"}, {"rewards", "Rewards"}};
static int g_end_tab;                 // GUI.endScreen.currentTab (index into END_TABS)
static int g_end_voting;              // GUI.endScreen.hasVoting: the end shows the next-match vote cards
static const Client *g_end_client;    // the client the results describe (tab switches re-render)

// config.endForm.reward (applied by the server to its endData.ed cell): "<span
// style='color:#F8C55C'>+N</span> KR", "NONE" without one; also the performance tab's funds.
static const char *hud_reward_html(const int reward, char *out, const size_t size) {
    if (reward) snprintf(out, size, "<span style='color:#F8C55C'>+%d</span> KR", reward);
    else snprintf(out, size, "NONE");
    return out;
}

void hud_ui_end_reward_cell(char *out, const size_t size, const int kr, const int skin) {
    if (!out || !size) return;
    out[0] = 0;
    size_t len = 0;
    const ViewerSkin *s = skin > 0 ? viewer_skin(skin) : NULL;
    if (s) { // `"reward" == stat && Array.isArray(cell)`: store.skins[cell[1]] (deob-10.0.7.js:226765-226767)
        const int rarity = s->rarity >= 0 && s->rarity < g_viewer_rarity_count ? s->rarity : 0;
        char thumb[512];
        store_skin_preview(skin, thumb, sizeof(thumb)); // skin.thumbnail
        hb_append(out, size, &len, "<div class='skinReward' style='border: 2px solid %s;' onclick='openSales(%d)'><img draggable='false' "
                                   "style='width: 32px;image-rendering: auto;' loading='lazy' src='%s'></div>",
                  g_viewer_rarities[rarity].color, skin, thumb);
    }
    char text[96];
    hb_append(out, size, &len, "%s", hud_reward_html(kr, text, sizeof(text))); // cell[0] || 0: endForm's text
}

void hud_ui_end_cell_info(const Client *client, const Player *player, HudEndCellInfo *out) {
    memset(out, 0, sizeof(*out));
    out->flag = -1;
    out->badge = -1;
    if (!player || player_names_extras_hidden(client && player == client->me)) return; // Hide player names: none of the others'
    const NetPlayerInfoPacket *acc = player_accounts_get(player->uid);
    const int account = acc && acc->account_id > 0;
    out->flag = player_accounts_flag(player->uid);
    out->rank = player_accounts_ranked_rank(player->uid);
    out->badge = player->cosmetics_v7.badge;
    if (!account) return;
    out->premium = (acc->flags & NET_PLAYER_INFO_PREMIUM) != 0;
    out->creator = (acc->flags & NET_PLAYER_INFO_CREATOR) != 0;
    out->featured = (acc->flags & NET_PLAYER_INFO_VERIFIED) != 0;
    out->pfp_id = out->premium ? acc->account_id : 0;
    out->clan = acc->clan;
}

void hud_ui_end_name_cell(char *out, const size_t size, size_t *len, const HudEndCellInfo *info, const char *profile_name, const char *shown,
                          const char *color) {
    static const HudEndCellInfo none = {.flag = -1, .badge = -1};
    if (!info) info = &none;
    // flagIndex > -1: "<div class='endTableFlag flag-icon flag-icon-" + flags[flagIndex][1] (deob-10.0.7.js:226756)
    const char *code = account_flag_code(info->flag);
    if (code) hb_append(out, size, len, "<div class='endTableFlag flag-icon flag-icon-%s'></div>", code);
    // the picture: ./img/player_pfp.png, the account's own for premiumT (iíìííìì(accid), :226757-226759)
    char pfp[256] = "./img/player_pfp.png";
    if (info->pfp_id > 0) hud_pfp_url((int) info->pfp_id, pfp, sizeof(pfp));
    hb_append(out, size, len, "<img class='endTablePfp' onerror='this.onerror=null;this.src=\"./img/player_pfp.png\";'src='");
    hb_append_escaped(out, size, len, pfp);
    hb_append(out, size, len, "'>");
    char scrambled[PLAYER_NAME_SIZE];
    if (profile_name) { // `href='javascript:void(0)' onclick='window.openPlayerProfile(&quot;<ed name>&quot;)'` (:226760)
        hb_append(out, size, len, "<a class='endTableN' href='javascript:void(0)' onclick='window.openPlayerProfile(&quot;");
        hb_append_escaped(out, size, len, profile_name);
        hb_append(out, size, len, "&quot;)' style='color:%s'>", color);
    } else { // no profile link while names are hidden (it is the real account's)
        hb_append(out, size, len, "<span class='endTableN' style='color:%s'>", color);
    }
    hb_append_escaped(out, size, len, streamer_name(shown ? shown : "", scrambled, sizeof(scrambled))); // streamMode ? scrambleS(alias)
    hb_append_clan(out, size, len, info->clan, "#fff"); // the clan in getClanCol(clan, "#fff") (:226761)
    hb_append(out, size, len, profile_name ? "</a>" : "</span>");
    // the badges after the link (:226762)
    if (info->creator) hb_append(out, size, len, "<i class='material-icons' style='color:#993299;margin-top:-12px;font-size:28px;vertical-align:middle;'>verified</i>");
    if (info->premium) hb_append(out, size, len, "<i class='material-icons' style='color:#FBC02D;margin-top:-12px;font-size:28px;vertical-align:middle;'>beenhere</i>");
    if (info->featured) hb_append(out, size, len, "<i class='material-icons' style='color:#40C4FF;margin-top:-12px;font-size:28px;vertical-align:middle;'>check_circle</i>");
    if (badge_get(info->badge)) {
        char tex[64], url[160];
        html_dom_asset_url(badge_texture(info->badge, tex, sizeof(tex)), url, sizeof(url));
        hb_append(out, size, len, "<img src='%s' style='margin-top:-12px;font-size:28px;vertical-align:middle;width:26px;margin-left:2px;'>", url);
    }
    // rankedRank: its icon (iîíìíîì, :98188-98191) last (:226763)
    if (info->rank > 0) {
        char url[160];
        html_dom_asset_url(ranked_rank_icon(info->rank), url, sizeof(url));
        hb_append(out, size, len, "<div class=\"endTableRanked\"><img src=\"%s\" alt=\"Rank\" class=\"endTableRankedIcon\"></div>", url);
    }
}

// f1917's row of #endTable (config.endStats: name, score, kills, deaths, reward): rank, the player cell
// (hud_ui_end_name_cell: local #fff, team mate rgba(255,255,255,0.6), else COLORS.teams[1]),
// the stats and the actions cell (end_share.c: your share button, another account's report button; none for a guest).
static void hud_end_row_html(char *out, const size_t size, size_t *len, const int rank, const int last, const char *raw,
                             const char *name, const char *color, const int score, const int kills, const int deaths, const int reward,
                             const int skin_reward, const int blank, const char *actions, const HudEndCellInfo *info) {
    hb_append(out, size, len, "<tr style='%s'><td style='color:#fff'>%d.</td><td style='position: relative;'>", last ? "border-bottom:none" : "", rank);
    hud_ui_end_name_cell(out, size, len, info, player_names_hidden() ? NULL : raw, name, color);
    char cell[768], stat[3][16]; // blank: another player's stats are not shown (Hide player names)
    cell[0] = 0;
    if (!blank) hud_ui_end_reward_cell(cell, sizeof(cell), reward, skin_reward);
    const char *reward_html = cell;
    for (int k = 0; k < 3; k++) {
        if (blank) stat[k][0] = 0;
        else snprintf(stat[k], sizeof(stat[k]), "%d", k == 0 ? score : k == 1 ? kills : deaths);
    }
    hb_append(out, size, len, "</td><td style='position: relative;'>%s</td><td style='position: relative;'>%s</td><td style='position: relative;'>%s</td>"
                              "<td style='position: relative;'>%s</td>", stat[0], stat[1], stat[2], reward_html);
    hb_append(out, size, len, "<td style='width: 1px;white-space: nowrap;padding-right: 0px;padding-left: 0px;'>%s</td></tr>", actions ? actions : "");
}

// Scenario rows (state.scoreboard [{name, score, kills?, deaths?, reward?, skinReward?, me?}]): FFA, so
// every row but ours gets COLORS.teams[1] like a live FFA table.
static int hud_end_scenario_rows_html(const Client *client, const cJSON *rows, char *out, const size_t size, size_t *len) {
    const int count = cJSON_GetArraySize(rows);
    const char *my_name = hud_raw_my_name(client); // the server's name: the rows' names are the raw ones here
    int index = 0;
    const cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(row, "name");
        const cJSON *me = cJSON_GetObjectItemCaseSensitive(row, "me");
        const char *name = cJSON_IsString(n) ? n->valuestring : "";
        const int is_you = cJSON_IsBool(me) ? cJSON_IsTrue(me) : count == 1 || (my_name[0] && !strcmp(name, my_name));
        char pname[PLAYER_NAME_SIZE];
        name = player_names_shown(-1, is_you, name, pname, sizeof(pname)); // Hide player names
#define ROW_INT(key) (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, key)) ? cJSON_GetObjectItemCaseSensitive(row, key)->valueint : 0)
        index++;
        char actions[512];
        end_share_actions_html(actions, sizeof actions, is_you, ROW_INT("level") > 0, game_config_is_custom(&client->game), name);
        // a scenario row's player: flag, rank, clan, badge and the account flags (verified / premium / creator)
        HudEndCellInfo info = {.flag = -1, .badge = -1};
        if (!player_names_extras_hidden(is_you)) {
            const cJSON *clan = cJSON_GetObjectItemCaseSensitive(row, "clan");
            info.flag = cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, "flagIndex")) ? ROW_INT("flagIndex") : -1;
            info.rank = ROW_INT("rankedRank") > 0 ? ROW_INT("rankedRank") : 0;
            info.badge = cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(row, "badge")) ? ROW_INT("badge") : -1;
            info.featured = ROW_INT("verified") != 0;
            info.premium = ROW_INT("premium") != 0;
            info.creator = ROW_INT("creator") != 0;
            info.clan = cJSON_IsString(clan) ? clan->valuestring : NULL;
        }
        hud_end_row_html(out, size, len, index, index >= count, name, name, is_you ? "#fff" : FEED_COLOR_ENEMY,
                         ROW_INT("score"), ROW_INT("kills"), ROW_INT("deaths"), ROW_INT("reward"), ROW_INT("skinReward"),
                         player_names_extras_hidden(is_you), actions,
                         &info);
#undef ROW_INT
    }
    return count;
}

// tabs.leaderboard: <table id="endTable"> filled like f1917 (endStats sid, name, score,
// kills, deaths, reward).
static void hud_end_leaderboard_html(const Client *client, char *out, const size_t size, size_t *len) {
    // The live table: the mode's endStats columns, the same rows the end screen writes into #endTable
    // (hud_modes_end_screen). Without the mode's end packet the default columns below.
    char *live = malloc(HUD_MODES_END_TABLE_HTML);
    if (live && hud_modes_end_table_html(client, live, HUD_MODES_END_TABLE_HTML)) {
        hb_append(out, size, len, "<table id=\"endTable\">%s</table>", live);
        free(live);
        return;
    }
    free(live);
    hb_append(out, size, len, "<table id=\"endTable\"><tr><th id='endlb_rank'>#</th><th id='endlb_name'>Name</th><th id='endlb_score'>Score</th>"
                              "<th id='endlb_kills'>Kills</th><th id='endlb_deaths'>Deaths</th><th id='endlb_reward'>Reward</th><th></th></tr><tr height='20px;' style='border-bottom:0'></tr>");
    if (cJSON_IsArray(g_hud_override.scoreboard) && hud_end_scenario_rows_html(client, g_hud_override.scoreboard, out, size, len)) {
        hb_append(out, size, len, "</table>");
        return;
    }

    const Player *players[HUD_BOARD_PLAYERS_MAX];
    int count = client->game.players ? hud_sorted_players(client, players, HUD_BOARD_PLAYERS_MAX) : 0;
    if (count == 0 && client->me) {
        players[0] = client->me;
        count = 1;
    }
    for (int i = 0; i < count; i++) {
        const Player *p = players[i];
        // localTeam = player.team || (spectating ? 1 : 0); a teamless (FFA) player's team is
        // null there, so `0 == null` makes every other FFA row red.
        const int local_team = client->me && client->me->team ? client->me->team : spectate_active() ? 1 : 0;
        const char *color = p == client->me ? "#fff" : p->team && p->team == local_team ? "rgba(255,255,255,0.6)" : FEED_COLOR_ENEMY;
        char pname[PLAYER_NAME_SIZE], actions[512];
        const char *shown = hud_player_name(client, p, pname, sizeof(pname));
        const NetPlayerInfoPacket *acc = player_accounts_get(p->uid);
        end_share_actions_html(actions, sizeof actions, p == client->me, acc && acc->level > 0 && !player_names_extras_hidden(0),
                               game_config_is_custom(&client->game), hud_raw_player_name(client, p)); // the account name, not a shown alias
        HudEndCellInfo info;
        hud_ui_end_cell_info(client, p, &info);
        hud_end_row_html(out, size, len, i + 1, i + 1 >= count, hud_raw_player_name(client, p), shown, color, p->score, (int) p->kills,
                         (int) p->deaths, p->reward, p->skin_reward, player_names_extras_hidden(p == client->me), actions, &info);
    }
    hb_append(out, size, len, "</table>");
}

static int hud_end_stat_index(const char *const *stats, const char *key) {
    for (int i = 0; stats && stats[i]; i++)
        if (!strcmp(stats[i], key)) return i;
    return -1;
}

// The local player's end stats, iiíïíïï (deob-10.0.7.js:25068-25100), read off the server's end rows (MODE_END, in its
// endSort order) with the mode's endStats: rank = the row's place (0 = no row: "#0"), score = the scoreStat cell
// (mode.scoreStat, else "points" when listed, else "score"), kills = kills + melees, deaths = deaths + setbacks (a
// key the endStats lack counts 0), funds = the reward cell, else MMR, else "NONE". 0 without the end rows.
static int hud_end_my_stats(const Client *client, int *rank, int *score, int *kills, int *deaths, char *funds,
                            const size_t funds_size) {
    int uids[NET_END_ROWS_MAX]; // the rank of a row past 16 too (NET_EXT_KN_END_ROW)
    const int rows = hud_modes_end_rows(uids, NET_END_ROWS_MAX);
    const Player *me = client->me;
    if (!rows || !me) return 0;
    const char *const *stats = hud_modes_end_stats(client);
    const GameModeConfig *mc = client->game.mode ? &client->game.mode->config : NULL;
    *rank = 0;
    for (int i = 0; i < rows; i++)
        if (uids[i] == me->uid) *rank = i + 1;
    char cell[96];
#define END_CELL(key) (hud_end_stat_index(stats, key) >= 0 ? (hud_modes_end_cell(me, key, cell, sizeof(cell)), atoi(cell)) : 0)
    const char *score_stat = mc && mc->score_stat ? mc->score_stat : hud_end_stat_index(stats, "points") >= 0 ? "points" : "score";
    *score = END_CELL(score_stat);
    *kills = END_CELL("kills") + END_CELL("melees");
    *deaths = END_CELL("deaths") + END_CELL("setbacks");
    const int mmr = END_CELL("MMR");
#undef END_CELL
    if (hud_end_stat_index(stats, "reward") >= 0) hud_modes_end_cell(me, "reward", funds, funds_size);
    else if (mmr) snprintf(funds, funds_size, "%d", mmr);
    else snprintf(funds, funds_size, "NONE");
    return 1;
}

// tabs.performance.gen(): the Battle Pass section (an account's), then Account Level, Combat Earnings and Combat
// Record (hud_v10.c) with stats = iiíïíïï (hud_end_my_stats). Without the server's end rows (an offline game, a
// scenario) the stats come from the players: rank by the board order, the player's score / kills / deaths / reward.
static void hud_end_performance_html(const Client *client, char *out, const size_t size, size_t *len) {
    const Player *me = client->me;
    const GameModeConfig *mc = client->game.mode ? &client->game.mode->config : NULL;
    int rank = 1, score, kills, deaths;
    char kr[96];
    if (!hud_end_my_stats(client, &rank, &score, &kills, &deaths, kr, sizeof(kr))) {
        const Player *players[HUD_BOARD_PLAYERS_MAX];
        const int count = client->game.players ? hud_sorted_players(client, players, HUD_BOARD_PLAYERS_MAX) : 0;
        for (int i = 0; i < count; i++) {
            if (players[i] == client->me) rank = i + 1;
        }
        score = me ? me->score : 0;
        kills = me ? (int) me->kills : 0;
        deaths = me ? (int) me->deaths : 0;
        hud_reward_html(me ? me->reward : 0, kr, sizeof(kr));
    }
    // Battle Pass: #endBPLayout only when account && !isCustom && bpData (deob-10.0.7.js:209967; battlepass_ui.c). A
    // custom game's challenge can still bring a tmpBPData from kn_brain: the section stays hidden there.
    StrBuf bp = {0};
    if (!game_config_is_custom(&client->game) && battlepass_ui_end_html(&bp)) {
        char *html = sb_finish(&bp);
        hb_append(out, size, len, "%s", html);
        free(html);
    } else {
        sb_free(&bp);
    }
    // v10: Account Level, Combat Earnings + Combat Record (hud_v10.c); mode.scoreLabel, mode.noScoreXP (:209959, :209965)
    hud_v10_end_performance_html(out, size, len, kr, score, mc && mc->score_label ? mc->score_label : "Score", kills, deaths,
                                 rank, mc && mc->no_score_xp);
}

// ---- WP-E part 2c: the Medals and Rewards tabs, the completed challenge cards

static NetEndMedalsPacket g_end_medals; // endData.mdls of this end (NET_PACKET_END_MEDALS)
static void hud_end_card_render(const Client *client);
#define END_REWARD_SKINS_MAX 16
static int g_end_skins[END_REWARD_SKINS_MAX][2]; // matchRewardSummary.skins [{i, c}]
static int g_end_skin_count;

void hud_ui_set_end_medals(const NetEndMedalsPacket *packet) {
    if (packet) g_end_medals = *packet;
    if (g_end_medals.count > PLAYER_MEDAL_SLOTS) g_end_medals.count = PLAYER_MEDAL_SLOTS;
    if (g_hud_ui.ended && g_hud_ui.end_phase == 2 && g_end_tab == 2 && g_end_client) hud_end_card_render(g_end_client);
}

// CHALLENGE_COMPLETED during the match with REW.jnk (deob-10.0.7.js:225219): matchRewardSummary.junk += parseFloat(jnk),
// which the end screen's Rewards tab shows as its Junk card ("<x.xx> Junk", tabs.rewards.gen :210029-210052)
void hud_ui_add_reward_junk(const double junk) {
    if (isfinite(junk)) g_end_junk += junk;
}

// io_challengeCompleted: a challenge's skins go to matchRewardSummary.skins (counted)
void hud_ui_add_reward_skin(const int skin) {
    for (int i = 0; i < g_end_skin_count; i++) {
        if (g_end_skins[i][0] == skin) {
            g_end_skins[i][1]++;
            return;
        }
    }
    if (g_end_skin_count >= END_REWARD_SKINS_MAX) return;
    g_end_skins[g_end_skin_count][0] = skin;
    g_end_skins[g_end_skin_count][1] = 1;
    g_end_skin_count++;
}

// io_challengeCompleted(index) at the end: a .endChalCard into #endChals ("Completed!")
void hud_ui_end_challenge_completed(const int icon, const char *name) {
    const HtmlElem holder = html_dom_by_id("endChals");
    if (!holder) return;
    char html[512];
    size_t len = 0;
    html[0] = 0;
    hb_append(html, sizeof(html), &len, "<div class='endChalCard' onclick='showWindow(33, true)' onmouseenter='playTick()'><img class='endChalImg' src='./img/chals/icon_%d.png' /><div class='endChalRight'>", icon);
    hb_append_escaped(html, sizeof(html), &len, name ? name : "");
    hb_append(html, sizeof(html), &len, "<div class='endChalDesc'>Completed!</div></div></div>");
    html_dom_insert_html(holder, HTML_INSERT_BEFORE_END, html);
}

// UPDATE_CHALLENGE_REWARDS' titles (deob-10.0.7.js:215181-215184): a .endChalCard into #endChals per title won, its
// icon in the title's tag style, the title as a .leaderTitle tag (_iiiiìïí(id, true)) or "Title", "Title unlocked!"
void hud_ui_end_title_unlocked(const int title_id) {
    const HtmlElem holder = html_dom_by_id("endChals");
    if (!holder) return;
    const cJSON *t = v10_customize_title_get(title_id);
    StrBuf style = {0};
    v10_customize_title_style(&style, t);
    char *st = sb_finish(&style);
    StrBuf sb = {0};
    sb_appendf(&sb, "<div class='endChalCard' onclick='showTitlesWindow()' onmouseenter='playTick()'><div class='endChalImg endChalTitleIco' style='%s'>"
                    "<span class='material-icons'>workspace_premium</span></div><div class='endChalRight'>", st);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(t, "name"));
    if (t) {
        sb_appendf(&sb, "<span class='leaderTitle' style='%s'>", st);
        sb_append_esc(&sb, name ? name : "");
        sb_append(&sb, "</span>");
    } else {
        sb_append_esc(&sb, I18N("chall.reward.title", "Title"));
    }
    sb_append(&sb, "<div class='endChalDesc'>");
    sb_append_esc(&sb, I18N("chall.reward.titleUnlocked", "Title unlocked!"));
    sb_append(&sb, "</div></div></div>");
    char *html = sb_finish(&sb);
    html_dom_insert_html(holder, HTML_INSERT_BEFORE_END, html);
    free(html);
    free(st);
}

// CHALLENGE_COMPLETED during the match (deob-10.0.7.js:225218-225219): io_addChat(-1, null, html, 1), always shown
void hud_ui_challenge_mid_game(const char *name) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    StrBuf sb = {0};
    sb_append(&sb, "<span style='color:#fff'>Finish the game to complete:</span> <span style='color:#FBC02D'>[");
    sb_append_esc(&sb, name ? name : "");
    sb_append(&sb, "]</span> challenge");
    char *markup = sb_finish(&sb);
    hud_add_chat_markup(markup);
    free(markup);
}

// tabs.medals.gen(): medal_<i> on badge_0, the name and "x<count>"
static void hud_end_medals_html(char *out, const size_t size, size_t *len) {
    if (!g_end_medals.count) {
        hb_append(out, size, len, "<div style=\"text-align:center;color:#fff;font-size:30px;background-color:rgba(0, 0, 0, 0.4);border-radius:6px;padding:20px;\">You didnt earn any medals this game!</div>");
        return;
    }
    hb_append(out, size, len, "<div id='medalTable'>");
    for (int i = 0; i < g_end_medals.count; i++) {
        const int index = g_end_medals.medals[i].index;
        if (index >= PROGRESSION_MEDAL_COUNT) continue;
        hb_append(out, size, len, "<div class='medalCard'><div class='medalImg' style='background-image: url(./img/medals/medal_%d.png), url(./img/medals/badge_0.svg)'></div>"
                                  "<div class='medalTxt'>%s</div><div class='medalTxt'>x%d</div></div>", index, g_progression_medals[index], g_end_medals.medals[i].count);
    }
    hb_append(out, size, len, "</div>");
}

// tabs.rewards.gen() (deob-10.0.7.js:210029-210052): matchRewardSummary, the found Junk's card first (rarity 2's
// border, "<x.xx> Junk"), then the skins: a spray (type 4) as its animated sheet (one @keyframes sprayAnmD<frames>
// per sheet length, 120 px a frame), a card (type 16) as .rewCardImg, the rest as .rewItemImg.
static void hud_end_rewards_html(char *out, const size_t size, size_t *len) {
    if (!(g_end_junk != 0.0) && !g_end_skin_count) {
        hb_append(out, size, len, "<div style=\"text-align:center;color:#fff;font-size:30px;background-color:rgba(0, 0, 0, 0.4);border-radius:6px;padding:20px;\">You didnt earn any rewards this game!</div>");
        return;
    }
    hb_append(out, size, len, "<div id='rewardTable'>");
    if (g_end_junk != 0.0)
        hb_append(out, size, len, "<div class='rewItemHolder' style='border: 2px solid %s;'><img draggable='false' class='rewJunkImg' loading='lazy' "
                                  "src='./img/frvr-ui/junk-symbol.svg'><div class='rewItemN'>%.2f Junk</div></div>",
                  g_viewer_rarity_count > 2 ? g_viewer_rarities[2].color : "#fff", g_end_junk);
    int frames[END_REWARD_SKINS_MAX], frame_n = 0;
    for (int i = 0; i < g_end_skin_count; i++) {
        const ViewerSkin *skin = viewer_skin(g_end_skins[i][0]);
        if (!skin) continue;
        char url[256];
        store_skin_preview(g_end_skins[i][0], url, sizeof(url));
        const int rarity = skin->rarity >= 0 && skin->rarity < g_viewer_rarity_count ? skin->rarity : 0;
        hb_append(out, size, len, "<div class='rewItemHolder' style='border: 2px solid %s;' onclick='viewItem(%d)'>", g_viewer_rarities[rarity].color, g_end_skins[i][0]);
        if (skin->type == 4) {
            hb_append(out, size, len, "<div class='rewItemSprayImg' style='background: url(&quot;%s&quot;);", url);
            if (skin->frames > 0) // iííìíìí(skin, "sprayAnmD") (:24393)
                hb_append(out, size, len, "animation: sprayAnmD%d %.15gs steps(%d) infinite;", skin->frames, 1 + skin->frame_t / 1000.0, skin->frames);
            hb_append(out, size, len, "'></div>");
            int k = 0;
            while (k < frame_n && frames[k] != skin->frames) k++;
            if (skin->frames > 0 && k == frame_n) frames[frame_n++] = skin->frames;
        } else {
            hb_append(out, size, len, "<img draggable='false' class='%s' loading='lazy' src='%s'>", skin->type == 16 ? "rewCardImg" : "rewItemImg", url);
        }
        hb_append(out, size, len, "<div class='rewItemN'>");
        hb_append_escaped(out, size, len, skin->name ? skin->name : "");
        hb_append(out, size, len, "</div><div class='rewItemCnt'>x%d</div></div>", g_end_skins[i][1]);
    }
    hb_append(out, size, len, "</div>");
    if (frame_n) {
        hb_append(out, size, len, "<style>");
        for (int k = 0; k < frame_n; k++) hb_append(out, size, len, "@keyframes sprayAnmD%d {100%%{background-position:-%dpx}}", frames[k], 120 * frames[k]);
        hb_append(out, size, len, "</style>");
    }
}

// GUI.endScreen.show(): .endCard with the tab headers (not spectating) and the current tab.
static void hud_end_card_html(const Client *client, char *out, const size_t size) {
    size_t len = 0;
    out[0] = 0;
    // spectators (no player of ours: f1912's v11860 = true) get the leaderboard without headers
    const int spectator = spectate_active() || !client->me;
    hb_append(out, size, &len, "<div class=\"endCard\">");
    if (!spectator) {
        hb_append(out, size, &len, "<div id='tabHolder'>");
        for (int i = 0; i < END_TAB_COUNT; i++) {
            hb_append(out, size, &len, "<div class=\"tabHeader %s\"\n\t\t\t\t\t\tonmouseenter=\"playTick()\" onclick=\"GUI.endScreen.changeTab('%s')\">%s</div>",
                i == g_end_tab ? "selected" : "", END_TABS[i][0], END_TABS[i][1]);
        }
        hb_append(out, size, &len, "</div>");
    } else {
        g_end_tab = 0;
    }
    // #endLayoutHolder: 545 px at most under the vote cards (deob-10.0.7.js:210087 `hasVoting ? max-height:545px`)
    hb_append(out, size, &len, "\n\t\t\t\t\t<div id=\"endLayoutHolder\" class=\"tabBody\"%s>", g_end_voting ? " style=\"max-height:545px\"" : "");
    switch (g_end_tab) {
        case 1:
            hud_end_performance_html(client, out, size, &len);
            break;
        case 2: // tabs.medals: endData.mdls (NET_PACKET_END_MEDALS, WP-E part 2c)
            hud_end_medals_html(out, size, &len);
            break;
        case 3: // tabs.rewards: matchRewardSummary (challenge skins; none without an account)
            hud_end_rewards_html(out, size, &len);
            break;
        default:
            hud_end_leaderboard_html(client, out, size, &len);
            break;
    }
    hb_append(out, size, &len, "</div></div>");
    // v10's #endButtonsHolder (GUI.endScreen.show, g:203333-203342): after .endCard, in #endTabbedView
    hb_append(out, size, &len, "<div id=\"endButtonsHolder\" class=\"endButtonsHolder\">%s"
              "<div id=\"collectRewardsButtonContainer\" class=\"collectRewardsButtonContainer\" style=\"position: relative;\"></div></div>",
              hud_endscreen_v10_end_button_html(client));
}

static void hud_end_card_render(const Client *client) {
    enum { END_CARD_HTML = HUD_MODES_END_TABLE_HTML + 24576 }; // the leaderboard tab's table and the card around it
    char *html = malloc(END_CARD_HTML);
    if (!html) return;
    hud_end_card_html(client, html, END_CARD_HTML);
    const HtmlElem view = html_dom_by_id("endTabbedView");
    if (view) html_dom_set_html(view, html);
    hud_endscreen_v10_shown(); // v10 show(): the rank, earnings, raid promo and Collect Rewards mount
    hud_v10_end_signup_place(); // the card's height sets the Double XP button's place: the banner follows it
    free(html);
}

static void hud_end_results(const Client *client);

// --render-scenario: the results at once (endscreen.results), without config.endAnim.
void hud_ui_end_results_now(const Client *client) {
    if (!g_hud_ui.ended || g_hud_ui.end_phase != 1) return;
    g_hud_ui.end_phase = 2;
    hud_end_results(client);
}

// The current tab again (the Battle Pass's bpData came in after the results were shown).
void hud_ui_end_refresh(void) {
    if (g_hud_ui.ended && g_hud_ui.end_phase == 2 && g_end_tab == 1 && g_end_client) hud_end_card_render(g_end_client);
}

// GUI.endScreen.changeTab(id) (the tab headers' onclick).
void hud_ui_end_screen_tab(const char *tab) {
    for (int i = 0; tab && i < END_TAB_COUNT; i++) {
        if (strcmp(tab, END_TABS[i][0]) != 0) continue;
        g_end_tab = i;
        if (g_hud_ui.ended && g_hud_ui.end_phase == 2 && g_end_client) hud_end_card_render(g_end_client);
        return;
    }
}

// f1912 + f1913 + f1915 + f1916: the results after config.endAnim.
static void hud_end_results(const Client *client) {
    dom_display("endInfo", "block");
    // no infoHolder here: the END's hideUI hid it in game (hud_ui_show_end_screen). The
    // direct-results path (endscreen.results, ingame-endscreen-late) keeps its own footer.
    dom_style("endUI", "background-color", "transparent");
    dom_display("victorySub", "");              // f1913
    hud_end_title_hide();                       // overlay.vicTitle.show = false
    dom_style("endAHolderR", "opacity", "1");
    dom_style("endAHolderL", "opacity", "1");
    if (!active_account() || !active_account()->premium) { // the ad slots of a non-premium player
        dom_display("endAHolderL", "inline-block");
        dom_display("endAHolderR", "inline-block");
    } else {
        dom_display("endAHolderL", "none");
        dom_display("endAHolderR", "none");
    }
    // WP-E: f1915 endData.mts cards (lobby_events.c), then f1916's
    // `endMidHolder.style.top = mts.length <= 1 ? "205px" : "310px"`: the results start right below
    // the vote cards (#matchVoteHolder, top 220px + 100px). Without a top, #endMidHolder hangs from
    // its `bottom: 150px` and a short leaderboard leaves a wide gap under the votes.
    // endScreen.init's hasVoting = !(isRanked || mts.length <= 1) (deob-10.0.7.js:226711): the cards are up
    g_end_voting = lobby_vote_show();
    dom_style("endMidHolder", "top", g_end_voting ? "310px" : "205px");
    // f1916: the team totals of a team mode
    const GameMode *mode = client->game.mode;
    if (mode && mode->config.teams) {
        char html[512];
        // teamNm1 / teamNm2's text (deob-10.0.7.js:226723-226724, :226386-226387)
        char n1[64], n2[64];
        size_t l1 = 0, l2 = 0;
        n1[0] = n2[0] = 0;
        hb_append_escaped(n1, sizeof(n1), &l1, mode_team_name(&client->game, 1));
        hb_append_escaped(n2, sizeof(n2), &l2, mode_team_name(&client->game, 2));
        // the trophy goes to the END's winner team (v10 teamTotal0 / 1, deob-10.0.3.js:257452: `winTeam == 1`): MODE_END's
        // winner team once it is in. Only before it, the team is read off our own result; a public match's defeat for
        // everyone (winner -1, deob-10.0.3.js:221681) has MODE_END say -1, so no team gets one.
        const int known = hud_modes_end_winner_team();
        const int winner = known ? known : g_end_result < 0 ? 0 : g_end_result ? (client->me ? client->me->team : 0) : (client->me ? 3 - client->me->team : 0);
        snprintf(html, sizeof(html), "%s<span class=\"teamTotalN0\">%s</span><span class=\"teamTotalScore\">%d</span>",
                 winner == 1 ? "<div class='material-icons teamWin0'>emoji_events</div>" : "", n1, mode->team_scores[1]);
        HtmlElem t = html_dom_by_id("teamTotal0");
        if (t) html_dom_set_html(t, html);
        snprintf(html, sizeof(html), "<span class=\"teamTotalScore\">%d</span><span class=\"teamTotalN1\">%s</span>%s",
                 mode->team_scores[2], n2, winner == 2 ? "<div class='material-icons teamWin1'>emoji_events</div>" : "");
        if ((t = html_dom_by_id("teamTotal1"))) html_dom_set_html(t, html);
        dom_display("teamTotal0", "inline-block");
        dom_display("teamTotal1", "inline-block");
    } else {
        dom_display("teamTotal0", "none");
        dom_display("teamTotal1", "none");
    }
    dom_display("endMidHolder", "inline-block");

    g_end_client = client;
    hud_endscreen_v10_results(hud_now_ms(client)); // endScreen.init: autoCollectTime = now + 10 s (5 s after the END)
    // GUI.endScreen.init(): changeTab(spectating || isCustom ? "leaderboard" : "performance") (deob-10.0.7.js:210069).
    // The offline sandbox is hosted as custom on its server, but v10's sandbox is not custom (hud_votekick.c)
    const int custom = game_config_is_custom(&client->game) && !client->game.is_sandbox && !client->offline;
    g_end_tab = spectate_active() || !client->me || custom ? 0 : 1;
    hud_end_card_render(client);
    hud_v10_end_signup(1); // v10: a guest's signup incentive under the results (init's last callback)
}

// Per frame (overlay.render runs every frame): the results once config.endAnim ran out (f1912 ->
// f1913: vicTitle.show = false), else one vicTitle step. Its dt is the frame's gameTimeDiff:
// the frame time clamped to config.dltMx and NOT scaled by the round-end slow motion: v10's
// game loop hands overlay.render the copy it takes before the endAnim scale (v10:219855
// `_69430 = _69429` ahead of `_69429 *= endAnimationTimer / endAnim`), unlike v7.
// The title always plays its animation: an open menu does not reset it (KrunkNative: v10's
// toggleMenu(true) hid #endUI and with it the title; a dead player's death menu is open at its
// round end, and its title must still play: hud_end_title_frame lifts it above the menu).
static void hud_end_step(const Client *client, const double now_ms) {
    HudUi *ui = &g_hud_ui;
    double dt = ui->tick_last_ms >= 0.0 ? now_ms - ui->tick_last_ms : 0.0;
    ui->tick_last_ms = now_ms;
    if (g_hud_clock_s >= 0.0 && dt > 1000.0 / 60.0 + 0.5) { // a scenario clock jump (replayed below)
        ui->tick_jump_ms = dt - 1000.0 / 60.0;
        dt = 1000.0 / 60.0;
    }
    dt = input_script_delta((float) (dt / 1000.0)) * 1000.0; // KRUNKNATIVE_FIXED_DELTA: the game's frame step
    dt = dt > 0.0 ? (dt < VIC_TITLE_DT_MAX_MS ? dt : VIC_TITLE_DT_MAX_MS) : 0.0;
    // setTimeout(endAnim) runs from io_gameEnd, which v10 handles ahead of that frame's render; the
    // 1e-3 ms only absorbs the rounding of a 60 Hz clock summed over 5 s (--render-scenario)
    if (ui->ended && ui->end_phase == 1 && now_ms - ui->end_start_ms >= END_ANIM_MS - 1e-3) {
        ui->end_phase = 2;
        hud_end_results(client); // hides the title
    }
    if (ui->ended && ui->end_phase == 2) hud_v10_end_signup_tick();
    if (ui->end_title_only && now_ms - ui->end_start_ms >= END_ANIM_MS - 1e-3) ui->end_title_only = 0; // the title alone is done
    // Krunker Strike's round end draws its own title (strike_hud.c: the victory banner, then the lean screen),
    // so v10's canvas title stays off there: one result message on screen at a time
    const int show = (ui->ended && ui->end_phase == 1 || ui->end_title_only) && !strike_ui_active();
    if (g_hud_clock_s >= 0.0 && show) {
        // --render-scenario: the pinned clock jumps to the capture time; replay the jump as the
        // 60 Hz frames it stands for, so a capture `after_ms` past the END shows that frame.
        double left = ui->tick_jump_ms;
        ui->tick_jump_ms = 0.0;
        for (; left > 0.0; left -= 1000.0 / 60.0) hud_end_title_frame(show, left < 1000.0 / 60.0 ? left : 1000.0 / 60.0);
    }
    hud_end_title_frame(show, dt);
}

// A round end for a player who is dead or out of the game (game_events.c events_end, not a type 1 end):
// the result title and its animation alone. The end screen (#endUI, the results, the pointer) stays
// as it is, so the death card / death menu carry on; the title runs for END_ANIM_MS (hud_end_step).
void hud_ui_show_end_title(Client *client, const int result) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    HudUi *ui = &g_hud_ui;
    if (ui->ended) return; // the end screen runs its own title
    g_end_result = result;
    g_end_no_winner = client && client->game.mode && client->game.mode->config.no_winner;
    ui->end_title_only = 1;
    ui->end_start_ms = hud_now_ms(client);
}

void hud_ui_show_end_screen(Client *client, const int result, const char *next_round) {
    if (!html_ui_available() || !html_ui_is_ready()) return;
    HudUi *ui = &g_hud_ui;
    g_end_result = result;
    g_end_no_winner = client && client->game.mode && client->game.mode->config.no_winner;
    snprintf(g_end_timer, sizeof(g_end_timer), "%s", next_round ? next_round : "");
    ui->end_title_only = 0; // the full end screen runs the title (hud_end_step)
    if (!ui->ended) {
        // the END: showEndScreen + vicTitle.show; later calls only refresh the countdown.
        // hideUI(false) -> toggleMenu(false): a menu open at the END goes (UI.toggleWindow(false)
        // first); the pointer stays as it was, like v7's CONTROLS: free (and turning nothing)
        // through the title when the menu had it, until a click or the results (pointer_lock.h).
        if (html_ui_is_menu_open()) {
            html_ui_set_menu_open(0);
            menu_apply_open(0);
        }
        ui->ended = 1;
        ui->end_phase = 1;
        client_pointer_update(client);
        hud_v10_end_signup(0); // showEndScreen: matchEndSignupIncentives hidden until the results
        ui->end_start_ms = hud_now_ms(client);
        hud_endscreen_v10_begin(client, ui->end_start_ms); // showEndScreen: the raid roll and the held items
        dom_style("endUI", "background-color", "");
        hud_end_screen_dom(1); // the title draws from this frame's HUD tick on (overlay.render after io_gameEnd)
        // UI.showEndScreen -> hideUI(false) -> toggleGameUI(false): infoHolder is hidden in game
        // (deob-10.0.3.js:180800), during the title and the results alike.
        if (hud_in_game(client)) dom_display("infoHolder", "none");
        return;
    }
    hud_end_timer_text();
}

// 1 while the end screen shows its clickable results (Krunker frees the pointer at
// round end so the tabs can be clicked); main.c routes mouse input to the page then.
int hud_ui_end_screen_interactive(void) {
    return g_hud_ui.ended && g_hud_ui.end_phase == 2;
}

// 1 from the END to the next INIT (title animation or results): the end screen takes
// precedence over the menu. showEndScreen -> hideUI() sets UI.active = false, so losing the
// pointer lock (toggleControlUI(false)) shows no #instructionHolder; only toggleEndScreen
// (Escape once the results show) brings the menu in front.
int hud_ui_end_screen_up(void) {
    return g_hud_ui.ended && g_hud_ui.end_phase != 0;
}

// UI.toggleEndScreen() (UI.js), reached through pressButton(27) (Escape) and
// CONTROLS.toggle(true) while the controls are locked (controller Start). Only once the
// results show (hasEndScreen && #endInfo block): with the menu over them (#endUI hidden)
// they come back (#endUI/#endInfo/#victorySub shown, #menuHolder hidden, hideUI() - the
// visibility pass re-applies hud_end_screen_dom when the menu closes) and the pointer
// stays free for the results; otherwise toggleMenu(true). Returns 1 when it acted.
int hud_ui_toggle_end_screen(Client *client) {
    if (!client || !hud_ui_end_screen_up()) return 0;
    if (!hud_ui_end_screen_interactive()) return 1; // title animation: #endInfo not shown yet, nothing toggles
    if (html_ui_is_menu_open()) {
        client_set_menu_open(client, 0); // the results keep the pointer free: CONTROLS stay disabled (pointer_lock.h)
        dom_display("endUI", "");
        const HtmlElem base = html_dom_by_id("uiBase");
        if (base) html_dom_set_class(base, "onEndScrn", 1);
        dom_display("endInfo", "block");
        dom_display("victorySub", "");
        dom_display("menuHolder", "none");
    } else {
        client_set_menu_open(client, 1);
    }
    return 1;
}

// The next round started (net INIT): undo hud_ui_show_end_screen. Krunker drops the end
// screen through toggleMenu(true) (endUI display none) and, on spawn, toggleMenu(false) +
// toggleGameUI(true) + aV.hits.length = 0; the menu or the HUD comes back per the
// current state on the next tick.
void hud_ui_hide_end_screen(Client *client) {
    HudUi *ui = &g_hud_ui;
    if (ui->end_title_only) { // a title alone (hud_ui_show_end_title) ends with the round too
        ui->end_title_only = 0;
        hud_end_title_hide();
    }
    if (!ui->ended) return;
    ui->ended = 0;
    ui->end_phase = 0;
    if (client) client_pointer_update(client); // the next round: locked again unless the menu is up
    g_end_timer[0] = 0;
    g_end_clock_state = 0;
    // WP-E part 2c: a new game: endData.mdls, matchRewardSummary = {} and endChals.innerHTML = ""
    memset(&g_end_medals, 0, sizeof(g_end_medals));
    g_end_skin_count = 0;
    g_end_junk = 0.0;
    hud_endscreen_v10_reset(); // the held skins, the overlay and the collect state of that end
    battlepass_ui_end_clear(); // v7.1.4: the next end screen's bpData comes with its own commit
    if (!html_ui_available() || !html_ui_is_ready()) return;
    const HtmlElem chals = html_dom_by_id("endChals");
    if (chals) html_dom_set_html(chals, "");

    dom_display("endUI", "none");
    dom_display("endInfo", "none");
    dom_display("endMidHolder", "none");
    dom_display("victorySub", "none");
    hud_v10_end_signup(0);
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_set_class(base, "onEndScrn", 0); // toggleMenu(true)
    hud_end_title_hide();
    hud_dmg_clear();
    if (html_ui_is_menu_open()) {
        menu_apply_open(1);      // toggleMenu(true): #menuHolder, instructions, chat at 20px
    } else if (!ui->dead && client && !spectate_active()) {
        // toggleMenu(true): a player out of the game when the round restarts (a map change does not respawn
        // the players who were out at its end) gets the spawn prompt, not an empty world with no way in but
        // Esc: the console open over it kept client_tick from entering the game (pointer_lock.c: play needs
        // no console). The spawn's toggleMenu(false) (client_player_spawned) takes the menu down again.
        client_set_menu_open(client, 1);
    } else if (!ui->dead) {
        hud_toggle_game_ui(1);   // toggleGameUI(true) (chat back at 148px)
    }
    ui->visible = -1;            // hud_apply_visibility rewrites #inGameUI & co next tick
    if (client) client->hud_html.valid = 0;
    ui->cross_shown = -1;
}

/* ------------------------------------------------------------ scenario override */

static int hud_json_int(const cJSON *obj, const char *key, const int fallback) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item)) return (int) lround(item->valuedouble);
    if (cJSON_IsBool(item)) return cJSON_IsTrue(item);
    return fallback;
}

static const Weapon *hud_weapon_by_name(const Game *game, const char *name) {
    if (!name || !name[0]) return NULL;
    const size_t count = game->weapon_count ? game->weapon_count : rules_weapon_count();
    const Weapon *const *weapons = game->weapons ? (const Weapon *const *) game->weapons : (const Weapon *const *) rules_weapons();
    for (size_t i = 0; i < count; i++) {
        if (weapons[i] && weapons[i]->name && !strcmp(weapons[i]->name, name)) return weapons[i];
    }
    return NULL;
}

// The `hud` payload of ui/js/hud.js (tools/uidiff/README.md) over the sampled values.
static void hud_apply_override(const Client *client, HtmlHudState *next, HudUiExtra *extra, int *ping, int *reloading) {
    const cJSON *h = g_hud_override.hud;
    const cJSON *item;
    int aim_pct_override = -1;
    if (cJSON_IsString(item = cJSON_GetObjectItemCaseSensitive(h, "weaponName"))) {
        const Weapon *weapon = hud_weapon_by_name(&client->game, item->valuestring);
        if (weapon) next->weapon = weapon;
    }
    next->health = hud_json_int(h, "health", next->health);
    next->max_health = hud_json_int(h, "maxHealth", next->max_health);
    next->health_segments = hud_json_int(h, "healthSegments", next->health_segments);
    next->ammo = hud_json_int(h, "ammo", next->ammo);
    next->ammo_max = hud_json_int(h, "ammoMax", next->ammo_max);
    next->ammo_limit = hud_json_int(h, "ammoLimit", next->ammo_limit);
    next->no_reloads = hud_json_int(h, "noReloads", next->no_reloads);
    next->melee = hud_json_int(h, "melee", next->melee);
    next->reload_percent = hud_json_int(h, "reloadPercent", next->reload_percent);
    next->kills = hud_json_int(h, "kills", next->kills);
    next->deaths = hud_json_int(h, "deaths", next->deaths);
    next->score = hud_json_int(h, "score", next->score);
    next->class_index = hud_json_int(h, "classIndex", next->class_index);
    if (cJSON_IsBool(item = cJSON_GetObjectItemCaseSensitive(h, "scoped"))) {
        // hud.js `scoped` = aiming down sights. Only scope weapons show Krunker's reticle
        // (same rule as the sampled value below); the others aim through their own sight
        // and just hide the crosshair (aimVal 1).
        const Weapon *weapon = next->weapon;
        next->scoped = cJSON_IsTrue(item) && weapon && weapon->scope;
        if (cJSON_IsTrue(item) && !next->scoped) aim_pct_override = 100;
    }
    if (cJSON_IsString(item = cJSON_GetObjectItemCaseSensitive(h, "timerText")))
        snprintf(next->timer_text, sizeof(next->timer_text), "%s", item->valuestring);
    *reloading = hud_json_int(h, "reloading", *reloading || next->reload_percent > 0);
    *ping = hud_json_int(h, "ping", *ping);
    extra->spread = hud_json_int(h, "spread", extra->spread);
    if (cJSON_IsNumber(item = cJSON_GetObjectItemCaseSensitive(h, "aim"))) extra->aim_pct = (int) lround(CLAMP(item->valuedouble, 0.0, 1.0) * 100.0);
    if ((item = cJSON_GetObjectItemCaseSensitive(h, "throwCross"))) extra->throw_cross = cJSON_IsTrue(item); // scenario: the knife aimed
    if (aim_pct_override >= 0) extra->aim_pct = aim_pct_override;
    extra->scoreboard = hud_json_int(h, "scoreboard", extra->scoreboard);
    if (cJSON_IsArray(item = cJSON_GetObjectItemCaseSensitive(h, "loadout"))) {
        const cJSON *slot;
        extra->loadout_size = 0;
        memset(extra->nametag, 0, sizeof extra->nametag);
        cJSON_ArrayForEach(slot, item) {
            if (extra->loadout_size >= HUD_UI_LOADOUT_ALL) break;
            const cJSON *name = cJSON_GetObjectItemCaseSensitive(slot, "name");
            const cJSON *skin = cJSON_GetObjectItemCaseSensitive(slot, "skin"); // scenario: the worn store skin's index
            const cJSON *tag = cJSON_GetObjectItemCaseSensitive(slot, "nametag"); // scenario: the worn copy's m.name
            const int store = cJSON_IsNumber(skin) ? (int) skin->valueint : -1;
            extra->skin[extra->loadout_size] = store >= 0 ? viewer_skin(store) : NULL;
            if (cJSON_IsString(tag) && tag->valuestring && tag->valuestring[0])
                snprintf(extra->nametag[extra->loadout_size], HUD_NAMETAG_LEN, "%s", tag->valuestring);
            else if (client->me) hud_slot_nametag(extra->nametag[extra->loadout_size], HUD_NAMETAG_LEN, client->me, store);
            extra->loadout[extra->loadout_size++] = hud_weapon_by_name(&client->game, cJSON_IsString(name) ? name->valuestring : NULL);
        }
        // Object Manager scenarios: the slots from loadoutBase on are extra weapons; without it the
        // rack keeps v7's HUD_UI_LOADOUT_MAX slots
        extra->loadout_base = hud_json_int(h, "loadoutBase", -1);
        if (extra->loadout_base < 0) {
            if (extra->loadout_size > HUD_UI_LOADOUT_MAX) extra->loadout_size = HUD_UI_LOADOUT_MAX;
            extra->loadout_base = extra->loadout_size;
        }
    }
    extra->loadout_index = hud_json_int(h, "loadoutIndex", extra->loadout_index);
    extra->can_throw = hud_json_int(h, "canThrow", extra->can_throw);
}

// The scenario's hud.timerText (io_updateTimer writes #specTimer with #timerVal's text), NULL none.
const char *hud_ui_override_timer(void) {
    const cJSON *t = g_hud_override.hud ? cJSON_GetObjectItemCaseSensitive(g_hud_override.hud, "timerText") : NULL;
    return cJSON_IsString(t) ? t->valuestring : NULL;
}

void hud_ui_set_override(const cJSON *hud) {
    cJSON_Delete(g_hud_override.hud);
    g_hud_override.hud = hud ? cJSON_Duplicate(hud, 1) : NULL;
}

void hud_ui_set_override_scoreboard(const cJSON *rows) {
    cJSON_Delete(g_hud_override.scoreboard);
    g_hud_override.scoreboard = rows ? cJSON_Duplicate(rows, 1) : NULL;
}

void hud_ui_set_clock(const double now_s) {
    g_hud_clock_s = now_s;
}

void hud_ui_hit_elapsed(Client *client, const int kill, const double elapsed_ms) {
    hud_ui_hit(client, kill);
    if (!g_hud_ui.hit_active) return;
    g_hud_ui.hit_start_ms -= elapsed_ms;
    hud_hit_step(hud_hit_now_ms(client));
}

/* ------------------------------------------------------------ visibility */

// A boolean setting as the settings store has it (saved value, else the page default).
static int hud_setting_on(const char *key) {
    const cJSON *v = ui_setting_value(key);
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v);
    if (cJSON_IsNumber(v)) return v->valuedouble != 0.0;
    return cJSON_IsString(v) && v->valuestring && !strcmp(v->valuestring, "true");
}

// Minimap.toggle(game, on): the top-left layout of the minimap's state (hud_map.c).
static void hud_minimap_layout(void) {
    hud_minimap_apply_layout();
    dom_display("timerHolder", "block");
}

// The game time tile: the v7.1.4 mod build's elapsed timer (Krunker_v7.1.4/mod/notify.ts: HH:MM:SS, counting
// each second in a game, not on the menus), as the last stat tile of .topRightCounters (statIcon, like the
// kill / death / score tiles). Opt-in: the "Show Game Time" setting (default off; v10 has no such setting,
// doc/v10/). notify.ts keeps the count in localStorage, so it is the device's; here a signed-in account shows
// the account's own time instead: its time played (players.player_timeplayed, which the game servers add
// every match to; the same number as the profile's Time Played) plus the play since the client last got it
// (game_time_account_step), on every device it signs in on. A guest shows the device's count, which is kept
// whether or not the tile is shown and stored under "knGameTime" (html_storage: native files, web
// localStorage) every GAME_TIME_FLUSH_MS of play, when a game ends and at exit (hud_ui_game_time_flush).
static void hud_gametime_store(void) {
    char text[32];
    if (game_time_store(&g_game_time, text, sizeof(text))) html_storage_set("knGameTime", text);
}

void hud_ui_game_time_flush(void) {
    if (g_gt_loaded) hud_gametime_store(); // client_settings_exit: the play since the last store
}

static void hud_gametime_step(const Client *client, const int shown, const double now_ms) {
    if (!g_gt_loaded) {
        char text[32];
        game_time_load(&g_game_time, html_storage_get("knGameTime", text, sizeof(text)) >= 0 ? text : NULL);
        g_gt_loaded = 1;
    }
    // a game is up for the local player (any server, official krunker.io games included: the client sees
    // them); counted while it is on screen (not over the ESC menu, not on the end screen)
    const int session = client->in_game && client->me;
    const int counting = session && shown && !client_round_ended(client);
    const double before = game_time_ms(&g_game_time);
    if (game_time_step(&g_game_time, session, counting, now_ms)) hud_gametime_store();
    const double counted = game_time_ms(&g_game_time) - before; // this frame's play (a store keeps the total)
    const AccountInfo *acc = active_account();
    const double shown_ms = acc && acc->id > 0 ? game_time_account_step(&g_gt_account, acc->id, acc->time_played, counted)
                                               : game_time_ms(&g_game_time);

    if (!html_dom_by_id("gameTimeCount")) {
        const HtmlElem counters = html_dom_query(0, ".topRightCounters");
        if (!counters) return;
        // KrunkNative's own tile, drawn as v10's stat tiles are (a 24px icon, the value)
        html_dom_insert_html(counters, HTML_INSERT_BEFORE_END,
                             "<div id=\"gameTimeCount\" class=\"statIcon\" style=\"display:none\"><div class=\"greyInner\">"
                             "<i class=\"material-icons\" style=\"color:#fff;font-size:24px\">timer</i> "
                             "<span id=\"gameTimeVal\">00:00:00</span></div></div>");
        g_gt_shown = -1;
        g_gt_sec = -1; // the new element still says "00:00:00": write the count at the next change
    }
    const int want = client_settings_game_time() && shown && session;
    if (want != g_gt_shown) {
        const HtmlElem tile = html_dom_by_id("gameTimeCount");
        if (tile) html_dom_set_display(tile, want ? "inline-block" : "none");
        g_gt_shown = want;
    }
    if (!want) return;
    const long long sec = (long long) floor(shown_ms / 1000.0);
    if (sec != g_gt_sec) {
        char text[48];
        game_time_clock(text, sizeof(text), (double) sec * 1000.0);
        dom_text("gameTimeVal", text);
        g_gt_sec = sec;
    }
}

// The chat (#chatUI, and v10's #chatUIHolder through hud_v10_tick) is up whenever the game is not
// loading: the menu, a game, the death and end screens. It is hidden while the game loads: the boot
// curtain, a connect or join spinner (menu_loading) and a map download. showUI still turns it off. On
// the v10 page its holder #chatUIHolder also follows hideChatIfGuestUser: a guest has no chat on the
// menu (hud_v10.c hud_v10_tick).
static int hud_chat_wanted(const Client *client) {
    return client_render_settings()->show_ui && !menu_loading() && !client->net_map_wait;
}

// Mirrors UI.toggleGameUI(true) + toggleControlUI(true) with v7's default settings (DOM of
// its sandbox game, FFA/TDM, guest).
static void hud_apply_visibility(Client *client, const int in_game, const int visible) {
    HudUi *ui = &g_hud_ui;
    HtmlElem el;

    // #uiBase.onGame (main.css: the chat's in-game place) is UI.toggleControlUI(controls.enabled):
    // set while the game has the pointer, dropped when the menu opens over it (ESC pause, where
    // .onMenu puts the chat back beside the menu). The death screen keeps it (v7: "onGame
    // onDeathScrn"; .onDeathScrn's later rule places the chat). Mobile controls also toggle
    // .onGameM (the chat is hidden under the touch controls).
    (void) in_game;
    const int on_game = visible;
    if (on_game != ui->in_game) {
        ui->in_game = on_game;
        if ((el = html_dom_by_id("uiBase"))) {
            html_dom_set_class(el, "onGame", on_game);
            if (ui_mobile_active()) html_dom_set_class(el, "onGameM", on_game);
            else html_dom_set_class(el, "onGameM", 0);
        }
    }
    // #chatUI: v7 wrote it from the showUI setting alone (settings.js showUI.set). KrunkNative: also off
    // while the game loads (hud_chat_wanted); the v10 holder (hud_v10_tick) follows the same test.
    const int chat = hud_chat_wanted(client);
    if (chat != ui->chat_shown) {
        ui->chat_shown = chat;
        dom_display("chatUI", chat ? "block" : "none");
        // Rows that came in while the list was not laid out (a load, a join) never reached the bottom:
        // a scroll to the bottom needs a box, so the list goes there once it is shown.
        if (chat && (el = html_dom_by_id("chatList"))) html_dom_scroll_to_bottom(el);
    }
    // showUI off (UI.hideGameUI): toggleControlUI keeps #inGameUI, #customGUIHolder, #overlay
    // and #vignette hidden; #aimRecticle still follows the game. A live change re-applies.
    const int show_ui = client_render_settings()->show_ui && !kn_sdk_client_hide_default_hud();
    if (show_ui != ui->show_ui) {
        ui->show_ui = show_ui;
        ui->visible = -1;
    }
    // A map / mode change with no hidden frame in between (the offline sandbox reloads and
    // respawns inside one frame, net/offline.c): #matchInfo follows it.
    static int info_key = -1;
    const int key = client->game.ready ? client->game.current_map_index * 1024 + game_mode_id(&client->game) + 1 : -1;
    if (key != info_key) {
        info_key = key;
        if (visible && visible == ui->visible) hud_render_game_info(client);
    }
    if (visible == ui->visible) return;
    ui->visible = visible;
    g_hud_layout_epoch++;

    html_dom_set_class(html_dom_root(), "kn-hud-visible", visible && show_ui); // its !important rule would override showUI

    const char *block = visible ? "block" : "none";
    const char *game_block = visible && show_ui && !ui->hide_default ? "block" : "none";
    // toggleControlUI(visible)
    dom_display("inGameUI", game_block);
    dom_display("customGUIHolder", game_block); // KrunkScript's GUI (its children are the script's)
    dom_display("aimRecticle", block);
    dom_display("overlay", game_block);
    dom_display("vignette", game_block);
    dom_display("centerLeaderDisplay", "none");
    ui->board_shown = 0;
    dom_display("speakerDisplay", visible ? "block" : "none");
    if (visible) dom_display("infoHolder", "none");
    // hideUI: the ad strip goes in a game (aHolder none, deob-10.0.7.js:163477) and comes back with the menu (:216469).
    // Its #aHider is shown since menu_ads_apply (canShowAds); left up, its dark box dimmed the death screen's text.
    dom_display("aHolder", visible ? "none" : "block");
    // toggleGameUI(true)
    dom_display("gameMessage", block);
    dom_display("roundMessage", block);
    dom_display("topLeftMain", visible ? "inline-block" : "none");
    dom_display("topLeftMap", block);
    dom_display("topLeftMatchData", block);
    dom_display("topLeftData", visible ? "inline-block" : "none");
    dom_display("topLeftBottom", block);
    dom_display("topRight", block);
    dom_display("bottomLeftHolder", block);
    dom_display("botRightHider", block);
    dom_display("weapHolder", visible && !ui_mobile_active() ? "grid" : "none");
    dom_display("bottomRight", block);
    dom_display("deathUIHolder", "none");
    dom_style("speakerDisplay", "right", visible ? "380px" : "20px");
    hud_minimap_layout();

    // Pieces the Display settings own (settings.js `set`s; ui_render_settings.c applies live
    // changes) are written from the same values, so this pass never undoes a setting.
    const ClientRenderSettings *rs = client_render_settings();
    dom_display("leaderboardHolder", "block"); // v10: always shown (switchLeaderboard, hud_v10.c)
    // the spawn's `mode.friendly || !tmp.showKillC ? none` (deob-10.0.7.js:225858-225860): a friendly mode counts no
    // kills or deaths (the Settings switches still show them when flipped mid-game, :211216 / :211243)
    const int friendly = client && client->game.mode && client->game.mode->config.friendly;
    dom_display("killCount", rs->show_kill_c && !friendly ? "inline-block" : "none");       // showKillC
    dom_display("deathCount", rs->show_deaths && !friendly ? "inline-block" : "none");      // showDeaths
    dom_display("streakCount", rs->show_streak ? "inline-block" : "none");     // showStreak
    dom_display("kdCount", hud_setting_on("showKD") && !friendly ? "inline-block" : "none"); // showKD
    dom_display("scoreCount", rs->show_score ? "inline-block" : "none");       // showScore
    dom_display("fpsDisplay", menu_ui()->settings.show_fps ? "block" : "none"); // showFPS
    dom_display("scoreZoneCount", "none");
    dom_display("livesCount", "none");
    dom_display("ingressDisplay", rs->show_net_stat ? "block" : "none"); // showNetStat
    dom_display("egressDisplay", rs->show_net_stat ? "block" : "none");
    dom_display("tickDisplay", rs->show_net_stat ? "block" : "none");
    dom_display("propControlHolder", "none");
    dom_display("interactMsg", "none");
    dom_display("teamScores", "none");
    dom_display("bhHolder", "none");
    dom_display("bloodDisplay", "none");
    dom_display("pingDisplay", rs->show_ping ? "block" : "none");      // showPing
    dom_display("killFeed", !rs->old_scoreboard && rs->show_kills ? "inline-grid" : "none"); // switchLeaderboard
    dom_display("ammoHolder", "inline-block");
    if ((el = html_dom_by_id("bottomLeftChallIcon"))) { // init: challIconSkull with challenges, else challIconHP
        html_dom_set_class(el, "challIconSkull", 0);
        html_dom_set_class(el, "challIconHP", 1);
    }
    if ((el = html_dom_by_id("chatList"))) {
        char value[32];
        fmt_opacity(rs->chat_opacity, value, sizeof(value));
        html_dom_set_style(el, "opacity", value);                        // chatOp
        snprintf(value, sizeof(value), "%gpx", rs->chat_height * 100.0);
        html_dom_set_style(el, "max-height", value);                     // chatHeight
        ui_controls_apply_chat_visibility();                             // shwChat: all / on focus / off
    }
    dom_text("reloadMsg", I18N("game.reload.keyboard", "[R] Reload")); // startBootstrapLoading

    if (visible) {
        hud_ensure_crosshair();
        hud_ensure_hitmarker();
        hud_render_game_info(client);
        client->hud_html.valid = 0;           // re-render every value group this frame
        client->hud_html.next_emit_time = 0.0;
    } else {
        dom_style("aimRecticle", "opacity", "0");
        hud_hide_hit();
        hud_dmg_hide_all();
    }
    if (visible && ui->dead) {
        hud_toggle_game_ui(0);
        dom_display("deathUIHolder", "block");
    }
    // The end screen stays down while the menu is over it (UI.toggleEndScreen ->
    // toggleMenu(true) hid #endUI); it comes back when the menu closes.
    if (ui->ended && !html_ui_is_menu_open()) hud_end_screen_dom(0);
}

// KrunkScript game.ui hideDefault() (v7 createKrunkScriptApiContext.js): game.ui.hidden, and
// #gameUIHider / #fullMenHider hidden; `hidden` 0 shows them again.
void hud_ui_hide_default(const int hidden) {
    g_hud_ui.hide_default = !!hidden;
    dom_display("gameUIHider", hidden ? "none" : "");
    dom_display("fullMenHider", hidden ? "none" : "block");
}

// UI.toggleWholeUI(on): the forceHidden class on #fullMenHider, #customGUIHolder, #gameUIHider.
void hud_ui_toggle_whole_ui(const int on) {
    static const char *const ids[] = {"fullMenHider", "customGUIHolder", "gameUIHider"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        const HtmlElem el = html_dom_by_id(ids[i]);
        if (el) html_dom_set_class(el, "forceHidden", !on);
    }
}

/* ------------------------------------------------------------ autoplay (test hook) */

// `?<name>=1` on the web, KRUNKNATIVE_<NAME>=1 natively.
static int hud_test_flag(const char *query_name, const char *env_name) {
#ifdef __EMSCRIPTEN__
    (void) env_name;
    return EM_ASM_INT({
        var value = null;
        try { value = new URLSearchParams(location.search).get(UTF8ToString($0)); } catch (e) {}
        return value !== null && value !== '0' && value !== 'false' ? 1 : 0;
    }, query_name);
#else
    (void) query_name;
    const char *value = getenv(env_name);
    return value && value[0] && strcmp(value, "0") != 0 && strcmp(value, "false") != 0;
#endif
}

// kn_hud_demo: exercise the game-event entry points without game events (kill feed
// rows every 3 s so a screenshot catches them alive, a hit marker each time).
static void hud_demo(Client *client, const double now) {
    HudUi *ui = &g_hud_ui;
    if (!ui->demo || ui->visible != 1 || now < ui->demo_next) return;

    ui->demo_next = now + 3.0;
    hud_ui_add_killfeed(client, client->menu_name, "Guest_4", "icon_2", 1);
    hud_ui_add_killfeed(client, "Guest_7", "Guest_4", "icon_1", 0);
    hud_ui_add_killfeed(client, "Guest_4", client->menu_name, NULL, 0);
    hud_ui_add_killfeed_suicide(client, "Guest_9", 0);
    hud_ui_hit(client, ((int) now) % 2);
    // Damage from 10 units straight ahead and 10 units to the right of the view.
    const Player *me = client->me;
    const float yaw = me->direction.y;
    hud_ui_damage_from(client, me->position.x - 10.0f * sinf(yaw), me->position.z - 10.0f * cosf(yaw));
    hud_ui_damage_from(client, me->position.x + 10.0f * cosf(yaw), me->position.z - 10.0f * sinf(yaw));
    // A damage number 20 units ahead at eye height (NJ2 adds 7 to y).
    hud_ui_damage_number(client, me->position.x - 20.0f * sinf(yaw), me->position.y, me->position.z - 20.0f * cosf(yaw), 37, ((int) now) % 2);
}

// TEMPORARY (test only, autoplay path): until menu_ui.c's menu_apply_open() hides the
// menu in engine builds, nothing takes #menuHolder off the screen after
// client_set_menu_open(0). Mirrors the hide half of krunknative.js applyMenuOpen(false)
// and skips itself as soon as the menu logic has done its job.
static void hud_autoplay_hide_menu(void) {
    KN_LOG_VERBOSE2("[hud_ui] autoplay: hiding menu and loading overlays\n");
    html_dom_set_class(html_dom_root(), "kn-menu-open", 0);
    dom_display("menuHolder", "none");
    dom_display("menuHider", "none");
    dom_display("instructionHolder", "none");
    dom_style("instructionsFadeBG", "transition", "none");
    dom_style("instructionsFadeBG", "opacity", "0");
    dom_display("instructionsFadeBG", "none");
    dom_display("loadingBg", "none");
    dom_display("loadingBg1", "none");
    dom_display("gameNameHolder", "none");
    dom_display("spectButton", "none");
    dom_display("speakerDisplay", "block");
    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_set_class(base, "onMenu", 0);
}

static void hud_autoplay(Client *client) {
    HudUi *ui = &g_hud_ui;
    if (!ui->autoplay_checked) {
        ui->autoplay_checked = 1;
        ui->autoplay = hud_test_flag("kn_autoplay", "KRUNKNATIVE_AUTOPLAY");
        ui->demo = hud_test_flag("kn_hud_demo", "KRUNKNATIVE_HUD_DEMO");
    }
    if (!ui->autoplay) return;
    if (client->in_game || (client->game.ready && hud_connected(client))) {
        hud_autoplay_hide_menu();
    }
    if (ui->autoplay_done || client->in_game || !client->game.ready || !hud_connected(client)) return;

    ui->autoplay_done = 1;
    // KRUNKNATIVE_AUTOPLAY_SPECTATE=1 / ?kn_autoplay_spectate=1: enter as a spectator (toggleSpect)
    if (hud_test_flag("kn_autoplay_spectate", "KRUNKNATIVE_AUTOPLAY_SPECTATE")) spectate_set_requested(1);
    KN_LOG_VERBOSE2("[hud_ui] autoplay: entering the game\n");
    client_set_menu_open(client, 0);
    client_enter_game(client);
    hud_autoplay_hide_menu();
    // Headless browsers refuse the pointer lock, which would make client_menu_tick()
    // reopen the menu after its grace period and hide the HUD again: keep the game
    // owning the input for this (test-only) session.
    client->menu_lock_grace_until = 1e18;
}

/* ------------------------------------------------------------ tick */

// io_effect / io_killStreak / io_updateWeaponStreak (v7 index.js 15319-15395) from the local
// player's mirrored state (net/combat_events.c): #perkHolder (one .perkItem per effect with
// stacks, img/perks/<effect>.png; v7's markup has the `<di class="perkItemInner">` typo, kept so
// the parser builds the same tree), #killStreakHolder (owned streaks by loadout slot, then kills:
// key name, x<count>, img/streaks/<index>.png; mobile: ontouchstart callInStreak, no key) and the
// rack's .weapStreakHolder of the streak weapon. Rewritten only when the state changes.

static void hud_combat_reset(void) {
    g_combat_hash = 0;
    dom_text("perkHolder", "");
}

static void hud_combat_step(const Client *client) {
    const Player *me = client->me;
    if (!me) return;
    const int mobile = ui_mobile_active();
    unsigned h = 2166136261u;
#define HASH_INT(v) (h = (h ^ (unsigned) (v)) * 16777619u)
    for (int i = 0; i < EFFECT_COUNT; i++) HASH_INT(me->effects[i]);
    for (int i = 0; i < STREAK_COUNT; i++) HASH_INT(me->streaks_owned[i]);
    HASH_INT(me->streak_weapon);
    HASH_INT(me->weapon_streak);
    HASH_INT(mobile);
    for (int i = 0; i < STREAK_SLOTS; i++) HASH_INT(ui_controls_bind(UI_CONTROL_STREAK0 + i));
    HASH_INT(g_hud_ui.extra.loadout_size); // a rebuilt rack lost its streak counters
    HASH_INT(g_hud_layout_epoch);
#undef HASH_INT
    if (!h) h = 1;
    if (h == g_combat_hash) return;
    g_combat_hash = h;

    char html[2048];
    size_t len = 0;
    html[0] = 0;
    for (int i = 0; i < EFFECT_COUNT; i++) {
        if (!me->effects[i]) continue;
        hb_append(html, sizeof(html), &len, "<div class='perkItem'><di class=\"perkItemInner\"><img src=\"img/perks/%d.png\" style=\"width: 100%%;\">"
                                            "<div class='perkCnt'>x%d</div></div></div>", i, me->effects[i]);
    }
    const HtmlElem perks = html_dom_by_id("perkHolder");
    if (perks) html_dom_set_html(perks, html);

    // [...Game.streaks].sort(by kills).sort(by slot): stable, so slot order with kills inside
    int order[STREAK_COUNT];
    for (int i = 0; i < STREAK_COUNT; i++) {
        int at = i;
        while (at > 0 && (g_streaks[order[at - 1]].slot > g_streaks[i].slot ||
                          (g_streaks[order[at - 1]].slot == g_streaks[i].slot && g_streaks[order[at - 1]].kills > g_streaks[i].kills))) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = i;
    }
    len = 0;
    html[0] = 0;
    for (int k = 0; k < STREAK_COUNT; k++) {
        const int i = order[k], slot = g_streaks[i].slot;
        if (!me->streaks_owned[i]) continue;
        hb_append(html, sizeof(html), &len, "<div class='killStreakItem'");
        if (mobile) hb_append(html, sizeof(html), &len, " ontouchstart='callInStreak(%d)'", slot);
        hb_append(html, sizeof(html), &len, "><div class='killStreakItemInner'>");
        if (!mobile) {
            char key[32];
            hb_append(html, sizeof(html), &len, "<div class='killStreakKey'>");
            hb_append_escaped(html, sizeof(html), &len, ui_controls_key_name(ui_controls_bind(UI_CONTROL_STREAK0 + slot), key, sizeof(key)));
            hb_append(html, sizeof(html), &len, "</div>");
        }
        hb_append(html, sizeof(html), &len, "<div class='killStreakCnt'>x%d</div><img style='width: 100%%;' src=\"img/streaks/%d.png\"></div></div>",
                  me->streaks_owned[i], i);
    }
    const HtmlElem tray = html_dom_by_id("killStreakHolder");
    if (tray) html_dom_set_html(tray, html);

    const HtmlElem rack = html_dom_by_id("weapHolder");
    for (HtmlElem item = rack ? html_dom_first_child(rack) : 0; item; item = html_dom_next(item)) {
        const HtmlElem holder = html_dom_query(item, ".weapStreakHolder");
        if (!holder) continue;
        char idx[16] = "";
        html_dom_get_attr(holder, "data-weapon-index", idx, sizeof(idx));
        const int on = idx[0] && atoi(idx) == me->streak_weapon;
        html_dom_set_display(holder, on ? "block" : "none");
        const HtmlElem count = html_dom_query(holder, ".weapStreak");
        char text[16];
        snprintf(text, sizeof(text), "%d", on ? me->weapon_streak : 0);
        if (count) html_dom_set_text(count, text);
    }
}

// f1778 (window.updatePacketLoop, every 1000 ms while showNetStat): the io-client tallies
// since the last call, then resetPacketTally. Runs on the menu too, like v7's interval.
static void hud_net_stats_step(const double now_s) {
    static double next_s = -1.0;
    static int shown = -1;
    const int on = client_render_settings()->show_net_stat;
    if (!on) {
        shown = 0;
        return;
    }
    if (shown != 1 || next_s < 0.0 || now_s < next_s - 1.0) next_s = now_s; // just enabled (or the clock jumped back)
    shown = 1;
    if (now_s < next_s) return;
    next_s = now_s + 1.0;
    ClientNetTally t;
    client_net_tally_take(&t);
    char text[48];
    snprintf(text, sizeof(text), "%d P/s", t.ingress_packets);
    dom_text("ingressPacketCount", text);
    snprintf(text, sizeof(text), "%.2f KB/s", t.ingress_bytes / 1000.0);
    dom_text("ingressDataSize", text);
    snprintf(text, sizeof(text), "%d P/s", t.egress_packets);
    dom_text("egressPacketCount", text);
    snprintf(text, sizeof(text), "%.2f KB/s", t.egress_bytes / 1000.0);
    dom_text("egressDataSize", text);
    snprintf(text, sizeof(text), "%d TPS", t.ticks);
    dom_text("tickPacketCount", text);
}

// While spectating (window.Bf5, no live player of ours): hud_spectate.c shows #spectateUI
// and keeps the player holders hidden; this keeps the shared pieces live at 20 Hz:
// the sBoardKey leaderboard (#newLeaderDisplay), the round clock and ping. Kill feed and
// chat rows arrive through their own entry points. Player-only overlays stay off.
// f1987 outside the playing HUD (spectating, the death screen): v7 polls the board key before
// its tmpPlayer.active test, so the board follows Tab there too (the player tick renders it
// from its value groups while alive).
static void hud_board_step(const Client *client) {
    HudUi *ui = &g_hud_ui;
    const int board = !ui->ended && hud_scoreboard_key(client);
    char board_html[4096];
    board_html[0] = 0;
    if (board) hud_scoreboard_html(client, g_hud_override.scoreboard, board_html, sizeof(board_html));
    if (board != ui->board_shown || (board && hud_hash(board_html) != ui->board_hash)) hud_render_scoreboard(board, board_html);
}

static void hud_spectator_tick(Client *client, const double now) {
    HudUi *ui = &g_hud_ui;
    HtmlHudState *hud = &client->hud_html;

    if (ui->dmg_last_ms >= 0.0) hud_dmg_hide_all();
    if (ui->nums_last_ms >= 0.0) hud_nums_hide_all();
    hud_speed_step(client, now * 1000.0); // ui->visible != 1: hides it
    if (ui->hit_active) hud_hide_hit();
    // The overlay draws the crosshair only `!window.spectating` (hud_spectate.c hides
    // #knCrosshair too): keep cross_shown in step so playing again shows it.
    hud_hide_crosshair();
    if (now < hud->next_emit_time) return;
    hud->next_emit_time = now + HUD_UI_MIN_INTERVAL;

    hud_board_step(client);

    char timer[sizeof(hud->timer_text)];
    hud_timer(client, timer, sizeof(timer));
    if (strcmp(timer, hud->timer_text) != 0) {
        snprintf(hud->timer_text, sizeof(hud->timer_text), "%s", timer);
        hud_render_timer(hud->timer_text);
    }
    const int ping = client->net_ping_ms >= 0 ? client->net_ping_ms : -1;
    if (ping != ui->ping) {
        hud_render_ping(ping);
        ui->ping = ping;
    }
    hud->valid = 0; // the player HUD rewrites everything when we play again
}

void hud_ui_relayout(void) {
    g_hud_ui.visible = -1;
    // .onGame too: spectating writes it behind this cache (hud_spectate.c), and when spectating
    // ends with no menu toggle (disconnect, INIT) the next pass must drop it (toggleControlUI)
    g_hud_ui.in_game = -1;
}

// v10's INIT gates for a ranked lobby (g:219154-219156, g:219431): the menu's Invite / Host cards and the comp box.
void hud_ui_match_gate(Client *client) {
    comp_ui_match_gate(client);
    v10_menu_match_gate(client->game.is_ranked, client->game.is_official);
    kio_checkout_game_init(client->game.is_ranked); // the bundle popups' isRanked, initGame's conditional popup (:226520)
}

// The page parts of a round (INIT, and a fresh page during one).
static void hud_round_page(Client *client) {
    comp_ui_round(client); // f1904(Game.isComp): the comp lobby's menu or the default one
    hud_ui_match_gate(client); // v10 INIT isRanked: the Invite button, the spectate button, the comp box's title
    if (!client->game.config.comp) ranked_ui_left_match(); // a round outside a comp lobby: no ranked match any more
    // v10.0.3 INIT (deob-10.0.3.js:257141): `if (chatChannel == 1 && !mode.teams) switchChat(chatSwitch)`: the Team
    // channel is forced back to Global at the INIT itself (spawned or not: the end screen, the menu), not only on
    // the next HUD pass of a living player (client_hud_html_tick keeps its check for a mode changed under a live page)
    hud_chat_channel_check(client);
    // v10.0.3 INIT (deob-10.0.3.js:257144): `if (chatChannel != 1 && Game.isComp) switchChat(chatSwitch)`: a comp
    // lobby (ranked) starts on the team channel. No team test here: switchChat itself keeps Global outside a team
    // mode (and still plays its select sound), so a comp game in a non-team mode calls it like v10 does.
    if (client->game.config.comp && g_chat_channel != CHAT_CHANNEL_TEAM) hud_switch_chat();
}

static int g_loading_begun_at_init; // hud_ui_map_loading_begin_init ran for the INIT being applied

void hud_ui_on_init(Client *client) {
    g_hud_ui.round_switch = 0; // a new round: no Switching Sides any more
    hud_ui_relayout();
    hud_ui_on_config(client);
    // the card began at the INIT itself (hud_ui_map_loading_begin_init, before the map built) unless that INIT named no
    // map; then it begins now, for the map game_init picked
    if (!g_loading_begun_at_init) hud_ui_map_loading_begin(client);
    g_loading_begun_at_init = 0;
}

// v10.0.4 #loadingBg for the match's map (v10_loading.c): the thumbnail is the page's img/maps/map_<mapIndex>.png,
// none for a custom map and for map 0 unless it is Burg (deob-10.0.4.js:223018-223019); the accent is the mode's
// tag[1], #fff in a custom game (v10_loading_mode_accent, deob-10.0.4.js:223040). The mapIndex is Krunker's
// (map_catalog_map_index_of_json), not current_map_index: that is the position in the server's own map list
// (game->maps, e.g. the rotation 0, 1, 2, 3, 4, 6, ...), which pictured Freight as Shipment and so on.
static void loading_begin(Client *client, const int slot, const cJSON *raw, const GameModeConfig *mode);

void hud_ui_map_loading_begin(Client *client) {
    if (!client || !client->game.ready) return;
    loading_begin(client, client->game.current_map_index, client->game.map ? client->game.map->raw_data : NULL,
                  client->game.mode ? &client->game.mode->config : NULL);
}

// deob-10.0.7.js:226146-226165: the card begins at the INIT, before the map loads (its getMap / build), from the INIT's
// map index and mode: the map JSON of the client's list and the Krunker mode id's config. 0 when the INIT names no map
// (game_init then picks one: hud_ui_on_init begins the card after the load, as before).
int hud_ui_map_loading_begin_init(Client *client, const int map_index, const int mode_id) {
    if (!client || map_index < 0 || (size_t) map_index >= client->game.map_count || !client->game.maps) return 0;
    loading_begin(client, map_index, client->game.maps[map_index], mode_config(mode_id));
    g_loading_begun_at_init = 1;
    return 1;
}

static void loading_begin(Client *client, const int slot, const cJSON *raw, const GameModeConfig *mode) {
    const cJSON *listed = slot >= 0 && (size_t) slot < client->game.map_count ? client->game.maps[slot] : NULL;
    const int index = map_catalog_map_index_of_json(listed ? listed : raw); // -1: a custom or community map
    const cJSON *name_item = raw ? cJSON_GetObjectItem(raw, "name") : NULL;
    const char *map_name = cJSON_IsString(name_item) ? cJSON_GetStringValue(name_item) : "";
    // deob-10.0.4.js:223018: no thumbnail for a custom map (index < 0) or map 0 unless it is Burg
    const int no_thumb = index < 0 || (index == 0 && strcmp(map_name, "Burg") != 0);
    char thumb[64];
    if (!no_thumb) snprintf(thumb, sizeof(thumb), "./img/maps/map_%d.png", index);
    const V10LoadingMap map = {
        .map_thumb = no_thumb ? NULL : thumb,
        .map_name = map_name,
        .mode_name = mode && mode->name ? mode->name : NULL,
        .accent = v10_loading_mode_accent(mode ? (int) mode->id : -1, game_config_is_custom(&client->game)),
    };
    v10_loading_begin(&map, hud_now_ms(client));
}

void hud_ui_on_config(Client *client) {
    // before the page's first ready tick hud_reset_page does it
    if (client && html_ui_available() && html_ui_is_ready() && client->hud_html.was_ready) hud_round_page(client);
}

// A fresh page (ready edge): nothing we created or wrote still exists.
static void hud_reset_page(Client *client) {
    HudUi *ui = &g_hud_ui;
    hud_round_page(client);

    hud_feed_clear(0);
    hud_popups_page_reset();
    ui->visible = -1;
    ui->in_game = -1;
    ui->crosshair = 0;
    ui->hitmarker = 0;
    ui->hit_active = 0;
    ui->cross_shown = -1;
    ui->cross_size[0] = 0;
    ui->cross_opacity[0] = 0;
    ui->cross_def_opacity[0] = 0;
    ui->cross_sig[0] = 0;
    ui->cross_def = 0;
    ui->cross_cus = 0;
    ui->cross_dirty = 1;
    ui->chat_seeded = 0;
    ui->chat_shown = -1;
    ui->ping = INT_MIN;
    ui->dead = 0;
    ui->ended = 0;
    ui->board_shown = -1;
    ui->old_board = -1;
    ui->old_board_hash = 0;
    for (int i = 0; i < DMG_MAX; i++) ui->dmg[i] = (DamageHit) {0};
    ui->dmg_last_ms = -1.0;
    for (int i = 0; i < DMG_NUM_MAX; i++) ui->nums[i] = (DamageNum) {0};
    ui->nums_last_ms = -1.0;
    ui->speed = 0;
    ui->speed_shown = -1;
    ui->show_ui = -1;
    ui->end_phase = 0;
    ui->end_title = 0;
    ui->end_title_key[0] = 0;
    hud_end_title(); // the title images load with the page (game-overlay.js preloads them)
    client->hud_html.valid = 0;

    const HtmlElem base = html_dom_by_id("uiBase");
    if (base) html_dom_observe_resize(base, on_ui_base_resize, NULL);
}

// The game is left (client_leave_game): v10 leaves a game by loading a new page, so nothing the
// HUD wrote for it is left. #chatList and #killFeed are emptied (the next game seeds its own join
// lines), the death card and the end screen go, the damage indicators, the head-to-head counts and
// the leader stats are forgotten, and the board / chat are written again for the next game.
void hud_ui_leave_game(Client *client) {
    HudUi *ui = &g_hud_ui;
    if (client) {
        hud_ui_hide_end_screen(client);
        hud_ui_hide_death(client);
    }
    const int page = html_ui_available() && html_ui_is_ready();
    hud_feed_clear(page);
    if (page) {
        const HtmlElem list = html_dom_by_id("chatList");
        if (list) html_dom_set_html(list, "");
        const HtmlElem feed = html_dom_by_id("killFeed");
        if (feed) html_dom_set_html(feed, "");
        hud_dmg_clear();
        hud_nums_hide_all();
    }
    for (int i = 0; i < DMG_NUM_MAX; i++) ui->nums[i].life_ms = 0.0;
    ui->chat_seq = 0;
    ui->chat_seeded = 0;
    ui->seed_wait = 0;
    ui->in_game_was = 0;
    g_h2h_count = 0;
    g_leader_stats_valid = 0;
    ui->board_shown = -1;
    ui->old_board_hash = 0;
    ui->board_hash = 0;
    ui->streak = -1;
    g_combat_hash = 0;
    hud_popups_on_spawn(); // the medal / score popups of that game go (overlay.reset)
    hud_ui_relayout();
    if (client) client->hud_html.valid = 0;
}

// Per frame from client_menu_tick(): sample fps, keep the HUD visibility in step with
// the game/menu state, step the hit marker and, at most 20 Hz, rewrite the value
// groups that changed since the last write.
void client_hud_html_tick(Client *client, const float now_f) {
    if (!html_ui_available()) return;
    hud_v10_tick(hud_chat_wanted(client)); // every frame, also on the menu / while spectating (#chatUIHolder)

    HudUi *ui = &g_hud_ui;
    HtmlHudState *hud = &client->hud_html;
    const double now = g_hud_clock_s >= 0.0 ? g_hud_clock_s : now_f;
    hud_fixed_clock_advance(now);
    hud_hit_frame(now * 1000.0);
    const int ready = html_ui_is_ready();
    int fps_changed = 0;
    const int fps_before = hud->fps;

    hud_sample_fps(hud, now, &fps_changed);
    const cJSON *ov = g_hud_override.hud;
    if (ov) {
        // A scenario `fps` pins the value; without one the sampled fps keeps updating.
        hud->fps = hud_json_int(ov, "fps", hud->fps);
        fps_changed = hud->fps != fps_before;
    }

    if (ready && !hud->was_ready) hud_reset_page(client);
    if (!client->game.ready) g_leader_stats_valid = 0; // a map load / disconnect: the next server resends the board
    hud->was_ready = ready;
    if (!ready) {
        hud->valid = 0;
        return;
    }

    hud_autoplay(client);
    hud_net_stats_step(now);
    hud_end_step(client, hud_now_ms(client)); // the HUD clock: the same base as the results' end_start_ms
    hud_endscreen_v10_tick(hud_now_ms(client)); // the Collect countdown and the rewards overlay schedule: the clock of its results (hud_now_ms), not now_f
    // #loadingBg: the hold, the fade (v10_loading.c); not while the scene warms (10.0.4 hides it once !warming, :223011)
    if (!scene_warm_active()) v10_loading_tick(hud_now_ms(client));
    hud_feed_step(now * 1000.0);
    // game-overlay text popups (client/src/ui/hud_popups.c): drawn while playing (no kill card / menu)
    hud_popups_set_comp(client->game.config.comp);
    hud_popups_tick(now * 1000.0, (hud_in_game(client) || (g_hud_ui.round_switch && client->in_game)) && !html_ui_is_menu_open());

    // hud.js state.inGame came from the `state` event (client->in_game); the values
    // below are only sampled while the local player is alive.
    const int in_game = client->in_game && client->me;
    if (in_game && !ui->in_game_was) { // new session: join lines again, fresh head-to-head counts
        ui->chat_seeded = 0;
        g_h2h_count = 0;
    }
    ui->in_game_was = in_game;
    // the life the death screen's stats describe starts at the spawn
    static int alive_was;
    const int alive = hud_in_game(client);
    if (alive && !alive_was) {
        g_life_start_ms = now * 1000.0;
        g_life_kills = 0;
        g_life_score_start = client->me->score;
    }
    alive_was = alive;
    hud_apply_visibility(client, in_game, in_game && !html_ui_is_menu_open());
    hud_gametime_step(client, in_game && !html_ui_is_menu_open(), hud_now_ms(client)); // the top-right game time tile
    hud_v7modes_tick(client, in_game, g_hud_layout_epoch); // rounds, KR tags, big head, speed run (hud_v7modes.c)
    social_prop_hud_tick(client, in_game && g_hud_ui.visible > 0, g_hud_layout_epoch); // WP-E: prop controls + taunt keys (hud_social.c)
    hud_stalker_tick(client, in_game && g_hud_ui.visible > 0 && !spectate_active(), g_hud_layout_epoch); // v10 Stalker (hud_stalker.c)
    hud_gui_update(client); // map-G: the map's custom "gui" elements in #customGUIHolder (hud_gui.c)
    ui_notify_tick(now * 1000.0); // the notification center (ui_notify.c)
    bhop_toast_tick(now * 1000.0); // the bhop toast (bhop_toast.c): ticked nowhere else

    if (spectate_active() && !hud_in_game(client)) {
        hud_spectator_tick(client, now);
        return;
    }
    if (ui->visible != 1 || !hud_in_game(client)) {
        // Dead (kill() -> toggleAim(player, 0), the overlay canvas hidden with the death
        // card) or no player: no crosshair. ESC pause hides the HUD holders but v10 keeps the
        // overlay crosshair (#aimDot / #aimRecticle). A respawn rewrites them (valid = 0 below).
        const int pause = html_ui_is_menu_open() && hud_in_game(client) && !ui->dead && !ui->ended;
        if (hud->scoped || hud->aim_dot) hud_reset_aim(client);
        if (pause) hud_pause_crosshair(client);
        else hud_hide_crosshair();
        // the hit marker too: its fade (hud_hit_step) only runs while playing, so a marker from
        // the last hits before the death stayed on the death screen, frozen at its opacity
        if (ui->hit_active) hud_hide_hit();
        if (ui->dmg_last_ms >= 0.0) hud_dmg_hide_all();
        if (ui->nums_last_ms >= 0.0) hud_nums_hide_all();
        hud_speed_step(client, now * 1000.0); // hides it
        hud->valid = 0; // TODO: death screen / end screen (#killCardHolder, #endUI) once the game exposes them
        if (ui->visible == 1 && ui->dead && now >= hud->next_emit_time) { // the death screen: Tab still shows the board
            hud->next_emit_time = now + HUD_UI_MIN_INTERVAL;
            hud_board_step(client);
        }
        return;
    }

    hud_demo(client, now);
    if (!ov) hud_combat_step(client); // perks, streak tray, weapon streak (scenarios leave them empty)
    hud_hit_step(now * 1000.0);
    hud_dmg_step(client, now * 1000.0);
    hud_nums_step(client, now * 1000.0);
    hud_speed_step(client, now * 1000.0);

    if (now < hud->next_emit_time) return;
    hud_old_board_step(client);

    const Player *me = client->me;
    const Game *game = &client->game;
    const Weapon *weapon = me->weapon;
    const int force = !hud->valid;

    HtmlHudState next = *hud;
    HudUiExtra next_extra = ui->extra;
    next.health = (int) ceilf(me->health); // bottomLeftHealth: Math.ceil(health) (deob-10.0.7.js:227925)
    next.max_health = me->max_health;
    next.health_segments = hud_health_segments(client, me);
    next.ammo = hud_ammo(me);
    next.ammo_max = weapon ? (int) weapon->ammo : 0;
    next.ammo_limit = game->mode && game->mode->config.has_ammo_limit; // ammoLimit != null: a 0 counts (aon)
    next.no_reloads = game->mode && game->mode->config.no_reloads;
    next.melee = weapon ? weapon->melee : 0;
    next.reload_percent = hud_reload_percent(me, game);
    next.kills = (int) me->kills;
    next.deaths = (int) me->deaths;
    next.score = me->score;
    next.class_index = me->class_index;
    // 95.js hvJK5: #aimRecticle only for `scope` weapons, once fully aimed (jKFi4 == 0);
    // vfx.c hides the muzzle sprite / overlay flash / casings on the same condition.
    // Both are drawn on the overlay canvas by default, which the end screen hides (hideUI).
    // v10.0.3 toggleAim shows the scope only for camType.isNormal (deob-10.0.3.js:195320)
    const ClassCamera class_cam = class_camera_current(client);
    const int class_fps = class_cam.type == CLASS_CAMERA_FPS;
    next.scoped = weapon && weapon->scope && me->aim_val >= 1.0f && !ui->ended && class_fps;
    // 95.js toggleAim: with an attachment (and the normal first-person camera) the reticle image
    // (textures/reticles/reticle_<reticleIndex>.png, drawn centred by 91.js) shows once fully aimed.
    // aiming cancels an inspect in v3.1.1, so the dot never shows during one; keep that explicit.
    // KrunkNative's third person aims behind the shoulder: v10 toggleAim shows the dot there too
    // (v10.js 172054, only camType.isNormal); the host's own thirdPerson keeps v7's rule.
    // The sight is toggleAim's (deob-10.0.7.js:174576-174577): null when (weapon.attach == null && !currentSkin.attachBypass)
    // || currentSkin.noAttach || !attach[player.attachIndex], i.e. player_attachment: our pick on the held weapon with its
    // skin, so Vince Mastery (attachBypass) on the Shotgun shows the dot and a noAttach skin on the Assault Rifle does not.
    next.aim_dot = weapon && player_attachment(me) && me->aim_val >= 1.0f && !game->config.third_person && !me->inspecting && !ui->ended && class_fps; // isNormal (:195330)
    next.weapon = weapon;
    hud_timer(client, next.timer_text, sizeof(next.timer_text));
    next_extra.spread = (int) lroundf(hud_spread(me));
    next_extra.aim_pct = (int) lroundf(CLAMP(me->aim_val, 0.0f, 1.0f) * 100.0f);
    // v10.js:160506: `aimVal == 0 && canThrow && weapon.canThrow` (Krunker's aimVal 0 is KrunkNative's 1)
    next_extra.throw_cross = weapon && weapon->can_throw && me->can_throw && me->aim_val >= 1.0f;
    // v10 updateCrosshair (v10.js 221608): with a camera offset (thirdPerson) the crosshair stays
    // while aiming, except with a scope (its overlay takes over); so does KrunkNative's third person
    if (third_person_view(client) && !(weapon && weapon->scope)) next_extra.aim_pct = 0;
    // (thirdPerson || camOffset) & (!scope || noScope) ? 1 : ... * (freeMouse ? 0 : 1) (deob-10.0.3.js:260847): a
    // class camera's offset keeps it too; a free mouse otherwise hides it
    if ((class_cam.third_person || class_cam.has_offset) && !(weapon && weapon->scope)) next_extra.aim_pct = 0;
    else if (class_cam.free_mouse) next_extra.aim_pct = 100;
    next_extra.scoreboard = hud_scoreboard_key(client) && !hud_old_scoreboard(client); // g6: leaderType == 1 only
    hud_loadout(me, &next_extra);
    int ping = client->net_ping_ms >= 0 ? client->net_ping_ms : -1; // Krunker shows "-" for -1
    int reloading = next.reload_percent > 0;
    if (ov) hud_apply_override(client, &next, &next_extra, &ping, &reloading);

    const int health_changed = force || next.health != hud->health || next.max_health != hud->max_health || next.health_segments != hud->health_segments;
    const int ammo_changed = force || next.ammo != hud->ammo || next.ammo_max != hud->ammo_max || next.ammo_limit != hud->ammo_limit || next.no_reloads != hud->no_reloads ||
                             next.melee != hud->melee || next.reload_percent != hud->reload_percent;
    const int timer_changed = force || strcmp(next.timer_text, hud->timer_text) != 0;
    const int counters_changed = force || next.kills != hud->kills || next.deaths != hud->deaths || next.score != hud->score;
    const int class_changed = force || next.class_index != hud->class_index;
    const int scope_changed = force || next.scoped != hud->scoped;
    const int aim_dot_changed = force || next.aim_dot != hud->aim_dot;
    const int loadout_rebuild = force || next_extra.loadout_size != ui->extra.loadout_size || next_extra.loadout_base != ui->extra.loadout_base ||
                                memcmp(next_extra.loadout, ui->extra.loadout, sizeof(next_extra.loadout)) != 0 ||
                                memcmp(next_extra.skin, ui->extra.skin, sizeof(next_extra.skin)) != 0 || // skins: the label (weapHolder lastSkins)
                                memcmp(next_extra.nametag, ui->extra.nametag, sizeof(next_extra.nametag)) != 0 ||
                                next_extra.melee_icon != ui->extra.melee_icon;
    const int loadout_changed = loadout_rebuild || next_extra.loadout_index != ui->extra.loadout_index || next.weapon != hud->weapon ||
                                next_extra.can_throw != ui->extra.can_throw;
    char board_html[4096];
    board_html[0] = 0;
    if (next_extra.scoreboard) hud_scoreboard_html(client, g_hud_override.scoreboard, board_html, sizeof(board_html));
    const int scoreboard_changed = force || next_extra.scoreboard != ui->extra.scoreboard ||
                                   (next_extra.scoreboard && (ui->board_shown != 1 || hud_hash(board_html) != ui->board_hash));
    // crosshair settings changed in the Display tab (markup or opacity rules)
    const ClientRenderSettings *rs = client_render_settings();
    char cross_sig[sizeof(ui->cross_sig)], cross_opts[sizeof(ui->cross_opts)];
    hud_cross_sig(rs, next_extra.throw_cross, cross_sig, sizeof(cross_sig));
    snprintf(cross_opts, sizeof(cross_opts), "%d|%d|%g|%d|%g", rs->crosshair_always, rs->crosshair_use_opacity, rs->crosshair_opacity,
             rs->crosshair_use_opacity_m, rs->crosshair_opacity_m);
    const int cross_settings_changed = strcmp(cross_sig, ui->cross_sig) != 0 || strcmp(cross_opts, ui->cross_opts) != 0;
    if (cross_settings_changed) snprintf(ui->cross_opts, sizeof(ui->cross_opts), "%s", cross_opts);
    // v3.1.1 LqKL1: the crosshair opacity is also zero while inspecting the weapon
    const int inspecting = me->inspecting && !ov;
    const int cross_changed = force || inspecting != ui->inspecting || ui->cross_dirty || next_extra.spread != ui->extra.spread || next_extra.aim_pct != ui->extra.aim_pct ||
                              reloading != ui->reloading || next_extra.scoreboard != ui->extra.scoreboard || cross_settings_changed ||
                              next_extra.throw_cross != ui->extra.throw_cross;
    const int ping_changed = force || ping != ui->ping;

    if (!(health_changed || ammo_changed || timer_changed || counters_changed || class_changed || scope_changed ||
          loadout_changed || scoreboard_changed || cross_changed || fps_changed || ping_changed)) {
        return;
    }

    *hud = next;
    ui->extra = next_extra;
    ui->reloading = reloading;
    ui->inspecting = inspecting;
    hud->valid = 1;
    hud->next_emit_time = now + HUD_UI_MIN_INTERVAL;

    if (health_changed) hud_render_health(hud);
    if (ammo_changed) hud_render_ammo(hud);
    if (timer_changed) hud_render_timer(hud->timer_text);
    if (counters_changed) {
        dom_text_int("killsVal", hud->kills);
        dom_text_int("deathsVal", hud->deaths);
        dom_text_int("myScoreVal", hud->score);
        // kdVal = (kills / (deaths || 1)).round(1).toString()
        char kd[32];
        const double ratio = (double) hud->kills / (hud->deaths ? hud->deaths : 1);
        hud_format_number(round(ratio * 10.0) / 10.0, kd, sizeof(kd));
        if (!hud->kills && !hud->deaths) snprintf(kd, sizeof(kd), "0.0"); // resetGameSessionState: kdVal = "0.0"
        dom_text("kdVal", kd);
    }
    if (fps_changed || force) dom_text_int("ingameFPS", hud->fps);
    int streak = (int) me->kill_streak;
    if (ov) streak = hud_json_int(g_hud_override.hud, "streak", streak); // scenario hud.streak (kn-ingame-topright)
    if (force || streak != ui->streak) { // streakVal = currentKillStreak
        ui->streak = streak;
        dom_text_int("streakVal", ui->streak);
    }
    static int shown_team = -1; // io_updateTeam (isYou): the card's team name follows a team change too
    if (class_changed) {
        hud_render_class(hud->class_index);
        hud_render_team(client);
        shown_team = me->team;
    } else if (force || (int) me->team != shown_team) {
        hud_render_team(client);
        shown_team = me->team;
    }
    if (scope_changed) hud_render_scope(hud->scoped);
    if (aim_dot_changed) dom_style("aimDot", "opacity", hud->aim_dot ? "1" : "0");
    if (ping_changed) {
        hud_render_ping(ping);
        ui->ping = ping;
    }
    if (loadout_changed) hud_render_loadout(&ui->extra, loadout_rebuild);
    if (scoreboard_changed) hud_render_scoreboard(ui->extra.scoreboard, board_html);
    if (cross_changed) hud_render_crosshair(&ui->extra, ui->reloading || ui->inspecting);
    hud_seed_chat(client);
    hud_chat_channel_check(client);

    // TODO: call hud_ui_add_killfeed() when the game exposes kill events (player_kill()
    // only deactivates the victim today) and hud_ui_hit() when hitscan damage lands
    // (shared/src/player.c hitscan is still a TODO).
}

// punishPlayer(id, action) as the list sends it: the server's chat command for the action (kick
// "/kick", ban "/ban", kill, tp2 / tpme / bring, "/bring all" for 9); the server checks the rights
// botsPopup(config) (deob-10.0.7.js:224139-224157): genericPopup(..., "confPop") with v10's rows, each toggle "enabled"
// or "disabled" from the server's config; left click toggles, right click (debugBots(code, false)) turns it off
void hud_ui_bots_popup(const uint32_t flags) {
    static const struct {
        int code, flag;
        const char *label;
    } rows[][4] = {
        {{3, BOT_DEBUG_FLAG_FOLLOW_TARGET, "Follow"}, {4, BOT_DEBUG_FLAG_WATCH_TARGET, "Watch"}, {6, BOT_DEBUG_FLAG_MIMIC_TARGET, "Mimic"}, {9, BOT_DEBUG_FLAG_ATTACK_TARGET, "Attack"}},
        {{7, BOT_DEBUG_FLAG_TARGET_TEAM, "Target Team"}, {8, BOT_DEBUG_FLAG_TARGET_BOTS, "Target Bots"}, {0, -1, NULL}, {0, -1, NULL}},
        {{5, BOT_DEBUG_FLAG_SLIDE_HOP, "Bhop"}, {10, BOT_DEBUG_FLAG_FORCE_CROUCH, "Crouch"}, {17, BOT_DEBUG_FLAG_NOD_YES, "Nod Yes"}, {19, BOT_DEBUG_FLAG_ROAM, "Roam"}},
        {{11, BOT_DEBUG_FLAG_CAN_RESPAWN, "Can Respawn"}, {12, BOT_DEBUG_FLAG_USE_SPAWN_DELAY, "Spawn Delay"}, {0, -1, NULL}, {0, -1, NULL}},
        {{14, BOT_DEBUG_FLAG_JOIN_MESSAGE, "Join Message"}, {15, BOT_DEBUG_FLAG_LEAVE_MESSAGE, "Leave Message"}, {0, -1, NULL}, {0, -1, NULL}},
        {{13, BOT_DEBUG_FLAG_REMOVE_ON_DEATH, "Leave on Death"}, {16, BOT_DEBUG_FLAG_VOICE_CHAT, "Voice on Death"}, {0, -1, NULL}, {0, -1, NULL}},
        {{18, BOT_DEBUG_FLAG_GOD_MODE, "God Mode"}, {0, -1, NULL}, {0, -1, NULL}, {0, -1, NULL}},
    };
    StrBuf sb = {0};
    sb_append(&sb, "<div style='color:#fff;font-size: 19px;position:relative;margin-bottom:15px;text-align: center;'>Bot Debugging</div>"
                   "<div style='color: var(--green);font-size: 13px;position:relative;margin-bottom:15px;text-align: center;'>Left Click Toggle, Right Click Disable</div>");
    sb_append(&sb, "<div class='takeActionTable'><span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(0);clearPops();'>Clear All</span>"
                   "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(1);clearPops();'>Spawn 1</span>"
                   "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(21);clearPops();'>Spawn 7</span>"
                   "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(2);clearPops();'>Bring to</span></div>");
    for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
        sb_append(&sb, "<div class='takeActionTable'>");
        for (int i = 0; i < 4 && rows[r][i].label; i++)
            sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn %s' onclick='debugBots(%d);clearPops();' oncontextmenu='debugBots(%d, false);clearPops();'>%s</span>",
                       flags & (1u << rows[r][i].flag) ? "enabled" : "disabled", rows[r][i].code, rows[r][i].code, rows[r][i].label);
        sb_append(&sb, "</div>");
    }
    // v10.0.7's last row: Slimer sends 19 (Roam's code) and Juggernaut 20, both plain actions
    sb_append(&sb, "<div class='takeActionTable'><span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(19);clearPops();'>Slimer</span>"
                   "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='debugBots(20);clearPops();'>Juggernaut</span></div>");
    sb_append(&sb, "<div style='font-size: 12px;color: var(--yellow);text-align: center;'>Dont forget to clear bots</div>");
    char *html = sb_finish(&sb);
    ui_loadout_clear_pops();
    dom_display("popupHolder", "block");
    const HtmlElem pop = html_dom_by_id("genericPop");
    if (pop) {
        html_dom_set_attr(pop, "class", "confPop");
        html_dom_set_attr(pop, "style", "");
        html_dom_set_html(pop, html);
        html_dom_set_display(pop, "block");
    }
    free(html);
}

static void plist_punish_send(const int uid, const int action) {
    if (action == 2) { // Kick Spec: ADMIN_ACTIONS 2 with a null id (the host or canGlobalKick, deob-10.0.7.js:268431)
        if (menu_ui()->client) hud_votekick_admin_action(menu_ui()->client, 0, 2);
        return;
    }
    if (action == 0 || action == 1 || action == 6 || action == 7 || action == 8) { // Kick / Ban / FREEZE / Disconnect / Transfer Host: v10 ADMIN_ACTIONS (the server checks the right)
        if (menu_ui()->client) hud_votekick_admin_action(menu_ui()->client, uid, action);
        return;
    }
    const char *alias = hud_plist_alias(uid);
    char line[NET_CHAT_TEXT_SIZE] = "";
    if (action == 9) snprintf(line, sizeof(line), "/bring all");
    else if (alias) {
        const char *cmd = action == 0 ? "kick" : action == 1 ? "ban" : action == 3 ? "kill" : action == 4 ? "tp" : action == 5 ? "bring" : NULL;
        if (cmd) snprintf(line, sizeof(line), "/%s %s", cmd, alias);
    }
    if (line[0] && menu_ui()->client) client_chat_send(menu_ui()->client, line);
}

// the ban confirm's answer (v10 banPlayerConfirmed: clearPops, punishPlayer(id, 1))
static int g_ban_uid = -1;
static void plist_ban_answered(const int accepted, const char *text, void *user) {
    (void) text;
    (void) user;
    const int uid = g_ban_uid;
    g_ban_uid = -1;
    ui_loadout_clear_pops();
    if (accepted && uid >= 0) plist_punish_send(uid, 1);
}

// flagPlayerConfirmed(id, on): Krunker sends "flgu" on the game socket; Box Office's staff hacker flag is the
// brain's ["flg", name, 0|1] (profiles.c sh_flag, answered "fgr"), keyed by the account name.
static int g_flag_uid = -1, g_flag_on;
static void plist_flag_answered(const int accepted, const char *text, void *user) {
    (void) text;
    (void) user;
    const int uid = g_flag_uid;
    g_flag_uid = -1;
    ui_loadout_clear_pops();
    const char *alias = uid >= 0 ? hud_plist_alias(uid) : NULL;
    if (!accepted || !alias || !alias[0]) return;
    cJSON *f = cJSON_CreateArray();
    cJSON_AddItemToArray(f, cJSON_CreateString("flg"));
    cJSON_AddItemToArray(f, cJSON_CreateString(alias));
    cJSON_AddItemToArray(f, cJSON_CreateNumber(g_flag_on));
    char *text_json = cJSON_PrintUnformatted(f);
    cJSON_Delete(f);
    if (text_json) backend_social_send_text(text_json);
    free(text_json);
}

// The chat bans this session set, by player id (v10 keeps player.chatBanned on the list entry).
static struct { int uid; int banned; } g_chat_bans[64];
static int plist_chat_banned(const int uid) {
    for (size_t i = 0; i < sizeof(g_chat_bans) / sizeof(g_chat_bans[0]); i++)
        if (g_chat_bans[i].uid == uid && uid > 0) return g_chat_bans[i].banned;
    return 0;
}
static void plist_chat_ban_set(const int uid, const int banned) {
    size_t free_i = SIZE_MAX;
    for (size_t i = 0; i < sizeof(g_chat_bans) / sizeof(g_chat_bans[0]); i++) {
        if (g_chat_bans[i].uid == uid) { g_chat_bans[i].banned = banned; return; }
        if (free_i == SIZE_MAX && g_chat_bans[i].uid <= 0) free_i = i;
    }
    if (free_i != SIZE_MAX) { g_chat_bans[free_i].uid = uid; g_chat_bans[free_i].banned = banned; }
}

typedef struct { int uid, ban; char name[PLAYER_NAME_SIZE]; } ChatBanReq;

static void plist_chat_ban_label(const int uid, const int banned) {
    char id[32];
    snprintf(id, sizeof id, "chatBanBtn_%d", uid);
    const HtmlElem btn = html_dom_by_id(id);
    if (btn) html_dom_set_text(btn, banned ? "Chat Unban" : "Chat Ban");
}

// chatBanPlayer's answer (deob-10.0.7.js:224104-224125): an error is "Chat ban failed: <error>", a request that
// failed outright "Chat ban failed", else the label flips and the chat reads "Chat banned / Chat unbanned <name>"
static void plist_chat_ban_answer(ChatBanReq *r, const int status, const cJSON *data, const cJSON *err) {
    (void) data;
    const char *msg = cJSON_IsString(err) ? err->valuestring : cJSON_GetStringValue(cJSON_GetObjectItem(err, "message"));
    char line[160];
    if (err && !cJSON_IsNull(err)) {
        snprintf(line, sizeof(line), "Chat ban failed: %s", msg ? msg : "Error");
    } else if (status != 200) {
        snprintf(line, sizeof(line), "Chat ban failed");
    } else {
        plist_chat_ban_set(r->uid, r->ban);
        plist_chat_ban_label(r->uid, r->ban);
        snprintf(line, sizeof(line), "%s %s", r->ban ? "Chat banned" : "Chat unbanned", r->name);
    }
    hud_ui_add_chat_line_on(line, "#fff", -1);
}

// punishPopup's getChatBan (deob-10.0.7.js:224084-224090): {data: {chat_banned}} sets player.chatBanned and the label
static void plist_chat_ban_state(const ChatBanReq *r, const int status, const cJSON *data, const cJSON *err) {
    const cJSON *v = cJSON_GetObjectItem(data, "chat_banned");
    if (status == 200 && v && (!err || cJSON_IsNull(err))) {
        plist_chat_ban_set(r->uid, cJSON_IsTrue(v));
        plist_chat_ban_label(r->uid, cJSON_IsTrue(v));
    }
}

// the Box Office answers (kn_brain over HTTP: the {data, error} body)
static void plist_chat_ban_done(void *user, const int status, const char *body, const size_t length) {
    (void) length;
    ChatBanReq *r = user;
    cJSON *res = body ? cJSON_Parse(body) : NULL;
    plist_chat_ban_answer(r, res ? status : 0, cJSON_GetObjectItem(res, "data"), cJSON_GetObjectItem(res, "error"));
    cJSON_Delete(res);
    free(r);
}

static void plist_chat_ban_got(void *user, const int status, const char *body, const size_t length) {
    (void) length;
    ChatBanReq *r = user;
    cJSON *res = status == 200 && body ? cJSON_Parse(body) : NULL;
    plist_chat_ban_state(r, status, cJSON_GetObjectItem(res, "data"), cJSON_GetObjectItem(res, "error"));
    cJSON_Delete(res);
    free(r);
}

// the krunker.io answers (v10_gapi: krunker.io's gapi with the account's Bearer, {data, error} unwrapped)
static void plist_chat_ban_kio_done(void *user, const int status, const cJSON *data, const cJSON *error) {
    plist_chat_ban_answer(user, status, data, error);
    free(user);
}

static void plist_chat_ban_kio_got(void *user, const int status, const cJSON *data, const cJSON *error) {
    plist_chat_ban_state(user, status, data, error);
    free(user);
}

static void plist_moderation_url(char *url, const size_t n, const char *path) {
    char enc[512];
    backend_url_encode(enc, sizeof enc, account_session_token());
    snprintf(url, n, "%s%s?token=%s", backend_url(), path, enc);
}

// the request's player: NULL when there is none or no account backend to ask (Box Office: the brain and its
// session token; krunker.io: its gapi, v10's moderation client, krunker_kio_routes.c krunker_kio_gapi_write)
static ChatBanReq *plist_chat_ban_req(const int uid) {
    const char *alias = uid >= 0 ? hud_plist_alias(uid) : NULL;
    if (!alias || !alias[0]) return NULL;
    if (account_backend() != ACCOUNT_BACKEND_KRUNKER) {
        const char *token = account_session_token();
        if (!backend_enabled() || !token || !token[0]) return NULL;
    }
    ChatBanReq *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->uid = uid;
    snprintf(r->name, sizeof(r->name), "%s", alias);
    return r;
}

// getChatBan: GET /moderation/chat/<encodeURIComponent(name)> (deob-10.0.7.js:27208-27212)
static void plist_chat_ban_fetch(const int uid) {
    ChatBanReq *r = plist_chat_ban_req(uid);
    if (!r) return;
    char enc[200], path[260], url[1024];
    backend_url_encode(enc, sizeof enc, r->name);
    snprintf(path, sizeof path, "/moderation/chat/%s", enc);
    int sent;
    if (account_backend() == ACCOUNT_BACKEND_KRUNKER) {
        sent = v10_gapi("GET", path, NULL, plist_chat_ban_kio_got, r);
    } else {
        plist_moderation_url(url, sizeof url, path);
        sent = backend_http_request("GET", url, NULL, plist_chat_ban_got, r);
    }
    if (!sent) free(r);
}

// chatBan: POST /moderation/chat {player_name, ban} (deob-10.0.7.js:27213-27217)
static void plist_chat_ban(const int uid) {
    ChatBanReq *r = plist_chat_ban_req(uid);
    if (!r) return;
    r->ban = !plist_chat_banned(uid);
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "player_name", r->name);
    cJSON_AddBoolToObject(b, "ban", r->ban);
    int sent = 0;
    if (account_backend() == ACCOUNT_BACKEND_KRUNKER) {
        sent = v10_gapi("POST", "/moderation/chat", b, plist_chat_ban_kio_done, r);
    } else {
        char url[1024];
        plist_moderation_url(url, sizeof url, "/moderation/chat");
        char *json = cJSON_PrintUnformatted(b);
        sent = json && backend_http_request("POST", url, json, plist_chat_ban_done, r);
        free(json);
    }
    cJSON_Delete(b);
    if (!sent) free(r);
}

// Inline handlers this module owns (ui_handlers.c h_fallback); -1 = not ours.
int hud_ui_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, const int argc) {
    if (!name) return -1;
    if (!strcmp(name, "switchChat")) { // #chatSwitch
        hud_switch_chat();
        return 1;
    }
    if (!strcmp(name, "handleChatMsgAction")) { // a chat line's action (deob-10.0.7.js:228059-228061); 0 Join Queue
        const HtmlElem el = ev ? ev->target : 0; // this (events.c leaves HTML_ARG_THIS unresolved)
        const int action = argc > 1 && args[1].kind == HTML_ARG_NUM ? (int) args[1].num : -1;
        if (action != NET_CHAT_ACTION_JOIN_QUEUE || !el) return 1;
        if (ranked_ui_chat_join()) { // Idle: startMatchmaking($rankedAllRegions), then the link is spent
            html_dom_set_html(el, " [Joined Queue]");
            html_dom_remove_attr(el, "onclick");
            html_dom_set_style(el, "color", "#b7b7b7");
            html_dom_set_class(el, "chatMsgAction", 0);
        } else {
            html_dom_set_html(el, " [Queued]");
        }
        return 1;
    }
    if (!strcmp(name, "windows.22.searchPlayers")) { // Player List search box
        char value[sizeof(g_plist_search)] = "";
        if (ev && ev->target) html_dom_get_value(ev->target, value, sizeof(value));
        else if (ev && ev->value) snprintf(value, sizeof(value), "%s", ev->value);
        snprintf(g_plist_search, sizeof(g_plist_search), "%s", value);
        char *rows = hud_plist_rows();
        const HtmlElem holder = html_dom_by_id("playerListH");
        if (holder) html_dom_set_html(holder, rows);
        free(rows);
        return 1;
    }
    if (!strcmp(name, "muteUser")) { // muteUser(this, id, 0 chat / 1 voice): player.accid in or out of the mute list
        const int voice = argc > 2 && args[2].kind == HTML_ARG_NUM && args[2].num != 0.0;
        const HtmlElem btn = ev ? ev->target : 0; // this: the clicked button (events.c leaves HTML_ARG_THIS unresolved)
        int uid = -1;
        if (argc > 1 && args[1].kind == HTML_ARG_NUM) uid = (int) args[1].num;
        else if (argc > 1 && args[1].kind == HTML_ARG_STR && args[1].str) uid = atoi(args[1].str);
        const NetPlayerInfoPacket *info = uid >= 0 ? player_accounts_get(uid) : NULL;
        if (!info || info->account_id <= 0) return 1; // Game.players.findById(id).accid
        const int muted = social_toggle_mute(info->account_id, voice);
        if (btn) html_dom_set_text(btn, voice ? (muted ? "voice_over_off" : "record_voice_over") : (muted ? "speaker_notes_off" : "chat"));
        return 1;
    }
    if (!strcmp(name, "focusPlayer")) { // focusPlayer(id, this): follow / unfollow them, the list redrawn (updateWindow(23))
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 && args[0].kind == HTML_ARG_NUM ? (int) args[0].num : -1;
        if (uid >= 0 && menu_ui()->client) spectate_focus_player(menu_ui()->client, uid, 0);
        if (menu_ui()->active_window == 23) menu_show_window(23, 1);
        return 1;
    }
    if (!strcmp(name, "clearFocus")) { // clearFocus(): "Focus Cleared", updateWindow(23)
        spectate_clear_focus_player();
        if (menu_ui()->active_window == 23) menu_show_window(23, 1);
        return 1;
    }
    if (!strcmp(name, "punishPopup")) { // punishPopup(id): v10 genericPopup(..., "confPop")
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 ? (int) args[0].num : -1;
        char shown[PLAYER_NAME_SIZE];
        const char *alias = hud_plist_shown_alias(uid, shown, sizeof(shown));
        if (!alias) return 1;
        int dev = 0, kick = 0, host = 0;
        hud_plist_staff(menu_ui()->client, &dev, &kick, &host);
        StrBuf sb = {0};
        char q[96];
        snprintf(q, sizeof(q), "Are you sure you want to take action on %s?", alias); // windows.playerlist.punish
        sb_append(&sb, "<div style='color:#fff;font-size:15px;position:relative;margin-bottom:15px;'>");
        sb_append_esc(&sb, q);
        sb_append(&sb, "</div><div class='takeActionTable'>");
        // Kick: isHost || canGlobalKick (deob-10.0.7.js:224082)
        if (kick || host) sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='punishPlayer(\"%d\", 0);clearPops();'>Kick</span>", uid);
        // Ban: canGlobalBan = isDev || isMod (v10 punishPopup, game.deob.js:217250), and the official host too
        // (isHost || canGlobalBan). A KrunkerNative host's ban is not offered: its server's admin ban checks DEV / moderator
        if (kick || krunker_net_is_host()) sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn ban' onclick='banPlayer(\"%d\")'>Ban</span>", uid);
        // Flag / Unflag (canGlobalFlag) and Chat Ban (canChatBan, a moderation API call) for a signed-in target:
        // v10.0.7's punishPopup (deob-10.0.7.js:224082). Both are staff rights here (hud_plist_staff kick). The Chat Ban
        // label starts "Chat Ban"; getChatBan's answer turns it to "Chat Unban" (deob-10.0.7.js:224084-224090).
        const NetPlayerInfoPacket *target = player_accounts_get(uid);
        const int chat_ban = kick && target && target->account_id > 0 && target->level > 0;
        if (chat_ban) {
            const int hacker = (target->flags & NET_PLAYER_INFO_HACKER) != 0;
            sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn tag' onclick='flagPlayer(\"%d\", %d)'>%s</span>", uid, hacker ? 0 : 1, hacker ? "Unflag" : "Flag");
            sb_appendf(&sb, "<span id='chatBanBtn_%d' onmouseenter='playTick()' class='takeActionBtn kick' onclick='chatBanPlayer(\"%d\")'>Chat Ban</span>", uid, uid);
        }
        // the second table, always there (deob-10.0.7.js:224082): a DEV's Disconnect (canSilentKick = isDev || isAdmin,
        // :115238; action 7) and the host's Transfer Host (isHost; action 8 with the target)
        sb_append(&sb, "</div><div class='takeActionTable'>");
        if (dev) sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn kick' onclick='punishPlayer(\"%d\", 7);clearPops();'>Disconnect</span>", uid);
        if (host) sb_appendf(&sb, "<span onmouseenter='playTick()' class='takeActionBtn enabled' onclick='punishPlayer(\"%d\", 8);clearPops();'>Transfer Host</span>", uid);
        sb_append(&sb, "</div>");
        char *html = sb_finish(&sb);
        ui_loadout_clear_pops();
        dom_display("popupHolder", "block");
        const HtmlElem pop = html_dom_by_id("genericPop");
        if (pop) {
            html_dom_set_attr(pop, "class", "confPop");
            html_dom_set_attr(pop, "style", "");
            html_dom_set_html(pop, html);
            html_dom_set_display(pop, "block");
        }
        free(html);
        if (chat_ban) plist_chat_ban_fetch(uid);
        return 1;
    }
    if (!strcmp(name, "botsPopup") || !strcmp(name, "debugBots")) { // isDev only (deob-10.0.7.js:224128-224144)
        int dev = 0, kick = 0, host = 0;
        hud_plist_staff(menu_ui()->client, &dev, &kick, &host);
        if (!dev || !menu_ui()->client) return 1;
        if (name[0] == 'b') {
            hud_votekick_bot_config(menu_ui()->client); // botsPopup() without a config asks BOT_CONFIG; BOTS_POPUP draws it
        } else if (argc > 0) {
            const int code = (int) (args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : args[0].num);
            const int disable = argc > 1 && args[1].kind == HTML_ARG_BOOL && !args[1].num; // debugBots(code, false)
            hud_votekick_bot_debug(menu_ui()->client, code, disable);
        }
        return 1;
    }
    if (!strcmp(name, "punishPlayer")) {
        // punishPlayer(id, action): the server's chat commands, which check the rights themselves
        // (ADMIN_ACTIONS 0 kick, 1 ban, 7 disconnect, 8 transfer host; 3 kill, 4 TP2 = teleport to them, 5 TPME = bring them, 9 TPAll)
        const int action = argc > 1 ? (int) (args[1].kind == HTML_ARG_STR && args[1].str ? atoi(args[1].str) : args[1].num) : -1;
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 && args[0].kind == HTML_ARG_NUM ? (int) args[0].num : -1;
        plist_punish_send(uid, action);
        return 1;
    }
    if (!strcmp(name, "banPlayer")) { // banPlayer(id): v10's YES/NO confirm, then punishPlayer(id, 1)
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 && args[0].kind == HTML_ARG_NUM ? (int) args[0].num : -1;
        char shown[PLAYER_NAME_SIZE];
        const char *alias = hud_plist_shown_alias(uid, shown, sizeof(shown));
        if (!alias) return 1;
        char q[160];
        snprintf(q, sizeof(q), "Are you sure you want ban %s from this game?", alias); // windows.playerlist.ban
        g_ban_uid = uid;
        ui_confirm(q, plist_ban_answered, NULL);
        return 1;
    }
    if (!strcmp(name, "flagPlayer")) { // flagPlayer(id, on): a YES / NO confirm, then flagPlayerConfirmed (deob-10.0.7.js:224064-224103)
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 && args[0].kind == HTML_ARG_NUM ? (int) args[0].num : -1;
        const NetPlayerInfoPacket *target = player_accounts_get(uid);
        const int on = argc > 1 ? (int) (args[1].kind == HTML_ARG_STR && args[1].str ? atoi(args[1].str) : args[1].num)
                                : !(target && (target->flags & NET_PLAYER_INFO_HACKER));
        char shown[PLAYER_NAME_SIZE];
        const char *alias = hud_plist_shown_alias(uid, shown, sizeof(shown));
        if (!alias) return 1;
        char q[160];
        snprintf(q, sizeof(q), on ? "Mark %s as a hacker?" : "Remove the hacker mark from %s?", alias);
        g_flag_uid = uid;
        g_flag_on = on ? 1 : 0;
        ui_confirm(q, plist_flag_answered, NULL);
        return 1;
    }
    if (!strcmp(name, "chatBanPlayer")) { // chatBanPlayer(id): toggles the account's chat ban (deob-10.0.7.js:224104-224125)
        const int uid = argc > 0 && args[0].kind == HTML_ARG_STR && args[0].str ? atoi(args[0].str) : argc > 0 && args[0].kind == HTML_ARG_NUM ? (int) args[0].num : -1;
        plist_chat_ban(uid);
        return 1;
    }
    return hud_votekick_handle(menu_ui()->client, name, ev, args, argc); // kickVote, confirmPolice, callPolice, copyUser; -1 when not one
}
