// The in-game HUD on the Krunker v10.0.2 page (ui/, client/include/hud_v10.h).
//
// v10's in-game HUD is still the legacy DOM of v7.1.4 (#inGameUI and its ids, doc/v10/ui.md
// section 5), which hud_ui.c drives; this file holds what v10 does differently, read
// from the v10.0.2 client (~/jails/kru/src/Krunker_v10.0.3/deob/v10.0.2/game.js, `v10:N` = its line) and checked against the
// offline v10 sandbox captures (doc/ref/krunker-v10/ingame/, tools/uidiff/capture-v10.js):
//   - #chatUIHolder (new in v10, markup display:none) wraps the chat: toggleMenuHider(on) runs
//     hideChatIfGuestUser(on) (deob-10.0.7.js:163415, 215587-215589): on the menu a guest has no
//     chat (no "Enter Message" input), an account has it; in a game everyone has it. KrunkNative differs:
//     a guest has the chat on the menu too (2026-11-29). Login shows it and logout hides it (:216833, :216910).
//     KrunkNative also hides it while the game loads (hud_ui.c hud_chat_wanted: the boot curtain,
//     a join's spinner, a map download);
//   - the Old Scoreboard holder #leaderboardHolder is always shown (switchLeaderboard writes
//     style.display = true, v10:207925, which CSS ignores; hud_ui.c shows it);
//   - the end screen's Performance tab is Combat Earnings + Combat Record (v10:203117) and a
//     guest gets the signup incentive under the results (v10:219663, origin match_end).
#include <hud_v10.h>
#include <html_dom.h>
#include <html_ui.h>
#include <ui_logic.h>
#include <backend_ui.h> // active_account
#include <v10_menu.h>   // v10_menu_page
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static unsigned g_page_serial = ~0u;
static int g_is_v10;
static char g_chat_shown[8]; // last #chatUIHolder display written ("" = none yet)
static int g_chat_wanted;    // the last tick's chat_wanted (hud_chat_wanted: 0 while the game loads)

int hud_v10_page(void) {
    if (!html_ui_available() || !html_ui_is_ready()) return 0;
    const unsigned serial = html_ui_page_serial();
    if (serial != g_page_serial) {
        g_page_serial = serial;
        g_is_v10 = v10_menu_page(); // the same test as the v10 menu (v10_menu.c), cached per page load
        g_chat_shown[0] = 0;
    }
    return g_is_v10;
}

// The 2x XP badge under the timer (#dxpHudBadge, ui/index.html) while the match's mode has the doubleXP flag
// (v10's #doubleXPAd rule, v10:219357): checked each frame, changed only when the mode changes. A KrunkNative
// addition to v10's HUD, which has no such badge.
static int g_dxp_shown = -1;

static void double_xp_hud(void) {
    const MenuUi *menu = menu_ui();
    const Client *client = menu ? menu->client : NULL;
    const int on = client && client->game.map && client->game.mode && client->game.mode->config.double_xp;
    if (on == g_dxp_shown) return;
    g_dxp_shown = on;
    const HtmlElem badge = html_dom_by_id("dxpHudBadge");
    if (badge) html_dom_set_display(badge, on ? "block" : "none");
}

void hud_v10_tick(const int chat_wanted) {
    if (!hud_v10_page()) return;
    double_xp_hud();
    // v10.0.7 hides the chat for a guest on the menu (hideChatIfGuestUser, deob-10.0.7.js:215587). KrunkNative shows it
    // to guests too (2026-11-29): the chat follows only chat_wanted, which is none while the game loads.
    g_chat_wanted = chat_wanted;
    const char *want = chat_wanted ? "block" : "none"; // KrunkNative: guests chat on the menu too (v10 hides it, 2026-11-29)
    if (!strcmp(want, g_chat_shown)) return;
    const HtmlElem el = html_dom_by_id("chatUIHolder");
    if (!el) return;
    html_dom_set_display(el, want);
    snprintf(g_chat_shown, sizeof(g_chat_shown), "%s", want);
}

