// The v10.0.4+ map loading screen: see v10_loading.h. Elements (the page's ids, ui/index.html as v10.0.7's
// live index.html: #loadingBg > #loadingMapBg, #loadingMapShade, #loadingMapCard, #loadingMapText, #loadingMapBar):
//   #loadingBg          the card: --load-bg (the thumbnail as a background), --load-accent, class loadingOut
//   #loadingMapThumb    img: the map thumbnail (display block when there is one)
//   #loadingMapNext     "UP NEXT" (generic.loading.nextMap)
//   #loadingMapName     the map name (main.css uppercases it)
//   #loadingMapMode     the mode name, uppercased here (mode.name.toUpperCase(), deob-10.0.7.js:226159: no CSS does it)
//   #loadingMapText     "LOADING" (generic.loading.simple, uppercased; main.css's ::after counts the dots)
// #loadingMapBar is CSS only (its slide, coloured by --load-accent). v10.0.7 rotates no loading tips: of its
// generic.tips.* strings the bundle reads only generic.tips.register (the register reminder, v10_misc_popups.c).
#include "v10_loading.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>

#include "html_dom.h"
#include "i18n.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

static int g_loads;          // loads begun this session (iíîíïiì, :223024)
static int g_visible;        // the card is on screen
static double g_hide_at = -1.0;   // the fade starts at this time (iiïiiìi, :223025); -1: none scheduled
static double g_gone_at = -1.0;   // the card goes display none at this time; -1: none

// String.prototype.toUpperCase for the card's texts: ASCII letters only, as the tables' Latin strings need ("" for NULL)
void v10_loading_upper(char *out, const size_t n, const char *s) {
    if (!n) return;
    snprintf(out, n, "%s", s ? s : "");
    for (char *c = out; *c; c++) *c = (char) toupper((unsigned char) *c);
}

double v10_loading_hold_ms(const int loads_before) {
    return loads_before > 0 ? V10_LOADING_HOLD_MS : 0.0;
}

// mode.tag[1] by mode index (deob-10.0.4.js:105931-106488); NULL: the mode has no tag
static const char *const MODE_TAG_COLOR[] = {
    [10] = "#ffac00", [13] = "#ffac00", [15] = "#d95487", [17] = "#ffac00", [21] = "#ffac00",
    [23] = "#d95487", [29] = "#ffac00", [31] = "#d95487", [32] = "#d95487", [33] = "#ffac00",
    [34] = "#ffac00", [36] = "#ffac00", [37] = "#ff8a1a",
};
#define MODE_TAG_COUNT ((int) (sizeof MODE_TAG_COLOR / sizeof MODE_TAG_COLOR[0]))

const char *v10_loading_mode_accent(const int mode_id, const int is_custom) {
    // deob-10.0.4.js:223040: mode && mode.tag && !isCustom ? mode.tag[1] : "#fff"
    if (is_custom || mode_id < 0 || mode_id >= MODE_TAG_COUNT || !MODE_TAG_COLOR[mode_id]) return "#fff";
    return MODE_TAG_COLOR[mode_id];
}

static void set_display_by_id(const char *id, const char *value) {
    const HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_display(el, value);
}

static void set_text_by_id(const char *id, const char *text) {
    const HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_text(el, text);
}

// loadingBg.style.setProperty("--load-bg", url(...) | none) and the thumbnail img (:223030-223032).
static void write_thumb(const char *thumb) {
    const HtmlElem bg = html_dom_by_id("loadingBg");
    char value[256];
    if (thumb) snprintf(value, sizeof(value), "url(%s)", thumb);
    else snprintf(value, sizeof(value), "none");
    if (bg) html_dom_set_style(bg, "--load-bg", value);
    const HtmlElem img = html_dom_by_id("loadingMapThumb");
    if (!img) return;
    html_dom_set_display(img, thumb ? "block" : "none");
    if (thumb) html_dom_set_attr(img, "src", thumb);
}

#ifdef __EMSCRIPTEN__
static int v10_loading_fast_boot(void) {
    static int cached = -1;
    if (cached < 0) {
        cached = EM_ASM_INT({
            try {
                var q = new URLSearchParams(location.search);
                var a = q.get('kn_autoplay');
                var p = q.get('kn_pov');
                var f = q.get('kn_fast_boot');
                return (a && a !== '0' && a !== 'false') ||
                       (p && p !== '0' && p !== 'false') ||
                       (f && f !== '0' && f !== 'false') ? 1 : 0;
            } catch (e) { return 0; }
        });
    }
    return cached;
}
#endif

void v10_loading_begin(const V10LoadingMap *map, const double now_ms) {
#ifdef __EMSCRIPTEN__
    if (v10_loading_fast_boot()) {
        g_loads++;
        g_visible = 0;
        g_hide_at = -1.0;
        g_gone_at = -1.0;
        set_display_by_id("loadingBg", "none");
        return;
    }
#endif
    const int loads_before = g_loads++;
    const double hold = v10_loading_hold_ms(loads_before);
    g_hide_at = now_ms + hold; // a newer load replaces an older one's schedule (the generation check, :223011)
    g_gone_at = -1.0;
    if (loads_before == 0) return; // the first load: no card, the boot curtain covers it (:223024-223026)
    const V10LoadingMap none = {0};
    if (!map) map = &none;

    write_thumb(map->map_thumb);
    set_text_by_id("loadingMapNext", I18N("generic.loading.nextMap", "UP NEXT")); // :223035
    set_text_by_id("loadingMapName", map->map_name ? map->map_name : "");
    char mode[96];
    v10_loading_upper(mode, sizeof(mode), map->mode_name); // mode.name.toUpperCase() (deob-10.0.7.js:226159)
    set_text_by_id("loadingMapMode", mode);
    set_display_by_id("loadingMapMode", map->mode_name ? "" : "none");
    const HtmlElem bg = html_dom_by_id("loadingBg");
    if (bg) {
        html_dom_set_style(bg, "--load-accent", map->accent ? map->accent : "#fff");
        html_dom_set_class(bg, "loadingOut", 0); // loadingBg.classList.remove("loadingOut") (:223039)
        html_dom_set_display(bg, "block");
    }
    // t("generic.loading.simple").toUpperCase() (:223041)
    char loading[64];
    v10_loading_upper(loading, sizeof(loading), I18N("generic.loading.simple", "Loading"));
    set_text_by_id("loadingMapText", loading);
    g_visible = 1;
}

void v10_loading_tick(const double now_ms) {
    if (!g_visible) return;
    if (g_hide_at >= 0.0 && now_ms >= g_hide_at) {
        g_hide_at = -1.0;
        const HtmlElem card = html_dom_by_id("loadingBg");
        if (card) html_dom_set_class(card, "loadingOut", 1); // classList.add("loadingOut") (:223012)
        g_gone_at = now_ms + V10_LOADING_FADE_MS;
    }
    if (g_gone_at >= 0.0 && now_ms >= g_gone_at) {
        g_gone_at = -1.0;
        set_display_by_id("loadingBg", "none"); // :223013
        g_visible = 0;
    }
}

int v10_loading_visible(void) {
    return g_visible;
}

void v10_loading_page_reset(void) {
    v10_loading_reset();
    set_display_by_id("loadingBg", "none");
}

void v10_loading_reset(void) {
    g_loads = 0;
    g_visible = 0;
    g_hide_at = -1.0;
    g_gone_at = -1.0;
}
