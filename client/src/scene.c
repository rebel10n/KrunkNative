#include <gl.h>
#include <client.h>
#include <gltf.h>
#include <pets.h>
#include <player_class_model.h>
#include <shadow.h>
#include <sky.h>
#include <rt.h> // rt_apply_mesh_uniforms: the ray-traced result of the world pass
#include <render_settings.h>
#include <skin_counter.h> // the arms' counter skin meshes
#include <kn_client_asm.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void basic_material_reset_texture_cache(void);
extern void basic_material_begin_scene(void);
extern void basic_material_end_scene(void);
extern int basic_material_instancing_key(const Mesh *mesh, uint64_t *hash_out);
extern int basic_material_instancing_equal(const Mesh *a, const Mesh *b);

Scene *scene_init() {
    Scene *scene = calloc(1, sizeof(Scene));
    if (scene) scene->lasting = 1;
    return scene;
}

void scene_add_player_mesh(Scene *scene, const PlayerMesh *player_mesh, const size_t loadout_size) {
    // a probe of the parts (Scene.lasting 0: stalker_render.c, om_outline.c, main.c's sync hiding) leaves the pet out:
    // scene_add_pet remembers the scene, and the probe's is gone once it returns (a later removal read it)
    if (scene->lasting) scene_add_pet(scene, player_mesh->pet, player_mesh->render_you);
    // v10.0.3 class model (player_class_model.h): generateMeshes builds it instead of the body, arms and weapons.
    // Keep runtime SDK non-melee weapon GLBs mounted on the hand anchors so remote and F5 third-person avatars
    // visibly hold their equipped weapon while melee/empty-handed avatars stay empty-handed.
    if (player_mesh->class_model && player_class_model_replaces_body(player_mesh->class_model)) {
        scene_add_class_model(scene, player_mesh->class_model, scene->lasting && player_mesh->render_you);
        for (int i = 0; i < 5; i++) {
            if (player_mesh->sdk_accessories[i]) scene_add_mesh(scene, player_mesh->sdk_accessories[i]);
            scene_add_gltf(scene, player_mesh->sdk_accessory_models[i]);
            if (player_mesh->sdk_accessories_l[i]) scene_add_mesh(scene, player_mesh->sdk_accessories_l[i]);
            scene_add_gltf(scene, player_mesh->sdk_accessory_models_l[i]);
        }
        if (player_mesh->arms) {
            for (size_t i = 0; i < loadout_size; i++) {
                const PlayerArms *arms = player_mesh->arms[i];
                if (!arms || !arms->sdk_weapon_model || arms->is_melee_weapon) continue;
                for (int k = 0; k < 2; k++) {
                    if (arms->weapon_models[k]) scene_add_gltf(scene, arms->weapon_models[k]);
                    else if (k == 0 && arms->weapon_right) scene_add_mesh(scene, arms->weapon_right);
                    else if (k == 1 && arms->weapon_left) scene_add_mesh(scene, arms->weapon_left);
                }
            }
        }
        return;
    }
    if (player_mesh->prop) { // Prop Hunt: the prop is the whole body; the body, arms and cosmetics stay out of the scene
        scene_add_mesh(scene, player_mesh->prop);
        return;
    }
    for (int i = 0; i < PLAYER_COSMETIC_SLOTS; i++) {
        if (player_mesh->cosmetics[i]) scene_add_mesh(scene, player_mesh->cosmetics[i]);
        scene_add_gltf(scene, player_mesh->cosmetic_models[i]);
    }
    for (int i = 0; i < 5; i++) {
        if (player_mesh->sdk_accessories[i]) scene_add_mesh(scene, player_mesh->sdk_accessories[i]);
        scene_add_gltf(scene, player_mesh->sdk_accessory_models[i]);
        if (player_mesh->sdk_accessories_l[i]) scene_add_mesh(scene, player_mesh->sdk_accessories_l[i]);
        scene_add_gltf(scene, player_mesh->sdk_accessory_models_l[i]);
    }

    if (player_mesh->body) {
        for (size_t i = 0; i < player_mesh->body->mesh_count; i++) {
            scene_add_mesh(scene, player_mesh->body->meshes[i]);
        }
    }

    if (player_mesh->head) {
        for (size_t i = 0; i < player_mesh->head->mesh_count; i++) {
            scene_add_mesh(scene, player_mesh->head->meshes[i]);
        }
    }

    if (player_mesh->arms) {
        for (size_t i = 0; i < loadout_size; i++) {
            const PlayerArms *arms = player_mesh->arms[i];
            if (!arms) continue;

            if (arms->weapon_right) scene_add_mesh(scene, arms->weapon_right);
            if (arms->weapon_left) scene_add_mesh(scene, arms->weapon_left);
            for (int k = 0; k < 2; k++) scene_add_gltf(scene, arms->weapon_models[k]);
            skin_counter_scene_add(scene, arms->counter);
            if (arms->attachment) scene_add_mesh(scene, arms->attachment);
            if (arms->charm_mount) scene_add_mesh(scene, arms->charm_mount);
            if (arms->charm) scene_add_mesh(scene, arms->charm);
            if (arms->flap) scene_add_mesh(scene, arms->flap);
            if (arms->wrist) scene_add_mesh(scene, arms->wrist);
            scene_add_gltf(scene, arms->wrist_model);

            for (int j = 0; j < 2; j++) {
                const PlayerArmMesh *arm = j ? arms->left : arms->right;

                if (arm->extender) scene_add_mesh(scene, arm->extender);

                if (arm->upper) scene_add_mesh(scene, arm->upper);
                if (arm->joint) scene_add_mesh(scene, arm->joint);

                for (size_t k = 0; k < arm->lower->mesh_count; k++) {
                    scene_add_mesh(scene, arm->lower->meshes[k]);
                }
            }
        }
    }

    for (int i = 0; i < 2; i++) {
        ColorCube *leg = player_mesh->legs[i];
        if (!leg) continue;

        for (size_t j = 0; j < leg->mesh_count; j++) {
            scene_add_mesh(scene, leg->meshes[j]);
        }
    }

    for (int i = 0; i < 2; i++) {
        PlayerCrouchedLeg *leg = player_mesh->crouched_legs[i];
        if (!leg) continue;

        scene_add_mesh(scene, leg->upper);
        scene_add_mesh(scene, leg->joint);

        for (size_t j = 0; j < leg->lower->mesh_count; j++) {
            scene_add_mesh(scene, leg->lower->meshes[j]);
        }
    }
}

