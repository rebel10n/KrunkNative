/* Minimal typed no-op stubs for modules excluded in KN_SDK_EMBED builds. */
#ifdef KN_SDK_EMBED

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <client.h>
#include <store_spins.h>
#include <app_mode.h>
#include <backend_ui.h>
#include <community_maps.h>
#include <console.h>
#include <creation_vote.h>
#include <end_cells.h>
#include <hud_endscreen_v10.h>
#include <hud_map.h>
#include <hud_modes.h>
#include <hud_replay.h>
#include <hud_social.h>
#include <kio_checkout.h>
#include <kn_captcha_game.h>
#include <kn_webview.h>
#include <krunker_captcha.h>
#include <krunker_net.h>
#include <live_events_client.h>
#include <lobby_ui.h>
#include <om_interp.h>
#include <remote_images.h>
#include <spectate.h>
#include <stalker_client.h>
#include <streamer.h>
#include <strike_ftue.h>
#include <strike_ui.h>
#include <style_picker.h>
#include <ui_interact.h>
#include <ui_logic.h>
#include <ui_mobile.h>
#include <v10_menu.h>
#include <v10_notify.h>
#include <v10_party.h>
#include <video_ad.h>
#include <viewer_embed.h>
#include "../../client/src/viewer/viewer_store.h"

/* Behavior-preserving core stubs */

static MenuUi g_embed_menu_ui;

MenuUi *menu_ui(void) {
    return &g_embed_menu_ui;
}

void client_menu_bind(Client *client) {
    if (client) {
        client->menu_class_index = 0;
        client->menu_lock_grace_until = 0.0;
        client->menu_connect_sent = -1;
        client->menu_connect_error[0] = 0;
        client->menu_connect_error_time = 0.0;
        client->menu_play_pending = 0;
        if (!client->menu_name[0]) strcpy(client->menu_name, "Guest");
    }
    memset(&g_embed_menu_ui, 0, sizeof(g_embed_menu_ui));
    g_embed_menu_ui.client = client;
    g_embed_menu_ui.selected_map = -1;
    g_embed_menu_ui.settings.sensitivity_x = 1.0f;
    g_embed_menu_ui.settings.sensitivity_y = 1.0f;
    g_embed_menu_ui.settings.aim_sensitivity_x = 1.0f;
    g_embed_menu_ui.settings.aim_sensitivity_y = 1.0f;
    g_embed_menu_ui.settings.fov = 90.0f;
    g_embed_menu_ui.settings.ads_fov_mlt = 1.0f;
    g_embed_menu_ui.settings.scale_ui = 0.7f;
    g_embed_menu_ui.settings.ui_scaling = 1;
    g_embed_menu_ui.settings.resolution_pct = 100;
    g_embed_menu_ui.settings.speed_scale = 1.0f;
    g_embed_menu_ui.settings.dmg_scale = 1.0f;
    g_embed_menu_ui.settings.ambient_volume = 1.0f;
    g_embed_menu_ui.settings.guns_volume = 1.0f;
    g_embed_menu_ui.settings.player_volume = 1.0f;
    g_embed_menu_ui.settings.ui_volume = 1.0f;
}

int client_pointer_look_allowed(const Client *client) {
    return client != NULL;
}

double hud_ui_now_ms(const Client *client) {
    (void) client;
    return glfwGetTime() * 1000.0;
}

void menu_scale_base(void) {}

void ui_mobile_look_sens(int aiming, float *sx, float *sy, int *invert) {
    (void) aiming;
    if (sx) *sx = 1.0f;
    if (sy) *sy = 1.0f;
    if (invert) *invert = 0;
}

char *strike_ui_page_dir(const char *base_dir) {
    const char *src = base_dir ? base_dir : "";
    const size_t n = strlen(src) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, src, n);
    return copy;
}

const char *streamer_name(const char *name, char *buf, size_t buf_n) {
    (void) buf;
    (void) buf_n;
    return name ? name : "";
}

static LiveEvents g_embed_live_events;
const LiveEvents *client_live_events(void) { return &g_embed_live_events; }

static StoreSpins g_embed_store_spins;
const StoreSpins *store_ui_spins(void) { return &g_embed_store_spins; }

