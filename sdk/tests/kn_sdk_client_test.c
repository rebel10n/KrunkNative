#include <kn_sdk_client.h>
#include <kn_wire.h>
#include <cJSON.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pl_calls = 0;
static int g_pl_last = -1;

static void on_pointer_lock(int locked, void *user) {
    (void) user;
    g_pl_calls++;
    g_pl_last = locked;
}

static int g_tx_frames = 0;
static uint8_t g_last_frame[512];
static size_t g_last_frame_len = 0;

static void on_knw_tx(const uint8_t *frame, size_t len, void *user) {
    (void) user;
    g_tx_frames++;
    assert(len <= sizeof(g_last_frame));
    memcpy(g_last_frame, frame, len);
    g_last_frame_len = len;
}

static int g_ev_calls = 0;
static char g_ev_channel[64];
static uint8_t g_ev_payload[128];
static size_t g_ev_payload_len = 0;

static void on_custom_event(const char *channel, const uint8_t *payload, size_t len, void *user) {
    (void) user;
    g_ev_calls++;
    snprintf(g_ev_channel, sizeof(g_ev_channel), "%s", channel ? channel : "");
    assert(len <= sizeof(g_ev_payload));
    if (len > 0 && payload) memcpy(g_ev_payload, payload, len);
    g_ev_payload_len = len;
}

static int nearf(float a, float b) {
    return fabsf(a - b) < 1e-4f;
}

static void test_settings_json_roundtrip(void) {
    kn_sdk_client_reset();

    const char *in_json =
        "{"
        "\"fov\":105.5,"
        "\"weaponFov\":82,"
        "\"sensitivityX\":1.75,"
        "\"sensitivityY\":1.25,"
        "\"aimSensitivity\":0.65,"
        "\"invertY\":true,"
        "\"preset\":\"low\","
        "\"renderScale\":0.9,"
        "\"shadows\":true,"
        "\"antialias\":false,"
        "\"masterVolume\":0.45,"
        "\"sfxVolume\":0.8,"
        "\"showViewmodel\":false,"
        "\"leftHanded\":true,"
        "\"crosshair\":{\"type\":2,\"color\":\"#00ff88\",\"always\":true},"
        "\"keybinds\":{\"jump\":\"Space\",\"crouch\":\"ShiftLeft\"}"
        "}";

    assert(kn_sdk_client_apply_settings_json(in_json) == 1);
    assert(kn_sdk_client_apply_settings_json("{not valid json") == 0);

    char out[2048];
    const size_t n = kn_sdk_client_get_settings_json(out, sizeof(out));
    assert(n > 0 && n < sizeof(out));

    cJSON *root = cJSON_Parse(out);
    assert(root != NULL);
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "fov")->valuedouble, 105.5f));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "weaponFov")->valuedouble, 82.0f));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "sensitivityX")->valuedouble, 1.75f));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "sensitivityY")->valuedouble, 1.25f));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "aimSensitivity")->valuedouble, 0.65f));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "invertY")));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "renderScale")->valuedouble, 0.9f));
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(root, "preset")->valuestring, "low") == 0);
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "shadows")));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "antialias")));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "masterVolume")->valuedouble, 0.45f));
    assert(nearf((float) cJSON_GetObjectItemCaseSensitive(root, "sfxVolume")->valuedouble, 0.8f));
    assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root, "showViewmodel")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "leftHanded")));

    cJSON *ch = cJSON_GetObjectItemCaseSensitive(root, "crosshair");
    assert(cJSON_IsObject(ch));
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(ch, "color")->valuestring, "#00ff88") == 0);

    cJSON *kb = cJSON_GetObjectItemCaseSensitive(root, "keybinds");
    assert(cJSON_IsObject(kb));
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(kb, "jump")->valuestring, "Space") == 0);
    cJSON_Delete(root);
    printf("  [ok] settings JSON round-trip\n");
}

static void test_input_focus_and_pointer_lock(void) {
    kn_sdk_client_reset();
    g_pl_calls = 0;
    g_pl_last = -1;
    kn_sdk_client_set_pointer_lock_cb(on_pointer_lock, NULL);

    assert(kn_sdk_client_get_input_focus() == 1);
    assert(kn_sdk_client_get_pointer_lock() == 0);

    // Canvas focused -> pointer lock succeeds and fires callback.
    kn_sdk_client_set_pointer_lock(1);
    assert(kn_sdk_client_get_pointer_lock() == 1);
    assert(g_pl_calls == 1 && g_pl_last == 1);

    // Switching focus to host UI modal releases pointer lock.
    kn_sdk_client_set_input_focus(0);
    assert(kn_sdk_client_get_input_focus() == 0);
    assert(kn_sdk_client_get_pointer_lock() == 0);
    assert(g_pl_calls == 2 && g_pl_last == 0);

    // While UI modal has focus, pointer lock request stays gated off.
    kn_sdk_client_set_pointer_lock(1);
    assert(kn_sdk_client_get_pointer_lock() == 0);

    // Returning focus to canvas allows pointer lock again.
    kn_sdk_client_set_input_focus(1);
    kn_sdk_client_set_pointer_lock(1);
    assert(kn_sdk_client_get_pointer_lock() == 1);
    assert(g_pl_calls == 3 && g_pl_last == 1);
    printf("  [ok] input focus gating and pointer lock callbacks\n");
}

