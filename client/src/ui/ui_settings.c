// Settings store and the Game Settings window (Krunker v7.1.4 windows[0], src/index.js +
// src/libs/settings.js). Values live under Krunker's own keys (sensitivityX, fov, scaleUI,
// ...) in the `knSettings` storage entry (html_storage_*: native file / web localStorage);
// defaults are whatever the real game rendered into its settings tabs (scraped from the
// advanced view's captures, ui/windows/settings-advanced-*.html, through a detached element).
// Every change goes to the game through client_apply_setting(). Rows v7 shows that nothing
// in KrunkNative reads yet are stored and shown (their consumers come with the v7 settings
// work).
#include <ui_logic.h>
#include "klog.h"
#include <ui_mobile.h> // the phone defaults (collect_defaults) and the KN presets' phone hiding
#include <ui_settings_defaults.h> // v10's phone and desktop defaults (ui_settings_defaults.c)
#include <ui_settings_rules.h>    // set() rules: crosshair rows, img / testfor checks (ui_settings_rules.c)
#include <image_collection.h>     // image_collection_reload: an imported customize.images list
#include <audio.h>
#include <voice_chat.h> // audioInput: microphone list / selection (voice.c)
#include <client_settings.h> // the Client tab's rows in searchList (ui_client_settings.c)
#include <i18n.h>            // lang: settings.list.lang (setLocale / the locale it shows)
#include <flavor.h>          // Krunker Strike's settings defaults (strike_rules.h)
#include <strike_rules.h>
#if defined(__has_include)
#if __has_include(<render_settings.h>)
#include <render_settings.h> // client_apply_render_setting (ui_render_settings.c)
#include <ruleset.h>         // per-weapon settings: the weapon list (rules_weapon)
#include <gamepad.h>         // disableCons: gamepad_set_disabled
#include <seek_prefs.h>      // SEEK_SERVERS_KEY: the Server Type's key
#include <v10_menu.h>        // v10_menu_sources_changed: the menu follows a changed Server Type
#include <mod_shader.h>       // Shader Inputs: the mod post passes' rows (mod_shader.c)
#define UI_HAVE_RENDER_SETTINGS 1
#endif
#endif
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define UI_SETTINGS_STORAGE_KEY "knSettings"
#define UI_SETTINGS_JSON_MAX (64 * 1024)
#define UI_QUERY_MAX 1024

static cJSON *g_settings;  // saved values (object)
static cJSON *g_defaults;  // scraped defaults (object)
static cJSON *g_ranges;    // slider key -> [min, max] when v3.1.1's `min || max` holds

// v7.1.4 settings with `color: true` (settings.js): set()/init() replace any value failing
// UTILS.isHexColor (/^#([0-9A-F]{3}){1,2}$/i) with the default. NULL = the scraped
// <input type=color> value; the three a colour switch / custom html renders without a
// plain colour input carry their settings.js default.
static const struct { const char *key, *def; } COLOR_SETTINGS[] = {
    {"kpdVisionCol", "#00ffff"}, {"hitColor", NULL}, {"dmgColor", NULL}, {"critColor", NULL}, {"speedColor", NULL},
    {"speedColorMax", NULL}, {"healthColT", NULL}, {"healthColE", NULL}, {"crosshairColor", NULL},
    {"crosshairShadow", NULL}, {"crosshairColorM", NULL}, {"crosshairShadowM", NULL}, {"hitmCol", NULL},
    {"hitmKCol", NULL}, {"hudHealthHigh", NULL}, {"hudHealthLow", NULL}, {"spdLinesCol", NULL},
    {"scoreColor", NULL}, {"progColor", NULL}, {"progMColor", NULL}, {"progMOColor", NULL},
    {"bulletTracerCol", "#ffffdb"}, {"trailCol", NULL}, {"ropeCol", NULL}, {"scopeBorderCol", "#000000"},
};

// The value-carrying controls of v7's setting rows (_html.settings.input.*): sliders
// (range #slid_<key> + number box #slid_input_<key>), switches, selects, colour / text /
// url inputs (oninput="window.setSetting(...)").
static const char *SLIDER_SELECTOR = "input[type=range][id^=slid_]";
static const char *CONTROL_SELECTOR = "input[type=checkbox][onclick], select[onchange], input[type=text][oninput], "
                                      "input[type=url][oninput], input[type=input][oninput], input[type=undefined][oninput], "
                                      "input[type=color][oninput], input[type=text][onchange], input[type=color][onchange]";

// Settings the engine is expected to act on; pushed (saved or default value) once the
// page is up, followed by every other saved key.
static const char *CORE_SETTINGS[] = {
    "sensitivityX", "sensitivityY", "aimSensitivityX", "aimSensitivityY", "invertY", "fov",
    "adsFovMlt", "scaleUI", "uiScaling", "resolution", "shadows", "softShad", "highResShad", "ambientShading",
    "showFPS", "speedScale", "dmgScale", "ambientVolume", "gunsVolume", "playerVolume", "uiVolume",
    "oldScoreboard", // its default depends on the device (ui_setting_value)
    // input/camera settings (ui_controls.c)
    "fpsFOV", "scrollDir", "showWeapon", "showWeaponSec", "showWeaponMel", "shwChat", "slidCont", "rawMouse",
    "sound", "voiceVolume", "assetVolume",
    // v7 voice chat (voice.c): micQuality / micVolume ride in "vc", proximity voice, muteSpec, toggle
    "micQuality", "micVolume", "voiceChatType", "voiceDistance", "muteSpec", "voiceChatTrigger",
    // Controller (CONTROLS.cntrlInput, ui_controls.c / gamepad.c)
    "sensitivityXCntrl", "sensitivityYCntrl", "aimSensitivityXCntrl", "aimSensitivityYCntrl",
    "deadZoneL", "deadZoneR", "triggerThres", "invertYCntrl", "vibration", "gradSpeed",
    "vibrationMlt", "disableCons", // v10
};

// ---------------------------------------------------------------- helpers

// String(value) for the JSON value kinds the store holds.
void ui_setting_to_string(const cJSON *value, char *buf, const size_t n) {
    if (!buf || !n) return;
    buf[0] = 0;
    if (!value) return;
    if (cJSON_IsString(value)) {
        snprintf(buf, n, "%s", cJSON_GetStringValue(value));
    } else if (cJSON_IsBool(value)) {
        snprintf(buf, n, "%s", cJSON_IsTrue(value) ? "true" : "false");
    } else if (cJSON_IsNumber(value)) {
        const double d = cJSON_GetNumberValue(value);
        if (d == floor(d) && fabs(d) < 1e15) snprintf(buf, n, "%.0f", d);
        else snprintf(buf, n, "%.15g", d);
    }
}

// JS `!isNaN(value)` for a non-empty string: the whole string is a number.
static int string_is_number(const char *s, double *out) {
    if (!s || !*s) return 0;
    char *end;
    const double d = strtod(s, &end);
    while (*end && isspace((unsigned char) *end)) end++;
    if (*end) return 0;
    if (out) *out = d;
    return 1;
}

// /setSetting\("([^"]+)"/ over an on* attribute (decoded or still &quot;-escaped).
static int extract_set_setting_key(const char *attr, char *key, const size_t n) {
    const char *p = attr ? strstr(attr, "setSetting(") : NULL;
    if (!p) return 0;
    p += strlen("setSetting(");
    if (*p == '"') p++;
    else if (!strncmp(p, "&quot;", 6)) p += 6;
    else return 0;
    size_t len = 0;
    while (p[len] && p[len] != '"' && p[len] != '&' && len + 1 < n) len++;
    if (!len) return 0;
    memcpy(key, p, len);
    key[len] = 0;
    return 1;
}

static int control_setting_key(const HtmlElem el, char *key, const size_t n) {
    static const char *const attrs[] = {"onclick", "onchange", "oninput"};
    char attr[512];
    for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++) {
        if (html_dom_get_attr(el, attrs[i], attr, sizeof(attr)) >= 0 && extract_set_setting_key(attr, key, n)) return 1;
    }
    return 0;
}

static int elem_is_checkbox(const HtmlElem el) {
    char type[32];
    return html_dom_get_attr(el, "type", type, sizeof(type)) >= 0 && !strcmp(type, "checkbox");
}

#define UI_SETTINGS_SYNC_CHANNEL "kn-settings-sync"

static int g_save_batch; // > 0: many setSetting calls in a row, saved once at the end
static int g_syncing_remote; // 1 while applying a remote sync reload so we do not re-broadcast
static int g_sync_channel_state; // 0 = untried, 1 = open, -1 = unavailable

static int ensure_sync_channel(void) {
    if (g_sync_channel_state == 0) {
        g_sync_channel_state = html_channel_open(UI_SETTINGS_SYNC_CHANNEL) ? 1 : -1;
    }
    return g_sync_channel_state > 0;
}

static void ui_settings_save(void) {
    if (g_save_batch) return;
    char *text = cJSON_PrintUnformatted(g_settings);
    if (text) html_storage_set(UI_SETTINGS_STORAGE_KEY, text);
    free(text);
    if (!g_syncing_remote && ensure_sync_channel()) {
        html_channel_post(UI_SETTINGS_SYNC_CHANNEL, "sync");
    }
}

// ---------------------------------------------------------------- load / defaults

void ui_settings_load(void) {
    cJSON_Delete(g_settings);
    g_settings = NULL;
    char *buf = malloc(UI_SETTINGS_JSON_MAX);
    if (buf && html_storage_get(UI_SETTINGS_STORAGE_KEY, buf, UI_SETTINGS_JSON_MAX) >= 0) {
        cJSON *parsed = cJSON_Parse(buf);
        if (cJSON_IsObject(parsed)) g_settings = parsed;
        else cJSON_Delete(parsed);
    }
    free(buf);
    if (!g_settings) g_settings = cJSON_CreateObject();
    if (!g_defaults) g_defaults = cJSON_CreateObject();
}

static cJSON *normalize_setting(const char *key, cJSON *v);

// One-time repair of stores written before the value rules above: colour settings saved
// as booleans (dmgColor: true), "true"/"false" strings, out-of-range numbers, and slider
// numbers saved for boolean settings (invertYMbl: 50, the range input's sanitised value
// the old default scrape stored) -- those go back to the default.
static int g_testfor;
static void settings_repair(void) {
    if (!g_settings) return;
    int changed = 0;
    g_testfor++; // init() checks testfor (deob-10.0.7.js:214432)
    cJSON *item = g_settings->child;
    while (item) {
        cJSON *next = item->next;
        const char *key = item->string;
        const cJSON *def = g_defaults ? cJSON_GetObjectItem(g_defaults, key) : NULL;
        if (key && cJSON_IsBool(def) && cJSON_IsNumber(item) && !(g_ranges && cJSON_GetObjectItem(g_ranges, key))) {
            printf("[ui] settings repair: %s=%g -> default\n", key, cJSON_GetNumberValue(item));
            cJSON_DeleteItemFromObject(g_settings, key);
            changed = 1;
        } else if (key) {
            cJSON *fixed = normalize_setting(key, cJSON_Duplicate(item, 1));
            if (fixed && !cJSON_Compare(fixed, item, 1)) {
                char before[64], after[64];
                ui_setting_to_string(item, before, sizeof(before));
                ui_setting_to_string(fixed, after, sizeof(after));
                printf("[ui] settings repair: %s=%s -> %s\n", key, before, after);
                cJSON_ReplaceItemInObject(g_settings, key, fixed);
                changed = 1;
            } else {
                cJSON_Delete(fixed);
            }
        }
        item = next;
    }
    g_testfor--;
    if (changed) ui_settings_save();
}

void ui_settings_collect_defaults(void) {
    if (!g_defaults) g_defaults = cJSON_CreateObject();
    ui_windows_load();

    HtmlElem *found = malloc(sizeof(HtmlElem) * UI_QUERY_MAX);
    if (!found) return;
    HtmlElem box = html_dom_create("div", NULL);
    if (!box) {
        free(found);
        return;
    }

    for (int tab = 0; tab < ui_settings_tab_count(); tab++) {
        html_dom_set_html(box, ui_settings_tab_html(tab));

        int n = html_dom_query_all(box, SLIDER_SELECTOR, found, UI_QUERY_MAX);
        for (int i = 0; i < n; i++) {
            char id[96], value[64];
            if (html_dom_get_attr(found[i], "id", id, sizeof(id)) < 0 || strncmp(id, "slid_", 5)) continue;
            // The generator wrote the setting's val into the value attribute; the live
            // .value of a range input is sanitised (invertYMbl's `false` reads back as 50).
            if (html_dom_get_attr(found[i], "value", value, sizeof(value)) < 0 &&
                html_dom_get_value(found[i], value, sizeof(value)) < 0) continue;
            cJSON_DeleteItemFromObject(g_defaults, id + 5);
            char lo_text[32], hi_text[32];
            double lo = 0.0, hi = 0.0;
            if (html_dom_get_attr(found[i], "min", lo_text, sizeof(lo_text)) >= 0 && string_is_number(lo_text, &lo) &&
                html_dom_get_attr(found[i], "max", hi_text, sizeof(hi_text)) >= 0 && string_is_number(hi_text, &hi) &&
                (lo != 0.0 || hi != 0.0)) {
                if (!g_ranges) g_ranges = cJSON_CreateObject();
                const double pair[2] = {lo, hi};
                cJSON_DeleteItemFromObject(g_ranges, id + 5);
                cJSON_AddItemToObject(g_ranges, id + 5, cJSON_CreateDoubleArray(pair, 2));
            }
            if (!strcmp(value, "true") || !strcmp(value, "false")) {
                cJSON_AddBoolToObject(g_defaults, id + 5, value[0] == 't'); // a boolean val on a "slider" (invertYMbl)
                continue;
            }
            double d;
            if (!string_is_number(value, &d)) d = strtod(value, NULL); // parseFloat
            cJSON_AddNumberToObject(g_defaults, id + 5, d);
        }

        // colour pickers: <input type=color id=slid_<key> value=<val> oninput=setSetting(...)>
        n = html_dom_query_all(box, "input[type=color][id^=slid_]", found, UI_QUERY_MAX);
        for (int i = 0; i < n; i++) {
            char id[96], value[64];
            if (html_dom_get_attr(found[i], "id", id, sizeof(id)) < 0 || strncmp(id, "slid_", 5)) continue;
            if (html_dom_get_attr(found[i], "value", value, sizeof(value)) < 0) continue;
            cJSON_DeleteItemFromObject(g_defaults, id + 5);
            cJSON_AddStringToObject(g_defaults, id + 5, value);
        }

        n = html_dom_query_all(box, CONTROL_SELECTOR, found, UI_QUERY_MAX);
        for (int i = 0; i < n; i++) {
            char key[64], value[256];
            if (!control_setting_key(found[i], key, sizeof(key))) continue;
            cJSON_DeleteItemFromObject(g_defaults, key);
            if (elem_is_checkbox(found[i])) {
                cJSON_AddBoolToObject(g_defaults, key, html_dom_get_checked(found[i]));
            } else {
                if (html_dom_get_value(found[i], value, sizeof(value)) < 0) value[0] = 0;
                cJSON_AddStringToObject(g_defaults, key, value);
            }
        }
    }

    html_dom_set_html(box, "");
    html_dom_remove(box);
    free(found);

    // v10.0.2's defaults for the settings in ui_settings_defaults.c (netRate, the phone's Display and
    // Game values, the Mobile rows): the platform's value over the captured one
    const int mobile = ui_mobile_active();
    size_t n_defaults = 0;
    const UiSettingDefault *table = ui_settings_defaults_table(&n_defaults);
    for (size_t i = 0; i < n_defaults; i++) {
        const char *text = mobile ? table[i].phone : table[i].desktop;
        cJSON_DeleteItemFromObject(g_defaults, table[i].key);
        if (table[i].kind == UI_DEFAULT_BOOL) {
            cJSON_AddBoolToObject(g_defaults, table[i].key, !strcmp(text, "true"));
        } else if (table[i].kind == UI_DEFAULT_NUMBER) {
            cJSON_AddNumberToObject(g_defaults, table[i].key, strtod(text, NULL));
        } else {
            cJSON_AddStringToObject(g_defaults, table[i].key, text);
        }
    }

    for (size_t i = 0; i < sizeof(COLOR_SETTINGS) / sizeof(COLOR_SETTINGS[0]); i++) {
        if (!COLOR_SETTINGS[i].def) continue;
        cJSON_DeleteItemFromObject(g_defaults, COLOR_SETTINGS[i].key);
        cJSON_AddStringToObject(g_defaults, COLOR_SETTINGS[i].key, COLOR_SETTINGS[i].def);
    }
    // Krunker Strike: FRVR 1.37.2's input / view defaults (strike_rules.h settings): fov 70 / fpsFOV 65
    // (config.fov 50 + 20 / + 15; v10 100 / 95), and the mobile Auto Fire / Aim Assist switches (on)
    // the v10 page does not have.
    const StrikeRules *strike = flavor_current()->rules;
    for (size_t i = 0; strike && i < strike->setting_count; i++) {
        const StrikeSetting *st = &strike->settings[i];
        const cJSON *had = cJSON_GetObjectItem(g_defaults, st->key);
        const int as_bool = had ? cJSON_IsBool(had) : (st->min == 0.0 && st->max == 0.0);
        cJSON_DeleteItemFromObject(g_defaults, st->key);
        if (as_bool) cJSON_AddBoolToObject(g_defaults, st->key, st->val != 0.0);
        else cJSON_AddNumberToObject(g_defaults, st->key, st->val);
    }
    settings_repair();
}

