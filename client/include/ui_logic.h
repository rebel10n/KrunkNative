#pragma once
// C UI logic layer over the DOM-ops API (html_dom.h): the C port of Krunker v7.1.4's
// menu and HUD JavaScript (src/index.js, src/libs/UI.js, src/ui/game.js) that drives its
// page (ui/, imported by tools/ui-import) without JavaScript. Contract: doc/html-ui-engine.md; plan: doc/html-engine-plan.md, "C UI
// logic". Built into every client: with KRUNKNATIVE_HTML_ENGINE=OFF the DOM ops are the
// no-ops of client/src/html/stub.c and html_ui_available() is 0.
//
//   client/src/ui/menu_ui.c      MenuUi state machine + the net/connection glue
//                                (client_menu_bind/tick, client_set_menu_open)
//   client/src/ui/ui_handlers.c  the inline-handler table (every on* name in the markup)
//   client/src/ui/ui_windows.c   window markup loading (ui/windows) + templating
//   client/src/ui/ui_settings.c  settings store (knSettings) + client_apply_setting
//   client/src/ui/hud_ui.c       HUD over DOM ops (reads MenuUi.settings, e.g. show_fps)
//
// Everything here runs on the main thread from html_ui_update()/client_menu_tick().
#include <client.h>
#include <html_dom.h>
#include <i18n.h> // I18N(key, english): every user-visible string (client/src/ui/i18n.c)
#include <net_ext.h> // NetSkinCopyIdsPacket (LoadoutLook.copies)

// Window ids: Krunker's showWindow(n) ids = windows[n - 1] + 1 (v7.1.4: 1 settings, 2 servers,
// 3 customize, 8 host, 24 join, 48 server finder, ...).
#define MENU_WINDOW_NONE 0
#define MENU_WINDOW_HOST 8
#define MENU_WINDOW_JOIN 24

#define MENU_CLASS_MAX 24 // Krunker's 16 classes plus KrunkNative's (Nettspend, doc/v7/decisions.md "Nettspend")
#define MENU_MAP_MAX 64
#define MENU_NAME_MAX 32

// Region label Krunker shows in #menuRegionLabel once it knows the game's region;
// "..." until then. KrunkNative has one server.
#define MENU_REGION_NAME "Local"

#define MENU_CLASS_LOADOUT_MAX 4
typedef struct {
    int index;
    const char *name;    // borrowed from Game.classes / rules_classes()
    const char *weapon;  // primary weapon name, "" when unknown
    int hp;
    char icon[48];       // textures/classes/icon_N.png
    const char *loadout_names[MENU_CLASS_LOADOUT_MAX]; // weaponConfig names of the class loadout
    int loadout_ids[MENU_CLASS_LOADOUT_MAX];           // their weapon ids (the skin each one wears)
    int loadout_count;
    char preview[96];    // textures/previews/weapons/<src>.png of the last loadout weapon ("" none)
} MenuClass;

typedef struct {
    int index;
    char name[48];
} MenuMap;

// Settings the engine acts on (CORE_SETTINGS in krunknative.js), as last applied
// through client_apply_setting(). Other systems (HUD, input) read them from here.
typedef struct {
    float sensitivity_x, sensitivity_y;
    float aim_sensitivity_x, aim_sensitivity_y;
    int invert_y;
    float fov;            // degrees (Krunker setting); applied to Camera.fov in radians
    float ads_fov_mlt;
    float scale_ui;       // 0.7 default (v7 desktop) -> uiCustomScale = 2 - scale_ui
    int ui_scaling;       // 0: #uiBase is not scaled at all
    int resolution_pct;   // `resolution` (percent)
    int shadows, soft_shadows, high_res_shadows, ambient_shading;
    int show_fps;
    float speed_scale, dmg_scale;
    float ambient_volume, guns_volume, player_volume, ui_volume;
} ClientSettings;

typedef struct {
    Client *client;
    int dom_ready;          // krunknative.js `bridgeUp`: the page exists and setup ran
    int menu_open;          // what the DOM currently shows (applyMenuOpen)

    // mirror of the old `state` event
    int in_game, connected, ready;
    char map_name[64];
    char mode_name[32];
    int name_set;           // a nickname was saved/committed (else #accName stays empty)

    char connect_error[160]; // text of the connection error screen; "" while connected/connecting
    int bubble_timer;        // speech bubble hide timer
    int rect_timer;          // coalesced sendPreviewRect (setTimeout 0)

    int active_window;       // MENU_WINDOW_* / Krunker id currently in #menuWindow
    int settings_tab;
    int settings_view;       // windows[0].settingType: 0 "basic" (default), 1 "advanced" (krk_advanced)
    int selected_map;        // Game.maps index picked in the host/games windows, -1 = none

    MenuClass classes[MENU_CLASS_MAX];
    int class_count;
    MenuMap maps[MENU_MAP_MAX];
    int map_count;

    char last_rect[96];      // last previewRect handed to class_preview.c (dedupe key)
    char last_instructions[4096];
    float viewport_w, viewport_h; // last scaleBase() viewport (resize fallback)

    ClientSettings settings;

    // state diffing (was menu_last / menu_emit_state)
    struct {
        int valid, in_game, connected, ready, map_index, mode_id, class_index, health;
    } last;
    const void *last_classes;
    size_t last_class_count;
    const void *last_maps;
    size_t last_map_count;
} MenuUi;

MenuUi *menu_ui(void);

// ---- menu_ui.c: krunknative.js functions, one for one
void menu_apply_open(int open);                  // applyMenuOpen
void menu_request_open(int open);                // requestMenu -> client_set_menu_open
void menu_update_instructions(void);             // updatePlayInstructions (4 states)
void menu_update_top_bar(void);                  // updateTopBar
void menu_update_class_box(void);                // updateClassBox
void menu_guest_name(char *out, size_t n);       // a guest's v10 name: "Guest_<sid>" while in a game, else "Guest"
void menu_show_speech_bubble(const char *text, double ms); // showSpeechBubble (2,100 ms default)
void menu_show_window(int id, int force);        // showWindow
int menu_open_window_id(void);                  // the window shown in #windowHolder, 0 when none is
void menu_toggle_window(int open);               // UI.toggleWindow
void menu_close_window(void);                    // closeWindow
void menu_rerender_if_open(int id);              // rerenderIfOpen
void menu_ads_apply(void);                       // the menu's ad slots at every round's init (deob-10.0.7.js:226526-226527)

// ---- mods_ui.c: the Mod Manager (4), Mod Loader (18) and Upload Mod (19)
char *mods_ui_window_gen(int id);   // NULL: not ours (or 19 signed out: the static capture)
void  mods_ui_window_post(int id);
int   mods_ui_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // -1 = not ours
void  mods_ui_query(const char *query); // ?mod=<name>: loads that mod
void  mods_ui_favorite(const char *id, HtmlElem star); // favoriteM(1, this, id)
// mod_pack.h hooks (main.c): canLoadMods, textures/logo.png -> #mainLogo (canChangeLogo), scripts/settings.txt
int   mods_ui_can_load(void);
void  mods_ui_pack_logo(const char *path);
void  mods_ui_pack_settings(const char *text, size_t len);
// startup: autoLoadLast's krk_lastMod loaded again (deob-10.0.7.js:225960)
void  mods_ui_autoload_last(void);
void  mods_ui_map_pack(const char *url); // a map's own pack came: the Loaded tab's "Server Mod" (mod_pack.h hook)
void  mods_ui_clear_all(void);           // Ctrl + /: setLastMod('') and windows[3].reset(true) (deob-10.0.7.js:209630)
// The hub's Publish / Update Mod popup body (social_ui.c publishModPopup): window 19's form and upload. name, mod_id
// and thumb (the mod has a thumbnail) prefill an update; name NULL is a new mod. done runs after a successful upload.
char *mods_ui_hub_publish(const char *name, const char *mod_id, int thumb, void (*done)(void));
// a Junk-priced purchase's new balance ("12.34", the brain's reply): set as the "uj" push sets it (account_ui.c)
void account_ui_set_junk(const char *text);
void account_ui_set_funds(double kr); // an Eterno KR purchase's reply balance (junk_shop_ui.c)
int  menu_window_is_open(void);                  // #windowHolder display == block
int  menu_error_screen_shown(void);              // the Lost Connection screen (#instructionsUpdate) is up
void menu_scale_base(void);                      // scaleBase
void menu_send_preview_rect(void);               // sendPreviewRect -> client_class_preview_set_rect
void menu_schedule_rect(void);                   // scheduleRect
void menu_play(void);                            // play
int  menu_connected(void);                       // the transport is up (game server or sandbox)
int  menu_can_play(void);                        // connected and the map is in: menu_play enters now
void menu_play_when_ready(void);                 // play once the map is in (reconnects first when down)
void menu_play_cancel(void);                     // a play waiting for its connection is dropped (Lost Connection)
void menu_host_offline(void);                    // hostOffline
void menu_host_switch(const cJSON *map);         // a running local game reloads on another (a fresh page): call before the reload
void menu_retry_connect(void);                   // retryConnect
void menu_show_connecting(void);                 // the loading spinner for a reconnect / retry (the page's map)
void menu_show_connecting_map(const char *map);  // the spinner for a server switch to the game on `map` ("" / NULL: not known)
int  menu_connecting(void);                     // the spinner is up (a connect under way)
void menu_connect_stopped(void);                // a Quick Play search was stopped by the player: the spinner goes, no error (quick_play_retry.h)
int  menu_loading(void);                        // the game is loading (a connect, the boot curtain, Strike's loading screen): Escape does nothing
// v10.0.2 boot curtain (#instructionsFadeBG until the first INIT, then its 0.7 s fade), #loadGamNm
// and the auto-respawn countdown (menu_ui.c)
void menu_auto_respawn_begin(const Client *client); // the death delay ended: autoRespawn(forceSpawn + 1)
void menu_boot_scenario(const cJSON *boot);      // --render-scenario state.boot
void menu_auto_respawn_scenario(const cJSON *seconds); // --render-scenario state.autoRespawn
void menu_update_art_scenario(const cJSON *id);   // --render-scenario state.updateArt
void menu_show_connect_error(const char *error, const char *code); // the error screen with this message / Krunker code (a restart's resume)
void menu_set_class_index(int index, int silent);// setClassIndex
void menu_select_class(int index);               // selectClass
void menu_select_map(int index);                 // knSelectMap
void menu_commit_account_name(void);             // commitAccountName
void menu_set_active_tab(int n);                 // setActiveTab (windows[3]/[9].switchTab)
void menu_log(const char *fmt, ...);             // KN.log('info', ...)
const MenuClass *menu_class_at(int index);       // classAt
const MenuMap *menu_map_by_name(const char *name); // mapByName

