// Bot navigation grid: a C port of the idea of Krunker v7.1.4 shared/navmesh.ts + the bot
// worker's A* (bot/ai/state.ts findPath): walkable surfaces sampled on a grid from the map's
// solid boxes (support tops and ramps, a standing player's headroom), links between
// neighbouring cells (walk within climbHeight, jump up to a jumpable ledge, drop down), A* with
// a binary heap and a closest-reachable fallback, and line-of-ground path smoothing.
//
// Built lazily for the authority's current map the first time a bot needs a path (tens of
// milliseconds on the largest v3.1.1 maps), dropped on a map change. Dynamic objects
// (destructibles, gates) are static for the grid, like v7's first pass.
//
// v7.1.4's bots path over its generated Source-style nav areas instead (navgen.ts, ported as
// shared/src/navgen.c for the show_navmeshes overlay). KrunkNative keeps this grid on purpose:
// v7's area links climb up to 21 units (jumpHeight 18 + climbHeight 3) while a standing jump
// peaks near 14, and they ignore jump pads and kill volumes. With bots pathing on the generated
// mesh, bot_test and bots_e2e still passed, but in 120 s runs of 8 bots, stuck recoveries went
// from 2 to 62 on Shipyard and from 17 to 47 on Little Town (doc/console.md "show_navmeshes").
#include <bots.h>
#include <pcg_basic.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

#define NAV_CELL 8.0f            // world units per cell (v7 cellSize 12: v3.1.1 doorways need finer)
#define NAV_RADIUS 3.6f          // playerScale 2.45 + collPad 1.1: the grid's (conservative) body
#define NAV_BODY 2.7f            // the solid body the collisions use (playerScale 2.45 + a margin): the sweeps
#define NAV_FOOT 1.5f            // the sweeps' ground probe half size: the body (2.45) bridges a seam
                                 // between floor tiles narrower than this; past a real lip the centre
                                 // is at most this far out with most of the body still on the floor
#define NAV_HEIGHT 11.0f         // config.playerHeight
#define NAV_STEP 3.5f            // config.climbHeight 3 (+ tolerance)
#define NAV_CLIMB 3.05f          // what a walk really steps up (climbHeight 3): the sweeps
#define NAV_JUMP 8.5f            // the highest ledge a standing jump reaches
#define NAV_DROP 64.0f           // the deepest drop a link takes
#define NAV_LAYERS 6             // surfaces per cell
#define NAV_BUCKET 32.0f         // spatial hash bucket of the solid boxes
#define NAV_MAX_CELLS 400000
#define NAV_JUMP_COST 12.0f
#define NAV_DROP_COST 6.0f
#define NAV_VOID_COST 40.0f      // per step on a node beside a fall out of the map
#define NAV_EDGE_MARGIN 2.0f     // a node needs ground this far around it (no standing on the lip)
#define NAV_SUB_OFFSET 2.5f      // a cell whose centre is no good tries these offsets (narrow walkways, lips)
#define NAV_BLOCK_COST 60.0f     // per step through a node a bot got stuck at lately (bot_nav_penalize)
#define NAV_CLIMB_MAX 2          // ladder links per node (a ladder's base and top; a node beside two ladders)
#define NAV_CLIMB_BASE 8.0f      // a ladder's base node: within this far of the ground in front of it
#define NAV_CLIMB_TOP 10.0f      // a ladder's top node: within this far of the ladder, at its top height
#define NAV_TRAP_COST 400.0f     // a drop into an area with no walk or jump back out (a pit, a pool): only when the goal is in it

typedef struct {
    float x0, x1, y0, y1, z0, z1;
    unsigned char ramp;
    unsigned char cyl;           // a CYLINDER: the body collides with the circle (player.c), not the box
    unsigned char border;        // a border ("bo"): solid borderH (500) over its top, no floor to stand on
    float rsx, rsz, rex, rez;    // ramp start / end (x, z)
    float cx, cz, rad;           // cyl: the circle (radius min(sx, sz) / 2, movement_box)
} NavBox;

typedef struct {
    float x0, x1, y0, y1, z0, z1;
    int32_t box_idx;
    uint8_t ramp;
    uint8_t cyl;
} NavBucketBox;

typedef struct {
    int32_t dst[NAV_CLIMB_MAX];
} NavClimbEntry;

typedef struct {
    uint32_t gen;                // 0 unset, open_gen open, open_gen + 1 closed
    float g;
    int32_t parent;              // -1 none
    uint32_t pkind;              // parent link kind (0 walk, 1 jump, 2 drop)
} NavAStarState;

static inline uint32_t nav_f32_bits(const float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static inline uint32_t nav_heap_fbits(const uint64_t e) { return (uint32_t) e; }
static inline int32_t nav_heap_node(const uint64_t e) { return (int32_t) (e >> 32); }

typedef struct {
    float x, z;
} NavNodeXZ;

_Static_assert(sizeof(NavNodeXZ) == 8, "NavNodeXZ must be 8 bytes");

typedef struct {
    float x, y, z;               // the sample point (feet): the cell centre, or an offset inside the cell
    float penalty_until;         // game time (ms) until which the node costs NAV_BLOCK_COST extra (0 none)
    int32_t component;
    uint8_t void_edge;           // an orthogonal neighbour cell has nothing to land on
    uint8_t climbs;              // climb links in use (0..NAV_CLIMB_MAX)
    uint16_t climb_idx;          // index into nav->climb_entries when climbs > 0
    uint8_t kind[8];             // 0 walk, 1 jump, 2 drop
    int32_t link[8];             // node per direction, -1 none
} NavNode;

_Static_assert(sizeof(NavNode) == 64, "NavNode must fit one 64-byte cache line");
_Static_assert(sizeof(NavAStarState) == 16, "NavAStarState must be 16 bytes");

typedef struct {
    float x0, x1, y0, y1, z0, z1;
} NavHazard;

typedef struct {
    float x, y, z;
    float y_hi;
    float reach;
    uint8_t direction;
} NavLadder;

struct BotNav_t {
    const void *key;             // Map.raw_data the grid was built for
    size_t key_objects;
    float x0, z0;
    int w, h;                    // cells
    int32_t *cell_first;         // w * h + 1 offsets into nodes
    NavNode *nodes;
    NavNodeXZ *node_xz;
    int node_count;
    NavClimbEntry *climb_entries;
    int climb_count;
    int climb_cap;
    NavBox *boxes;
    int box_count;
    NavHazard *hazards;
    int hazard_count;
    NavLadder *ladders;
    int ladder_count;
    int32_t *bucket_first;       // spatial hash: bw * bh + 1 offsets into bucket_boxes
    int32_t *bucket_nonramp;     // end of non-ramp boxes within each bucket [bucket_first[k], bucket_nonramp[k])
    NavBucketBox *bucket_boxes;  // flat packed box bounds + flags for cache-local queries
    int bw, bh;
    float bx0, bz0;
    int largest_component;
    int comp_count;
    int32_t *comp_first;         // comp_count + 1 offsets into comp_nodes
    int32_t *comp_nodes;         // non-void-edge node indices grouped by component
    float max_penalty_until;
    // A* scratch
    NavAStarState *state;
    uint32_t generation;
    uint64_t *heap;
    int heap_cap;
    vec3 *raw;
    uint8_t *raw_kind;
    int raw_cap;
};

static const int k_dx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
static const int k_dz[8] = {0, 0, 1, -1, 1, -1, 1, -1};

// What blocks / carries a player: player_do_map_collisions' else-chain (jump pads, zones,
// objectives, teleporters, check points, pickups, flags, kill volumes, ladders and onEnter /
// onInteract triggers are walk-through), plus the collider-less helper prefabs.
int bot_object_blocks_player(const Object *o) {
    if (!o->active) return 0;
    if (o->collision_type == COLLISION_TYPE_NONE && !o->force_col) return 0;
    if (o->jump_pad || o->score_zone || o->objective || o->bomb_site || o->premium || o->verified || o->team_zone || o->teleporter ||
        o->checkpoint || o->pickup || o->flag || o->kill || o->ladder) return 0;
    const int event = game_object_event(o);
    if (event == TRIGGER_EVENT_ON_ENTER || event == TRIGGER_EVENT_ON_INTERACT) return 0;
    switch (o->prefab) {
        case PREFAB_SPAWN_POINT:
        case PREFAB_CAMERA_POSITION:
        case PREFAB_SPECTATE_CAM:
            return 0;
        default:
            return 1;
    }
}

#define nav_box_solid bot_object_blocks_player

static float nav_ramp_y(const NavBox *b, const float x, const float z) {
    const float dx = b->rex - b->rsx, dz = b->rez - b->rsz;
    const float len = dx * dx + dz * dz;
    float t = len > 0.0f ? ((x - b->rsx) * dx + (z - b->rsz) * dz) / len : 0.0f;
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return b->y0 + (b->y1 - b->y0) * t;
}

// A cylinder's circle meets the rectangle [x0, x1] x [z0, z1] (a point when x0 == x1, z0 == z1).
// Every test below takes a box by its bounds first; a cylinder (a tower, a column: clockwork's
// invisible 424-wide one) must also pass this, or the corners of its bounds, which the body walks
// through, are walls and floors to the grid (KN bug: clockwork's spawn at (338, 18, 71) stood
// inside the bounds of the cylinder beside it, off the grid, and its bot never moved).
static int nav_cyl_rect(const NavBox *b, const float x0, const float x1, const float z0, const float z1) {
    const float qx = CLAMP(b->cx, x0, x1) - b->cx, qz = CLAMP(b->cz, z0, z1) - b->cz;
    return qx * qx + qz * qz < b->rad * b->rad;
}
#define NAV_CYL_MISS(box, X0, X1, Z0, Z1) ((box)->cyl && !nav_cyl_rect(box, X0, X1, Z0, Z1))

// The top a standing player meets inside the box at (x, z): the ramp surface or the top.
static float nav_box_top(const NavBox *b, const float x, const float z) { return b->ramp ? nav_ramp_y(b, x, z) : b->y1; }

static inline int nav_bucket_clamp(const float v, const float origin, const float inv_bucket, const int limit) {
    const float s = (v - origin) * inv_bucket;
    if (!(s > 0.0f)) return 0;
    const float maxf = (float) (limit - 1);
    return (int) (s < maxf ? s : maxf);
}

// Krunker maps are bounded well below float overflow/underflow, so sqrtf avoids hypotf PLT calls.
static inline float nav_hypot2(const float dx, const float dz) {
    return sqrtf(dx * dx + dz * dz);
}

static int nav_bucket_index(const BotNav *nav, const float x, const float z) {
    const float inv_bucket = 1.0f / NAV_BUCKET;
    const int bx = nav_bucket_clamp(x, nav->bx0, inv_bucket, nav->bw);
    const int bz = nav_bucket_clamp(z, nav->bz0, inv_bucket, nav->bh);
    return bz * nav->bw + bx;
}

// Visit every box whose bucket overlaps [x0, x1] x [z0, z1] (a box may be visited twice).
#define NAV_FOR_BOXES(nav, X0, X1, Z0, Z1, ...) do { \
    const int _a = nav_bucket_index(nav, X0, Z0), _b = nav_bucket_index(nav, X1, Z1); \
    const int _ax = _a % (nav)->bw, _az = _a / (nav)->bw, _bx = _b % (nav)->bw, _bz = _b / (nav)->bw; \
    for (int _z = _az; _z <= _bz; _z++) for (int _x = _ax; _x <= _bx; _x++) { \
        const int _k = _z * (nav)->bw + _x; \
        for (int _i = (nav)->bucket_first[_k]; _i < (nav)->bucket_first[_k + 1]; _i++) { \
            const NavBox *box = &(nav)->boxes[(nav)->bucket_boxes[_i].box_idx]; \
            __VA_ARGS__ \
        } \
    } \
} while (0)

#define NAV_RAMP_SNAP 24.0f      // the highest a ramp's side lifts a walker onto its surface (a link up)

// Krunker's ramps lift whoever walks into them onto their surface, from the side as well as up
// the slope (player_do_map_collisions: below the top and touching the box, the feet snap to the
// surface height): the highest ramp surface above `y` at (x, z) whose box the body (feet at y)
// touches; 1 and *out when there is one.
static int nav_ramp_snap(const BotNav *nav, const float x, const float y, const float z, float *out) {
    int found = 0;
    float best = y;
    NAV_FOR_BOXES(nav, x, x, z, z, {
        if (!box->ramp || x < box->x0 || x > box->x1 || z < box->z0 || z > box->z1) continue;
        const float top = nav_ramp_y(box, x, z);
        if (top > best + 0.01f && box->y0 < y + NAV_HEIGHT && top <= y + NAV_RAMP_SNAP) {
            best = top;
            found = 1;
        }
    });
    if (found) *out = best;
    return found;
}

// A standing body at (x, y, z): nothing solid between y + NAV_STEP and y + NAV_HEIGHT.
static int nav_clear(const BotNav *nav, const float x, const float y, const float z) {
    const float r = NAV_RADIUS;
    NAV_FOR_BOXES(nav, x - r, x + r, z - r, z + r, {
        if (box->x1 < x - r || box->x0 > x + r || box->z1 < z - r || box->z0 > z + r || NAV_CYL_MISS(box, x - r, x + r, z - r, z + r)) continue;
        const float top = box->ramp ? nav_box_top(box, x, z) : box->y1;
        if (box->y0 < y + NAV_HEIGHT && top > y + NAV_STEP) return 0;
    });
    return 1;
}

// Ground near height y under the point (x, z): a top (or ramp surface) within a step of it
// (stairs are thin boxes a step apart; a lip over a fall has nothing).
static int nav_supported_point(const BotNav *nav, const float x, const float y, const float z) {
    NAV_FOR_BOXES(nav, x, x, z, z, {
        if (x < box->x0 || x > box->x1 || z < box->z0 || z > box->z1 || NAV_CYL_MISS(box, x, x, z, z)) continue;
        const float top = nav_box_top(box, x, z);
        if (top >= y - NAV_STEP && top <= y + NAV_STEP) return 1;
    });
    return 0;
}

// The whole footprint stands on ground (any boxes, so tiled floors count).
static int nav_supported(const BotNav *nav, const float x, const float y, const float z) {
    const float m = NAV_EDGE_MARGIN;
    return nav_supported_point(nav, x - m, y, z - m) && nav_supported_point(nav, x + m, y, z - m) &&
           nav_supported_point(nav, x - m, y, z + m) && nav_supported_point(nav, x + m, y, z + m);
}

typedef struct {
    float dx, dy, dz;
    float inv_dx, inv_dy, inv_dz;
    float inv_two_qa, four_qa;
    uint8_t parx, pary, parz;
    uint8_t dx_neg, dy_neg, dz_neg;
    uint8_t qa_small;
} NavSegRay;

