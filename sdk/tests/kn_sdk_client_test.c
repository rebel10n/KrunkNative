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
    assert(kn_sdk_client_hide_default_hud() == 0);
    assert(kn_sdk_client_hide_crosshair() == 0);
    assert(kn_sdk_client_hide_default_weapon() == 0);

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
        "\"hideDefaultHud\":true,"
        "\"hideCrosshair\":true,"
        "\"hideDefaultWeapon\":true,"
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
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "hideDefaultHud")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "hideCrosshair")));
    assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "hideDefaultWeapon")));
    assert(kn_sdk_client_hide_default_hud() == 1);
    assert(kn_sdk_client_hide_crosshair() == 1);
    assert(kn_sdk_client_hide_default_weapon() == 1);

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

    // While UI modal has focus, pointer lock request and late notify stay gated off.
    kn_sdk_client_set_pointer_lock(1);
    assert(kn_sdk_client_get_pointer_lock() == 0);
    kn_sdk_client_notify_pointer_lock(1);
    assert(kn_sdk_client_get_pointer_lock() == 0);
    assert(g_pl_calls == 2 && g_pl_last == 0);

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

    // Oversized channel (>= 128 bytes) must be rejected cleanly.
    char big_channel[140];
    memset(big_channel, 'c', sizeof(big_channel) - 1);
    big_channel[sizeof(big_channel) - 1] = '\0';
    assert(kn_sdk_client_send_custom_event(big_channel, payload, sizeof(payload)) == 0);

    // Truncated KNW1 frame must be rejected without firing callback.
    assert(kn_sdk_client_receive_knw_frame(g_last_frame, g_last_frame_len - 2) == 0);
    assert(g_ev_calls == 1);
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

    // Reject oversized key (>= 64 bytes) so keys are never silently truncated.
    char long_key[80];
    memset(long_key, 'k', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    assert(kn_sdk_register_class_model(long_key, (const uint8_t *) obj_src, strlen(obj_src), 0, 1.0f, 0.0f) == 0);

    // Sanitize non-positive / NaN scale to 1.0f and verify unregistration.
    assert(kn_sdk_register_class_model("neg_scale", (const uint8_t *) obj_src, strlen(obj_src), 0, -2.5f, 0.0f) == 1);
    assert(kn_sdk_find_class_model("neg_scale", &info, NULL, NULL) == 1);
    assert(nearf(info.scale, 1.0f));
    assert(kn_sdk_register_class_model("neg_scale", NULL, 0, 0, 0.0f, 0.0f) == 1);
    assert(kn_sdk_find_class_model("neg_scale", &info, NULL, NULL) == 0);

    // Reject GLB with uint32 chunk0_len overflow (20u + 0xFFFFFFF0u wraps in 32-bit math).
    uint8_t overflow_glb[32] = {0};
    overflow_glb[0] = 'g'; overflow_glb[1] = 'l'; overflow_glb[2] = 'T'; overflow_glb[3] = 'F';
    overflow_glb[4] = 2;   // version 2
    overflow_glb[8] = 32;  // total_len = 32
    overflow_glb[12] = 0xF0; overflow_glb[13] = 0xFF; overflow_glb[14] = 0xFF; overflow_glb[15] = 0xFF;
    overflow_glb[16] = 'J'; overflow_glb[17] = 'S'; overflow_glb[18] = 'O'; overflow_glb[19] = 'N';
    assert(kn_sdk_register_class_model("overflow_glb", overflow_glb, sizeof(overflow_glb), 1, 1.0f, 0.0f) == 0);

    // Reject GLB with corrupt JSON chunk.
    uint8_t corrupt_json_glb[28] = {0};
    corrupt_json_glb[0] = 'g'; corrupt_json_glb[1] = 'l'; corrupt_json_glb[2] = 'T'; corrupt_json_glb[3] = 'F';
    corrupt_json_glb[4] = 2;
    corrupt_json_glb[8] = 28;
    corrupt_json_glb[12] = 8;
    corrupt_json_glb[16] = 'J'; corrupt_json_glb[17] = 'S'; corrupt_json_glb[18] = 'O'; corrupt_json_glb[19] = 'N';
    memcpy(corrupt_json_glb + 20, "{notjson", 8);
    assert(kn_sdk_register_class_model("corrupt_glb", corrupt_json_glb, sizeof(corrupt_json_glb), 1, 1.0f, 0.0f) == 0);

    // Accept valid minimal GLB and extract VEC3 Y bounds.
    const char *glb_json = "{\"accessors\":[{\"type\":\"VEC3\",\"count\":4,\"min\":[-1,1,-1],\"max\":[1,5,1]}]}";
    const size_t jlen = strlen(glb_json);
    const size_t total = 20 + jlen;
    uint8_t *valid_glb = calloc(1, total);
    assert(valid_glb != NULL);
    valid_glb[0] = 'g'; valid_glb[1] = 'l'; valid_glb[2] = 'T'; valid_glb[3] = 'F';
    valid_glb[4] = 2;
    valid_glb[8] = (uint8_t) (total & 0xFFu);
    valid_glb[9] = (uint8_t) ((total >> 8) & 0xFFu);
    valid_glb[12] = (uint8_t) (jlen & 0xFFu);
    valid_glb[13] = (uint8_t) ((jlen >> 8) & 0xFFu);
    valid_glb[16] = 'J'; valid_glb[17] = 'S'; valid_glb[18] = 'O'; valid_glb[19] = 'N';
    memcpy(valid_glb + 20, glb_json, jlen);
    assert(kn_sdk_register_class_model("valid_glb", valid_glb, total, 1, 1.5f, 0.25f) == 1);
    free(valid_glb);
    assert(kn_sdk_find_class_model("valid_glb", &info, NULL, NULL) == 1);
    assert(info.format_glb == 1 && info.vertex_count == 4);
    assert(nearf(info.min_y, 1.0f) && nearf(info.max_y, 5.0f) && nearf(info.recenter_y, -3.0f));
    printf("  [ok] in-memory OBJ/GLB model registry and modular accessory slots\n");
}