// ---- hud_ui.c: game-event entry points (HUD over DOM ops)
//   hud_ui_add_killfeed: one kill-feed row; killer/victim are player names, weapon_icon is
//     the Weapon.icon stem ("icon_2") or NULL/"" for a text-only row.
//   hud_ui_hit: restarts the hit-marker animation (kill = red, 1.2x bars).
void hud_ui_add_killfeed(Client*, const char *killer, const char *victim, const char *weapon_icon, int is_headshot);
void hud_ui_hit(Client*, int kill);

// ---- ui_handlers.c
// selectHostMap(name, creator)'s Host Game flow; also the game page's mapToLoad (the hub's hostMap, app_mode.c)
void ui_host_map_select(const char *name, const char *creator);
void ui_handlers_install(MenuUi *ui);            // html_ui_set_handlers + the non-inline listeners
// Module handlers (ui_handlers.c h_fallback): the inline-handler names one module owns.
// -1 = not ours, else the handler's result (0 = `return false`).
int ui_settings_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // ui_settings.c
char *ui_settings_shader_html(void); // the Shader Inputs block of the advanced Render tab (mod shader passes), malloc'd; NULL none
int ui_controls_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // ui_controls.c
int ui_loadout_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc);  // ui_loadout.c
int hud_ui_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc);      // hud_ui.c

// ---- ui_windows.c
// Small string builder shared by the window generators and the menu.
typedef struct {
    char *data;
    size_t len, cap;
} StrBuf;
void  sb_append(StrBuf*, const char*);
void  sb_append_n(StrBuf*, const char*, size_t);
void  sb_append_esc(StrBuf*, const char*);        // esc(): & < > " '
void  sb_appendf(StrBuf*, const char *fmt, ...);
char *sb_finish(StrBuf*);                          // returns the (always non-NULL) buffer; StrBuf is reset
void  sb_free(StrBuf*);

void  sb_append_replace_all(StrBuf*, const char *tpl, const char *needle, const char *replacement); // tpl.split(needle).join(r)

// windows.json entry of one captured window (tools/ui-import/windows_v7.py)
typedef struct {
    const char *header;      // windowHeader.innerHTML
    int sticky;              // #menuWindow.stickyHeader
    const char *cls;         // #menuWindow class after showWindow ("dark", "stickyHeader dark", "menuWindowF dark")
    const char *style;       // #menuWindow inline style after showWindow (overflow-y, width, max-height)
    const char *label;       // windows[n].label ("settings", "server_browser", ...)
} UiWindowMeta;
int         ui_windows_load(void);                       // ui/windows/windows.json + files; 1 on success
int         ui_windows_reload(void);                     // F5: the templates read again (game_reload.c)
const char *ui_windows_html(const char *key);            // the captured markup of showWindow(key), "" when absent
const UiWindowMeta *ui_windows_meta(const char *key);    // NULL when v7 has no such window
int         ui_settings_view_tab_count(int view);        // windows[0].tabs[basic|advanced].length
const char *ui_settings_view_tab_html(int view, int tab); // the captured windows[0] markup on that tab
const char *ui_settings_view_tab_name(int view, int tab); // "General", "Controls", ...
int         ui_settings_tab_count(void);                 // the advanced view (every setting)
const char *ui_settings_tab_html(int tab);
int         ui_controls_tab_count(void);                 // windows[6].tabs (Change Controls)
const char *ui_controls_tab_html(int tab);               // captured markup (default binds) of that tab
const char *ui_controls_tab_name(int tab);
// windows[id - 1].gen(): malloc'd markup for #menuWindow, header text and stickyHeader
// flag. NULL when the id is not available in KrunkNative.
char *ui_window_generate(int id, const char **header, int *sticky);
void  ui_window_meta(int id, const char **cls, const char **style); // showWindow's #menuWindow class + inline style
void  ui_window_post(int id);                             // WINDOWS[id].post()
// UTILS.assetsUrl(path) of an image the page's own tree holds (ui/img/...: the menu imports,
// tools/ui-import/fetch_season_images.sh): "./" + path, resolved against ui/ like the page's
// own markup (v7's hook.js rewrote assets.krunker.io to its local tree the same way).
void  ui_img_url(const char *path, char *out, size_t n);
const char *ui_window_key(int id);                        // "1".."52"; NULL unknown
const char *ui_map_thumb(const char *name);               // mapThumb()
void        servers_ui_set_host_type(int host_type);      // openHostWindow(false, type): the Host Game window's config.hostTypes index
int         servers_ui_host_type(void);                   // GAME_HOST_CUSTOM unless set

// ---- ui_settings.c
void ui_settings_load(void);                     // loadSettings (knSettings)
int  ui_settings_loaded(void);                   // 1 once ui_settings_load has run (the store exists)
void ui_settings_collect_defaults(void);         // collectDefaults (scraped from the settings tabs)
const cJSON *ui_setting_value(const char *key);  // settingValue: saved else default, NULL unknown
const cJSON *ui_setting_saved(const char *key);  // settings[key] only
int  ui_setting_number(const char *key, double *out); // 1 when settingValue(key) is a number
int  ui_setting_is_false(const char *key);       // settingValue(key) === false
// v10 per-weapon settings (vmSetts / gpSetts "Per Weapon", ui_settings.c): the held weapon's clone
// "<key>_<weapon id>" of a perWep / perWepG setting. 0 when the mode is off, weapon < 0 or key is not one.
int  ui_setting_weapon_mode(int gameplay);       // vmSetts (0) / gpSetts (1) is Per Weapon
int  ui_setting_weapon_value(const char *key, int weapon, double *out);
float ui_setting_weapon_float(const char *key, int weapon, float fallback); // the clone, else fallback
void ui_setting_to_string(const cJSON *value, char *buf, size_t n); // String(value)
void ui_settings_set(const char *key, const HtmlArg *value); // setSetting(key, value)
void ui_settings_set_string(const char *key, const char *value);
// The player changed `key` (the window, a key bind, KrunkScript, the image picker): the preset becomes Custom
// (set()'s selectSettingPre(2, true), deob-10.0.7.js:214445). Programmatic writes skip it.
void ui_settings_user_changed(const char *key);
void ui_settings_reset(void);                    // resetSettings
void ui_settings_export(void);                   // exportSettings (log)
char *ui_settings_export_text(void);             // exportSettings(true): the text, malloc'd (account settings upload)
void ui_settings_apply_values(HtmlElem root);    // applySettingValues
void ui_settings_push_saved(void);               // pushSavedSettings (CORE_SETTINGS first)
int  ui_settings_parse_preset_name(const char *name); // ?kn_preset= name/index -> 0..5, or -1
void ui_settings_apply_preset_silent(int target);     // apply preset silently (even if already active) and push
void ui_settings_sync_tick(void);                     // O(1) poll for cross-tab sync + Theatre postMessage bridge
int  ui_settings_reload(void);                   // F5: knSettings read again and pushed (game_reload.c); changed count
void ui_settings_search(const char *query);      // windows[0].searchList body
void ui_settings_collapse_folder(HtmlElem header); // windows[0].collapseFolder
// Apply one setting to the game (value as String(value): numbers, "true"/"false", text).
void client_apply_setting(Client*, const char *key, const char *value);

// ============================================================================ scenario
// BEGIN ui_scenario block: `client_bin --render-scenario` (tools/uidiff) and the game-event
// entry points it drives. The HUD/menu functions below are real UI logic (usable by game
// events); only ui_scenario_* and the hud_ui_set_* overrides are scenario-mode tools.

// ---- hud_ui.c: more game-event entry points
typedef struct {
    const char *killer;  // killer alias; NULL/"" = "You Died" (no VS layout)
    const char *weapon;  // killer's weapon (or skin) name shown as [name]
    int level;           // killer class level ("lvl N", at least 1)
    int score;           // +score for the kill (v3 kill card; v7's death screen does not show it)
    int class_index;     // killer class -> textures/classes/icon_N.png
    // v7 death screen (f1975); zero = unknown
    const char *weapon_icon; // killer weapon's weaponConfig.icon ("icon_2") -> img/death-ui/<icon>.png
    int thrown;          // a thrown knife: "Thrown [name]"
    int my_level;        // our class level ("lvl N")
    int stats;           // the life's stats below are set (else the HUD samples time alive / kills / score)
    int time_alive_ms, shots, kills, life_score; // shots < 0 = "Unknown"
    const char *accuracy; // "47%"; NULL = "Unknown"
    // part 2a: the rest of f1975 (NET_PACKET_DEATH_INFO / the killer's and our SPAWN data)
    const char *weapon_color;    // the killer's weapon skin rarity colour ("[name]"), NULL = rgba(255,255,255,0.7)
    int weapon_rainbow;          // the skin's rarity animates (Unobtainable): rainbowText when rarityAnim is on
    const char *killer_card_url; // .death-row-bottom-bg banners: Game.store.skins[playerCardIndex].thumbnail, NULL none
    const char *my_card_url;
    const char *pc_stat_name;    // the killer's player card stat: config.playerCardStats[i].name, NULL = none ("3" [2] null)
    const char *pc_stat_value;
    const char *flag_code;       // the killer's Country Flag, ISO code ("us"): Strike's kill card flag (img/flags/3x2), NULL none
    int hide_extras;             // another player's level and card stat are hidden (Hide player names, player_names.h)
} HudKillCard;
// v7 io_killPlayer for the local player: #deathUIHolder (f1975) + UI.toggleGameUI(false).
void hud_ui_show_death(Client*, const HudKillCard *card);
void hud_ui_hide_death(Client*);                 // respawn: UI.toggleGameUI(true)
void hud_ui_round_switch(Client*);               // official "rds": death card hidden, onDeathScrn, game UI off (until the respawn)
// UI.showEndScreen(false) + fq()/fD(): result 1 victory, 0 defeat, -1 draw; next_round "MM:SS".
void hud_ui_show_end_screen(Client*, int result, const char *next_round);
void hud_ui_show_end_title(Client*, int result); // a dead player's round end: the result title alone (no end screen)
// An official lobby's clock state ("t" arg 1): 2 "MATCH OVER", 3 "MATCH ABANDONED" in #endTimer instead of the
// "Next Round in" countdown; 0 / 1 the countdown again (krunker_link.c NET_EXT_KN_OFFICIAL_CLOCK_STATE)
void hud_ui_set_end_clock_state(int state);
// Next round started (net INIT): undo hud_ui_show_end_screen (#endUI hidden, menu or HUD
// back per the current state, damage indicators cleared).
#define HUD_UI_HAVE_HIDE_END_SCREEN 1
void hud_ui_hide_end_screen(Client*);
// GUI.endScreen.changeTab(id): "leaderboard", "performance", "clanwar" or "medals".
void hud_ui_end_screen_tab(const char *tab);
// WP-E part 2c: the end screen's Medals tab (NET_PACKET_END_MEDALS: endData.mdls), the Rewards tab
// (matchRewardSummary.skins of completed challenges) and #endChals' completed challenge cards
// (io_challengeCompleted). All reset when the end screen goes (a new game).
void hud_ui_set_end_medals(const NetEndMedalsPacket *packet);
// The end table's player cell (v10 showTable, endStats[1], deob-10.0.7.js:226755-226764): what a row shows of the player.
typedef struct {
    int flag;                       // flagIndex (NET_EXT_KN_PLAYER_RANK_FLAG), -1 none
    double pfp_id;                  // `premiumT ? iíìííìì(accid)`: the account whose picture shows, 0 = ./img/player_pfp.png
    const char *clan;               // " [clan]" in the link, NULL / "" none
    int creator, premium, featured; // the verified / beenhere / check_circle icons
    int badge;                      // badgeIndex, -1 none
    int rank;                       // rankedRank, 0 none
} HudEndCellInfo;
// What `player` of the live game shows there (its PLAYER_INFO, rank / flag and badge; nothing of the others while
// Hide player names is on).
void hud_ui_end_cell_info(const Client *client, const Player *player, HudEndCellInfo *out);
// The cell's markup without its <td>: the flag, the picture, the profile link (profile_name NULL: a plain span, the
// names being hidden) with `shown` (streamer-scrambled here) in `color`, the badge icons and the rank.
void hud_ui_end_name_cell(char *out, size_t size, size_t *len, const HudEndCellInfo *info, const char *profile_name, const char *shown,
                          const char *color);
