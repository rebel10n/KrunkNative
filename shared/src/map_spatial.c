#include <kn_asm.h>
#include <map_spatial.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAP_SPATIAL_LARGE_CELL_LIMIT 64
#define MAP_SPATIAL_PAD_MIN_HALF_HEIGHT 3.0f

static inline uint32_t map_spatial_hash(const int32_t cx, const int32_t cy, const int32_t cz) {
    uint32_t h = (uint32_t) cx * 73856093u ^ (uint32_t) cy * 19349663u ^ (uint32_t) cz * 83492791u;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    return h;
}

static void map_spatial_clear_data(MapSpatial *sp) {
    free(sp->cells);
    free(sp->cell_items);
    free(sp->cell_coll_boxes);
    free(sp->large_items);
    free(sp->large_coll_boxes);
    free(sp->shootables);
    free(sp->pvp_zones);
    sp->cells = NULL;
    sp->cell_cap = 0;
    sp->cell_mask = 0;
    sp->cell_used = 0;
    sp->cell_items = NULL;
    sp->cell_coll_boxes = NULL;
    sp->cell_item_count = 0;
    sp->large_items = NULL;
    sp->large_coll_boxes = NULL;
    sp->large_item_count = 0;
    sp->shootables = NULL;
    sp->shootable_count = 0;
    sp->pvp_zones = NULL;
    sp->pvp_zone_count = 0;
}

void map_spatial_invalidate(Map *map) {
    if (map && map->spatial) map->spatial->dirty = 1;
}

void map_spatial_free(Map *map) {
    if (!map || !map->spatial) return;
    map_spatial_clear_data(map->spatial);
    free(map->spatial);
    map->spatial = NULL;
}

static int map_spatial_grow_cells(MapSpatial *sp, const size_t new_cap) {
    MapSpatialCell *new_cells = calloc(new_cap, sizeof(MapSpatialCell));
    if (!new_cells) return 0;
    const size_t new_mask = new_cap - 1;
    for (size_t i = 0; i < sp->cell_cap; i++) {
        if (!sp->cells[i].occupied) continue;
        size_t slot = map_spatial_hash(sp->cells[i].cx, sp->cells[i].cy, sp->cells[i].cz) & new_mask;
        while (new_cells[slot].occupied) slot = (slot + 1) & new_mask;
        new_cells[slot] = sp->cells[i];
    }
    free(sp->cells);
    sp->cells = new_cells;
    sp->cell_cap = new_cap;
    sp->cell_mask = new_mask;
    return 1;
}

static MapSpatialCell *map_spatial_find_or_insert(MapSpatial *sp, const int32_t cx, const int32_t cy, const int32_t cz) {
    if (!sp->cell_cap) {
        if (!map_spatial_grow_cells(sp, 64)) return NULL;
    } else if ((sp->cell_used + 1) * 2 >= sp->cell_cap) {
        if (!map_spatial_grow_cells(sp, sp->cell_cap * 2)) return NULL;
    }
    size_t slot = map_spatial_hash(cx, cy, cz) & sp->cell_mask;
    while (sp->cells[slot].occupied) {
        if (sp->cells[slot].cx == cx && sp->cells[slot].cy == cy && sp->cells[slot].cz == cz) {
            return &sp->cells[slot];
        }
        slot = (slot + 1) & sp->cell_mask;
    }
    sp->cells[slot].cx = cx;
    sp->cells[slot].cy = cy;
    sp->cells[slot].cz = cz;
    sp->cells[slot].offset = 0;
    sp->cells[slot].count = 0;
    sp->cells[slot].occupied = 1;
    sp->cell_used++;
    return &sp->cells[slot];
}

static MapSpatialCell *map_spatial_find(const MapSpatial *sp, const int32_t cx, const int32_t cy, const int32_t cz) {
    if (!sp || !sp->cell_cap) return NULL;
    size_t slot = map_spatial_hash(cx, cy, cz) & sp->cell_mask;
    while (sp->cells[slot].occupied) {
        if (sp->cells[slot].cx == cx && sp->cells[slot].cy == cy && sp->cells[slot].cz == cz) {
            return &sp->cells[slot];
        }
        slot = (slot + 1) & sp->cell_mask;
    }
    return NULL;
}

typedef struct {
    int32_t obj_index;
    int32_t min_cx, max_cx;
    int32_t min_cy, max_cy;
    int32_t min_cz, max_cz;
    MapCollBox coll_box;
} ObjCellSpan;