// ---------------------------------------------------------------- lookups

int ui_settings_loaded(void) {
    return g_settings != NULL;
}

const cJSON *ui_setting_saved(const char *key) {
    return g_settings ? cJSON_GetObjectItem(g_settings, key) : NULL;
}

const cJSON *ui_setting_value(const char *key) {
    if (key && !strcmp(key, "lang")) { // settings.list.lang.val = i18n.locale (krk_lang owns it)
        static cJSON *lang;
        if (!lang) lang = cJSON_CreateString("en");
        if (lang) cJSON_SetValuestring(lang, i18n_locale());
        return lang;
    }
    const cJSON *v = ui_setting_saved(key);
    if (v) return v;
    return g_defaults ? cJSON_GetObjectItem(g_defaults, key) : NULL;
}

int ui_setting_number(const char *key, double *out) {
    const cJSON *v = ui_setting_value(key);
    if (cJSON_IsNumber(v)) {
        if (out) *out = cJSON_GetNumberValue(v);
        return 1;
    }
    // parseFloat(settingValue(key)) on a numeric string
    if (cJSON_IsString(v)) return string_is_number(cJSON_GetStringValue(v), out);
    return 0;
}

int ui_setting_is_false(const char *key) {
    const cJSON *v = ui_setting_value(key);
    return cJSON_IsFalse(v);
}

// ---------------------------------------------------------------- set / apply

static void sync_controls(const char *key, const char *value) {
    // keep the slider and its number box in sync (Krunker does this in setSetting too)
    char id[96], current[64];
    snprintf(id, sizeof(id), "slid_%s", key);
    HtmlElem slider = html_dom_by_id(id);
    if (slider && (html_dom_get_value(slider, current, sizeof(current)) < 0 || strcmp(current, value))) html_dom_set_value(slider, value);
    snprintf(id, sizeof(id), "slid_input_%s", key);
    HtmlElem box = html_dom_by_id(id);
    if (box && (html_dom_get_value(box, current, sizeof(current)) < 0 || strcmp(current, value))) html_dom_set_value(box, value);
}

// g.isHexColor
static int is_hex_color(const char *s) {
    if (!s || s[0] != '#') return 0;
    const size_t n = strlen(s + 1);
    if (n != 3 && n != 6) return 0;
    for (size_t i = 1; i <= n; i++) {
        if (!isxdigit((unsigned char) s[i])) return 0;
    }
    return 1;
}

static int color_setting(const char *key) {
    for (size_t i = 0; i < sizeof(COLOR_SETTINGS) / sizeof(COLOR_SETTINGS[0]); i++) {
        if (!strcmp(COLOR_SETTINGS[i].key, key)) return 1;
    }
    return 0;
}

// ---------------------------------------------------------------- per-weapon settings
// v10 SETTINGS.init (v10.js:207505) clones every `perWep` (viewmodel) and `perWepG` (gameplay) setting
// once per weapon as "<key>_<weapon id>", with the setting's own default and range. With vmSetts /
// gpSetts on "Per Weapon" (1), the held weapon reads its clone (RENDER.getPlayerWeaponId, v10.js:199009;
// CONTROLS.getSetByWep, v10.js:202383), every other time the setting itself. toggleADS is perWep too
// (deob-10.0.7.js:213449-213460: CONTROLS.toggleADS[weapon + 1], read by the aim key, ui_controls.c).
static const char *const PER_WEP[] = {"fov", "fpsFOV", "weaponBob", "weaponLean", "weaponRot", "weaponOffX", "weaponOffY",
                                      "weaponOffZ", "weaponADSOffY", "weapSwapY", "weapReloadY", "adsFovMlt", "toggleADS",
                                      "aimAnim", "hideADS"};
static const char *const PER_WEP_G[] = {"sensitivityX", "sensitivityY", "aimSensitivityX", "aimSensitivityY", "scrollDir", "invertY"};
static int g_curr_wep; // windows[0].currWep: the weapon the window's Per Weapon rows edit

// 1 = viewmodel (vmSetts), 2 = gameplay (gpSetts), 0 = not a per-weapon setting
static int per_weapon_group(const char *key) {
    for (size_t i = 0; i < sizeof(PER_WEP) / sizeof(PER_WEP[0]); i++) if (!strcmp(PER_WEP[i], key)) return 1;
    for (size_t i = 0; i < sizeof(PER_WEP_G) / sizeof(PER_WEP_G[0]); i++) if (!strcmp(PER_WEP_G[i], key)) return 2;
    return 0;
}

// "<key>_<id>" of a per-weapon setting: the setting's own key (defaults, range, colour rule); else `key`.
static const char *base_key(const char *key, char *buf, const size_t n) {
    const char *us = key ? strrchr(key, '_') : NULL;
    if (!us || !us[1] || (size_t) (us - key) >= n) return key;
    for (const char *c = us + 1; *c; c++) if (!isdigit((unsigned char) *c)) return key;
    memcpy(buf, key, (size_t) (us - key));
    buf[us - key] = 0;
    return per_weapon_group(buf) ? buf : key;
}

int ui_setting_weapon_mode(const int gameplay) {
    double v = 0.0;
    return ui_setting_number(gameplay ? "gpSetts" : "vmSetts", &v) && (int) v == 1;
}

int ui_setting_weapon_value(const char *key, const int weapon, double *out) {
    const int group = key ? per_weapon_group(key) : 0;
    if (!group || weapon < 0 || !ui_setting_weapon_mode(group == 2)) return 0;
    char clone[96];
    snprintf(clone, sizeof(clone), "%s_%d", key, weapon);
    const cJSON *v = ui_setting_saved(clone);
    if (!v && g_defaults) v = cJSON_GetObjectItem(g_defaults, key); // the clone's val: the setting's default
    if (cJSON_IsBool(v)) *out = cJSON_IsTrue(v) ? 1.0 : 0.0;
    else if (cJSON_IsNumber(v)) *out = cJSON_GetNumberValue(v);
    else if (!(cJSON_IsString(v) && string_is_number(cJSON_GetStringValue(v), out))) return 0;
    return 1;
}

float ui_setting_weapon_float(const char *key, const int weapon, const float fallback) {
    double v;
    return ui_setting_weapon_value(key, weapon, &v) ? (float) v : fallback;
}

static cJSON *default_copy(const char *key) {
    char buf[96];
    key = base_key(key, buf, sizeof(buf));
    const cJSON *def = g_defaults ? cJSON_GetObjectItem(g_defaults, key) : NULL;
    return def ? cJSON_Duplicate(def, 1) : NULL;
}

// The value rules of v3.1.1's settings.set() (134.js), so every stored value has the
// type and value the real client keeps in settings.list[key].val:
//   "false"/"true" -> booleans, "undefined" -> default; colour settings that are not a
//   hex colour -> default; settings with min/max -> Math.min(max, Math.max(min, +G)).
// v10.0.7's set() / init() (deob-10.0.7.js:214431-214445) adds: every string loses its < and >;
// an `img` setting whose value does not match /\.(jpg|jpeg|png|gif|webp|ico)/ goes back to its
// default; `str` and `img` settings lose their quotes; `testfor` (aspectRatio's
// /^[-]?\d*x[-]?\d*$/) is checked by init() and by import (set()'s fourth argument: g_testfor).
// Takes ownership of `v`, returns the value to store.
static const char *const IMG_SETTINGS[] = {"crosshairImage", "crosshairImageM", "customHitmarker", "customAmmo", "customKills",
                                           "customDeaths", "customStreak", "customDamage", "customGameOverlay"};
static const char *const STR_SETTINGS[] = {"endMessage"};
// g_testfor (declared above settings_repair) > 0: set() with its testfor argument (settings.import, init)

static int key_in(const char *key, const char *const *list, const size_t n) {
    for (size_t i = 0; i < n; i++) if (!strcmp(list[i], key)) return 1;
    return 0;
}

// String.replace(re, "") of every character in `drop`
static void strip_chars(cJSON *v, const char *drop) {
    const char *str = cJSON_GetStringValue(v);
    if (!str || !strpbrk(str, drop)) return;
    char *out = malloc(strlen(str) + 1);
    if (!out) return;
    size_t k = 0;
    for (const char *c = str; *c; c++) if (!strchr(drop, *c)) out[k++] = *c;
    out[k] = 0;
    cJSON_SetValuestring(v, out);
    free(out);
}

static cJSON *normalize_setting(const char *key, cJSON *v) {
    if (!v) return v;
    char base_buf[96];
    const char *bkey = base_key(key, base_buf, sizeof(base_buf));
    if (cJSON_IsString(v)) strip_chars(v, "<>"); // val.replace(/[><]/g, "")
    if (cJSON_IsString(v)) {
        const char *str = cJSON_GetStringValue(v);
        cJSON *fixed = !strcmp(str, "false") ? cJSON_CreateFalse()
            : !strcmp(str, "true") ? cJSON_CreateTrue()
            : !strcmp(str, "undefined") ? default_copy(key) : NULL;
        if (fixed) {
            cJSON_Delete(v);
            v = fixed;
        }
    }
    const int img = key_in(bkey, IMG_SETTINGS, sizeof(IMG_SETTINGS) / sizeof(IMG_SETTINGS[0]));
    char text[64];
    ui_setting_to_string(v, text, sizeof(text));
    const int bad_aspect = g_testfor && !strcmp(bkey, "aspectRatio") && !settings_rule_aspect_ok(text);
    const int bad_img = img && !settings_rule_img_ok(cJSON_IsString(v) ? cJSON_GetStringValue(v) : text);
    if (bad_aspect || bad_img) {
        cJSON *def = default_copy(key);
        if (def) {
            cJSON_Delete(v);
            v = def;
        }
    }
    if (cJSON_IsString(v) && (img || key_in(bkey, STR_SETTINGS, sizeof(STR_SETTINGS) / sizeof(STR_SETTINGS[0]))))
        strip_chars(v, "'\"");
    if (color_setting(key) && !(cJSON_IsString(v) && is_hex_color(cJSON_GetStringValue(v)))) {
        cJSON *def = default_copy(key);
        if (def) {
            cJSON_Delete(v);
            v = def;
        }
    }
    char base[96];
    const cJSON *range = g_ranges ? cJSON_GetObjectItem(g_ranges, base_key(key, base, sizeof(base))) : NULL;
    if (cJSON_IsArray(range) && cJSON_GetArraySize(range) == 2) {
        double d = NAN;
        if (cJSON_IsNumber(v)) d = cJSON_GetNumberValue(v);
        else if (cJSON_IsBool(v)) d = cJSON_IsTrue(v) ? 1.0 : 0.0;            // +true
        else if (cJSON_IsString(v)) {
            const char *str = cJSON_GetStringValue(v);
            if (!*str) d = 0.0;                                             // +""
            else if (!string_is_number(str, &d)) d = NAN;
        }
        if (isnan(d)) { // Math.min(max, NaN) = NaN: keep the default rather than store NaN
            cJSON *def = default_copy(key);
            if (def) {
                cJSON_Delete(v);
                return def;
            }
            return v;
        }
        const double lo = cJSON_GetNumberValue(cJSON_GetArrayItem(range, 0));
        const double hi = cJSON_GetNumberValue(cJSON_GetArrayItem(range, 1));
        d = fmin(hi, fmax(lo, d));
        cJSON_Delete(v);
        v = cJSON_CreateNumber(d);
    }
    return v;
}

// settings.list[key].hide of a crosshair row by the current crosshairSho / crosshairShoM; -1 none of those
static int crosshair_row_hidden(const char *key) {
    double t = 1.0, m = 3.0; // the settings' val
    ui_setting_number("crosshairSho", &t);
    ui_setting_number("crosshairShoM", &m);
    return settings_rule_crosshair_hidden(key, (int) t, (int) m);
}

// crosshairSho / crosshairShoM set() (deob-10.0.7.js:211866-211890, :212126-212150; init calls them too):
// every dependent row's "<key>_div" display:none / block on the page
static void sync_crosshair_rows(void) {
    size_t n = 0;
    const char *const *rows = settings_rule_crosshair_rows(&n);
    for (size_t i = 0; i < n; i++) {
        char id[64];
        snprintf(id, sizeof(id), "%s_div", rows[i]);
        const HtmlElem el = html_dom_by_id(id);
        if (el) html_dom_set_style(el, "display", crosshair_row_hidden(rows[i]) == 1 ? "none" : "block");
    }
}

// Store an already-coerced value, forward it and sync the page (setSetting's tail).
static void store_setting(const char *key, cJSON *value) {
    if (!g_settings) ui_settings_load();
    value = normalize_setting(key, value);
    if (!value) return;
    cJSON_DeleteItemFromObject(g_settings, key);
    cJSON_AddItemToObject(g_settings, key, value);
    ui_settings_save();

    char text[256];
    ui_setting_to_string(value, text, sizeof(text));
    client_apply_setting(menu_ui()->client, key, text);
    sync_controls(key, text);
    if (!strcmp(key, "scaleUI") || !strcmp(key, "uiScaling")) menu_scale_base();
    if (!strcmp(key, "vmSetts") || !strcmp(key, "gpSetts")) menu_rerender_if_open(1); // set(): updateWindow(1)
    if (!strcmp(key, "crosshairSho") || !strcmp(key, "crosshairShoM")) sync_crosshair_rows();
    if (!strcmp(key, SEEK_SERVERS_KEY)) v10_menu_sources_changed(); // Server Type: Popular Now / Live Streams follow it at once
}

// coerce(): numeric strings become numbers when the default is a number.
static cJSON *coerce_string(const char *key, const char *value) {
    double d;
    char base[96];
    const cJSON *def = g_defaults ? cJSON_GetObjectItem(g_defaults, base_key(key, base, sizeof(base))) : NULL;
    if (cJSON_IsNumber(def) && string_is_number(value, &d)) return cJSON_CreateNumber(d);
    return cJSON_CreateString(value ? value : "");
}

static void preset_to_custom(const char *key, int show);

void ui_settings_set_string(const char *key, const char *value) {
    if (!key || !*key) return;
    store_setting(key, coerce_string(key, value));
}

void ui_settings_user_changed(const char *key) {
    preset_to_custom(key, 1);
}

void ui_settings_set(const char *key, const HtmlArg *value) {
    if (!key || !*key) return;
    cJSON *v;
    if (!value) v = cJSON_CreateString("");
    else switch (value->kind) {
        case HTML_ARG_NUM: v = cJSON_CreateNumber(value->num); break;
        case HTML_ARG_BOOL: v = cJSON_CreateBool(value->num != 0.0); break;
        case HTML_ARG_STR: v = coerce_string(key, value->str ? value->str : ""); break;
        default: v = cJSON_CreateString(""); break; // this.value/this.checked are resolved by the caller
    }
    store_setting(key, v);
}