void hud_v10_chat_on_login(void) {
    // A login writes chatUIHolder.style.display = 'block' in its own handler (deob-10.0.7.js:216833), so the chat
    // is up in the frame the account arrives. Waiting for the next hud_v10_tick left one frame with the signed-in
    // header and no chat (v10_menu_e2e's "signed in: the chat is up on the idle menu"). While the game loads
    // KrunkNative keeps it hidden, as the tick does.
    if (!hud_v10_page() || !g_chat_wanted) return;
    const HtmlElem el = html_dom_by_id("chatUIHolder");
    if (!el) return;
    html_dom_set_display(el, "block");
    snprintf(g_chat_shown, sizeof(g_chat_shown), "%s", "block");
}

static void ap(char *out, const size_t size, size_t *len, const char *fmt, ...) {
    if (*len >= size) return;
    va_list ap_;
    va_start(ap_, fmt);
    const int n = vsnprintf(out + *len, size - *len, fmt, ap_);
    va_end(ap_);
    if (n > 0) *len = *len + (size_t) n < size ? *len + (size_t) n : size - 1;
}

// tabs.performance.gen() (deob-10.0.7.js:209954-210006), the part after the Battle Pass section: Account Level,
// funds ("NONE" -> "+0 KR"), the gained score as EXP (not in a noScoreXP mode), <scoreLabel> / Kills / Deaths /
// Rank / KDR.
void hud_v10_end_performance_html(char *out, const size_t size, size_t *len, const char *kr_html, const int score,
                                  const char *score_label, const int kills, const int deaths, const int rank,
                                  const int no_score_xp) {
    const char *cell = "display: flex; align-items: center; justify-content: center; padding: 10px 15px;";
    const AccountInfo *acc = active_account();
    if (acc) {
        // Account Level (v10:203104): the level icons (img/levels/<roundToNearest(2) - 1>), the
        // bar at levelProg (the old part, then this match's score in #fff), "<xp> / <need>"
        const double k = 0.03; // _7340
        const int lvl = acc->level > 0 ? acc->level : 1;
        const double base = lvl > 1 ? (lvl / k) * (lvl / k) : 0.0;
        const double next = ((lvl + 1) / k) * ((lvl + 1) / k);
        const double prog = acc->level_prog;
        // getNewScoreProg(account, noScoreXP ? 0 : score) (:209999)
        const double gained = next > base && !no_score_xp ? score / (next - base) * 100.0 : 0.0;
        const int over = prog > 100.0;
        int icon = (int) (lvl % 2 ? lvl + 1 : lvl) - 1; // Math.max(Math.min(101, roundToNearest(2) - 1), 0)
        icon = icon < 0 ? 0 : icon > 101 ? 101 : icon;
        double w0 = over ? (double) ((int) prog % 100) : prog - gained, w1 = over ? 0.0 : gained;
        if (w0 < 0) w0 = 0;
        // The row's wrapper is not #endBPLayout: that id is the Battle Pass grid (80% | 20% columns, the
        // battlepass_ui.c markup and v10's main.css), which would leave this row 80% wide on the card.
        ap(out, size, len, "<div class=\"endSection\" style=\"margin-top:10px\"><div class='endTitle'>Account Level</div>"
                           "<div id='endLvlLayout'><div id='lvlLayout'><img src='./img/levels/%d.png' class='xpRnk'><div class='xpLvl'>%d</div>"
                           "<div class='xpEndBar'><div class='xpEndBarB' style='width: %.2f%%;%s'></div>"
                           "<div class='xpEndBarB' style='width: %.2f%%;background-color: #fff;margin-left: -7px;'></div>"
                           "<span class='xpEndBarV blackShad'>%d / %d</span></div>"
                           "<img src='./img/levels/%d.png' class='xpRnk' style='margin-left: auto'><div class='xpLvl'>%d</div></div></div></div>",
           icon, lvl, w0, over ? "background-color:#fff" : "", w1, (int) (acc->score - base), (int) (next - base), icon, lvl + 1);
    }
    ap(out, size, len, "<div id='endLayout'><div class='endSection'><div class='endTitle'>Combat Earnings</div>"
                       "<div id='combatRecordLayout' style=\"grid-template-columns: auto;\">");
    ap(out, size, len, "<div class='crStat' style=\"%s\"><div class='crVal'>", cell);
    if (!kr_html || !kr_html[0] || !strcmp(kr_html, "NONE")) ap(out, size, len, "<span style=\"color:#F8C55C\">+0</span> KR");
    else ap(out, size, len, "%s", kr_html);
    ap(out, size, len, "</div></div>");
    if (!no_score_xp) // :210006 `noScoreXP ? '' : +EXP`
        ap(out, size, len, "<div class='crStat' style=\"%s\"><div class='crVal'><span style=\"color:#F8C55C\">+%d</span> EXP</div></div>",
           cell, score);
    ap(out, size, len, "<div class=\"otherEarnings\"></div><div id=\"raidPromoContainer\"></div></div></div>");
    ap(out, size, len, "<div class='endSection'><div class='endTitle'>Combat Record</div><div id='combatRecordLayout'>");
    ap(out, size, len, "<div class='crStat'><div class='crLabel'>%s</div><div class='crVal'>%d</div></div>",
       score_label && score_label[0] ? score_label : "Score", score);
    ap(out, size, len, "<div id='kdLayout'><div class='crStat'><div class='crLabel'>Kills</div><div class='crVal'>%d</div></div>", kills);
    ap(out, size, len, "<div class='crStat'><div class='crLabel'>Deaths</div><div class='crVal'>%d</div></div></div>", deaths);
    ap(out, size, len, "<div class='crStat'><div class='crLabel'>Rank</div><div class='crVal'>#%d</div></div>", rank);
    ap(out, size, len, "<div class='crStat'><div class='crLabel'>KDR</div><div class='crVal'>%.2f</div></div>",
       (double) kills / (double) (deaths ? deaths : 1));
    ap(out, size, len, "</div></div></div>");
}