// NOTE: probably should optimize - scene_remove_mesh iterates over scene children until it finds the target mesh!
void scene_remove_player_mesh(Scene *scene, const PlayerMesh *player_mesh, const size_t loadout_size) {
    if (!player_mesh) return;
    scene_remove_pet(player_mesh->pet);
    if (player_mesh->class_model) scene_remove_class_model(scene, player_mesh->class_model, player_mesh->render_you);
    if (player_mesh->prop) scene_remove_mesh(scene, player_mesh->prop);

    for (int i = 0; i < PLAYER_COSMETIC_SLOTS; i++) {
        if (player_mesh->cosmetics[i]) scene_remove_mesh(scene, player_mesh->cosmetics[i]);
        scene_remove_gltf(scene, player_mesh->cosmetic_models[i]);
    }
    for (int i = 0; i < 5; i++) {
        if (player_mesh->sdk_accessories[i]) scene_remove_mesh(scene, player_mesh->sdk_accessories[i]);
        scene_remove_gltf(scene, player_mesh->sdk_accessory_models[i]);
        if (player_mesh->sdk_accessories_l[i]) scene_remove_mesh(scene, player_mesh->sdk_accessories_l[i]);
        scene_remove_gltf(scene, player_mesh->sdk_accessory_models_l[i]);
    }

    if (player_mesh->body) {
        for (size_t i = 0; i < player_mesh->body->mesh_count; i++) {
            scene_remove_mesh(scene, player_mesh->body->meshes[i]);
        }
    }

    if (player_mesh->head) {
        for (size_t i = 0; i < player_mesh->head->mesh_count; i++) {
            scene_remove_mesh(scene, player_mesh->head->meshes[i]);
        }
    }

    if (player_mesh->arms) {
        for (size_t i = 0; i < loadout_size; i++) {
            const PlayerArms *arms = player_mesh->arms[i];
            if (!arms) continue;

            if (arms->weapon_right) scene_remove_mesh(scene, arms->weapon_right);
            if (arms->weapon_left) scene_remove_mesh(scene, arms->weapon_left);
            for (int k = 0; k < 2; k++) scene_remove_gltf(scene, arms->weapon_models[k]);
            skin_counter_scene_remove(scene, arms->counter);
            if (arms->attachment) scene_remove_mesh(scene, arms->attachment);
            if (arms->charm_mount) scene_remove_mesh(scene, arms->charm_mount);
            if (arms->charm) scene_remove_mesh(scene, arms->charm);
            if (arms->flap) scene_remove_mesh(scene, arms->flap);
            if (arms->wrist) scene_remove_mesh(scene, arms->wrist);
            scene_remove_gltf(scene, arms->wrist_model);

            for (int j = 0; j < 2; j++) {
                const PlayerArmMesh *arm = j ? arms->left : arms->right;

                if (arm->extender) scene_remove_mesh(scene, arm->extender);

                if (arm->upper) scene_remove_mesh(scene, arm->upper);
                if (arm->joint) scene_remove_mesh(scene, arm->joint);

                for (size_t k = 0; k < arm->lower->mesh_count; k++) {
                    scene_remove_mesh(scene, arm->lower->meshes[k]);
                }
            }
        }
    }

    for (int i = 0; i < 2; i++) {
        ColorCube *leg = player_mesh->legs[i];
        if (!leg) continue;

        for (size_t j = 0; j < leg->mesh_count; j++) {
            scene_remove_mesh(scene, leg->meshes[j]);
        }
    }

    for (int i = 0; i < 2; i++) {
        PlayerCrouchedLeg *leg = player_mesh->crouched_legs[i];
        if (!leg) continue;

        scene_remove_mesh(scene, leg->upper);
        scene_remove_mesh(scene, leg->joint);

        for (size_t j = 0; j < leg->lower->mesh_count; j++) {
            scene_remove_mesh(scene, leg->lower->meshes[j]);
        }
    }
}

void scene_reserve(Scene *scene, const size_t capacity) {
    if (!scene || capacity <= scene->mesh_capacity) return;
    size_t next = scene->mesh_capacity ? scene->mesh_capacity : 64;
    while (next < capacity) next *= 2;
    Mesh **meshes = realloc(scene->meshes, next * sizeof(Mesh *));
    if (!meshes) return;
    scene->meshes = meshes;
    scene->mesh_capacity = next;
}

void scene_add_mesh(Scene *scene, Mesh *mesh) {
    if (scene->mesh_count >= scene->mesh_capacity) {
        const size_t next = scene->mesh_capacity ? scene->mesh_capacity * 2 : 64;
        Mesh **meshes = realloc(scene->meshes, next * sizeof(Mesh *));
        if (!meshes) return;
        scene->meshes = meshes;
        scene->mesh_capacity = next;
    }

    scene->meshes[scene->mesh_count++] = mesh;
}

void scene_remove_mesh(Scene *scene, Mesh *mesh) {
    if (!scene || !scene->mesh_count) return;

    // Scan backwards: player and dynamic meshes sit at the tail after static map geometry.
    for (size_t i = scene->mesh_count; i-- > 0; ) {
        if (scene->meshes[i] != mesh) continue;
        const size_t tail = scene->mesh_count - i - 1;
        if (tail) memmove(&scene->meshes[i], &scene->meshes[i + 1], tail * sizeof(Mesh *));
        scene->mesh_count--;
        return;
    }
}