static inline void nav_seg_ray_init(NavSegRay *r, const float dx, const float dy, const float dz) {
    r->dx = dx;
    r->dy = dy;
    r->dz = dz;
    r->parx = (uint8_t) (fabsf(dx) < 1e-6f);
    r->pary = (uint8_t) (fabsf(dy) < 1e-6f);
    r->parz = (uint8_t) (fabsf(dz) < 1e-6f);
    r->dx_neg = (uint8_t) (dx < 0.0f);
    r->dy_neg = (uint8_t) (dy < 0.0f);
    r->dz_neg = (uint8_t) (dz < 0.0f);
    r->inv_dx = r->parx ? 0.0f : 1.0f / dx;
    r->inv_dy = r->pary ? 0.0f : 1.0f / dy;
    r->inv_dz = r->parz ? 0.0f : 1.0f / dz;
    const float qa = dx * dx + dz * dz;
    r->qa_small = (uint8_t) (qa < 1e-8f);
    r->inv_two_qa = r->qa_small ? 0.0f : 1.0f / (2.0f * qa);
    r->four_qa = 4.0f * qa;
}

static __attribute__((noinline)) int nav_segment_hits_cyl(
    const NavBox *box, const float ax, const float az,
    const NavSegRay *r, float t0, float t1) {
    const float ox = ax - box->cx, oz = az - box->cz;
    const float qc = ox * ox + oz * oz - box->rad * box->rad;
    if (r->qa_small) return qc < 0.0f;
    const float qb = 2.0f * (ox * r->dx + oz * r->dz);
    const float disc = qb * qb - r->four_qa * qc;
    if (disc <= 0.0f) return 0;
    const float sq = sqrtf(disc);
    const float ct0 = (-qb - sq) * r->inv_two_qa, ct1 = (-qb + sq) * r->inv_two_qa;
    if (ct0 > t0) t0 = ct0;
    if (ct1 < t1) t1 = ct1;
    return t0 <= t1 && t1 > 0.0f && t0 < 1.0f;
}

// Assumes the box AABB already overlaps [min(a,b), max(a,b)], so parallel axes are already inside.
static inline int nav_segment_hits_box_bb_gen(
    const NavBucketBox *bb, const NavBox *boxes,
    const float ax, const float ay, const float az, const NavSegRay *r) {
    float t0 = 0.0f, t1 = 1.0f;
    if (!r->parx) {
        const float n = ((r->dx_neg ? bb->x1 : bb->x0) - ax) * r->inv_dx;
        const float f = ((r->dx_neg ? bb->x0 : bb->x1) - ax) * r->inv_dx;
        if (n > t0) t0 = n;
        if (f < t1) t1 = f;
        if (t0 > t1 || t1 <= 0.0f || t0 >= 1.0f) return 0;
    }
    if (!r->pary) {
        const float n = ((r->dy_neg ? bb->y1 : bb->y0) - ay) * r->inv_dy;
        const float f = ((r->dy_neg ? bb->y0 : bb->y1) - ay) * r->inv_dy;
        if (n > t0) t0 = n;
        if (f < t1) t1 = f;
        if (t0 > t1 || t1 <= 0.0f || t0 >= 1.0f) return 0;
    }
    if (!r->parz) {
        const float n = ((r->dz_neg ? bb->z1 : bb->z0) - az) * r->inv_dz;
        const float f = ((r->dz_neg ? bb->z0 : bb->z1) - az) * r->inv_dz;
        if (n > t0) t0 = n;
        if (f < t1) t1 = f;
        if (t0 > t1 || t1 <= 0.0f || t0 >= 1.0f) return 0;
    }
    if (bb->cyl) return nav_segment_hits_cyl(&boxes[bb->box_idx], ax, az, r, t0, t1);
    return t1 > 0.0f && t0 < 1.0f;
}

static inline float nav_fmin(const float a, const float b) { return a < b ? a : b; }
static inline float nav_fmax(const float a, const float b) { return a > b ? a : b; }

static inline __attribute__((always_inline)) int nav_segment_bucket_hit_horiz(
    const NavBucketBox *bb, const NavBucketBox *bb_end,
    const NavBox *boxes,
    const float ax, const float az,
    const float minx, const float maxx,
    const float miny, const float maxy,
    const float minz, const float maxz,
    const NavSegRay *r) {
    const float inv_dx = r->inv_dx, inv_dz = r->inv_dz;
    for (; bb < bb_end; bb++) {
        if (bb->y1 < miny || bb->y0 > maxy) continue;
        if ((bb->x1 < minx) | (bb->x0 > maxx) | (bb->z1 < minz) | (bb->z0 > maxz)) continue;
        const float xa = (bb->x0 - ax) * inv_dx, xb = (bb->x1 - ax) * inv_dx;
        const float za = (bb->z0 - az) * inv_dz, zb = (bb->z1 - az) * inv_dz;
        const float t0 = nav_fmax(nav_fmin(xa, xb), nav_fmin(za, zb));
        const float t1 = nav_fmin(nav_fmax(xa, xb), nav_fmax(za, zb));
        if ((t0 > t1) | (t1 <= 0.0f) | (t0 >= 1.0f)) continue;
        if (__builtin_expect(bb->cyl, 0)) {
            const float ct0 = t0 > 0.0f ? t0 : 0.0f;
            const float ct1 = t1 < 1.0f ? t1 : 1.0f;
            if (nav_segment_hits_cyl(&boxes[bb->box_idx], ax, az, r, ct0, ct1)) return 1;
            continue;
        }
        return 1;
    }
    return 0;
}

static inline __attribute__((always_inline)) int nav_segment_bucket_hit_3d(
    const NavBucketBox *bb, const NavBucketBox *bb_end,
    const NavBox *boxes,
    const float ax, const float ay, const float az,
    const float minx, const float maxx,
    const float miny, const float maxy,
    const float minz, const float maxz,
    const NavSegRay *r) {
    const float inv_dx = r->inv_dx, inv_dy = r->inv_dy, inv_dz = r->inv_dz;
    for (; bb < bb_end; bb++) {
        if (bb->y1 < miny || bb->y0 > maxy) continue;
        if ((bb->x1 < minx) | (bb->x0 > maxx) | (bb->z1 < minz) | (bb->z0 > maxz)) continue;
        const float xa = (bb->x0 - ax) * inv_dx, xb = (bb->x1 - ax) * inv_dx;
        const float ya = (bb->y0 - ay) * inv_dy, yb = (bb->y1 - ay) * inv_dy;
        const float za = (bb->z0 - az) * inv_dz, zb = (bb->z1 - az) * inv_dz;
        const float t0 = nav_fmax(nav_fmin(xa, xb), nav_fmax(nav_fmin(ya, yb), nav_fmin(za, zb)));
        const float t1 = nav_fmin(nav_fmax(xa, xb), nav_fmin(nav_fmax(ya, yb), nav_fmax(za, zb)));
        if ((t0 > t1) | (t1 <= 0.0f) | (t0 >= 1.0f)) continue;
        if (__builtin_expect(bb->cyl, 0)) {
            const float ct0 = t0 > 0.0f ? t0 : 0.0f;
            const float ct1 = t1 < 1.0f ? t1 : 1.0f;
            if (nav_segment_hits_cyl(&boxes[bb->box_idx], ax, az, r, ct0, ct1)) return 1;
            continue;
        }
        return 1;
    }
    return 0;
}

static inline __attribute__((always_inline)) int nav_segment_bucket_hit_gen(
    const NavBucketBox *bb, const NavBucketBox *bb_end,
    const NavBox *boxes,
    const float ax, const float ay, const float az,
    const float minx, const float maxx,
    const float miny, const float maxy,
    const float minz, const float maxz,
    const NavSegRay *r) {
    for (; bb < bb_end; bb++) {
        if (bb->y1 < miny || bb->y0 > maxy) continue;
        if ((bb->x1 < minx) | (bb->x0 > maxx) | (bb->z1 < minz) | (bb->z0 > maxz)) continue;
        if (nav_segment_hits_box_bb_gen(bb, boxes, ax, ay, az, r)) return 1;
    }
    return 0;
}

static __attribute__((noinline)) int nav_segment_bucket_hit_k(
    const int32_t *bf, const int32_t *bnr, const NavBucketBox *bucket_boxes, const NavBox *boxes,
    const int k, const int horiz,
    const float ax, const float ay, const float az,
    const float minx, const float maxx,
    const float miny, const float maxy,
    const float minz, const float maxz,
    const NavSegRay *r) {
    const int s = bf[k], e = bnr[k];
    if (s == e) return 0;
    if (horiz) {
        return nav_segment_bucket_hit_horiz(bucket_boxes + s, bucket_boxes + e, boxes, ax, az, minx, maxx, miny, maxy, minz, maxz, r);
    }
    return nav_segment_bucket_hit_3d(bucket_boxes + s, bucket_boxes + e, boxes, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r);
}