static int map_spatial_object_span(const Object *object, ObjCellSpan *span) {
    float bx = object->position.x;
    float bz = object->position.z;
    float bw, bl, bottom, top;
    if (object->jump_pad) {
        const float h = MAX(object->scale.y, MAP_SPATIAL_PAD_MIN_HALF_HEIGHT);
        bw = object->scale.x * 0.5f;
        bl = object->scale.z * 0.5f;
        bottom = object->position.y - h;
        top = object->position.y + h;
    } else {
        const vec3 size = object_box_size(object);
        if (object->collision_type == COLLISION_TYPE_CYLINDER) {
            bw = bl = MIN(size.x, size.z) * 0.5f;
        } else {
            bw = size.x * 0.5f;
            bl = size.z * 0.5f;
        }
        bottom = object->position.y;
        top = object->position.y + size.y;
    }
    if (object->collision_type != COLLISION_TYPE_CYLINDER && fabsf(object->rotation.y) > 1e-4f) {
        const float ac = fabsf(cosf(object->rotation.y));
        const float as = fabsf(sinf(object->rotation.y));
        const float rbw = ac * bw + as * bl;
        const float rbl = as * bw + ac * bl;
        bw = rbw;
        bl = rbl;
    }
    if (!isfinite(bx) || !isfinite(bz) || !isfinite(bw) || !isfinite(bl) || !isfinite(bottom) || !isfinite(top)) return 0;

    const float half_h = (top - bottom) * 0.5f;
    const float centre_y = (top + bottom) * 0.5f;
    const float ex = bw + game_constants.player_scale + 0.1f;
    const float ez = bl + game_constants.player_scale + 0.1f;
    const float ey = half_h + game_constants.player_height + 0.1f;
    const float border = object->is_border ? game_constants.border_height : 0.0f;
    const float abw = fabsf(bw);
    const float abl = fabsf(bl);
    span->coll_box.min_x = bx - abw;
    span->coll_box.max_x = bx + abw;
    span->coll_box.min_y = fminf(bottom, top);
    span->coll_box.max_y = fmaxf(bottom, top) + border;
    span->coll_box.min_z = bz - abl;
    span->coll_box.max_z = bz + abl;
    span->coll_box.obj_index = span->obj_index;
    span->coll_box.flags = object->ramp ? MAP_COLL_RAMP : 0u;
    const float f_min_cx = floorf((bx - ex) / MAP_SPATIAL_QUAD_SIZE);
    const float f_max_cx = floorf((bx + ex) / MAP_SPATIAL_QUAD_SIZE);
    const float f_min_cy = floorf((centre_y - ey) / MAP_SPATIAL_QUAD_SIZE);
    const float f_max_cy = floorf((centre_y + ey + border) / MAP_SPATIAL_QUAD_SIZE);
    const float f_min_cz = floorf((bz - ez) / MAP_SPATIAL_QUAD_SIZE);
    const float f_max_cz = floorf((bz + ez) / MAP_SPATIAL_QUAD_SIZE);
    if (fabsf(f_min_cx) > 1e7f || fabsf(f_max_cx) > 1e7f || fabsf(f_min_cy) > 1e7f ||
        fabsf(f_max_cy) > 1e7f || fabsf(f_min_cz) > 1e7f || fabsf(f_max_cz) > 1e7f) {
        // Route extreme coordinates into large_items instead of overflowing int32_t.
        span->min_cx = 0; span->max_cx = 1000;
        span->min_cy = 0; span->max_cy = 1000;
        span->min_cz = 0; span->max_cz = 1000;
        return 1;
    }

    span->min_cx = (int32_t) f_min_cx;
    span->max_cx = (int32_t) f_max_cx;
    span->min_cy = (int32_t) f_min_cy;
    span->max_cy = (int32_t) f_max_cy;
    span->min_cz = (int32_t) f_min_cz;
    span->max_cz = (int32_t) f_max_cz;
    return span->max_cx >= span->min_cx && span->max_cy >= span->min_cy && span->max_cz >= span->min_cz;
}