// Single-pass O(N) removal of all meshes belonging to a map during map unload/switch,
// replacing the O(N^2) per-object scene_remove_mesh loop.
void scene_remove_map_meshes(Scene *scene, const Map *map) {
    if (!scene || !scene->mesh_count || !map || !map->object_count) return;

    // Open-addressed pointer hash set for O(1) membership test.
    size_t cap = 64;
    while (cap < map->object_count * 2) cap *= 2;
    const Mesh **table = calloc(cap, sizeof(const Mesh *));
    if (!table) {
        for (size_t i = 0; i < map->object_count; i++) {
            if (map->objects[i]->mesh) scene_remove_mesh(scene, map->objects[i]->mesh);
        }
        return;
    }
    const size_t mask = cap - 1;
    for (size_t i = 0; i < map->object_count; i++) {
        const Mesh *m = map->objects[i]->mesh;
        if (!m) continue;
        size_t slot = (((uintptr_t) m >> 4) * 2654435761u) & mask;
        while (table[slot] && table[slot] != m) slot = (slot + 1) & mask;
        table[slot] = m;
    }

    size_t write = 0;
    for (size_t i = 0; i < scene->mesh_count; i++) {
        Mesh *m = scene->meshes[i];
        size_t slot = (((uintptr_t) m >> 4) * 2654435761u) & mask;
        int found = 0;
        while (table[slot]) {
            if (table[slot] == m) { found = 1; break; }
            slot = (slot + 1) & mask;
        }
        if (!found) scene->meshes[write++] = m;
    }
    scene->mesh_count = write;
    free(table);
}

typedef struct {
    uint64_t key;
    uint64_t inst_hash;
    float depth;
    size_t index;
    int inst_ok;
    int inst_batch_count;
    int inst_base;
} SceneOpaqueItem;

typedef struct {
    float depth;
    size_t index;
} SceneTransparentItem;

// Coarse front-to-back depth bucket (0 = nearest, 63 = farthest) from camera-space z.
// Fine buckets near the camera keep GPU early-Z occlusion effective; coarser buckets farther
// out let opaque draws group by (program, VAO, texture, normal_texture) to cut state switches.
static uint64_t scene_opaque_depth_bucket(const float cam_z) {
    const float dist = -cam_z;
    if (dist <= 0.0f) return 0u;
    if (dist < 32.0f) return (uint64_t) (dist * 0.25f);
    if (dist < 128.0f) return 8u + (uint64_t) ((dist - 32.0f) * 0.0625f);
    if (dist < 512.0f) return 14u + (uint64_t) ((dist - 128.0f) * 0.015625f);
    const uint64_t b = 20u + (uint64_t) ((dist - 512.0f) * 0.00390625f);
    return b < 63u ? b : 63u;
}

// qsort comparator over opaque items: coarse front-to-back bucket, then program/VAO/texture
// secondary key, then scene index so ties remain deterministic.
static int scene_opaque_item_cmp(const void *pa, const void *pb) {
    const SceneOpaqueItem *a = (const SceneOpaqueItem *) pa;
    const SceneOpaqueItem *b = (const SceneOpaqueItem *) pb;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    if (a->inst_hash != b->inst_hash) return a->inst_hash < b->inst_hash ? -1 : 1;
    if (a->depth != b->depth) return a->depth > b->depth ? -1 : 1;
    return a->index < b->index ? -1 : a->index > b->index;
}

// qsort comparator over transparent items: back to front (farthest camera-space z first),
// equal depths in scene order.
static int scene_transparent_item_cmp(const void *pa, const void *pb) {
    const SceneTransparentItem *a = (const SceneTransparentItem *) pa;
    const SceneTransparentItem *b = (const SceneTransparentItem *) pb;
    if (a->depth != b->depth) return a->depth < b->depth ? -1 : 1;
    return a->index < b->index ? -1 : a->index > b->index;
}

// Per-draw GL state of scene_render(), filtered against what the previous draw set.
// -1 = unknown (forces the call); only valid inside one scene_render() call.
typedef struct {
    int blend;
    int cull_back;
    int additive_blend;
    int depth_write;
    int cull_front; // map-G: glCullFace(GL_FRONT) while culling (three.js BackSide)
    int no_depth_test; // glDisable(GL_DEPTH_TEST) for this draw (three.js depthTest: false, LineMaterial)
} SceneDrawState;

static SceneDrawState g_draw_pending;
static SceneDrawState g_draw_current;
static int g_alpha_target; // scene_set_alpha_target()

// A render target the page composites with its alpha (premultiplied), like three.js's transparent
// WebGL canvas: blended draws add their coverage to the destination alpha (three.js NormalBlending:
// blendFuncSeparate(SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA)) instead of
// glBlendFunc's alpha * alpha. Additive draws stay (SRC_ALPHA, ONE) for both, as in three.js.
void scene_set_alpha_target(const int on) {
    g_alpha_target = on ? 1 : 0;
}

static void scene_blend_func(const int additive) {
    if (g_alpha_target && !additive) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    else glBlendFunc(GL_SRC_ALPHA, additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
}

void scene_draw_state(const int cull_back, const int additive_blend, const int depth_write) {
    g_draw_pending.cull_back = cull_back ? 1 : 0;
    g_draw_pending.additive_blend = additive_blend ? 1 : 0;
    g_draw_pending.depth_write = depth_write ? 1 : 0;
    g_draw_pending.cull_front = 0;
}

void scene_draw_cull_front(void) {
    g_draw_pending.cull_front = 1;
}

void scene_draw_no_depth_test(void) {
    g_draw_pending.no_depth_test = 1;
}

static void scene_apply_draw_state(void) {
    const SceneDrawState *want = &g_draw_pending;
    SceneDrawState *have = &g_draw_current;

    if (want->blend != have->blend) {
        if (want->blend) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);
        have->blend = want->blend;
    }
    if (want->cull_back != have->cull_back) {
        if (want->cull_back) glEnable(GL_CULL_FACE); // glCullFace(GL_BACK) / glFrontFace(GL_CCW) set once per scene_render()
        else glDisable(GL_CULL_FACE);
        have->cull_back = want->cull_back;
    }
    if (want->additive_blend != have->additive_blend) {
        scene_blend_func(want->additive_blend);
        have->additive_blend = want->additive_blend;
    }
    if (want->depth_write != have->depth_write) {
        glDepthMask(want->depth_write ? GL_TRUE : GL_FALSE);
        have->depth_write = want->depth_write;
    }
    if (want->cull_front != have->cull_front) {
        glCullFace(want->cull_front ? GL_FRONT : GL_BACK);
        have->cull_front = want->cull_front;
    }
    if (want->no_depth_test != have->no_depth_test) {
        if (want->no_depth_test) glDisable(GL_DEPTH_TEST);
        else glEnable(GL_DEPTH_TEST);
        have->no_depth_test = want->no_depth_test;
    }
}