int fbx_to_glb(const char *path, unsigned char **out, size_t *out_size) {
    (void) path;
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    return 0;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
const char *kn_embed_shader_lookup(const char *path, size_t *out_len) {
    (void) path;
    if (out_len) *out_len = 0;
    return NULL;
}

const ViewerRarity g_viewer_rarities[1] = {{0}};
const int g_viewer_rarity_count = 0;
const int g_viewer_type_count = 0;
const char *const g_viewer_types[1] = {NULL};

/* Typed no-op stubs for excluded modules */

const AppPage *editor_app_page(void) { return NULL; }
int editor_bus_parse_arg(int argc, char **argv, int *i) { return 0; }
void editor_cli_add_file(const char *path) {}
void editor_usage(FILE *out) {}
const AppPage *social_app_page(void) { return NULL; }
const AppPage *viewer_app_page(void) { return NULL; }
int account_add_skin(int skin_index) { return 0; }
const char *account_session_token(void) { return NULL; }
void account_set_funds(double funds) {}
int account_skin_seed(int skin) { return 0; }
long account_skin_stat(int skin, const char *stat) { return 0; }
double account_skin_wear(int skin) { return 0.0; }
const AccountInfo *active_account(void) { return NULL; }
void ranked_ui_left_match(void) {}
void ranked_ui_on_init(Client *client) {}
int servers_ui_brain_mode(void) { return 0; }
void servers_ui_hold_startup_seek(int hold) {}
void servers_ui_redirect(const char *game_id, const char *host, int port, const char *reason) {}
void servers_ui_reload_resume(const char *game_id) {}
void servers_ui_skip_startup_seek(void) {}
void store_skin_preview(int skin_index, char *out, size_t n) {}
void v10_rewards_guest_earned_push(void) {}
int client_pointer_click(Client* _p0) { return 0; }
void client_pointer_end_free(Client* _p0) {}
void client_pointer_update(Client* _p0) {}
void client_set_menu_open(Client* _p0, int _p1) {}
void overlay_render(Client* _p0, float _p1) {}
void community_fetch(const char *name, CommunityFetchFn done, void *user) {}
int community_slot_of(const cJSON ***maps, size_t *count, const cJSON *json) { return 0; }
int ui_console_chat_command(Client* _p0, const char *text) { return 0; }
void ui_console_exec(const char *line) {}
void ui_console_input_probe(char *out, size_t n) {}
int ui_console_is_open(void) { return 0; }
int ui_console_key_event(Client* _p0, int key, int scancode, int action, int mods) { return 0; }
int ui_console_mouse(int action, double x, double y, int css) { return 0; }
void ui_console_on_chat(const char *name, const char *text, int kind) {}
void ui_console_on_cheat(int flag, int on) {}
void ui_console_on_server_line(const char *text) {}
void ui_console_printf(const char *color, const char *fmt, ...) {}
void ui_console_probe(char *out, size_t n) {}
int ui_console_shown(void) { return 0; }
int ui_console_wheel(int up) { return 0; }
void ui_console_wheel_end_frame(void) {}
void creation_vote_set_map(int map_id, const char *name, const char *creator) {}
int end_cells_add_row(const NetEndRowPacket *row) { return 0; }
void end_cells_set_stats(const NetEndStatsPacket *stats) {}
int hud_endscreen_v10_offer_item(int skin, const char *icon) { return 0; }
void hud_endscreen_v10_ranked(int mmr_change, int rank, int rp_change) {}
void hud_death_marker_add(vec3 position, int is_you) {}
void hud_map_on_init(Client* _p0) {}
void hud_minimap_on_shot(Client* _p0, int uid) {}
void hud_minimap_spectator_toggle(void) {}
void hud_ping_marker_add(const char *key, vec3 position) {}
int hud_ping_markers_shown(void) { return 0; }
void hud_modes_end_row(const NetOfficialEndRowPacket* _p0) {}
int hud_modes_flag(int index, vec3 *position, int *team, int *carrier_uid) { return 0; }
int hud_modes_flag_count(void) { return 0; }
const char *hud_modes_flag_info(int team) { return NULL; }
const char *hud_modes_game_message(void) { return NULL; }
int hud_modes_handle_event(Client* _p0, int type, const void *payload, uint16_t length) { return 0; }
void hud_modes_reset(Client* _p0) {}
int hud_modes_spawnable(int index, vec3 *position, int *team) { return 0; }
int hud_modes_spawnable_type(int index, int *data_c) { return 0; }
void hud_modes_tick(Client* _p0) {}
int hud_replay_hitboxes(void) { return 0; }
int social_chat_muted(int account_id) { return 0; }
int social_mark_position(Client* _p0) { return 0; }
void social_on_chat_v7(Client* _p0, const NetChatV7Packet* _p1) {}
void social_on_server_caps(int version) {}
int social_quick_chat(Client* _p0, const char *text) { return 0; }
void social_reset_server(void) {}
int social_server_v7(const Client* _p0) { return 0; }
void social_spray_press(Client* _p0, int spray_key, int wheel_key) {}
void social_spray_release(Client* _p0, int wheel_key) {}
int social_spray_scroll(double dy) { return 0; }
int social_taunt(Client* _p0, int index) { return 0; }
int social_voice_muted(int account_id) { return 0; }
void kio_checkout_window_focused(void) {}
void kn_captcha_game_packet(Client *client, uint16_t subtype, const uint8_t *body, uint16_t length) {}
void kn_webview_apartment_init(void) {}
int krunker_captcha_inline_char(unsigned codepoint) { return 0; }
int krunker_captcha_inline_key(int kn_key, int pressed) { return 0; }
int krunker_captcha_inline_pointer(int kind, double x, double y, int button) { return 0; }
int krunker_captcha_needs_player(void) { return 0; }
int krunker_net_active(void) { return 0; }
int krunker_net_game_uid(int index) { return 0; }
int krunker_net_inputs_paused(void) { return 0; }
int krunker_net_join(Client *client, const char *game_id, const char *region) { return 0; }
void krunker_net_leave(Client *client, const char *reason) {}
void krunker_net_mark_input_sync(int index) {}
int krunker_net_reload_join(Client *client, const char *game_id, const char *region) { return 0; }
int krunker_net_send_packet(NetPacketType type, const void *payload, uint16_t length) { return 0; }
void v10_events_want(int event_index) {}
int comp_ui_packet(Client* _p0, const void *payload, uint16_t length) { return 0; }
void comp_ui_round(Client* _p0) {}
int om_build_carry(int *uid, ObjectManagerPose *pose) { return 0; }
int remote_images_fetch(const char *url, char *path, size_t cap) { return 0; }
void hud_spectate_refresh(void) {}
void hud_spectate_reset(void) {}
int hud_spectate_slot_uid(int index) { return 0; }
void hud_stalker_on_picked(Client* _p0) {}
int hud_stalker_taunt(Client* _p0, int index) { return 0; }
void strike_ftue_controls_control_down(int ui_control) {}
void strike_ftue_controls_desktop_frame(int looking) {}
void strike_ftue_controls_desktop_press(void) {}
void strike_hud_damage_number(Client *client, int key, float x, float feet_y, float z, double value, int crit) {}
void strike_hud_death(Client *client, const HudKillCard *card, const Player *killer) {}
void strike_hud_end(Client *client, int result) {}
void strike_hud_end_hide(Client *client) {}
void strike_hud_end_title(Client *client, int result) {}
void strike_hud_killfeed(Client *client, const char *killer, int killer_is_you, const char *victim, int victim_is_you, const Weapon *weapon, int headshot, int thrown, int wallbang, int hidden) {}
int strike_hud_pointer(float x, float y) { return 0; }
void strike_hud_reset(void) {}
void strike_hud_respawn(Client *client) {}
void strike_hud_round_progress(Client *client, const NetStrikeRoundPacket *round) {}
int strike_menu_pad_button(int button, int pressed) { return 0; }
int strike_menu_pad_stick(double x, double y) { return 0; }
int strike_touch_customize_pointer(int phase, float x, float y) { return 0; }
int strike_touch_event(Client *client, int phase, long id, float x, float y) { return 0; }
int strike_touch_layer(void) { return 0; }
int strike_touch_mouse_button(Client *client, int button, int action, float x, float y) { return 0; }
int strike_touch_mouse_move(Client *client, float x, float y) { return 0; }
int strike_touch_sticks_active(void) { return 0; }
int strike_touch_take_look(float *dx, float *dy) { return 0; }
int strike_ui_active(void) { return 0; }
int strike_ui_pointer_to_page(void) { return 0; }
int style_picker_account_style(int index) { return 0; }
int ui_interact_confirm(Client* _p0) { return 0; }
void ui_interact_drop(Client* _p0) {}
void ui_interact_key(Client* _p0, int secondary) {}
void build_ui_render(Client* _p0) {}
int hud_objectives_juggernauts(void) { return 0; }
void hud_objectives_render(Client* _p0) {}
int hud_objectives_shown(void) { return 0; }
void hud_popups_assist(void) {}
void hud_popups_checkpoint(void) {}
void hud_popups_countdown(int n) {}
void hud_popups_medal_scored(const char *text, const char *score, int sound, int count) {}
void hud_popups_medal_text(const char *text) {}
void hud_popups_medals(const NetMedalPacket *medals, int count) {}
void hud_popups_on_init(void) {}
void hud_popups_on_spawn(void) {}
void hud_popups_score(int delta) {}
void hud_popups_text_popup(const char *title, const char *sub, int silent, int sub_size) {}
void hud_ui_add_chat(const char *name, const char *msg, const char *color) {}
void hud_ui_add_chat_channel(const char *name, const char *msg, const char *color, int channel, int human) {}
void hud_ui_add_chat_line_on(const char *msg, const char *color, int channel) {}
void hud_ui_add_killfeed_kill(Client* _p0, const HudFeedKill* _p1) {}
int hud_ui_add_official_name_line(const char *key, const char *const *args, int argc, const char *color, int channel) { return 0; }
void hud_ui_add_player_chat(const char *name, const char *msg, int human) {}
void hud_ui_add_reward_junk(double junk) {}
void hud_ui_add_server_line(const char *msg, const char *color) {}
void hud_ui_bots_popup(uint32_t flags) {}
void hud_ui_chat_actions(const uint8_t *ids, int count) {}
int hud_ui_chat_channel(void) { return 0; }
void hud_ui_damage_from(Client* _p0, float x, float z) {}
void hud_ui_damage_number(Client* _p0, float x, float y, float z, double value, int crit) {}
int hud_ui_end_screen_interactive(void) { return 0; }
int hud_ui_end_screen_up(void) { return 0; }
void hud_ui_found_junk(const char *line) {}
void hud_ui_hide_death(Client* _p0) {}
void hud_ui_hide_end_screen(Client* _p0) {}
void hud_ui_hit(Client* _p0, int kill) {}
void hud_ui_kill_streak(Client* _p0, int uid, int streak) {}
void hud_ui_leave_game(Client* _p0) {}
int hud_ui_local_team(const Client* _p0) { return 0; }
int hud_ui_map_loading_begin_init(Client* _p0, int map_index, int mode_id) { return 0; }
void hud_ui_match_gate(Client* _p0) {}
void hud_ui_nuke_flash(void) {}
void hud_ui_nuke_flash_step(float delta) {}
void hud_ui_on_config(Client* _p0) {}
void hud_ui_on_init(Client* _p0) {}
void hud_ui_raffle_won(Client* _p0, int uid, int type, const char *ref, double quantity) {}
void hud_ui_restyle_chat(int bg, int outline) {}
void hud_ui_round_switch(Client* _p0) {}
void hud_ui_set_end_clock_state(int state) {}
void hud_ui_set_end_medals(const NetEndMedalsPacket *packet) {}
void hud_ui_set_leader_stats(const NetLeaderStatsPacket *packet) {}
void hud_ui_show_death(Client* _p0, const HudKillCard *card) {}
void hud_ui_show_end_screen(Client* _p0, int result, const char *next_round) {}
void hud_ui_show_end_title(Client* _p0, int result) {}
void hud_ui_skin_found(Client* _p0, int uid, int skin) {}
int hud_ui_toggle_end_screen(Client* _p0) { return 0; }
void hud_ui_unboxed(Client* _p0, int uid, const char *name, int item, int kr) {}
void hud_ui_update_chat_timer(double seconds) {}
void hud_v7modes_on_init(void) {}
int hud_votekick_key(Client* _p0, int yes) { return 0; }
int hud_votekick_kpd_caller(const Client* _p0) { return 0; }
int hud_votekick_kpd_key(Client* _p0, int yes) { return 0; }
int hud_votekick_kpd_sus(const Client* _p0) { return 0; }
void hud_votekick_on_forfeit(Client* _p0, const struct NetVoteForfeitStatePacket* _p1) {}
void hud_votekick_on_kpd(Client* _p0, const struct NetKpdResponsePacket* _p1, const char *json, size_t json_len) {}
void hud_votekick_on_kpd_data(Client* _p0, const struct NetKpdDataPacket* _p1) {}
void hud_votekick_on_kpd_reset(Client* _p0) {}
void hud_votekick_on_session_lost(void) {}
void hud_votekick_on_state(Client* _p0, const struct NetVoteKickStatePacket* _p1) {}
void hud_votekick_reset(void) {}
void menu_auto_respawn_begin(const Client *client) {}
void menu_idle_reset(void) {}
void menu_log(const char *fmt, ...) {}
void menu_play(void) {}
void menu_rerender_if_open(int id) {}
void menu_show_speech_bubble(const char *text, double ms) {}
void menu_show_window(int id, int force) {}
void menu_toggle_window(int open) {}
void menu_update_instructions(void) {}
int menu_window_is_open(void) { return 0; }
int mods_ui_can_load(void) { return 0; }
void mods_ui_clear_all(void) {}
void mods_ui_map_pack(const char *url) {}
void mods_ui_pack_logo(const char *path) {}
void mods_ui_pack_settings(const char *text, size_t len) {}
int object_manager_events_handle(Client* _p0, int type, const void *payload, uint16_t length) { return 0; }
int object_manager_ui_caps(void) { return 0; }
void object_manager_ui_chat_sent(const char *text) {}
void object_manager_ui_key(Client* _p0, int action) {}
void object_manager_ui_pick_entry(int tab, int item) {}
void object_manager_ui_pick_physgun(void) {}
void object_manager_ui_pick_tool(int tool) {}
void object_manager_ui_pick_weapon(int weapon_id, int drop) {}
void object_manager_ui_reset(void) {}
void object_manager_ui_rights_changed(void) {}
int object_manager_ui_search_focused(void) { return 0; }
void object_manager_ui_snap_changed(void) {}
void object_manager_ui_toggle(Client* _p0) {}
void om_build_duplicate_reset(void) {}
int om_build_handle_look(Client* _p0, int index, float *pitch, float *yaw) { return 0; }
void om_build_input(Client* _p0, Input* _p1, float prev_pitch, float prev_yaw, int sampled) {}
void om_build_probe(int out[6], float shown[3], float sent[3], float target[3]) {}
int om_build_props_key(Client* _p0) { return 0; }
void om_build_render(Client* _p0) {}
float om_build_set_snap(float step) { return 0.0f; }
float om_build_step_snap(int dir) { return 0.0f; }
int s2c_ui_charge_key(Client* _p0, int yes) { return 0; }
void s2c_ui_charge_request(Client* _p0, int id, double amount, int modal) {}
void s2c_ui_edit_map(const char *json, size_t len) {}
void s2c_ui_on_init(Client* _p0) {}
void s2c_ui_tick(Client* _p0) {}
void s2c_ui_wars_clan(Client* _p0, int has, const char *clan_name) {}
void trade_ui_on_ext(Client* _p0, uint16_t subtype, const uint8_t *body, uint16_t length) {}
static struct {
    int mode;
    int state;
    int did_crouch;
    double zero_some;
    double next_zero_some;
    double ramp_timer;
    unsigned ramp_start;
    unsigned frame;
} g_embed_bhop = {0, 0, 0, 0.0, 0.0, 0.0, 0, 0};

static double embed_bhop_rand(double lo, double hi) {
    return (double) rand() / ((double) RAND_MAX + 1.0) * (hi - lo) + lo;
}

static int embed_bhop_on_ramp(const Player *lp) {
    const Map *map = (lp && lp->on_ground && lp->game) ? lp->game->map : NULL;
    if (!map) return 0;
    const int was_on_ground = lp->on_ground && !lp->did_jump;
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (!o || !o->active || !o->ramp) continue;
        const float half_w = o->scale.x * 0.5f, half_h = o->scale.y * 0.5f, half_l = o->scale.z * 0.5f;
        const float cy = o->position.y + half_h;
        if (!(lp->position.x - lp->scale < o->position.x + half_w && lp->position.x + lp->scale > o->position.x - half_w &&
              lp->position.z - lp->scale < o->position.z + half_l && lp->position.z + lp->scale > o->position.z - half_l &&
              lp->position.y <= cy + half_h && lp->position.y + lp->height >= cy - half_h)) continue;
        if (lp->position.y >= cy + half_h) continue;
        const float dir = (float) M_PI * 0.5f * (float) o->direction;
        const vec2 point = {lp->position.x + lp->scale * cosf(dir), lp->position.z + lp->scale * sinf(dir)};
        const float progress = fmaxf(0.0f, fminf(1.0f, progress_on_line(o->ramp->start, o->ramp->end, point)));
        const float ramp_y = cy - half_h + (half_h * 2.0f + 0.01f) * progress;
        if (lp->position.y <= ramp_y || was_on_ground) return 1;
    }
    return 0;
}