// The end table's "reward" cell without its <td> (endForm.reward, deob-10.0.7.js:18317, and v10.0.7's skinReward cell
// :226765-226770): with a skin (> 0) a .skinReward thumbnail in its rarity colour (openSales on click), then
// "<span style='color:#F8C55C'>+kr</span> KR" or "NONE".
void hud_ui_end_reward_cell(char *out, size_t size, int kr, int skin);
void hud_ui_add_reward_skin(int skin);
// A mid-match CHALLENGE_COMPLETED's REW.jnk (deob-10.0.7.js:225219): into matchRewardSummary.junk, the Rewards tab's Junk card
void hud_ui_add_reward_junk(double junk);
void hud_ui_end_refresh(void); // re-render the end screen tab (the Battle Pass bpData came in late)
void hud_ui_end_results_now(const Client*); // --render-scenario endscreen.results: skip config.endAnim
void hud_ui_skin_found(Client*, int uid, int skin); // season-system: NET_PACKET_SKIN_FOUND (v7 "skin" / "skinF")
void hud_ui_found_junk(const char *line);           // NET_CHAT_FOUND_JUNK "You found [x.xx] Junk" (v7 io_foundJunk)
// v10 "unb" / "unbS" (NET_EXT_UNBOX_MESSAGE): "<name> unboxed [item]" with Show Unboxings on. uid >= 0: a player of the
// game, else `name`; kr > 0: the Free KR item store.freeKR[item] ("<kr> KR"), else store.skins[item].
void hud_ui_unboxed(Client*, int uid, const char *name, int item, int kr);
// v10 "lotWin" (NET_EXT_LOTTERY_PRIZE_WON): "<name> won <prize> in the raffle!" (type NET_PRIZE_*)
void hud_ui_raffle_won(Client*, int uid, int type, const char *ref, double quantity);
// The v10.0.3 S2C follow-ups' page parts (client/src/ui/s2c_ui.c, doc/v10/s2c-coverage.md):
void s2c_ui_charge_request(Client*, int id, double amount, int modal); // "chreq": #chargeModal / #chargeConfirm, 15 s
int  s2c_ui_charge_key(Client*, int yes);         // kickVoteY / kickVoteN while a charge waits (no vote took it): 1 = taken
int  s2c_ui_charge_modal_open(void);              // #chargeModal is up: the pointer lock stays off (menu_ui.c)
void s2c_ui_wars_clan(Client*, int has, const char *clan_name); // "warsClan": the clan; the Turf Wars popup once per game
void s2c_ui_on_init(Client*);                     // INIT: no clan, the popup may show again, no charge prompt
void s2c_ui_tick(Client*);                        // per frame: entering the game schedules the Turf Wars popup
void s2c_ui_edit_map(const char *json, size_t len); // "edMp": the map staged as mapToEdit, the editor opened
void s2c_ui_stage_map_to_edit(const char *json, size_t len); // edMp's mapToEdit staging (col / l false dropped); F6 too
void hud_ui_end_challenge_completed(int icon, const char *name);
void hud_ui_end_title_unlocked(int title_id);       // chlR's titles: the "Title unlocked!" card in #endChals
void hud_ui_challenge_mid_game(const char *name);   // chgC mid-match: "Finish the game to complete: [name] challenge"
void hud_ui_render_team(const Client*);     // the player card's team type / name (io_updateTeam, isYou)
int  hud_ui_end_screen_up(void);            // END to INIT (title animation or results): no menu over it unless toggled
int  hud_ui_end_screen_interactive(void);   // end-screen results up: pointer free, mouse goes to the page
int  hud_ui_toggle_end_screen(Client*);     // UI.toggleEndScreen: results <-> menu (Escape, controller Start); 1 = acted
// The HUD's visibility pass (UI.toggleGameUI / toggleControlUI per the current state: playing,
// dead, menu, end screen) runs again next frame, and every piece that follows its layout epoch
// re-applies itself after it. A state owner that gives the HUD back without a menu / pointer
// change (spectating ended, a speed-run mode left, a new INIT) calls this instead of
// restoring the elements it hid.
void hud_ui_relayout(void);
// INIT (a new session, round, map or mode): v7 resetGameSessionState's toggleGameUI(true) (the
// relayout above) and f1904(Game.isComp) (the comp lobby's menu or the default one).
void hud_ui_on_init(Client*);
void hud_ui_map_loading_begin(Client*); // v10.0.4 #loadingBg: this match's map card (hud_ui.c)
int hud_ui_map_loading_begin_init(Client*, int map_index, int mode_id); // the same at the INIT, before the load (0: no map named)
void hud_ui_on_config(Client*); // a GAME_CONFIG applied (it may follow the INIT): f1904 again with it
// The in-match gates of a ranked lobby (v10 INIT g:219154-219156 and g:219431): every INIT (hud_round_page)
// and the server's NET_EXT_KN_RANKED_MATCH (net/game_events.c), after game.is_ranked is set.
void hud_ui_match_gate(Client*);
// The game was left (client_leave_game): v10 loads a new page, so #chatList, #killFeed, the death
// card, the end screen, the damage indicators and the leader stats of that game all go.
void hud_ui_leave_game(Client*);
void hud_ui_game_time_flush(void);       // the game time total stored now (client_settings_exit: at exit)
char *hud_ui_player_list_html(void);        // windows[22].gen(): "Player List" (pListKey, showWindow(23)); malloc'd
// The player list's actions (client/src/ui/hud_votekick.c): the vote kick
// prompt (#voteToKick, io "vk"), the kickVoteY / kickVoteN keys, the K.P.D call and its answer.
struct NetVoteKickStatePacket;
struct NetVoteForfeitStatePacket;
struct NetKpdResponsePacket;
void hud_votekick_on_state(Client*, const struct NetVoteKickStatePacket*);           // NET_EXT_VOTE_KICK_STATE
void hud_votekick_on_forfeit(Client*, const struct NetVoteForfeitStatePacket*);      // NET_EXT_VOTE_FORFEIT_STATE (#voteToForfeit)
void hud_votekick_on_kpd(Client*, const struct NetKpdResponsePacket*, const char *json, size_t json_len); // NET_EXT_KPD_RESPONSE
int  hud_votekick_key(Client*, int yes);          // kickVoteY (1) / kickVoteN (0) pressed: 1 when a vote took it
void hud_votekick_reset(void);                    // INIT: no vote, nothing voted on, the phone down
int  hud_votekick_active(void);                   // a vote runs (voteToKick shown)
const char *hud_votekick_target(void);            // its target alias ("" none)
int  hud_votekick_row_allowed(const Client*, const char *alias, int level_ok); // the row's Votekick button (v10 :214300)
int  hud_votekick_kpd_row_allowed(const Client*); // the row's K.P.D button (account level >= 5)
void hud_votekick_kpd_list(Client*, int code, int off, const char *q); // "kpd" tab 4 Demos (off, q) / 5 Reviewers: NET_EXT_KPD_LIST
void hud_votekick_scenario_lists(int on);          // --render-scenario state.kpdPolice: lists from the fixture, no request
void hud_votekick_scenario_list(Client*, int code, const char *json); // the fixture's policeRes (one page)
void hud_votekick_watch_demo(const char *tok, const char *ct);   // watchDemo: no demo file here, v10's failed download
void hud_votekick_copy_demo_link(HtmlElem el, const char *tok, const char *ct); // copyDemoLink: <origin>/?demo=tok&sus=ct
void hud_votekick_kpd_request(Client*, int tab);  // "kpd" tab 1 / 2 / 3: an officer's list for the K.P.D popup
void hud_votekick_admin_action(Client*, int uid, int action); // NET_EXT_ADMIN_ACTION: 0 kick, 1 ban (DEV; the server checks)
void hud_votekick_bot_config(Client*);                         // botsPopup(): NET_EXT_BOT_CONFIG (BOT_CONFIG, DEV; answered BOTS_POPUP)
void hud_votekick_bot_debug(Client*, int code, int disable);   // debugBots(code[, false]): NET_EXT_BOT_DEBUG (BOTS)
void hud_ui_bots_popup(uint32_t flags);                        // BOTS_POPUP: v10.0.7 botsPopup(config)'s popup from NET_EXT_BOT_CONFIG
char *hud_kpd_list_html(int code, int status, const char *message, const char *json, size_t json_len); // policeRes 1 / 2 / 3 table, malloc'd
int  hud_votekick_handle(Client*, const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // kickVote, confirmPolice, callPolice, copyUser, policeJoin
void hud_votekick_set_override(const struct cJSON *rows); // --render-scenario state.playerList (hud_ui.c rows from these)
const struct cJSON *hud_votekick_override(void);
// The K.P.D officer's case (NET_EXT_KPD_DATA, v10 startGame kpdData {sus, caller}): the list's red
// suspect row, the spectator panel #specKPDContr ("Is <name> hacking?") and the kpdVoteY / N keys
// that send "rkpd" (NET_EXT_KPD_RATE); "kpdf" (NET_EXT_KPD_RESET) opens the verdict again.
struct NetKpdDataPacket;
void hud_votekick_on_kpd_data(Client*, const struct NetKpdDataPacket*);
void hud_votekick_on_kpd_reset(Client*);
int  hud_votekick_kpd_key(Client*, int yes);      // 1 when the case took the key (spectating)
void hud_votekick_on_session_lost(void);          // a disconnect under a K.P.D call: the phone down now
void hud_votekick_scenario_phone(int up);         // --render-scenario state.kpdPhone: the phone up, no request
int  hud_votekick_kpd_sus(const Client*);         // the suspect's uid, -1 no case on this connection
int  hud_votekick_kpd_caller(const Client*);      // the reporter's uid, -1 none
int  hud_votekick_kpd_panel_visible(const Client*);
// "<victim> committed <random config.suicides entry>" kill-feed row (no killer/weapon).
#define HUD_UI_HAVE_KILLFEED_SUICIDE 1
void hud_ui_add_killfeed_suicide(Client*, const char *victim, int victim_is_you);
// Damage-direction indicator (Krunker "h" packet -> aV.hits, game-overlay am()): the
// local player was hit by a dealer at world x/z; fades over config.hitLife (2 s).
#define HUD_UI_HAVE_DAMAGE_FROM 1
void hud_ui_damage_from(Client*, float x, float z);
// Damage number (game-overlay NJ2 / dmgNums) at the world hit point: `value` damage dealt,
// `crit` = headshot (critColor). Drifts up for 1 s; showDMG/dmgColor/critColor/dmgScale apply.
#define HUD_UI_HAVE_DAMAGE_NUMBERS 1
void hud_ui_damage_number(Client*, float x, float y, float z, double value, int crit); // value: the exact damage (dmgType)
// client_hud_html_tick reads the live match values itself: timer = Client.net_round_seconds
// (>= 0, else the configured match length), score = Player.score, ping = Client.net_ping_ms,
// scoreboard = Game.players sorted by score (Player.name). Scenario overrides still win.
#define HUD_UI_HAVE_LIVE_VALUES 1
// One #chatList row (Krunker gB/gy): name+msg = player line, else color = server line
// (type 2), else a plain game line (type 1).
void hud_ui_add_chat(const char *name, const char *msg, const char *color);
void hud_ui_chat_actions(const uint8_t *ids, int count); // NET_EXT_KN_CHAT_ACTIONS: the last chat row's v10 actions ([Join Queue])
int  hud_ui_chat_last_row(void);                         // the last chat row's N (#chatMsg_N), -1 once its actions were given
void hud_ui_chat_actions_row(int seq, const uint8_t *ids, int count); // those actions on row N (a render scenario's replay)
void hud_ui_add_server_line(const char *msg, const char *color); // a server line already shown (its names by uid, Hide player names)
// The live trade of Trade mode (trade_ui.c, doc/v10/trade.md): v10's windows[36] (showWindow(37)), its packets
// (NET_EXT_TRADE_*), the request line, the player list's requestTrade and the in-world prompt (interact type 5).
void  trade_ui_on_ext(Client*, uint16_t subtype, const uint8_t *body, uint16_t length);
char *trade_ui_window_gen(void);        // windows[36].gen: "Error" without a trade
int   trade_ui_handle(const char *name, const HtmlEvent*, const HtmlArg*, int argc); // windows[36].*, acceptRequest, requestTrade
void  trade_ui_on_show_window(int id);  // showWindow(id != 37) cancels the trade (deob-10.0.3.js:253813)
void  trade_ui_on_close_window(int id); // the trade window's close: windows[36].close (cancel)
int   trade_ui_active(void);
int   trade_ui_interact_target(const Client*); // the trade prompt's player uid, -1 none
void  trade_ui_prompt(int uid, const char *key_html, int mobile, char *out, size_t size); // "Press [key] to Trade with [NAME]"
void  trade_ui_tick(Client*);
void  trade_ui_scenario(const cJSON *state); // --render-scenario "trade": a session's window without a server
void hud_ui_add_chat_channel(const char *name, const char *msg, const char *color, int channel, int human); // WP-E: a v7 "ch" line on its channel (-1 all); human: Show Player Messages may hide it
// A game / server line (no sender) on a chat tab (0 global, 1 team; every tab outside team modes, -1 always),
// in `color` (NULL: the plain style): an official lobby's addChat lines (game_events.c NET_EXT_KN_OFFICIAL_CHAT)
void hud_ui_add_chat_line_on(const char *msg, const char *color, int channel);
// An official server's named line (join / leave / kick / ranked: "chi" key [name, ...]; the name is args[0]): shown by
// the name's player identity and the template translated, the row and the console echo with no text rewrite. 0 when
// `key` is no such line (the caller shows it as before).
int hud_ui_add_official_name_line(const char *key, const char *const *args, int argc, const char *color, int channel);
void hud_ui_add_player_chat(const char *name, const char *msg, int human); // a NET_CHAT_PLAYER line: human hidden by Show Player Messages off, a bot's always shown
void hud_ui_clear_chat(void);                    // empty #chatList, no join lines seeded
void hud_ui_restyle_chat(int bg, int outline);   // chatBGOp / chatTextOutline set(): every .chatItem restyled
void hud_ui_update_chat_timer(double seconds);   // chatTimer set(): window.updateChatTimer(v)
// hud_ui_add_killfeed with explicit "You" flags and the row's age (into its 4 s life). A NULL
// killer (not "You") is a self-kill: weapon + victim only. Old Scoreboard puts the row in #chatList.
// `streak` >= 0: a streak kill (v7 info.stk, the Nuke's): its img/streaks icon replaces the weapon's.
void hud_ui_add_killfeed_ex(Client*, const char *killer, int killer_is_you, const char *victim, int victim_is_you,
                            const char *weapon_icon, int is_headshot, int streak, double age_ms);
// HUD_FEED_* bits of hud_ui_add_killfeed_flags: the v10 feed row's extra icons (killInfo fs / pj / wb,
// :221227-221246) and "3" hideFeed (player.killedBy counts, no row)
enum { HUD_FEED_WALLBANG = 1, HUD_FEED_FISTS = 2, HUD_FEED_THROWN = 4, HUD_FEED_HIDDEN = 8 };
void hud_ui_add_killfeed_flags(Client*, const char *killer, int killer_is_you, const char *victim, int victim_is_you,
                               const char *weapon_icon, int is_headshot, int streak, int flags);
// One v10.0.7 kill-feed row (iìïìîîï, deob-10.0.7.js:228070-228127, its names :227507-227508): every field the
// row shows. killer NULL and !killer_is_you: a self kill (weapon + victim). suicide: the "<victim> committed ..."
// row (no killer was found, :227509). A name is "You" (#fff), else #9eeb56 for the local team's players (ally),
// else #eb5656, with " [clan]" in getClanCol's colour under the new scoreboard (leaderType 1).
typedef struct {
    const char *killer, *killer_clan;
    int killer_is_you, killer_ally;
    const char *victim, *victim_clan;
    int victim_is_you, victim_ally;
    const char *weapon_icon;  // weaponConfig.icon ("icon_2"); NULL / "" none
    int weapon_pad;           // weaponConfig.icnPad, INT_MIN: the icon's own (hud_ui.c's table)
    int melee;                // weaponConfig.melee: the killer's melee skin icon instead
    int melee_skin_id;        // store.skins[meleeIndex].id || 0 (textures/melee/icon_<id>, its margin)
    int headshot;
    int streak;               // info.stk, -1 none
    int package;              // info.pkg with stk 1 (official servers): img/streaks/package/<pkg>, -1 none
    int flags;                // HUD_FEED_*
    int suicide;
    double age_ms;            // into the row's life
} HudFeedKill;
void hud_ui_add_killfeed_kill(Client*, const HudFeedKill*);
// getClanCol(clan, fallback) (deob-10.0.7.js:104139): the staff clans' gold, else fallback
const char *hud_ui_clan_col(const char *clan, const char *fallback);
// The local player's team as v10 keeps it (deob-10.0.7.js:225784-225787, :227301): the team the join gave us,
// 1 while spectating with none; 0 outside team modes.
int hud_ui_local_team(const Client*);
void hud_ui_hit_elapsed(Client*, int kill, double elapsed_ms); // hud_ui_hit `elapsed_ms` ago

// Scenario overrides (NULL clears): the `state.hud` payload replaces the values the HUD
// samples from the game; `state.scoreboard` rows replace the local-player-only board.
void hud_ui_set_override(const cJSON *hud);
void hud_ui_set_override_scoreboard(const cJSON *rows);
// WP-E: NET_PACKET_LEADER_STATS (v7 "7" leaderStats columns, board order); NULL forgets it (new round).
void hud_ui_set_leader_stats(const NetLeaderStatsPacket *packet);
void hud_ui_set_clock(double now_s);             // HUD clock (hit marker, 20 Hz pacing); < 0 = GLFW clock
const char *hud_ui_override_timer(void);        // scenario hud.timerText (also #specTimer), NULL none
double hud_ui_now_ms(const Client*);            // the HUD clock in ms (hud_ui_set_clock or GLFW)
// World point -> #uiBase fraction (0..1, y down) through the scene camera; 0 outside the frustum.
int hud_ui_project(const Client*, float x, float y, float z, double *sx, double *sy);

// ---- menu_ui.c
void menu_set_region_label(const char *name);    // #menuRegionLabel text when connected; NULL = MENU_REGION_NAME
void menu_set_game_name(const char *name);       // #mapInfo (mode alias + "_" + map) + #infoHolder; NULL hides

// ---- ui_scenario.c (native engine builds only)
#if !defined(__EMSCRIPTEN__)
#define UI_SCENARIO_SUPPORTED 1
int  ui_scenario_begin(const char *scenario_path, const char *out_png); // parse + isolate storage; 0 on error
int  ui_scenario_active(void);
int  ui_scenario_client_chrome(void);            // state.clientChrome: Exit item + Client tab (ui_client_settings.c)
void ui_scenario_window_size(int *w, int *h);    // the scenario `size`
const char *ui_scenario_map_path(void);          // map JSON for state.mapName, NULL = default rotation
int  ui_scenario_run(Client*);                   // frames + state + PNG; process exit status
void ui_scenario_end(void);                      // remove the temporary storage dir
void ui_scenario_draw_background(void);          // after the frame's glClear, instead of the world
int  ui_scenario_draws_preview(void);            // state.preview: first-person weapon + class preview
int  ui_scenario_draws_nametags(void);           // state.nametags: the overlay nametags over the background
#endif
// END ui_scenario block

// ============================================================================ controls
// BEGIN ui_controls block (client/src/ui/ui_controls.c): Krunker's keybind table
// (CONTROLS.binds, DOM keyCodes; mouse 10000 + which, wheel 20000) persisted under its
// localStorage keys (cont_*), the Change Controls window (Krunker window 7) with its
// "Press any Key" capture, and the bound-key state main.c samples for the game.

// Bind ids = Krunker's changeCont/unbindCont ids.
enum {
    UI_CONTROL_FORWARD = 0, UI_CONTROL_BACKWARD = 1, UI_CONTROL_LEFT = 2, UI_CONTROL_RIGHT = 3,
    UI_CONTROL_JUMP = 4, UI_CONTROL_CROUCH = 5, UI_CONTROL_MELEE = 6, UI_CONTROL_SWAP = 7,
    UI_CONTROL_RELOAD = 8, UI_CONTROL_SPRAY = 9, UI_CONTROL_AIM = 10, UI_CONTROL_CHAT = 11,
    UI_CONTROL_VOICE = 12, UI_CONTROL_PRIMARY = 13, UI_CONTROL_INSPECT = 14, UI_CONTROL_PLAYER_LIST = 15,
    UI_CONTROL_INTERACT = 16, UI_CONTROL_DROP = 17, UI_CONTROL_STREAK0 = 18, /* 18..22 */
    UI_CONTROL_INTERACT_SEC = 23, UI_CONTROL_WEAPON_VIS = 24, UI_CONTROL_SHOOT = 25, UI_CONTROL_BOARD = 26,
    UI_CONTROL_TOGGLE0 = 27, /* 27..32 */ UI_CONTROL_EQUIP = 33, UI_CONTROL_PREMIUM0 = 34, /* 34..37 */
    // WP-C: v7.1.4 binds.reset / binds.resetLast (input[13]); KrunkNative ids, stored as cont_resetKey /
    // cont_resetLastKey like v7
    UI_CONTROL_RESET = 38, UI_CONTROL_RESET_LAST = 39,
    // KrunkNative addition: Reconnect (unbound by default, cont_reconnectKey; F5 until the Reload
    // Game bind took it), the console's `reconnect`
    UI_CONTROL_RECONNECT = 40,
    // KrunkNative addition: the Object Manager (F1, cont_objectManagerKey) toggles the spawn menu
    // (client/src/ui/object_manager_ui.c); the slot held F1's earlier Game Settings bind
    UI_CONTROL_OBJECT_MANAGER = 41,
    // KrunkNative additions: the Object Manager's Undo (U, cont_omUndoKey) and Remove at the
    // crosshair (Delete, cont_omRemoveKey), in game
    UI_CONTROL_OM_UNDO = 42, UI_CONTROL_OM_REMOVE = 43,
    // KrunkNative addition: the Physics Gun's rotate key (R, cont_omRotateKey; E before): held while
    // carrying, the mouse turns the object instead of the view (client/src/ui/om_build.c)
    UI_CONTROL_OM_ROTATE = 44,
    // KrunkNative additions: the Tool Gun's grid step down / up (PageDown / PageUp, cont_omSnapDownKey / cont_omSnapUpKey)
    UI_CONTROL_OM_SNAP_DOWN = 45, UI_CONTROL_OM_SNAP_UP = 46,
    // KrunkNative addition: Third Person (cont_thirdPersonKey, unbound by default) toggles the
    // over-the-shoulder camera like the console's thirdperson / firstperson (third_person.h)
    UI_CONTROL_THIRD_PERSON = 47,
    // KrunkNative addition: Reload Game (F5, cont_gameReloadKey): the full reload (game_reload.h),
    // the console's `reload`
    UI_CONTROL_GAME_RELOAD = 48,
    // KrunkNative addition: the Tool Gun's Properties key (I, cont_omPropsKey): the selection's fields
    UI_CONTROL_OM_PROPS = 49,
    // KrunkNative addition: the Physics Gun's snap key (E, cont_omPhysSnapKey), held with crouch (Shift):
    // the carry snaps to 45 degrees and the grid (client/src/ui/om_build.c)
    UI_CONTROL_OM_PHYS_SNAP = 50,
    UI_CONTROL_COUNT = 51
};

// Input-related settings ClientSettings does not carry (written by client_apply_setting).
typedef struct {
    float fps_fov;          // fpsFOV, degrees (first-person weapon camera)
    int scroll_dir;         // scrollDir: 1 normal, 0 reversed wheel weapon swap
    int show_weapon, show_weapon_sec, show_weapon_mel; // showWeapon* (first-person model)
    int shw_chat;           // shwChat: 0 all, 1 on focus, 2 off
    float master_volume, voice_volume, asset_volume; // sound, voiceVolume, assetVolume (stored)
    int slid_cont;          // slidCont ("Non FPS Sliding", default on): sent in ENT (ent[15]), applies on the next spawn
    int chall_mode;         // challMode ("Challenge Mode", default off): sent in ENT V8 (ent[7]), applies on the next spawn
    // General > Experimental (v10.js:203387..203426; CONTROLS v10.js:202299..202402): main.c mouse look
    int mouse_flick;        // mouseFlick ("Mouse Flick Fix" switch, off on desktop): CONTROLS.mouseSkipFix
    float flick_clamp;      // flickClamp (200): a mouse event's axis delta >= this repeats the last accepted one
    int raw_mouse;          // rawMouse (on, Box Office's default): web pointerrawupdate events; natively GLFW raw motion
    int aim_freeze_fix;     // aimFreezeFix (off): web only, alternate rAF / 16 ms timeout frames while shooting
} UiInputSettings;

void ui_controls_load(void);                     // binds + toggle sets + quick chat messages from storage
void ui_controls_reset(void);                    // resetSettings: drop cont_*, defaults
int  ui_controls_bind(int id);                   // DOM keyCode / 10000+which / 20000, -1 unbound
int  ui_controls_bind_alt(int id);               // the alternate key (v7 ControlBind.altVal), -1 unbound
int  ui_controls_v7_bind(const char *bind, int index, int alt); // CONTROLS.binds[bind][index].val / altVal (index -1: scalar)
int  ui_controls_dom_key(int glfw_key);          // GLFW key -> DOM keyCode, -1 unknown
const char *ui_controls_key_name(int code, char *buf, size_t n); // UTILS.getKeyName
int ui_controls_v7_val(const char *bind, int index); // CONTROLS.binds.<bind>[index].val (index -1: scalar), -1 none
char *ui_controls_window_html(void);             // windows[6].gen() (malloc'd)
void ui_controls_change(const char *bind, int alt, int index);    // changeCont(bind, alt, index)
void ui_controls_unbind(const char *bind, int alt, int index);    // unbindCont
void ui_controls_reset_bind(const char *bind, int alt, int index); // resetCont
void ui_controls_change_set(int index, const char *setting);      // changeContSet(0..5, setting)
void ui_controls_change_msg(int index, const char *text);         // changeContMsg(0..5, text)
void ui_controls_switch_tab(int tab, int force);                  // windows[6].switchTab
cJSON *ui_controls_export_json(void);            // CONTROLS.export() (caller frees; NULL = all default)
void ui_controls_import_json(const cJSON *controls); // settings.import's "controls" object
int  ui_controls_capturing(void);                // waiting for "Press any Key"
int  ui_controls_take_swallowed_key(void);       // web: the capture consumed the current keydown
int  ui_controls_take_game_key(void);            // web: the game owned the current key event (preventDefault it)
// GLFW events from main.c. Return 1 when consumed (main.c then does nothing else).
int  ui_controls_key_event(Client*, int key, int scancode, int action, int mods);
int  ui_controls_mouse_event(Client*, int button, int action, int in_game);
int  ui_controls_scroll_event(Client*, double dy, int in_game); // in game: 1 = the wheel is bound (no weapon swap)
int  ui_controls_bind_hold(Client*, const char *name, int down); // console '+name' / '-name': the control's key or button down / up
// Chat (#chatInput)
void ui_controls_chat_focus(int focused);        // focusChat(on)
// document.activeElement is an INPUT / TEXTAREA / SELECT / contenteditable (any page), or the
// chat / terminal input owns the keyboard: no hotkey may fire (mods.ts isEditableTarget).
int  ui_text_input_focused(void);
// ... an INPUT / TEXTAREA / contenteditable only (mods.ts's `input`): a focused SELECT keeps F1 / F4 / T
int  ui_text_field_focused(void);
int  ui_controls_chat_focused(void);
int  ui_controls_chat_enter(Client*);            // Enter seen by the page in #chatInput
void ui_controls_apply_chat_visibility(void);    // shwChat
// Game side
int  ui_controls_down(int id);                   // the bound key/button is held
int  ui_controls_scoreboard_held(void);          // sBoardKey held (Tab), not while typing
void ui_controls_fill_input(Client*, Input*, float mouse_dx, float mouse_dy);
// WP-C netRate: a frame that samples no input frame still turns the look (CONTROLS.updateMouseInp
// runs every frame); the keys and one-frame events wait for the next sampled frame.
void ui_controls_fill_look(Client*, Input*, float mouse_dx, float mouse_dy);
void ui_controls_end_frame(void);
void ui_controls_reset_keys(void);               // CONTROLS.resetKeys (menu opened / lock lost)
void ui_controls_release_focus(void);            // the game took the input back: blur #chatInput / a page text field
int  ui_controls_scroll_dir(void);               // scrollDirM: 1 / -1
float ui_controls_fps_fov(void);                 // fpsFOV in radians
int  ui_controls_weapon_visible(const Client*);  // showWeapon* for the weapon in hand
UiInputSettings *ui_controls_settings(void);
// Controller: CONTROLS.cntrlInput (the Controller settings) and the controls.js entry
// points the gamepad module (client/src/gamepad.c) calls.
typedef struct {
    float sens_x, sens_y;   // sensitivityXCntrl / sensitivityYCntrl x 5
    float aim_x, aim_y;     // aimSensitivityXCntrl / aimSensitivityYCntrl x 5 (with DNCv5: right mouse)
    float dead_zone_l, dead_zone_r, trigger_thres; // deadZoneL, deadZoneR, triggerThres
    int invert, vibration, grad_speed;              // invertYCntrl, vibration, gradSpeed
    float vibration_mlt;                            // vibrationMlt (v10): rumble strength x
} UiControllerInput;
UiControllerInput *ui_controls_cntrl_input(void);
int  ui_controls_enabled(const Client*);         // CONTROLS.enabled: the game owns the pointer
void ui_controls_controller_key(Client*, int id, int down); // Q(null, binds[id]) / U(null, binds[id])
void ui_controls_fake_mouse(Client*, int type, float dx, float dy); // fakeMouse(0 down / 1 up / 2 move, "cntrlInput")
void ui_controls_toggle(Client*, int on);        // CONTROLS.toggle
int  ui_controls_input_is_cntrl(void);           // inputType == "cntrlInput"
void ui_controls_look_frame_end(void);           // updateMouseInp's a4 = a5 = 0
void ui_controls_set_speed_limit(float limit);   // speedLmt (gradSpeed)
float ui_controls_speed_limit(void);
void ui_controls_touch_shoot(int on);            // #mobileUI shoot buttons: UCUz1 (ui_mobile.c)
// END ui_controls block

// BEGIN build_ui block (client/src/ui/build_ui.c): the held weapon's game-overlay canvas items
float build_ui_charge_progress(const Player *me); // interMProg: chargeTime / (chrgTime || throwCharge), 0 none
void build_ui_render(Client*);                    // per frame, after the HUD: the charge bar and the build wheel
int  build_ui_shown(void);                        // the last build_ui_render drew something (tests)
void build_ui_scenario(double prog, int over);    // --render-scenario state.charge: this charge bar (prog < 0: off)
int  build_ui_scenario_active(void);              // a scenario charge bar is set (main.c draws it in scenario mode)
void build_ui_fini(void);                         // its canvas (GL)
// END build_ui block

// BEGIN hud_objectives block (client/src/ui/hud_objectives.c): the objective modes' game-overlay
// canvas items (flag pings, the Hardpoint Capture / Next marker, CONTESTED, Domination zones and
// the capture bar)
void hud_objectives_render(Client*);              // per frame, after the HUD
int  hud_objectives_juggernauts(void);            // Juggernaut markers the last render drew (tests)
int  hud_objectives_shown(void);                  // the last hud_objectives_render drew something (tests)
void hud_objectives_fini(void);                   // its canvas (GL)
// END hud_objectives block

// BEGIN object_manager_ui block (client/src/ui/object_manager_ui.c): the KrunkNative Object Manager
// (F1 spawn menu, shared/include/object_manager.h). Not a Krunker window: KrunkNative's own windows
// take ids from KN_WINDOW_BASE, above every Krunker page's windows[] (v10 uses 53 customize and
// 54 title_selection; doc/v10/ui.md). Builds before the ruleset seam had it at 54.
#define KN_WINDOW_BASE 100
#define OBJECT_MANAGER_WINDOW (KN_WINDOW_BASE + 0)
// KN_WINDOW_BASE + 1: free (it was the Turf Wars window; Turf Wars is v10's popup now, turf_ui.c)
// KN_WINDOW_BASE + 2: SERVERS_WINDOW_CONNECT (backend_ui.h), the menu's Connect window
// KN_WINDOW_BASE + 3: free (it was the Host Game flow of KrunkNative; the Host Game window is v10's window 8, host_flow_ui.h)
// The Host Game practice: the embedded offline game plays catalogue map `catalog_index` in Krunker
// mode `mode` (-1 keeps it); the Games window's Play and the Host Game flow's Play offline (ui_handlers.c)
void host_catalog_map(int catalog_index, int mode);
#define ALT_MANAGER_WINDOW (KN_WINDOW_BASE + 4) // the saved accounts (alt_manager_ui.c), from the guest header's Account Manager
void object_manager_ui_toggle(Client*);          // the F1 bind: open (pointer freed) / close (pointer back)
int  object_manager_ui_escape(void);             // Escape on the window: 1 = back to the game
int  object_manager_ui_search_focused(void);     // its search box has the keyboard (F1 still toggles)
int  object_manager_ui_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // knOm*; -1 not ours
char *object_manager_window_gen(int id, const char **header); // NULL for other ids
int  object_manager_events_handle(Client*, int type, const void *payload, uint16_t length); // packets 251-253
void object_manager_ui_reset(void);              // a new server (INIT): its caps are unknown again
void object_manager_ui_rights_changed(void);     // the server pushed new rights (live sign-in): caps asked again
void object_manager_ui_tick(Client*);            // per frame: me->build_free from the caps (asks once with a Build Tool)
void object_manager_ui_pick_weapon(int weapon_id, int drop); // a Weapons-tab left (add / take out) or right (drop) click
void object_manager_ui_pick_tool(int tool);      // a Tools-pane pick: the Tool Gun's tool, the Tool Gun in hand
void object_manager_ui_key(Client*, int action); // the Undo / Remove binds in game: OM_ACTION_UNDO / OM_ACTION_REMOVE_AIM
void object_manager_ui_chat_sent(const char *text); // a chat / console line went out: `/give <weapon>` equips it once given
void ui_controls_select_slot(int slot);          // ui_controls.c: equip loadout slot `slot` with the next input frame
int  object_manager_ui_tool(void);               // the Tool Gun's tool (ObjectManagerTool) picked in the Tools pane
void object_manager_ui_pick_physgun(void);       // the Tools pane's Physics Gun tile: in hand (added first when not carried)
int  object_manager_ui_caps(void);
int  ui_controls_take_slot(void);                // ui_controls.c: the pending slot pick (Input.select_slot) for a frame the controls do not fill               // OM_CAP_* of this server's last answer, 0 none yet
void object_manager_ui_snap_changed(void);       // the grid step changed (keys, console): the pane's field and a status line
// KrunkNative Physics Gun and btools (client/src/ui/om_build.c)
#define OB_SNAPS 4                               // the old grid steps (1 / 2 / 5 / 10 units): kn_omSnap's index
#define OB_SNAP_MIN 0.1f                         // the btools' grid step: any value in OB_SNAP_MIN..OB_SNAP_MAX, or 0 (off)
#define OB_SNAP_MAX 100.0f
void om_build_input(Client*, Input*, float prev_pitch, float prev_yaw, int sampled); // main.c: per frame, the pointer locked
void om_build_render(Client*);                   // main.c: after the world (the beam, the box, the handles)
void om_build_fini(void);
float om_build_snap(void);                       // the grid step (units), 0 off (kn_omSnapStep)
float om_build_set_snap(float step);             // clamped to OB_SNAP_MIN..OB_SNAP_MAX (<= 0: off); the step set
float om_build_step_snap(int dir);               // the snap keys: the next common step up (1) / down (-1)
void om_build_snap_text(char *out, size_t size); // "5", "0.25", "off"
int  om_build_frozen(void);                       // the Physics Gun's carried object is frozen (right click): it stays on release
int  om_build_grabbing(void);
void om_build_probe(int out[6], float shown[3], float sent[3], float target[3]); // the input script's `pg` probe (om_build.c)
void om_build_refused(int status);               // a refused edit: the grab / drag ends
void om_build_stop(void);                   // the local player died: the grab, drag and selection end, nothing sent
void om_build_reset(void);                       // a new map / connection
void om_build_duplicate_shot(Client*, const Player*); // a Duplicator shot goes out: its source (the crosshair's object)
void om_build_duplicate_result(int limit);       // the answer to a Duplicator shot (OK): COPIED arms the ghost, PASTED clears it
void om_build_duplicate_reset(void);             // a new round / connection: the copy is gone (the ghost too)
int  om_build_handle_look(Client*, int index, float *pitch, float *yaw); // input scripts: the look onto a handle
int  om_build_props_key(Client*);                // the Properties key: the selection's (or the crosshair's) fields; 1 opened
int  om_build_selection(void);                   // the btools selection's uid, -1 none
void object_manager_ui_open_props(Client*, int uid); // the window's Properties panel on object `uid` (opened over the game)
int  object_manager_ui_props_uid(void);          // the object the Properties panel shows, -1 none
void object_manager_ui_pick_entry(int tab, int item); // an Objects / Entities / NPCs tile click without the window
// END object_manager_ui block

// BEGIN v10_news block (client/src/ui/v10_news.c): Krunker v10.0.2's What's New (windows[34]
// Changelog over Krunker's official versions.txt, the menu's #updateAd), Guide (openGuide)
// and Community & Events (openCommunityMenu, the brain's /creators/events and /social/news).
char *v10_news_changelog_gen(void);              // windows[34].gen() (showWindow(35))
void v10_news_toggle_log(HtmlElem obj);          // windows[34].toggleLog
const char *v10_news_version(void);              // config.gameVersion: the changelog's newest update
void v10_news_open_guide(const char *section);   // window.openGuide(section); NULL = "how-to-play"
void v10_news_open_community(void);              // window.openCommunityMenu()
void v10_news_setup(void);                       // the page is up: the v10 menu items' actions
void v10_news_tick(void);                        // per frame: the What's New item
int  v10_news_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // -1 not ours
void v10_news_scenario(const cJSON *community);  // --render-scenario state.community
void v10_news_guide_video_scenario(int loaded);   // --render-scenario state.guideVideo (false: never loaded)
// END v10_news block

// BEGIN ui_loadout block (client/src/ui/ui_loadout.c): Change Loadout + item pickers,
// K.P.D popup (Krunker v3.1.1 guest state).
char *ui_loadout_generate(int id, const char **header); // windows 3/9/15/16/17/20/26/31/32/34/35/38/39; NULL other ids
char *ui_loadout_gen(void);                      // windows[2].gen()
void ui_loadout_select(const char *fn, int value); // selectHat/Back/Waist/Melee/Dye/Face/Attachment/Reticle/Spray
void ui_loadout_select_skin_color(int index);   // selectSkinColor
void ui_loadout_select_stat(int index);         // selectStat
void ui_loadout_skin_selector(int weapon, int secondary); // skinSelector
void ui_loadout_select_skin(int index, int weapon); // selectSkin
void ui_loadout_select_skin_copy(int index, int weapon, int copy_id); // selectSkin(index, weapon, noShow, id): "<id>#<index>" for a copy
const cJSON *ui_loadout_skin_json(int index);        // the store item's JSON (skins.json), NULL when unknown
const char *ui_loadout_tag_color(const char *tag);  // store.tags: a limT badge's colour (#41c300 when untagged)
const char *ui_loadout_tag_name(int i);             // store.tags' i-th name, NULL past the last
int ui_loadout_wears(int index);                     // a cosmetic slot or a weapon's saved skin is this store index
void ui_loadout_owned_changed(void);                 // the owned list changed: the open skin / item choosers list it again
void ui_loadout_action(int action);              // windows[2].action
void ui_loadout_tick(void);                      // the open picker's virtual card grid follows the scroll (ui_vgrid.h)
int  ui_loadout_secondary(int class_index);     // selected secondary weapon id (secondaryInd, default 2), -1 = class has none
int  ui_loadout_streak(int slot);                // streakIndex1..3 (data/streaks.js index for slot 0..2), -1 none
int  ui_loadout_skin_color(void);                // selected skin colour as 0xRRGGBB, -1 = class colour
void ui_loadout_select_skin_color_hex(const char *hex); // selectSkinColor("#rrggbb") from the premium picker
int  ui_loadout_hex_color_ok(const char *s);     // v10's /^#([0-9A-F]{3}){1,2}$/i
void ui_loadout_fav_reload(void);                // krk_favList was replaced (customize import): read it again
int  ui_loadout_saved_hex(const char *key, char out[8]); // a hex string saved under key: 0xRRGGBB (out "#.."), -1 none
// What a player of `class_index` wears, from the Change Loadout picks: the one source of the ENT
// (main.c, for_ent 1) and the menu's class preview (class_preview.c, for_ent 0), so the preview
// shows what the first-person viewmodel and the other players will. The two differ only where
// v7.1.4 does: the ENT resolves Random (-2) to an owned item (getRandomOwnedSkin), the preview shows
// none for it (updateClassPreview's `== -2 ? -1`). Store items show only with an inventory (signed
// in, or offline: every skin), like the Loadout / Customize tabs draw them (a guest's saved picks
// are stripped by the server anyway). cosmetics are routed (cosmetics_route); attach_index is v7's
// `forceAttach ? 0 : attachIndex` (cosmetics_attach_index).
typedef struct LoadoutLook {
    PlayerCosmetics cosmetics;     // skin colour + hat / body / waist / face / dye
    PlayerCosmeticsV7 cosmetics_v7; // head / back / shoe / pet / wrist / charms / card (badge: the server's)
    PlayerSkins skins;             // primary / secondary weapon skins, melee
    PlayerSkinPaints skin_paints;  // the paint of each of those (the copy each slot names: ui_loadout_skin_paints)
    int secondary_index;           // setClass's selectedSecondaryIndex (ui_loadout_secondary)
    int attach_index;              // the sight: 0 Reflex, 1 Acog, -1 none
    // v10.0.7 "<copyId>#<index>" slots (deob-10.0.7.js:24381-24383): each slot's store index (as routed above) and the owned
    // copy it names, 0 = a plain index (NET_EXT_KN_SKIN_COPY_IDS, sent before the ENT)
    NetSkinCopyIdsPacket copies;
} LoadoutLook;
void ui_loadout_look(int class_index, int for_ent, LoadoutLook *out);
// The paint the account's copy of store index `index` wears: the copy a loadout slot names ("<copyId>#<index>", v10.0.7's
// class preview, deob-10.0.7.js:217902-217926), else v10.0.3's plain-index rule (deob-10.0.3.js:252090-252095: the first
// owned copy of that index with a paint). 1 and *out when painted, else 0 and WORN_SKIN_PAINT_NONE. The local player's and
// the preview's model read it (the official reads its own $account.skins).
int ui_loadout_skin_paint(int index, WornSkinPaint *out);
// ... of each weapon slot: the copy `copies` names for it (NULL: the saved loadout's, ui_loadout_worn_copy)
void ui_loadout_skin_paints(const PlayerSkins *skins, const NetSkinCopyIdsPacket *copies, PlayerSkinPaints *out);
// The copy id a loadout slot names for store index `index` (a weapon's saved skin, a cosmetic, a charm: "<copyId>#<index>"),
// 0 when every slot wearing it holds the plain index (or none wears it).
int ui_loadout_worn_copy(int index);
// The metadata m of the account's copy of `index` that the loadout wears: the copy `copy_id` names (copy_id > 0; v10.0.7
// finds it by id, deob-10.0.7.js:217906-217908), else the first copy of that index with an m that has `key` (the plain-index
// rule; key NULL: any m). A parsed copy: the caller cJSON_Deletes it. NULL none.
cJSON *ui_loadout_copy_meta(int index, int copy_id, const char *key);
// A copy's wear (m.wear, 0..1: the model's wearMap level, deob-10.0.7.js:173646-173651), its seed (iiiíìiî: m.seed, else a
// hash of its id, deob-10.0.7.js:24346-24352; 0 none) and its style (m.style, 0 none), for the local player and the preview:
// copy `copy_id` of store index `index` (a slot's "<copyId>#<index>"), else (0, or gone) the first copy of the index with one
// (the plain-index rule the server applies too). Wear -1 none.
double ui_loadout_copy_wear(int index, int copy_id);
int ui_loadout_copy_seed(int index, int copy_id);
int ui_loadout_copy_style(int index, int copy_id);
// The copy's name tag (m.name, deob-10.0.7.js:176440): only the copy `copy_id` names (a slot's "<copyId>#<index>").
// A plain index has no m on the slot, so none. 1 and the name in `out` when that copy has one, else 0 and out empty.
int ui_loadout_copy_name(int index, int copy_id, char *out, size_t n);
// createTip's data-* on a copy card (deob-10.0.7.js:221824): data-nametag, data-wear (the tier) and
// data-wear-float, data-serial, data-paint, data-paint-shader, and data-seed (iiiíìiî of the copy).
// meta is the entry's m, an object or a JSON string. copy_id 0 is a stack (no seed).
void ui_loadout_tooltip_attrs(StrBuf *sb, const cJSON *meta, int64_t copy_id);
// The copy ids of the last look built for an ENT (ui_loadout_look(.., for_ent=1, ..)): the local player's model reads its
// copies from it while in a game, as the server does (NET_EXT_KN_SKIN_COPY_IDS).
const NetSkinCopyIdsPacket *ui_loadout_ent_copies(void);
// iîìiiïî(wear) (deob-10.0.7.js:24599-24609, the tiers at :16478-16494): the wear tier's i18n key ("wear_flawless" below 0.1,
// "wear_tested" below 0.3, "wear_trashed" below 0.6, else "wear_wrecked") and iìiïííí's colour (:24610-24617).
const char *ui_loadout_wear_tier_key(double wear);
const char *ui_loadout_wear_tier_color(double wear);
// A saved slot value: "<copyId>#<index>" (*copy_id = the id) or a plain index (*copy_id = 0); iïiíiïí, deob-10.0.7.js:24362-24380.
// Returns the store index (parseInt: an unreadable value is `fallback`).
int ui_loadout_parse_slot(const char *value, int fallback, int *copy_id);
// The item view's viewer URL tail for the owned copy: "&wear=w" (deob-10.0.6.js:221934) then its paint ("&paint=rrggbb" /
// "&paintShader=n", v10 deob:123160-123173), "" none.
void ui_loadout_paint_query(int index, char *out, size_t n);
// The class's level req for this client (ui_loadout.c): 1 open, 0 locked. Only an official krunker.io game
// (Game.is_official) locks by level; the Change Loadout cards and the join's class (client_enter_game) use it.
int  ui_loadout_class_open(const Client *client, int class_index);
// The store skin the Loadout tab and the menu class box show on `weapon` (skinsLoadout[weapon] with an
// inventory), -1 for none / Random.
int  ui_loadout_weapon_skin_shown(int weapon);
int  ui_loadout_spray(void);                    // ENT ent[1]: the selected spray as a v7 store index, Random resolved, unowned -> 2482
int  ui_loadout_spray_wheel(int *out, int max); // WP-E: the spray wheel's store indices (owned sprays, then the equipped one)
void ui_loadout_class_bubble(int index);         // selectClass speech line
void ui_loadout_switch_tab(int tab);             // windows[2].switchTab(tab, true): Class / Loadout / Customize / Other
void ui_loadout_select_tab(int tab);             // the same from selectClass: re-renders only an open window 3
void ui_loadout_show_police_pop(void);           // shoPolicePop
void ui_loadout_switch_kpd_tab(int tab);         // switchKPDTab(i): an officer's tab, showPolicePop() again
int  ui_loadout_kpd_tab(void);                   // the officer's tab on show (_71731: 0 Active Calls .. 4 Reviewers)
void ui_loadout_kpd_demo_query(int *off, const char **q);   // the Demos tab's page offset and search (_71738, _71739)
void ui_loadout_kpd_demo_search(int clear);      // kpdDemoSearch(clear): the search box, page 1 again
void ui_loadout_kpd_demo_page(int delta);        // kpdDemoPage(delta): 30 suspects back or on
void ui_loadout_response_popup(const char *text); // v10 _69540(null, text): the error response popup
void ui_loadout_hide_police_pop(void);           // hidePolicePop
void ui_loadout_clear_pops(void);                // clearPops
void ui_loadout_reset_pops(void);                // resetPops (the popup holder stays up)
int social_estimate_value(int skin);             // prices.estimateValue: kn_brain's sale prices, else data/prices.js (0 unknown)
void social_set_estimates(const cJSON *rows); // v10 getPrices -> _36377: the server's [{ski, est}] (v10_market.c)
// the hub's pfpUploaded: account id's picture changed at ms (epoch), so its p<id>/profile.png ?v= passes the hour (avatar_ui.c)
void social_pfp_uploaded(int id, double ms);
// v10's player picture URL, <userAssetsHost>/p<id>/profile.png?v=<the hour> (iíìííìì, deob-10.0.7.js:24307-24312)
void social_pfp_url(char *out, size_t n, double id);
int  ui_police_active(void);                     // Officer Buddy is in the class preview
const char *ui_police_class_name(void);          // his classN: "Deputy" / "Marshal" for an officer, else "Officer"
int  ui_police_officer(void);                    // v10 isMod || isDeputy of the K.P.D's account (an official game: its krunker.io one)
void menu_idle_reset(void);                      // menu_ui.c: CONTROLS.idleTimer = 0 (any key, window, menu toggle)
void ui_games_switch_tab(int tab);               // ui_windows.c: windows[9].switchTab (Custom Games tabs)
// ui_dialog.c: window.confirm/prompt/alert (web: the browser's; native: the page's
// #confPop popup) and external links (web: window.open; native: system browser, http(s) only).
#define UI_SETTINGS_IMPORT_MAX 32768
typedef void (*UiDialogFn)(int accepted, const char *text, void *user);
void ui_confirm(const char *text, UiDialogFn fn, void *user);
void ui_confirm_labeled(const char *text, const char *yes, const char *no, UiDialogFn fn, void *user); // own button labels
void ui_prompt(const char *text, UiDialogFn fn, void *user);
void ui_alert(const char *text);
void ui_loading_popup(const char *text);        // v10's waiting popup (genericPopup, "loadingPop": the ring over the text), closed by ui_loadout_clear_pops
void ui_error_popup(const char *text);          // v10's error popup (responsePop, red clear icon): a failure the player stays in a game past (join_errors.h)
void servers_ui_seek_failed(const char *text);   // a failed join / lobby search: the error popup in a game, else the Lost Connection screen
void ui_dialog_answer(int accepted);             // knDialog(1|0)
void ui_dialog_cancel(void);                     // clearPops / #popupBack
int  ui_dialog_prompt_focused(HtmlElem el);      // el is the open prompt's text field
int  ui_resolve_external_url(const char *url, char *out, size_t n); // 0 = not http(s)
void ui_open_external(const char *url);          // openURL / openTab / window.open
void ui_open_browser(const char *url);           // the system browser only (no in-client page routing)
// ui_settings.c: settings window header actions
void ui_settings_reset_confirm(void);            // resetSettings(): confirm, Default preset, binds, re-render
void ui_settings_select_preset(int index);       // selectSettingPre(index)
void ui_settings_import_prompt(void);            // importSettings(): prompt + settings.import
int  ui_settings_import_text(const char *text);  // settings.import(text): 1 on success
// A mod's scripts/settings.txt: setSetting(key, value, true, true, true) per "key,value" line (deob-10.0.7.js:225634-
// 225651): the value takes effect without being saved; url / text / dev / kpd / admin / premium / verified / noMod
// settings are left alone. Returns how many lines applied.
int  ui_settings_mod_text(const char *text);
// the pieces of windows[2] the v10 page's Change Loadout shell reuses (v10_customize.c)
void ui_loadout_tab_html(StrBuf *out, int tab);  // a tab's body: 0 class cards, 1 loadout, 2 Customize slots, 3 v7 Other
int  ui_loadout_tab(void);                       // windows[2].tabIndex
void ui_loadout_set_tab(int tab);                // windows[2].tabIndex = tab (no re-render)
int  ui_loadout_saved(const char *key);          // a selected* value by its localStorage key (hairCol, pcStatIndex, ...)
void ui_loadout_logout(void);                   // logoutAcc: the loadout keys leave storage, the selections reset
int  ui_loadout_skin_color_count(void);          // config.skinColors
const char *ui_loadout_skin_color_hex(int i);    // its col.toString(16)
int  ui_loadout_pc_stat_count(void);             // config.playerCardStats
const char *ui_loadout_pc_stat_name(int i);
void ui_loadout_refresh_preview(void);           // updateClassPreview (dJ)
// END ui_loadout block

// BEGIN v10_customize block (client/src/ui/v10_customize.c): the Krunker v10.0.2 page's Change
// Loadout shell (windows[2] with the Class / Loadout / Customize toolbar and the live preview
// column, windows[52] Customize, windows[53] Title, the picker windows wrapped in the shell)
char *v10_customize_window_gen(int id);          // NULL: not a v10 shell window (the generic path renders it)
int   v10_customize_window_alias(int id);        // showWindow(53) is window 3 on the Customize tab
void  v10_customize_before_render(void);         // #classPreviewCanvas back home before #menuWindow is rewritten
void  v10_customize_window_post(int id);         // toggleWindowCharPreview(#charPreviewSlot)
int   v10_customize_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // -1 not ours
int   v10_customize_title(void);                 // titleIndex (ENT[35]); -1 none
void  v10_customize_frame(const cJSON *frame);   // brain "ttl" (the account's titles)
const cJSON *v10_customize_titles(void);         // GET /titles' rows (assets/titles.json), NULL unreadable
void  v10_customize_title_style(StrBuf *out, const cJSON *title); // the title tag's style ("color:...;")
const cJSON *v10_customize_title_get(int id);    // the title row of `id` (_34399 getTitle), NULL unknown / -1
void  v10_customize_title_granted(int id);       // a purchase brought title `id`: into acc.titles (once), windows redrawn
void  v10_customize_tick(void);                  // per frame (ui_loadout_tick): the preview column's drag
// v10_daily_spin.c: the sidebar's Daily Spin (#dailySpinDiv; kn_brain "dsp" progress / "dsl" claim)
void  v10_daily_spin_frame(const char *label, const cJSON *frame);
void  v10_daily_spin_tick(void);                 // per frame: the item follows the account and the day
int   v10_daily_spin_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, int argc); // -1 not ours
// END v10_customize block