// Mirrors combat_object_shootable (player.c) and ai_object_blocks (ai.c) except object->active,
// which callers check on actual ray hits so direct active toggles never go stale.
static uint8_t map_spatial_shoot_flags(const Object *object) {
    if (object->no_shoot || object->collision_type == COLLISION_TYPE_NONE) return 0;
    if (object->kill || object->score_zone || object->team_zone || object->teleporter || object->checkpoint ||
        object->pickup || object->flag || object->premium || object->verified ||
        object->ladder || object->ramp) return 0;

    int combat = 1;
    int ai_los = !object->complex_coll;
    switch (object->prefab) {
        case PREFAB_TEAM_ZONE:
        case PREFAB_SPAWN_POINT:
        case PREFAB_CAMERA_POSITION:
        case PREFAB_SPECTATE_CAM:
        case PREFAB_OBJECTIVE:
        case PREFAB_BOMB_SITE:
            return 0;
        case PREFAB_DOMINATION_ZONE:
        case PREFAB_ENVIRONMENT_ZONE:
            combat = 0;
            break;
        default:
            break;
    }

    uint8_t flags = 0;
    if (combat) flags |= MAP_SHOOT_COMBAT | MAP_SHOOT_GAME_RAY;
    if (ai_los) flags |= MAP_SHOOT_AI_LOS;
    if (!flags) return 0;
    if (object->dyn) flags |= MAP_SHOOT_DYN | MAP_SHOOT_KS_ENTITY;
    if (object->no_grapple) flags |= MAP_SHOOT_NO_GRAPPLE;
    return flags;
}