// Frustum planes (a, b, c, d; inside when a*x + b*y + c*z + d >= 0) of a row-major
// view-projection matrix (Gribb/Hartmann), normalised so distances are in world units.
static void scene_frustum_planes(const float *vp, float planes[6][4]) {
    for (int i = 0; i < 6; i++) {
        const int row = i / 2;
        const float sign = i % 2 ? -1.0f : 1.0f;
        float length = 0.0f;
        for (int j = 0; j < 4; j++) {
            planes[i][j] = vp[12 + j] + sign * vp[row * 4 + j];
            if (j < 3) length += planes[i][j] * planes[i][j];
        }
        length = sqrtf(length);
        if (length > 0.0f) {
            for (int j = 0; j < 4; j++) planes[i][j] /= length;
        }
    }
}

// three.js frustumCulled: 1 when the mesh's transformed bounding sphere lies entirely
// outside the view frustum (GL would clip every triangle). Geometry without bounds is
// always drawn.
static int scene_mesh_culled(const Mesh *mesh, const float planes[6][4]) {
    const Geometry *geometry = mesh->geometry;
    if (!geometry || geometry->bound_radius <= 0.0f) return 0;

    const float *m = mesh->transform_matrix; // row-major, translation in m[3], m[7], m[11]
    const float *c = geometry->bound_center;
    float center[3];
    float scale = 0.0f;
    for (int row = 0; row < 3; row++) {
        center[row] = m[row * 4] * c[0] + m[row * 4 + 1] * c[1] + m[row * 4 + 2] * c[2] + m[row * 4 + 3];
        const float column = m[row] * m[row] + m[4 + row] * m[4 + row] + m[8 + row] * m[8 + row];
        if (column > scale) scale = column;
    }
    const float radius = geometry->bound_radius * sqrtf(scale);

    for (int i = 0; i < 6; i++) {
        const float *p = planes[i];
        if (p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3] < -radius) return 1;
    }
    return 0;
}

// scene_set_frustum_culling: off while the scene warms (scene_warm.c), so every mesh draws once
static int g_frustum_culling = 1;
void scene_set_frustum_culling(const int on) { g_frustum_culling = on ? 1 : 0; }

// v10.0.7 prewarm(objInstances) (deob-10.0.7.js:207795-207797) for the meshes scene_add_* appended from `first` on. The
// bundle keeps an object queued up to 10 s (prewarmSince, :207778) or 60 tries (:206072); a hidden mesh in view keeps
// trying here for SCENE_PREWARM_FRAMES frames.
#define SCENE_PREWARM_FRAMES 600
void scene_prewarm_since(Scene *scene, const size_t first) {
    for (size_t i = first; i < scene->mesh_count; i++) scene->meshes[i]->prewarm = SCENE_PREWARM_FRAMES;
}

static GlUniform u_transform = GL_UNIFORM_INIT("transform");
static GlUniform u_camera_world_inverse = GL_UNIFORM_INIT("camera_world_inverse");
static GlUniform u_camera_projection = GL_UNIFORM_INIT("camera_projection");
static GlUniform u_camera_position = GL_UNIFORM_INIT("camera_position");
static GlUniform u_use_instancing = GL_UNIFORM_INIT("use_instancing");

// Dedicated per-geometry VAOs for instanced static cube draws (g_cube_geometry and the 64
// prefab_cube_geo face-mask variants) so source VAOs used by shadow.c, rt_pass.c, and
// non-instanced draws are never mutated with divisor-1 attributes.
// Per-instance layout (28 floats): 4x4 column-major model (0..15), uv_size+flags (16..19),
// color (20..23), color_bottom (24..27).
#define SCENE_INST_FLOATS 28
#define SCENE_INST_VAO_CACHE 256
typedef struct {
    unsigned int vao;
    unsigned int src_vao;
    unsigned int src_ebo;
    int valid;
} SceneInstVaoEntry;

static struct {
    SceneInstVaoEntry entries[SCENE_INST_VAO_CACHE];
    int entry_next;
    unsigned int vbo;
    int vbo_cap;
    float *cpu_buf;
    int cpu_cap;
    int stats_enabled;
    unsigned int stats_frames;
} g_inst = {.stats_enabled = -1};

static unsigned int scene_inst_prepare_vao(const Geometry *geo) {
    for (int i = 0; i < SCENE_INST_VAO_CACHE; i++) {
        if (g_inst.entries[i].src_vao == geo->vao && g_inst.entries[i].src_ebo == geo->ebo) {
            return g_inst.entries[i].valid ? g_inst.entries[i].vao : 0;
        }
    }

    SceneInstVaoEntry *slot = NULL;
    for (int i = 0; i < SCENE_INST_VAO_CACHE; i++) {
        if (!g_inst.entries[i].src_vao) { slot = &g_inst.entries[i]; break; }
    }
    if (!slot) slot = &g_inst.entries[g_inst.entry_next++ % SCENE_INST_VAO_CACHE];

    glBindVertexArray(geo->vao);
    GLint geo_vbo0 = 0, geo_vbo1 = 0, en0 = 0, en1 = 0, en2 = 0, en3 = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &geo_vbo0);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &geo_vbo1);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en0);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en1);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en2);
    glGetVertexAttribiv(3, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &en3);

    slot->src_vao = geo->vao;
    slot->src_ebo = geo->ebo;
    if (!en0 || !en1 || en2 || en3 || !geo_vbo0 || !geo_vbo1) {
        slot->valid = 0;
        return 0;
    }

    GLint sz0 = 0, ty0 = 0, nm0 = 0, st0 = 0; void *ptr0 = NULL;
    GLint sz1 = 0, ty1 = 0, nm1 = 0, st1 = 0; void *ptr1 = NULL;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz0);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty0);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &nm0);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st0);
    glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr0);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_SIZE, &sz1);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_TYPE, &ty1);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &nm1);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st1);
    glGetVertexAttribPointerv(1, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr1);

    if (!slot->vao) glGenVertexArrays(1, &slot->vao);
    if (!g_inst.vbo) glGenBuffers(1, &g_inst.vbo);

    glBindVertexArray(slot->vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, geo->ebo);
    glBindBuffer(GL_ARRAY_BUFFER, (unsigned int) geo_vbo0);
    glVertexAttribPointer(0, sz0, (GLenum) ty0, (GLboolean) nm0, st0, ptr0);
    glEnableVertexAttribArray(0);
    if (geo_vbo1 != geo_vbo0) glBindBuffer(GL_ARRAY_BUFFER, (unsigned int) geo_vbo1);
    glVertexAttribPointer(1, sz1, (GLenum) ty1, (GLboolean) nm1, st1, ptr1);
    glEnableVertexAttribArray(1);

    glBindBuffer(GL_ARRAY_BUFFER, g_inst.vbo);
    const GLsizei stride = (GLsizei) (SCENE_INST_FLOATS * sizeof(float));
    for (int col = 0; col < 7; col++) {
        const unsigned int loc = (unsigned int) (4 + col);
        glVertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, stride, (void *) ((size_t) col * 4 * sizeof(float)));
        glEnableVertexAttribArray(loc);
        glVertexAttribDivisor(loc, 1);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    slot->valid = 1;
    return slot->vao;
}