// BEGIN ui_bhop block (client/src/ui/ui_bhop.c, bhop_toast.c): the v3.1.1 offline build's
// client mod (Krunker_v3.1.1/mod/mods.ts bhop + notify.ts), ported 1:1. The "Developer
// Tools" bind rows and the mods.ts keydown matching live in ui_mods.c (console agent).
enum {
    UI_BHOP_DISABLED = 0, UI_BHOP_SLIDEHOP = 1, UI_BHOP_HOLD_JUMP_CROUCH = 2,
    UI_BHOP_ALWAYS_JUMP = 3, UI_BHOP_HOLD_JUMP = 5 // mods.ts BhopMode (4 = legacy HOLD_JUMP_CROUCH)
};
int  ui_bhop_mode(void);                         // window.bhopMode (BhopMode value): knSettings "bhopMode", Disabled when unset
void ui_bhop_set_mode(int mode);                 // setSetting("bhopMode", mode): stored; the Settings row follows (ui_bhop_tick); no toast
void ui_bhop_tick(void);                         // per frame (ui_mods_tick): the legacy "bhop" key migration, the Settings Bhop Mode row
const char *ui_bhop_mode_name(int mode);         // BHOP_MODE_NAMES ("Disabled", "Slidehop (while moving)", ...)
void ui_bhop_toggle(void);                       // toggleBhopMode: next in BHOP_MODE_ORDER, store, bhop toast
void ui_bhop_announce(char *text, size_t size);  // "Bhop - <current mode>" into text, and the bhop toast (toggle, /bhop)
const char *ui_bhop_bind(void);                  // window.bhopModeKey: KeyboardEvent.code ("KeyB"), "" = unbound
void ui_bhop_set_bind(const char *code);         // setBhopModeBind: stores krk_bhop_mode_bind
void ui_bhop_fill_input(Client*, Input*);        // patchInputs on this input frame (ui_controls_fill_input tail)
int ui_notify_issued(void);                     // toasts issued so far (the input script's `toast` probe)
void ui_notify(const char *html);                // a system message: the generic toast (ui_notify.c, knNotify); never the centre or the bhop toast
void ui_notify_tick(double now_ms);              // hud_ui.c per frame: the generic toast + v10_notify_tick
// client/src/ui/ui_mod_keys.c: the rest of mods.ts' keys. ui_mods.c calls the keydown
// switch after its bind matching (`input` = a text field has focus); 0 = not consumed.
int  ui_mod_keys_keydown(Client*, int glfw_key, int input); // F1 clearLog, F4 "/", F5 reload, F6 editor, T Ctrl TP
int  ui_mod_keys_ctrl_tp_mouse(Client*, int glfw_button, int action); // Ctrl TP canvas mouse wrapper; 1 = taken
void ui_mod_keys_reload(void); // F5 (game_reload.c): Ctrl TP read again from storage
// END ui_bhop block