static int map_spatial_rebuild(Map *map, MapSpatial *sp) {
    map_spatial_clear_data(sp);

    const size_t n = map->object_count;
    if (!n) {
        sp->dirty = 0;
        return 1;
    }

    ObjCellSpan *spans = malloc(n * sizeof(ObjCellSpan));
    size_t span_count = 0;

    size_t large_cap = 0;
    size_t shoot_cap = 0;
    size_t pvp_cap = 0;

    if (!spans) return 0;

    for (size_t i = 0; i < n; i++) {
        const Object *object = map->objects[i];
        if (!object) continue;

        // 1. PvP zones (no_pvp || force_pvp, including COLLISION_TYPE_NONE; active checked at query time)
        if (object->no_pvp || object->force_pvp) {
            if (sp->pvp_zone_count == pvp_cap) {
                const size_t next = pvp_cap ? pvp_cap * 2 : 8;
                int32_t *grown = realloc(sp->pvp_zones, next * sizeof(int32_t));
                if (!grown) goto fail;
                sp->pvp_zones = grown;
                pvp_cap = next;
            }
            sp->pvp_zones[sp->pvp_zone_count++] = (int32_t) i;
        }

        // 2. Compact shootable AABB cache
        const uint8_t sflags = map_spatial_shoot_flags(object);
        if (sflags) {
            if (sp->shootable_count == shoot_cap) {
                const size_t next = shoot_cap ? shoot_cap * 2 : 64;
                MapShootableBox *grown = realloc(sp->shootables, next * sizeof(MapShootableBox));
                if (!grown) goto fail;
                sp->shootables = grown;
                shoot_cap = next;
            }
            const vec3 size = object_box_size(object);
            const float hx = fabsf(size.x) * 0.5f;
            const float hz = fabsf(size.z) * 0.5f;
            const float y0 = object->position.y;
            const float y1 = object->position.y + size.y;
            const int rotated = object->collision_type != COLLISION_TYPE_CYLINDER && fabsf(object->rotation.y) > 1e-4f;
            const float cos_y = rotated ? cosf(object->rotation.y) : 1.0f;
            const float sin_y = rotated ? sinf(object->rotation.y) : 0.0f;
            const float world_hx = rotated ? fabsf(cos_y) * hx + fabsf(sin_y) * hz : hx;
            const float world_hz = rotated ? fabsf(sin_y) * hx + fabsf(cos_y) * hz : hz;
            MapShootableBox *box = &sp->shootables[sp->shootable_count++];
            box->min_x = object->position.x - world_hx;
            box->max_x = object->position.x + world_hx;
            box->min_y = fminf(y0, y1);
            box->max_y = fmaxf(y0, y1);
            box->min_z = object->position.z - world_hz;
            box->max_z = object->position.z + world_hz;
            box->center_x = object->position.x;
            box->center_z = object->position.z;
            box->half_x = hx;
            box->half_z = hz;
            box->cos_y = cos_y;
            box->sin_y = sin_y;
            box->object_index = (int32_t) i;
            box->flags = sflags;
            box->rotated = (uint8_t) rotated;
        }

        // 3. 3D collision grid (not complex_coll, collision_type != NONE; active checked at query time)
        if (object->complex_coll || object->collision_type == COLLISION_TYPE_NONE) continue;

        ObjCellSpan span;
        span.obj_index = (int32_t) i;
        if (!map_spatial_object_span(object, &span)) continue;

        const int64_t sx = (int64_t) span.max_cx - span.min_cx + 1;
        const int64_t sy = (int64_t) span.max_cy - span.min_cy + 1;
        const int64_t sz = (int64_t) span.max_cz - span.min_cz + 1;
        if (sx > MAP_SPATIAL_LARGE_CELL_LIMIT || sy > MAP_SPATIAL_LARGE_CELL_LIMIT || sz > MAP_SPATIAL_LARGE_CELL_LIMIT ||
            sx * sy * sz > MAP_SPATIAL_LARGE_CELL_LIMIT) {
            if (sp->large_item_count == large_cap) {
                const size_t next = large_cap ? large_cap * 2 : 16;
                int32_t *grown = realloc(sp->large_items, next * sizeof(int32_t));
                if (!grown) goto fail;
                sp->large_items = grown;
                MapCollBox *grown_boxes = realloc(sp->large_coll_boxes, next * sizeof(MapCollBox));
                if (!grown_boxes) goto fail;
                sp->large_coll_boxes = grown_boxes;
                large_cap = next;
            }
            sp->large_items[sp->large_item_count] = (int32_t) i;
            sp->large_coll_boxes[sp->large_item_count] = span.coll_box;
            sp->large_item_count++;
            continue;
        }

        spans[span_count++] = span;
        for (int32_t cx = span.min_cx; cx <= span.max_cx; cx++) {
            for (int32_t cy = span.min_cy; cy <= span.max_cy; cy++) {
                for (int32_t cz = span.min_cz; cz <= span.max_cz; cz++) {
                    MapSpatialCell *cell = map_spatial_find_or_insert(sp, cx, cy, cz);
                    if (!cell) goto fail;
                    cell->count++;
                }
            }
        }
    }

    // Prefix sum for CSR cell_items
    size_t total_items = 0;
    for (size_t i = 0; i < sp->cell_cap; i++) {
        if (!sp->cells[i].occupied) continue;
        sp->cells[i].offset = (uint32_t) total_items;
        total_items += sp->cells[i].count;
        sp->cells[i].count = 0;
    }

    if (total_items) {
        sp->cell_items = malloc(total_items * sizeof(int32_t));
        sp->cell_coll_boxes = malloc(total_items * sizeof(MapCollBox));
        if (!sp->cell_items || !sp->cell_coll_boxes) goto fail;
        sp->cell_item_count = total_items;

        // Pass 2 in ascending obj_index order guarantees strictly ascending indices per cell
        for (size_t s = 0; s < span_count; s++) {
            const ObjCellSpan *span = &spans[s];
            for (int32_t cx = span->min_cx; cx <= span->max_cx; cx++) {
                for (int32_t cy = span->min_cy; cy <= span->max_cy; cy++) {
                    for (int32_t cz = span->min_cz; cz <= span->max_cz; cz++) {
                        MapSpatialCell *cell = map_spatial_find(sp, cx, cy, cz);
                        const uint32_t slot = cell->offset + cell->count++;
                        sp->cell_items[slot] = span->obj_index;
                        sp->cell_coll_boxes[slot] = span->coll_box;
                    }
                }
            }
        }
    }

    free(spans);
    sp->generation++;
    sp->dirty = 0;
    return 1;

fail:
    free(spans);
    map_spatial_clear_data(sp);
    sp->dirty = 1;
    return 0;
}

const MapSpatial *map_spatial_get(Map *map) {
    if (!map || map->object_count <= 16) return NULL;
    if (!map->spatial) {
        map->spatial = calloc(1, sizeof(MapSpatial));
        if (!map->spatial) return NULL;
        map->spatial->dirty = 1;
    }
    if (map->spatial->dirty) {
        if (!map_spatial_rebuild(map, map->spatial)) return NULL;
    }
    return map->spatial;
}