static uint8_t *make_minimal_glb(const char *json, size_t *out_len) {
    const size_t jlen = strlen(json);
    const size_t total = 20 + jlen;
    uint8_t *buf = calloc(1, total);
    assert(buf != NULL);
    buf[0] = 'g'; buf[1] = 'l'; buf[2] = 'T'; buf[3] = 'F';
    buf[4] = 2;
    buf[8] = (uint8_t) (total & 0xFFu);
    buf[9] = (uint8_t) ((total >> 8) & 0xFFu);
    buf[10] = (uint8_t) ((total >> 16) & 0xFFu);
    buf[11] = (uint8_t) ((total >> 24) & 0xFFu);
    buf[12] = (uint8_t) (jlen & 0xFFu);
    buf[13] = (uint8_t) ((jlen >> 8) & 0xFFu);
    buf[14] = (uint8_t) ((jlen >> 16) & 0xFFu);
    buf[15] = (uint8_t) ((jlen >> 24) & 0xFFu);
    buf[16] = 'J'; buf[17] = 'S'; buf[18] = 'O'; buf[19] = 'N';
    memcpy(buf + 20, json, jlen);
    *out_len = total;
    return buf;
}

static void test_world_mesh_registry(void) {
    kn_sdk_client_reset();
    assert(kn_sdk_world_mesh_count() == 0);
    const unsigned gen0 = kn_sdk_world_mesh_generation();

    size_t len1 = 0, len2 = 0;
    uint8_t *glb1 = make_minimal_glb("{\"asset\":{\"version\":\"2.0\"}}", &len1);
    uint8_t *glb2 = make_minimal_glb("{\"asset\":{\"version\":\"2.0\"},\"nodes\":[]}", &len2);

    // Bad arguments rejected cleanly.
    const uint8_t bad_glb[16] = {0};
    char long_id[70];
    memset(long_id, 'a', sizeof(long_id) - 1);
    long_id[sizeof(long_id) - 1] = '\0';
    assert(kn_sdk_register_world_mesh(NULL, glb1, len1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh("", glb1, len1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh(long_id, glb1, len1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh("map_a", NULL, len1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh("map_a", glb1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh("map_a", glb1, (64u * 1024u * 1024u) + 1u, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_register_world_mesh("map_a", bad_glb, sizeof(bad_glb), 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 0);
    assert(kn_sdk_world_mesh_count() == 0);
    assert(kn_sdk_world_mesh_generation() == gen0);

    // Register first world mesh.
    assert(kn_sdk_register_world_mesh("arena", glb1, len1, 10.0f, 2.5f, -4.0f, 0.0f, 1.57f, 0.0f, 2.0f, 2.0f, 2.0f, 1, 0) == 1);
    const unsigned gen1 = kn_sdk_world_mesh_generation();
    assert(gen1 > gen0);
    assert(kn_sdk_world_mesh_count() == 1);

    KnSdkWorldMeshInfo info;
    const uint8_t *bytes = NULL;
    size_t blen = 0;
    assert(kn_sdk_world_mesh_at(0, &info, &bytes, &blen) == 1);
    assert(strcmp(info.id, "arena") == 0);
    assert(nearf(info.px, 10.0f) && nearf(info.py, 2.5f) && nearf(info.pz, -4.0f));
    assert(nearf(info.ry, 1.57f));
    assert(nearf(info.sx, 2.0f) && nearf(info.sy, 2.0f) && nearf(info.sz, 2.0f));
    assert(info.cast_shadow == 1 && info.receive_shadow == 0);
    assert(info.generation == gen1);
    assert(bytes != NULL && blen == len1 && memcmp(bytes, glb1, len1) == 0);
    assert(kn_sdk_world_mesh_at(1, &info, NULL, NULL) == 0);
    assert(kn_sdk_world_mesh_at(-1, &info, NULL, NULL) == 0);

    // Overwrite in-place with same id and non-finite / zero scale sanitization.
    assert(kn_sdk_register_world_mesh("arena", glb2, len2, NAN, INFINITY, -1.0f, NAN, 0.5f, -INFINITY, 0.0f, NAN, 3.0f, 0, 1) == 1);
    const unsigned gen2 = kn_sdk_world_mesh_generation();
    assert(gen2 > gen1);
    assert(kn_sdk_world_mesh_count() == 1);
    assert(kn_sdk_world_mesh_at(0, &info, &bytes, &blen) == 1);
    assert(nearf(info.px, 0.0f) && nearf(info.py, 0.0f) && nearf(info.pz, -1.0f));
    assert(nearf(info.rx, 0.0f) && nearf(info.ry, 0.5f) && nearf(info.rz, 0.0f));
    assert(nearf(info.sx, 1.0f) && nearf(info.sy, 1.0f) && nearf(info.sz, 3.0f));
    assert(info.cast_shadow == 0 && info.receive_shadow == 1);
    assert(blen == len2 && memcmp(bytes, glb2, len2) == 0);

    // Add second mesh and remove the first.
    assert(kn_sdk_register_world_mesh("props", glb1, len1, 1.0f, 2.0f, 3.0f, 0, 0, 0, 1, 1, 1, 1, 1) == 1);
    assert(kn_sdk_world_mesh_count() == 2);
    assert(kn_sdk_remove_world_mesh("missing") == 0);
    assert(kn_sdk_remove_world_mesh("arena") == 1);
    const unsigned gen3 = kn_sdk_world_mesh_generation();
    assert(gen3 > gen2);
    assert(kn_sdk_world_mesh_count() == 1);
    assert(kn_sdk_world_mesh_at(0, &info, NULL, NULL) == 1);
    assert(strcmp(info.id, "props") == 0);

    // Clear all meshes and verify idempotent second clear.
    kn_sdk_clear_world_meshes();
    const unsigned gen4 = kn_sdk_world_mesh_generation();
    assert(gen4 > gen3);
    assert(kn_sdk_world_mesh_count() == 0);
    kn_sdk_clear_world_meshes();
    assert(kn_sdk_world_mesh_generation() == gen4);

    free(glb1);
    free(glb2);
    printf("  [ok] static world mesh GLB registry (create, overwrite, remove, clear, sanitize)\n");
}

static void test_gltf_material_texture_validation(void) {
    const uint8_t rgba[4] = {255, 0, 0, 255};
    assert(kn_sdk_client_update_gltf_material_texture(NULL, rgba, 1, 1) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("", rgba, 1, 1) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", NULL, 1, 1) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, 0, 1) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, 1, 0) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, -4, 4) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, 2049, 4) == 0);
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, 4, 2049) == 0);
    // Headless build without KRUNKNATIVE_CLIENT returns 0 cleanly.
    assert(kn_sdk_client_update_gltf_material_texture("face", rgba, 1, 1) == 0);
    assert(kn_sdk_client_set_material_pbr(NULL, 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f) == 0);
    assert(kn_sdk_client_set_material_pbr("", 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f) == 0);
    assert(kn_sdk_client_set_material_pbr("*", 0.5f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f) == 0);
    printf("  [ok] gltf material texture + PBR override validation\n");
}

int main(void) {
    printf("kn_sdk_client_test:\n");
    test_settings_json_roundtrip();
    test_input_focus_and_pointer_lock();
    test_custom_event_knw1_framing();
    test_model_and_accessory_registries();
    test_world_mesh_registry();
    test_gltf_material_texture_validation();
    printf("all kn_sdk_client_test checks passed.\n");
    return 0;
}