void ui_settings_reset(void) {
    cJSON_Delete(g_settings);
    g_settings = cJSON_CreateObject();
    ui_settings_save();
    const cJSON *item;
    cJSON_ArrayForEach(item, g_defaults) {
        char text[256];
        ui_setting_to_string(item, text, sizeof(text));
        client_apply_setting(menu_ui()->client, item->string, text);
    }
    menu_scale_base();
    menu_rerender_if_open(1);
}

// settings.export(): every setting whose value differs from its default, as JSON, handed
// to downloadFile("settings.txt", ...). Natively the "download" is ./settings.txt.
// exportSettings(true): the settings text (changed values + controls), malloc'd; NULL on failure.
// The localStorage lists of customizeExport() / settings.import's `customize` block. v10's reticle key is
// krk_custRet; KrunkNative's reticle picker (ui_loadout.c) keeps them under krk_custRets.
#define CUSTOMIZE_RETICLES_KEY "krk_custRets"
#define CUSTOMIZE_SCOPES_KEY "krk_custScps"
#define CUSTOMIZE_IMAGES_KEY "krk_custImgs"
#define CUSTOMIZE_FAVORITES_KEY "krk_favList"
#define CUSTOMIZE_LOADOUTS_KEY "krk_loadouts"
#define CUSTOMIZE_STORE_MAX (256 * 1024)

static cJSON *storage_json(const char *key) {
    char *buf = malloc(CUSTOMIZE_STORE_MAX);
    cJSON *v = NULL;
    if (buf && html_storage_get(key, buf, CUSTOMIZE_STORE_MAX) >= 0 && buf[0]) v = cJSON_Parse(buf);
    free(buf);
    return v;
}

static void storage_set_json(const char *key, const cJSON *v) {
    char *text = cJSON_PrintUnformatted(v);
    if (text) html_storage_set(key, text);
    free(text);
}

// customizeExport() (deob-10.0.7.js:217209-217219): the custom reticles, scopes, images and favourites
// when non-empty, krk_loadouts when it has a key; NULL when there is nothing
static cJSON *customize_export(void) {
    static const struct { const char *name, *key; } LISTS[] = {
        {"reticles", CUSTOMIZE_RETICLES_KEY}, {"scopes", CUSTOMIZE_SCOPES_KEY},
        {"images", CUSTOMIZE_IMAGES_KEY}, {"favorites", CUSTOMIZE_FAVORITES_KEY},
    };
    cJSON *out = cJSON_CreateObject();
    for (size_t i = 0; i < sizeof(LISTS) / sizeof(LISTS[0]); i++) {
        cJSON *list = storage_json(LISTS[i].key);
        if (cJSON_IsArray(list) && cJSON_GetArraySize(list) > 0) cJSON_AddItemToObject(out, LISTS[i].name, list);
        else cJSON_Delete(list);
    }
    cJSON *loadouts = storage_json(CUSTOMIZE_LOADOUTS_KEY);
    if (cJSON_IsObject(loadouts) && loadouts->child) cJSON_AddItemToObject(out, "loadouts", loadouts);
    else cJSON_Delete(loadouts);
    if (!out->child) {
        cJSON_Delete(out);
        return NULL;
    }
    return out;
}

// JS truthiness of a JSON value
static int json_truthy(const cJSON *v) {
    if (!v || cJSON_IsNull(v) || cJSON_IsFalse(v)) return 0;
    if (cJSON_IsNumber(v)) return cJSON_GetNumberValue(v) != 0.0 && !isnan(cJSON_GetNumberValue(v));
    if (cJSON_IsString(v)) return cJSON_GetStringValue(v)[0] != 0;
    return 1;
}

// settings.import's customize block (deob-10.0.7.js:214502-214508): windows[2].import(loadouts) (its keys
// cleaned, falsy entries dropped, :218587-218595), setCustomRets / setCustomScopes / setCustomImages /
// updateFavList(list, true): each saved as given
static void customize_import(const cJSON *c) {
    if (!cJSON_IsObject(c)) return;
    const cJSON *loadouts = cJSON_GetObjectItem(c, "loadouts");
    if (json_truthy(loadouts)) {
        cJSON *clean = cJSON_CreateObject();
        const cJSON *item;
        int index = 0;
        cJSON_ArrayForEach(item, loadouts) {
            char raw[24], key[128];
            snprintf(raw, sizeof(raw), "%d", index++);
            settings_rule_loadout_key(item->string ? item->string : raw, key, sizeof(key));
            if (!json_truthy(item)) continue;
            cJSON_DeleteItemFromObject(clean, key);
            cJSON_AddItemToObject(clean, key, cJSON_Duplicate(item, 1));
        }
        storage_set_json(CUSTOMIZE_LOADOUTS_KEY, clean);
        cJSON_Delete(clean);
    }
    static const struct { const char *name, *key; } LISTS[] = {
        {"reticles", CUSTOMIZE_RETICLES_KEY}, {"scopes", CUSTOMIZE_SCOPES_KEY},
        {"images", CUSTOMIZE_IMAGES_KEY}, {"favorites", CUSTOMIZE_FAVORITES_KEY},
    };
    for (size_t i = 0; i < sizeof(LISTS) / sizeof(LISTS[0]); i++) {
        const cJSON *list = cJSON_GetObjectItem(c, LISTS[i].name);
        if (json_truthy(list)) storage_set_json(LISTS[i].key, list);
    }
    if (json_truthy(cJSON_GetObjectItem(c, "images"))) image_collection_reload(); // the popup reads storage again
    if (json_truthy(cJSON_GetObjectItem(c, "favorites"))) ui_loadout_fav_reload(); // updateFavList(favorites)
}

char *ui_settings_export_text(void) {
    cJSON *out = cJSON_CreateObject();
    const cJSON *item;
    cJSON_ArrayForEach(item, g_settings) {
        char base[96];
        // a per-weapon clone's def is its setting's (deob-10.0.7.js:214417)
        const cJSON *def = item->string ? cJSON_GetObjectItem(g_defaults, base_key(item->string, base, sizeof(base))) : NULL;
        if (item->string && (!def || !cJSON_Compare(item, def, 1))) cJSON_AddItemToObject(out, item->string, cJSON_Duplicate(item, 1));
    }
    cJSON *controls = ui_controls_export_json(); // G.controls = CONTROLS.export() when non-empty
    if (controls) cJSON_AddItemToObject(out, "controls", controls);
    cJSON *customize = customize_export(); // G.customize = customizeExport() when non-empty
    if (customize) cJSON_AddItemToObject(out, "customize", customize);
    char *text = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    return text;
}

void ui_settings_export(void) {
    char *text = ui_settings_export_text();
    if (!text) return;
#ifdef __EMSCRIPTEN__
    EM_ASM({
        var a = document.createElement('a');
        a.href = URL.createObjectURL(new Blob([UTF8ToString($0)], {type: 'text/plain'}));
        a.download = 'settings.txt';
        a.click();
    }, text);
#else
    // a browser download lands in the downloads folder: $XDG_DOWNLOAD_DIR, else
    // ~/Downloads (%USERPROFILE%\\Downloads), else the working directory
    char path[1024];
    const char *dir = getenv("XDG_DOWNLOAD_DIR");
    const char *home = getenv("HOME");
#ifdef _WIN32
    if (!home || !*home) home = getenv("USERPROFILE");
#endif
    if (dir && *dir) snprintf(path, sizeof(path), "%s/settings.txt", dir);
    else if (home && *home) snprintf(path, sizeof(path), "%s/Downloads/settings.txt", home);
    else snprintf(path, sizeof(path), "settings.txt");
    FILE *f = fopen(path, "wb");
    if (!f) {
        snprintf(path, sizeof(path), "settings.txt");
        f = fopen(path, "wb");
    }
    if (f) {
        fputs(text, f);
        fclose(f);
    }
    menu_log("exportSettings: %s %s: %s", f ? "wrote" : "could not write", path, text);
#endif
    free(text);
}

// ---------------------------------------------------------------- presets / reset / import

// settings.list[key].pro / .perf of v7.1.4 (src/libs/settings.js): the Pro and Performance
// presets set these, every other setting gets its default. Values are JSON; NULL = the
// preset has no value (default). The pro_* image is the file the site serves at its root
// (ui/pro_crosshair.png); the value is Krunker's URL (UTILS.assetsUrl("pro_crosshair.png")).
typedef struct {
    const char *key, *pro, *perf;
} SettingPreset;

static const SettingPreset PRESETS[] = {
    {"resolution", "1", "0.4"}, {"aspectRatio", "\"1280x1024\"", NULL}, {"antiAlias", "false", "false"},
    {"lowSpec", NULL, "true"}, {"noTex", NULL, "true"}, {"mapDet", NULL, "false"}, {"particles", "false", "false"},
    {"shadows", "false", "false"}, {"softShad", "false", "false"}, {"highResShad", "false", "false"},
    {"shadowsDynamic", "false", "false"}, {"ambientShading", "false", "false"}, {"showTrails", "false", "false"},
    {"yourTrails", NULL, "false"}, {"muzzleFlash", "false", "false"}, {"bulletCasings", "false", "false"},
    {"impactHoles", "false", "false"}, {"textureAnim", NULL, "false"}, {"objectAnim", NULL, "false"},
    {"screenShake", NULL, "false"}, {"weaponShine", NULL, "false"}, {"lighting", NULL, "0"}, {"scaleUI", NULL, "1"},
    {"dynamicHP", NULL, "false"}, {"showHitInd", "false", "false"}, {"deathMarkers", NULL, "false"},
    {"showDMG", "false", "false"}, {"dmgScale", "0.5", NULL}, {"showDeaths", "true", NULL}, {"showStreak", "true", NULL},
    {"showFPS", "true", "false"}, {"showMedals", NULL, "false"}, {"playMedals", NULL, "false"}, {"medalSat", NULL, "1"},
    {"showUnboxings", "false", NULL}, {"crosshairSho", "4", NULL},
    {"crosshairImage", "\"https://assets.krunker.io/pro_crosshair.png\"", NULL}, {"crosshairAlways", "true", NULL},
    {"crosshairShoM", "4", NULL}, {"crosshairAlwaysM", "true", NULL}, {"aimSensitivityX", "0.69", NULL},
    {"aimSensitivityY", "0.69", NULL}, {"sound", "0.1", "0.1"}, {"micVolume", "0", NULL}, {"voiceVolume", "0", NULL},
    {"fov", "110", NULL}, {"fpsFOV", "105", NULL}, {"weaponBob", "0.2", "0"}, {"weaponLean", "2", "0"},
    {"weaponRot", "0", NULL}, {"weaponOffX", "1.4", NULL}, {"weaponOffY", "2", NULL}, {"weaponOffZ", "1.5", NULL},
    {"aimAnim", NULL, "false"}, {"hideADS", "true", "true"}, {"showSpdLines", NULL, "0"}, {"scoreScale", "0.6", NULL},
    {"scoreOffY", "2.5", NULL}, {"saturationn", NULL, "1"}, {"menuSaturation", "1", NULL}, {"feedLimit", "4", NULL},
    {"bulletTracers", NULL, "false"}, {"scopeBorders", "true", NULL}, {"useDamageOverlay", "false", "false"},
    // v10.0.2's new settings with a pro / perf value
    {"webgpu", "false", "false"}, {"noPaintAnim", NULL, "true"}, {"showFindings", "false", NULL}, {"killFx", "false", "true"},
    // v10.0.3's Disable Video Skins: perf true, no pro value (deob-10.0.3.js:237521-237536). The value reaches
    // client_render_settings()->no_video_skins (ui_render_settings.c), which switches the skin videos off (skin_video.h).
    {"noVideoSkins", NULL, "true"},
};

// KrunkNative addition: two quality presets after v10's four (doc/v7/decisions.md "Settings presets"):
//   4 "Beautiful"  the highest quality of Krunker's own settings, ray tracing off (rtMode 0, rtPreset Custom:
//                  the frame is Krunker's, doc/raytracing.md)
//   5 "Ray Traced" Beautiful plus every row of the Render tab's Ray Tracing folder (ui_client_settings.c,
//                  Box Office-only) at its maximum: rtMode 3 (Shadows + AO + Reflections), 100 % resolution,
//                  8 samples, the denoiser, the softest sun (2 degrees), light shadows, TAA, sun shafts, bloom,
//                  the physical sky, High sharpening and the Cinematic look (rtPreset 1; it keeps these rows,
//                  client_render_settings() in ui_render_settings.c)
// Each is a .setSugBox2 after Performance and an option of #settingsPreset (sync_preset_boxes /
// sync_preset_select; a phone has v10's four presets only). Like Pro / Performance a preset sets its keys
// and every other setting to its default, and it persists the same way (preIndex = 4 / 5; leaving Custom
// saves krk_customPre, going back to Custom restores it). The Ray Tracing rows are generated, not scraped,
// so they are not in g_defaults: listing them here (RT_MAX) is what makes each_setting visit them, so that
// Beautiful, Default, Pro and Performance reset them to their defaults (ray tracing off) instead of
// keeping the player's values. These tables are the one place the presets' values live.
//
// QUALITY: the top of what v7's settings list offers (settings.js), checked against what KrunkNative
// renders (render_settings.h):
//   resolution 1        the scene FBO at the window's own size (dpr x 1 on the web): the
//                       slider goes to 2 (supersampling), but the user asked for 1.0 (2x
//                       costs four times the fill rate for little gain); antiAlias smooths
//                       the edges
//   antiAlias           MSAA on the scene FBO
//   postProcessing      on (the map's post shaders)
//   shadows, highResShad  sun shadow map, 4096 instead of 1024 (shadow.c)
//   softShad, shadowsDynamic  v7's best shadow flags; not ported yet (shadow.c), set so they
//                       apply once they land
//   lighting 3          "Physical": MeshStandardMaterial (GGX + rect-area lights, basic.frag);
//                       v7's default is 1 (Normal)
//   reflection 6        2048 px ocean mirror (v7 options 1..6 = 32..2048; ocean.c, next map)
//   particlesDist 1000  slider max: particles and impacts drawn at any distance (vfx.c)
//   renderDist 100      slider max: camera far = 6000
//   weaponShine, sniperFlap  v7's quality extras (viewmodel flags)
//   updateRate 0        no frame cap; mapDet/ambientShading/textureAnim/objectAnim/particles/
//                       explosions/trails/muzzle flash/tracers/casings/impact holes/damage
//                       overlay on, noTex/lowSpec off
// Kept at v7's defaults on purpose: fov/fpsFOV (100 / 90; wide FOVs stretch the edges),
// screenShake, showSpdLines, aspectRatio (window), saturationn/hue/vignette/menu filters
// (colour grading is taste, the defaults are the maps' intended colours), HUD/viewmodel,
// and the KrunkNative-only vsync/windowMode (device choices, not quality).
typedef struct {
    const char *key, *value;
} KnPresetValue;

static const KnPresetValue QUALITY[] = {
    {"resolution", "1"}, {"updateRate", "0"}, {"antiAlias", "true"}, {"postProcessing", "true"},
    {"lowSpec", "false"}, {"noTex", "false"}, {"mapDet", "true"}, {"particles", "true"},
    {"particlesDist", "1000"}, {"renderDist", "100"}, {"reflection", "6"}, {"shadows", "true"},
    {"softShad", "true"}, {"highResShad", "true"}, {"shadowsDynamic", "true"}, {"ambientShading", "true"},
    {"showTrails", "true"}, {"yourTrails", "true"}, {"muzzleFlash", "true"}, {"bulletTracers", "true"},
    {"sniperFlap", "true"}, {"textureAnim", "true"}, {"objectAnim", "true"}, {"weaponShine", "true"},
    {"lighting", "3"}, {"useDamageOverlay", "true"}, {"bulletCasings", "true"}, {"impactHoles", "true"},
    {"showExplo", "true"},
};
// Ray tracing off: Krunker's own frame (every rt* row in ui_client_settings.c reset to its default/off value)
static const KnPresetValue RT_OFF[] = {
    {"rtMode", "0"}, {"rtScale", "0.5"}, {"rtSamples", "2"}, {"rtDenoise", "true"},
    {"rtSunRadius", "0.5"}, {"rtLocalLights", "false"}, {"rtTaa", "false"}, {"rtShafts", "false"},
    {"rtBloom", "false"}, {"rtSky", "false"}, {"rtSharpen", "0"}, {"rtPreset", "0"},
};
// Every Ray Tracing row at its maximum (the option tables of ui_client_settings.c: RT_MODES, RT_SCALES,
// RT_SAMPLES, RT_SUN_RADII, RT_SHARPEN_LEVELS, RT_PRESETS)
static const KnPresetValue RT_MAX[] = {
    {"rtMode", "3"}, {"rtScale", "1"}, {"rtSamples", "8"}, {"rtDenoise", "true"}, {"rtSunRadius", "2"},
    {"rtLocalLights", "true"}, {"rtTaa", "true"}, {"rtShafts", "true"}, {"rtBloom", "true"}, {"rtSky", "true"},
    {"rtSharpen", "3"}, {"rtPreset", "1"},
};