void map_spatial_cell_iter(const MapSpatial *sp, const int32_t cx, const int32_t cy, const int32_t cz, MapSpatialCellIter *out) {
    const MapSpatialCell *cell = map_spatial_find(sp, cx, cy, cz);
    out->a = cell ? &sp->cell_items[cell->offset] : NULL;
    out->a_idx = 0;
    out->a_count = cell ? cell->count : 0;
    out->b = sp ? sp->large_items : NULL;
    out->b_idx = 0;
    out->b_count = sp ? sp->large_item_count : 0;
}

void map_spatial_cell_coll_slices(const MapSpatial *sp, const int32_t cx, const int32_t cy, const int32_t cz,
                                  const MapCollBox **out_a, size_t *out_a_count,
                                  const MapCollBox **out_b, size_t *out_b_count) {
    const MapSpatialCell *cell = map_spatial_find(sp, cx, cy, cz);
    *out_a = cell ? &sp->cell_coll_boxes[cell->offset] : NULL;
    *out_a_count = cell ? cell->count : 0;
    *out_b = sp ? sp->large_coll_boxes : NULL;
    *out_b_count = sp ? sp->large_item_count : 0;
}

size_t map_spatial_cell_collect(const MapSpatial *sp, const int32_t cx, const int32_t cy, const int32_t cz,
                                int32_t *buf, const size_t buf_cap, int32_t **out_ptr, int *out_heap) {
    MapSpatialCellIter it;
    map_spatial_cell_iter(sp, cx, cy, cz, &it);
    const size_t total = it.a_count + it.b_count;
    *out_heap = 0;
    if (!total) {
        *out_ptr = buf;
        return 0;
    }
    int32_t *dst = buf;
    if (total > buf_cap) {
        dst = malloc(total * sizeof(int32_t));
        if (!dst) {
            *out_ptr = NULL;
            return 0;
        }
        *out_heap = 1;
    }
    size_t k = 0;
    int32_t idx;
    while (map_spatial_cell_next(&it, &idx)) dst[k++] = idx;
    *out_ptr = dst;
    return k;
}

// Batched 4-wide ray vs MapShootableBox (rotated Y-OBB or axis-aligned) using kn_asm_ray_obb4.
// Matches map_spatial_ray_box() hit filtering: active lanes hit iff 0 < t <= t_max (misses write -1.0f).
uint32_t map_spatial_ray_obb4(const MapShootableBox *const boxes[4], const int count,
                              const vec3 origin, const vec3 dir, const float t_max,
                              float out_tmin[4]) {
    if (!boxes || count <= 0 || t_max <= 0.0f) {
        if (out_tmin) {
            out_tmin[0] = out_tmin[1] = out_tmin[2] = out_tmin[3] = -1.0f;
        }
        return 0;
    }
    const int n = count > 4 ? 4 : count;
    KnObb4Soa soa;
    memset(&soa, 0, sizeof(soa));
    uint32_t valid_mask = 0;
    for (int i = 0; i < n; i++) {
        const MapShootableBox *b = boxes[i];
        if (!b) continue;
        soa.center_x[i] = b->center_x;
        soa.center_z[i] = b->center_z;
        soa.cos_y[i] = b->rotated ? b->cos_y : 1.0f;
        soa.sin_y[i] = b->rotated ? b->sin_y : 0.0f;
        soa.half_x[i] = b->half_x;
        soa.half_z[i] = b->half_z;
        soa.min_y[i] = b->min_y;
        soa.max_y[i] = b->max_y;
        valid_mask |= (1u << i);
    }
    if (!valid_mask) {
        if (out_tmin) {
            out_tmin[0] = out_tmin[1] = out_tmin[2] = out_tmin[3] = -1.0f;
        }
        return 0;
    }
    const float ray_o[3] = {origin.x, origin.y, origin.z};
    const float ray_d[3] = {dir.x, dir.y, dir.z};
    float tmin[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    const uint32_t raw_mask = kn_asm_ray_obb4(ray_o, ray_d, &soa, t_max, tmin) & valid_mask;
    uint32_t hit_mask = 0;
    for (int i = 0; i < 4; i++) {
        if ((raw_mask & (1u << i)) && tmin[i] > 0.0f && tmin[i] <= t_max) {
            hit_mask |= (1u << i);
            if (out_tmin) out_tmin[i] = tmin[i];
        } else if (out_tmin) {
            out_tmin[i] = -1.0f;
        }
    }
    return hit_mask;
}