static void scene_inst_pack_item(float *dst, const Mesh *km) {
    const float *m = km->transform_matrix;
    const BasicMaterial *bm = (const BasicMaterial *) km->material;
    const int bevel_skip = bm->alpha_test > 0.0f || bm->unlit || bm->sprite || bm->use_flat_normal || km->material->wireframe;
    const int bevel_faces = bevel_skip ? 0 : (bm->rt_bevel_faces & 0x3f);
    const int flags = bevel_faces | (bm->use_color_gradient ? 64 : 0);
    dst[0] = m[0];  dst[1] = m[4];  dst[2] = m[8];   dst[3] = m[12];
    dst[4] = m[1];  dst[5] = m[5];  dst[6] = m[9];   dst[7] = m[13];
    dst[8] = m[2];  dst[9] = m[6];  dst[10] = m[10]; dst[11] = m[14];
    dst[12] = m[3]; dst[13] = m[7]; dst[14] = m[11]; dst[15] = m[15];
    dst[16] = bm->uv_size.x; dst[17] = bm->uv_size.y; dst[18] = bm->uv_size.z; dst[19] = (float) flags;
    dst[20] = bm->color.x; dst[21] = bm->color.y; dst[22] = bm->color.z; dst[23] = bm->color.w;
    dst[24] = bm->color_bottom.x; dst[25] = bm->color_bottom.y; dst[26] = bm->color_bottom.z; dst[27] = bm->color_bottom.w;
}

static void scene_inst_ensure_cap(const int count) {
    if (count > g_inst.cpu_cap) {
        int next = g_inst.cpu_cap ? g_inst.cpu_cap : 64;
        while (next < count) next *= 2;
        float *p = realloc(g_inst.cpu_buf, (size_t) next * SCENE_INST_FLOATS * sizeof(float));
        if (!p) return;
        g_inst.cpu_buf = p;
        g_inst.cpu_cap = next;
    }
    if (count > g_inst.vbo_cap) {
        int next = g_inst.vbo_cap ? g_inst.vbo_cap : 64;
        while (next < count) next *= 2;
        g_inst.vbo_cap = next;
    }
}