typedef struct {
    const char *name_key, *name, *info_key, *info; // I18N of the box / option and its tooltip
    const KnPresetValue *tables[2];
    size_t counts[2];
} KnPreset;

#define PRESET_KN_BASE 4 // preIndex of the first KN preset (v10: 0 Default, 1 Pro, 2 Custom, 3 Performance)
// The strings of the table below, for tools/i18n-import/i18n_lint.py:
//   I18N("kn.settings.preset.beautiful", "Beautiful")  I18N("kn.settings.preset.beautifulInfo", "Highest graphics quality, no ray tracing")
//   I18N("kn.settings.preset.raytraced", "Ray Traced")  I18N("kn.settings.preset.raytracedInfo", "Beautiful plus every ray tracing setting at its maximum")
static const KnPreset KN_PRESETS[] = {
    {"kn.settings.preset.beautiful", "Beautiful", "kn.settings.preset.beautifulInfo", "Highest graphics quality, no ray tracing",
     {QUALITY, RT_OFF}, {sizeof(QUALITY) / sizeof(QUALITY[0]), sizeof(RT_OFF) / sizeof(RT_OFF[0])}},
    {"kn.settings.preset.raytraced", "Ray Traced", "kn.settings.preset.raytracedInfo", "Beautiful plus every ray tracing setting at its maximum",
     {QUALITY, RT_MAX}, {sizeof(QUALITY) / sizeof(QUALITY[0]), sizeof(RT_MAX) / sizeof(RT_MAX[0])}},
};
#define PRESET_KN_COUNT ((int) (sizeof(KN_PRESETS) / sizeof(KN_PRESETS[0])))

static int is_kn_preset(const int index) {
    return index >= PRESET_KN_BASE && index < PRESET_KN_BASE + PRESET_KN_COUNT;
}

// The value a KN preset gives `key` (JSON text), NULL = the default.
static const char *kn_preset_value(const int index, const char *key) {
    if (!is_kn_preset(index)) return NULL;
    const KnPreset *p = &KN_PRESETS[index - PRESET_KN_BASE];
    for (size_t t = 0; t < 2; t++) {
        for (size_t i = 0; i < p->counts[t]; i++) {
            if (!strcmp(p->tables[t][i].key, key)) return p->tables[t][i].value;
        }
    }
    return NULL;
}

// 1 when some KN preset sets `key` (a setting the presets know even when the page does not)
static int kn_preset_key(const char *key) {
    for (int i = 0; i < PRESET_KN_COUNT; i++) {
        if (kn_preset_value(PRESET_KN_BASE + i, key)) return 1;
    }
    return 0;
}

// Off/default JSON literal for KN-only high-fidelity keys (not listed in v10's scraped g_defaults or PRESETS).
static const char *kn_preset_default_value(const char *key) {
    for (size_t i = 0; i < sizeof(RT_OFF) / sizeof(RT_OFF[0]); i++) {
        if (!strcmp(RT_OFF[i].key, key)) return RT_OFF[i].value;
    }
    return NULL;
}

static const SettingPreset *preset_for(const char *key) {
    for (size_t i = 0; i < sizeof(PRESETS) / sizeof(PRESETS[0]); i++) {
        if (!strcmp(PRESETS[i].key, key)) return &PRESETS[i];
    }
    return NULL;
}

// JS `a != b` for the value kinds the store holds (numbers vs numeric strings, bools).
static int loose_equal(const cJSON *a, const cJSON *b) {
    if (!a || !b) return a == b;
    char sa[256], sb[256];
    ui_setting_to_string(a, sa, sizeof(sa));
    ui_setting_to_string(b, sb, sizeof(sb));
    double da, db;
    if (string_is_number(sa, &da) && string_is_number(sb, &db)) return da == db;
    return !strcmp(sa, sb);
}

static void batch_set(const char *key, const cJSON *value) {
    if (key && value) store_setting(key, cJSON_Duplicate(value, 1));
}

// settings.list: every setting the page knows (scraped defaults) plus the preset keys.
typedef void (*SettingVisit)(const char *key, const cJSON *def, void *user);
static void each_setting(SettingVisit fn, void *user) {
    const cJSON *item;
    cJSON_ArrayForEach(item, g_defaults) fn(item->string, item, user);
    for (size_t i = 0; i < sizeof(PRESETS) / sizeof(PRESETS[0]); i++) {
        if (!cJSON_GetObjectItem(g_defaults, PRESETS[i].key)) fn(PRESETS[i].key, NULL, user);
    }
    for (int p = 0; p < PRESET_KN_COUNT; p++) {
        const KnPreset *kp = &KN_PRESETS[p];
        for (size_t t = 0; t < 2; t++) {
            for (size_t i = 0; i < kp->counts[t]; i++) {
                const char *key = kp->tables[t][i].key;
                if (cJSON_GetObjectItem(g_defaults, key) || preset_for(key)) continue;
                // once: a key of several KN tables (rtMode in RT_OFF and RT_MAX) is visited on its first table
                int seen = 0;
                for (int q = 0; q <= p && !seen; q++) {
                    const KnPreset *kq = &KN_PRESETS[q];
                    for (size_t u = 0; u < 2 && !seen; u++) {
                        const size_t end = (q == p && u == t) ? i : kq->counts[u];
                        for (size_t j = 0; j < end; j++) {
                            if (!strcmp(kq->tables[u][j].key, key)) { seen = 1; break; }
                        }
                    }
                }
                if (!seen) fn(key, NULL, user);
            }
        }
    }
}

static int preset_index(void) {
    char buf[16];
    if (html_storage_get("preIndex", buf, sizeof(buf)) < 0 || !buf[0]) return 2; // getSavedVal("preIndex") || 2
    return atoi(buf);
}

// set()'s tail `noPre || selectSettingPre(2, true)` (deob-10.0.7.js:214445): a setting of settings.list
// changed by anything but a preset (the window, a key bind, import, Apply To All; a mod's settings.txt passes noPre)
// makes the preset Custom, without restoring krk_customPre (hk = true), saves preIndex and redraws the
// settings window (showWindow(1, true), deob-10.0.7.js:216584-216620). Krunker Strike has no presets.
// KrunkNative's own programmatic writes (seek prefs, windowMode, scenarios) call ui_settings_set without
// it; the player's paths call ui_settings_user_changed. As in v10, showWindow(1, true) also opens a closed
// Settings window (a key bind's flip, KrunkScript), rather than only redrawing an open one.
static void preset_to_custom(const char *key, const int show) {
    if (flavor_current()->rules || !key) return;
    char buf[96];
    const char *base = base_key(key, buf, sizeof(buf));
    if (!(g_defaults && cJSON_GetObjectItem(g_defaults, base)) && !preset_for(base) && !kn_preset_key(base)) return;
    if (preset_index() == 2) return;
    html_storage_set("preIndex", "2");
    if (show) menu_show_window(1, 1);
}

typedef struct {
    int target, from;   // hj, cG
    cJSON *custom;      // hm
} PresetRun;

static void preset_visit(const char *key, const cJSON *def, void *user) {
    PresetRun *r = user;
    const cJSON *val = ui_setting_value(key);
    if (r->target == 0) {
        if (r->from == 2 && val && !loose_equal(val, def)) cJSON_AddItemToObject(r->custom, key, cJSON_Duplicate(val, 1));
        if (def) batch_set(key, def);
        else {
            const char *kd = kn_preset_default_value(key);
            cJSON *kdv = kd ? cJSON_Parse(kd) : NULL;
            if (kdv) batch_set(key, kdv);
            else cJSON_DeleteItemFromObject(g_settings, key);
            cJSON_Delete(kdv);
        }
        return;
    }
    if (r->from == 2 && val) cJSON_AddItemToObject(r->custom, key, cJSON_Duplicate(val, 1));
    const SettingPreset *p = preset_for(key);
    const char *lit = is_kn_preset(r->target) ? kn_preset_value(r->target, key)
                    : p ? (r->target == 1 ? p->pro : p->perf)
                    : kn_preset_default_value(key);
    cJSON *pv = lit ? cJSON_Parse(lit) : NULL;
    if (pv) batch_set(key, pv);
    else if (def) batch_set(key, def);
    else cJSON_DeleteItemFromObject(g_settings, key);
    cJSON_Delete(pv);
}

// selectSettingPre(hj, hk, hl) after the confirm: hj 0 Default, 1 Pro, 3 Performance,
// 2 Custom (restores what was saved in krk_customPre when leaving Custom), 4 / 5 KN_PRESETS.
static void preset_apply_ex(const int target, const int keep_custom, const int silent, const int force) {
    const int from = preset_index();
    if (!force && from == target) return;
    g_save_batch++;
    if (target == 0 || target == 1 || target == 3 || is_kn_preset(target)) {
        PresetRun r = {target, from, cJSON_CreateObject()};
        each_setting(preset_visit, &r);
        if (from == 2) {
            char *text = cJSON_PrintUnformatted(r.custom);
            if (text) html_storage_set("krk_customPre", text);
            free(text);
        }
        cJSON_Delete(r.custom);
    } else if (target == 2 && !keep_custom) {
        char *buf = malloc(UI_SETTINGS_JSON_MAX);
        if (buf && html_storage_get("krk_customPre", buf, UI_SETTINGS_JSON_MAX) >= 0) {
            cJSON *saved = cJSON_Parse(buf);
            const cJSON *item;
            cJSON_ArrayForEach(item, saved) {
                if (item->string && (cJSON_GetObjectItem(g_defaults, item->string) || preset_for(item->string) || kn_preset_key(item->string))) batch_set(item->string, item);
            }
            cJSON_Delete(saved);
        }
        free(buf);
    }
    char idx[16];
    snprintf(idx, sizeof(idx), "%d", target);
    html_storage_set("preIndex", idx);
    g_save_batch--;
    ui_settings_save();
    if (!silent) menu_show_window(1, 1);
}

static void preset_apply(const int target, const int keep_custom, const int silent) {
    preset_apply_ex(target, keep_custom, silent, 0);
}

static int str_eq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char) *a) != tolower((unsigned char) *b)) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

int ui_settings_parse_preset_name(const char *name) {
    if (!name || !*name) return -1;
    if (!strcmp(name, "0") || str_eq_ci(name, "default")) return 0;
    if (!strcmp(name, "1") || str_eq_ci(name, "pro")) return 1;
    if (!strcmp(name, "3") || str_eq_ci(name, "performance") || str_eq_ci(name, "chromebook") || str_eq_ci(name, "low")) return 3;
    if (!strcmp(name, "4") || str_eq_ci(name, "beautiful")) return 4;
    if (!strcmp(name, "5") || str_eq_ci(name, "raytraced")) return 5;
    return -1;
}

void ui_settings_apply_preset_silent(const int target) {
    if (target < 0 || target > 5) return;
    if (!g_settings) ui_settings_load();
    preset_apply_ex(target, 0, 1, 1);
    if (target == 3) {
        // Force RT off and core Performance flags directly even when g_defaults is not scraped yet.
        static const KnPresetValue PERF_FORCE[] = {
            {"rtMode", "0"}, {"rtPreset", "0"}, {"rtTaa", "false"}, {"rtBloom", "false"},
            {"rtShafts", "false"}, {"rtSky", "false"}, {"rtLocalLights", "false"},
            {"lowSpec", "true"}, {"noTex", "true"}, {"shadows", "false"},
            {"ambientShading", "false"}, {"particles", "false"}, {"lighting", "0"},
            {"postProcessing", "false"}, {"antiAlias", "false"},
        };
        Client *client = menu_ui()->client;
        for (size_t i = 0; i < sizeof(PERF_FORCE) / sizeof(PERF_FORCE[0]); i++) {
            cJSON *v = cJSON_Parse(PERF_FORCE[i].value);
            if (v) {
                cJSON_DeleteItemFromObject(g_settings, PERF_FORCE[i].key);
                cJSON_AddItemToObject(g_settings, PERF_FORCE[i].key, v);
            }
            client_apply_setting(client, PERF_FORCE[i].key, PERF_FORCE[i].value);
        }
        ui_settings_save();
    }
    ui_settings_push_saved();
}

#ifdef __EMSCRIPTEN__
EM_JS(void, kn_js_settings_bridge_init, (void), {
    if (window.__knSettingsBridgeInstalled) return;
    window.__knSettingsBridgeInstalled = true;
    var q = window.__knSettingsMsgQ || (window.__knSettingsMsgQ = []);
    var allowed = {
        "https://krunkbots.int.eli.gift": true,
        "http://127.0.0.1:18911": true,
        "http://localhost:18911": true
    };
    window.addEventListener("message", function (ev) {
        try {
            if (!ev || (ev.origin !== location.origin && !allowed[ev.origin])) return;
            var d = ev.data;
            if (!d || typeof d !== "object") return;
            if (q.length >= 64) return;
            if (d.type === "kn_set_preset") {
                var p = Number(d.preset);
                if (Number.isInteger(p) && p >= 0 && p <= 5) {
                    q.push(JSON.stringify({type: "kn_set_preset", preset: p}));
                }
            } else if (d.type === "kn_set_setting") {
                if (typeof d.key === "string" && d.key.length > 0 && d.key.length < 128) {
                    q.push(JSON.stringify({type: "kn_set_setting", key: d.key, value: d.value}));
                }
            }
        } catch (e) {}
    });
});

EM_JS(char *, kn_js_settings_bridge_take, (void), {
    var q = window.__knSettingsMsgQ;
    if (!q || !q.length) return 0;
    var s = q.shift();
    return typeof s === "string" ? stringToNewUTF8(s) : 0;
});
#endif

static void sync_preset_select(void);

void ui_settings_sync_tick(void) {
    int need_reload = 0;
    if (ensure_sync_channel()) {
        for (;;) {
            char *msg = html_channel_take(UI_SETTINGS_SYNC_CHANNEL);
            if (!msg) break;
            if (!strcmp(msg, "sync")) need_reload = 1;
            free(msg);
        }
    }
    if (need_reload) {
        g_syncing_remote = 1;
        ui_settings_load();
        ui_settings_push_saved();
        sync_preset_select();
        g_syncing_remote = 0;
    }

#ifdef __EMSCRIPTEN__
    kn_js_settings_bridge_init();
    for (;;) {
        char *raw = kn_js_settings_bridge_take();
        if (!raw) break;
        cJSON *msg = cJSON_Parse(raw);
        free(raw);
        if (!cJSON_IsObject(msg)) {
            cJSON_Delete(msg);
            continue;
        }
        const cJSON *type_item = cJSON_GetObjectItem(msg, "type");
        const char *type = cJSON_GetStringValue(type_item);
        if (type && !strcmp(type, "kn_set_preset")) {
            const cJSON *preset_item = cJSON_GetObjectItem(msg, "preset");
            if (cJSON_IsNumber(preset_item)) {
                const int target = (int) cJSON_GetNumberValue(preset_item);
                if (target >= 0 && target <= 5) {
                    ui_settings_apply_preset_silent(target);
                    sync_preset_select();
                }
            }
        } else if (type && !strcmp(type, "kn_set_setting")) {
            const cJSON *key_item = cJSON_GetObjectItem(msg, "key");
            const cJSON *val_item = cJSON_GetObjectItem(msg, "value");
            const char *key = cJSON_GetStringValue(key_item);
            if (key && *key && val_item) {
                store_setting(key, cJSON_Duplicate(val_item, 1));
            }
        }
        cJSON_Delete(msg);
    }
#endif
}