int ui_bhop_mode(void) { return g_embed_bhop.mode; }

void ui_bhop_set_mode(int mode) {
    if (mode == 4) mode = UI_BHOP_HOLD_JUMP_CROUCH;
    if (mode != UI_BHOP_DISABLED && mode != UI_BHOP_SLIDEHOP && mode != UI_BHOP_HOLD_JUMP_CROUCH &&
        mode != UI_BHOP_ALWAYS_JUMP && mode != UI_BHOP_HOLD_JUMP) {
        mode = UI_BHOP_DISABLED;
    }
    g_embed_bhop.mode = mode;
}

void ui_bhop_set_bind(const char *code) { (void) code; }

void ui_bhop_fill_input(Client *client, Input *input) {
    const Player *lp = client ? client->me : NULL;
    if (!input || !lp || !lp->active) return;
    g_embed_bhop.frame++;
    if (lp->noclip || g_embed_bhop.mode == UI_BHOP_DISABLED) {
        g_embed_bhop.state = 0;
        g_embed_bhop.ramp_timer = 0.0;
        g_embed_bhop.ramp_start = 0;
        g_embed_bhop.did_crouch = 0;
        return;
    }
    const int mode = g_embed_bhop.mode;
    const int moving = input->move_dir != -1;
    const int jump_held = input->jump || ui_controls_code_down(32);
    const int crouch_held = input->crouch || ui_controls_code_down(16);
    const int auto_bhop = (mode == UI_BHOP_SLIDEHOP || mode == UI_BHOP_ALWAYS_JUMP) && moving;
    const int hold_bhop = (mode == UI_BHOP_HOLD_JUMP_CROUCH || mode == UI_BHOP_HOLD_JUMP) && jump_held;

    if (auto_bhop || hold_bhop) {
        if (embed_bhop_on_ramp(lp)) {
            g_embed_bhop.state = 0;
            const double now = glfwGetTime() * 1000.0;
            if (g_embed_bhop.ramp_timer <= now) {
                g_embed_bhop.ramp_timer = 0.0;
                g_embed_bhop.ramp_start = 0;
            }
            if (!g_embed_bhop.ramp_timer) {
                g_embed_bhop.ramp_timer = now + 20.0 + floor(embed_bhop_rand(0.0, 10.0));
                g_embed_bhop.ramp_start = g_embed_bhop.frame + (unsigned) floor(embed_bhop_rand(1.0, 4.0));
                input->jump = 0;
            } else {
                input->jump = (unsigned char) (g_embed_bhop.frame >= g_embed_bhop.ramp_start && now < g_embed_bhop.ramp_timer);
            }
        } else {
            g_embed_bhop.ramp_timer = 0.0;
            g_embed_bhop.ramp_start = 0;
            g_embed_bhop.state ^= 1;
            input->jump = (unsigned char) g_embed_bhop.state;
        }
    } else {
        g_embed_bhop.state = 0;
        g_embed_bhop.ramp_timer = 0.0;
        g_embed_bhop.ramp_start = 0;
    }

    const int want_slidehop = mode == UI_BHOP_SLIDEHOP || (mode == UI_BHOP_HOLD_JUMP_CROUCH && crouch_held);
    if (!want_slidehop) {
        g_embed_bhop.did_crouch = 0;
        return;
    }
    const int on_ground = lp->on_ground;
    if (on_ground && !input->jump && crouch_held) {
        input->crouch = 1;
        g_embed_bhop.did_crouch = 1;
        return;
    }
    if (!g_embed_bhop.did_crouch) g_embed_bhop.zero_some = g_embed_bhop.next_zero_some;
    const int will_crouch = !on_ground && lp->velocity.y < g_embed_bhop.zero_some;
    input->crouch = (unsigned char) will_crouch;
    if (!g_embed_bhop.did_crouch && will_crouch) {
        g_embed_bhop.next_zero_some = embed_bhop_rand(-0.005, 0.015);
    }
    g_embed_bhop.did_crouch = will_crouch;
}
int ui_loadout_class_open(const Client *client, int class_index) { return 0; }
int ui_loadout_copy_seed(int index, int copy_id) { return 0; }
int ui_loadout_copy_style(int index, int copy_id) { return 0; }
double ui_loadout_copy_wear(int index, int copy_id) { return 0.0; }
const NetSkinCopyIdsPacket *ui_loadout_ent_copies(void) { return NULL; }
void ui_loadout_look(int class_index, int for_ent, LoadoutLook *out) {}
int ui_loadout_saved_hex(const char *key, char out[8]) { return 0; }
int ui_loadout_skin_color_count(void) { return 0; }
void ui_loadout_skin_paints(const PlayerSkins *skins, const NetSkinCopyIdsPacket *copies, PlayerSkinPaints *out) {}
int ui_loadout_spray(void) { return 0; }
int ui_loadout_worn_copy(int index) { return 0; }
int ui_mod_keys_ctrl_tp_mouse(Client* _p0, int glfw_button, int action) { return 0; }
void ui_notify(const char *html) {}
int ui_notify_issued(void) { return 0; }
int ui_police_officer(void) { return 0; }
int v10_customize_title(void) { return 0; }
int ui_mobile_active(void) { return 0; }
void ui_mobile_add_look(Client *client, float dx, float dy) {}
int ui_mobile_mouse(UiTouchPhase phase, float x, float y) { return 0; }
int ui_mobile_take_look(int aiming, float *dx, float *dy) { return 0; }
int ui_mobile_touch_active(void) { return 0; }
int ui_mobile_touch_point(UiTouchPhase phase, long identifier, float x, float y) { return 0; }
void v10_menu_set_sandbox(int on) {}
void v10_menu_sources_changed(void) {}
void v10_announce_on_packet(const uint8_t *body, uint16_t length) {}
void v10_announce_set(const char *message) {}
int v10_emoji_arrow_key(int dom_key_code) { return 0; }
int v10_emoji_chat_key(void) { return 0; }
void v10_party_code_passed(void) {}
void v10_party_code_timer(int seconds) {}
void v10_party_password_prompt_official(void) {}
int client_video_ad_force(void) { return 0; }
int viewer_embed_pointer(int action, double x, double y) { return 0; }
const ViewerCharmMount *viewer_charm_mount(int weapon_id) { return NULL; }
const ViewerDye *viewer_dye(int index) { return NULL; }
void viewer_item_keys(const ViewerSkin *n, char *model, size_t model_n, char *texture, size_t texture_n) {}
int viewer_loadout_skin(int primary, int secondary, int weapon_id) { return 0; }
void viewer_melee_keys(const ViewerSkin *skin, char *model, size_t model_n, char *texture, size_t texture_n) {}
const ViewerPreview *viewer_preview(const ViewerSkin *skin) { return NULL; }
const ViewerSkin *viewer_skin(int index) { return NULL; }
int viewer_skin_define(int index, const struct cJSON *skin) { return 0; }
int viewer_skin_inspect_sound(const ViewerSkin *skin, char *out, size_t size, int *loop) { return 0; }
int viewer_skin_kill_sound(const char *weapon_sound, const ViewerSkin *skin, char *out, size_t size) { return 0; }
void viewer_skin_reload_sound(const char *weapon_sound, const ViewerSkin *skin, int n, char *out, size_t size) {}
int viewer_skin_swap_sound(const char *weapon_swap_snd, float weapon_swap_vol, const ViewerSkin *skin, char *out, size_t size, float *volume) { return 0; }
int viewer_skin_tex_truthy(const ViewerSkin *skin) { return 0; }
const ViewerAltSkin *viewer_weapon_alt_skin(int weapon_id, int upgraded) { return NULL; }
int viewer_weapon_shot_sound(const char *sound, const ViewerSkin *skin, int weapon_id, int upgraded, int blast, char *out, size_t n) { return 0; }

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif /* KN_SDK_EMBED */