void scene_render(const Scene *scene, Camera *camera) {
    int viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL); // three.js LessEqualDepth: coplanar layers (stacked liquids, decals) all draw
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0); // materials bind their base map to unit 0
    basic_material_begin_scene();
    glCullFace(GL_BACK);          // FrontSide materials (scene_draw_state cull_back)
    glFrontFace(GL_CCW);
    g_draw_current = (SceneDrawState) {-1, -1, -1, -1, 0, 0}; // cull_front 0: glCullFace(GL_BACK) above; depth test on

    camera_update_projection_matrix(camera, (float) viewport[2] / (float) viewport[3]);
    camera_update_world_inverse_matrix(camera);

    float view_projection[16];
    float frustum[6][4];
    mat4x4(camera->projection_matrix, camera->world_inverse_matrix, view_projection);
    scene_frustum_planes(view_projection, frustum);

    // A VLA must have a positive size (C11 6.7.6.2p5): an empty scene (a fresh map, a cleared
    // preview) still runs the camera / GL state setup and teardown around the draw loop.
    // Draw order: visible opaque meshes by coarse depth bucket + state batch key, then visible
    // transparent meshes back to front (hidden meshes are left out).
    SceneOpaqueItem opaque[scene->mesh_count ? scene->mesh_count : 1];
    SceneTransparentItem transparent[scene->mesh_count ? scene->mesh_count : 1];
    size_t opaque_count = 0, transparent_count = 0;
    int last_transparent = -1; // GL_BLEND as the last visible mesh leaves it, culled or not
    const int hide_ao_planes_now = !client_render_settings()->ambient_shading || (rt_world_effects() & RT_EFFECT_AO);

    /* Batch-cull bounding spheres with kn_frustum_cull_aabb4 (4 equivalent cube AABBs per call). */
    const size_t mesh_count = scene->mesh_count;
    unsigned char culled_flags[mesh_count ? mesh_count : 1];
    memset(culled_flags, 0, mesh_count ? mesh_count : 1);
    float batch_minx[4], batch_miny[4], batch_minz[4];
    float batch_maxx[4], batch_maxy[4], batch_maxz[4];
    size_t batch_idx[4];
    int batch_n = 0;

    for (size_t i = 0; i < mesh_count; i++) {
        Mesh *mesh = scene->meshes[i];
        mesh_update_transform_matrix(mesh); // hidden ones too: other code reads their matrix (cached: cheap)
        if (!mesh->visible || mesh->prewarm || !g_frustum_culling) continue;
        if (hide_ao_planes_now && mesh->material->vtable == &basic_material_vtable &&
            ((const BasicMaterial *) mesh->material)->ambient_group) continue;
        const Geometry *geometry = mesh->geometry;
        if (!geometry || geometry->bound_radius <= 0.0f) continue;

        const float *m = mesh->transform_matrix; // row-major, translation in m[3], m[7], m[11]
        const float *c = geometry->bound_center;
        const float cx = m[0] * c[0] + m[1] * c[1] + m[2] * c[2] + m[3];
        const float cy = m[4] * c[0] + m[5] * c[1] + m[6] * c[2] + m[7];
        const float cz = m[8] * c[0] + m[9] * c[1] + m[10] * c[2] + m[11];
        const float sx = m[0] * m[0] + m[4] * m[4] + m[8] * m[8];
        const float sy = m[1] * m[1] + m[5] * m[5] + m[9] * m[9];
        const float sz = m[2] * m[2] + m[6] * m[6] + m[10] * m[10];
        const float r = geometry->bound_radius * sqrtf(fmaxf(sx, fmaxf(sy, sz)));

        batch_minx[batch_n] = cx - r; batch_maxx[batch_n] = cx + r;
        batch_miny[batch_n] = cy - r; batch_maxy[batch_n] = cy + r;
        batch_minz[batch_n] = cz - r; batch_maxz[batch_n] = cz + r;
        batch_idx[batch_n] = i;
        batch_n++;

        if (batch_n == 4) {
            const uint32_t mask = kn_frustum_cull_aabb4(&frustum[0][0], batch_minx, batch_miny, batch_minz,
                                                        batch_maxx, batch_maxy, batch_maxz);
            for (int k = 0; k < 4; k++) {
                if (!(mask & (1u << (unsigned) k))) culled_flags[batch_idx[k]] = 1;
            }
            batch_n = 0;
        }
    }
    if (batch_n > 0) {
        for (int k = batch_n; k < 4; k++) {
            batch_minx[k] = batch_maxx[k] = 0.0f;
            batch_miny[k] = batch_maxy[k] = 0.0f;
            batch_minz[k] = batch_maxz[k] = 0.0f;
        }
        const uint32_t mask = kn_frustum_cull_aabb4(&frustum[0][0], batch_minx, batch_miny, batch_minz,
                                                    batch_maxx, batch_maxy, batch_maxz);
        for (int k = 0; k < batch_n; k++) {
            if (!(mask & (1u << (unsigned) k))) culled_flags[batch_idx[k]] = 1;
        }
    }

    for (size_t i = 0; i < mesh_count; i++) {
        Mesh *mesh = scene->meshes[i];
        if (!mesh->visible && !mesh->prewarm) continue; // a hidden mesh still to prewarm draws once out of view (below)

        // Skip AO-strip meshes when ambient_shading is off or RT AO replaces them: basic.c would
        // set alpha_test = 2.0 and discard every fragment anyway.
        if (!mesh->prewarm && hide_ao_planes_now && mesh->material->vtable == &basic_material_vtable &&
            ((const BasicMaterial *) mesh->material)->ambient_group) {
            if (mesh->visible) last_transparent = mesh->material->transparent ? 1 : 0;
            continue;
        }

        // Cull non-prewarm meshes before sorting so off-screen geometry never enters qsort().
        // Keep exact sphere check as the guard whenever the enclosing AABB is culled.
        // An AABB strictly encloses its sphere, so AABB-culled guarantees sphere-culled,
        // and any mesh passing the AABB test still passes the exact sphere test.
        if (!mesh->prewarm && g_frustum_culling &&
            (culled_flags[i] || scene_mesh_culled(mesh, frustum))) {
            if (mesh->visible) last_transparent = mesh->material->transparent ? 1 : 0;
            continue;
        }

        // Select basic.frag variant before sorting so opaque meshes can batch by final program id.
        basic_material_select_program(mesh->material);

        // Compute camera-space depth (row 2 of view * model, translation column) for front-to-back
        // opaque bucketing (early-Z rejection) and back-to-front transparent sorting.
        const float *v = camera->world_inverse_matrix, *m = mesh->transform_matrix;
        const float cam_z = v[8] * m[3] + v[9] * m[7] + v[10] * m[11] + v[11] * m[15];
        mesh->_camera_space_matrix[11] = cam_z;
        if (mesh->material->transparent) {
            transparent[transparent_count++] = (SceneTransparentItem) {
                .depth = cam_z,
                .index = i,
            };
        } else {
            uint64_t inst_hash = 0;
            const int inst_ok = basic_material_instancing_key(mesh, &inst_hash);
            const uint64_t prog = (uint64_t) (mesh->material->program & 0x3FFu);
            const uint64_t vao = (uint64_t) ((mesh->geometry ? mesh->geometry->vao : 0u) & 0xFFFFu);
            uint64_t key;
            if (inst_ok) {
                // Sort instanced static cubes by coarse front-to-back depth bucket so early-Z
                // works across the 62 face-mask VAOs and interleaves with non-instanced cubes (H125).
                const uint64_t bucket = scene_opaque_depth_bucket(cam_z);
                key = (bucket << 57) | (prog << 47) | (vao << 31) | (inst_hash & 0x7FFFFFFFULL);
            } else {
                const uint64_t bucket = scene_opaque_depth_bucket(cam_z);
                unsigned int tex = 0u, ntex = 0u;
                if (mesh->material->vtable == &basic_material_vtable) {
                    const BasicMaterial *bm = (const BasicMaterial *) mesh->material;
                    tex = bm->texture;
                    ntex = bm->normal_texture ? bm->normal_texture : bm->rt_bump_texture;
                }
                key = (bucket << 57) | (prog << 47) | (vao << 31) | ((uint64_t) (tex & 0xFFFFu) << 15) | (uint64_t) (ntex & 0x7FFFu);
            }
            opaque[opaque_count++] = (SceneOpaqueItem) {
                .key = key,
                .inst_hash = inst_hash,
                .depth = cam_z,
                .index = i,
                .inst_ok = inst_ok,
            };
        }
    }

    if (opaque_count > 1) qsort(opaque, opaque_count, sizeof(SceneOpaqueItem), scene_opaque_item_cmp);
    if (transparent_count > 1) qsort(transparent, transparent_count, sizeof(SceneTransparentItem), scene_transparent_item_cmp);
    const size_t draw_count = opaque_count + transparent_count;

    // Desktop GL single-upload instancing: pack every instanced opaque batch into one
    // contiguous STREAM_DRAW buffer before the draw loop so each batch issues
    // glDrawElementsInstancedBaseInstance without per-batch glBindBuffer/glBufferData calls.
    int use_base_instance = 0;