// The signup rewards component (v10:115204, _39408) with origin "match_end" (v10_rewards.c: its
// markup, a guest's Unclaimed Rewards box, REGISTER -> knSignupRegister).
// Placed as v10 places it: #matchEndSignupIncentives is a child of #endUI (ui/index.html, as in v10's DOM),
// absolute at main.css's `top: 850px`, and its container is translate(-50%, -50%): the banner sits below
// the card's Double XP button (the v10 sandbox capture ingame-endscreen-late). Nothing re-parents it: the
// card renders rewrite only #endTabbedView.
void hud_v10_end_signup(const int show) {
    if (!hud_v10_page()) return;
    const HtmlElem el = html_dom_by_id("matchEndSignupIncentives");
    if (!el) return;
    const int on = show && !active_account(); // the component renders nothing for an $account
    if (on) v10_rewards_signup_mount(el);
    else html_dom_set_html(el, "");
    html_dom_set_display(el, on ? "block" : "none");
    if (on) hud_v10_end_signup_place();
}

// v10's banner top (main.css #matchEndSignupIncentives, design px) and the gap v10's one-map capture
// (ingame-endscreen-late) leaves between the Double XP button's bottom (623) and the banner's container top
// (850 - 185 = 665, translate(-50%, -50%) of its 370 px): 42.
#define V10_SIGNUP_TOP 850.0
#define V10_SIGNUP_GAP 42.0

// The banner stays at v10's place unless the stats block reaches it. The vote cards move #endMidHolder down
// (hud_ui.c: top 310 px, v10:219592), which moves the card and its #endButtonsHolder down with it, while the
// banner is fixed at 850 px with a z-index above the card: it paints over the button. So the banner goes
// under the button, with v10's gap, when that is needed (the one-map capture stays at 850 px). The rects
// come from the layout (html_dom_get_rect flushes it), so a tab with a taller card moves it too.
//
// The banner's bottom stays in the window, V10_SIGNUP_MARGIN above its edge. The gap under the button shrinks
// to fit; when even a zero gap does not fit (a long leaderboard), the Leaderboard's list (#endLayoutHolder,
// .tabBody: overflow-y auto) is capped by the excess, so it scrolls inside the cap and the button moves up.
// KrunkNative's addition: v10 has no such cap, and a short list (or a one-map card) is never capped.
#define V10_SIGNUP_MARGIN 8.0    // the banner's bottom margin in the window (CSS px)
#define V10_SIGNUP_MIN_GAP 12.0  // minimum clearance below #endButtonsHolder so Double XP is never cut off
#define V10_SIGNUP_LIST_MIN 60.0 // the least the list shrinks to (layout px); below it the card keeps its height

static struct {
    double btn_bottom;
    double ui_y;
    double ui_h;
    double vh;
    int valid;
} g_signup_place_cache;