static inline __attribute__((always_inline)) int nav_segment_dda_impl(
    const int32_t *bf, const int32_t *bnr, const NavBucketBox *bucket_boxes, const NavBox *boxes,
    const int bw, const float bx0, const float bz0,
    const int ix0, const int ix1, const int iz0, const int iz1,
    int gx, int gz, const int ex, const int ez, const int horiz,
    const float ax, const float ay, const float az,
    const float minx, const float maxx,
    const float miny, const float maxy,
    const float minz, const float maxz,
    const NavSegRay *r) {
    const int sx = ex > gx ? 1 : (ex < gx ? -1 : 0);
    const int sz = ez > gz ? 1 : (ez < gz ? -1 : 0);
    float tmax_x = sx > 0 ? (bx0 + (float) (gx + 1) * NAV_BUCKET - ax) * r->inv_dx
                 : sx < 0 ? (bx0 + (float) gx * NAV_BUCKET - ax) * r->inv_dx : 1e30f;
    float tmax_z = sz > 0 ? (bz0 + (float) (gz + 1) * NAV_BUCKET - az) * r->inv_dz
                 : sz < 0 ? (bz0 + (float) gz * NAV_BUCKET - az) * r->inv_dz : 1e30f;
    const float tdelta_x = sx != 0 ? fabsf(NAV_BUCKET * r->inv_dx) : 1e30f;
    const float tdelta_z = sz != 0 ? fabsf(NAV_BUCKET * r->inv_dz) : 1e30f;
    const int max_steps = abs(ex - gx) + abs(ez - gz) + 1;
    for (int step = 0; step < max_steps; step++) {
        if (nav_segment_bucket_hit_k(bf, bnr, bucket_boxes, boxes, gz * bw + gx, horiz, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
        if (gx == ex && gz == ez) break;
        const float diff = tmax_x - tmax_z;
        if (fabsf(diff) <= 1e-4f && sx != 0 && sz != 0) {
            // Corner graze: check the adjacent cell along X before stepping diagonally to Z.
            const int nx = gx + sx;
            if (nx >= ix0 && nx <= ix1) {
                if (nav_segment_bucket_hit_k(bf, bnr, bucket_boxes, boxes, gz * bw + nx, horiz, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
            }
            const int nz = gz + sz;
            if (nz >= iz0 && nz <= iz1) {
                if (nav_segment_bucket_hit_k(bf, bnr, bucket_boxes, boxes, nz * bw + gx, horiz, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
            }
            gx = nx;
            gz = nz;
            tmax_x = (gx == ex) ? 1e30f : (tmax_x + tdelta_x);
            tmax_z = (gz == ez) ? 1e30f : (tmax_z + tdelta_z);
        } else if (diff < 0.0f) {
            gx += sx;
            tmax_x = (gx == ex) ? 1e30f : (tmax_x + tdelta_x);
        } else {
            gz += sz;
            tmax_z = (gz == ez) ? 1e30f : (tmax_z + tdelta_z);
        }
    }
    return 1;
}

// The segment a -> b (feet points) at waist height crosses no wall (with precomputed ray).
static int nav_segment_clear_ray(const BotNav *nav, const float ax, const float ay, const float az,
                                 const float bx, const float by, const float bz, const NavSegRay *r) {
    const float minx = MIN(ax, bx), maxx = MAX(ax, bx);
    const float miny = MIN(ay, by), maxy = MAX(ay, by);
    const float minz = MIN(az, bz), maxz = MAX(az, bz);
    const float bx0 = nav->bx0, bz0 = nav->bz0, inv_bucket = 1.0f / NAV_BUCKET;
    const int bw = nav->bw, bh = nav->bh;
    const int ix0 = nav_bucket_clamp(minx, bx0, inv_bucket, bw);
    const int iz0 = nav_bucket_clamp(minz, bz0, inv_bucket, bh);
    const int ix1 = nav_bucket_clamp(maxx, bx0, inv_bucket, bw);
    const int iz1 = nav_bucket_clamp(maxz, bz0, inv_bucket, bh);

    const int axis_par = r->parx | r->parz;
    const int horiz = r->pary;
    const int32_t *bf = nav->bucket_first;
    const int32_t *bnr = nav->bucket_nonramp;
    const NavBucketBox *bucket_boxes = nav->bucket_boxes;
    const NavBox *boxes = nav->boxes;

    // Small 1x1..2x2 spans (most nav_build and smoothing checks) or near-axis-aligned segments
    // avoid DDA setup overhead and zero-inv_d edge cases.
    if (ix0 == ix1 && iz0 == iz1) {
        const int k = iz0 * bw + ix0;
        const int s = bf[k], e = bnr[k];
        if (s == e) return 1;
        if (axis_par) return !nav_segment_bucket_hit_gen(bucket_boxes + s, bucket_boxes + e, boxes, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r);
        if (horiz) return !nav_segment_bucket_hit_horiz(bucket_boxes + s, bucket_boxes + e, boxes, ax, az, minx, maxx, miny, maxy, minz, maxz, r);
        return !nav_segment_bucket_hit_3d(bucket_boxes + s, bucket_boxes + e, boxes, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r);
    }
    if ((ix1 - ix0 <= 1 && iz1 - iz0 <= 1) || axis_par) {
        if (axis_par) {
            for (int gz = iz0; gz <= iz1; gz++) {
                const int row = gz * bw;
                for (int gx = ix0; gx <= ix1; gx++) {
                    const int k = row + gx;
                    const int s = bf[k], e = bnr[k];
                    if (s != e && nav_segment_bucket_hit_gen(bucket_boxes + s, bucket_boxes + e, boxes, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
                }
            }
        } else if (horiz) {
            for (int gz = iz0; gz <= iz1; gz++) {
                const int row = gz * bw;
                for (int gx = ix0; gx <= ix1; gx++) {
                    const int k = row + gx;
                    const int s = bf[k], e = bnr[k];
                    if (s != e && nav_segment_bucket_hit_horiz(bucket_boxes + s, bucket_boxes + e, boxes, ax, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
                }
            }
        } else {
            for (int gz = iz0; gz <= iz1; gz++) {
                const int row = gz * bw;
                for (int gx = ix0; gx <= ix1; gx++) {
                    const int k = row + gx;
                    const int s = bf[k], e = bnr[k];
                    if (s != e && nav_segment_bucket_hit_3d(bucket_boxes + s, bucket_boxes + e, boxes, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r)) return 0;
                }
            }
        }
        return 1;
    }

    // 2D Amanatides-Woo DDA across NAV_BUCKET cells for longer segments.
    const int gx = nav_bucket_clamp(ax, bx0, inv_bucket, bw);
    const int gz = nav_bucket_clamp(az, bz0, inv_bucket, bh);
    const int ex = nav_bucket_clamp(bx, bx0, inv_bucket, bw);
    const int ez = nav_bucket_clamp(bz, bz0, inv_bucket, bh);
    return nav_segment_dda_impl(bf, bnr, bucket_boxes, boxes, bw, bx0, bz0, ix0, ix1, iz0, iz1, gx, gz, ex, ez, horiz, ax, ay, az, minx, maxx, miny, maxy, minz, maxz, r);
}

// The segment a -> b (feet points) at waist height crosses no wall.
static int nav_segment_clear(const BotNav *nav, const vec3 a, const vec3 b, const float lift) {
    const float ay = a.y + lift, by = b.y + lift;
    NavSegRay r;
    nav_seg_ray_init(&r, b.x - a.x, by - ay, b.z - a.z);
    return nav_segment_clear_ray(nav, a.x, ay, a.z, b.x, by, b.z, &r);
}

// The segment at the body's width: the centre line and both shoulders (a player is a box
// 2 * NAV_RADIUS wide; a zero-width line between two nodes clips corners it cannot pass).
static int nav_body_clear(const BotNav *nav, const vec3 a, const vec3 b, const float lift) {
    const float dx = b.x - a.x, dz = b.z - a.z, len = nav_hypot2(dx, dz);
    const float ay = a.y + lift, by = b.y + lift;
    NavSegRay r;
    nav_seg_ray_init(&r, dx, by - ay, dz);
    if (!nav_segment_clear_ray(nav, a.x, ay, a.z, b.x, by, b.z, &r)) return 0;
    if (len < 1e-4f) return 1;
    const float ox = -dz / len * (NAV_RADIUS - 0.4f), oz = dx / len * (NAV_RADIUS - 0.4f);
    return nav_segment_clear_ray(nav, a.x + ox, ay, a.z + oz, b.x + ox, by, b.z + oz, &r) &&
           nav_segment_clear_ray(nav, a.x - ox, ay, a.z - oz, b.x - ox, by, b.z - oz, &r);
}

static vec3 nav_node_pos(const BotNav *nav, const int index) {
    const NavNode *n = &nav->nodes[index];
    return (vec3) {n->x, n->y, n->z};
}

void bot_nav_free(BotNav *nav) {
    if (!nav) return;
    free(nav->cell_first);
    free(nav->nodes);
    free(nav->node_xz);
    free(nav->climb_entries);
    free(nav->boxes);
    free(nav->hazards);
    free(nav->ladders);
    free(nav->bucket_first);
    free(nav->bucket_nonramp);
    free(nav->bucket_boxes);
    free(nav->comp_first);
    free(nav->comp_nodes);
    free(nav->state);
    free(nav->heap);
    free(nav->raw);
    free(nav->raw_kind);
    free(nav);
}

typedef struct {
    int32_t cell;
    float y;
} NavCandidate;

static int nav_candidate_cmp(const void *a, const void *b) {
    const NavCandidate *x = a, *y = b;
    if (x->cell != y->cell) return x->cell < y->cell ? -1 : 1;
    return x->y < y->y ? -1 : x->y > y->y ? 1 : 0;
}

// Jump pads and kill volumes: no node may stand inside one (expanded by the body radius).
static int nav_hazard(const Map *map, const float x, const float y, const float z) {
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (!o->active || !(o->jump_pad || o->kill || (o->ramp && o->ramp->boost))) continue;
        const float hx = o->scale.x * 0.5f + NAV_RADIUS, hz = o->scale.z * 0.5f + NAV_RADIUS;
        if (x < o->position.x - hx || x > o->position.x + hx || z < o->position.z - hz || z > o->position.z + hz) continue;
        // the feet over its top: the player is not inside it (movement_collides_padded: p.y <= top). Freight
        // has a death zone inside its floor slab, a unit under a spawn: 1.0 here took the spawn off the grid
        if (y + NAV_HEIGHT < o->position.y || y > o->position.y + o->scale.y + 0.5f) continue;
        return 1;
    }
    return 0;
}

static int nav_hazard_list(const BotNav *nav, const float x, const float y, const float z) {
    for (int i = 0; i < nav->hazard_count; i++) {
        const NavHazard *h = &nav->hazards[i];
        if (x < h->x0 || x > h->x1 || z < h->z0 || z > h->z1) continue;
        if (y < h->y0 || y > h->y1) continue;
        return 1;
    }
    return 0;
}

static const BotNav *nav_current_for(const Game *game) {
    if (!game || !game->bots || !game->bots->nav || !game->map) return NULL;
    const BotNav *nav = game->bots->nav;
    if (nav->key != game->map->raw_data || nav->key_objects != game->map->object_count) return NULL;
    return nav;
}

int bot_hazard_at(const Game *game, const vec3 p) {
    if (!game || !game->map) return 0;
    const BotNav *nav = nav_current_for(game);
    if (nav) return nav_hazard_list(nav, p.x, p.y, p.z);
    return nav_hazard(game->map, p.x, p.y, p.z);
}

// Spatial-index helpers used by bot_move.c, bots.c, and bot_path.c.
// Return -1 when no matching BotNav is built so callers can fall back to scanning map->objects.
int bot_nav_visit_boxes(const Game *game, const float lo[3], const float hi[3],
                        int (*cb)(int box_index, const float b_lo[3], const float b_hi[3], int ramp, int cyl, float cx, float cz, float rad, void *ctx),
                        void *ctx) {
    const BotNav *nav = nav_current_for(game);
    if (!nav || !cb) return -1;
    const int a = nav_bucket_index(nav, lo[0], lo[2]), b = nav_bucket_index(nav, hi[0], hi[2]);
    const int ax = a % nav->bw, az = a / nav->bw, bx = b % nav->bw, bz = b / nav->bw;
    for (int z = az; z <= bz; z++) {
        for (int x = ax; x <= bx; x++) {
            const int k = z * nav->bw + x;
            for (int i = nav->bucket_first[k]; i < nav->bucket_first[k + 1]; i++) {
                const NavBucketBox *bb = &nav->bucket_boxes[i];
                if (hi[0] < bb->x0 || lo[0] > bb->x1 || hi[1] < bb->y0 || lo[1] > bb->y1 || hi[2] < bb->z0 || lo[2] > bb->z1) continue;
                const int idx = bb->box_idx;
                const NavBox *box = &nav->boxes[idx];
                if (bb->cyl && !nav_cyl_rect(box, lo[0], hi[0], lo[2], hi[2])) continue;
                const float b_lo[3] = {bb->x0, bb->y0, bb->z0};
                const float b_hi[3] = {bb->x1, bb->y1, bb->z1};
                if (cb(idx, b_lo, b_hi, bb->ramp, bb->cyl, box->cx, box->cz, box->rad, ctx)) return 1;
            }
        }
    }
    return 0;
}

int bot_nav_segment_hit(const Game *game, const vec3 a, const vec3 d, const int ramps) {
    const BotNav *nav = nav_current_for(game);
    if (!nav) return -1;
    const float min_x = MIN(a.x, a.x + d.x), max_x = MAX(a.x, a.x + d.x);
    const float min_y = MIN(a.y, a.y + d.y), max_y = MAX(a.y, a.y + d.y);
    const float min_z = MIN(a.z, a.z + d.z), max_z = MAX(a.z, a.z + d.z);
    const float org[3] = {a.x, a.y, a.z};
    const int small[3] = {fabsf(d.x) < 1e-6f, fabsf(d.y) < 1e-6f, fabsf(d.z) < 1e-6f};
    const float inv_dir[3] = {small[0] ? 0.0f : 1.0f / d.x, small[1] ? 0.0f : 1.0f / d.y, small[2] ? 0.0f : 1.0f / d.z};
    const float qa = d.x * d.x + d.z * d.z;
    const float inv_2qa = qa >= 1e-8f ? 1.0f / (2.0f * qa) : 0.0f;
    const int ba = nav_bucket_index(nav, min_x, min_z), bb = nav_bucket_index(nav, max_x, max_z);
    const int ax = ba % nav->bw, az = ba / nav->bw, bx = bb % nav->bw, bz = bb / nav->bw;
    for (int z = az; z <= bz; z++) {
        for (int x = ax; x <= bx; x++) {
            const int k = z * nav->bw + x;
            const int i_end = ramps ? nav->bucket_first[k + 1] : nav->bucket_nonramp[k];
            for (int i = nav->bucket_first[k]; i < i_end; i++) {
                const NavBucketBox *bb = &nav->bucket_boxes[i];
                if (max_y < bb->y0 || min_y > bb->y1) continue;
                if ((max_x < bb->x0) | (min_x > bb->x1) | (max_z < bb->z0) | (min_z > bb->z1)) continue;
                const NavBox *box = bb->cyl ? &nav->boxes[bb->box_idx] : NULL;
                if (box && !nav_cyl_rect(box, min_x, max_x, min_z, max_z)) continue;
                float t0 = 0.0f, t1 = 1.0f;
                const float lo[3] = {bb->x0, bb->y0, bb->z0}, hi[3] = {bb->x1, bb->y1, bb->z1};
                int hit = 1;
                for (int c = 0; c < 3 && hit; c++) {
                    if (small[c]) {
                        if (org[c] < lo[c] || org[c] > hi[c]) hit = 0;
                        continue;
                    }
                    float n = (lo[c] - org[c]) * inv_dir[c], f = (hi[c] - org[c]) * inv_dir[c];
                    if (n > f) { const float t = n; n = f; f = t; }
                    if (n > t0) t0 = n;
                    if (f < t1) t1 = f;
                    if (t0 > t1) hit = 0;
                }
                if (hit && box) {
                    const float ox = a.x - box->cx, oz = a.z - box->cz;
                    const float qb = 2.0f * (ox * d.x + oz * d.z), qc = ox * ox + oz * oz - box->rad * box->rad;
                    const float disc = qb * qb - 4.0f * qa * qc;
                    if (qa < 1e-8f) hit = qc < 0.0f;
                    else if (disc <= 0.0f) hit = 0;
                    else {
                        const float sq = sqrtf(disc);
                        t0 = MAX(t0, (-qb - sq) * inv_2qa);
                        t1 = MIN(t1, (-qb + sq) * inv_2qa);
                        hit = t0 <= t1;
                    }
                }
                if (hit && t1 > 0.0f && t0 < 1.0f) return 1;
            }
        }
    }
    return 0;
}

int bot_nav_ladder_away(const Game *game, const vec3 p, const float height, float *yaw) {
    const BotNav *nav = nav_current_for(game);
    if (!nav) return -1;
    float best = 1e9f;
    for (int i = 0; i < nav->ladder_count; i++) {
        const NavLadder *l = &nav->ladders[i];
        if (p.y > l->y_hi || p.y + height < l->y) continue;
        const float dx = p.x - l->x, dz = p.z - l->z;
        if (fabsf(dx) > l->reach || fabsf(dz) > l->reach) continue;
        const float dist = nav_hypot2(dx, dz);
        if (dist >= best) continue;
        best = dist;
        if (dist > 0.05f) *yaw = (float) -atan2((double) dx, (double) (-dz));
        else {
            const float face = (float) M_PI * 0.5f * (float) l->direction;
            *yaw = (float) -atan2((double) cosf(face), (double) (-sinf(face)));
        }
    }
    return best < 1e9f;
}

static int nav_ground_at(const BotNav *nav, float x, float y, float z, float max_drop, float up, float half, float *top_out);
static int nav_sweep(const BotNav *nav, vec3 feet, vec3 dir, float reach, float max_drop, float *low_top, float *end_y);

// A walk from a to b over ground that changes height gradually (a ramp, fine stairs): every unit
// along the line has ground within a step of the last one (or a ramp lifts the body onto its
// surface) and the walk ends at b's height. Two nodes on a ramp are more than a step apart in
// height (14 over 26 units on Kanji), which is still a walk and not a jump.
static int nav_slope_walk(const BotNav *nav, const vec3 a, const vec3 b) {
    const float len = nav_hypot2(b.x - a.x, b.z - a.z);
    const int steps = (int) ceilf(len) + 1;
    float y = a.y;
    for (int i = 1; i <= steps; i++) {
        const float t = (float) i / (float) steps;
        const float x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t;
        float ground;
        const int floor = nav_ground_at(nav, x, y, z, NAV_STEP, NAV_STEP, 0.0f, &ground);
        if (floor) y = ground;
        if (nav_ramp_snap(nav, x, y, z, &ground)) y = ground; // walked up a ramp (or into its side)
        else if (!floor) return 0;
    }
    return fabsf(y - b.y) <= 1.0f;
}

// Connected pieces of the grid over walk, jump and climb links (drops are one-way: not merged):
// nodes get their piece index, and *largest is the biggest. 0 when out of memory.
static int nav_components(BotNav *nav, int *components_out, int *largest_out, int *largest_size_out) {
    for (int n = 0; n < nav->node_count; n++) nav->nodes[n].component = -1;
    int components = 0, largest = 0, largest_size = 0;
    int32_t *stack = malloc((size_t) nav->node_count * sizeof(int32_t));
    if (!stack) return 0;
    for (int s = 0; s < nav->node_count; s++) {
        if (nav->nodes[s].component >= 0) continue;
        int top = 0, size = 0;
        stack[top++] = s;
        nav->nodes[s].component = components;
        while (top) {
            const int n = stack[--top];
            size++;
            for (int d = 0; d < 8; d++) {
                const int m = nav->nodes[n].link[d];
                if (m < 0 || nav->nodes[n].kind[d] == 2 || nav->nodes[m].component >= 0) continue;
                nav->nodes[m].component = components;
                stack[top++] = m;
            }
            if (nav->nodes[n].climbs) {
                const int32_t *cl = nav->climb_entries[nav->nodes[n].climb_idx].dst;
                for (int c = 0; c < nav->nodes[n].climbs; c++) {
                    const int m = cl[c];
                    if (nav->nodes[m].component >= 0) continue;
                    nav->nodes[m].component = components;
                    stack[top++] = m;
                }
            }
        }
        if (size > largest_size) {
            largest_size = size;
            largest = components;
        }
        components++;
    }
    free(stack);
    *components_out = components;
    *largest_out = largest;
    *largest_size_out = largest_size;

    return 1;
}

static BotNav *nav_build(const Map *map, const float border_h) {
    BotNav *nav = calloc(1, sizeof(BotNav));
    if (!nav) return NULL;
    nav->key = map->raw_data;
    nav->key_objects = map->object_count;

    // solid boxes, plus pre-filtered static hazard and ladder lists
    nav->boxes = calloc(map->object_count ? map->object_count : 1, sizeof(NavBox));
    if (!nav->boxes) goto fail;
    int hazard_cap = 0, ladder_cap = 0;
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (!o->active) continue;
        if (o->jump_pad || o->kill || (o->ramp && o->ramp->boost)) hazard_cap++;
        if (o->ladder || o->rope_ladder) ladder_cap++;
    }
    if (hazard_cap > 0) {
        nav->hazards = malloc((size_t) hazard_cap * sizeof(NavHazard));
        if (!nav->hazards) goto fail;
    }
    if (ladder_cap > 0) {
        nav->ladders = malloc((size_t) ladder_cap * sizeof(NavLadder));
        if (!nav->ladders) goto fail;
    }
    float bx0 = 1e9f, bx1 = -1e9f, bz0 = 1e9f, bz1 = -1e9f;
    for (size_t i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (o->active && (o->jump_pad || o->kill || (o->ramp && o->ramp->boost)) && nav->hazards) {
            const float hx = o->scale.x * 0.5f + NAV_RADIUS, hz = o->scale.z * 0.5f + NAV_RADIUS;
            nav->hazards[nav->hazard_count++] = (NavHazard) {
                .x0 = o->position.x - hx,
                .x1 = o->position.x + hx,
                .y0 = o->position.y - NAV_HEIGHT,
                .y1 = o->position.y + o->scale.y + 0.5f,
                .z0 = o->position.z - hz,
                .z1 = o->position.z + hz,
            };
        }
        if (o->active && (o->ladder || o->rope_ladder) && nav->ladders) {
            nav->ladders[nav->ladder_count++] = (NavLadder) {
                .x = o->position.x,
                .y = o->position.y,
                .z = o->position.z,
                .y_hi = o->position.y + o->scale.y + 0.5f,
                .reach = MAX(o->scale.x, o->scale.z) * 0.5f + 6.0f,
                .direction = (uint8_t) o->direction,
            };
        }
        const vec3 size = object_box_size(o);
        if (!nav_box_solid(o) || size.x <= 0.0f || size.z <= 0.0f) continue;
        NavBox *b = &nav->boxes[nav->box_count++];
        b->x0 = o->position.x - size.x * 0.5f;
        b->x1 = o->position.x + size.x * 0.5f;
        b->z0 = o->position.z - size.z * 0.5f;
        b->z1 = o->position.z + size.z * 0.5f;
        b->y0 = o->position.y;
        b->y1 = o->position.y + (size.y > 0.01f ? size.y : 0.01f);
        if (o->collision_type == COLLISION_TYPE_CYLINDER && !o->ramp) {
            b->cyl = 1;
            b->cx = o->position.x;
            b->cz = o->position.z;
            b->rad = MIN(size.x, size.z) * 0.5f;
        }
        // a border box collides borderH above its top (movement_border: an invisible wall, lagoon's
        // cliff edges; whoever lands up there stands at top + borderH): a wall to the grid. The bots
        // walked into lagoon's south edge again and again toward a "floor" past it
        if (o->is_border && border_h > 0.0f && !o->ramp && !b->cyl) {
            b->border = 1;
            b->y1 += border_h;
        }
        if (o->ramp) {
            b->ramp = 1;
            b->rsx = o->ramp->start.x;
            b->rsz = o->ramp->start.y;
            b->rex = o->ramp->end.x;
            b->rez = o->ramp->end.y;
        }
        if (b->x1 - b->x0 > 6000.0f || b->z1 - b->z0 > 6000.0f) continue; // skybox-sized: no bounds
        bx0 = MIN(bx0, b->x0);
        bx1 = MAX(bx1, b->x1);
        bz0 = MIN(bz0, b->z0);
        bz1 = MAX(bz1, b->z1);
    }
    if (!nav->box_count || bx1 <= bx0 || bz1 <= bz0) goto fail;

    const float inv_cell = 1.0f / NAV_CELL;
    const float inv_bucket = 1.0f / NAV_BUCKET;
    // spatial hash
    nav->bx0 = bx0 - NAV_BUCKET;
    nav->bz0 = bz0 - NAV_BUCKET;
    nav->bw = (int) ceilf((bx1 - bx0) * inv_bucket) + 3;
    nav->bh = (int) ceilf((bz1 - bz0) * inv_bucket) + 3;
    nav->bucket_first = calloc((size_t) nav->bw * nav->bh + 1, sizeof(int32_t));
    nav->bucket_nonramp = calloc((size_t) nav->bw * nav->bh, sizeof(int32_t));
    if (!nav->bucket_first || !nav->bucket_nonramp) goto fail;
    size_t items = 0;
    for (int pass = 0; pass < 2; pass++) {
        int32_t *fill = NULL;
        if (pass == 1) {
            for (int k = 0; k < nav->bw * nav->bh; k++) nav->bucket_first[k + 1] += nav->bucket_first[k];
            items = (size_t) nav->bucket_first[nav->bw * nav->bh];
            nav->bucket_boxes = calloc(items ? items : 1, sizeof(NavBucketBox));
            fill = calloc((size_t) nav->bw * nav->bh, sizeof(int32_t));
            if (!nav->bucket_boxes || !fill) {
                free(fill);
                goto fail;
            }
        }
        for (int i = 0; i < nav->box_count; i++) {
            const NavBox *b = &nav->boxes[i];
            const int a = nav_bucket_index(nav, b->x0, b->z0), c = nav_bucket_index(nav, b->x1, b->z1);
            for (int z = a / nav->bw; z <= c / nav->bw; z++) {
                for (int x = a % nav->bw; x <= c % nav->bw; x++) {
                    const int k = z * nav->bw + x;
                    if (pass == 0) nav->bucket_first[k + 1]++;
                    else {
                        nav->bucket_boxes[nav->bucket_first[k] + fill[k]++] = (NavBucketBox) {
                            .x0 = b->x0,
                            .x1 = b->x1,
                            .y0 = b->y0,
                            .y1 = b->y1,
                            .z0 = b->z0,
                            .z1 = b->z1,
                            .box_idx = i,
                            .ramp = b->ramp,
                            .cyl = b->cyl,
                        };
                    }
                }
            }
        }
        free(fill);
    }
    // Partition each bucket so non-ramp boxes occupy [bucket_first[k], bucket_nonramp[k]).
    for (int k = 0; k < nav->bw * nav->bh; k++) {
        int s = nav->bucket_first[k], e = nav->bucket_first[k + 1];
        int w = s;
        for (int i = s; i < e; i++) {
            if (!nav->bucket_boxes[i].ramp) {
                if (i != w) {
                    const NavBucketBox tmp = nav->bucket_boxes[w];
                    nav->bucket_boxes[w] = nav->bucket_boxes[i];
                    nav->bucket_boxes[i] = tmp;
                }
                w++;
            }
        }
        nav->bucket_nonramp[k] = w;
    }

    // grid
    nav->x0 = bx0;
    nav->z0 = bz0;
    nav->w = (int) ceilf((bx1 - bx0) * inv_cell);
    nav->h = (int) ceilf((bz1 - bz0) * inv_cell);
    if (nav->w <= 0 || nav->h <= 0 || (long) nav->w * nav->h > NAV_MAX_CELLS) goto fail;

    // support candidates: every solid top over a cell centre
    size_t cap = 4096, count = 0;
    NavCandidate *cands = malloc(cap * sizeof(NavCandidate));
    if (!cands) goto fail;
    for (int i = 0; i < nav->box_count; i++) {
        const NavBox *b = &nav->boxes[i];
        if (b->border) continue; // nobody walks on top of a border
        const int cx0 = MAX(0, (int) ceilf((b->x0 - nav->x0) * inv_cell - 0.5f)), cx1 = MIN(nav->w - 1, (int) floorf((b->x1 - nav->x0) * inv_cell - 0.5f));
        const int cz0 = MAX(0, (int) ceilf((b->z0 - nav->z0) * inv_cell - 0.5f)), cz1 = MIN(nav->h - 1, (int) floorf((b->z1 - nav->z0) * inv_cell - 0.5f));
        for (int cz = cz0; cz <= cz1; cz++) {
            for (int cx = cx0; cx <= cx1; cx++) {
                if (count == cap) {
                    NavCandidate *grown = realloc(cands, cap * 2 * sizeof(NavCandidate));
                    if (!grown) {
                        free(cands);
                        goto fail;
                    }
                    cands = grown;
                    cap *= 2;
                }
                const float x = nav->x0 + ((float) cx + 0.5f) * NAV_CELL, z = nav->z0 + ((float) cz + 0.5f) * NAV_CELL;
                cands[count++] = (NavCandidate) {cz * nav->w + cx, nav_box_top(b, x, z)};
            }
        }
    }
    qsort(cands, count, sizeof(NavCandidate), nav_candidate_cmp);

    nav->cell_first = calloc((size_t) nav->w * nav->h + 1, sizeof(int32_t));
    nav->nodes = calloc(count ? count : 1, sizeof(NavNode));
    if (!nav->cell_first || !nav->nodes) {
        free(cands);
        goto fail;
    }
    size_t c = 0;
    for (int cell = 0; cell < nav->w * nav->h; cell++) {
        nav->cell_first[cell] = nav->node_count;
        const float x = nav->x0 + ((float) (cell % nav->w) + 0.5f) * NAV_CELL, z = nav->z0 + ((float) (cell / nav->w) + 0.5f) * NAV_CELL;
        float last = -1e9f;
        int layers = 0;
        for (; c < count && cands[c].cell == cell; c++) {
            const float y = cands[c].y;
            if (y - last < 1.0f || layers >= NAV_LAYERS || y < map->death_y + 2.0f) continue;
            // the cell centre, else a point a little off it (a walkway narrower than a cell, a
            // floor whose edge runs through the centre): the node keeps the point it stands on
            static const float k_sub[5][2] = {{0.0f, 0.0f}, {NAV_SUB_OFFSET, 0.0f}, {-NAV_SUB_OFFSET, 0.0f}, {0.0f, NAV_SUB_OFFSET}, {0.0f, -NAV_SUB_OFFSET}};
            float nx = x, nz = z;
            int ok = 0;
            for (int k = 0; k < 5 && !ok; k++) {
                nx = x + k_sub[k][0];
                nz = z + k_sub[k][1];
                ok = nav_clear(nav, nx, y, nz) && !nav_hazard_list(nav, nx, y, nz) && nav_supported(nav, nx, y, nz);
            }
            if (!ok) continue;
            NavNode *node = &nav->nodes[nav->node_count++];
            node->x = nx;
            node->y = y;
            node->z = nz;
            node->component = -1;
            for (int d = 0; d < 8; d++) node->link[d] = -1;
            node->climbs = 0;
            node->climb_idx = 0;
            last = y;
            layers++;
        }
    }
    nav->cell_first[nav->w * nav->h] = nav->node_count;
    free(cands);
    if (!nav->node_count) goto fail;
    // Shrink nodes from raw candidate count down to the actual surviving node_count.
    NavNode *shrunk = realloc(nav->nodes, (size_t) nav->node_count * sizeof(NavNode));
    if (shrunk) nav->nodes = shrunk;
    nav->node_xz = malloc((size_t) nav->node_count * sizeof(NavNodeXZ));
    if (!nav->node_xz) goto fail;
    for (int i = 0; i < nav->node_count; i++) {
        nav->node_xz[i].x = nav->nodes[i].x;
        nav->node_xz[i].z = nav->nodes[i].z;
    }

    // links
    for (int cell = 0; cell < nav->w * nav->h; cell++) {
        const int cx = cell % nav->w, cz = cell / nav->w;
        for (int a = nav->cell_first[cell]; a < nav->cell_first[cell + 1]; a++) {
            NavNode *na = &nav->nodes[a];
            const vec3 pa = {na->x, na->y, na->z};
            for (int d = 0; d < 8; d++) {
                const int nx = cx + k_dx[d], nz = cz + k_dz[d];
                if (nx < 0 || nz < 0 || nx >= nav->w || nz >= nav->h) continue;
                if (d >= 4) { // diagonals: both orthogonal neighbours walkable at about this height (no corner cutting)
                    int ok = 0;
                    for (int s = 0; s < 2; s++) {
                        const int oc = s ? cz * nav->w + nx : nz * nav->w + cx;
                        for (int o = nav->cell_first[oc]; o < nav->cell_first[oc + 1]; o++) ok += fabsf(nav->nodes[o].y - na->y) <= NAV_STEP;
                    }
                    if (ok < 2) continue;
                }
                const int ncell = nz * nav->w + nx;
                int best = -1, kind = 3;
                float best_dy = 0.0f;
                for (int b = nav->cell_first[ncell]; b < nav->cell_first[ncell + 1]; b++) {
                    const float dy = nav->nodes[b].y - na->y;
                    const float abs_dy = fabsf(dy);
                    int k;
                    if (abs_dy <= NAV_STEP) k = 0;
                    else if ((abs_dy <= NAV_JUMP || (dy > 0.0f && dy <= NAV_RAMP_SNAP)) &&
                             (kind > 0 || abs_dy < fabsf(best_dy)) &&
                             nav_slope_walk(nav, pa, (vec3) {nav->nodes[b].x, nav->nodes[b].y, nav->nodes[b].z})) k = 0; // up or down a slope, onto a ramp
                    else if (dy > 0.0f && dy <= NAV_JUMP) k = 1;
                    else if (dy < 0.0f && dy >= -NAV_DROP) k = 2;
                    else continue;
                    // walk beats jump beats drop; among drops the shallowest
                    if (k < kind || (k == kind && abs_dy < fabsf(best_dy))) {
                        const vec3 pb = {nav->nodes[b].x, nav->nodes[b].y, nav->nodes[b].z};
                        const float lift = k == 1 ? dy + NAV_STEP + 0.5f : NAV_STEP + 0.5f; // a jump clears the ledge
                        if (k == 2) {
                            // a drop: walk to the edge at this level (no parapet at the knee or the head), then
                            // fall straight onto the lower node (not through the floor we stand on)
                            const vec3 edge = {pb.x, pa.y, pb.z};
                            if (!nav_body_clear(nav, pa, edge, NAV_STEP + 0.5f) || !nav_body_clear(nav, pa, edge, NAV_HEIGHT - 2.0f)) continue;
                            if (!nav_segment_clear(nav, edge, pb, 1.0f)) continue;
                        } else {
                            if (!nav_body_clear(nav, pa, pb, lift)) continue;
                            if (!nav_body_clear(nav, pa, pb, k == 1 ? dy + NAV_HEIGHT - 2.0f : NAV_HEIGHT - 2.0f)) continue; // head height too
                            if (k == 0) {
                                // the walk as a body walks it (the follower's own sweep): a step up past the
                                // climb height or a wall top the line from knee to knee skims over is no
                                // walk; a low obstacle in the way makes it a hop
                                const float len = nav_hypot2(pb.x - pa.x, pb.z - pa.z);
                                float low_top = 0.0f, end_y = pa.y;
                                const int sw = len > 0.01f ? nav_sweep(nav, pa, (vec3) {(pb.x - pa.x) / len, 0.0f, (pb.z - pa.z) / len}, len, NAV_STEP + 0.5f, &low_top, &end_y) : 0;
                                if (sw >= 2 || fabsf(end_y - pb.y) > NAV_STEP) continue;
                                if (sw == 1) {
                                    if (dy < -NAV_STEP || kind < 1 || (kind == 1 && fabsf(dy) >= fabsf(best_dy))) continue;
                                    best = b;
                                    kind = 1; // hop the obstacle on the way
                                    best_dy = dy;
                                    continue;
                                }
                            }
                        }
                        best = b;
                        kind = k;
                        best_dy = dy;
                    }
                }
                if (best >= 0) {
                    na->link[d] = best;
                    na->kind[d] = (uint8_t) kind;
                }
            }
        }
    }

    // void edges: an orthogonal neighbour cell with no surface at or below this one
    for (int cell = 0; cell < nav->w * nav->h; cell++) {
        const int cx = cell % nav->w, cz = cell / nav->w;
        for (int a = nav->cell_first[cell]; a < nav->cell_first[cell + 1]; a++) {
            for (int d = 0; d < 4 && !nav->nodes[a].void_edge; d++) {
                const int nx = cx + k_dx[d], nz = cz + k_dz[d];
                int below = 0;
                if (nx >= 0 && nz >= 0 && nx < nav->w && nz < nav->h) {
                    const int ncell = nz * nav->w + nx;
                    for (int b = nav->cell_first[ncell]; b < nav->cell_first[ncell + 1] && !below; b++) below = nav->nodes[b].y <= nav->nodes[a].y + NAV_STEP;
                }
                if (!below) nav->nodes[a].void_edge = 1;
            }
        }
    }

    // components over walk / jump / climb links both ways (drops are one-way: not merged)
    int components = 0, largest = 0, largest_size = 0;
    if (!nav_components(nav, &components, &largest, &largest_size)) goto fail;
    // ladder climbs join only what the grid could not reach otherwise: a ledge or roof with no walk,
    // jump or drop route in (bazaar's roof spawns). A climb between two areas already joined would be a
    // shortcut up a ladder a bot can walk past, and bots did get stuck on those (oasis)
    int climbed = 0;
    for (int i = 0; i < map->object_count; i++) {
        const Object *o = map->objects[i];
        if (!o->active || !o->ladder || o->direction > 3) continue;
        // the front faces (cos d, 0, sin d) (map.c: the ladder body sits ladder_scale out along it)
        const float fx = cosf(o->direction * (float) M_PI * 0.5f), fz = sinf(o->direction * (float) M_PI * 0.5f);
        const float half = fabsf(fx) * o->scale.x * 0.5f + fabsf(fz) * o->scale.z * 0.5f;
        const float sx = o->position.x + fx * (half + NAV_RADIUS + 0.5f), sz = o->position.z + fz * (half + NAV_RADIUS + 0.5f);
        const float base_y = o->position.y, top_y = o->position.y + o->scale.y;
        int base = -1, top = -1;
        float best_base = NAV_CLIMB_BASE, best_top = NAV_CLIMB_TOP;
        for (int n = 0; n < nav->node_count; n++) {
            const NavNode *nd = &nav->nodes[n];
            const float hb = nav_hypot2(nd->x - sx, nd->z - sz);
            if (hb < best_base && fabsf(nd->y - base_y) <= NAV_STEP + 1.5f) { best_base = hb; base = n; }
            const float ht = nav_hypot2(nd->x - o->position.x, nd->z - o->position.z);
            if (ht < best_top && nd->y >= top_y - NAV_JUMP && nd->y <= top_y + 1.5f) { best_top = ht; top = n; }
        }
        if (base < 0 || top < 0 || base == top || nav->nodes[base].component == nav->nodes[top].component) continue;
        NavNode *nb = &nav->nodes[base], *nt = &nav->nodes[top];
        if (nb->climbs >= NAV_CLIMB_MAX || nt->climbs >= NAV_CLIMB_MAX) continue;
        if (!nb->climbs) {
            if (nav->climb_count >= nav->climb_cap) {
                if (nav->climb_count >= 65535) continue;
                const int next_cap = nav->climb_cap ? nav->climb_cap * 2 : 16;
                NavClimbEntry *grown = realloc(nav->climb_entries, (size_t) next_cap * sizeof(NavClimbEntry));
                if (!grown) goto fail;
                nav->climb_entries = grown;
                nav->climb_cap = next_cap;
            }
            nb->climb_idx = (uint16_t) nav->climb_count++;
            for (int d = 0; d < NAV_CLIMB_MAX; d++) nav->climb_entries[nb->climb_idx].dst[d] = -1;
        }
        if (!nt->climbs) {
            if (nav->climb_count >= nav->climb_cap) {
                if (nav->climb_count >= 65535) continue;
                const int next_cap = nav->climb_cap ? nav->climb_cap * 2 : 16;
                NavClimbEntry *grown = realloc(nav->climb_entries, (size_t) next_cap * sizeof(NavClimbEntry));
                if (!grown) goto fail;
                nav->climb_entries = grown;
                nav->climb_cap = next_cap;
            }
            nt->climb_idx = (uint16_t) nav->climb_count++;
            for (int d = 0; d < NAV_CLIMB_MAX; d++) nav->climb_entries[nt->climb_idx].dst[d] = -1;
        }
        nav->climb_entries[nb->climb_idx].dst[nb->climbs++] = top;
        nav->climb_entries[nt->climb_idx].dst[nt->climbs++] = base;
        climbed++;
    }
    if (climbed && !nav_components(nav, &components, &largest, &largest_size)) goto fail;
    // Pack destination void_edge (bit 2) and trap-drop flag (bit 3) into nd->kind[d] so
    // bot_nav_find_path skips loading nodes[m] on rejected already-open edges.
    for (int n = 0; n < nav->node_count; n++) {
        NavNode *nd = &nav->nodes[n];
        const int n_comp = nd->component;
        for (int d = 0; d < 8; d++) {
            const int m = nd->link[d];
            if (m < 0) continue;
            const uint8_t k = nd->kind[d] & 3u;
            uint8_t pk = k;
            if (nav->nodes[m].void_edge) pk |= 4u;
            if (k == 2 && nav->nodes[m].component != n_comp) pk |= 8u;
            nd->kind[d] = pk;
        }
    }
    nav->largest_component = largest;
    nav->comp_count = components;
    if (components > 0) {
        nav->comp_first = calloc((size_t) components + 1, sizeof(int32_t));
        if (!nav->comp_first) goto fail;
        for (int n = 0; n < nav->node_count; n++) {
            const int comp = nav->nodes[n].component;
            if (!nav->nodes[n].void_edge && comp >= 0 && comp < components) nav->comp_first[comp + 1]++;
        }
        for (int ci = 0; ci < components; ci++) nav->comp_first[ci + 1] += nav->comp_first[ci];
        const int total_safe = nav->comp_first[components];
        nav->comp_nodes = malloc((size_t) (total_safe > 0 ? total_safe : 1) * sizeof(int32_t));
        int32_t *fill = calloc((size_t) components, sizeof(int32_t));
        if (!nav->comp_nodes || !fill) {
            free(fill);
            goto fail;
        }
        for (int n = 0; n < nav->node_count; n++) {
            const int comp = nav->nodes[n].component;
            if (!nav->nodes[n].void_edge && comp >= 0 && comp < components) {
                nav->comp_nodes[nav->comp_first[comp] + fill[comp]++] = n;
            }
        }
        free(fill);
    }

    const size_t n_alloc = nav->node_count > 0 ? (size_t) nav->node_count : 1u;
    nav->state = calloc(n_alloc, sizeof(NavAStarState));
    nav->heap_cap = nav->node_count < 1024 ? (nav->node_count > 0 ? nav->node_count : 16) : 1024;
    nav->heap = malloc((size_t) nav->heap_cap * sizeof(uint64_t));
    nav->raw_cap = 4096;
    nav->raw = malloc((size_t) nav->raw_cap * sizeof(vec3));
    nav->raw_kind = malloc((size_t) nav->raw_cap * sizeof(uint8_t));
    if (!nav->state || !nav->heap || !nav->raw || !nav->raw_kind) goto fail;
    return nav;

fail:
    bot_nav_free(nav);
    return NULL;
}

BotNav *bot_nav_for(Game *game) {
    GameBots *bots = game_bots(game);
    if (!bots || !game->map) return NULL;
    BotNav *nav = bots->nav;
    const int stale = bots->nav_dirty && (game->now - bots->nav_built_at >= BOT_NAV_REBUILD_SECONDS || game->now < bots->nav_built_at);
    if (nav && nav->key == game->map->raw_data && nav->key_objects == game->map->object_count && !stale) return nav;
    bot_nav_free(nav);
    bots->nav = NULL;
    bots->nav_dirty = 0;
    bots->nav_built_at = game->now;
    if (bots->nav_failed_key == game->map->raw_data && !stale) return NULL;
    bots->nav_failed_key = NULL;
    bots->nav = nav_build(game->map, game->config.disable_borders ? 0.0f : game_constants.border_height);
    if (!bots->nav) bots->nav_failed_key = game->map->raw_data;
    return bots->nav;
}

void bot_nav_invalidate(Game *game) {
    GameBots *bots = game ? game->bots : NULL;
    if (bots) bots->nav_dirty = 1;
}

int bot_nav_node_count(const BotNav *nav) { return nav ? nav->node_count : 0; }

// A straight walk from a to b at one height: the body line is clear and every 2 units has
// ground within a step (a gap, a parapet or a wall between them fails).
static int nav_walk_line(const BotNav *nav, const vec3 a, const vec3 b) {
    if (!nav_body_clear(nav, a, b, NAV_STEP + 0.5f) || !nav_body_clear(nav, a, b, NAV_HEIGHT - 2.0f)) return 0;
    const float len = nav_hypot2(b.x - a.x, b.z - a.z);
    const int steps = (int) (len / 2.0f) + 1;
    for (int i = 1; i < steps; i++) {
        const float t = (float) i / (float) steps;
        if (!nav_supported_point(nav, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t)) return 0;
    }
    return 1;
}

// The node a player at `p` stands on, else the nearest one it can get to: on this floor
// (within a step) nearby first, else one a short drop below (an unsampled lip, mid-air), else
// one a jump above (a low obstacle the grid skipped); never a floor far overhead or far below
// (a route from a roof node for a bot in the street walked it into the wall under the roof).
static int nav_nearest(const BotNav *nav, const vec3 p, const int search) {
    const float inv_cell = 1.0f / NAV_CELL;
    const int cx = (int) floorf((p.x - nav->x0) * inv_cell), cz = (int) floorf((p.z - nav->z0) * inv_cell);
    int best = -1;
    float best_score = 1e9f;
    for (int r = 0; r <= search; r++) {
        if (best >= 0 && best_score < (float) r * NAV_CELL) break; // nothing farther out can beat it
        for (int dz = -r; dz <= r; dz++) {
            for (int dx = -r; dx <= r; dx++) {
                if (MAX(abs(dx), abs(dz)) != r) continue;
                const int x = cx + dx, z = cz + dz;
                if (x < 0 || z < 0 || x >= nav->w || z >= nav->h) continue;
                const int cell = z * nav->w + x;
                for (int n = nav->cell_first[cell]; n < nav->cell_first[cell + 1]; n++) {
                    const NavNode *node = &nav->nodes[n];
                    const float dy = p.y - node->y; // > 0: the node is below the feet
                    const float planar = nav_hypot2(p.x - node->x, p.z - node->z);
                    float score = planar;
                    if (fabsf(dy) <= NAV_STEP + 0.5f) score += 0.0f;
                    else if (dy > 0.0f && dy <= NAV_JUMP + NAV_STEP) score += dy * 2.0f; // a lip the grid skipped
                    else if (dy > 0.0f && dy <= NAV_DROP) score += 30.0f + dy;             // mid-air / on a ledge: the floor below
                    else if (dy < 0.0f && -dy <= NAV_JUMP) score += 40.0f - dy * 4.0f;     // a low obstacle above
                    else continue;
                    if (score >= best_score) continue;
                    // a node on this floor some way off must be walkable to (not across a gap or a wall:
                    // standing on a barrel beside a wall top, the floor below is the way, not the wall)
                    if (fabsf(dy) <= NAV_STEP + 0.5f && planar > NAV_CELL * 0.5f) {
                        const vec3 a = {p.x, node->y, p.z}, b = {node->x, node->y, node->z};
                        if (!nav_walk_line(nav, a, b)) continue;
                    }
                    best_score = score;
                    best = n;
                }
            }
        }
    }
    return best;
}

// The node nearest `p` in any layer, nothing in between checked: the fallback when nav_nearest
// finds none (a goal inside a solid: the bottom centre of oasis_v3's hill is inside the platform
// it stands on, and no bot could route to the hill; a point under or above every floor). Planar
// distance plus twice the height difference.
static int nav_nearest_any(const BotNav *nav, const vec3 p, const int search) {
    const float inv_cell = 1.0f / NAV_CELL;
    const int cx = (int) floorf((p.x - nav->x0) * inv_cell), cz = (int) floorf((p.z - nav->z0) * inv_cell);
    int best = -1;
    float best_score = 1e9f;
    for (int dz = -search; dz <= search; dz++) {
        for (int dx = -search; dx <= search; dx++) {
            const int x = cx + dx, z = cz + dz;
            if (x < 0 || z < 0 || x >= nav->w || z >= nav->h) continue;
            const int cell = z * nav->w + x;
            for (int n = nav->cell_first[cell]; n < nav->cell_first[cell + 1]; n++) {
                const NavNode *node = &nav->nodes[n];
                const float score = nav_hypot2(p.x - node->x, p.z - node->z) + fabsf(p.y - node->y) * 2.0f;
                if (score < best_score) {
                    best_score = score;
                    best = n;
                }
            }
        }
    }
    return best;
}

static __attribute__((noinline)) int heap_grow(BotNav *nav, const int size) {
    const int next_cap = nav->heap_cap ? nav->heap_cap * 2 : 1024;
    if (next_cap <= nav->heap_cap) return 0;
    uint64_t *h = realloc(nav->heap, (size_t) next_cap * sizeof(uint64_t));
    if (!h) return 0;
    (void) size;
    nav->heap = h;
    nav->heap_cap = next_cap;
    return 1;
}

static inline int heap_push_fast(BotNav *nav, uint64_t **heap_p, int *cap_p, int *size, const int node, const float f) {
    if (__builtin_expect(*size >= *cap_p, 0)) {
        if (!heap_grow(nav, *size)) return 0;
        *heap_p = nav->heap;
        *cap_p = nav->heap_cap;
    }
    uint64_t *heap = *heap_p;
    const uint32_t fb = nav_f32_bits(f);
    const uint64_t packed = (uint64_t) fb | ((uint64_t) (uint32_t) node << 32);
    int i = (*size)++;
    while (i > 0) {
        const int parent = (i - 1) >> 1;
        const uint64_t pe = heap[parent];
        if (nav_heap_fbits(pe) <= fb) break;
        heap[i] = pe;
        i = parent;
    }
    heap[i] = packed;
    return 1;
}

// Walkable straight from a to b at about one height: every sample over a node within a step.
static int nav_ground_line(const BotNav *nav, const vec3 a, const vec3 b) {
    const float len = nav_hypot2(b.x - a.x, b.z - a.z);
    const int steps = (int) (len * (1.0f / (NAV_CELL * 0.5f))) + 1;
    const float inv_steps = 1.0f / (float) steps;
    const float inv_cell = 1.0f / NAV_CELL;
    const float x0 = nav->x0, z0 = nav->z0;
    const int w = nav->w, h = nav->h;
    const int32_t *cell_first = nav->cell_first;
    const NavNode *nodes = nav->nodes;
    const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    for (int i = 1; i < steps; i++) {
        const float t = (float) i * inv_steps;
        const float px = a.x + dx * t, py = a.y + dy * t, pz = a.z + dz * t;
        const int cx = (int) floorf((px - x0) * inv_cell), cz = (int) floorf((pz - z0) * inv_cell);
        if (cx < 0 || cz < 0 || cx >= w || cz >= h) return 0;
        int ok = 0;
        const int cell = cz * w + cx;
        const int end = cell_first[cell + 1];
        for (int n = cell_first[cell]; n < end; n++) {
            if (fabsf(nodes[n].y - py) <= 1.5f) {
                ok = 1;
                break;
            }
        }
        if (!ok) return 0;
    }
    return nav_body_clear(nav, a, b, NAV_STEP + 0.5f) && nav_body_clear(nav, a, b, NAV_HEIGHT * 0.5f) && nav_body_clear(nav, a, b, NAV_HEIGHT - 2.0f);
}

int bot_nav_find_path(Game *game, const vec3 from, const vec3 to, BotPath *out) {
    out->count = 0;
    out->reached = 0;
    BotNav *nav = bot_nav_for(game);
    if (!nav) return 0;
    const float now_ms = game->now * 1000.0f;
    int start = nav_nearest(nav, from, 5), goal = nav_nearest(nav, to, 4);
    if (start < 0) start = nav_nearest_any(nav, from, 3);
    if (goal < 0) goal = nav_nearest_any(nav, to, 6); // the closest the grid gets to it
    if (start < 0 || goal < 0) return 0;

    const NavNode *nodes = nav->nodes;
    const NavNodeXZ *node_xz = nav->node_xz;
    const float gx = node_xz[goal].x, gy = nodes[goal].y, gz = node_xz[goal].z;

    if (nav->generation >= 0xfffffffdU || nav->generation == 0) {
        if (nav->generation != 0) memset(nav->state, 0, (size_t) nav->node_count * sizeof(NavAStarState));
        nav->generation = 1;
    } else {
        nav->generation += 2;
    }
    const uint32_t open_gen = nav->generation;
    const uint32_t closed_gen = open_gen + 1;
    const int has_penalty = nav->max_penalty_until > now_ms;
    const int max_heap = nav->node_count > 1 ? nav->node_count * 8 - 8 : 16;

    NavAStarState *state = nav->state;
    uint64_t *heap = nav->heap;
    int heap_cap = nav->heap_cap;
    const NavClimbEntry *climb_entries = nav->climb_entries;

    int size = 0, expanded = 0;
    int closest = start;
    float closest_h = 1e9f;
    state[start] = (NavAStarState) {.gen = open_gen, .g = 0.0f, .parent = -1, .pkind = 0};
    if (!heap_push_fast(nav, &heap, &heap_cap, &size, start, 0.0f)) return 0;

    static const float k_step[8] = {
        NAV_CELL, NAV_CELL, NAV_CELL, NAV_CELL,
        NAV_CELL * 1.41421356f, NAV_CELL * 1.41421356f, NAV_CELL * 1.41421356f, NAV_CELL * 1.41421356f,
    };
    static const float k_kind_cost[4] = {0.0f, NAV_JUMP_COST, NAV_DROP_COST, 0.0f};
    static const float k_void_cost[2] = {0.0f, NAV_VOID_COST};

    int found = 0;
    while (size && expanded < 60000) {
        const int n = nav_heap_node(heap[0]);
        const int last = --size;
        if (last > 0) {
            const uint64_t moved = heap[last];
            const uint32_t mf = nav_heap_fbits(moved);
            int i = 0;
            for (;;) {
                int child = i * 2 + 1;
                if (child >= last) break;
                uint64_t ce = heap[child];
                uint32_t cf = nav_heap_fbits(ce);
                if (child + 1 < last) {
                    const uint64_t ce2 = heap[child + 1];
                    const uint32_t cf2 = nav_heap_fbits(ce2);
                    const int use_r = cf2 < cf;
                    ce = use_r ? ce2 : ce;
                    cf = use_r ? cf2 : cf;
                    child += use_r;
                }
                if (cf >= mf) break;
                heap[i] = ce;
                i = child;
            }
            heap[i] = moved;
        }
        if (size > 0) {
            const int peek = nav_heap_node(heap[0]);
            __builtin_prefetch(&state[peek], 0, 3);
            __builtin_prefetch(&nodes[peek], 0, 3);
        }
        if (state[n].gen == closed_gen) continue;
        state[n].gen = closed_gen;
        expanded++;
        if (n == goal) {
            found = 1;
            break;
        }
        const NavNode *nd = &nodes[n];
        const float dx_g = gx - nd->x, dz_g = gz - nd->z;
        const float abs_dy_g = fabsf(gy - nd->y);
        if (abs_dy_g < closest_h) {
            const float rem = closest_h - abs_dy_g;
            const float dsq_g = dx_g * dx_g + dz_g * dz_g;
            if (dsq_g <= rem * rem * 1.00001f) {
                const float h = sqrtf(dsq_g) + abs_dy_g;
                if (h < closest_h) {
                    closest_h = h;
                    closest = n;
                }
            }
        }
        const float gn = state[n].g;
        int stop = 0;
        if (__builtin_expect(!has_penalty, 1)) {
            for (int d = 0; d < 8; d++) {
                const int m = nd->link[d];
                if (m < 0) continue;
                NavAStarState *sm = &state[m];
                const uint32_t mgen = sm->gen;
                if (mgen == closed_gen) continue;
                const uint8_t pk = nd->kind[d];
                const uint8_t kind = pk & 3u;
                float cost = ((gn + k_step[d]) + k_kind_cost[kind]) + k_void_cost[(pk >> 2) & 1u];
                if (__builtin_expect((pk & 8u) != 0, 0)) cost += NAV_TRAP_COST;
                if (mgen == open_gen && sm->g <= cost) continue;
                sm->gen = open_gen;
                sm->g = cost;
                sm->parent = n;
                sm->pkind = kind;
                const NavNodeXZ mxz = node_xz[m];
                const float mdx = gx - mxz.x, mdz = gz - mxz.z;
                if (!heap_push_fast(nav, &heap, &heap_cap, &size, m, cost + sqrtf(mdx * mdx + mdz * mdz)) || size >= max_heap) {
                    stop = 1;
                    break;
                }
            }
        } else {
            for (int d = 0; d < 8; d++) {
                const int m = nd->link[d];
                if (m < 0) continue;
                NavAStarState *sm = &state[m];
                const uint32_t mgen = sm->gen;
                if (mgen == closed_gen) continue;
                const uint8_t pk = nd->kind[d];
                const uint8_t kind = pk & 3u;
                const NavNode *nm = &nodes[m];
                float cost = (((gn + k_step[d]) + k_kind_cost[kind]) + k_void_cost[(pk >> 2) & 1u]) +
                             (nm->penalty_until > now_ms ? NAV_BLOCK_COST : 0.0f);
                if (__builtin_expect((pk & 8u) != 0, 0)) cost += NAV_TRAP_COST;
                if (mgen == open_gen && sm->g <= cost) continue;
                sm->gen = open_gen;
                sm->g = cost;
                sm->parent = n;
                sm->pkind = kind;
                const NavNodeXZ mxz = node_xz[m];
                const float mdx = gx - mxz.x, mdz = gz - mxz.z;
                if (!heap_push_fast(nav, &heap, &heap_cap, &size, m, cost + sqrtf(mdx * mdx + mdz * mdz)) || size >= max_heap) {
                    stop = 1;
                    break;
                }
            }
        }
        if (!stop && __builtin_expect(nd->climbs != 0, 0)) {
            const int32_t *cl = climb_entries[nd->climb_idx].dst;
            for (int c = 0; c < nd->climbs; c++) {
                const int m = cl[c];
                NavAStarState *sm = &state[m];
                const uint32_t mgen = sm->gen;
                if (mgen == closed_gen) continue;
                const NavNode *nm = &nodes[m];
                const float cost = gn + NAV_CELL + NAV_JUMP_COST + k_void_cost[nm->void_edge & 1u] +
                                   (has_penalty && nm->penalty_until > now_ms ? NAV_BLOCK_COST : 0.0f);
                if (mgen == open_gen && sm->g <= cost) continue;
                sm->gen = open_gen;
                sm->g = cost;
                sm->parent = n;
                sm->pkind = 1;
                const NavNodeXZ mxz = node_xz[m];
                const float mdx = gx - mxz.x, mdz = gz - mxz.z;
                if (!heap_push_fast(nav, &heap, &heap_cap, &size, m, cost + sqrtf(mdx * mdx + mdz * mdz)) || size >= max_heap) break;
            }
        }
    }
    const int end = found ? goal : closest; // the closest reachable area when the goal is not
    // walk back (reversed into nav->raw)
    vec3 *raw = nav->raw;
    uint8_t *raw_kind = nav->raw_kind;
    int n = 0;
    for (int at = end; at >= 0 && n < nav->raw_cap; at = state[at].parent) {
        const NavNode *na = &nodes[at];
        raw[n] = (vec3) {na->x, na->y, na->z};
        raw_kind[n] = (uint8_t) state[at].pkind;
        n++;
        if (at == start) break;
    }
    // reverse
    for (int i = 0; i < n / 2; i++) {
        const vec3 t = raw[i];
        raw[i] = raw[n - 1 - i];
        raw[n - 1 - i] = t;
        const uint8_t k = raw_kind[i];
        raw_kind[i] = raw_kind[n - 1 - i];
        raw_kind[n - 1 - i] = k;
    }
    // off the grid (a lip, a narrow walkway, mid-air): the start node is the first waypoint,
    // reached by a step, a jump up or a drop like any other link
    {
        const vec3 s0 = raw[0];
        const float dy = s0.y - from.y, planar = nav_hypot2(s0.x - from.x, s0.z - from.z);
        if (planar > NAV_CELL * 0.5f || fabsf(dy) > NAV_STEP) {
            out->points[0] = s0;
            out->kinds[0] = dy > NAV_STEP ? 1 : dy < -NAV_STEP ? 2 : 0;
            out->count = 1;
        }
    }
    // smoothing: from each kept point, the farthest later point reachable in a straight
    // walkable line at the body's width (never across a jump or a drop)
    int i = 0;
    while (i < n && out->count < BOT_PATH_MAX) {
        int j = i + 1;
        while (j + 1 < n && !raw_kind[j] && !raw_kind[j + 1] && j - i < 24 && nav_ground_line(nav, raw[i], raw[j + 1])) j++;
        if (j >= n) j = n - 1;
        if (j <= i) break;
        out->points[out->count] = raw[j];
        out->kinds[out->count] = raw_kind[j];
        out->count++;
        i = j;
    }
    out->reached = found;
    return out->count > 0 || start == end;
}

// A random walkable point of the connected area under `from` (Hunt's roam goals; an island
// map strands nobody), else of the largest one.
int bot_nav_random_point_from(Game *game, const vec3 *from, vec3 *out) {
    BotNav *nav = bot_nav_for(game);
    if (!nav || !nav->node_count || !nav->comp_first || !nav->comp_nodes) return 0;
    int component = nav->largest_component;
    if (from) {
        const int at = nav_nearest(nav, *from, 3);
        if (at >= 0) component = nav->nodes[at].component;
    }
    if (component >= 0 && component < nav->comp_count) {
        const int start = nav->comp_first[component], len = nav->comp_first[component + 1] - start;
        if (len > 0) {
            *out = nav_node_pos(nav, nav->comp_nodes[start + (int) pcg32_boundedrand((uint32_t) len)]);
            return 1;
        }
    }
    if (nav->largest_component >= 0 && nav->largest_component < nav->comp_count) {
        const int start = nav->comp_first[nav->largest_component];
        const int len = nav->comp_first[nav->largest_component + 1] - start;
        if (len > 0) {
            *out = nav_node_pos(nav, nav->comp_nodes[start + (int) pcg32_boundedrand((uint32_t) len)]);
            return 1;
        }
    }
    return 0;
}

int bot_nav_random_point(Game *game, vec3 *out) { return bot_nav_random_point_from(game, NULL, out); }

// A bot got stuck around `at`: the nodes within `radius` cost NAV_BLOCK_COST extra per step for
// `ms`, so its replans (and everyone else's) route around the spot for a while.
void bot_nav_penalize(Game *game, const vec3 at, const float radius, const float ms) {
    BotNav *nav = bot_nav_for(game);
    if (!nav) return;
    const float until = game->now * 1000.0f + ms;
    const float inv_cell = 1.0f / NAV_CELL;
    const int cx0 = MAX(0, (int) floorf((at.x - radius - nav->x0) * inv_cell)), cx1 = MIN(nav->w - 1, (int) floorf((at.x + radius - nav->x0) * inv_cell));
    const int cz0 = MAX(0, (int) floorf((at.z - radius - nav->z0) * inv_cell)), cz1 = MIN(nav->h - 1, (int) floorf((at.z + radius - nav->z0) * inv_cell));
    for (int cz = cz0; cz <= cz1; cz++) {
        for (int cx = cx0; cx <= cx1; cx++) {
            const int cell = cz * nav->w + cx;
            for (int n = nav->cell_first[cell]; n < nav->cell_first[cell + 1]; n++) {
                NavNode *node = &nav->nodes[n];
                if (fabsf(node->y - at.y) > NAV_JUMP || nav_hypot2(node->x - at.x, node->z - at.z) > radius) continue;
                node->penalty_until = until;
                if (until > nav->max_penalty_until) nav->max_penalty_until = until;
            }
        }
    }
}

// The ground under (x, z) for a body whose feet are at `y`: the highest solid top (ramp
// surface) between y - max_drop and y + up over the square of half size `half` around the
// point; 1 and *top when there is one.
static int nav_ground_at(const BotNav *nav, const float x, const float y, const float z, const float max_drop, const float up, const float half, float *top_out) {
    float best = -1e9f;
    int found = 0;
    NAV_FOR_BOXES(nav, x - half, x + half, z - half, z + half, {
        if (x + half < box->x0 || x - half > box->x1 || z + half < box->z0 || z - half > box->z1 || NAV_CYL_MISS(box, x - half, x + half, z - half, z + half)) continue;
        const float top = nav_box_top(box, CLAMP(x, box->x0, box->x1), CLAMP(z, box->z0, box->z1));
        if (top > y + up || top < y - max_drop) continue;
        if (top > best) {
            best = top;
            found = 1;
        }
    });
    if (found) *top_out = best;
    return found;
}

// Sweep a standing body from `feet` along `dir` (unit, horizontal) for `reach` units, following
// the ground like a walk does (steps within the climb height, ramps, stairs): 0 clear, 1 a low
// obstacle in the way (*low_top: its top; a hop clears it), 2 blocked (a wall, an overhang or a
// ceiling too low for the body), 3 an edge (nothing to stand on within max_drop). *end_y: the
// ground height where the sweep ended.
static int nav_sweep_overflow(const BotNav *nav, const vec3 feet, const vec3 dir, const float reach, const float max_drop, const int steps, float *low_top, float *end_y) {
    const float r = NAV_BODY;
    const float bx0 = nav->bx0, bz0 = nav->bz0, inv_bucket = 1.0f / NAV_BUCKET;
    const int bw = nav->bw, bh = nav->bh;
    const int32_t *bucket_first = nav->bucket_first;
    const NavBucketBox *bucket_boxes = nav->bucket_boxes;
    const NavBox *boxes = nav->boxes;
    float y = feet.y, prev_y = feet.y;
    int result = 0;

    for (int i = 1; i <= steps; i++) {
        const float t = MIN(reach, (float) i * 2.0f);
        const float x = feet.x + dir.x * t, z = feet.z + dir.z * t;
        const float x0f = x - NAV_FOOT, x1f = x + NAV_FOOT;
        const float z0f = z - NAV_FOOT, z1f = z + NAV_FOOT;
        const int fx0 = nav_bucket_clamp(x0f, bx0, inv_bucket, bw);
        const int fz0 = nav_bucket_clamp(z0f, bz0, inv_bucket, bh);
        const int fx1 = nav_bucket_clamp(x1f, bx0, inv_bucket, bw);
        const int fz1 = nav_bucket_clamp(z1f, bz0, inv_bucket, bh);
        const float y_head = y + NAV_HEIGHT;
        const float y_ramp_hi = y + NAV_RAMP_SNAP;
        const float y_climb = y + NAV_CLIMB;
        const float y_drop = y - max_drop;
        const float min_ground_y = MIN(y_drop, y);
        const float y_jump = y + NAV_JUMP;
        int ramp_found = 0, foot_found = 0, jump_found = 0, wall_found = 0;
        float ramp_best = y, foot_best = -1e9f, jump_best = -1e9f;
        for (int bz = fz0; bz <= fz1; bz++) {
            const int row = bz * bw;
            for (int bx = fx0; bx <= fx1; bx++) {
                const int k = row + bx;
                const int end = bucket_first[k + 1];
                for (int bi = bucket_first[k]; bi < end; bi++) {
                    const NavBucketBox *c = &bucket_boxes[bi];
                    if (c->y1 < min_ground_y || c->x1 < x0f || c->x0 > x1f || c->z1 < z0f || c->z0 > z1f) continue;
                    const int in_pt = (x >= c->x0 && x <= c->x1 && z >= c->z0 && z <= c->z1);
                    float pt_ramp_top = 0.0f;
                    int have_pt_ramp = 0;
                    if (in_pt && c->ramp) {
                        pt_ramp_top = nav_ramp_y(&boxes[c->box_idx], x, z);
                        have_pt_ramp = 1;
                        if (pt_ramp_top > ramp_best + 0.01f && c->y0 < y_head && pt_ramp_top <= y_ramp_hi) {
                            ramp_best = pt_ramp_top;
                            ramp_found = 1;
                        }
                    }
                    if (ramp_found) continue;
                    if (c->cyl && !nav_cyl_rect(&boxes[c->box_idx], x0f, x1f, z0f, z1f)) continue;
                    const float top = c->ramp
                        ? (have_pt_ramp ? pt_ramp_top : nav_ramp_y(&boxes[c->box_idx], CLAMP(x, c->x0, c->x1), CLAMP(z, c->z0, c->z1)))
                        : c->y1;
                    if (top <= y_climb && top >= y_drop && top > foot_best) {
                        foot_best = top;
                        foot_found = 1;
                    }
                    if (!foot_found && in_pt && (!c->cyl || nav_cyl_rect(&boxes[c->box_idx], x, x, z, z))) {
                        const float ptop = c->ramp ? pt_ramp_top : c->y1;
                        if (ptop >= y && ptop <= y_head) {
                            wall_found = 1;
                            if (ptop <= y_jump && ptop > jump_best) {
                                jump_best = ptop;
                                jump_found = 1;
                            }
                        }
                    }
                }
            }
        }
        if (ramp_found) {
            y = ramp_best;
        } else if (foot_found) {
            y = foot_best;
        } else if (jump_found) {
            if (low_top) *low_top = jump_best;
            result = 1;
            y = jump_best;
        } else if (wall_found) {
            return 2;
        } else {
            if (end_y) *end_y = y;
            return 3;
        }
        const float x0r = x - r, x1r = x + r, z0r = z - r, z1r = z + r;
        const int rx0 = nav_bucket_clamp(x0r, bx0, inv_bucket, bw);
        const int rz0 = nav_bucket_clamp(z0r, bz0, inv_bucket, bh);
        const int rx1 = nav_bucket_clamp(x1r, bx0, inv_bucket, bw);
        const int rz1 = nav_bucket_clamp(z1r, bz0, inv_bucket, bh);
        const float knee = y + NAV_CLIMB, head = y + NAV_HEIGHT;
        const float prev_knee = prev_y + NAV_CLIMB;
        const float min_top = MAX(knee, prev_knee);
        const float y_jump_cur = y + NAV_JUMP, y_ramp_hi_cur = y + NAV_RAMP_SNAP;
        int blocked = 0;
        float block_top = -1e9f;
        for (int bz = rz0; bz <= rz1; bz++) {
            const int row = bz * bw;
            for (int bx = rx0; bx <= rx1; bx++) {
                const int k = row + bx;
                const int end = bucket_first[k + 1];
                for (int bi = bucket_first[k]; bi < end; bi++) {
                    const NavBucketBox *c = &bucket_boxes[bi];
                    if (c->y0 >= head || c->y1 <= min_top || c->x1 <= x0r || c->x0 >= x1r || c->z1 <= z0r || c->z0 >= z1r) continue;
                    if (c->cyl && !nav_cyl_rect(&boxes[c->box_idx], x0r, x1r, z0r, z1r)) continue;
                    float top;
                    if (c->ramp) {
                        top = nav_ramp_y(&boxes[c->box_idx], CLAMP(x, c->x0, c->x1), CLAMP(z, c->z0, c->z1));
                        if (top <= y_ramp_hi_cur || top <= min_top) continue;
                    } else {
                        top = c->y1;
                    }
                    if (top > y_jump_cur || c->y0 > knee) return 2;
                    blocked = 1;
                    if (top > block_top) block_top = top;
                }
            }
        }
        if (blocked) {
            const float top0_eps = block_top + 0.01f, top1 = block_top + NAV_HEIGHT;
            for (int bz = rz0; bz <= rz1; bz++) {
                const int row = bz * bw;
                for (int bx = rx0; bx <= rx1; bx++) {
                    const int k = row + bx;
                    const int end = bucket_first[k + 1];
                    for (int bi = bucket_first[k]; bi < end; bi++) {
                        const NavBucketBox *c = &bucket_boxes[bi];
                        if (c->y0 >= top1 || c->y1 <= top0_eps || c->x1 <= x0r || c->x0 >= x1r || c->z1 <= z0r || c->z0 >= z1r) continue;
                        if (c->cyl && !nav_cyl_rect(&boxes[c->box_idx], x0r, x1r, z0r, z1r)) continue;
                        return 2;
                    }
                }
            }
            if (low_top) *low_top = block_top;
            result = 1;
            y = block_top;
        }
        prev_y = y;
    }
    if (end_y) *end_y = y;
    return result;
}

static inline int nav_aabb4_mask_ge_le(
    const float *y1, const float *x0, const float *x1, const float *z0, const float *z1,
    const float min_gy, const float x0f, const float x1f, const float z0f, const float z1f) {
#if defined(__SSE2__)
    const __m128 m0 = _mm_cmpge_ps(_mm_load_ps(y1), _mm_set1_ps(min_gy));
    const __m128 m1 = _mm_cmpge_ps(_mm_load_ps(x1), _mm_set1_ps(x0f));
    const __m128 m2 = _mm_cmple_ps(_mm_load_ps(x0), _mm_set1_ps(x1f));
    const __m128 m3 = _mm_cmpge_ps(_mm_load_ps(z1), _mm_set1_ps(z0f));
    const __m128 m4 = _mm_cmple_ps(_mm_load_ps(z0), _mm_set1_ps(z1f));
    return _mm_movemask_ps(_mm_and_ps(_mm_and_ps(_mm_and_ps(m0, m1), _mm_and_ps(m2, m3)), m4));
#elif defined(__wasm_simd128__)
    const v128_t m0 = wasm_f32x4_ge(wasm_v128_load(y1), wasm_f32x4_splat(min_gy));
    const v128_t m1 = wasm_f32x4_ge(wasm_v128_load(x1), wasm_f32x4_splat(x0f));
    const v128_t m2 = wasm_f32x4_le(wasm_v128_load(x0), wasm_f32x4_splat(x1f));
    const v128_t m3 = wasm_f32x4_ge(wasm_v128_load(z1), wasm_f32x4_splat(z0f));
    const v128_t m4 = wasm_f32x4_le(wasm_v128_load(z0), wasm_f32x4_splat(z1f));
    return wasm_i32x4_bitmask(wasm_v128_and(wasm_v128_and(wasm_v128_and(m0, m1), wasm_v128_and(m2, m3)), m4));
#else
    int mask = 0;
    for (int i = 0; i < 4; i++) {
        const int hit = (y1[i] >= min_gy) & (x1[i] >= x0f) & (x0[i] <= x1f) & (z1[i] >= z0f) & (z0[i] <= z1f);
        mask |= hit << i;
    }
    return mask;
#endif
}

static inline int nav_aabb4_mask_gt_lt(
    const float *y0, const float *y1, const float *x0, const float *x1, const float *z0, const float *z1,
    const float min_top, const float head, const float x0r, const float x1r, const float z0r, const float z1r) {
#if defined(__SSE2__)
    const __m128 m0 = _mm_cmpgt_ps(_mm_load_ps(y1), _mm_set1_ps(min_top));
    const __m128 m1 = _mm_cmplt_ps(_mm_load_ps(y0), _mm_set1_ps(head));
    const __m128 m2 = _mm_cmpgt_ps(_mm_load_ps(x1), _mm_set1_ps(x0r));
    const __m128 m3 = _mm_cmplt_ps(_mm_load_ps(x0), _mm_set1_ps(x1r));
    const __m128 m4 = _mm_cmpgt_ps(_mm_load_ps(z1), _mm_set1_ps(z0r));
    const __m128 m5 = _mm_cmplt_ps(_mm_load_ps(z0), _mm_set1_ps(z1r));
    return _mm_movemask_ps(_mm_and_ps(_mm_and_ps(_mm_and_ps(m0, m1), _mm_and_ps(m2, m3)), _mm_and_ps(m4, m5)));
#elif defined(__wasm_simd128__)
    const v128_t m0 = wasm_f32x4_gt(wasm_v128_load(y1), wasm_f32x4_splat(min_top));
    const v128_t m1 = wasm_f32x4_lt(wasm_v128_load(y0), wasm_f32x4_splat(head));
    const v128_t m2 = wasm_f32x4_gt(wasm_v128_load(x1), wasm_f32x4_splat(x0r));
    const v128_t m3 = wasm_f32x4_lt(wasm_v128_load(x0), wasm_f32x4_splat(x1r));
    const v128_t m4 = wasm_f32x4_gt(wasm_v128_load(z1), wasm_f32x4_splat(z0r));
    const v128_t m5 = wasm_f32x4_lt(wasm_v128_load(z0), wasm_f32x4_splat(z1r));
    return wasm_i32x4_bitmask(wasm_v128_and(wasm_v128_and(wasm_v128_and(m0, m1), wasm_v128_and(m2, m3)), wasm_v128_and(m4, m5)));
#else
    int mask = 0;
    for (int i = 0; i < 4; i++) {
        const int hit = (y1[i] > min_top) & (y0[i] < head) & (x1[i] > x0r) & (x0[i] < x1r) & (z1[i] > z0r) & (z0[i] < z1r);
        mask |= hit << i;
    }
    return mask;
#endif
}

static int nav_sweep(const BotNav *nav, const vec3 feet, const vec3 dir, const float reach, const float max_drop, float *low_top, float *end_y) {
    const int steps = (int) (reach / 2.0f) + 1;
    if (steps <= 0) {
        if (end_y) *end_y = feet.y;
        return 0;
    }
    const float r = NAV_BODY;
    const float bx0 = nav->bx0, bz0 = nav->bz0, inv_bucket = 1.0f / NAV_BUCKET;
    const int bw = nav->bw, bh = nav->bh;
    const int32_t *bucket_first = nav->bucket_first;
    const NavBucketBox *bucket_boxes = nav->bucket_boxes;
    const NavBox *boxes = nav->boxes;

    // Pre-collect unique boxes overlapping the sweep's XZ footprint so the 2-unit step loop
    // avoids re-clamping and re-scanning the same spatial-hash buckets on every step.
    const float end_t = MIN(reach, (float) steps * 2.0f);
    const float ex = feet.x + dir.x * end_t, ez = feet.z + dir.z * end_t;
    const float sx0 = MIN(feet.x, ex) - r - 1e-4f, sx1 = MAX(feet.x, ex) + r + 1e-4f;
    const float sz0 = MIN(feet.z, ez) - r - 1e-4f, sz1 = MAX(feet.z, ez) + r + 1e-4f;
    const int gx0 = nav_bucket_clamp(sx0, bx0, inv_bucket, bw);
    const int gz0 = nav_bucket_clamp(sz0, bz0, inv_bucket, bh);
    const int gx1 = nav_bucket_clamp(sx1, bx0, inv_bucket, bw);
    const int gz1 = nav_bucket_clamp(sz1, bz0, inv_bucket, bh);
    const int multi_bucket = (gx0 != gx1) || (gz0 != gz1);

    const float y_lo_all = max_drop >= 0.0f ? feet.y - (float) steps * max_drop : -1e30f;
    const float y_hi_all = feet.y + (float) steps * (NAV_RAMP_SNAP + NAV_JUMP) + NAV_HEIGHT;

    enum { NAV_SWEEP_CAND_CAP = 64 };
    _Alignas(16) float cx0[NAV_SWEEP_CAND_CAP];
    _Alignas(16) float cx1[NAV_SWEEP_CAND_CAP];
    _Alignas(16) float cy0[NAV_SWEEP_CAND_CAP];
    _Alignas(16) float cy1[NAV_SWEEP_CAND_CAP];
    _Alignas(16) float cz0[NAV_SWEEP_CAND_CAP];
    _Alignas(16) float cz1[NAV_SWEEP_CAND_CAP];
    int32_t cidx[NAV_SWEEP_CAND_CAP];
    uint8_t cramp[NAV_SWEEP_CAND_CAP];
    uint8_t ccyl[NAV_SWEEP_CAND_CAP];
    int ncands = 0, any_ramp = 0, any_cyl = 0;
    if (!multi_bucket) {
        const int k = gz0 * bw + gx0;
        const int end = bucket_first[k + 1];
        for (int bi = bucket_first[k]; bi < end; bi++) {
            const NavBucketBox *bb = &bucket_boxes[bi];
            if ((bb->x1 < sx0) | (bb->x0 > sx1) | (bb->z1 < sz0) | (bb->z0 > sz1) | (bb->y1 < y_lo_all) | (bb->y0 > y_hi_all)) continue;
            if (ncands >= NAV_SWEEP_CAND_CAP) {
                return nav_sweep_overflow(nav, feet, dir, reach, max_drop, steps, low_top, end_y);
            }
            cx0[ncands] = bb->x0;
            cx1[ncands] = bb->x1;
            cy0[ncands] = bb->y0;
            cy1[ncands] = bb->y1;
            cz0[ncands] = bb->z0;
            cz1[ncands] = bb->z1;
            cidx[ncands] = bb->box_idx;
            cramp[ncands] = bb->ramp;
            ccyl[ncands] = bb->cyl;
            any_ramp |= bb->ramp;
            any_cyl |= bb->cyl;
            ncands++;
        }
    } else {
        for (int bz = gz0; bz <= gz1; bz++) {
            const int row = bz * bw;
            for (int bx = gx0; bx <= gx1; bx++) {
                const int k = row + bx;
                const int end = bucket_first[k + 1];
                for (int bi = bucket_first[k]; bi < end; bi++) {
                    const NavBucketBox *bb = &bucket_boxes[bi];
                    if ((bb->x1 < sx0) | (bb->x0 > sx1) | (bb->z1 < sz0) | (bb->z0 > sz1) | (bb->y1 < y_lo_all) | (bb->y0 > y_hi_all)) continue;
                    int dup = 0;
                    for (int di = 0; di < ncands; di++) {
                        if (cidx[di] == bb->box_idx) {
                            dup = 1;
                            break;
                        }
                    }
                    if (dup) continue;
                    if (ncands >= NAV_SWEEP_CAND_CAP) {
                        return nav_sweep_overflow(nav, feet, dir, reach, max_drop, steps, low_top, end_y);
                    }
                    cx0[ncands] = bb->x0;
                    cx1[ncands] = bb->x1;
                    cy0[ncands] = bb->y0;
                    cy1[ncands] = bb->y1;
                    cz0[ncands] = bb->z0;
                    cz1[ncands] = bb->z1;
                    cidx[ncands] = bb->box_idx;
                    cramp[ncands] = bb->ramp;
                    ccyl[ncands] = bb->cyl;
                    any_ramp |= bb->ramp;
                    any_cyl |= bb->cyl;
                    ncands++;
                }
            }
        }
    }

    float y = feet.y, prev_y = feet.y;
    int result = 0;
    if (ncands == 0) {
        if (end_y) *end_y = y;
        return 3;
    }

    if (!any_ramp && !any_cyl) {
        // Pad trailing lanes up to a multiple of 4 with empty inverted bounds.
        const int npad = (ncands + 3) & ~3;
        for (int j = ncands; j < npad; j++) {
            cx0[j] = 1e30f;
            cx1[j] = -1e30f;
            cy0[j] = 1e30f;
            cy1[j] = -1e30f;
            cz0[j] = 1e30f;
            cz1[j] = -1e30f;
        }
        for (int i = 1; i <= steps; i++) {
            const float t = MIN(reach, (float) i * 2.0f);
            const float x = feet.x + dir.x * t, z = feet.z + dir.z * t;
            const float x0f = x - NAV_FOOT, x1f = x + NAV_FOOT;
            const float z0f = z - NAV_FOOT, z1f = z + NAV_FOOT;
            const float y_head = y + NAV_HEIGHT;
            const float y_climb = y + NAV_CLIMB;
            const float y_drop = y - max_drop;
            const float min_ground_y = MIN(y_drop, y);
            const float y_jump = y + NAV_JUMP;
            int foot_found = 0, jump_found = 0, wall_found = 0;
            float foot_best = -1e9f, jump_best = -1e9f;
            for (int j = 0; j < npad; j += 4) {
                int mask = nav_aabb4_mask_ge_le(cy1 + j, cx0 + j, cx1 + j, cz0 + j, cz1 + j, min_ground_y, x0f, x1f, z0f, z1f);
                while (mask) {
                    const int bit = __builtin_ctz((unsigned) mask);
                    mask &= mask - 1;
                    const int idx = j + bit;
                    const float top = cy1[idx];
                    if (top <= y_climb && top >= y_drop) {
                        if (top > foot_best) {
                            foot_best = top;
                            foot_found = 1;
                        }
                    } else if (!foot_found && top >= y && top <= y_head &&
                               x >= cx0[idx] && x <= cx1[idx] && z >= cz0[idx] && z <= cz1[idx]) {
                        wall_found = 1;
                        if (top <= y_jump && top > jump_best) {
                            jump_best = top;
                            jump_found = 1;
                        }
                    }
                }
            }
            if (foot_found) {
                y = foot_best;
            } else if (jump_found) {
                if (low_top) *low_top = jump_best;
                result = 1;
                y = jump_best;
            } else if (wall_found) {
                return 2;
            } else {
                if (end_y) *end_y = y;
                return 3;
            }
            const float x0r = x - r, x1r = x + r, z0r = z - r, z1r = z + r;
            const float knee = y + NAV_CLIMB, head = y + NAV_HEIGHT;
            const float prev_knee = prev_y + NAV_CLIMB;
            const float min_top = MAX(knee, prev_knee);
            const float y_jump_cur = y + NAV_JUMP;
            int blocked = 0;
            float block_top = -1e9f;
            for (int j = 0; j < npad; j += 4) {
                int mask = nav_aabb4_mask_gt_lt(cy0 + j, cy1 + j, cx0 + j, cx1 + j, cz0 + j, cz1 + j, min_top, head, x0r, x1r, z0r, z1r);
                while (mask) {
                    const int bit = __builtin_ctz((unsigned) mask);
                    mask &= mask - 1;
                    const int idx = j + bit;
                    const float top = cy1[idx];
                    if (top > y_jump_cur || cy0[idx] > knee) return 2;
                    blocked = 1;
                    if (top > block_top) block_top = top;
                }
            }
            if (blocked) {
                const float top0_eps = block_top + 0.01f, top1 = block_top + NAV_HEIGHT;
                for (int j = 0; j < npad; j += 4) {
                    if (nav_aabb4_mask_gt_lt(cy0 + j, cy1 + j, cx0 + j, cx1 + j, cz0 + j, cz1 + j, top0_eps, top1, x0r, x1r, z0r, z1r)) {
                        return 2;
                    }
                }
                if (low_top) *low_top = block_top;
                result = 1;
                y = block_top;
            }
            prev_y = y;
        }
        if (end_y) *end_y = y;
        return result;
    }

    // Cached path with ramps or cylinders: avoids all per-step bucket lookups.
    for (int i = 1; i <= steps; i++) {
        const float t = MIN(reach, (float) i * 2.0f);
        const float x = feet.x + dir.x * t, z = feet.z + dir.z * t;
        const float x0f = x - NAV_FOOT, x1f = x + NAV_FOOT;
        const float z0f = z - NAV_FOOT, z1f = z + NAV_FOOT;
        const float y_head = y + NAV_HEIGHT;
        const float y_ramp_hi = y + NAV_RAMP_SNAP;
        const float y_climb = y + NAV_CLIMB;
        const float y_drop = y - max_drop;
        const float min_ground_y = MIN(y_drop, y);
        const float y_jump = y + NAV_JUMP;
        int ramp_found = 0, foot_found = 0, jump_found = 0, wall_found = 0;
        float ramp_best = y, foot_best = -1e9f, jump_best = -1e9f;
        for (int j = 0; j < ncands; j++) {
            if ((cy1[j] < min_ground_y) | (cx1[j] < x0f) | (cx0[j] > x1f) | (cz1[j] < z0f) | (cz0[j] > z1f)) continue;
            const int in_pt = (x >= cx0[j] && x <= cx1[j] && z >= cz0[j] && z <= cz1[j]);
            float pt_ramp_top = 0.0f;
            int have_pt_ramp = 0;
            if (in_pt && cramp[j]) {
                const NavBox *box = &boxes[cidx[j]];
                pt_ramp_top = nav_ramp_y(box, x, z);
                have_pt_ramp = 1;
                if (pt_ramp_top > ramp_best + 0.01f && cy0[j] < y_head && pt_ramp_top <= y_ramp_hi) {
                    ramp_best = pt_ramp_top;
                    ramp_found = 1;
                }
            }
            if (ramp_found) continue;
            if (ccyl[j] && !nav_cyl_rect(&boxes[cidx[j]], x0f, x1f, z0f, z1f)) continue;
            const float top = cramp[j]
                ? (have_pt_ramp ? pt_ramp_top : nav_ramp_y(&boxes[cidx[j]], CLAMP(x, cx0[j], cx1[j]), CLAMP(z, cz0[j], cz1[j])))
                : cy1[j];
            if (top <= y_climb && top >= y_drop && top > foot_best) {
                foot_best = top;
                foot_found = 1;
            }
            if (!foot_found && in_pt && (!ccyl[j] || nav_cyl_rect(&boxes[cidx[j]], x, x, z, z))) {
                const float ptop = cramp[j] ? pt_ramp_top : cy1[j];
                if (ptop >= y && ptop <= y_head) {
                    wall_found = 1;
                    if (ptop <= y_jump && ptop > jump_best) {
                        jump_best = ptop;
                        jump_found = 1;
                    }
                }
            }
        }
        if (ramp_found) {
            y = ramp_best;
        } else if (foot_found) {
            y = foot_best;
        } else if (jump_found) {
            if (low_top) *low_top = jump_best;
            result = 1;
            y = jump_best;
        } else if (wall_found) {
            return 2;
        } else {
            if (end_y) *end_y = y;
            return 3;
        }
        const float x0r = x - r, x1r = x + r, z0r = z - r, z1r = z + r;
        const float knee = y + NAV_CLIMB, head = y + NAV_HEIGHT;
        const float prev_knee = prev_y + NAV_CLIMB;
        const float min_top = MAX(knee, prev_knee);
        const float y_jump_cur = y + NAV_JUMP, y_ramp_hi_cur = y + NAV_RAMP_SNAP;
        int blocked = 0;
        float block_top = -1e9f;
        for (int j = 0; j < ncands; j++) {
            if ((cy0[j] >= head) | (cy1[j] <= min_top) | (cx1[j] <= x0r) | (cx0[j] >= x1r) | (cz1[j] <= z0r) | (cz0[j] >= z1r)) continue;
            if (ccyl[j] && !nav_cyl_rect(&boxes[cidx[j]], x0r, x1r, z0r, z1r)) continue;
            float top;
            if (cramp[j]) {
                top = nav_ramp_y(&boxes[cidx[j]], CLAMP(x, cx0[j], cx1[j]), CLAMP(z, cz0[j], cz1[j]));
                if (top <= y_ramp_hi_cur || top <= min_top) continue;
            } else {
                top = cy1[j];
            }
            if (top > y_jump_cur || cy0[j] > knee) return 2;
            blocked = 1;
            if (top > block_top) block_top = top;
        }
        if (blocked) {
            const float top0_eps = block_top + 0.01f, top1 = block_top + NAV_HEIGHT;
            for (int j = 0; j < ncands; j++) {
                if ((cy0[j] >= top1) | (cy1[j] <= top0_eps) | (cx1[j] <= x0r) | (cx0[j] >= x1r) | (cz1[j] <= z0r) | (cz0[j] >= z1r)) continue;
                if (ccyl[j] && !nav_cyl_rect(&boxes[cidx[j]], x0r, x1r, z0r, z1r)) continue;
                return 2;
            }
            if (low_top) *low_top = block_top;
            result = 1;
            y = block_top;
        }
        prev_y = y;
    }
    if (end_y) *end_y = y;
    return result;
}

int bot_nav_sweep(Game *game, const vec3 feet, const vec3 dir, const float reach, const float max_drop, float *low_top, float *end_y) {
    const BotNav *nav = bot_nav_for(game);
    if (!nav) return 0;
    return nav_sweep(nav, feet, dir, reach, max_drop, low_top, end_y);
}

// Ground under `p` (feet): the highest solid top within max_drop below p.y + NAV_STEP; 1 and
// *ground_y when there is one.
int bot_nav_ground(Game *game, const vec3 p, const float max_drop, float *ground_y) {
    const BotNav *nav = bot_nav_for(game);
    if (!nav) return 1;
    float best = -1e9f;
    int found = 0;
    const float x0 = p.x - 0.5f, x1 = p.x + 0.5f, z0 = p.z - 0.5f, z1 = p.z + 0.5f;
    NAV_FOR_BOXES(nav, x0, x1, z0, z1, {
        if (p.x < box->x0 - 0.5f || p.x > box->x1 + 0.5f || p.z < box->z0 - 0.5f || p.z > box->z1 + 0.5f || NAV_CYL_MISS(box, x0, x1, z0, z1)) continue;
        const float top = nav_box_top(box, CLAMP(p.x, box->x0, box->x1), CLAMP(p.z, box->z0, box->z1));
        if (top > p.y + NAV_STEP || top < p.y - max_drop) continue;
        if (top > best) {
            best = top;
            found = 1;
        }
    });
    if (found && ground_y) *ground_y = best;
    return found;
}

// Free height above the feet at `p` (the lowest solid bottom over the body's footprint),
// capped at `cap`.
float bot_nav_headroom(Game *game, const vec3 p, const float cap) {
    const BotNav *nav = bot_nav_for(game);
    if (!nav) return cap;
    const float r = NAV_BODY;
    float room = cap;
    NAV_FOR_BOXES(nav, p.x - r, p.x + r, p.z - r, p.z + r, {
        if (box->x1 < p.x - r || box->x0 > p.x + r || box->z1 < p.z - r || box->z0 > p.z + r || NAV_CYL_MISS(box, p.x - r, p.x + r, p.z - r, p.z + r)) continue;
        if (box->y0 <= p.y + NAV_STEP) continue; // the floor / a step
        room = MIN(room, box->y0 - p.y);
    });
    return room;
}

// A point is walkable here: a node of the grid stands within a step of it, on this floor.
int bot_nav_on_grid(Game *game, const vec3 p) {
    BotNav *nav = bot_nav_for(game);
    if (!nav) return 0;
    const int n = nav_nearest(nav, p, 1);
    return n >= 0 && fabsf(nav->nodes[n].y - p.y) <= NAV_STEP + 0.5f && nav_hypot2(nav->nodes[n].x - p.x, nav->nodes[n].z - p.z) <= NAV_CELL;
}