#if !defined(KN_GLES) && !defined(__EMSCRIPTEN__)
    if (glDrawElementsInstancedBaseInstance && opaque_count > 1) {
        int total_instances = 0;
        for (size_t i = 0; i < opaque_count; i++) {
            if (!opaque[i].inst_ok) continue;
            Mesh *lead = scene->meshes[opaque[i].index];
            if (lead->prewarm || !lead->material->program) continue;
            const uint64_t hash = opaque[i].inst_hash;
            const uint64_t key = opaque[i].key;
            size_t batch_count = 1;
            while (i + batch_count < opaque_count) {
                const SceneOpaqueItem *next_item = &opaque[i + batch_count];
                if (!next_item->inst_ok || next_item->key != key || next_item->inst_hash != hash) break;
                Mesh *next_mesh = scene->meshes[next_item->index];
                if (next_mesh->prewarm || !basic_material_instancing_equal(lead, next_mesh)) break;
                batch_count++;
            }
            if (batch_count > 1 && scene_inst_prepare_vao(lead->geometry) != 0) {
                opaque[i].inst_batch_count = (int) batch_count;
                opaque[i].inst_base = total_instances;
                total_instances += (int) batch_count;
                i += batch_count - 1;
            }
        }
        if (total_instances > 0) {
            scene_inst_ensure_cap(total_instances);
            if (g_inst.cpu_buf && total_instances <= g_inst.cpu_cap) {
                for (size_t i = 0; i < opaque_count; i++) {
                    const int batch_count = opaque[i].inst_batch_count;
                    if (batch_count <= 1) continue;
                    const int base = opaque[i].inst_base;
                    for (int k = 0; k < batch_count; k++) {
                        scene_inst_pack_item(g_inst.cpu_buf + (size_t) (base + k) * SCENE_INST_FLOATS,
                                             scene->meshes[opaque[i + (size_t) k].index]);
                    }
                    i += (size_t) batch_count - 1;
                }
                if (!g_inst.vbo) glGenBuffers(1, &g_inst.vbo);
                glBindBuffer(GL_ARRAY_BUFFER, g_inst.vbo);
                glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) ((size_t) total_instances * SCENE_INST_FLOATS * sizeof(float)),
                             g_inst.cpu_buf, GL_STREAM_DRAW);
                use_base_instance = 1;
            }
        }
    }