// BEGIN hud_popups block (client/src/ui/hud_popups.c): the game-overlay canvas text popups
// of v3.1.1 (overlay animateText / animateDiv): score "+N", "Checkpoint!", medal banner.
// v7.1.4 mode HUD (hud_v7modes.c): #roundsDisplay, #krTagHolder, #bhHolder, #speedRunHolder
void hud_v7modes_on_init(void);                                // INIT: initGame's resets
void hud_v7modes_tick(Client*, int on, int layout_epoch);     // per frame (client_hud_html_tick)
void hud_v7modes_format_time(double ms, int with_ms, char *out, size_t size); // UTILS.getTime(t, ms, h, 1000, d, 2)
void hud_popups_score(int delta);                // gf(): "5" score popup (bN accumulates while up)
void hud_popups_checkpoint(void);                // gg(): "chp" Checkpoint! (showMedals)
void hud_popups_medals(const NetMedalPacket *medals, int count); // gm(): "6" / "am" medal queue
void hud_popups_medal_scored(const char *text, const char *score, int sound, int count); // "am" with its score as given ("12 KR")
void hud_popups_assist(void);                    // gl(): "10" Assist medal
void hud_popups_medal_text(const char *text);    // gm([text, null]): a trigger's Broadcast / Send Popup
void hud_popups_text_popup(const char *title, const char *sub, int silent, int sub_size); // textPopup: infoText / infoSub (+ pop_3)
void hud_popups_countdown(int n);               // gmsg countdown: cntd_<n> + timerText's big n
void hud_popups_on_spawn(void);                  // "start": medal queue cleared, overlay.reset()
void hud_popups_on_init(void);                   // "init": bN = 0
void hud_popups_page_reset(void);                // fresh page: elements gone
void hud_popups_tick(double now_ms, int visible); // per frame: draw + age every popup
void hud_popups_set_comp(int comp);              // Game.isComp: io_addMedal shows nothing
// map-logic WP-H zombies HUD (hud_zombies.c): #powerUpHolder timers, the finiteAmmo reserve in
// #ammoMax / #reloadMsg, #roundMessage. Every frame after client_hud_html_tick().
void hud_zombies_tick(Client*);
// END hud_popups block
void hud_ui_nuke_flash(void); // io_nukeUpdate(1): the white #imgFlash, fading out over 500 ms
void hud_ui_nuke_flash_step(float delta); // the game loop's fade (gameTimeDiff, seconds here)
void hud_ui_kill_streak(Client*, int uid, int streak); // killStreakMessage ("kst"): "<who> on a N Kill Streak" chat line
// KrunkScript game.ui hideDefault() (v7): hides #gameUIHider and #fullMenHider (0 = shows them
// again). #customGUIHolder follows #inGameUI's visibility and its children are the script's.
void hud_ui_hide_default(int hidden);
void hud_ui_toggle_whole_ui(int on);             // UI.toggleWholeUI: forceHidden on #fullMenHider/#customGUIHolder/#gameUIHider
int  hud_ui_chat_channel(void);                  // #chatSwitch channel (v7 vLN02023): 0 global, 1 team
