#include <client.h>
#include <math.h>
#include <string.h>

Mesh *mesh_init(Geometry *geometry, Material *material) {
    Mesh *mesh = calloc(1, sizeof(Mesh));

    mesh->transform.scale.x = 1.0f;
    mesh->transform.scale.y = 1.0f;
    mesh->transform.scale.z = 1.0f;

    mesh->visible = 1;
    mesh->geometry = geometry;
    mesh->material = material;

    return mesh;
}

// One node of a transform chain on `in` (the child's matrix so far): out = T * R * S * in, R in the
// node's rotation order.
static void transform_apply(const MeshTransform *transform, const float *in, float *out) {
    const float cx = cosf(transform->rotation.x), sx = sinf(transform->rotation.x);
    const float cy = cosf(transform->rotation.y), sy = sinf(transform->rotation.y);
    const float cz = cosf(transform->rotation.z), sz = sinf(transform->rotation.z);

    float r00, r01, r02, r10, r11, r12, r20, r21, r22;
    if (transform->rotation_order == ROTATION_ORDER_INTRINSIC) {
        // R = Rx * Ry * Rz
        r00 = cy * cz;
        r01 = -cy * sz;
        r02 = sy;
        r10 = cx * sz + sx * sy * cz;
        r11 = cx * cz - sx * sy * sz;
        r12 = -sx * cy;
        r20 = sx * sz - cx * sy * cz;
        r21 = sx * cz + cx * sy * sz;
        r22 = cx * cy;
    } else if (transform->rotation_order == ROTATION_ORDER_YXZ) {
        // R = Ry * Rx * Rz
        r00 = cy * cz + sy * sx * sz;
        r01 = -cy * sz + sy * sx * cz;
        r02 = sy * cx;
        r10 = cx * sz;
        r11 = cx * cz;
        r12 = -sx;
        r20 = -sy * cz + cy * sx * sz;
        r21 = sy * sz + cy * sx * cz;
        r22 = cy * cx;
    } else {
        // R = Rz * Ry * Rx
        r00 = cz * cy;
        r01 = cz * sy * sx - sz * cx;
        r02 = cz * sy * cx + sz * sx;
        r10 = sz * cy;
        r11 = sz * sy * sx + cz * cx;
        r12 = sz * sy * cx - cz * sx;
        r20 = -sy;
        r21 = cy * sx;
        r22 = cy * cx;
    }

    const float scx = transform->scale.x, scy = transform->scale.y, scz = transform->scale.z;
    const float m00 = r00 * scx, m01 = r01 * scy, m02 = r02 * scz, m03 = transform->position.x;
    const float m10 = r10 * scx, m11 = r11 * scy, m12 = r12 * scz, m13 = transform->position.y;
    const float m20 = r20 * scx, m21 = r21 * scy, m22 = r22 * scz, m23 = transform->position.z;

    for (int j = 0; j < 4; j++) {
        const float i0 = in[j], i1 = in[4 + j], i2 = in[8 + j], i3 = in[12 + j];
        out[j]      = m00 * i0 + m01 * i1 + m02 * i2 + m03 * i3;
        out[4 + j]  = m10 * i0 + m11 * i1 + m12 * i2 + m13 * i3;
        out[8 + j]  = m20 * i0 + m21 * i1 + m22 * i2 + m23 * i3;
        out[12 + j] = i3;
    }
}

static void snapshot_take(MeshTransformSnapshot *s, const MeshTransform *t) {
    memset(s, 0, sizeof(*s)); // padding too: snapshots are compared with memcmp
    s->node = t;
    s->parent = t->parent;
    s->rotation_order = t->rotation_order;
    s->position = t->position;
    s->rotation = t->rotation;
    s->scale = t->scale;
}

static float mesh_recenter_y_value(const Mesh *mesh) {
    return (mesh->recenter_y && mesh->geometry) ? mesh->geometry->bound_center[1] : 0.0f;
}

// 1 when every node of the chain still has the address and values transform_matrix was built from.
static int transform_cache_valid(const Mesh *mesh) {
    const int depth = mesh->_xf_cache_depth;
    if (depth <= 0 || depth > MESH_XF_CACHE_DEPTH) return 0;
    if (mesh->_xf_cache_center_y != mesh_recenter_y_value(mesh)) return 0;
    const MeshTransform *t = &mesh->transform;
    for (int i = 0; i < depth; i++, t = t->parent) {
        if (!t) return 0;
        const MeshTransformSnapshot *c = &mesh->_xf_cache[i];
        if (t != c->node || t->parent != c->parent || t->rotation_order != c->rotation_order ||
            t->position.x != c->position.x || t->position.y != c->position.y || t->position.z != c->position.z ||
            t->rotation.x != c->rotation.x || t->rotation.y != c->rotation.y || t->rotation.z != c->rotation.z ||
            t->scale.x != c->scale.x || t->scale.y != c->scale.y || t->scale.z != c->scale.z) {
            return 0;
        }
    }
    return t == NULL; // the chain ended where it did
}

void mesh_update_transform_matrix(Mesh *mesh) {
    if (transform_cache_valid(mesh)) return;

    const float cy = mesh_recenter_y_value(mesh);
    const float initial[] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, -cy,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };

    memcpy(mesh->transform_matrix, initial, sizeof(initial));

    float tmp[16];
    int depth = 0;
    for (const MeshTransform *transform = &mesh->transform; transform; transform = transform->parent) {
        transform_apply(transform, mesh->transform_matrix, tmp);
        memcpy(mesh->transform_matrix, tmp, sizeof(tmp));
        if (depth < MESH_XF_CACHE_DEPTH) snapshot_take(&mesh->_xf_cache[depth], transform);
        depth++;
    }
    mesh->_xf_cache_center_y = cy;
    mesh->_xf_cache_depth = depth <= MESH_XF_CACHE_DEPTH ? depth : 0; // deeper chains: no cache
}

vec3 transform_point_to(const MeshTransform *node, const vec3 local, const MeshTransform *root) {
    float m[16] = {
        1.0f, 0.0f, 0.0f, local.x,
        0.0f, 1.0f, 0.0f, local.y,
        0.0f, 0.0f, 1.0f, local.z,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    float tmp[16];
    for (const MeshTransform *transform = node; transform && transform != root; transform = transform->parent) {
        transform_apply(transform, m, tmp);
        memcpy(m, tmp, sizeof(tmp));
    }
    return (vec3) {m[3], m[7], m[11]};
}

void mesh_fini(Mesh *mesh) {
    material_fini(mesh->material);
    free(mesh);
}