#endif

    int entry_blend = -1;      // GL_BLEND before a hidden mesh's prewarm draw, when no visible mesh sets it afterwards
    // The camera uniforms are the same for every draw of this call: each program gets them once
    // (the uniform cache would skip the repeats, but only after resolving and comparing 3 matrices
    // per draw). Nothing else writes them on a program while this loop runs.
    unsigned int camera_programs[16];
    int camera_program_count = 0;
    unsigned int last_camera_program = 0;

    // the VAO (and with it the element buffer) only changes between draws of different geometry: consecutive map
    // cubes share g_cube_geometry's. Hooks that bind another VAO restore the one they found (rt_masks.c, rt_normals.c);
    // the water copy below may not, so the tracking restarts after it.
    unsigned int vao_bound = 0;
    size_t stat_draws = 0, stat_inst_calls = 0, stat_inst_objs = 0, stat_single = 0;
    int deferred_sky_done = 0;
    for (size_t i = 0; i < draw_count; i++) {
        if (i == opaque_count) {
            if (!deferred_sky_done && sky_physical_is_deferred()) {
                sky_physical_render(camera);
                deferred_sky_done = 1;
                g_draw_current = (SceneDrawState) {-1, -1, -1, -1, 0, 0};
            }
            rt_water_copy_scene(scene);
            vao_bound = 0;
            basic_material_reset_texture_cache();
        } // the first transparent draw: refraction source (no-op unless traced water / glass is in view)
        const int is_opaque = i < opaque_count;
        const size_t mesh_idx = is_opaque ? opaque[i].index : transparent[i - opaque_count].index;
        Mesh *mesh = scene->meshes[mesh_idx];
        if (mesh->visible) last_transparent = mesh->material->transparent ? 1 : 0;
        if (mesh->prewarm) {
            // v10.0.7 prewarm (deob-10.0.7.js:206036-206075): the object compiles while hidden or out of view. Here the
            // mesh draws once out of view (its bounds outside the frustum: no fragment) or once in view as usual; a
            // hidden mesh in view waits, a shown one in view just draws. Unbounded meshes count as in view.
            const int culled = scene_mesh_culled(mesh, frustum);
            if (!mesh->visible && !culled) {
                mesh->prewarm--; // gives up after its frames, as the bundle stops retrying (:206044, :206072)
                continue;
            }
            if (!mesh->visible && entry_blend < 0)
                entry_blend = g_draw_current.blend >= 0 ? g_draw_current.blend : (glIsEnabled(GL_BLEND) ? 1 : 0);
            mesh->prewarm = 0;
        }

        const unsigned int program = mesh->material->program;
        if (!program) continue; // a shader that did not build (basic_material_failed): nothing to draw with
        if (g_active_shader != program) {
            glUseProgram(program);
            g_active_shader = program;
        }

        // Batch consecutive opaque static cubes with identical fragment-stage and GL state.
        size_t batch_count = 1;
        int batch_base = 0;
        if (is_opaque && opaque[i].inst_ok) {
            if (use_base_instance) {
                if (opaque[i].inst_batch_count > 1) {
                    batch_count = (size_t) opaque[i].inst_batch_count;
                    batch_base = opaque[i].inst_base;
                }
            } else {
                const uint64_t hash = opaque[i].inst_hash;
                const uint64_t key = opaque[i].key;
                while (i + batch_count < opaque_count) {
                    const SceneOpaqueItem *next_item = &opaque[i + batch_count];
                    if (!next_item->inst_ok || next_item->key != key || next_item->inst_hash != hash) break;
                    Mesh *next_mesh = scene->meshes[next_item->index];
                    if (!basic_material_instancing_equal(mesh, next_mesh)) break;
                    batch_count++;
                }
            }
        }

        const unsigned int inst_vao = batch_count > 1 ? scene_inst_prepare_vao(mesh->geometry) : 0;
        const int use_inst = batch_count > 1 && inst_vao != 0;
        const unsigned int want_vao = use_inst ? inst_vao : mesh->geometry->vao;
        if (want_vao != vao_bound || !vao_bound) {
            glBindVertexArray(want_vao);
            vao_bound = want_vao;
        }

        // per-draw defaults; BasicMaterial overrides them (FrontSide culling, additive
        // blending, depthWrite: false) inside material_update_uniforms()
        g_draw_pending = (SceneDrawState) {mesh->material->transparent ? 1 : 0, 0, 0, 1, 0, 0};
        material_update_uniforms(mesh->material);
        if (mesh->material->vtable != &basic_material_vtable) basic_material_reset_texture_cache();
        scene_apply_draw_state();
        shadow_apply_mesh_uniforms(mesh); // sun shadow receiver uniforms (shadow.c)
        rt_apply_mesh_uniforms(mesh);     // Box Office ray tracing: rt_effects for this draw (rt.h)

        if (program != last_camera_program) {
            int camera_set = 0;
            for (int p = 0; p < camera_program_count && !camera_set; p++) camera_set = camera_programs[p] == program;
            if (!camera_set) {
                gl_uniform_mat4(&u_camera_world_inverse, program, GL_TRUE, camera->world_inverse_matrix);
                gl_uniform_mat4(&u_camera_projection, program, GL_TRUE, camera->projection_matrix);
                gl_uniform_3f(&u_camera_position, program, camera->position.x, camera->position.y, camera->position.z); // Phong view vector
                if (camera_program_count < 16) camera_programs[camera_program_count++] = program;
            }
            last_camera_program = program;
        }

        if (use_inst) {
#if !defined(KN_GLES) && !defined(__EMSCRIPTEN__)
            if (use_base_instance) {
                gl_uniform_1i(&u_use_instancing, program, 1);
                glDrawElementsInstancedBaseInstance(GL_TRIANGLES, mesh->geometry->index_count,
                                                    GL_UNSIGNED_INT, NULL, (GLsizei) batch_count,
                                                    (GLuint) batch_base);
                stat_draws++;
                stat_inst_calls++;
                stat_inst_objs += batch_count;
                i += batch_count - 1;
                continue;
            }
#endif
            (void) batch_base;
            scene_inst_ensure_cap((int) batch_count);
            if (g_inst.cpu_buf && (int) batch_count <= g_inst.cpu_cap) {
                for (size_t k = 0; k < batch_count; k++) {
                    scene_inst_pack_item(g_inst.cpu_buf + k * SCENE_INST_FLOATS,
                                         scene->meshes[opaque[i + k].index]);
                }
                glBindBuffer(GL_ARRAY_BUFFER, g_inst.vbo);
                glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (batch_count * SCENE_INST_FLOATS * sizeof(float)), g_inst.cpu_buf, GL_STREAM_DRAW);
                gl_uniform_1i(&u_use_instancing, program, 1);
                glDrawElementsInstanced(GL_TRIANGLES, mesh->geometry->index_count, GL_UNSIGNED_INT, NULL, (GLsizei) batch_count);
                stat_draws++;
                stat_inst_calls++;
                stat_inst_objs += batch_count;
                i += batch_count - 1;
                continue;
            }
        }

        if (mesh->geometry->vao != vao_bound) {
            glBindVertexArray(mesh->geometry->vao);
            vao_bound = mesh->geometry->vao;
        }
        gl_uniform_1i(&u_use_instancing, program, 0);
        gl_uniform_mat4(&u_transform, program, GL_TRUE, mesh->transform_matrix);

        // Wireframe materials (skin wireframe flag, editor wireframe). OBJ models draw their
        // triangle edges as GL_LINES on every platform (geometry_wire_ebo). Procedural geometry
        // has no triangle copy: desktop keeps glPolygonMode(GL_LINE) for it, and GLES, which has
        // no polygon mode, draws it filled. The VAO's element binding is restored after the draw.
        unsigned int draw_mode = mesh->geometry->draw_mode ? mesh->geometry->draw_mode : GL_TRIANGLES;
        int index_count = mesh->geometry->index_count;
        const unsigned int wire_ebo = mesh->material->wireframe ? geometry_wire_ebo(mesh->geometry) : 0;
        int polygon_line = 0;
        if (wire_ebo) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wire_ebo);
            draw_mode = GL_LINES;
            index_count = mesh->geometry->wire_index_count;
        }
#ifndef KN_GLES
        else if (mesh->material->wireframe) {
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            polygon_line = 1;
        }
#endif
        glDrawElements(draw_mode, index_count, GL_UNSIGNED_INT, NULL);
        stat_draws++;
        stat_single++;
#ifndef KN_GLES
        if (polygon_line) glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif
        if (wire_ebo) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->geometry->ebo);
    }

    if (!deferred_sky_done && sky_physical_is_deferred()) {
        sky_physical_render(camera);
        g_draw_current = (SceneDrawState) {-1, -1, -1, -1, 0, 0};
        basic_material_reset_texture_cache();
    }

    if (g_inst.stats_enabled < 0) {
        const char *v = getenv("KRUNKNATIVE_SCENE_STATS");
        g_inst.stats_enabled = (v && *v && *v != '0') ? 1 : 0;
    }
    if (g_inst.stats_enabled && stat_draws + stat_inst_objs > 50 && (++g_inst.stats_frames % 60u) == 0u) {
        fprintf(stderr, "[scene] draws=%zu inst_calls=%zu inst_objs=%zu single_draws=%zu\n",
                stat_draws, stat_inst_calls, stat_inst_objs, stat_single);
    }

    if (last_transparent < 0) last_transparent = entry_blend; // only prewarm draws: GL_BLEND as the call found it
    if (last_transparent >= 0 && last_transparent != g_draw_current.blend) {
        if (last_transparent) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);
    }

    if (g_draw_current.no_depth_test) glEnable(GL_DEPTH_TEST); // a depthTest: false draw was last
    glDisable(GL_CULL_FACE);
    glCullFace(GL_BACK); // map-G: a BackSide material may have left GL_FRONT
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    basic_material_end_scene();
}

void scene_fini(Scene *scene) {
    if (!scene) return;
    free(scene->meshes);
    free(scene);
}