// The preset <select> shows the current preset (the static capture says Custom), with
// KrunkNative's Beautiful and Ray Traced options added after Performance (before Custom).
static void sync_preset_select(void) {
    HtmlElem sel = html_dom_by_id("settingsPreset");
    if (!sel) return;
    // a phone has v10's four presets (no KN options)
    if (!ui_mobile_active()) {
        for (int i = 0; i < PRESET_KN_COUNT; i++) {
            char value_sel[32], option[160];
            snprintf(value_sel, sizeof(value_sel), "option[value=\"%d\"]", PRESET_KN_BASE + i);
            if (html_dom_query(sel, value_sel)) continue;
            const KnPreset *p = &KN_PRESETS[i];
            snprintf(option, sizeof(option), "<option value=\"%d\">%s</option>", PRESET_KN_BASE + i, i18n_tr(p->name_key, p->name));
            HtmlElem custom = html_dom_query(sel, "option[value=\"2\"]");
            if (custom) html_dom_insert_html(custom, HTML_INSERT_BEFORE_BEGIN, option);
            else html_dom_insert_html(sel, HTML_INSERT_BEFORE_END, option);
        }
    }
    char idx[16];
    snprintf(idx, sizeof(idx), "%d", preset_index());
    html_dom_set_value(sel, idx);
}

static void preset_confirmed(const int accepted, const char *text, void *user) {
    (void) text;
    if (accepted) preset_apply(0, 0, 0);
    else sync_preset_select(); // the select goes back to the current preset
    (void) user;
}

void ui_settings_select_preset(const int index) {
    if (index == preset_index()) return;
    if (index == 0) {
        ui_confirm(I18N("settings.reset.confirm", "Are you sure you want to reset all your settings?"), preset_confirmed, NULL);
        return;
    }
    preset_apply(index, 0, 0);
}

// resetSettings(): confirm, selectSettingPre(0, undefined, true), drop the cont_* binds,
// showWindow(1, true).
static void reset_confirmed(const int accepted, const char *text, void *user) {
    (void) text;
    (void) user;
    if (!accepted) return;
    preset_apply(0, 0, 1);
    ui_controls_reset();
    menu_scale_base();
    menu_show_window(1, 1);
}

void ui_settings_reset_confirm(void) {
    ui_confirm(I18N("settings.reset.confirm", "Are you sure you want to reset all your settings?"), reset_confirmed, NULL);
}

// settings.import(text): every known setting takes the text's value or its default;
// "controls" goes to the bind table (ui_controls_import_json).
static void import_visit(const char *key, const cJSON *def, void *user) {
    const cJSON *parsed = user;
    const cJSON *v = cJSON_GetObjectItem(parsed, key);
    if (v && !cJSON_IsNull(v)) batch_set(key, v);
    else if (def) batch_set(key, def);
}

// The settings a mod's settings.txt may not touch: `type` url / text, or dev, kpd, admin, premium, verified or
// noMod set (read off v10.0.7's settings list, deob-10.0.7.js:209900-214410)
static const char *const MOD_BLOCKED[] = {
    "anonMode", "autoLoadLast", "canChangeLogo", "canLoadMods", "crosshairImage", "crosshairImageM", "customAmmo",
    "customBadge", "customDamage", "customDeaths", "customGameOverlay", "customHitmarker", "customKills", "customStreak",
    "defaultRegion", "endMessage", "extraBan", "forceRegen", "forceUpdate", "hideGameP", "kpdVision", "kpdVisionCol",
    "lang", "muteSpec", "netRate", "premiumBadge", "rankBadge", "showNetStat", "showRegion", "showServerTimer",
    "verifiedBadge",
};
// the switches a settings.txt may write as 0 / 1 (iiíïíìì, deob-10.0.7.js:225628)
static const char *const MOD_BOOL_01[] = {"aimAnim", "hideADS", "showHands", "showWeapon", "showWeaponSec", "showWeaponMel"};

int ui_settings_mod_text(const char *text) {
    if (!text || !*text) return 0; // iîiííií: a non-empty string
    int applied = 0;
    const char *p = text;
    while (*p) {
        const size_t len = strcspn(p, "\n");
        char line[512];
        snprintf(line, sizeof(line), "%.*s", (int) (len < sizeof(line) ? len : sizeof(line) - 1), p);
        p += len + (p[len] == '\n');
        // split(/\r?\n/).filter(length).map(trim)
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r') line[--n] = 0;
        if (!n) continue;
        char *b = line;
        while (isspace((unsigned char) *b)) b++;
        n = strlen(b);
        while (n && isspace((unsigned char) b[n - 1])) b[--n] = 0;
        // line.split(","): [0] the key, [1] the value (trimmed; "" when missing)
        char *comma = strchr(b, ',');
        const char *key = b, *value = "";
        if (comma) {
            *comma = 0;
            value = comma + 1;
            char *end = strchr(comma + 1, ',');
            if (end) *end = 0;
            while (isspace((unsigned char) *value)) value++;
            char *v_end = (char *) value + strlen(value);
            while (v_end > value && isspace((unsigned char) v_end[-1])) *--v_end = 0;
        }
        char kbuf[96];
        const char *base = base_key(key, kbuf, sizeof(kbuf));
        if (!*key || !(g_defaults && cJSON_GetObjectItem(g_defaults, base)) ||
            key_in(base, MOD_BLOCKED, sizeof(MOD_BLOCKED) / sizeof(MOD_BLOCKED[0]))) continue; // ("defaultSkins": no counterpart)
        cJSON *v = coerce_string(key, value);
        if (key_in(key, MOD_BOOL_01, sizeof(MOD_BOOL_01) / sizeof(MOD_BOOL_01[0]))) {
            const int i = atoi(value); // parseInt(v) == 0 / == 1
            if ((i == 0 && (isdigit((unsigned char) value[0]) || value[0] == '-')) || i == 1) {
                cJSON_Delete(v);
                v = cJSON_CreateBool(i == 1);
            }
        }
        // setSetting(key, value, true, true, true): no preset change, testfor checked, nothing saved; the slider
        // and its number box show it, the setting's set() takes it
        g_testfor++;
        v = normalize_setting(key, v);
        g_testfor--;
        if (!v) continue;
        char shown[256];
        ui_setting_to_string(v, shown, sizeof(shown));
        cJSON_Delete(v);
        sync_controls(key, shown);
        client_apply_setting(menu_ui()->client, key, shown);
        applied++;
    }
    return applied;
}

int ui_settings_import_text(const char *text) {
    if (!text || !*text) return 0;
    cJSON *parsed = cJSON_Parse(text);
    if (!cJSON_IsObject(parsed)) {
        cJSON_Delete(parsed);
        char msg[160];
        snprintf(msg, sizeof(msg), "Failed to import settings with error:\nSyntaxError: Unexpected token in JSON");
        ui_alert(msg);
        return 0;
    }
    g_save_batch++;
    g_testfor++; // setSetting(key, value, null, true): testfor checked
    each_setting(import_visit, parsed);
#ifdef UI_HAVE_RENDER_SETTINGS
    // settings.list holds the per-weapon clones too (deob-10.0.7.js:214411-214419): each takes the
    // text's value or its setting's default
    for (int group = 1; group <= 2; group++) {
        const char *const *keys = group == 2 ? PER_WEP_G : PER_WEP;
        const size_t count = group == 2 ? sizeof(PER_WEP_G) / sizeof(PER_WEP_G[0]) : sizeof(PER_WEP) / sizeof(PER_WEP[0]);
        for (size_t k = 0; k < count; k++) {
            for (size_t w = 0; w < rules_weapon_count(); w++) {
                char clone[112];
                snprintf(clone, sizeof(clone), "%s_%d", keys[k], (int) w);
                const cJSON *v = cJSON_GetObjectItem(parsed, clone);
                if (v && !cJSON_IsNull(v)) batch_set(clone, v);
                else cJSON_DeleteItemFromObject(g_settings, clone); // read on demand: unsaved = the default
            }
        }
    }
#endif
    g_testfor--;
    g_save_batch--;
    ui_settings_save();
    // the import's setSetting calls have no noPre: the preset becomes Custom (the caller redraws the window)
    if (!flavor_current()->rules && preset_index() != 2) html_storage_set("preIndex", "2");
    ui_controls_import_json(cJSON_GetObjectItem(parsed, "controls"));
    customize_import(cJSON_GetObjectItem(parsed, "customize"));
    cJSON_Delete(parsed);
    menu_scale_base();
    return 1;
}

static void import_answered(const int accepted, const char *text, void *user) {
    (void) user;
    // the settings window stays up, re-rendered with the imported values (checked on the
    // real v3.1.1 page: after importSettings() the open window is still "Game Settings")
    if (accepted && text && *text && ui_settings_import_text(text)) menu_show_window(1, 1);
}

// importSettings(): prompt("Copy Paste Settings Text Here"), then settings.import.
void ui_settings_import_prompt(void) {
    ui_prompt("Copy Paste Settings Text Here", import_answered, NULL);
}

// settings.list.audioInput.options = getAudioInputs() (updateAudioInputs: deviceId -> label),
// rendered as the select's options like _html.settings.input.select.
static void audio_input_options(const HtmlElem select) {
    char *json = voice_audio_inputs_json();
    cJSON *options = json ? cJSON_Parse(json) : NULL;
    free(json);
    StrBuf sb = {0};
    const cJSON *item;
    cJSON_ArrayForEach(item, options) {
        if (!cJSON_IsString(item)) continue;
        sb_append(&sb, "<option value=\"");
        sb_append_esc(&sb, item->string);
        sb_append(&sb, "\">");
        sb_append_esc(&sb, cJSON_GetStringValue(item));
        sb_append(&sb, "</option>");
    }
    cJSON_Delete(options);
    if (sb.data) html_dom_set_html(select, sb.data);
    sb_free(&sb);
}

// The General tab's preset boxes (v7 windows[0] tabIndex 0: setSugBox2 Default / Pro /
// Performance / Custom, each with its .setSugInf tooltip) get KrunkNative's Beautiful and Ray Traced
// boxes after Performance, in the same markup, so they are clicked and hovered like the others. Added
// here rather than in ui/windows (a re-import of the v7 templates would drop them); the six
// boxes share the row (css/krunknative.css narrows .setSugBox2). A phone has no KN boxes: v10
// shows its four boxes at v7's width (the knFour class, krunknative.css), so none is added there.
static void sync_preset_boxes(const HtmlElem root) {
    if (ui_mobile_active()) {
        HtmlElem *boxes = malloc(sizeof(HtmlElem) * 16);
        const int n = boxes ? html_dom_query_all(root, ".setSugBox2", boxes, 16) : 0;
        for (int i = 0; i < n; i++) html_dom_set_class(boxes[i], "knFour", 1);
        free(boxes);
        return;
    }
    HtmlElem after = html_dom_query(root, ".setSugBox2[onclick=\"selectSettingPre(3)\"]");
    if (!after) return;
    for (int i = 0; i < PRESET_KN_COUNT; i++) {
        char sel[64], box[512];
        snprintf(sel, sizeof(sel), ".setSugBox2[onclick=\"selectSettingPre(%d)\"]", PRESET_KN_BASE + i);
        HtmlElem have = html_dom_query(root, sel);
        if (have) {
            after = have;
            continue;
        }
        const KnPreset *p = &KN_PRESETS[i];
        snprintf(box, sizeof(box), "<div class=\"setSugBox2\" onclick=\"selectSettingPre(%d)\">%s<div class=\"segSugIH\">"
                                   "<div class=\"setSugInf\">%s</div></div></div>",
                 PRESET_KN_BASE + i, i18n_tr(p->name_key, p->name), i18n_tr(p->info_key, p->info));
        html_dom_insert_html(after, HTML_INSERT_AFTER_END, box);
        after = html_dom_query(root, sel);
        if (!after) return;
    }
}

// One control of a per-weapon row rewritten to edit "<key>_<weapon>": its id (slid_<key>,
// slid_input_<key>) and the "<key>" literal of its inline handlers.
static void per_weapon_retarget(const HtmlElem el, const char *key, const int weapon) {
    static const char *const ATTRS[] = {"oninput", "onchange", "onclick", "onkeypress"};
    char from[100], to[112], text[512], out[600];
    snprintf(from, sizeof(from), "\"%s\"", key);
    snprintf(to, sizeof(to), "\"%s_%d\"", key, weapon);
    for (size_t a = 0; a < sizeof(ATTRS) / sizeof(ATTRS[0]); a++) {
        if (html_dom_get_attr(el, ATTRS[a], text, sizeof(text)) < 0) continue;
        const char *hit = strstr(text, from);
        if (!hit) continue;
        snprintf(out, sizeof(out), "%.*s%s%s", (int) (hit - text), text, to, hit + strlen(from));
        html_dom_set_attr(el, ATTRS[a], out);
    }
    if (html_dom_get_attr(el, "id", text, sizeof(text)) >= 0 && !strncmp(text, "slid_", 5)) {
        const char *rest = !strncmp(text + 5, "input_", 6) ? text + 11 : text + 5;
        if (!strcmp(rest, key)) {
            snprintf(out, sizeof(out), "%s_%d", text, weapon);
            html_dom_set_attr(el, "id", out);
        }
    }
}

// windows[0].getSettings with vmSetts / gpSetts on Per Weapon (v10.js:211100): the group's rows edit the
// clones of windows[0].currWep, and the mode row is followed by "Select Weapon" (changeWep) with Apply To
// All / Reset All (v10.js:211014 applyAllWeps / resetAllWeps).
static void per_weapon_rows(const HtmlElem root) {
    HtmlElem *found = malloc(sizeof(HtmlElem) * UI_QUERY_MAX);
    if (!found) return;
    for (int group = 1; group <= 2; group++) {
        if (!ui_setting_weapon_mode(group == 2)) continue;
        const char *mode = group == 2 ? "gpSetts" : "vmSetts";
        int n = html_dom_query_all(root, "input[id^=slid_], select[onchange], input[type=checkbox][onclick]", found, UI_QUERY_MAX);
        HtmlElem mode_row = 0;
        for (int i = 0; i < n; i++) {
            char key[96], id[112];
            if (html_dom_get_attr(found[i], "id", id, sizeof(id)) >= 0 && !strncmp(id, "slid_", 5))
                snprintf(key, sizeof(key), "%s", !strncmp(id + 5, "input_", 6) ? id + 11 : id + 5);
            else if (!control_setting_key(found[i], key, sizeof(key))) continue;
            if (!strcmp(key, mode)) mode_row = html_dom_closest(found[i], ".settName");
            if (per_weapon_group(key) != group) continue;
            per_weapon_retarget(found[i], key, g_curr_wep);
            // the clone's value (saved, else the setting's default)
            char clone[112], text[256];
            snprintf(clone, sizeof(clone), "%s_%d", key, g_curr_wep);
            const cJSON *v = ui_setting_saved(clone);
            if (!v && g_defaults) v = cJSON_GetObjectItem(g_defaults, key);
            if (!v) continue;
            if (elem_is_checkbox(found[i])) {
                html_dom_set_checked(found[i], cJSON_IsTrue(v) || (cJSON_IsNumber(v) && cJSON_GetNumberValue(v) != 0.0));
            } else {
                ui_setting_to_string(v, text, sizeof(text));
                html_dom_set_value(found[i], text);
            }
        }
        if (!mode_row || html_dom_query(root, group == 2 ? "[data-kn-perwep='gpSetts']" : "[data-kn-perwep='vmSetts']")) continue;
        StrBuf sb = {0};
        char line[256];
        snprintf(line, sizeof(line), "<div class='settName' data-kn-perwep='%s'>Select Weapon<select onchange='window.windows[0].changeWep(this)' class='inputGrey2'>", mode);
        sb_append(&sb, line);
        for (size_t w = 0; w < rules_weapon_count(); w++) {
            const Weapon *weapon = rules_weapon((int) w);
            if (!weapon || !weapon->name || !weapon->name[0]) continue;
            snprintf(line, sizeof(line), "<option value='%d' %s>", (int) w, (int) w == g_curr_wep ? "selected" : "");
            sb_append(&sb, line);
            sb_append(&sb, weapon->name);
            sb_append(&sb, "</option>");
        }
        snprintf(line, sizeof(line), "</select><div class='settingsBtn' style='width: auto;' onclick='window.windows[0].applyAllWeps(\"%s\")'>Apply To All</div>"
                                     "<div class='settingsBtn' style='width: auto;' onclick='window.windows[0].resetAllWeps(\"%s\")'>Reset All</div></div>", mode, mode);
        sb_append(&sb, line);
        char *html = sb_finish(&sb);
        if (html) html_dom_insert_html(mode_row, HTML_INSERT_AFTER_END, html);
        free(html);
    }
    free(found);
}