static void test_custom_event_knw1_framing(void) {
    kn_sdk_client_reset();
    g_tx_frames = 0;
    g_last_frame_len = 0;
    g_ev_calls = 0;
    kn_sdk_client_set_knw_tx_cb(on_knw_tx, NULL);
    kn_sdk_client_set_custom_event_cb(on_custom_event, NULL);

    const uint8_t payload[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x42};
    assert(kn_sdk_client_send_custom_event("shop:buy", payload, sizeof(payload)) == 1);
    assert(g_tx_frames == 1);
    assert(g_last_frame_len >= 4);
    assert(g_last_frame[0] == KNW_MAGIC0 && g_last_frame[1] == KNW_MAGIC1);

    assert(kn_sdk_client_receive_knw_frame(g_last_frame, g_last_frame_len) == 1);
    assert(g_ev_calls == 1);
    assert(strcmp(g_ev_channel, "shop:buy") == 0);
    assert(g_ev_payload_len == sizeof(payload));
    assert(memcmp(g_ev_payload, payload, sizeof(payload)) == 0);
    printf("  [ok] KNW1 custom event framing and callback\n");
}

static void test_model_and_accessory_registries(void) {
    kn_sdk_client_reset();

    // Minimal OBJ box with Y in [2.0, 6.0] -> expected recenter_y = -4.0.
    const char *obj_src =
        "# test mesh\n"
        "v -1.0 2.0 -1.0\n"
        "v  1.0 2.0 -1.0\n"
        "v  0.0 6.0  1.0\n"
        "f 1 2 3\n";
    const unsigned gen0 = kn_sdk_registry_generation();

    assert(kn_sdk_register_class_model("cyber_agent", (const uint8_t *) obj_src, strlen(obj_src), 0, 1.25f, 0.5f) == 1);
    assert(kn_sdk_registry_generation() > gen0);

    KnSdkModelInfo info;
    const uint8_t *bytes = NULL;
    size_t blen = 0;
    assert(kn_sdk_find_class_model("cyber_agent", &info, &bytes, &blen) == 1);
    assert(info.format_glb == 0);
    assert(nearf(info.scale, 1.25f));
    assert(nearf(info.y_offset, 0.5f));
    assert(nearf(info.min_y, 2.0f));
    assert(nearf(info.max_y, 6.0f));
    assert(nearf(info.recenter_y, -4.0f));
    assert(info.vertex_count == 3 && info.face_count == 1);
    assert(bytes != NULL && blen == strlen(obj_src));

    // Register a custom viewmodel with offsets.
    assert(kn_sdk_register_viewmodel("railgun", (const uint8_t *) obj_src, strlen(obj_src), 0, 0.8f, 0.1f, -0.2f, 0.3f) == 1);
    assert(kn_sdk_find_viewmodel("railgun", &info, NULL, NULL) == 1);
    assert(nearf(info.scale, 0.8f));
    assert(nearf(info.off_x, 0.1f) && nearf(info.off_y, -0.2f) && nearf(info.off_z, 0.3f));

    // Reject invalid GLB header.
    const uint8_t bad_glb[16] = {0};
    assert(kn_sdk_register_class_model("bad_glb", bad_glb, sizeof(bad_glb), 1, 1.0f, 0.0f) == 0);

    // Modular accessories across slots for player 42.
    assert(kn_sdk_set_player_accessory(42, KN_ACC_HEAD, (const uint8_t *) obj_src, strlen(obj_src), 0, 1.1f) == 1);
    assert(kn_sdk_set_player_accessory(42, KN_ACC_BACK, (const uint8_t *) obj_src, strlen(obj_src), 0, 0.9f) == 1);
    assert(kn_sdk_set_player_accessory(42, KN_ACC_AURA, (const uint8_t *) obj_src, strlen(obj_src), 0, 2.0f) == 1);
    assert(kn_sdk_set_player_accessory(42, 99, (const uint8_t *) obj_src, strlen(obj_src), 0, 1.0f) == 0);

    KnSdkAccessoryInfo acc;
    assert(kn_sdk_get_player_accessory(42, KN_ACC_HEAD, &acc, NULL, NULL) == 1);
    assert(acc.active == 1 && nearf(acc.scale, 1.1f) && nearf(acc.recenter_y, -4.0f));
    assert(kn_sdk_get_player_accessory(42, KN_ACC_BACK, &acc, NULL, NULL) == 1);
    assert(nearf(acc.scale, 0.9f));
    assert(kn_sdk_get_player_accessory(42, KN_ACC_FACE, &acc, NULL, NULL) == 0);

    // Clear HEAD slot and confirm BACK/AURA remain.
    assert(kn_sdk_set_player_accessory(42, KN_ACC_HEAD, NULL, 0, 0, 0.0f) == 1);
    assert(kn_sdk_get_player_accessory(42, KN_ACC_HEAD, &acc, NULL, NULL) == 0);
    assert(kn_sdk_get_player_accessory(42, KN_ACC_AURA, &acc, NULL, NULL) == 1);
    printf("  [ok] in-memory OBJ/GLB model registry and modular accessory slots\n");
}

int main(void) {
    printf("kn_sdk_client_test:\n");
    test_settings_json_roundtrip();
    test_input_focus_and_pointer_lock();
    test_custom_event_knw1_framing();
    test_model_and_accessory_registries();
    printf("all kn_sdk_client_test checks passed.\n");
    return 0;
}