void hud_v10_end_signup_place(void) {
    if (!hud_v10_page()) return;
    const HtmlElem el = html_dom_by_id("matchEndSignupIncentives");
    const HtmlElem ui = html_dom_by_id("endUI");
    const HtmlElem btn = html_dom_by_id("endButtonsHolder");
    const HtmlElem box = el ? html_dom_query(el, ".signup-rewards-container") : 0;
    const HtmlElem list = html_dom_by_id("endLayoutHolder");
    if (!box || !ui || !btn || !html_dom_is_shown(el)) {
        g_signup_place_cache.valid = 0;
        return;
    }
    if (list) html_dom_set_style(list, "max-height", ""); // the previous cap: measured again below
    HtmlRect r_ui, r_btn, r_box;
    if (!html_dom_get_rect(ui, &r_ui) || !html_dom_get_rect(btn, &r_btn) || !html_dom_get_rect(box, &r_box)) return;
    const float ui_layout_h = html_dom_offset_height(ui); // layout px, without the uiBase scale
    if (ui_layout_h <= 0.0f || r_ui.h <= 0.0f) return;
    const double scale = r_ui.h / ui_layout_h; // page px per layout px (endUI is scaled with #uiBase)
    float vw, vh, dpr;
    html_dom_viewport(&vw, &vh, &dpr);
    // the banner's visual top (page px) at the lowest it may go: its bottom edge MARGIN above the window's
    const double limit = vh - V10_SIGNUP_MARGIN - r_box.h;
    double button_bottom = r_btn.y + r_btn.h;
    const double min_gap_px = V10_SIGNUP_MIN_GAP * scale;
    HtmlRect r_list;
    const double excess = (button_bottom + min_gap_px) - limit;
    if (list && excess > 0.5 && html_dom_get_rect(list, &r_list) && (r_list.h - excess) / scale >= V10_SIGNUP_LIST_MIN) {
        char max_css[32];
        snprintf(max_css, sizeof(max_css), "%.2fpx", (r_list.h - excess) / scale);
        html_dom_set_style(list, "max-height", max_css);
        if (html_dom_get_rect(btn, &r_btn)) button_bottom = r_btn.y + r_btn.h;
    }
    const double half = html_dom_offset_height(box) / 2.0; // translate(-50%, -50%)
    const double v10_visual = r_ui.y + (V10_SIGNUP_TOP - half) * scale;
    const double min_visual = button_bottom + min_gap_px;
    double visual = v10_visual;
    if (min_visual > v10_visual) {
        visual = button_bottom + V10_SIGNUP_GAP * scale;
        if (visual > limit) visual = limit;
        if (visual < min_visual) visual = min_visual;
    }
    const double top = (visual - r_ui.y) / scale + half; // the css top: the box's centre (layout px)
    char css[32];
    snprintf(css, sizeof(css), "%.2fpx", top);
    html_dom_set_style(el, "top", css);
    g_signup_place_cache.btn_bottom = button_bottom;
    g_signup_place_cache.ui_y = r_ui.y;
    g_signup_place_cache.ui_h = r_ui.h;
    g_signup_place_cache.vh = vh;
    g_signup_place_cache.valid = 1;
}

// Re-place the signup banner if late images/fonts, vote cards, or a window resize shift #endButtonsHolder.
void hud_v10_end_signup_tick(void) {
    if (!hud_v10_page()) return;
    const HtmlElem el = html_dom_by_id("matchEndSignupIncentives");
    if (!el || !html_dom_is_shown(el)) {
        g_signup_place_cache.valid = 0;
        return;
    }
    const HtmlElem ui = html_dom_by_id("endUI");
    const HtmlElem btn = html_dom_by_id("endButtonsHolder");
    if (!ui || !btn) return;
    HtmlRect r_ui, r_btn;
    if (!html_dom_get_rect(ui, &r_ui) || !html_dom_get_rect(btn, &r_btn)) return;
    float vw, vh, dpr;
    html_dom_viewport(&vw, &vh, &dpr);
    const double btn_bottom = r_btn.y + r_btn.h;
    if (!g_signup_place_cache.valid ||
        fabs(btn_bottom - g_signup_place_cache.btn_bottom) > 1.0 ||
        fabs(r_ui.y - g_signup_place_cache.ui_y) > 1.0 ||
        fabs(r_ui.h - g_signup_place_cache.ui_h) > 1.0 ||
        fabs((double) vh - g_signup_place_cache.vh) > 1.0) {
        hud_v10_end_signup_place();
    }
}