// applyAllWeps / resetAllWeps (v10.js:211014): every weapon's clones of the group take the edited
// weapon's value (or the default), then the window redraws.
static void per_weapon_all(const char *mode, const int reset) {
    const int group = !strcmp(mode, "gpSetts") ? 2 : 1;
    const char *const *keys = group == 2 ? PER_WEP_G : PER_WEP;
    const size_t count = group == 2 ? sizeof(PER_WEP_G) / sizeof(PER_WEP_G[0]) : sizeof(PER_WEP) / sizeof(PER_WEP[0]);
    for (size_t k = 0; k < count; k++) {
        char clone[112];
        snprintf(clone, sizeof(clone), "%s_%d", keys[k], g_curr_wep);
        const cJSON *src = reset ? NULL : ui_setting_saved(clone);
        if (!src && g_defaults) src = cJSON_GetObjectItem(g_defaults, keys[k]);
        if (!src) continue;
        for (size_t w = 0; w < rules_weapon_count(); w++) {
            if (!rules_weapon((int) w)) continue;
            snprintf(clone, sizeof(clone), "%s_%d", keys[k], (int) w);
            store_setting(clone, cJSON_Duplicate(src, 1));
        }
        preset_to_custom(keys[k], 0); // setSetting(clone, ...): Custom; the redraw below shows it
    }
    menu_rerender_if_open(1);
}

void ui_settings_apply_values(const HtmlElem root) {
    if (!root) return;
    sync_preset_select();
    sync_preset_boxes(root);
    // Aspect Ratio's placeholder is the window's own size (v10: window.innerWidth + 'x' + innerHeight),
    // not the template's 1280x720
    const HtmlElem aspect = html_dom_by_id("slid_aspectRatio");
    float view_w = 0.0f, view_h = 0.0f;
    if (aspect) html_dom_viewport(&view_w, &view_h, NULL);
    if (aspect && view_w > 0.0f && view_h > 0.0f) {
        char size[32];
        snprintf(size, sizeof(size), "%dx%d", (int) lroundf(view_w), (int) lroundf(view_h));
        html_dom_set_attr(aspect, "placeholder", size);
    }
    HtmlElem *found = malloc(sizeof(HtmlElem) * UI_QUERY_MAX);
    if (!found) return;

    int n = html_dom_query_all(root, SLIDER_SELECTOR, found, UI_QUERY_MAX);
    for (int i = 0; i < n; i++) {
        char id[96], text[256];
        if (html_dom_get_attr(found[i], "id", id, sizeof(id)) < 0 || strncmp(id, "slid_", 5)) continue;
        const cJSON *v = ui_setting_value(id + 5);
        if (!v) continue;
        ui_setting_to_string(v, text, sizeof(text));
        html_dom_set_value(found[i], text);
        char box_id[128];
        snprintf(box_id, sizeof(box_id), "slid_input_%s", id + 5);
        HtmlElem box = html_dom_by_id(box_id);
        if (box) html_dom_set_value(box, text);
    }

    n = html_dom_query_all(root, CONTROL_SELECTOR, found, UI_QUERY_MAX);
    for (int i = 0; i < n; i++) {
        char key[64], text[256];
        if (!control_setting_key(found[i], key, sizeof(key))) continue;
        if (!strcmp(key, "audioInput")) audio_input_options(found[i]);
        const cJSON *v = ui_setting_saved(key);
        // a control shows its default only for the keys whose captured markup is the desktop's
        // (ui_settings_defaults.c: a phone's Map Details off, Network Rate 60 Hz); lang is i18n.locale
        if (!v && (!strcmp(key, "lang") || ui_settings_default_text(key, ui_mobile_active())))
            v = ui_setting_value(key);
        if (!v) continue;
        if (elem_is_checkbox(found[i])) {
            // !!settings[key]
            const int on = cJSON_IsTrue(v) || (cJSON_IsNumber(v) && cJSON_GetNumberValue(v) != 0.0) ||
                (cJSON_IsString(v) && cJSON_GetStringValue(v)[0]);
            html_dom_set_checked(found[i], on);
        } else {
            ui_setting_to_string(v, text, sizeof(text));
            html_dom_set_value(found[i], text);
        }
    }
    free(found);
    per_weapon_rows(root);
    // settings.list.voiceDistance.hide = voiceChatType == 0: the captured row is display:none
    // (voice.c shows / hides it on a live change)
    char type[8] = "";
    ui_setting_to_string(ui_setting_value("voiceChatType"), type, sizeof(type));
    const HtmlElem distance = atoi(type) ? html_dom_by_id("voiceDistance_div") : 0;
    if (distance) html_dom_set_style(distance, "display", "block");
    // the captured rows show crosshairSho 1 / crosshairShoM 3: the current types' rows instead
    sync_crosshair_rows();
    // `kpd: true` rows (v10 :211087): hidden unless the account is K.P.D. The captured tabs were made
    // without one, so for an officer the KPD folder and its kpdVisionCol row (with kpdVision's switch;
    // kpdVision's own row has hide: true) are shown here.
    if (ui_police_officer()) {
        const char *const ids[] = {"setHed_kpd", "setBod_kpd"};
        for (int i = 0; i < 2; i++) {
            const HtmlElem el = html_dom_by_id(ids[i]);
            if (el) html_dom_set_display(el, "");
        }
        const HtmlElem row = html_dom_by_id("kpdVisionCol_div");
        if (row) html_dom_set_style(row, "display", "block");
    }
}

// Krunker Strike's Frame Cap default: 0 (uncapped), the client's own default, while nothing is stored. The defaults
// scrape (ui_settings_collect_defaults) runs on Box Office's page only, so the default is registered here: a typed
// slider value ("30") is then stored as a number (coerce_string needs the default's type), and the row shows 0.
static void register_strike_frame_cap_default(void) {
    if (flavor_current()->rules && g_defaults && !cJSON_GetObjectItem(g_defaults, "updateRate")) {
        cJSON_AddNumberToObject(g_defaults, "updateRate", 0);
    }
}

void ui_settings_push_saved(void) {
    Client *client = menu_ui()->client;
    char text[256];
    for (size_t i = 0; i < sizeof(CORE_SETTINGS) / sizeof(CORE_SETTINGS[0]); i++) {
        const cJSON *v = ui_setting_value(CORE_SETTINGS[i]);
        if (!v) continue;
        ui_setting_to_string(v, text, sizeof(text));
        client_apply_setting(client, CORE_SETTINGS[i], text);
    }
    const cJSON *item;
    cJSON_ArrayForEach(item, g_settings) {
        int core = 0;
        for (size_t i = 0; i < sizeof(CORE_SETTINGS) / sizeof(CORE_SETTINGS[0]); i++) {
            if (!strcmp(CORE_SETTINGS[i], item->string)) core = 1;
        }
        if (core) continue;
        ui_setting_to_string(item, text, sizeof(text));
        client_apply_setting(client, item->string, text);
    }
    register_strike_frame_cap_default();
}

// F5 (game_reload.c): knSettings read again from disk, every setting pushed again; a setting the
// file no longer has goes back to its default, and each changed one syncs the page like a change
// in the window (sync_controls). Returns how many settings changed.
int ui_settings_reload(void) {
    cJSON *old = g_settings;
    g_settings = NULL;
    ui_settings_load();
    if (g_defaults && g_defaults->child) settings_repair();
    Client *client = menu_ui()->client;
    int changed = 0;
    char text[256];
    const cJSON *item;
    cJSON_ArrayForEach(item, g_settings) {
        const cJSON *was = old ? cJSON_GetObjectItem(old, item->string) : NULL;
        if (was && cJSON_Compare(was, item, 1)) continue;
        ui_setting_to_string(item, text, sizeof(text));
        sync_controls(item->string, text);
        changed++;
    }
    cJSON_ArrayForEach(item, old) { // dropped from the file: the default again
        if (cJSON_GetObjectItem(g_settings, item->string)) continue;
        const cJSON *def = ui_setting_value(item->string);
        if (!def) continue;
        ui_setting_to_string(def, text, sizeof(text));
        client_apply_setting(client, item->string, text);
        sync_controls(item->string, text);
        changed++;
    }
    cJSON_Delete(old);
    ui_settings_push_saved();
    menu_scale_base(); // scaleUI / uiScaling
    return changed;
}

// ---------------------------------------------------------------- settings window helpers

static void str_tolower(char *s) {
    for (; *s; s++) *s = (char) tolower((unsigned char) *s);
}

static int inline_display_is_none(const HtmlElem el) {
    char display[32];
    return html_dom_get_style(el, "display", display, sizeof(display)) >= 0 && !strcmp(display, "none");
}

// ---- windows[0].searchList() / getSettings() with settingSearch set (v7.1.4): every setting
// of SETTINGS.list (any tab; the basic view skips sType "advanced" ones) whose label (i18n
// name) or category header contains the query, grouped by category, hidden rows (`<key>_div`
// display:none: dev, KPD, mobile-only) left out; the "Keybinds" row when "Keybinds" matches;
// "No settings found" when nothing does. The rows come from the advanced view's captured
// tabs (ui/windows/settings-advanced-*.html: every category).

// End of the element starting at `p` ("<div ..."): just past its matching "</div>".
static const char *div_end(const char *p) {
    int depth = 0;
    while (p && *p) {
        const char *open = strstr(p, "<div");
        const char *close = strstr(p, "</div>");
        if (!close) return NULL;
        if (open && open < close) {
            depth++;
            p = open + 4;
        } else {
            depth--;
            p = close + 6;
            if (depth == 0) return p;
        }
    }
    return NULL;
}

// Text of an HTML fragment (tags dropped, the few entities v7's labels use decoded), lower-cased.
static void fragment_text_raw(const char *s, const size_t n, char *out, const size_t cap, const int lower);
static void fragment_text(const char *s, const size_t n, char *out, const size_t cap) {
    fragment_text_raw(s, n, out, cap, 1);
}

// v10's searchMatches compares the query with i18n.t(name), the label in the page's language;
// the captured rows are English, so a label (and a folder header) is localised through
// i18n_translate_tree on a detached probe element before it is lower-cased.
static void localise_lower(char *text, const size_t cap) {
    static HtmlElem probe;
    if (strcmp(i18n_locale(), "en") && text[0]) {
        if (!probe) probe = html_dom_create("span", NULL);
        char out[256] = "";
        if (probe) {
            html_dom_set_text(probe, text);
            i18n_translate_tree(probe);
            html_dom_get_text(probe, out, sizeof(out));
        }
        if (out[0]) snprintf(text, cap, "%s", out);
        else probe = 0; // a page reload dropped it: a new one next time
    }
    for (char *c = text; *c; c++) *c = (char) tolower((unsigned char) *c);
}

static void fragment_text_raw(const char *s, const size_t n, char *out, const size_t cap, const int lower) {
    size_t k = 0;
    int tag = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) {
        const char c = s[i];
        if (c == '<') { tag = 1; continue; }
        if (c == '>') { tag = 0; continue; }
        if (tag) continue;
        if (c == '&') {
            static const struct { const char *ent; char ch; } ENTS[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&nbsp;", ' '}};
            size_t e = 0;
            for (; e < sizeof(ENTS) / sizeof(ENTS[0]); e++) {
                const size_t l = strlen(ENTS[e].ent);
                if (i + l <= n && !strncmp(s + i, ENTS[e].ent, l)) {
                    out[k++] = ENTS[e].ch;
                    i += l - 1;
                    break;
                }
            }
            if (e < sizeof(ENTS) / sizeof(ENTS[0])) continue;
        }
        out[k++] = lower ? (char) tolower((unsigned char) c) : c;
    }
    out[k] = 0;
    if (!lower) { // trimmed, for the table lookup
        char *b = out;
        while (*b == ' ' || *b == '\n' || *b == '\t' || *b == '\r') b++;
        size_t l = strlen(b);
        while (l && (b[l - 1] == ' ' || b[l - 1] == '\n' || b[l - 1] == '\t' || b[l - 1] == '\r')) b[--l] = 0;
        memmove(out, b, l + 1);
    }
}

// The setting's label: the row's text before its first child element (v7 writes
// i18n.t(name) first, then the controls).
static void row_label(const char *row, const char *row_end, char *out, const size_t cap) {
    const char *gt = strchr(row, '>');
    if (!gt || gt >= row_end) { out[0] = 0; return; }
    const char *lt = strchr(gt + 1, '<');
    if (!lt || lt > row_end) lt = row_end;
    fragment_text_raw(gt + 1, (size_t) (lt - gt - 1), out, cap, 0);
    localise_lower(out, cap);
}

// The category header text without its arrow icon and the "* requires restart" note.
static void header_text(const char *hed, const char *hed_end, char *out, const size_t cap) {
    StrBuf sb = {0};
    sb_append_n(&sb, hed, (size_t) (hed_end - hed));
    char *h = sb_finish(&sb);
    static const char *const DROP[] = {"<span class=\"material-icons plusOrMinus\">", "<span id=\"requiresRestart\">"};
    for (size_t d = 0; d < sizeof(DROP) / sizeof(DROP[0]); d++) {
        char *at = strstr(h, DROP[d]);
        if (!at) continue;
        // the span's end: its own </span> (requiresRestart nests one more span)
        char *end = at;
        int depth = 0;
        do {
            char *o = strstr(end + 1, "<span"), *c = strstr(end + 1, "</span>");
            if (!c) { end = NULL; break; }
            if (o && o < c) { depth++; end = o; }
            else { depth--; end = c; }
        } while (depth > 0 && end);
        if (end) memmove(at, end + 7, strlen(end + 7) + 1);
    }
    fragment_text_raw(h, strlen(h), out, cap, 0);
    localise_lower(out, cap);
    free(h);
}

// settings.js `sType: "advanced"`: rows the basic view leaves out, search included.
static const char *const ADVANCED_ONLY[] = {
    "showNetStat", "updateRate", "antiAlias", "noTex", "reflection", "softShad", "highResShad", "shadowsDynamic",
    "ambientShading", "showTrails", "yourTrails", "muzzleFlash", "bulletCasings", "impactHoles", "sniperFlap",
    "sniperFlapAnim", "textureAnim", "objectAnim", "screenShake", "weaponShine", "lighting", "showExplo",
    "oldScoreboard", "disableRarityAnim", "showPfp", "dynamicHP", "showHitInd", "hitColor", "deathMarkerOpac",
    "deathMarkers", "deathMarkerAdsOpac", "deathMarkerDur", "dmgType", "showDMG", "dmgColor", "critColor",
    "dmgScale", "showKills", "showKillC", "showDeaths", "showKD", "showScore", "showStreak", "speedOffX",
    "speedOffY", "speedScale", "speedOpacity", "speedColor", "speedColorMax", "nametagOpac", "nametagScale",
    "nametagStyle", "healthNum", "healthColT", "healthColE", "objOpac", "adsObjOpac", "hideNonTrade", "showMinimap",
    "minimapScale", "minimapZoom", "miniMapHudScale", "scrollDir", "invertY", "challMode", "weaponBob",
    "weaponLean", "weaponRot", "weaponOffX", "weaponOffY", "weaponOffZ", "weaponADSOffY", "weapSwapY",
    "weapReloadY", "adsFovMlt", "aimAnim", "hideADS", "showHands", "showWeapon", "showWeaponSec", "showWeaponMel",
    "leftHand", "roundArms", "wallLeanMlt", "wallLean",
    "webgpu", "noPaintAnim", // v10.0.2
    "noVideoSkins",          // v10.0.3
};

static int advanced_only(const char *row, const char *row_end) {
    char key[64];
    StrBuf sb = {0};
    sb_append_n(&sb, row, (size_t) (row_end - row));
    char *r = sb_finish(&sb);
    const int found = extract_set_setting_key(r, key, sizeof(key));
    free(r);
    if (!found) return 0;
    for (size_t i = 0; i < sizeof(ADVANCED_ONLY) / sizeof(ADVANCED_ONLY[0]); i++) {
        if (!strcmp(ADVANCED_ONLY[i], key)) return 1;
    }
    return 0;
}

