#ifndef KRUNKNATIVE_MAP_SPATIAL_H
#define KRUNKNATIVE_MAP_SPATIAL_H

#include <shared.h>
#include <stddef.h>
#include <stdint.h>

#define MAP_SPATIAL_QUAD_SIZE 150.0f

#define MAP_SHOOT_COMBAT     0x01u
#define MAP_SHOOT_GAME_RAY   0x02u
#define MAP_SHOOT_AI_LOS     0x04u
#define MAP_SHOOT_DYN        0x08u
#define MAP_SHOOT_KS_ENTITY  0x10u
#define MAP_SHOOT_NO_GRAPPLE 0x20u

typedef struct {
    int32_t cx, cy, cz;
    uint32_t offset;
    uint32_t count;
    uint8_t occupied;
} MapSpatialCell;

typedef struct {
    float min_x, min_y, min_z;
    float max_x, max_y, max_z;
    float center_x, center_z;
    float half_x, half_z;
    float cos_y, sin_y;
    int32_t object_index;
    uint8_t flags;
    uint8_t rotated;
} MapShootableBox;

#define MAP_COLL_RAMP 0x01u

typedef struct {
    float min_x, max_x;
    float min_y, max_y;
    float min_z, max_z;
    int32_t obj_index;
    uint32_t flags;
} MapCollBox;

typedef struct MapSpatial_t {
    int dirty;
    uint32_t generation;

    // 3D collision grid (MOVEMENT_QUAD_SIZE = 150.0f)
    MapSpatialCell *cells;
    size_t cell_cap;
    size_t cell_mask;
    size_t cell_used;

    int32_t *cell_items;
    MapCollBox *cell_coll_boxes;
    size_t cell_item_count;

    int32_t *large_items;
    MapCollBox *large_coll_boxes;
    size_t large_item_count;

    // Compact contiguous shootable AABB cache (ascending object_index)
    MapShootableBox *shootables;
    size_t shootable_count;

    // Cached active PvP zone object indices (no_pvp || force_pvp)
    int32_t *pvp_zones;
    size_t pvp_zone_count;
} MapSpatial;

typedef struct {
    const int32_t *a;
    size_t a_idx, a_count;
    const int32_t *b;
    size_t b_idx, b_count;
} MapSpatialCellIter;

void map_spatial_invalidate(Map *map);
void map_spatial_free(Map *map);
const MapSpatial *map_spatial_get(Map *map);

void map_spatial_cell_iter(const MapSpatial *sp, int32_t cx, int32_t cy, int32_t cz, MapSpatialCellIter *out);

void map_spatial_cell_coll_slices(const MapSpatial *sp, int32_t cx, int32_t cy, int32_t cz,
                                  const MapCollBox **out_a, size_t *out_a_count,
                                  const MapCollBox **out_b, size_t *out_b_count);

// Copies merged ascending indices for (cx, cy, cz) into buf (or heap if total > buf_cap).
// Returns total count; sets *out_ptr to buf or a malloc'd array (*out_heap = 1 if caller must free).
size_t map_spatial_cell_collect(const MapSpatial *sp, int32_t cx, int32_t cy, int32_t cz,
                                int32_t *buf, size_t buf_cap, int32_t **out_ptr, int *out_heap);

static inline int map_spatial_cell_next(MapSpatialCellIter *it, int32_t *out_index) {
    if (it->a_idx < it->a_count) {
        if (it->b_idx < it->b_count && it->b[it->b_idx] < it->a[it->a_idx]) {
            *out_index = it->b[it->b_idx++];
        } else {
            *out_index = it->a[it->a_idx++];
        }
        return 1;
    }
    if (it->b_idx < it->b_count) {
        *out_index = it->b[it->b_idx++];
        return 1;
    }
    return 0;
}

// Exact line_in_rect parity test on a precomputed MapShootableBox (local-frame OBB when rotated).
static inline float map_spatial_ray_box(const vec3 origin, const vec3 dir, const MapShootableBox *b) {
    float ox, oy, oz, rdx, rdy, rdz;
    float min_x, max_x, min_z, max_z;
    if (b->rotated) {
        const float dx = origin.x - b->center_x;
        const float dz = origin.z - b->center_z;
        // World -> local inverse of KrunkNative rotateY (mesh.c, gltf.c).
        ox = dx * b->cos_y - dz * b->sin_y;
        oz = dx * b->sin_y + dz * b->cos_y;
        rdx = dir.x * b->cos_y - dir.z * b->sin_y;
        rdz = dir.x * b->sin_y + dir.z * b->cos_y;
        min_x = -b->half_x;
        max_x = b->half_x;
        min_z = -b->half_z;
        max_z = b->half_z;
    } else {
        ox = origin.x;
        oz = origin.z;
        rdx = dir.x;
        rdz = dir.z;
        min_x = b->min_x;
        max_x = b->max_x;
        min_z = b->min_z;
        max_z = b->max_z;
    }
    oy = origin.y;
    rdy = dir.y;

    if ((rdx > 0.0f && max_x < ox) || (rdx < 0.0f && min_x > ox) ||
        (rdy > 0.0f && b->max_y < oy) || (rdy < 0.0f && b->min_y > oy) ||
        (rdz > 0.0f && max_z < oz) || (rdz < 0.0f && min_z > oz)) return -1.0f;

    const float tx1 = (min_x - ox) / rdx;
    const float tx2 = (max_x - ox) / rdx;
    const float ty1 = (b->min_y - oy) / rdy;
    const float ty2 = (b->max_y - oy) / rdy;
    const float tz1 = (min_z - oz) / rdz;
    const float tz2 = (max_z - oz) / rdz;

    const float tmin = MAX(MAX(MIN(tx1, tx2), MIN(ty1, ty2)), MIN(tz1, tz2));
    const float tmax = MIN(MIN(MAX(tx1, tx2), MAX(ty1, ty2)), MAX(tz1, tz2));

    return tmin <= tmax && tmin > 0.0f ? tmin : -1.0f;
}

// Batched 4-wide ray vs MapShootableBox (rotated Y-OBB or axis-aligned) using kn_asm_ray_obb4.
// Matches map_spatial_ray_box() hit filtering: active lanes hit iff 0 < t <= t_max (misses write -1.0f).
uint32_t map_spatial_ray_obb4(const MapShootableBox *const boxes[4], int count,
                              vec3 origin, vec3 dir, float t_max, float out_tmin[4]);

#endif