static int matches(const char *text, const char *query) {
    return query[0] && strstr(text, query) != NULL;
}

// windows[0].getSettings() of one holder body (a captured tab's #settHolder content, the
// Client tab) filtered by `query`; categories already emitted (`seen`) are skipped.
static void search_holder(StrBuf *out, const char *body, const char *query, StrBuf *seen, int *keybinds) {
    const char *p = body;
    while (p && (p = strstr(p, "<div class=\"")) != NULL) {
        const char *end = div_end(p);
        if (!end) break;
        if (!strncmp(p, "<div class=\"setHed\"", 18)) {
            const char *bod = end;
            while (*bod == ' ' || *bod == '\n' || *bod == '\t') bod++;
            const char *bod_end = !strncmp(bod, "<div", 4) ? div_end(bod) : NULL;
            if (!bod_end) { p = end; continue; }
            char id[64] = "";
            const char *idp = strstr(p, "id=\"setHed_");
            if (idp && idp < end) {
                idp += strlen("id=\"setHed_");
                const size_t l = strcspn(idp, "\"");
                snprintf(id, sizeof(id), "%.*s", (int) (l < sizeof(id) ? l : sizeof(id) - 1), idp);
            }
            char key[80];
            snprintf(key, sizeof(key), "|%s|", id);
            if (id[0] && seen->data && strstr(seen->data, key)) { p = bod_end; continue; }
            char head[256];
            header_text(p, end, head, sizeof(head));
            const int head_match = matches(head, query);
            StrBuf rows = {0};
            const char *body_open_end = strchr(bod, '>') + 1;
            for (const char *r = body_open_end; r && (r = strstr(r, "<div class=\"settName\"")) && r < bod_end;) {
                const char *r_end = div_end(r);
                if (!r_end || r_end > bod_end) break;
                const char *tag_end = strchr(r, '>');
                char tag[512];
                snprintf(tag, sizeof(tag), "%.*s", (int) (tag_end - r < (long) sizeof(tag) ? tag_end - r : (long) sizeof(tag) - 1), r);
                int hidden = strstr(tag, "display:none") != NULL;
                // a row crosshairSho / crosshairShoM shows or hides: its hide for the current types
                // (getSettings leaves `hide` rows out of a search, deob-10.0.7.js:218149)
                const char *idp = strstr(tag, "id=\"");
                if (idp) {
                    char row_id[64];
                    idp += 4;
                    const size_t l = strcspn(idp, "\"");
                    if (l > 4 && l < sizeof(row_id) && !strncmp(idp + l - 4, "_div", 4)) {
                        snprintf(row_id, sizeof(row_id), "%.*s", (int) (l - 4), idp);
                        const int rule = crosshair_row_hidden(row_id);
                        if (rule >= 0) hidden = rule;
                    }
                }
                char label[256];
                row_label(r, r_end, label, sizeof(label));
                const int basic_skip = menu_ui()->settings_view == 0 && advanced_only(r, r_end);
                if (!hidden && !basic_skip && (head_match || matches(label, query))) sb_append_n(&rows, r, (size_t) (r_end - r));
                r = r_end;
            }
            if (rows.len) {
                // head + body with the display:none of an empty category dropped (cnt > 0)
                StrBuf hb = {0};
                sb_append_n(&hb, p, (size_t) (end - p));
                sb_append_n(&hb, bod, (size_t) (body_open_end - bod));
                char *hs = sb_finish(&hb);
                StrBuf fixed = {0};
                sb_append_replace_all(&fixed, hs, " style=\"display:none\"", "");
                free(hs);
                sb_append(out, fixed.data);
                sb_free(&fixed);
                sb_append(out, rows.data);
                sb_append(out, "</div>");
                if (id[0]) sb_appendf(seen, "|%s|", id);
            }
            sb_free(&rows);
            p = bod_end;
            continue;
        }
        if (!strncmp(p, "<div class=\"setBodH\"", 20) && strstr(p, "showWindow(7)") && strstr(p, "showWindow(7)") < end) {
            char keybinds_label[128];
            snprintf(keybinds_label, sizeof(keybinds_label), "%s", I18N("settings.controls.change", "Keybinds"));
            for (char *c = keybinds_label; *c; c++) *c = (char) tolower((unsigned char) *c);
            if (!*keybinds && matches(keybinds_label, query)) { // searchMatches({name: "settings.controls.change"})
                sb_append_n(out, p, (size_t) (end - p));
                *keybinds = 1;
            }
        }
        p = end;
    }
}

// The #settHolder content of the current view's search for `query` (lower-cased).
static char *search_html(const char *query) {
    const int view = 1; // every category (the advanced tabs)
    StrBuf out = {0}, seen = {0};
    int keybinds = 0;
    // getSettings: the Shader Inputs block when searchMatches({name: "settings.shaders.header"}) (deob-10.0.7.js:218099)
    char shader_label[128];
    snprintf(shader_label, sizeof(shader_label), "%s", I18N("settings.shaders.header", "Shader Inputs"));
    for (char *c = shader_label; *c; c++) *c = (char) tolower((unsigned char) *c);
    if (matches(shader_label, query)) {
        char *rows = ui_settings_shader_html();
        if (rows) sb_append(&out, rows);
        free(rows);
    }
    // the Backup Settings row when searchMatches({name: "settings.backup"}), signed in or not
    // (deob-10.0.7.js:218120-218122; ui_windows.c adds it to the General tab for an account)
    char backup_label[128];
    snprintf(backup_label, sizeof(backup_label), "%s", I18N("settings.backup", "Backup Settings"));
    for (char *c = backup_label; *c; c++) *c = (char) tolower((unsigned char) *c);
    if (matches(backup_label, query)) {
        sb_appendf(&out, "<div class='setBodH'><div class=\"settName\" style=\"margin-top:15px\">\n\t\t\t\t%s\n\t\t\t\t<div class=\"settingsBtn\" style=\"width: auto;\" onclick=\"uploadSettings()\">Upload</div>\n\t\t\t\t<div class=\"settingsBtn\" style=\"width: auto;\" onclick=\"fetchSettings()\">Download</div>\n\t\t\t</div></div>",
                   I18N("settings.backup", "Backup Settings"));
    }
    for (int tab = 0; tab < ui_settings_view_tab_count(view); tab++) {
        const char *tpl = ui_settings_view_tab_html(view, tab);
        const char *holder = strstr(tpl, "<div id=\"settHolder\">");
        if (!holder) continue;
        char *ext = ui_client_settings_extend_tab(holder); // Default Region list, the Sound tab's client rows
        search_holder(&out, ext ? ext : holder, query, &seen, &keybinds);
        free(ext);
    }
    char *client_rows = ui_client_settings_tab_html(1); // Settings > Client (ui_client_settings.c)
    if (client_rows) search_holder(&out, client_rows, query, &seen, &keybinds);
    free(client_rows);
    sb_free(&seen);
    if (!out.len) sb_appendf(&out, "<div class=\"setHed\">%s</div>", I18N("settings.none", "No settings found"));
    return sb_finish(&out);
}

// windows[0].getTabs() with tabIndex -1 (searching): no tab marked, transparent borders.
static void search_tabs(void) {
    HtmlElem layout = html_dom_by_id("settingsTabLayout");
    if (!layout) return;
    const int view = menu_ui()->settings_view;
    StrBuf sb = {0};
    const int tabs = ui_settings_view_tab_count(view);
    for (int t = 0; t < tabs; t++) {
        if (t) sb_append(&sb, "\n");
        sb_appendf(&sb, "<div class=\"settingTab\" style=\"border-bottom: 5px solid transparent\" onmouseenter=\"playTick()\" "
                        "onclick=\"playSelect(0.1);window.windows[0].changeTab(%d)\">", t);
        sb_append_esc(&sb, ui_settings_view_tab_name(view, t));
        sb_append(&sb, "</div>");
    }
    const int client = ui_client_settings_tab();
    if (client >= 0)
        sb_appendf(&sb, "\n<div class=\"settingTab\" style=\"border-bottom: 5px solid transparent\" onmouseenter=\"playTick()\" "
                        "onclick=\"playSelect(0.1);window.windows[0].changeTab(%d)\">%s</div>", client,
                   I18N("settings.client.header", "Client"));
    html_dom_set_html(layout, sb.data ? sb.data : "");
    sb_free(&sb);
    i18n_translate_tree(layout); // the captured (English) tab names
}

void ui_settings_search(const char *query) {
    // settingSearch = settSearch.value (untrimmed); searchMatches lowercases both sides.
    char q[128];
    snprintf(q, sizeof(q), "%s", query ? query : "");
    str_tolower(q);
    HtmlElem holder = html_dom_by_id("settHolder");
    if (!holder) return;
    if (!q[0]) { // changeTab(tabIndex = 0)
        menu_ui()->settings_tab = 0;
        menu_show_window(1, 1);
        return;
    }
    menu_ui()->settings_tab = -1; // windows[0].tabIndex = -1
    search_tabs();
    char *html = search_html(q);
    html_dom_set_html(holder, html);
    free(html);
    i18n_translate_tree(holder); // the captured (English) rows
    ui_settings_apply_values(holder);
}

// windows[0].collapseFolder(hd)
void ui_settings_collapse_folder(const HtmlElem header) {
    char id[96];
    if (!header || html_dom_get_attr(header, "id", id, sizeof(id)) < 0 || strncmp(id, "setHed_", 7)) return;
    char body_id[104];
    snprintf(body_id, sizeof(body_id), "setBod_%s", id + 7);
    HtmlElem body = html_dom_by_id(body_id);
    HtmlElem icon = html_dom_query(header, ".plusOrMinus");
    if (!body) return;
    const int closed = inline_display_is_none(body);
    html_dom_set_display(body, closed ? "" : "none");
    if (icon) html_dom_set_text(icon, closed ? "keyboard_arrow_down" : "keyboard_arrow_right");
}

// ---------------------------------------------------------------- game side

static float parse_float(const char *value, const float fallback) {
    double d;
    return string_is_number(value, &d) ? (float) d : fallback;
}

static int parse_bool(const char *value) {
    if (!value) return 0;
    if (!strcmp(value, "true")) return 1;
    if (!strcmp(value, "false")) return 0;
    double d;
    return string_is_number(value, &d) ? d != 0.0 : value[0] != 0;
}

void client_apply_setting(Client *client, const char *key, const char *value) {
    MenuUi *ui = menu_ui();
    ClientSettings *s = &ui->settings;
    UiInputSettings *in = ui_controls_settings();
    UiControllerInput *cntrl = ui_controls_cntrl_input();
    if (!key || !value) return;
#ifdef UI_HAVE_RENDER_SETTINGS
    // display/render settings (frame cap, resolution, shadows, crosshair flags, ...)
    if (client_apply_render_setting(client, key, value)) return;
#endif
    // SOUND.setVolume: sound, voiceVolume, ambientVolume, gunsVolume, playerVolume,
    // uiVolume, assetVolume (also mirrored below for the settings readers).
    audio_apply_setting(key, value);

    // Read every frame by the input code (ui_controls_fill_input: sensitivityX/Y,
    // aimSensitivityX/Y while the right button is held, invertY) and the camera
    // (fov, adsFovMlt in main.c's zoom, fpsFOV for the first-person scene).

    if (!strcmp(key, "sensitivityX")) s->sensitivity_x = parse_float(value, s->sensitivity_x);
    else if (!strcmp(key, "sensitivityY")) s->sensitivity_y = parse_float(value, s->sensitivity_y);
    else if (!strcmp(key, "aimSensitivityX")) s->aim_sensitivity_x = parse_float(value, s->aim_sensitivity_x);
    else if (!strcmp(key, "aimSensitivityY")) s->aim_sensitivity_y = parse_float(value, s->aim_sensitivity_y);
    else if (!strcmp(key, "invertY")) s->invert_y = parse_bool(value);
    else if (!strcmp(key, "fov")) {
        s->fov = parse_float(value, s->fov);
        // Krunker's fov setting is the (vertical, three.js) camera fov in degrees.
        if (client && s->fov >= 10.0f && s->fov <= 179.0f) client->camera.fov = s->fov * (float) M_PI / 180.0f;
    }
    else if (!strcmp(key, "adsFovMlt")) s->ads_fov_mlt = parse_float(value, s->ads_fov_mlt);
    else if (!strcmp(key, "scaleUI")) s->scale_ui = parse_float(value, s->scale_ui);
    else if (!strcmp(key, "uiScaling")) s->ui_scaling = parse_bool(value);
    else if (!strcmp(key, "resolution")) s->resolution_pct = (int) parse_float(value, (float) s->resolution_pct);
    else if (!strcmp(key, "shadows")) s->shadows = parse_bool(value);
    else if (!strcmp(key, "softShad")) s->soft_shadows = parse_bool(value);
    else if (!strcmp(key, "highResShad")) s->high_res_shadows = parse_bool(value);
    else if (!strcmp(key, "ambientShading")) s->ambient_shading = parse_bool(value);
    else if (!strcmp(key, "showFPS")) {
        s->show_fps = parse_bool(value);
        // Krunker toggles #fpsDisplay with this setting; hud_ui.c's visibility pass reads
        // menu_ui()->settings.show_fps for the in-game writes, this covers a live change.
        HtmlElem fps = html_dom_by_id("fpsDisplay");
        if (fps) html_dom_set_display(fps, s->show_fps ? "" : "none");
    }
    else if (!strcmp(key, "speedScale")) s->speed_scale = parse_float(value, s->speed_scale);
    else if (!strcmp(key, "dmgScale")) s->dmg_scale = parse_float(value, s->dmg_scale);
    else if (!strcmp(key, "ambientVolume")) s->ambient_volume = parse_float(value, s->ambient_volume);
    else if (!strcmp(key, "gunsVolume")) s->guns_volume = parse_float(value, s->guns_volume);
    else if (!strcmp(key, "playerVolume")) s->player_volume = parse_float(value, s->player_volume);
    else if (!strcmp(key, "uiVolume")) s->ui_volume = parse_float(value, s->ui_volume);
    else if (!strcmp(key, "fpsFOV")) in->fps_fov = parse_float(value, in->fps_fov);
    else if (!strcmp(key, "scrollDir")) in->scroll_dir = parse_bool(value);
    else if (!strcmp(key, "slidCont")) in->slid_cont = parse_bool(value); // settings.tmp.slidCont, sent in the next ENT
    else if (!strcmp(key, "challMode")) in->chall_mode = parse_bool(value); // WP-C: settings.tmp.challMode, sent in the next ENT
    // flickClamp.set: CONTROLS.flickClamp = parseInt(v); mouseFlick.set: mouseSkipFix = !!v (v10.js:203398)
    else if (!strcmp(key, "mouseFlick")) in->mouse_flick = parse_bool(value), client_mouse_settings_changed();
    else if (!strcmp(key, "flickClamp")) in->flick_clamp = (float) (int) parse_float(value, in->flick_clamp), client_mouse_settings_changed();
    else if (!strcmp(key, "rawMouse")) in->raw_mouse = parse_bool(value), client_mouse_settings_changed(); // toggleMouseInputs
    else if (!strcmp(key, "aimFreezeFix")) in->aim_freeze_fix = parse_bool(value); // the main loop's pacing (main.c)
    else if (!strcmp(key, "showWeapon")) in->show_weapon = parse_bool(value);
    else if (!strcmp(key, "showWeaponSec")) in->show_weapon_sec = parse_bool(value);
    else if (!strcmp(key, "showWeaponMel")) in->show_weapon_mel = parse_bool(value);
    else if (!strcmp(key, "shwChat")) {
        in->shw_chat = (int) parse_float(value, (float) in->shw_chat);
        ui_controls_apply_chat_visibility();
    }
    else if (!strcmp(key, "sound")) in->master_volume = parse_float(value, in->master_volume);
    else if (!strcmp(key, "voiceVolume")) in->voice_volume = parse_float(value, in->voice_volume);
    else if (!strcmp(key, "assetVolume")) in->asset_volume = parse_float(value, in->asset_volume);
    // Controller settings -> CONTROLS.cntrlInput (134.js: the sensitivities are stored x5)
    else if (!strcmp(key, "sensitivityXCntrl")) cntrl->sens_x = parse_float(value, cntrl->sens_x / 5.0f) * 5.0f;
    else if (!strcmp(key, "sensitivityYCntrl")) cntrl->sens_y = parse_float(value, cntrl->sens_y / 5.0f) * 5.0f;
    else if (!strcmp(key, "aimSensitivityXCntrl")) cntrl->aim_x = parse_float(value, cntrl->aim_x / 5.0f) * 5.0f;
    else if (!strcmp(key, "aimSensitivityYCntrl")) cntrl->aim_y = parse_float(value, cntrl->aim_y / 5.0f) * 5.0f;
    else if (!strcmp(key, "deadZoneL")) cntrl->dead_zone_l = parse_float(value, cntrl->dead_zone_l);
    else if (!strcmp(key, "deadZoneR")) cntrl->dead_zone_r = parse_float(value, cntrl->dead_zone_r);
    else if (!strcmp(key, "triggerThres")) cntrl->trigger_thres = parse_float(value, cntrl->trigger_thres);
    else if (!strcmp(key, "invertYCntrl")) cntrl->invert = parse_bool(value);
    else if (!strcmp(key, "vibration")) cntrl->vibration = parse_bool(value);
    else if (!strcmp(key, "vibrationMlt")) cntrl->vibration_mlt = parse_float(value, cntrl->vibration_mlt); // v10
    else if (!strcmp(key, "disableCons")) gamepad_set_disabled(parse_bool(value)); // v10 toggleGamepad
    else if (!strcmp(key, "gradSpeed")) {
        cntrl->grad_speed = parse_bool(value);
        ui_controls_set_speed_limit(1.0f); // q.speedLmt = 1
    }
    else if (!strcmp(key, "audioInput")) voice_set_audio_input(value); // settings.tmp.audioInput
    // settings.list.lang.set: i18n.setLocale(v) (saved as krk_lang). v10 then closes the open window
    // (toggleWindow(false)) so it renders in the new language next time; here the page and the
    // open window re-render in place (i18n listeners: menu_ui.c), which needs no restart either.
    else if (!strcmp(key, "lang")) i18n_set_locale(value);
    else if (!strcmp(key, "micQuality") || !strcmp(key, "micVolume") || !strcmp(key, "voiceChatType") || !strcmp(key, "voiceDistance") ||
             !strcmp(key, "muteSpec") || !strcmp(key, "voiceChatTrigger"))
        voice_apply_setting(key, value); // WP-E: v7 voice chat settings (voice.c)
    else return; // cosmetic Krunker settings the engine has no counterpart for (kept in the store only)

    KN_LOG_VERBOSE2("[ui] setting %s=%s\n", key, value);
}

// ---------------------------------------------------------------- Shader Inputs (mod post passes)

// JS's String(number) for the row values (0.01, 1, 0.37)
static void js_num(char *out, const size_t n, const float v) {
    snprintf(out, n, "%.7g", (double) v);
}

// getSettings' Shader Inputs block (deob-10.0.7.js:218099-218120): a header, then per pass its switch row and one
// row per parameter (a switch, or a number box + range); NULL while no pass exists (shaderInputs.length == 0)
char *ui_settings_shader_html(void) {
    const int passes = mod_shader_count();
    if (!passes) return NULL;
    StrBuf out = {0};
    sb_appendf(&out, "<div class='setHed'>%s</div><div class='setBodH'>", I18N("settings.shaders.header", "Shader Inputs"));
    for (int i = 0; i < passes; i++) {
        for (int j = 0; j < mod_shader_input_count(i); j++) {
            const ModShaderInput *in = mod_shader_input(i, j);
            char name[sizeof(in->name)];
            size_t k = 0;
            for (const char *c = in->name; *c && k + 1 < sizeof(name); c++) // name.replace(/[^\w +#]/gim, "")
                if (isalnum((unsigned char) *c) || *c == '_' || *c == ' ' || *c == '+' || *c == '#') name[k++] = *c;
            name[k] = 0;
            sb_appendf(&out, "<div class=\"settName\" style=\"margin-top:15px\">%s", name);
            if (in->toggle) {
                sb_appendf(&out, "<label class='switch' style='margin-left:10px'><input type='checkbox' onclick='setShaderInput(%d, %d, this.checked)' %s>"
                                 "<span class='slider'></span></label>", i, j, in->val != 0.0f ? "checked" : "");
            } else {
                char lo[32], hi[32], st[32], val[32];
                js_num(lo, sizeof(lo), in->min);
                js_num(hi, sizeof(hi), in->max);
                js_num(st, sizeof(st), in->step);
                js_num(val, sizeof(val), in->val);
                sb_appendf(&out, "<input type='number' class='sliderVal' id='shader_input_%d_%d' min='%s' max='%s' value='%s' "
                                 "onkeypress='return delayExecute2(%d, %d, this)' style='margin-right:0px;border-width:0px' />"
                                 "<div class='slidecontainer'><input type='range' id='shader_%d_%d' min='%s' max='%s' step='%s' value='%s' "
                                 "class='sliderM' oninput='setShaderInput(%d, %d, this.value)'></div>",
                           i, j, lo, hi, val, i, j, i, j, lo, hi, st, val, i, j);
            }
            sb_append(&out, "</div>");
        }
    }
    sb_append(&out, "</div>");
    return sb_finish(&out);
}

// setShaderInput(i, j, v) (deob:216668-216673): the row takes the (clamped) value, its range and number box show it
static void shader_input_set(const int i, const int j, const char *value) {
    mod_shader_set_input(i, j, value);
    const ModShaderInput *in = mod_shader_input(i, j);
    if (!in || in->toggle) return;
    char id[48], val[32];
    js_num(val, sizeof(val), in->val);
    snprintf(id, sizeof(id), "shader_%d_%d", i, j);
    HtmlElem el = html_dom_by_id(id);
    if (el) html_dom_set_value(el, val);
    snprintf(id, sizeof(id), "shader_input_%d_%d", i, j);
    el = html_dom_by_id(id);
    if (el) html_dom_set_value(el, val);
}

// delayExecute2(i, j, el, ms = 600): a key press in a row's number box sets the row 600 ms later (one timer a row)
typedef struct {
    int pass, index;
    HtmlElem el;
} ShaderDelay;
static int g_shader_timers[MOD_SHADER_MAX_PASSES][MOD_SHADER_MAX_INPUTS];

static void shader_delay_fire(void *user) {
    ShaderDelay *d = user;
    g_shader_timers[d->pass][d->index] = 0;
    char value[64];
    if (d->el && html_dom_get_value(d->el, value, sizeof(value)) >= 0) shader_input_set(d->pass, d->index, value);
    free(d);
}

static void shader_delay(const int i, const int j, const HtmlElem el) {
    if (i < 0 || i >= MOD_SHADER_MAX_PASSES || j < 0 || j >= MOD_SHADER_MAX_INPUTS || !el) return;
    if (g_shader_timers[i][j]) html_timer_cancel(g_shader_timers[i][j]); // clearTimeout (its ShaderDelay is the timer's)
    ShaderDelay *d = calloc(1, sizeof(*d));
    if (!d) return;
    d->pass = i;
    d->index = j;
    d->el = el;
    g_shader_timers[i][j] = html_timer_add(600.0, shader_delay_fire, d);
}

// ---------------------------------------------------------------- inline handlers

static const char *arg_text(const HtmlEvent *ev, const HtmlArg *args, const int argc, const int i, char *buf, const size_t n) {
    if (i >= argc) return "";
    const HtmlArg *a = &args[i];
    switch (a->kind) {
        case HTML_ARG_STR: return a->str ? a->str : "";
        case HTML_ARG_NUM: snprintf(buf, n, "%.15g", a->num); return buf;
        case HTML_ARG_BOOL: return a->num != 0.0 ? "true" : "false";
        case HTML_ARG_THIS_CHECKED: return ev && ev->checked ? "true" : "false";
        case HTML_ARG_THIS_VALUE:
            if (ev && ev->value && ev->value[0]) return ev->value;
            if (ev && ev->target && html_dom_get_value(ev->target, buf, n) >= 0) return buf; // <select> snapshot reads ""
            return "";
        default: return "";
    }
}

// window.delayExecute(key, el, ms): on every key press in a slider's number box, the
// setting takes the box's value on the next frame (requestAnimationFrame: after the
// pressed key changed it).
typedef struct {
    char key[64];
    HtmlElem el;
} DelayedSet;

static void delayed_set_fire(void *user) {
    DelayedSet *d = user;
    char value[64];
    if (d->el && html_dom_get_value(d->el, value, sizeof(value)) >= 0) {
        ui_settings_set_string(d->key, value);
        ui_settings_user_changed(d->key);
    }
    free(d);
}

static void delay_execute(const char *key, const HtmlElem el) {
    if (!key || !*key || !el) return;
    DelayedSet *d = calloc(1, sizeof(*d));
    if (!d) return;
    snprintf(d->key, sizeof(d->key), "%s", key);
    d->el = el;
    html_timer_add(0.0, delayed_set_fire, d);
}

// window.aspectSelect(key, select): the Presets <select> of Aspect Ratio writes its pick
// ("Native" = "", else config.customRatios[i]: the option text) into #slid_<key>, goes back
// to "Presets" and sets the setting.
static void aspect_select(const char *key, const HtmlElem select, const char *picked) {
    char id[96], value[64];
    snprintf(value, sizeof(value), "%s", picked && strcmp(picked, "Native") ? picked : "");
    snprintf(id, sizeof(id), "slid_%s", key);
    HtmlElem box = html_dom_by_id(id);
    if (box) html_dom_set_value(box, value);
    if (select) html_dom_set_value(select, "");
    ui_settings_set_string(key, value);
    ui_settings_user_changed(key);
}

// windows[0].toggleType(this): settingType = checked ? "advanced" : "basic",
// saveVal("krk_advanced", ~~checked), updateWindow(1) (a tab the other view lacks -> 0).
static void toggle_type(const int advanced) {
    MenuUi *ui = menu_ui();
    ui->settings_view = !!advanced;
    html_storage_set("krk_advanced", advanced ? "1" : "0");
    const int client = ui_client_settings_tab(); // -1 on web: no Client tab to keep
    if (!(client >= 0 && ui->settings_tab == client) && (ui->settings_tab < 0 || ui->settings_tab >= ui_settings_view_tab_count(ui->settings_view)))
        ui->settings_tab = 0;
    menu_rerender_if_open(1);
}

// window.importSettingsPopup(): genericPopup with the import <textarea id="importTxt">.
static void import_popup(void) {
    HtmlElem holder = html_dom_by_id("popupHolder"), pop = html_dom_by_id("genericPop");
    if (!pop) {
        ui_settings_import_prompt();
        return;
    }
    ui_loadout_clear_pops(); // resetPops()
    html_dom_set_attr(pop, "class", "importPop");
    html_dom_set_attr(pop, "style", "");
    html_dom_set_html(pop, "<div class=\"pubHed\">Import Settings</div><div style=\"color:rgba(255,255,255,0.7);font-size:19px;text-align:center;margin-bottom:15px;\">"
                           "Copy Paste Settings Text Here</div><textarea id=\"importTxt\" rows=\"3\" onkeydown=\"if(event.keyCode == 13) importSettings();\"></textarea>"
                           "<div class=\"mapFndB\" onclick=\"importSettings()\" onmouseover=\"playTick(0.1)\" style=\"margin-left: 0px;margin-top: 10px;background-color:#4ca9f5;width: 380px;\">Import</div>");
    html_dom_set_display(pop, "block");
    if (holder) html_dom_set_display(holder, "block");
    HtmlElem txt = html_dom_by_id("importTxt");
    if (txt) html_dom_focus(txt);
    menu_schedule_rect();
}

// window.importSettings(): the popup's text through settings.import, then clearPops().
static void import_settings(const char *text_arg) {
    if (text_arg && *text_arg) {
        if (ui_settings_import_text(text_arg)) menu_rerender_if_open(1);
        return;
    }
    HtmlElem txt = html_dom_by_id("importTxt");
    if (!txt) {
        import_popup();
        return;
    }
    char *buf = malloc(UI_SETTINGS_IMPORT_MAX);
    if (buf && html_dom_get_value(txt, buf, UI_SETTINGS_IMPORT_MAX) >= 0 && buf[0] && ui_settings_import_text(buf)) menu_rerender_if_open(1);
    free(buf);
    ui_loadout_clear_pops();
}

// An element argument (`this`): the web backend passes its id, the native engine the event
// target (the element whose handler runs).
static HtmlElem arg_elem(const HtmlEvent *ev, const HtmlArg *args, const int argc, const int i) {
    if (i < argc && args[i].kind == HTML_ARG_THIS && args[i].num > 0) return (HtmlElem) args[i].num;
    return ev ? ev->target : 0;
}

// Inline handlers this module owns (ui_handlers.c h_fallback); -1 = not ours.
int ui_settings_handle(const char *name, const HtmlEvent *ev, const HtmlArg *args, const int argc) {
    if (!name) return -1;
    char buf[256];
    if (!strcmp(name, "delayExecute") || !strcmp(name, "window.delayExecute")) {
        const HtmlElem el = arg_elem(ev, args, argc, 1);
        delay_execute(arg_text(ev, args, argc, 0, buf, sizeof(buf)), el);
        return 1; // `return true`
    }
    if (!strcmp(name, "setShaderInput")) {
        const int i = (int) strtol(arg_text(ev, args, argc, 0, buf, sizeof(buf)), NULL, 10);
        const int j = (int) strtol(arg_text(ev, args, argc, 1, buf, sizeof(buf)), NULL, 10);
        shader_input_set(i, j, arg_text(ev, args, argc, 2, buf, sizeof(buf)));
        return 1;
    }
    if (!strcmp(name, "delayExecute2")) {
        const int i = (int) strtol(arg_text(ev, args, argc, 0, buf, sizeof(buf)), NULL, 10);
        const int j = (int) strtol(arg_text(ev, args, argc, 1, buf, sizeof(buf)), NULL, 10);
        shader_delay(i, j, arg_elem(ev, args, argc, 2));
        return 1; // `return true`
    }
    if (!strcmp(name, "aspectSelect")) {
        char picked[64] = "";
        const HtmlElem sel = arg_elem(ev, args, argc, 1);
        if (sel) html_dom_get_value(sel, picked, sizeof(picked));
        aspect_select(arg_text(ev, args, argc, 0, buf, sizeof(buf)), sel, picked);
        return 1;
    }
    if (!strcmp(name, "windows.0.toggleType")) {
        toggle_type(ev ? ev->checked : 0);
        return 1;
    }
    if (!strcmp(name, "selectSettingPre")) { // the #settingsPreset select (this.value) or a preset box (a number)
        const char *v = arg_text(ev, args, argc, 0, buf, sizeof(buf));
        ui_settings_select_preset(*v ? (int) strtol(v, NULL, 10) : 2);
        return 1;
    }
    if (!strcmp(name, "importSettingsPopup")) {
        import_popup();
        return 1;
    }
    if (!strcmp(name, "windows.0.changeWep")) { // currWep = parseInt(this.value); updateWindow(1)
        const HtmlElem sel = argc > 0 && args[0].kind == HTML_ARG_NUM ? 0 : arg_elem(ev, args, argc, 0);
        char v[16] = "";
        if (argc > 0 && args[0].kind == HTML_ARG_NUM) snprintf(v, sizeof(v), "%d", (int) args[0].num); // a script's index
        else if (sel) html_dom_get_value(sel, v, sizeof(v));
        else if (ev && ev->value) snprintf(v, sizeof(v), "%s", ev->value);
        g_curr_wep = (int) strtol(v, NULL, 10);
        menu_rerender_if_open(1);
        return 1;
    }
    if (!strcmp(name, "windows.0.applyAllWeps") || !strcmp(name, "windows.0.resetAllWeps")) {
        per_weapon_all(arg_text(ev, args, argc, 0, buf, sizeof(buf)), name[10] == 'r');
        return 1;
    }
    if (!strcmp(name, "importSettings")) {
        import_settings(argc > 0 && args[0].kind == HTML_ARG_STR ? args[0].str : NULL);
        return 1;
    }
    return -1;
}
