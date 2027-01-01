// GL backend of the HTML/CSS engine. See gl_backend.h and
// doc/html-engine-plan.md "GL rendering".
//
// Design
// - One program (assets/shaders/html_ui.{vert,frag}), one vertex format
//   (GlbVertex), one VAO, streaming VBO/IBO re-specified per batch (flush).
// - Geometry is transformed on the CPU: CSS px -> current transform ->
//   device px (x device scale) -> target px (minus the render target origin).
// - SDF primitives carry their local position in `uv` (local CSS px x device
//   scale, relative to the primitive center) so rounded corners, borders and
//   shadows stay exact under scale/rotate transforms.
// - Clips: an axis-aligned rect clip becomes a glScissor; one level of
//   axis-aligned, uniformly scaled rounded-rect clip travels per vertex
//   (clip + clip_radius); everything else (rotated clips, nested rounded
//   clips, mixed radii, clip-path polygons) goes to the stencil buffer with
//   an incrementing reference per nesting level.
// - Groups (opacity / filter): rendered into a pooled power-of-two RGBA8 FBO
//   with a DEPTH24_STENCIL8 renderbuffer, composited with mode 7. A group
//   holding a single primitive and no filters is drawn directly with the
//   opacity folded into the vertex color.
// - Draw calls break only on texture (unit 0), scissor, stencil or FBO
//   changes; every GL state change flushes the pending batch first so that
//   batch state == GL state.
//
// - filter: blur() and backdrop-filter blur through blur_entry_hq(): the
//   7-tap separable pass of blur_entry() at sigma <= GLB_BLUR_MAX_SIGMA,
//   larger sigmas on a 2x-box-downsampled copy (Skia does the same), then a
//   bilinear upsample. Edges clamp (backdrop-filter: like Chrome's mirror).
// - backdrop-filter (DL_BACKDROP): the target under the element (grown by
//   the blur reach) is blitted to a pool entry, filtered, and drawn back
//   through the element's rounded border box as a clip.
// - masks (DlGroup.masked): DL_MASK_BEGIN switches the group to a second
//   pool entry; the group composites as content x mask alpha (mode 10).
// - perspective (DlGroup.projective): content rendered untransformed at the
//   device scale, composited as a GLB_PROJ_GRID^2 mesh through the homography.
//
// Texture units: 0 = primary (image / glyph atlas / gradient LUT / group),
// 1 = text gamma LUT (256x8 R8), 2 = group mask (mode 10, bound only around
// the masked composite).
#include <gl.h>
#include <client.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gl_backend.h"
#include "css_values.h"

#define GLB_MAX_CLIPS 32
#define GLB_MAX_XFORMS 64
#define GLB_MAX_GROUPS 16
#define GLB_MAX_POLY 64
#define GLB_POLY_EDGES 64       // html_ui.frag POLY_MAX_EDGES
#define GLB_GRADIENT_ROWS 64
#define GLB_GRADIENT_W 256
#define GLB_MAX_FBOS 24
// Initial streaming ring buffer sizes for gl_backend vertex/index uploads.
// Orphaning only on wrap avoids per-batch glBufferData() driver allocations.
#define GLB_VBO_RING_BYTES ((size_t) (2u * 1024u * 1024u))
#define GLB_IBO_RING_BYTES ((size_t) (512u * 1024u))
// Largest sigma (target px) the 7-tap pass blurs directly: taps stay <= 2 px
// apart. Above it blur_entry_hq() halves the image first.
#define GLB_BLUR_MAX_SIGMA 3.0f
#define GLB_BLUR_MAX_LEVELS 5
// Cells per axis of the mesh a projective (perspective) group is drawn with.
#define GLB_PROJ_GRID 16
// Largest offscreen side of a projective group (its content at device scale).
#define GLB_PROJ_MAX 4096
// Minification filter for image-rendering:auto images (DL_IMAGE, nearest = 0).
// html_ui.frag picks the mip level itself (Skia's floored level, then
// textureLod at an integer lod), so this only has to be a mipmap filter with
// linear filtering inside a level; at integer lods LINEAR_MIPMAP_LINEAR and
// LINEAR_MIPMAP_NEAREST sample identically.
#ifndef GLB_IMAGE_MIN_FILTER
#define GLB_IMAGE_MIN_FILTER GL_LINEAR_MIPMAP_LINEAR
#endif

enum {
    MODE_SOLID = 0,
    MODE_RRECT = 1,
    MODE_IMAGE = 2,
    MODE_GLYPH = 3,
    MODE_GRADIENT = 4,
    MODE_SHADOW = 5,
    MODE_BORDER = 6,
    MODE_GROUP = 7,
    MODE_BLUR = 8,
    MODE_SHADOW_INSET = 9,
    MODE_GROUP_MASKED = 10,
    MODE_GROUP_BLEND = 11
};

typedef struct {
    float x, y;
    float u, v;
    uint8_t rgba[4];
    float p0[4], p1[4], p2[4];
    float clip[4];
    float clip_r;
    float mode;
} GlbVertex;

typedef struct {
    GLuint fbo, tex, rbo;
    int w, h;
    int in_use;
} FboEntry;

typedef struct {
    GLuint fbo;
    int w, h;           // size in pixels
    float ox, oy;       // device-space origin of pixel (0, 0)
    int entry;          // pool index or -1
} Target;

// Clip and group frames snapshot the mutable clip state so POP restores it.
typedef struct {
    int scissor_on;
    float scissor[4];           // target px, x0 y0 x1 y1
    int shader_clip_on;
    float shader_clip[4];
    float shader_clip_r;
    int stencil_ref;
    // the anti-aliased clip-path polygon (html_ui.frag u_poly_*): edges x0 y0 x1 y1 in target px
    int poly_n;                 // 0: none
    int poly_evenodd;
    float poly[GLB_POLY_EDGES * 4];
} ClipState;

typedef struct {
    ClipState saved;
    Mat2D saved_xform;
    int saved_n_xform;
    int stencil;                // 1: this frame incremented the stencil
    int shape_poly;             // 1: polygon in device pts, 0: rrect in local space
    DlRect rect;
    DlRadii radii;
    Mat2D xform;
    float pts[GLB_MAX_POLY * 2];
    int n_pts;
    int evenodd;                // the polygon's fill rule (nonzero by default)
} ClipFrame;

typedef struct {
    int fast;                   // opacity folded into vertex colors
    int skip;                   // empty bounds: items are dropped
    float opacity;
    DlGroup group;
    Target saved_target;
    ClipState saved_clip;
    Mat2D saved_xform;
    int saved_n_xform;
    int entry;                  // pool entry rendered into
    float bx, by, bw, bh;       // device bounds of the group
    float ox, oy;               // target origin the content (and mask) is rendered with
    int in_mask;                // DL_MASK_BEGIN seen: drawing the mask
    int mask_entry;             // pool entry of the mask, -1 = none
    float pk;                   // projective: device px per local px of the content
    DlRect prect;               // projective: local rect rendered (entry pixel 0 = prect origin)
} GroupFrame;

typedef struct {
    uint64_t hash;
    unsigned tick;
    int used;
} GradientRow;

struct GlBackend {
    GLuint program, vao, vbo, ibo, gamma_tex, gradient_tex;
    GLuint blit_program, blit_vao;
    GLint blit_loc_tex, blit_loc_rect;
    int blit_failed;
    GlbImageResolver image_resolver;   // SVG rasters at device size (glb_set_image_resolver)
    GlbLazyImageResolver lazy_resolver; // lazy rasters (glb_set_lazy_image_resolver)
    void *lazy_resolver_user;
    void *image_resolver_user;
    GLint loc_viewport, loc_tex, loc_gamma, loc_cm, loc_cm_offset, loc_opacity, loc_blur_dir, loc_stencil_pass;
    GLint loc_poly_n, loc_poly_evenodd, loc_poly_edges;
    int up_poly_n, up_poly_evenodd;          // the polygon clip the program holds (flush uploads changes)
    float up_poly[GLB_POLY_EDGES * 4];
    GLint loc_blur_clamp, loc_mask, loc_backdrop, loc_blend;

    // frame
    int in_frame;
    int fb_w, fb_h;
    float scale;
    GLint window_fbo;
    int window_stencil_clean; /* the window target's stencil was cleared this frame (window_stencil_clear) */
    int window_samples;       /* -1 = unknown this frame, >= 0 = cached GL_SAMPLES of window_fbo */
    int gl_scissor_on;
    int gl_scissor[4];        /* applied GL scissor (x, y, w, h) in bottom-left coords */
    int gl_stencil_ref;       /* 0 = GL_STENCIL_TEST disabled, > 0 = enabled (GL_EQUAL, ref, GL_KEEP) */
    int cull_was_on;
    GLint blend_eq_rgb, blend_eq_a; /* the client's blend equation, given back at glb_end */
    int clear_saved;
    GLfloat saved_clear[4]; /* saved once on first offscreen clear, restored at glb_end */
    Target target;

    Mat2D xform;
    Mat2D xform_stack[GLB_MAX_XFORMS];
    int n_xform;

    ClipState clip;
    ClipFrame clips[GLB_MAX_CLIPS];
    int n_clips;

    GroupFrame groups[GLB_MAX_GROUPS];
    int n_groups;
    float opacity_mul;
    int skip_depth;

    // batch
    GlbVertex *verts;
    int nv, cap_v;
    uint32_t *idx;
    int ni, cap_i;
    size_t vbo_cap, vbo_off;
    size_t ibo_cap, ibo_off;
    GLuint batch_tex;
    int batch_nearest;
    GLuint bound_tex;
    int stencil_pass;

    FboEntry fbos[GLB_MAX_FBOS];
    int n_fbos;

    GradientRow grad_rows[GLB_GRADIENT_ROWS];
    unsigned grad_tick;

    GlbStats stats, frame_stats;
    int has_draw_bounds;
    float draw_min_x, draw_min_y, draw_max_x, draw_max_y;
};

// ---------------------------------------------------------------------------
// small math
// ---------------------------------------------------------------------------

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static float maxf(float a, float b) { return a > b ? a : b; }
static float minf(float a, float b) { return a < b ? a : b; }

static void xf_point(const Mat2D *m, float x, float y, float *ox, float *oy) {
    *ox = m->a * x + m->c * y + m->e;
    *oy = m->b * x + m->d * y + m->f;
}

static Mat2D mat_mul(const Mat2D *cur, const Mat2D *m) {
    Mat2D r;
    r.a = cur->a * m->a + cur->c * m->b;
    r.b = cur->b * m->a + cur->d * m->b;
    r.c = cur->a * m->c + cur->c * m->d;
    r.d = cur->b * m->c + cur->d * m->d;
    r.e = cur->a * m->e + cur->c * m->f + cur->e;
    r.f = cur->b * m->e + cur->d * m->f + cur->f;
    return r;
}

static int mat_axis_aligned(const Mat2D *m) {
    return fabsf(m->b) < 1e-5f && fabsf(m->c) < 1e-5f && m->a > 0.0f && m->d > 0.0f;
}

static int mat_uniform_scale(const Mat2D *m) {
    return mat_axis_aligned(m) && fabsf(m->a - m->d) < 1e-4f;
}

static float css_len(CssLength l, float ref) {
    return css_len_value(&l, ref);
}

// Straight CssColor -> premultiplied rgba8, scaled by `opacity`.
static void color_premul(CssColor c, float opacity, uint8_t out[4]) {
    const float a = clampf((float) c.a / 255.0f * opacity, 0.0f, 1.0f);
    out[0] = (uint8_t) (c.r * a + 0.5f);
    out[1] = (uint8_t) (c.g * a + 0.5f);
    out[2] = (uint8_t) (c.b * a + 0.5f);
    out[3] = (uint8_t) (a * 255.0f + 0.5f);
}

static int color_visible(CssColor c) {
    return c.a != 0;
}

static int pot(int v) {
    int p = 1;
    while (p < v) p <<= 1;
    return p;
}

// ---------------------------------------------------------------------------
// device / target mapping
// ---------------------------------------------------------------------------

// CSS px in the current local space -> target pixels.
static void to_target(const GlBackend *b, float x, float y, float *tx, float *ty) {
    float dx, dy;
    xf_point(&b->xform, x, y, &dx, &dy);
    *tx = dx * b->scale - b->target.ox;
    *ty = dy * b->scale - b->target.oy;
}

// Axis-aligned bounding box in target px of a local rect under the current transform.
static void local_rect_bounds(const GlBackend *b, DlRect r, float out[4]) {
    const float xs[4] = {r.x, r.x + r.w, r.x + r.w, r.x};
    const float ys[4] = {r.y, r.y, r.y + r.h, r.y + r.h};
    out[0] = out[1] = 1e30f;
    out[2] = out[3] = -1e30f;
    for (int i = 0; i < 4; i++) {
        float tx, ty;
        to_target(b, xs[i], ys[i], &tx, &ty);
        out[0] = minf(out[0], tx);
        out[1] = minf(out[1], ty);
        out[2] = maxf(out[2], tx);
        out[3] = maxf(out[3], ty);
    }
}

// ---------------------------------------------------------------------------
// batch
// ---------------------------------------------------------------------------

static void stats_draw(GlBackend *b, int verts) {
    b->frame_stats.draw_calls++;
    b->frame_stats.vertices += verts;
}

static void flush(GlBackend *b) {
    if (!b->ni) {
        b->batch_tex = 0;
        return;
    }

    if (b->target.entry < 0 && !b->stencil_pass && b->nv > 0) {
        float x0 = b->verts[0].x, x1 = x0;
        float y0 = b->verts[0].y, y1 = y0;
        for (int k = 1; k < b->nv; k++) {
            const float vx = b->verts[k].x, vy = b->verts[k].y;
            if (vx < x0) x0 = vx;
            if (vx > x1) x1 = vx;
            if (vy < y0) y0 = vy;
            if (vy > y1) y1 = vy;
        }
        if (b->gl_scissor_on) {
            const float sx0 = (float) b->gl_scissor[0];
            const float sx1 = (float) (b->gl_scissor[0] + b->gl_scissor[2]);
            const float sy0 = (float) (b->fb_h - (b->gl_scissor[1] + b->gl_scissor[3]));
            const float sy1 = (float) (b->fb_h - b->gl_scissor[1]);
            if (sx0 > x0) x0 = sx0;
            if (sx1 < x1) x1 = sx1;
            if (sy0 > y0) y0 = sy0;
            if (sy1 < y1) y1 = sy1;
        }
        if (x1 > x0 && y1 > y0) {
            if (!b->has_draw_bounds) {
                b->draw_min_x = x0;
                b->draw_min_y = y0;
                b->draw_max_x = x1;
                b->draw_max_y = y1;
                b->has_draw_bounds = 1;
            } else {
                if (x0 < b->draw_min_x) b->draw_min_x = x0;
                if (y0 < b->draw_min_y) b->draw_min_y = y0;
                if (x1 > b->draw_max_x) b->draw_max_x = x1;
                if (y1 > b->draw_max_y) b->draw_max_y = y1;
            }
        }
    }

    const size_t vbytes = (size_t) b->nv * sizeof(GlbVertex);
    const size_t ibytes = (size_t) b->ni * sizeof(uint32_t);

    // Streaming ring VBO/IBO: append each batch with glBufferSubData() at a
    // running offset and orphan with glBufferData(NULL) only when wrapping or
    // growing. Avoids per-batch buffer allocations on Intel Mesa while keeping
    // earlier in-flight batches untouched.
    glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
    if (vbytes > b->vbo_cap) {
        size_t new_cap = b->vbo_cap ? b->vbo_cap : GLB_VBO_RING_BYTES;
        while (new_cap < vbytes) new_cap *= 2;
        b->vbo_cap = new_cap;
        b->vbo_off = 0;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) b->vbo_cap, NULL, GL_STREAM_DRAW);
    } else if (b->vbo_off + vbytes > b->vbo_cap) {
        b->vbo_off = 0;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) b->vbo_cap, NULL, GL_STREAM_DRAW);
    }
    const uint32_t base_vertex = (uint32_t) (b->vbo_off / sizeof(GlbVertex));
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr) b->vbo_off, (GLsizeiptr) vbytes, b->verts);
    b->vbo_off += vbytes;

    if (base_vertex != 0) {
        for (int k = 0; k < b->ni; k++) b->idx[k] += base_vertex;
    }

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->ibo);
    if (ibytes > b->ibo_cap) {
        size_t new_cap = b->ibo_cap ? b->ibo_cap : GLB_IBO_RING_BYTES;
        while (new_cap < ibytes) new_cap *= 2;
        b->ibo_cap = new_cap;
        b->ibo_off = 0;
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) b->ibo_cap, NULL, GL_STREAM_DRAW);
    } else if (b->ibo_off + ibytes > b->ibo_cap) {
        b->ibo_off = 0;
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) b->ibo_cap, NULL, GL_STREAM_DRAW);
    }
    const size_t draw_ibo_off = b->ibo_off;
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr) draw_ibo_off, (GLsizeiptr) ibytes, b->idx);
    b->ibo_off += ibytes;

    if (b->batch_tex && b->bound_tex != b->batch_tex) {
        glBindTexture(GL_TEXTURE_2D, b->batch_tex);
        b->bound_tex = b->batch_tex;
    }
    if (b->batch_tex && b->batch_nearest >= 0) {
        // DL_IMAGE textures come from image.c: the smooth one carries a full
        // mip chain (the shader selects the level like Skia does), the
        // pixelated twin has MAX_LEVEL 0, so the mipmap filter is complete on
        // both. Glyph atlas, gradient LUT and FBO textures pass nearest = -1
        // and never get here.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, b->batch_nearest ? GL_NEAREST : GLB_IMAGE_MIN_FILTER);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, b->batch_nearest ? GL_NEAREST : GL_LINEAR);
    }

    if (b->clip.poly_n != b->up_poly_n || b->clip.poly_evenodd != b->up_poly_evenodd ||
        (b->clip.poly_n && memcmp(b->clip.poly, b->up_poly, (size_t) b->clip.poly_n * 4 * sizeof(float)) != 0)) {
        glUniform1i(b->loc_poly_n, b->clip.poly_n);
        glUniform1i(b->loc_poly_evenodd, b->clip.poly_evenodd);
        if (b->clip.poly_n) glUniform4fv(b->loc_poly_edges, b->clip.poly_n, b->clip.poly);
        b->up_poly_n = b->clip.poly_n;
        b->up_poly_evenodd = b->clip.poly_evenodd;
        memcpy(b->up_poly, b->clip.poly, (size_t) b->clip.poly_n * 4 * sizeof(float));
    }
    glDrawElements(GL_TRIANGLES, b->ni, GL_UNSIGNED_INT, (const void *) (uintptr_t) draw_ibo_off);
    stats_draw(b, b->nv);

    b->nv = b->ni = 0;
    b->batch_tex = 0;
    b->batch_nearest = -1;
}

// Makes `tex` the batch texture, flushing if the batch already uses another one.
// nearest < 0 leaves the texture's filtering alone.
static void batch_texture(GlBackend *b, GLuint tex, int nearest) {
    if (!tex) return;
    if (b->batch_tex && (b->batch_tex != tex || b->batch_nearest != nearest)) flush(b);
    b->batch_tex = tex;
    b->batch_nearest = nearest;
}

static int reserve(GlBackend *b, int nverts, int nidx) {
    if (b->nv + nverts > b->cap_v) {
        int cap = b->cap_v ? b->cap_v : 1024;
        while (cap < b->nv + nverts) cap *= 2;
        GlbVertex *v = realloc(b->verts, (size_t) cap * sizeof(GlbVertex));
        if (!v) return -1;
        b->verts = v;
        b->cap_v = cap;
    }
    if (b->ni + nidx > b->cap_i) {
        int cap = b->cap_i ? b->cap_i : 2048;
        while (cap < b->ni + nidx) cap *= 2;
        uint32_t *i = realloc(b->idx, (size_t) cap * sizeof(uint32_t));
        if (!i) return -1;
        b->idx = i;
        b->cap_i = cap;
    }
    return 0;
}

// Template vertex: everything but position/uv, filled from the current clip state.
static GlbVertex vertex_template(const GlBackend *b, int mode, const uint8_t rgba[4]) {
    GlbVertex v;
    memset(&v, 0, sizeof(v));
    memcpy(v.rgba, rgba, 4);
    v.mode = (float) mode;
    if (b->clip.shader_clip_on) {
        memcpy(v.clip, b->clip.shader_clip, sizeof(v.clip));
        v.clip_r = b->clip.shader_clip_r;
    } else {
        v.clip[0] = v.clip[1] = -1e7f;
        v.clip[2] = v.clip[3] = 1e7f;
        v.clip_r = 0.0f;
    }
    return v;
}

static void set4(float *dst, float a, float b, float c, float d) {
    dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
}

// Emits a quad from four corner vertices (already positioned, uv set), in order.
static void emit_quad(GlBackend *b, const GlbVertex corners[4]) {
    if (reserve(b, 4, 6)) return;
    const uint32_t base = (uint32_t) b->nv;
    memcpy(b->verts + b->nv, corners, 4 * sizeof(GlbVertex));
    b->nv += 4;
    const uint32_t tri[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    memcpy(b->idx + b->ni, tri, sizeof(tri));
    b->ni += 6;
}

// Emits a local-space quad with the SDF parametrisation: uv = (local - center) * scale.
// Corners are the local polygon (x0,y0 .. x3,y3); center is the SDF origin.
static void emit_local_quad(GlBackend *b, const GlbVertex *tmpl, const float xy[8], float cx, float cy) {
    GlbVertex c[4];
    for (int i = 0; i < 4; i++) {
        c[i] = *tmpl;
        to_target(b, xy[i * 2], xy[i * 2 + 1], &c[i].x, &c[i].y);
        c[i].u = (xy[i * 2] - cx) * b->scale;
        c[i].v = (xy[i * 2 + 1] - cy) * b->scale;
    }
    emit_quad(b, c);
}

static void rect_corners(DlRect r, float expand, float xy[8]) {
    const float x0 = r.x - expand, y0 = r.y - expand, x1 = r.x + r.w + expand, y1 = r.y + r.h + expand;
    xy[0] = x0; xy[1] = y0;
    xy[2] = x1; xy[3] = y0;
    xy[4] = x1; xy[5] = y1;
    xy[6] = x0; xy[7] = y1;
}

// Local units spanning one target pixel under the current transform: SDF
// primitives grow their quad by this much so their analytic AA reaches
// fractional edges (Chrome draws box edges at fractional device positions,
// e.g. under #uiBase scale(0.627), instead of snapping them).
static float aa_pad(const GlBackend *b) {
    const float k = sqrtf(fabsf(b->xform.a * b->xform.d - b->xform.b * b->xform.c)) * b->scale;
    return k > 1e-6f ? 1.0f / k : 0.0f;
}

static int xform_axis_aligned(const GlBackend *b) {
    return fabsf(b->xform.b) < 1e-6f && fabsf(b->xform.c) < 1e-6f;
}

// Target-pixel rect (x0, y0, x1, y1) of a local rect under an axis-aligned transform.
static void target_rect(const GlBackend *b, DlRect r, float out[4]) {
    float x0, y0, x1, y1;
    to_target(b, r.x, r.y, &x0, &y0);
    to_target(b, r.x + r.w, r.y + r.h, &x1, &y1);
    out[0] = minf(x0, x1); out[1] = minf(y0, y1);
    out[2] = maxf(x0, x1); out[3] = maxf(y0, y1);
}

// Emits a local-space rect with explicit texcoords (u0,v0)-(u1,v1).
static void emit_textured_quad(GlBackend *b, const GlbVertex *tmpl, DlRect r, const float uv[4]) {
    float xy[8];
    rect_corners(r, 0.0f, xy);
    GlbVertex c[4];
    const float us[4] = {uv[0], uv[2], uv[2], uv[0]};
    const float vs[4] = {uv[1], uv[1], uv[3], uv[3]};
    for (int i = 0; i < 4; i++) {
        c[i] = *tmpl;
        to_target(b, xy[i * 2], xy[i * 2 + 1], &c[i].x, &c[i].y);
        c[i].u = us[i];
        c[i].v = vs[i];
    }
    emit_quad(b, c);
}

// ---------------------------------------------------------------------------
// GL state application (scissor / stencil / target)
// ---------------------------------------------------------------------------

static void apply_scissor(GlBackend *b) {
    if (!b->clip.scissor_on) {
        if (!b->gl_scissor_on) return;
        flush(b);
        glDisable(GL_SCISSOR_TEST);
        b->gl_scissor_on = 0;
        return;
    }
    const int x0 = (int) floorf(b->clip.scissor[0]);
    const int y0 = (int) floorf(b->clip.scissor[1]);
    const int x1 = (int) ceilf(b->clip.scissor[2]);
    const int y1 = (int) ceilf(b->clip.scissor[3]);
    const int w = x1 > x0 ? x1 - x0 : 0;
    const int h = y1 > y0 ? y1 - y0 : 0;
    const int gy = b->target.h - y1;  // GL scissor origin is bottom-left
    if (b->gl_scissor_on && b->gl_scissor[0] == x0 && b->gl_scissor[1] == gy &&
        b->gl_scissor[2] == w && b->gl_scissor[3] == h) return;
    flush(b);
    if (!b->gl_scissor_on) glEnable(GL_SCISSOR_TEST);
    glScissor(x0, gy, w, h);
    b->gl_scissor_on = 1;
    b->gl_scissor[0] = x0;
    b->gl_scissor[1] = gy;
    b->gl_scissor[2] = w;
    b->gl_scissor[3] = h;
}

static void apply_stencil(GlBackend *b) {
    const int want = b->clip.stencil_ref > 0 ? b->clip.stencil_ref : 0;
    if (want == b->gl_stencil_ref) return;
    flush(b);
    if (want <= 0) {
        glDisable(GL_STENCIL_TEST);
        b->gl_stencil_ref = 0;
        return;
    }
    if (b->gl_stencil_ref <= 0) glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_EQUAL, want, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    b->gl_stencil_ref = want;
}

static void intersect_scissor(GlBackend *b, const float r[4]) {
    if (!b->clip.scissor_on) {
        memcpy(b->clip.scissor, r, sizeof(float) * 4);
        b->clip.scissor_on = 1;
    } else {
        b->clip.scissor[0] = maxf(b->clip.scissor[0], r[0]);
        b->clip.scissor[1] = maxf(b->clip.scissor[1], r[1]);
        b->clip.scissor[2] = minf(b->clip.scissor[2], r[2]);
        b->clip.scissor[3] = minf(b->clip.scissor[3], r[3]);
    }
    if (b->clip.scissor[2] < b->clip.scissor[0]) b->clip.scissor[2] = b->clip.scissor[0];
    if (b->clip.scissor[3] < b->clip.scissor[1]) b->clip.scissor[3] = b->clip.scissor[1];
}

static void set_target(GlBackend *b, const Target *t) {
    flush(b);
    // WebGL refuses every draw while the render target's own texture is bound to a
    // unit the program samples (a "feedback loop", even for modes that never read
    // it): a pool entry is often still bound from fbo_acquire() or an earlier composite.
    if (t->entry >= 0 && b->bound_tex == b->fbos[t->entry].tex) {
        glBindTexture(GL_TEXTURE_2D, 0);
        b->bound_tex = 0;
    }
    b->target = *t;
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glViewport(0, 0, t->w, t->h);
    glUniform2f(b->loc_viewport, (float) t->w, (float) t->h);
}

static void set_stencil_pass(GlBackend *b, int on) {
    flush(b);
    if (b->stencil_pass == on) return;
    b->stencil_pass = on;
    glUniform1i(b->loc_stencil_pass, on);
    glColorMask(!on, !on, !on, !on);
}

// ---------------------------------------------------------------------------
// FBO pool
// ---------------------------------------------------------------------------

// Deletes an entry's GL objects and leaves it empty (w = h = 0: never matched by a request again).
static void fbo_gl_free(GlBackend *b, FboEntry *e) {
    if (e->tex && b->bound_tex == e->tex) b->bound_tex = 0;
    glDeleteFramebuffers(1, &e->fbo);
    glDeleteRenderbuffers(1, &e->rbo);
    glDeleteTextures(1, &e->tex);
    e->fbo = e->rbo = e->tex = 0;
    e->w = e->h = 0;
}

static int fbo_gl_alloc(GlBackend *b, FboEntry *e, int w, int h) {
    glGenTextures(1, &e->tex);
    glBindTexture(GL_TEXTURE_2D, e->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    b->bound_tex = e->tex;

    glGenRenderbuffers(1, &e->rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, e->rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &e->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, e->rbo);

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, b->target.fbo);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        printf("html gl backend: group framebuffer incomplete (0x%x)\n", (unsigned) status);
        fbo_gl_free(b, e);
        return 0;
    }
    e->w = w;
    e->h = h;
    return 1;
}

// A free entry for a (pot) w x h request. The pool is GLB_MAX_FBOS entries and never shrinks, so
// once it holds 24 entries of other sizes no fitting one can be made (the old code returned -1
// here for good): an opacity group then skipped its whole subtree, the console's .modal (opacity
// .95) among them, and it vanished while still open. A full pool now resizes its smallest free
// entry; -1 only when every entry is in use (a group deeper than the pool).
static int fbo_acquire(GlBackend *b, int w, int h) {
    w = pot(w < 1 ? 1 : w);
    h = pot(h < 1 ? 1 : h);

    int best = -1;
    for (int i = 0; i < b->n_fbos; i++) {
        FboEntry *e = &b->fbos[i];
        if (e->in_use || e->w < w || e->h < h) continue;
        if (best < 0 || e->w * e->h < b->fbos[best].w * b->fbos[best].h) best = i;
    }
    if (best >= 0) {
        b->fbos[best].in_use = 1;
        return best;
    }

    int slot = b->n_fbos;
    if (slot == GLB_MAX_FBOS) {
        for (int i = 0; i < b->n_fbos; i++) {
            if (b->fbos[i].in_use) continue;
            if (slot == GLB_MAX_FBOS || b->fbos[i].w * b->fbos[i].h < b->fbos[slot].w * b->fbos[slot].h) slot = i;
        }
        if (slot == GLB_MAX_FBOS) return -1;
        fbo_gl_free(b, &b->fbos[slot]);
    } else {
        memset(&b->fbos[slot], 0, sizeof(FboEntry));
    }

    if (!fbo_gl_alloc(b, &b->fbos[slot], w, h)) return -1;
    b->fbos[slot].in_use = 1;
    if (slot == b->n_fbos) b->n_fbos++;
    return slot;
}

static void fbo_release(GlBackend *b, int i) {
    if (i >= 0 && i < b->n_fbos) b->fbos[i].in_use = 0;
}

// Switches rendering to pool entry `i` with device origin (ox, oy), clears the
// active content region (bw x bh) plus `clear_margin` pixels (for blur / bilinear
// taps outside content, respecting OpenGL bottom-left Y-flip), and resets the
// clip state to the content rect (bw x bh).
static void begin_offscreen_ex(GlBackend *b, int i, float ox, float oy, int bw, int bh, int clear_margin, int clear_stencil) {
    const FboEntry *e = &b->fbos[i];
    Target t = {e->fbo, e->w, e->h, ox, oy, i};
    set_target(b, &t);

    if (b->gl_stencil_ref != 0) {
        glDisable(GL_STENCIL_TEST);
        b->gl_stencil_ref = 0;
    }
    // Clear to transparent without leaking the clear colour: save the client's clear colour
    // once per frame (avoiding a synchronous glGetFloatv on every offscreen group) and restore
    // it in glb_end().
    if (!b->clear_saved) {
        glGetFloatv(GL_COLOR_CLEAR_VALUE, b->saved_clear);
        b->clear_saved = 1;
    }
    const int cw = bw + clear_margin < e->w ? bw + clear_margin : e->w;
    const int ch = bh + clear_margin < e->h ? bh + clear_margin : e->h;
    if (cw < e->w || ch < e->h) {
        const int gy = e->h - ch;
        if (!b->gl_scissor_on) glEnable(GL_SCISSOR_TEST);
        glScissor(0, gy, cw, ch);
        b->gl_scissor_on = 1;
        b->gl_scissor[0] = 0;
        b->gl_scissor[1] = gy;
        b->gl_scissor[2] = cw;
        b->gl_scissor[3] = ch;
    } else if (b->gl_scissor_on) {
        glDisable(GL_SCISSOR_TEST);
        b->gl_scissor_on = 0;
    }
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    GLbitfield mask = GL_COLOR_BUFFER_BIT;
    if (clear_stencil) {
        glClearStencil(0);
        mask |= GL_STENCIL_BUFFER_BIT;
    }
    glClear(mask);

    memset(&b->clip, 0, sizeof(b->clip));
    const float r[4] = {0.0f, 0.0f, (float) bw, (float) bh};
    intersect_scissor(b, r);
    apply_scissor(b);
    b->frame_stats.fbo_passes++;
}

static void restore_target(GlBackend *b, const Target *t, const ClipState *clip) {
    set_target(b, t);
    b->clip = *clip;
    apply_scissor(b);
    apply_stencil(b);
}

// Texcoords of the (bw x bh) content region of pool entry i (top row at v = 1).
static void entry_uv(const GlBackend *b, int i, float bw, float bh, float uv[4]) {
    const FboEntry *e = &b->fbos[i];
    uv[0] = 0.0f;
    uv[1] = 1.0f;
    uv[2] = bw / (float) e->w;
    uv[3] = 1.0f - bh / (float) e->h;
}

// Emits a target-space quad (no transform) with texcoords.
static void emit_target_quad(GlBackend *b, const GlbVertex *tmpl, float x, float y, float w, float h, const float uv[4]) {
    GlbVertex c[4];
    const float xs[4] = {x, x + w, x + w, x};
    const float ys[4] = {y, y, y + h, y + h};
    const float us[4] = {uv[0], uv[2], uv[2], uv[0]};
    const float vs[4] = {uv[1], uv[1], uv[3], uv[3]};
    for (int i = 0; i < 4; i++) {
        c[i] = *tmpl;
        c[i].x = xs[i];
        c[i].y = ys[i];
        c[i].u = us[i];
        c[i].v = vs[i];
    }
    emit_quad(b, c);
}

// u_blur_clamp for a MODE_BLUR pass reading pool entry i: its (bw x bh)
// content's outer texel centres (edge mode clamp), or no clamp at all.
static void set_blur_clamp(GlBackend *b, int i, int bw, int bh, int clamp) {
    if (!clamp) {
        glUniform4f(b->loc_blur_clamp, -1e6f, -1e6f, 1e6f, 1e6f);
        return;
    }
    const FboEntry *e = &b->fbos[i];
    const float u0 = 0.5f / (float) e->w, u1 = ((float) bw - 0.5f) / (float) e->w;
    const float v0 = 1.0f - ((float) bh - 0.5f) / (float) e->h, v1 = 1.0f - 0.5f / (float) e->h;
    glUniform4f(b->loc_blur_clamp, u0, v0, maxf(u0, u1), maxf(v0, v1));
}

// Separable 7-tap Gaussian blur of entry `src` (content bw x bh) with the given
// sigma in pixels. Returns a new pool entry holding the blurred content, or -1.
// The caller's target/clip state is saved and restored. clamp: taps outside the
// content repeat its edge texels (else they read the entry's transparent rest).
static int blur_entry_ex(GlBackend *b, int src, int bw, int bh, float sigma, int clamp) {
    const Target saved_target = b->target;
    const ClipState saved_clip = b->clip;

    const int tmp = fbo_acquire(b, bw, bh);
    const int dst = fbo_acquire(b, bw, bh);
    if (tmp < 0 || dst < 0) {
        fbo_release(b, tmp);
        fbo_release(b, dst);
        return -1;
    }

    const float step = maxf(sigma / 1.5f, 0.0f);
    const uint8_t white[4] = {255, 255, 255, 255};
    float uv[4];

    const int pass0_margin = clamp ? 2 : (int) ceilf(3.0f * step) + 2;
    for (int pass = 0; pass < 2; pass++) {
        const int from = pass ? tmp : src;
        const int to = pass ? dst : tmp;
        begin_offscreen_ex(b, to, 0.0f, 0.0f, bw, bh, pass ? 2 : pass0_margin, 0);
        if (b->gl_scissor_on) {
            glDisable(GL_SCISSOR_TEST);
            b->gl_scissor_on = 0;
        }
        b->clip.scissor_on = 0;
        const FboEntry *fe = &b->fbos[from];
        glUniform2f(b->loc_blur_dir, pass ? 0.0f : step / (float) fe->w, pass ? step / (float) fe->h : 0.0f);
        set_blur_clamp(b, from, bw, bh, clamp);
        entry_uv(b, from, (float) bw, (float) bh, uv);
        batch_texture(b, fe->tex, -1);
        GlbVertex tmpl = vertex_template(b, MODE_BLUR, white);
        emit_target_quad(b, &tmpl, 0.0f, 0.0f, (float) bw, (float) bh, uv);
        flush(b);
    }

    fbo_release(b, tmp);
    restore_target(b, &saved_target, &saved_clip);
    return dst;
}

static int blur_entry(GlBackend *b, int src, int bw, int bh, float sigma) {
    return blur_entry_ex(b, src, bw, bh, sigma, 0);
}

// Bilinear resample: the (span_w x span_h)-pixel region at the top-left of
// entry `src` (content sw x sh, reads clamped to it) drawn over a new entry's
// (dw x dh) top-left. Returns the new entry or -1.
static int resample_entry(GlBackend *b, int src, int sw, int sh, float span_w, float span_h, int dw, int dh) {
    const Target saved_target = b->target;
    const ClipState saved_clip = b->clip;
    const int dst = fbo_acquire(b, dw, dh);
    if (dst < 0) return -1;
    const uint8_t white[4] = {255, 255, 255, 255};
    float uv[4];
    begin_offscreen_ex(b, dst, 0.0f, 0.0f, dw, dh, 2, 0);
    if (b->gl_scissor_on) {
        glDisable(GL_SCISSOR_TEST);
        b->gl_scissor_on = 0;
    }
    b->clip.scissor_on = 0;
    glUniform2f(b->loc_blur_dir, 0.0f, 0.0f);
    set_blur_clamp(b, src, sw, sh, 1);
    entry_uv(b, src, span_w, span_h, uv);
    batch_texture(b, b->fbos[src].tex, -1);
    GlbVertex tmpl = vertex_template(b, MODE_BLUR, white);
    emit_target_quad(b, &tmpl, 0.0f, 0.0f, (float) dw, (float) dh, uv);
    flush(b);
    restore_target(b, &saved_target, &saved_clip);
    return dst;
}

// Gaussian blur of any sigma (target px) for filter: blur() and
// backdrop-filter: the content is halved (2x2 box, bilinear) until the sigma
// left is <= GLB_BLUR_MAX_SIGMA, blurred there by blur_entry_ex() and scaled
// back up bilinearly. Edges clamp. Returns a new entry with the blurred bw x bh
// content at its top-left, or -1 (src untouched either way).
static int blur_entry_hq(GlBackend *b, int src, int bw, int bh, float sigma) {
    if (!(sigma > 0.0f) || bw <= 0 || bh <= 0) return -1;
    int levels = 0;
    float s = sigma;
    while (s > GLB_BLUR_MAX_SIGMA && levels < GLB_BLUR_MAX_LEVELS) {
        s *= 0.5f;
        levels++;
    }
    if (!levels) return blur_entry_ex(b, src, bw, bh, s, 1);
    int cur = src, cw = bw, ch = bh;
    for (int l = 0; l < levels; l++) {
        const int nw = (cw + 1) / 2, nh = (ch + 1) / 2;
        const int next = resample_entry(b, cur, cw, ch, (float) (nw * 2), (float) (nh * 2), nw, nh);
        if (cur != src) fbo_release(b, cur);
        if (next < 0) return -1;
        cur = next;
        cw = nw;
        ch = nh;
    }
    const int blurred = blur_entry_ex(b, cur, cw, ch, s, 1);
    if (cur != src) fbo_release(b, cur);
    if (blurred < 0) return -1;
    const int f = 1 << levels;
    const int up = resample_entry(b, blurred, cw, ch, (float) cw, (float) ch, cw * f, ch * f);
    fbo_release(b, blurred);
    return up;
}

// ---------------------------------------------------------------------------
// gradient LUT atlas (256 x GLB_GRADIENT_ROWS RGBA8, one row per gradient)
// ---------------------------------------------------------------------------

static uint64_t hash_bytes(uint64_t h, const void *p, size_t n) {
    const uint8_t *s = p;
    for (size_t i = 0; i < n; i++) {
        h ^= s[i];
        h *= 1099511628211ull;
    }
    return h;
}

// Resolves stop positions to 0..1 along a gradient line of `len` px
// (CSS Images 3 §3.4.3 rules), returning the stop count.
static int resolve_stops(const CssGradient *g, float len, float t[CSS_MAX_GRADIENT_STOPS], CssColor c[CSS_MAX_GRADIENT_STOPS]) {
    int n = g->stop_count;
    if (n > CSS_MAX_GRADIENT_STOPS) n = CSS_MAX_GRADIENT_STOPS;
    if (n == 0) return 0;

    int has[CSS_MAX_GRADIENT_STOPS];
    for (int i = 0; i < n; i++) {
        c[i] = g->stops[i].color;
        has[i] = g->stops[i].has_pos;
        t[i] = has[i] ? (len > 0.0f ? css_len(g->stops[i].pos, len) / len : 0.0f) : 0.0f;
    }
    if (!has[0]) { t[0] = 0.0f; has[0] = 1; }
    if (!has[n - 1]) { t[n - 1] = 1.0f; has[n - 1] = 1; }

    for (int i = 1; i < n; i++) {
        if (has[i]) {
            if (t[i] < t[i - 1]) t[i] = t[i - 1];
            continue;
        }
        int j = i;
        while (!has[j]) j++;
        const int gap = j - i + 1;
        for (int k = i; k < j; k++) {
            t[k] = t[i - 1] + (t[j] - t[i - 1]) * (float) (k - i + 1) / (float) gap;
            has[k] = 1;
        }
        i = j;
    }
    return n;
}

// Returns the LUT row (0..rows-1) holding the gradient, uploading it when new.
static int gradient_row(GlBackend *b, const CssGradient *g, float len) {
    float t[CSS_MAX_GRADIENT_STOPS];
    CssColor c[CSS_MAX_GRADIENT_STOPS];
    const int n = resolve_stops(g, len, t, c);
    // transition hints: position (0..1) after stop i, -1 none
    float hint[CSS_MAX_GRADIENT_STOPS];
    for (int i = 0; i < n; i++)
        hint[i] = i + 1 < n && g->stops[i].has_hint && len > 0.0f ? css_len(g->stops[i].hint, len) / len : -1.0f;

    uint64_t h = 1469598103934665603ull;
    h = hash_bytes(h, &n, sizeof(n));
    h = hash_bytes(h, t, sizeof(float) * (size_t) n);
    h = hash_bytes(h, c, sizeof(CssColor) * (size_t) n);
    h = hash_bytes(h, hint, sizeof(float) * (size_t) n);

    b->grad_tick++;
    int row = -1, victim = 0;
    for (int i = 0; i < GLB_GRADIENT_ROWS; i++) {
        GradientRow *r = &b->grad_rows[i];
        if (r->used && r->hash == h) {
            r->tick = b->grad_tick;
            return i;
        }
        if (!r->used) { if (row < 0) row = i; }
        else if (r->tick < b->grad_rows[victim].tick) victim = i;
    }
    if (row < 0) row = victim;
    b->grad_rows[row].used = 1;
    b->grad_rows[row].hash = h;
    b->grad_rows[row].tick = b->grad_tick;

    uint8_t texels[GLB_GRADIENT_W * 4];
    for (int x = 0; x < GLB_GRADIENT_W; x++) {
        const float u = (float) x / (float) (GLB_GRADIENT_W - 1);
        float rgba[4] = {0, 0, 0, 0};
        if (n > 0) {
            // Largest i with t[i] <= u: u lies in [t[i], t[i+1]); coincident
            // stops (hard stop) therefore switch exactly at their position.
            int i = 0;
            while (i + 1 < n && u >= t[i + 1]) i++;
            const int j = i + 1 < n ? i + 1 : i;
            float f = 0.0f;
            if (u < t[0]) f = 0.0f;
            else if (j > i && t[j] > t[i]) f = clampf((u - t[i]) / (t[j] - t[i]), 0.0f, 1.0f);
            if (j > i && hint[i] >= 0.0f && t[j] > t[i]) {
                // CSS Images 4 §3.5.3: f = pow(f, ln 0.5 / ln H), H = the hint's place between the stops
                const float hh = (hint[i] - t[i]) / (t[j] - t[i]);
                if (hh <= 0.0f) f = f > 0.0f ? 1.0f : 0.0f;
                else if (hh >= 1.0f) f = f < 1.0f ? 0.0f : 1.0f;
                else if (f > 0.0f) f = powf(f, logf(0.5f) / logf(hh));
            }
            float p0[4], p1[4];
            const CssColor a = c[i], d = c[j];
            const float aa = a.a / 255.0f, da = d.a / 255.0f;
            p0[0] = a.r / 255.0f * aa; p0[1] = a.g / 255.0f * aa; p0[2] = a.b / 255.0f * aa; p0[3] = aa;
            p1[0] = d.r / 255.0f * da; p1[1] = d.g / 255.0f * da; p1[2] = d.b / 255.0f * da; p1[3] = da;
            for (int k = 0; k < 4; k++) rgba[k] = p0[k] + (p1[k] - p0[k]) * f;   // premultiplied interpolation
        }
        for (int k = 0; k < 4; k++) texels[x * 4 + k] = (uint8_t) (clampf(rgba[k], 0.0f, 1.0f) * 255.0f + 0.5f);
    }

    flush(b);
    glBindTexture(GL_TEXTURE_2D, b->gradient_tex);
    b->bound_tex = b->gradient_tex;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, GLB_GRADIENT_W, 1, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    return row;
}

// ---------------------------------------------------------------------------
// primitives
// ---------------------------------------------------------------------------

static void draw_rrect(GlBackend *b, DlRect r, DlRadii rad, CssColor color) {
    if (!color_visible(color) || r.w <= 0.0f || r.h <= 0.0f) return;
    uint8_t rgba[4];
    color_premul(color, b->opacity_mul, rgba);
    GlbVertex t = vertex_template(b, MODE_RRECT, rgba);
    const float s = b->scale;
    set4(t.p0, rad.tl * s, rad.tr * s, rad.br * s, rad.bl * s);
    set4(t.p1, r.w * 0.5f * s, r.h * 0.5f * s, 0.0f, 0.0f);
    float xy[8];
    rect_corners(r, aa_pad(b), xy);   // AA band outside fractional edges
    emit_local_quad(b, &t, xy, r.x + r.w * 0.5f, r.y + r.h * 0.5f);
}

static float group_device_scale(const GlBackend *b);

// Texture of a DL_IMAGE drawn stretched over dst: vector sources (cropped
// uv or rotated/skewed) are rasterised at the device size of the whole image
// (dst covers the uv span of it).
static GLuint image_draw_texture(GlBackend *b, const DlItem *it) {
    const DlRect d = it->u.image.dst;
    const float su = fabsf(it->u.image.uv[2] - it->u.image.uv[0]), sv = fabsf(it->u.image.uv[3] - it->u.image.uv[1]);
    if (!it->u.image.vector || !b->image_resolver || d.w <= 0.0f || d.h <= 0.0f || su <= 1e-6f || sv <= 1e-6f)
        return it->u.image.tex;
    const float k = group_device_scale(b);
    const float w = roundf(d.w * k / su), h = roundf(d.h * k / sv);
    int tw = 0, th = 0;
    const GLuint tex = b->image_resolver(b->image_resolver_user, it->u.image.vector, it->u.image.nearest, w < 1 ? 1 : w,
                                         h < 1 ? 1 : h, 0.0f, 0.0f, 0.0f, 0.0f, &tw, &th);
    return tex ? tex : it->u.image.tex;
}

// Vector DL_IMAGE (SVG) under an axis-aligned transform with the whole image
// shown (uv 0..1): the resolver rasterises it at its exact target size and
// sub-pixel offset, and the quad covers whole target pixels texel for texel.
// Returns 0 when not applicable (draw_image then stretches `tex` over dst).
static int draw_vector_image(GlBackend *b, const DlItem *it, const uint8_t rgba[4]) {
    const DlRect d = it->u.image.dst;
    const float *uv = it->u.image.uv;
    if (!it->u.image.vector || !b->image_resolver || !xform_axis_aligned(b) || d.w <= 0.0f || d.h <= 0.0f) return 0;
    if (fabsf(uv[0]) > 1e-6f || fabsf(uv[1]) > 1e-6f || fabsf(uv[2] - 1.0f) > 1e-6f || fabsf(uv[3] - 1.0f) > 1e-6f) return 0;
    float r[4];
    target_rect(b, d, r);
    const float tw = r[2] - r[0], th = r[3] - r[1];
    if (tw <= 0.0f || th <= 0.0f) return 0;   // mirrored transforms: stretched path
    const float ix = floorf(r[0]), iy = floorf(r[1]);
    // the unsnapped object size at the same device scale: the SVG's own viewport (Blink)
    const float vw = it->u.image.fit_w > 0.0f ? it->u.image.fit_w * tw / d.w : 0.0f;
    const float vh = it->u.image.fit_h > 0.0f ? it->u.image.fit_h * th / d.h : 0.0f;
    int w = 0, h = 0;
    const GLuint tex = b->image_resolver(b->image_resolver_user, it->u.image.vector, it->u.image.nearest, tw, th, r[0] - ix,
                                         r[1] - iy, vw, vh, &w, &h);
    if (!tex || w <= 0 || h <= 0) return 0;
    // target pixels [ix, ix + w) x [iy, iy + h) back in local space
    const float sx = d.w / tw, sy = d.h / th;
    const DlRect q = dl_rect(d.x + (ix - r[0]) * sx, d.y + (iy - r[1]) * sy, (float) w * sx, (float) h * sy);
    const float full[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    batch_texture(b, tex, 0);
    GlbVertex t = vertex_template(b, MODE_IMAGE, rgba);
    t.p0[0] = it->u.image.premultiplied ? 0.0f : 1.0f;
    emit_textured_quad(b, &t, q, full);
    return 1;
}

static void draw_image(GlBackend *b, const DlItem *it) {
    const float op = it->u.image.opacity * b->opacity_mul;
    if (op <= 0.0f) return;
    GLuint tex = it->u.image.tex;
    if (it->u.image.lazy) tex = b->lazy_resolver ? b->lazy_resolver(b->lazy_resolver_user, it->u.image.lazy, it->u.image.nearest) : 0;
    if (!tex) return;
    const CssColor white = {255, 255, 255, 255, CSS_COLOR_RGBA};
    uint8_t rgba[4];
    color_premul(white, op, rgba);
    if (draw_vector_image(b, it, rgba)) return;
    batch_texture(b, it->u.image.lazy ? tex : image_draw_texture(b, it), it->u.image.nearest ? 1 : 0);
    GlbVertex t = vertex_template(b, MODE_IMAGE, rgba);
    t.p0[0] = it->u.image.premultiplied ? 0.0f : 1.0f;
    const DlRect d = it->u.image.dst;
    if (!xform_axis_aligned(b) || d.w <= 0.0f || d.h <= 0.0f) {
        emit_textured_quad(b, &t, d, it->u.image.uv);
        return;
    }
    // Fractional, anti-aliased edges: grow the quad by one target pixel,
    // extrapolate the texcoords and let the shader cover the exact rect (p2).
    const float pad = aa_pad(b);
    const float du = (it->u.image.uv[2] - it->u.image.uv[0]) / d.w, dv = (it->u.image.uv[3] - it->u.image.uv[1]) / d.h;
    const float uv[4] = {it->u.image.uv[0] - pad * du, it->u.image.uv[1] - pad * dv,
                         it->u.image.uv[2] + pad * du, it->u.image.uv[3] + pad * dv};
    t.p0[1] = 1.0f;
    target_rect(b, d, t.p2);
    emit_textured_quad(b, &t, dl_rect(d.x - pad, d.y - pad, d.w + 2.0f * pad, d.h + 2.0f * pad), uv);
}

static void draw_glyphs(GlBackend *b, const DlGlyphQuad *quads, int n, CssColor color, float dx, float dy) {
    if (!color_visible(color) || n <= 0 || !quads) return;
    uint8_t rgba[4];
    color_premul(color, b->opacity_mul, rgba);
    GlbVertex t = vertex_template(b, MODE_GLYPH, rgba);
    // Blink rounds the baseline to a whole device pixel after every
    // transform: round each quad's top once here, in final target space
    // (y_off is integral, so this is the baseline rounding).  x is chosen by
    // paint (Skia subpixel rule) and must not be rounded again.
    const int snap_y = xform_axis_aligned(b) && fabsf(b->xform.d * b->scale) > 1e-6f;
    for (int i = 0; i < n; i++) {
        const DlGlyphQuad *q = &quads[i];
        if (!q->tex || q->w <= 0.0f || q->h <= 0.0f) continue;
        DlRect r = dl_rect(q->x + dx, q->y + dy, q->w, q->h);
        if (snap_y) {
            float tx, ty;
            to_target(b, r.x, r.y, &tx, &ty);
            r.y += (floorf(ty + 0.5f) - ty) / (b->xform.d * b->scale);
        }
        batch_texture(b, q->tex, -1);
        emit_textured_quad(b, &t, r, q->uv);
    }
}

static void radial_radii(const CssGradient *g, DlRect box, float cx, float cy, float *rx, float *ry) {
    const float dl = fabsf(cx), dr = fabsf(box.w - cx), dt = fabsf(cy), db = fabsf(box.h - cy);
    const float closest_x = minf(dl, dr), farthest_x = maxf(dl, dr);
    const float closest_y = minf(dt, db), farthest_y = maxf(dt, db);
    const int circle = g->shape == CSS_RADIAL_CIRCLE;

    switch (g->extent) {
        case CSS_RADIAL_CLOSEST_SIDE:
            if (circle) *rx = *ry = minf(closest_x, closest_y);
            else { *rx = closest_x; *ry = closest_y; }
            break;
        case CSS_RADIAL_FARTHEST_SIDE:
            if (circle) *rx = *ry = maxf(farthest_x, farthest_y);
            else { *rx = farthest_x; *ry = farthest_y; }
            break;
        case CSS_RADIAL_CLOSEST_CORNER:
            if (circle) *rx = *ry = sqrtf(closest_x * closest_x + closest_y * closest_y);
            else {
                // same aspect as closest-side, scaled to pass through the closest corner
                const float k = closest_x > 0.0f ? closest_y / closest_x : 1.0f;
                *rx = sqrtf(closest_x * closest_x + (k > 0.0f ? closest_y * closest_y / (k * k) : 0.0f));
                *ry = *rx * k;
            }
            break;
        case CSS_RADIAL_FARTHEST_CORNER:
        default:
            if (circle) *rx = *ry = sqrtf(farthest_x * farthest_x + farthest_y * farthest_y);
            else {
                const float k = farthest_x > 0.0f ? farthest_y / farthest_x : 1.0f;
                *rx = sqrtf(farthest_x * farthest_x + (k > 0.0f ? farthest_y * farthest_y / (k * k) : 0.0f));
                *ry = *rx * k;
            }
            break;
    }
    if (*rx < 1e-3f) *rx = 1e-3f;
    if (*ry < 1e-3f) *ry = 1e-3f;
}

static void draw_gradient(GlBackend *b, const DlItem *it) {
    const CssGradient *g = &it->u.gradient.gradient;
    const DlRect rect = it->u.gradient.rect;
    DlRect box = it->u.gradient.box;
    if (box.w <= 0.0f || box.h <= 0.0f) box = rect;
    if (rect.w <= 0.0f || rect.h <= 0.0f || g->stop_count == 0) return;

    const float s = b->scale;
    const CssColor white = {255, 255, 255, 255, CSS_COLOR_RGBA};
    uint8_t rgba[4];
    color_premul(white, b->opacity_mul, rgba);
    GlbVertex t = vertex_template(b, MODE_GRADIENT, rgba);

    float len, cx, cy;
    if (g->kind == CSS_GRADIENT_RADIAL) {
        cx = css_len(g->cx, box.w);
        cy = css_len(g->cy, box.h);
        float rx, ry;
        radial_radii(g, box, cx, cy, &rx, &ry);
        len = rx;
        set4(t.p0, 1.0f, 1.0f / (rx * s), 1.0f / (ry * s), 0.0f);
    } else {
        const float a = g->angle_deg * 3.14159265358979f / 180.0f;
        const float dx = sinf(a), dy = -cosf(a);
        len = fabsf(box.w * dx) + fabsf(box.h * dy);
        if (len < 1e-3f) len = 1e-3f;
        cx = box.w * 0.5f;
        cy = box.h * 0.5f;
        set4(t.p0, 0.0f, dx, dy, 1.0f / (len * s));
    }

    const int row = gradient_row(b, g, len);
    set4(t.p1, cx * s, cy * s, ((float) row + 0.5f) / (float) GLB_GRADIENT_ROWS, 0.0f);
    batch_texture(b, b->gradient_tex, -1);

    // uv = (local - box origin) * scale; axis-aligned: AA edges at the exact rect (p2)
    float xy[8];
    float pad = 0.0f;
    if (xform_axis_aligned(b)) {
        pad = aa_pad(b);
        t.p1[3] = 1.0f;
        target_rect(b, rect, t.p2);
    }
    rect_corners(rect, pad, xy);
    emit_local_quad(b, &t, xy, box.x, box.y);
}

static float spread_radius(float r, float spread) {
    if (r <= 0.0f) return 0.0f;
    return maxf(0.0f, r + spread);
}

static void draw_box_shadow(GlBackend *b, const DlItem *it) {
    if (!color_visible(it->u.box_shadow.color)) return;

    const float s = b->scale;
    const float sigma = maxf(it->u.box_shadow.blur, 0.0f) * 0.5f;
    uint8_t rgba[4];
    color_premul(it->u.box_shadow.color, b->opacity_mul, rgba);

    if (!it->u.box_shadow.inset) {
        // Shadow rect: border box offset and spread. The border box is cut out.
        const DlRect box = it->u.box_shadow.rect;
        const DlRect srect = dl_rect(box.x + it->u.box_shadow.dx - it->u.box_shadow.spread, box.y + it->u.box_shadow.dy - it->u.box_shadow.spread,
                                     box.w + 2.0f * it->u.box_shadow.spread, box.h + 2.0f * it->u.box_shadow.spread);
        if (srect.w <= 0.0f || srect.h <= 0.0f) return;
        const DlRadii sr = dl_radii(spread_radius(it->u.box_shadow.radii.tl, it->u.box_shadow.spread), spread_radius(it->u.box_shadow.radii.tr, it->u.box_shadow.spread),
                                    spread_radius(it->u.box_shadow.radii.br, it->u.box_shadow.spread), spread_radius(it->u.box_shadow.radii.bl, it->u.box_shadow.spread));
        const float scx = srect.x + srect.w * 0.5f, scy = srect.y + srect.h * 0.5f;
        const float bcx = box.x + box.w * 0.5f, bcy = box.y + box.h * 0.5f;

        GlbVertex t = vertex_template(b, MODE_SHADOW, rgba);
        set4(t.p0, sr.tl * s, sr.tr * s, sr.br * s, sr.bl * s);
        set4(t.p1, srect.w * 0.5f * s, srect.h * 0.5f * s, sigma * s, -it->u.box_shadow.spread * s);
        set4(t.p2, (bcx - scx) * s, (bcy - scy) * s, box.w * 0.5f * s, box.h * 0.5f * s);

        float xy[8];
        rect_corners(srect, 3.0f * sigma + 1.0f, xy);
        emit_local_quad(b, &t, xy, scx, scy);
        return;
    }

    // Inset: padding box = rect - border widths; shadow rect = padding box
    // offset by (dx, dy) and shrunk by spread; coverage = 1 - shadow, clipped
    // to the padding box.
    const float *pad = it->u.box_shadow.inset_pad;
    const DlRect box = dl_rect(it->u.box_shadow.rect.x + pad[3], it->u.box_shadow.rect.y + pad[0],
                               it->u.box_shadow.rect.w - pad[1] - pad[3], it->u.box_shadow.rect.h - pad[0] - pad[2]);
    if (box.w <= 0.0f || box.h <= 0.0f) return;
    const DlRadii br = dl_radii(maxf(0.0f, it->u.box_shadow.radii.tl - maxf(pad[0], pad[3])), maxf(0.0f, it->u.box_shadow.radii.tr - maxf(pad[0], pad[1])),
                                maxf(0.0f, it->u.box_shadow.radii.br - maxf(pad[2], pad[1])), maxf(0.0f, it->u.box_shadow.radii.bl - maxf(pad[2], pad[3])));
    const DlRect srect = dl_rect(box.x + it->u.box_shadow.dx + it->u.box_shadow.spread, box.y + it->u.box_shadow.dy + it->u.box_shadow.spread,
                                 box.w - 2.0f * it->u.box_shadow.spread, box.h - 2.0f * it->u.box_shadow.spread);
    const DlRadii sr = dl_radii(maxf(0.0f, br.tl - it->u.box_shadow.spread), maxf(0.0f, br.tr - it->u.box_shadow.spread),
                                maxf(0.0f, br.br - it->u.box_shadow.spread), maxf(0.0f, br.bl - it->u.box_shadow.spread));
    const float scx = srect.x + srect.w * 0.5f, scy = srect.y + srect.h * 0.5f;
    const float bcx = box.x + box.w * 0.5f, bcy = box.y + box.h * 0.5f;

    GlbVertex t = vertex_template(b, MODE_SHADOW_INSET, rgba);
    set4(t.p0, sr.tl * s, sr.tr * s, sr.br * s, sr.bl * s);
    set4(t.p1, maxf(srect.w, 0.0f) * 0.5f * s, maxf(srect.h, 0.0f) * 0.5f * s, sigma * s, it->u.box_shadow.spread * s);
    set4(t.p2, (bcx - scx) * s, (bcy - scy) * s, box.w * 0.5f * s, box.h * 0.5f * s);

    float xy[8];
    rect_corners(box, aa_pad(b), xy);   // the shader clips to the box (p2) with AA
    emit_local_quad(b, &t, xy, scx, scy);
}

// Chrome (Skia) draws a uniform border whose corner radius equals its width (v10's .button: 4px solid,
// border-radius 4px) as a stroked circular rrect whose inner radius is exactly 0, and that stroke's
// inner edge is not anti-aliased: a pixel whose center lies inside the padding box gets no border,
// one whose center is outside keeps its area coverage. Measured in headless Chromium under #uiBase's
// scale(0.579) at 64 sub-pixel phases: radius = width 2/2, 4/4, 6/6 fit that rule to 0.03 per pixel
// (plain area coverage misses by up to 0.52), radius 0, 2, 3, 5 and 8 with a 4px border fit plain
// coverage to 0.03. It is what made spin-item's Equip border 2.0 device px at the bottom and the
// right where KN drew 2.32. Square borders and every other radius keep the anti-aliased inner edge.
static int border_hard_inner_edge(const DlItem *it) {
    const float w = it->u.border.width[0];
    const float rad = it->u.border.radii.tl;
    if (!(w > 0.0f) || !(rad > 0.0f) || fabsf(rad - w) > 1e-3f * w) return 0;
    for (int e = 0; e < 4; e++) {
        if (it->u.border.width[e] != w || it->u.border.style[e] != DL_BORDER_SOLID) return 0;
        const CssColor c = it->u.border.color[e], c0 = it->u.border.color[0];
        if (c.r != c0.r || c.g != c0.g || c.b != c0.b || c.a != c0.a) return 0;
    }
    const DlRadii ra = it->u.border.radii;
    return ra.tr == rad && ra.br == rad && ra.bl == rad;
}

static void draw_border(GlBackend *b, const DlItem *it) {
    const DlRect r = it->u.border.rect;
    if (r.w <= 0.0f || r.h <= 0.0f) return;

    const float s = b->scale;
    const float wt = maxf(it->u.border.width[0], 0.0f), wr = maxf(it->u.border.width[1], 0.0f);
    const float wb = maxf(it->u.border.width[2], 0.0f), wl = maxf(it->u.border.width[3], 0.0f);

    // Inner box corners, clamped so trapezoids never invert.
    float ix0 = minf(r.x + wl, r.x + r.w);
    float ix1 = maxf(r.x + r.w - wr, ix0);
    float iy0 = minf(r.y + wt, r.y + r.h);
    float iy1 = maxf(r.y + r.h - wb, iy0);
    {
        const float ip = aa_pad(b);
        if (ix1 - ix0 > 2.0f * ip && iy1 - iy0 > 2.0f * ip) { ix0 += ip; ix1 -= ip; iy0 += ip; iy1 -= ip; }
    }
    // Inner corner points pulled in by each corner's inner radius: with
    // rounded corners the curved part of the ring lies inside the inner box's
    // corner squares, which trapezoids ending at the straight inner edges would
    // leave uncovered (the background showed through, e.g. round swatches).
    const DlRadii orad = it->u.border.radii;
    const float rtl = maxf(0.0f, orad.tl - minf(wt, wl)), rtr = maxf(0.0f, orad.tr - minf(wt, wr));
    const float rbr = maxf(0.0f, orad.br - minf(wb, wr)), rbl = maxf(0.0f, orad.bl - minf(wb, wl));
    float tlx = ix0 + rtl, tly = iy0 + rtl, trx = ix1 - rtr, try_ = iy0 + rtr;
    float brx = ix1 - rbr, bry = iy1 - rbr, blx = ix0 + rbl, bly = iy1 - rbl;
    const float mx = (ix0 + ix1) * 0.5f, my = (iy0 + iy1) * 0.5f;
    if (tlx > trx) { tlx = trx = mx; }
    if (blx > brx) { blx = brx = mx; }
    if (tly > bly) { tly = bly = my; }
    if (try_ > bry) { try_ = bry = my; }
    // Outer corners grow and inner corners shrink by one target pixel along
    // the shared diagonals, so the SDF AA reaches fractional edges without
    // adjacent edge trapezoids overlapping.
    const float pad = aa_pad(b);
    const float ox0 = r.x - pad, oy0 = r.y - pad, ox1 = r.x + r.w + pad, oy1 = r.y + r.h + pad;

    const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    const float edge_len[4] = {r.w, r.h, r.w, r.h};
    const int hard_inner = border_hard_inner_edge(it);

    for (int e = 0; e < 4; e++) {
        const float w = it->u.border.width[e];
        if (w <= 0.0f || it->u.border.style[e] == DL_BORDER_NONE || !color_visible(it->u.border.color[e])) continue;

        float period = 0.0f;
        if (it->u.border.style[e] == DL_BORDER_DASHED || it->u.border.style[e] == DL_BORDER_DOTTED) {
            const float base = it->u.border.style[e] == DL_BORDER_DASHED ? 5.0f * w : 2.0f * w;
            float n = floorf(edge_len[e] / base + 0.5f);
            if (n < 1.0f) n = 1.0f;
            period = edge_len[e] / n;
        }

        uint8_t rgba[4];
        color_premul(it->u.border.color[e], b->opacity_mul, rgba);
        GlbVertex t = vertex_template(b, MODE_BORDER, rgba);
        set4(t.p0, it->u.border.radii.tl * s, it->u.border.radii.tr * s, it->u.border.radii.br * s, it->u.border.radii.bl * s);
        set4(t.p1, r.w * 0.5f * s, r.h * 0.5f * s, (float) it->u.border.style[e] + 4.0f * (float) e + (hard_inner ? 16.0f : 0.0f),
             period * s);
        set4(t.p2, wt * s, wr * s, wb * s, wl * s);

        float xy[8];
        switch (e) {
            case DL_EDGE_TOP:    xy[0] = ox0; xy[1] = oy0; xy[2] = ox1; xy[3] = oy0; xy[4] = trx; xy[5] = try_; xy[6] = tlx; xy[7] = tly; break;
            case DL_EDGE_RIGHT:  xy[0] = ox1; xy[1] = oy0; xy[2] = ox1; xy[3] = oy1; xy[4] = brx; xy[5] = bry; xy[6] = trx; xy[7] = try_; break;
            case DL_EDGE_BOTTOM: xy[0] = ox1; xy[1] = oy1; xy[2] = ox0; xy[3] = oy1; xy[4] = blx; xy[5] = bly; xy[6] = brx; xy[7] = bry; break;
            default:             xy[0] = ox0; xy[1] = oy1; xy[2] = ox0; xy[3] = oy0; xy[4] = tlx; xy[5] = tly; xy[6] = blx; xy[7] = bly; break;
        }
        emit_local_quad(b, &t, xy, cx, cy);
    }
}

// ---------------------------------------------------------------------------
// polygon fill (device space) for stencil clip-paths
// ---------------------------------------------------------------------------

typedef struct { float x0, y0, x1, y1; int dir; } PolyEdge; // y0 < y1; dir +1 downwards in the source order

static int float_cmp(const void *a, const void *b) {
    const float x = *(const float *) a, y = *(const float *) b;
    return x < y ? -1 : x > y;
}

typedef struct { float xm, xa, xb; int dir; } SlabEdge;

static int slab_cmp(const void *a, const void *b) {
    const float x = ((const SlabEdge *) a)->xm, y = ((const SlabEdge *) b)->xm;
    return x < y ? -1 : x > y;
}

static float edge_x(const PolyEdge *e, const float y) {
    return e->x0 + (e->x1 - e->x0) * (y - e->y0) / (e->y1 - e->y0);
}

// Emits the inside of a device-space polygon (any shape: concave, self-intersecting, several rings
// drawn as one path, as Krunker Strike's clip-path frames are) under the nonzero or evenodd rule as
// disjoint trapezoids: the y range is cut at every vertex and edge crossing, and in each slab the
// edges are ordered by x and the winding walked. Exact, and no pixel is covered twice (the stencil
// clip counts coverage).
static void emit_polygon(GlBackend *b, const float *pts, const int n, const int evenodd) {
    if (n < 3) return;
    PolyEdge edges[GLB_MAX_POLY];
    int ne = 0;
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        float x0 = pts[i * 2], y0 = pts[i * 2 + 1], x1 = pts[j * 2], y1 = pts[j * 2 + 1];
        if (y0 == y1) continue;
        int dir = 1;
        if (y0 > y1) {
            float t = x0; x0 = x1; x1 = t;
            t = y0; y0 = y1; y1 = t;
            dir = -1;
        }
        edges[ne++] = (PolyEdge) {x0, y0, x1, y1, dir};
    }
    if (ne < 2) return;
    // slab boundaries: the vertices and the edge crossings
    const int cap_y = n + ne * (ne - 1) / 2;
    float ys_stack[256];
    float *ys = cap_y <= 256 ? ys_stack : malloc((size_t) cap_y * sizeof *ys);
    SlabEdge slab[GLB_MAX_POLY];
    if (!ys) return;
    int ny = 0;
    for (int i = 0; i < n; i++) ys[ny++] = pts[i * 2 + 1];
    for (int i = 0; i < ne; i++) {
        for (int j = i + 1; j < ne; j++) {
            const PolyEdge *a = &edges[i], *c = &edges[j];
            const float lo = fmaxf(a->y0, c->y0), hi = fminf(a->y1, c->y1);
            if (!(hi > lo)) continue;
            const float da = edge_x(a, lo) - edge_x(c, lo), db = edge_x(a, hi) - edge_x(c, hi);
            if ((da < 0.0f && db > 0.0f) || (da > 0.0f && db < 0.0f)) ys[ny++] = lo + (hi - lo) * da / (da - db);
        }
    }
    qsort(ys, (size_t) ny, sizeof *ys, float_cmp);
    const uint8_t white[4] = {255, 255, 255, 255};
    const GlbVertex t = vertex_template(b, MODE_SOLID, white);
    for (int k = 0; k + 1 < ny; k++) {
        const float ya = ys[k], yb = ys[k + 1];
        if (!(yb - ya > 1e-4f)) continue;
        const float ym = (ya + yb) * 0.5f;
        int ns = 0;
        for (int i = 0; i < ne; i++) {
            const PolyEdge *e = &edges[i];
            if (e->y0 <= ym && e->y1 > ym) slab[ns++] = (SlabEdge) {edge_x(e, ym), edge_x(e, ya), edge_x(e, yb), e->dir};
        }
        qsort(slab, (size_t) ns, sizeof *slab, slab_cmp);
        int w = 0, left = -1;
        for (int i = 0; i < ns; i++) {
            const int was = evenodd ? (w & 1) : w != 0;
            w += evenodd ? 1 : slab[i].dir;
            const int now = evenodd ? (w & 1) : w != 0;
            if (!was && now) left = i;
            if (was && !now && left >= 0) {
                if (reserve(b, 4, 6)) break;
                const uint32_t base = (uint32_t) b->nv;
                const float q[4][2] = {{slab[left].xa, ya}, {slab[i].xa, ya}, {slab[i].xb, yb}, {slab[left].xb, yb}};
                for (int v = 0; v < 4; v++) {
                    GlbVertex vx = t;
                    vx.x = q[v][0];
                    vx.y = q[v][1];
                    b->verts[b->nv++] = vx;
                }
                static const uint32_t quad[6] = {0, 1, 2, 0, 2, 3};
                for (int v = 0; v < 6; v++) b->idx[b->ni++] = base + quad[v];
                left = -1;
            }
        }
    }
    if (ys != ys_stack) free(ys);
}

// ---------------------------------------------------------------------------
// clips
// ---------------------------------------------------------------------------

static void emit_clip_shape(GlBackend *b, const ClipFrame *f) {
    if (f->shape_poly) {
        emit_polygon(b, f->pts, f->n_pts, f->evenodd);
        return;
    }
    const Mat2D saved = b->xform;
    b->xform = f->xform;
    const CssColor white = {255, 255, 255, 255, CSS_COLOR_RGBA};
    const float saved_op = b->opacity_mul;
    b->opacity_mul = 1.0f;
    draw_rrect(b, f->rect, f->radii, white);
    b->opacity_mul = saved_op;
    b->xform = saved;
}

// Draws the frame's shape into the stencil buffer, incrementing where it passes
// the current test, then raises the reference.
// Stencil clips count up from 0 (clip.stencil_ref), so the window target's stencil must start at
// 0. Nothing else in the client writes or clears it (the scene clears colour + depth only) and
// its initial contents are undefined: on NVIDIA it is non-zero (llvmpipe happens to start at 0),
// which failed the GL_EQUAL 0 test of the first stencil clip and dropped everything inside nested
// rounded clips (class cards, attachment/reticle previews). Every stencil test of a frame follows
// a stencil_push on the same target (stencil_ref > 0 is only ever set there; offscreen entries
// clear their own in begin_offscreen), so clearing the whole window stencil before the frame's
// first push on it gives the same values as clearing it in glb_begin. The scissor is off for
// the clear (glClear honours it) and put back after.
static void window_stencil_clear(GlBackend *b) {
    if (b->target.entry >= 0 || b->window_stencil_clean) return;
    b->window_stencil_clean = 1;
    if (b->gl_scissor_on) glDisable(GL_SCISSOR_TEST);
    glStencilMask(0xFF);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    if (b->gl_scissor_on) glEnable(GL_SCISSOR_TEST);
}

static void stencil_push(GlBackend *b, ClipFrame *f) {
    flush(b);
    window_stencil_clear(b);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_EQUAL, b->clip.stencil_ref, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
    set_stencil_pass(b, 1);
    emit_clip_shape(b, f);
    set_stencil_pass(b, 0);
    b->clip.stencil_ref++;
    f->stencil = 1;
    b->gl_stencil_ref = -1;
    apply_stencil(b);
}

static void stencil_pop(GlBackend *b, const ClipFrame *f) {
    flush(b);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_EQUAL, b->clip.stencil_ref, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_DECR);
    set_stencil_pass(b, 1);
    emit_clip_shape(b, f);
    set_stencil_pass(b, 0);
    b->clip.stencil_ref--;
    b->gl_stencil_ref = -1;
    apply_stencil(b);
}

static ClipFrame *clip_frame_begin(GlBackend *b) {
    if (b->n_clips == GLB_MAX_CLIPS) return NULL;
    ClipFrame *f = &b->clips[b->n_clips++];
    memset(f, 0, sizeof(*f));
    f->saved = b->clip;
    f->saved_xform = b->xform;
    f->saved_n_xform = b->n_xform;
    return f;
}

static int radii_uniform(DlRadii r) {
    return fabsf(r.tl - r.tr) < 1e-4f && fabsf(r.tl - r.br) < 1e-4f && fabsf(r.tl - r.bl) < 1e-4f;
}

static int radii_zero(DlRadii r) {
    return r.tl <= 0.0f && r.tr <= 0.0f && r.br <= 0.0f && r.bl <= 0.0f;
}

static void push_clip_rrect(GlBackend *b, DlRect rect, DlRadii radii) {
    ClipFrame *f = clip_frame_begin(b);
    if (!f) return;
    f->rect = rect;
    f->radii = radii;
    f->xform = b->xform;

    float bounds[4];
    local_rect_bounds(b, rect, bounds);

    if (mat_axis_aligned(&b->xform)) {
        intersect_scissor(b, bounds);
        apply_scissor(b);
        if (radii_zero(radii)) return;
        if (radii_uniform(radii) && mat_uniform_scale(&b->xform) && !b->clip.shader_clip_on) {
            b->clip.shader_clip_on = 1;
            memcpy(b->clip.shader_clip, bounds, sizeof(bounds));
            b->clip.shader_clip_r = radii.tl * b->xform.a * b->scale;
            return;
        }
    } else {
        intersect_scissor(b, bounds);
        apply_scissor(b);
    }
    stencil_push(b, f);
}

// The polygon (target px) as an edge list for html_ui.frag: zero-length edges dropped and
// coincident opposite edges (the bridge between two rings of one path, drawn there and back)
// removed in pairs: they cancel in the winding and are no boundary to anti-alias.  0 when the
// edges do not fit (the stencil takes the clip).
static int poly_clip_edges(const float *pts, const int n, float *out, int *out_n) {
    float e[GLB_MAX_POLY][4];
    int ne = 0;
    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        if (pts[i * 2] == pts[j * 2] && pts[i * 2 + 1] == pts[j * 2 + 1]) continue;
        e[ne][0] = pts[i * 2]; e[ne][1] = pts[i * 2 + 1]; e[ne][2] = pts[j * 2]; e[ne][3] = pts[j * 2 + 1];
        ne++;
    }
    char dead[GLB_MAX_POLY] = {0};
    for (int i = 0; i < ne; i++) {
        for (int j = i + 1; j < ne && !dead[i]; j++) {
            if (dead[j]) continue;
            if (fabsf(e[i][0] - e[j][2]) < 1e-3f && fabsf(e[i][1] - e[j][3]) < 1e-3f &&
                fabsf(e[i][2] - e[j][0]) < 1e-3f && fabsf(e[i][3] - e[j][1]) < 1e-3f) dead[i] = dead[j] = 1;
        }
    }
    int k = 0;
    for (int i = 0; i < ne; i++) {
        if (dead[i]) continue;
        if (k == GLB_POLY_EDGES) return 0;
        memcpy(out + k * 4, e[i], sizeof e[i]);
        k++;
    }
    if (k < 2) return 0;
    *out_n = k;
    return 1;
}

static void push_clip_poly(GlBackend *b, const float *pts, int n, const int evenodd) {
    ClipFrame *f = clip_frame_begin(b);
    if (!f) return;
    if (n > GLB_MAX_POLY) n = GLB_MAX_POLY;
    f->shape_poly = 1;
    f->evenodd = evenodd;
    f->n_pts = n;
    float bounds[4] = {1e30f, 1e30f, -1e30f, -1e30f};
    for (int i = 0; i < n; i++) {
        float tx, ty;
        to_target(b, pts[i * 2], pts[i * 2 + 1], &tx, &ty);
        f->pts[i * 2] = tx;
        f->pts[i * 2 + 1] = ty;
        bounds[0] = minf(bounds[0], tx); bounds[1] = minf(bounds[1], ty);
        bounds[2] = maxf(bounds[2], tx); bounds[3] = maxf(bounds[3], ty);
    }
    if (n < 3) {
        const float empty[4] = {0, 0, 0, 0};
        intersect_scissor(b, empty);
        apply_scissor(b);
        return;
    }
    // The outermost polygon clip is drawn by the shader, anti-aliased like Chrome's (Skia) clip
    // paths; one nested in it (rare), or a program without u_poly_* (an older html_ui.frag),
    // falls back to the stencil, aliased.
    static float edges[GLB_POLY_EDGES * 4];
    int ne = 0;
    if (b->loc_poly_edges >= 0 && !b->clip.poly_n && !b->stencil_pass && poly_clip_edges(f->pts, n, edges, &ne)) {
        flush(b);                                   // what is queued was clipped without it
        memcpy(b->clip.poly, edges, (size_t) ne * 4 * sizeof(float));
        b->clip.poly_n = ne;
        b->clip.poly_evenodd = evenodd;
        const float aa[4] = {floorf(bounds[0]) - 1.0f, floorf(bounds[1]) - 1.0f, ceilf(bounds[2]) + 1.0f, ceilf(bounds[3]) + 1.0f};
        intersect_scissor(b, aa);
        apply_scissor(b);
        return;
    }
    intersect_scissor(b, bounds);
    apply_scissor(b);
    stencil_push(b, f);
}

static void pop_clip(GlBackend *b) {
    if (!b->n_clips) return;
    ClipFrame *f = &b->clips[--b->n_clips];
    if (b->clip.poly_n != f->saved.poly_n) flush(b);   // queued draws still carry this polygon
    if (f->stencil) stencil_pop(b, f);
    b->clip = f->saved;
    b->xform = f->saved_xform;
    b->n_xform = f->saved_n_xform;
    apply_scissor(b);
    apply_stencil(b);
}

// ---------------------------------------------------------------------------
// groups
// ---------------------------------------------------------------------------

static int item_is_primitive(DlOp op) {
    return op == DL_RECT || op == DL_RRECT || op == DL_BORDER || op == DL_IMAGE || op == DL_GRADIENT ||
           op == DL_GLYPHS || op == DL_BOX_SHADOW || op == DL_TEXT_SHADOW;
}

// Returns 1 if the group starting at `start` holds at most one primitive.
static int group_has_at_most_one_prim(const DisplayList *list, int start) {
    int depth = 0, prims = 0;
    for (int i = start; i < list->n; i++) {
        const DlOp op = list->items[i].op;
        if (op == DL_PUSH_GROUP) depth++;
        else if (op == DL_POP_GROUP && --depth == 0) return 1;
        else if (item_is_primitive(op) && ++prims > 1) return 0;
    }
    return 1;
}

// Clear margin (px) beyond content bounds needed by any drop-shadow blur in filters[from_idx..].
static int drop_shadow_clear_margin(const DlGroup *g, int from_idx, float k) {
    int margin = 2;
    for (int i = from_idx; i < g->n_filters && i < CSS_MAX_FILTER_OPS; i++) {
        if (g->filters[i].kind != CSS_FILTER_DROP_SHADOW) continue;
        const int m = (int) ceilf(maxf(g->filters[i].shadow.blur, 0.0f) * k) + 2;
        if (m > margin) margin = m;
    }
    return margin;
}


// Color matrix (rgba, column-major mat4 + offset) for the group's filters,
// per CSS Filter Effects Module Level 1.
static void filter_matrix(const DlGroup *g, float m[16], float off[4]) {
    float cur[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    float cur_off[4] = {0, 0, 0, 0};

    for (int i = 0; i < g->n_filters && i < CSS_MAX_FILTER_OPS; i++) {
        const CssFilterOp *f = &g->filters[i];
        float k[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
        float k_off[4] = {0, 0, 0, 0};
        const float a = f->amount;
        float s;
        switch (f->kind) {
            case CSS_FILTER_GRAYSCALE:
                s = 1.0f - clampf(a, 0.0f, 1.0f);
                k[0][0] = 0.2126f + 0.7874f * s; k[0][1] = 0.7152f - 0.7152f * s; k[0][2] = 0.0722f - 0.0722f * s;
                k[1][0] = 0.2126f - 0.2126f * s; k[1][1] = 0.7152f + 0.2848f * s; k[1][2] = 0.0722f - 0.0722f * s;
                k[2][0] = 0.2126f - 0.2126f * s; k[2][1] = 0.7152f - 0.7152f * s; k[2][2] = 0.0722f + 0.9278f * s;
                break;
            case CSS_FILTER_SEPIA:
                s = 1.0f - clampf(a, 0.0f, 1.0f);
                k[0][0] = 0.393f + 0.607f * s; k[0][1] = 0.769f - 0.769f * s; k[0][2] = 0.189f - 0.189f * s;
                k[1][0] = 0.349f - 0.349f * s; k[1][1] = 0.686f + 0.314f * s; k[1][2] = 0.168f - 0.168f * s;
                k[2][0] = 0.272f - 0.272f * s; k[2][1] = 0.534f - 0.534f * s; k[2][2] = 0.131f + 0.869f * s;
                break;
            case CSS_FILTER_SATURATE:
                s = maxf(a, 0.0f);
                k[0][0] = 0.213f + 0.787f * s; k[0][1] = 0.715f - 0.715f * s; k[0][2] = 0.072f - 0.072f * s;
                k[1][0] = 0.213f - 0.213f * s; k[1][1] = 0.715f + 0.285f * s; k[1][2] = 0.072f - 0.072f * s;
                k[2][0] = 0.213f - 0.213f * s; k[2][1] = 0.715f - 0.715f * s; k[2][2] = 0.072f + 0.928f * s;
                break;
            case CSS_FILTER_HUE_ROTATE: {
                const float rad = a * 3.14159265358979f / 180.0f, c = cosf(rad), sn = sinf(rad);
                k[0][0] = 0.213f + c * 0.787f - sn * 0.213f; k[0][1] = 0.715f - c * 0.715f - sn * 0.715f; k[0][2] = 0.072f - c * 0.072f + sn * 0.928f;
                k[1][0] = 0.213f - c * 0.213f + sn * 0.143f; k[1][1] = 0.715f + c * 0.285f + sn * 0.140f; k[1][2] = 0.072f - c * 0.072f - sn * 0.283f;
                k[2][0] = 0.213f - c * 0.213f - sn * 0.787f; k[2][1] = 0.715f - c * 0.715f + sn * 0.715f; k[2][2] = 0.072f + c * 0.928f + sn * 0.072f;
                break;
            }
            case CSS_FILTER_BRIGHTNESS:
                k[0][0] = k[1][1] = k[2][2] = maxf(a, 0.0f);
                break;
            case CSS_FILTER_CONTRAST:
                k[0][0] = k[1][1] = k[2][2] = maxf(a, 0.0f);
                k_off[0] = k_off[1] = k_off[2] = 0.5f - 0.5f * maxf(a, 0.0f);
                break;
            case CSS_FILTER_INVERT:
                s = clampf(a, 0.0f, 1.0f);
                k[0][0] = k[1][1] = k[2][2] = 1.0f - 2.0f * s;
                k_off[0] = k_off[1] = k_off[2] = s;
                break;
            case CSS_FILTER_OPACITY:
                k[3][3] = clampf(a, 0.0f, 1.0f);
                break;
            default:
                continue;   // drop-shadow and blur are passes of their own (filter_chain)
        }
        // cur = k * cur ; off = k * off + k_off
        float next[4][4], next_off[4];
        for (int r = 0; r < 4; r++) {
            next_off[r] = k_off[r];
            for (int c = 0; c < 4; c++) {
                float v = 0.0f;
                for (int t = 0; t < 4; t++) v += k[r][t] * cur[t][c];
                next[r][c] = v;
                next_off[r] += k[r][c] * cur_off[c];
            }
        }
        memcpy(cur, next, sizeof(cur));
        memcpy(cur_off, next_off, sizeof(cur_off));
    }
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) m[c * 4 + r] = cur[r][c];
    memcpy(off, cur_off, sizeof(float) * 4);
}

static float group_device_scale(const GlBackend *b);

static void push_group(GlBackend *b, const DisplayList *list, int index) {
    const DlGroup *g = &list->items[index].u.group;
    if (b->n_groups == GLB_MAX_GROUPS) {
        b->skip_depth = 1;      // too deep: drop the content rather than mis-nest
        return;
    }
    GroupFrame *f = &b->groups[b->n_groups++];
    memset(f, 0, sizeof(*f));
    f->group = *g;
    f->opacity = clampf(g->opacity, 0.0f, 1.0f);
    f->entry = -1;

    f->mask_entry = -1;

    if (g->n_filters == 0 && !g->masked && !g->projective && g->blend == CSS_BLEND_NORMAL &&
        group_has_at_most_one_prim(list, index)) {
        f->fast = 1;
        b->opacity_mul *= f->opacity;
        return;
    }

    // Room for every drop-shadow / blur of the chain (each one offsets/blurs
    // the result of the previous one, so the extents add up).
    float pad = 0.0f;
    {
        const float k = group_device_scale(b);
        for (int i = 0; i < g->n_filters && i < CSS_MAX_FILTER_OPS; i++) {
            const CssFilterOp *ds = &g->filters[i];
            if (ds->kind == CSS_FILTER_BLUR) pad += 3.0f * maxf(ds->amount, 0.0f) * k;
            if (ds->kind != CSS_FILTER_DROP_SHADOW) continue;
            pad += ds->shadow.blur * 1.5f * k + maxf(fabsf(ds->shadow.x), fabsf(ds->shadow.y)) * k;
        }
        if (pad > 0.0f) pad = ceilf(pad + 1.0f);
    }

    if (g->projective) {
        // Perspective: the content renders untransformed at the enclosing
        // device scale (local px * pk = entry px), the homography maps it at pop.
        float pk = group_device_scale(b);
        DlRect r = g->rect;
        {   // + a transparent 2 px rim: the mesh's bilinear edge is its anti-aliasing
            const float e = (pad + 2.0f) / pk;
            r = dl_rect(r.x - e, r.y - e, r.w + 2.0f * e, r.h + 2.0f * e);
        }
        if (r.w * pk > GLB_PROJ_MAX) pk = GLB_PROJ_MAX / r.w;
        if (r.h * pk > GLB_PROJ_MAX) pk = GLB_PROJ_MAX / r.h;
        const int pw = (int) ceilf(r.w * pk), ph = (int) ceilf(r.h * pk);
        const int entry = pw > 0 && ph > 0 && f->opacity > 0.0f ? fbo_acquire(b, pw, ph) : -1;
        if (entry < 0) {
            f->skip = 1;
            b->skip_depth = 1;
            return;
        }
        f->entry = entry;
        f->bw = (float) pw; f->bh = (float) ph;
        f->pk = pk;
        f->prect = r;
        f->saved_target = b->target;
        f->saved_clip = b->clip;
        f->saved_xform = b->xform;
        f->saved_n_xform = b->n_xform;
        f->ox = r.x * pk;
        f->oy = r.y * pk;
        const Mat2D content = {pk / b->scale, 0.0f, 0.0f, pk / b->scale, 0.0f, 0.0f};
        b->xform = content;
        begin_offscreen_ex(b, entry, f->ox, f->oy, pw, ph, drop_shadow_clear_margin(g, 0, pk), 1);
        return;
    }

    float bounds[4];
    local_rect_bounds(b, g->rect, bounds);
    bounds[0] = floorf(bounds[0]) - pad; bounds[1] = floorf(bounds[1]) - pad;
    bounds[2] = ceilf(bounds[2]) + pad;  bounds[3] = ceilf(bounds[3]) + pad;

    // Clamp to what can end up visible: the current scissor (or target) grown by the shadow pad.
    float limit[4] = {-pad, -pad, (float) b->target.w + pad, (float) b->target.h + pad};
    if (b->clip.scissor_on) {
        limit[0] = b->clip.scissor[0] - pad; limit[1] = b->clip.scissor[1] - pad;
        limit[2] = b->clip.scissor[2] + pad; limit[3] = b->clip.scissor[3] + pad;
    }
    bounds[0] = maxf(bounds[0], limit[0]); bounds[1] = maxf(bounds[1], limit[1]);
    bounds[2] = minf(bounds[2], limit[2]); bounds[3] = minf(bounds[3], limit[3]);

    const int bw = (int) ceilf(bounds[2] - bounds[0]);
    const int bh = (int) ceilf(bounds[3] - bounds[1]);
    if (bw <= 0 || bh <= 0 || f->opacity <= 0.0f) {
        f->skip = 1;
        b->skip_depth = 1;
        return;
    }

    const int entry = fbo_acquire(b, bw, bh);
    if (entry < 0) {
        f->skip = 1;
        b->skip_depth = 1;
        return;
    }

    f->entry = entry;
    f->bx = bounds[0]; f->by = bounds[1];
    f->bw = (float) bw; f->bh = (float) bh;
    f->saved_target = b->target;
    f->saved_clip = b->clip;
    f->saved_xform = b->xform;
    f->saved_n_xform = b->n_xform;
    f->ox = b->target.ox + f->bx;
    f->oy = b->target.oy + f->by;

    begin_offscreen_ex(b, entry, f->ox, f->oy, bw, bh, drop_shadow_clear_margin(g, 0, group_device_scale(b)), 1);
}

// DL_MASK_BEGIN: the rest of the innermost group draws its mask, into a
// second entry with the content's size and origin.
static void begin_mask(GlBackend *b) {
    if (!b->n_groups) return;
    GroupFrame *f = &b->groups[b->n_groups - 1];
    if (f->fast || f->skip || f->in_mask || !f->group.masked) return;
    flush(b);
    f->in_mask = 1;
    f->mask_entry = fbo_acquire(b, (int) f->bw, (int) f->bh);
    if (f->mask_entry < 0) {
        b->skip_depth = 1;      // no room: drop the mask items, composite unmasked
        return;
    }
    begin_offscreen_ex(b, f->mask_entry, f->ox, f->oy, (int) f->bw, (int) f->bh, 2, 1);
}

// Device px per CSS px in the group's local space (device scale x transform).
static float group_device_scale(const GlBackend *b) {
    const float k = sqrtf(fabsf(b->xform.a * b->xform.d - b->xform.b * b->xform.c)) * b->scale;
    return k > 1e-6f ? k : b->scale;
}

static void set_group_uniforms(GlBackend *b, const float m[16], const float off[4], float opacity) {
    flush(b);
    glUniformMatrix4fv(b->loc_cm, 1, GL_FALSE, m);
    glUniform4fv(b->loc_cm_offset, 1, off);
    glUniform1f(b->loc_opacity, opacity);
}

// Color matrix of filters [i0, i1) of the group (drop-shadows excluded).
static void filter_matrix_range(const DlGroup *g, int i0, int i1, float m[16], float off[4]) {
    DlGroup sub = *g;
    sub.n_filters = 0;
    for (int i = i0; i < i1 && i < CSS_MAX_FILTER_OPS; i++)
        if (g->filters[i].kind != CSS_FILTER_DROP_SHADOW) sub.filters[sub.n_filters++] = g->filters[i];
    filter_matrix(&sub, m, off);
}

// One filter pass: src (bw x bh pool entry) -> new entry.  Returns the new
// entry and releases src, or returns src unchanged when out of FBOs.
static int filter_pass_matrix(GlBackend *b, int src, int bw, int bh, const DlGroup *g, int i0, int i1, int clear_margin) {
    float m[16], off[4], uv[4];
    filter_matrix_range(g, i0, i1, m, off);
    const Target st = b->target;
    const ClipState sc = b->clip;
    const int dst = fbo_acquire(b, bw, bh);
    if (dst < 0) return src;
    begin_offscreen_ex(b, dst, 0.0f, 0.0f, bw, bh, clear_margin, 0);
    set_group_uniforms(b, m, off, 1.0f);
    const uint8_t white[4] = {255, 255, 255, 255};
    batch_texture(b, b->fbos[src].tex, -1);
    GlbVertex t = vertex_template(b, MODE_GROUP, white);
    entry_uv(b, src, (float) bw, (float) bh, uv);
    emit_target_quad(b, &t, 0.0f, 0.0f, (float) bw, (float) bh, uv);
    flush(b);
    restore_target(b, &st, &sc);
    fbo_release(b, src);
    return dst;
}

// drop-shadow(dx dy blur color) applied to src: tinted (blurred) copy at the
// offset, src over it.  blur 0 -> plain offset + tint (no Gaussian pass).
static int filter_pass_drop_shadow(GlBackend *b, int src, int bw, int bh, const CssFilterOp *ds, float k, int clear_margin) {
    if (!color_visible(ds->shadow.color)) return src;
    float uv[4];
    int shadow = src;
    if (ds->shadow.blur > 0.0f) {
        shadow = blur_entry(b, src, bw, bh, ds->shadow.blur * 0.5f * k);
        if (shadow < 0) shadow = src;
    }
    const Target st = b->target;
    const ClipState sc = b->clip;
    const int dst = fbo_acquire(b, bw, bh);
    if (dst < 0) {
        if (shadow != src) fbo_release(b, shadow);
        return src;
    }
    begin_offscreen_ex(b, dst, 0.0f, 0.0f, bw, bh, clear_margin, 0);
    static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float zero[4] = {0, 0, 0, 0};
    set_group_uniforms(b, ident, zero, 1.0f);

    uint8_t rgba[4];
    color_premul(ds->shadow.color, 1.0f, rgba);
    batch_texture(b, b->fbos[shadow].tex, -1);
    GlbVertex ts = vertex_template(b, MODE_GROUP, rgba);
    ts.p0[0] = 1.0f;
    entry_uv(b, shadow, (float) bw, (float) bh, uv);
    emit_target_quad(b, &ts, ds->shadow.x * k, ds->shadow.y * k, (float) bw, (float) bh, uv);

    const uint8_t white[4] = {255, 255, 255, 255};
    batch_texture(b, b->fbos[src].tex, -1);
    GlbVertex tc = vertex_template(b, MODE_GROUP, white);
    entry_uv(b, src, (float) bw, (float) bh, uv);
    emit_target_quad(b, &tc, 0.0f, 0.0f, (float) bw, (float) bh, uv);
    flush(b);
    restore_target(b, &st, &sc);
    if (shadow != src) fbo_release(b, shadow);
    fbo_release(b, src);
    return dst;
}

// blur(): src -> a blurred copy (src released); src unchanged when it fails.
static int filter_pass_blur(GlBackend *b, int src, int bw, int bh, float sigma) {
    const int dst = blur_entry_hq(b, src, bw, bh, sigma);
    if (dst < 0) return src;
    fbo_release(b, src);
    return dst;
}

// Applies a filter chain to entry `cur` (content bw x bh): runs of color
// matrix filters fold into one pass, drop-shadow and blur are passes of their
// own. The last matrix run [*seg_out, n) is left for the caller's composite.
static int filter_chain(GlBackend *b, int cur, int bw, int bh, const DlGroup *g, float k, int *seg_out) {
    int seg = 0;
    for (int i = 0; i < g->n_filters && i < CSS_MAX_FILTER_OPS; i++) {
        const uint8_t kind = g->filters[i].kind;
        if (kind != CSS_FILTER_DROP_SHADOW && kind != CSS_FILTER_BLUR) continue;
        if (i > seg) cur = filter_pass_matrix(b, cur, bw, bh, g, seg, i, drop_shadow_clear_margin(g, i, k));
        if (kind == CSS_FILTER_DROP_SHADOW) cur = filter_pass_drop_shadow(b, cur, bw, bh, &g->filters[i], k, drop_shadow_clear_margin(g, i + 1, k));
        else if (g->filters[i].amount > 0.0f) cur = filter_pass_blur(b, cur, bw, bh, g->filters[i].amount * k);
        seg = i + 1;
    }
    *seg_out = seg;
    return cur;
}

// Draws a projective group's entry through its homography as a mesh.
static void composite_projective(GlBackend *b, const GroupFrame *f, int entry, const GlbVertex *tmpl) {
    const FboEntry *e = &b->fbos[entry];
    const float *h = f->group.h;
    const DlRect r = f->prect;
    const int n = GLB_PROJ_GRID;
    for (int j = 0; j < n; j++) {
        for (int i = 0; i < n; i++) {
            GlbVertex c[4];
            const int ci[4] = {i, i + 1, i + 1, i}, cj[4] = {j, j, j + 1, j + 1};
            int ok = 1;
            for (int q = 0; q < 4 && ok; q++) {
                const float lx = r.x + r.w * (float) ci[q] / (float) n, ly = r.y + r.h * (float) cj[q] / (float) n;
                const float w = h[6] * lx + h[7] * ly + h[8];
                if (w <= 1e-4f) { ok = 0; break; }   // behind the eye
                c[q] = *tmpl;
                to_target(b, (h[0] * lx + h[1] * ly + h[2]) / w, (h[3] * lx + h[4] * ly + h[5]) / w, &c[q].x, &c[q].y);
                c[q].u = (lx - r.x) * f->pk / (float) e->w;
                c[q].v = 1.0f - (ly - r.y) * f->pk / (float) e->h;
            }
            if (ok) emit_quad(b, c);
        }
    }
}

static void pop_group(GlBackend *b) {
    if (!b->n_groups) return;
    GroupFrame *f = &b->groups[--b->n_groups];
    if (f->fast) {
        // recompute from the remaining fast frames instead of dividing (no drift)
        b->opacity_mul = 1.0f;
        for (int i = 0; i < b->n_groups; i++) if (b->groups[i].fast) b->opacity_mul *= b->groups[i].opacity;
        return;
    }
    if (f->skip) return;

    flush(b);
    restore_target(b, &f->saved_target, &f->saved_clip);
    b->xform = f->saved_xform;
    b->n_xform = f->saved_n_xform;

    const int bw = (int) f->bw, bh = (int) f->bh;
    float uv[4];

    // CSS Filter Effects: filters apply in order, each to the previous
    // result.  Runs of color-matrix filters fold into one matrix; every
    // drop-shadow / blur is its own offscreen pass (so 4-layer outline chains
    // thicken progressively).  The last run + opacity composite to the target,
    // through the mask when there is one (filter, then mask, then opacity).
    const DlGroup *g = &f->group;
    const float k = g->projective ? f->pk : group_device_scale(b);
    int seg = 0;
    const int cur = filter_chain(b, f->entry, bw, bh, g, k, &seg);

    float m[16], off[4];
    filter_matrix_range(g, seg, g->n_filters, m, off);
    set_group_uniforms(b, m, off, f->opacity * b->opacity_mul);

    const int masked = g->masked && f->mask_entry >= 0;
    const uint8_t white[4] = {255, 255, 255, 255};
    // mix-blend-mode: the target under the group (its backdrop) is copied out, and the shader
    // blends the group's colours with it (Compositing and Blending 1: Cs' = (1 - ab) Cs +
    // ab B(Cb, Cs), then source-over) - a plain offscreen group only (a masked or projective
    // one composites normally)
    int backdrop = -1;
    if (g->blend != CSS_BLEND_NORMAL && !masked && !g->projective) {
        const int x0 = (int) maxf(0.0f, f->bx), y0 = (int) maxf(0.0f, f->by);
        const int x1 = (int) minf((float) b->target.w, f->bx + f->bw), y1 = (int) minf((float) b->target.h, f->by + f->bh);
        if (x1 > x0 && y1 > y0) backdrop = fbo_acquire(b, bw, bh);
        if (backdrop >= 0) {
            const FboEntry *e = &b->fbos[backdrop];
            if (!b->clear_saved) {
                glGetFloatv(GL_COLOR_CLEAR_VALUE, b->saved_clear);
                b->clear_saved = 1;
            }
            const int cw = bw + 2 < e->w ? bw + 2 : e->w;
            const int ch = bh + 2 < e->h ? bh + 2 : e->h;
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->fbo);
            if (cw < e->w || ch < e->h) {
                const int gy = e->h - ch;
                if (!b->gl_scissor_on) glEnable(GL_SCISSOR_TEST);
                glScissor(0, gy, cw, ch);
                b->gl_scissor_on = 1;
                b->gl_scissor[0] = 0;
                b->gl_scissor[1] = gy;
                b->gl_scissor[2] = cw;
                b->gl_scissor[3] = ch;
            } else if (b->gl_scissor_on) {
                glDisable(GL_SCISSOR_TEST);
                b->gl_scissor_on = 0;
            }
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            if (b->gl_scissor_on) {
                glDisable(GL_SCISSOR_TEST);
                b->gl_scissor_on = 0;
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, b->target.fbo);
            // target rows are y-down; the copy keeps the group entry's layout (entry pixel (0, 0) =
            // target pixel (bx, by)), so the shader samples it with the group's own uv
            const int dx0 = x0 - (int) f->bx, dy0 = y0 - (int) f->by;
            glBlitFramebuffer(x0, b->target.h - y1, x1, b->target.h - y0, dx0, e->h - (dy0 + (y1 - y0)), dx0 + (x1 - x0), e->h - dy0,
                              GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, b->target.fbo);
            apply_scissor(b);
            b->frame_stats.fbo_passes++;
        }
    }
    batch_texture(b, b->fbos[cur].tex, -1);
    GlbVertex t = vertex_template(b, masked ? MODE_GROUP_MASKED : backdrop >= 0 ? MODE_GROUP_BLEND : MODE_GROUP, white);
    if (backdrop >= 0) {
        const FboEntry *ce = &b->fbos[cur], *be = &b->fbos[backdrop];
        t.p1[0] = (float) ce->w / (float) be->w;
        t.p1[1] = (float) ce->h / (float) be->h;
        glUniform1i(b->loc_blend, (int) g->blend);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, be->tex);
        glActiveTexture(GL_TEXTURE0);
    }
    if (masked) {
        const FboEntry *ce = &b->fbos[cur], *me = &b->fbos[f->mask_entry];
        t.p1[0] = (float) ce->w / (float) me->w;
        t.p1[1] = (float) ce->h / (float) me->h;
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, me->tex);
        glActiveTexture(GL_TEXTURE0);
    }
    if (g->projective) composite_projective(b, f, cur, &t);
    else {
        entry_uv(b, cur, f->bw, f->bh, uv);
        emit_target_quad(b, &t, f->bx, f->by, f->bw, f->bh, uv);
    }
    flush(b);
    if (masked) {
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (backdrop >= 0) {
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        fbo_release(b, backdrop);
    }
    fbo_release(b, cur);
    if (f->mask_entry >= 0) fbo_release(b, f->mask_entry);
}

// backdrop-filter: what is already in the target under the element's border
// box (grown by the blur reach, clamped to the target) is copied to a pool
// entry, filtered, and drawn back through the border box (rounded) as a clip.
// Reads the current target, i.e. the backdrop root: the page, or the
// enclosing group's offscreen content.
static void draw_backdrop(GlBackend *b, const DlItem *it) {
    const float op = clampf(it->u.backdrop.opacity, 0.0f, 1.0f) * b->opacity_mul;
    const int n = it->u.backdrop.n_filters;
    if (op <= 0.0f || n <= 0) return;
    const float k = group_device_scale(b);
    float pad = 0.0f;
    for (int i = 0; i < n && i < CSS_MAX_FILTER_OPS; i++)
        if (it->u.backdrop.filters[i].kind == CSS_FILTER_BLUR) pad += 3.0f * maxf(it->u.backdrop.filters[i].amount, 0.0f) * k;
    pad = ceilf(pad);

    // from_parent: the item sits in its element's masked group; the backdrop is the target under
    // that group, at the group's offset (a plain offscreen group: projective ones keep the old read)
    Target src_t = b->target;
    float sdx = 0.0f, sdy = 0.0f;
    if (it->u.backdrop.from_parent && b->n_groups > 0) {
        const GroupFrame *gf = &b->groups[b->n_groups - 1];
        if (!gf->fast && !gf->skip && !gf->group.projective && gf->entry >= 0) {
            src_t = gf->saved_target;
            sdx = gf->bx;
            sdy = gf->by;
        }
    }

    float r[4];
    local_rect_bounds(b, it->u.backdrop.rect, r);
    float vis[4] = {floorf(r[0]), floorf(r[1]), ceilf(r[2]), ceilf(r[3])};
    float lim[4] = {0.0f, 0.0f, (float) b->target.w, (float) b->target.h};
    if (b->clip.scissor_on) {
        lim[0] = maxf(lim[0], floorf(b->clip.scissor[0])); lim[1] = maxf(lim[1], floorf(b->clip.scissor[1]));
        lim[2] = minf(lim[2], ceilf(b->clip.scissor[2]));  lim[3] = minf(lim[3], ceilf(b->clip.scissor[3]));
    }
    vis[0] = maxf(vis[0], lim[0]); vis[1] = maxf(vis[1], lim[1]);
    vis[2] = minf(vis[2], lim[2]); vis[3] = minf(vis[3], lim[3]);
    if (vis[2] <= vis[0] || vis[3] <= vis[1]) return;
    const int x0 = (int) maxf(-sdx, vis[0] - pad), y0 = (int) maxf(-sdy, vis[1] - pad);
    const int x1 = (int) minf((float) src_t.w - sdx, vis[2] + pad), y1 = (int) minf((float) src_t.h - sdy, vis[3] + pad);
    const int rw = x1 - x0, rh = y1 - y0;
    if (rw <= 0 || rh <= 0) return;
    const int sx0 = x0 + (int) sdx, sy0 = y0 + (int) sdy, sx1 = x1 + (int) sdx, sy1 = y1 + (int) sdy;

    flush(b);
    int samples = 0;
    if (src_t.entry < 0) {
        if (b->window_samples < 0) {
            GLint s = 0;
            if (b->target.fbo != src_t.fbo) glBindFramebuffer(GL_FRAMEBUFFER, src_t.fbo);
            glGetIntegerv(GL_SAMPLES, &s);
            if (b->target.fbo != src_t.fbo) glBindFramebuffer(GL_FRAMEBUFFER, b->target.fbo);
            b->window_samples = (int) s;
        }
        samples = b->window_samples;
    }
    if (samples > 0) return;   // multisampled target: a resolving blit cannot move the region
    const int src = fbo_acquire(b, rw, rh);
    if (src < 0) return;
    const FboEntry *e = &b->fbos[src];
    if (b->gl_scissor_on) {
        glDisable(GL_SCISSOR_TEST);
        b->gl_scissor_on = 0;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src_t.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->fbo);
    // target rows are y-down from the top; GL rows count from the bottom
    glBlitFramebuffer(sx0, src_t.h - sy1, sx1, src_t.h - sy0, 0, e->h - rh, rw, e->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, b->target.fbo);
    apply_scissor(b);
    b->frame_stats.fbo_passes++;

    DlGroup g;
    memset(&g, 0, sizeof(g));
    g.n_filters = n < CSS_MAX_FILTER_OPS ? n : CSS_MAX_FILTER_OPS;
    memcpy(g.filters, it->u.backdrop.filters, sizeof(g.filters));
    int seg = 0;
    const int cur = filter_chain(b, src, rw, rh, &g, k, &seg);

    float m[16], off[4], uv[4];
    filter_matrix_range(&g, seg, g.n_filters, m, off);
    push_clip_rrect(b, it->u.backdrop.rect, it->u.backdrop.radii);
    set_group_uniforms(b, m, off, op);
    const uint8_t white[4] = {255, 255, 255, 255};
    batch_texture(b, b->fbos[cur].tex, -1);
    GlbVertex t = vertex_template(b, MODE_GROUP, white);
    entry_uv(b, cur, (float) rw, (float) rh, uv);
    emit_target_quad(b, &t, (float) x0, (float) y0, (float) rw, (float) rh, uv);
    flush(b);
    pop_clip(b);
    fbo_release(b, cur);
}

// text-shadow with blur: glyphs -> FBO -> blur -> composite.
static void draw_text_shadow_blurred(GlBackend *b, const DlItem *it) {
    const float pad = ceilf(it->u.text_shadow.blur * 1.5f * b->scale + 1.0f);
    float bounds[4];
    local_rect_bounds(b, dl_rect(it->u.text_shadow.bounds.x + it->u.text_shadow.dx, it->u.text_shadow.bounds.y + it->u.text_shadow.dy, it->u.text_shadow.bounds.w, it->u.text_shadow.bounds.h), bounds);
    bounds[0] = floorf(bounds[0]) - pad; bounds[1] = floorf(bounds[1]) - pad;
    bounds[2] = ceilf(bounds[2]) + pad;  bounds[3] = ceilf(bounds[3]) + pad;
    const int bw = (int) (bounds[2] - bounds[0]), bh = (int) (bounds[3] - bounds[1]);
    if (bw <= 0 || bh <= 0) return;

    const int entry = fbo_acquire(b, bw, bh);
    if (entry < 0) return;

    const Target saved_target = b->target;
    const ClipState saved_clip = b->clip;
    const float saved_op = b->opacity_mul;

    const int clear_margin = (int) ceilf(maxf(it->u.text_shadow.blur, 0.0f) * b->scale) + 2;
    begin_offscreen_ex(b, entry, b->target.ox + bounds[0], b->target.oy + bounds[1], bw, bh, clear_margin, 0);
    b->opacity_mul = 1.0f;
    draw_glyphs(b, it->u.text_shadow.quads, it->u.text_shadow.n, it->u.text_shadow.color, it->u.text_shadow.dx, it->u.text_shadow.dy);
    flush(b);
    b->opacity_mul = saved_op;
    restore_target(b, &saved_target, &saved_clip);

    const int blurred = blur_entry(b, entry, bw, bh, it->u.text_shadow.blur * 0.5f * b->scale);
    fbo_release(b, entry);
    if (blurred < 0) return;

    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float zero[4] = {0, 0, 0, 0};
    flush(b);
    glUniformMatrix4fv(b->loc_cm, 1, GL_FALSE, identity);
    glUniform4fv(b->loc_cm_offset, 1, zero);
    glUniform1f(b->loc_opacity, b->opacity_mul);

    const uint8_t white[4] = {255, 255, 255, 255};
    float uv[4];
    batch_texture(b, b->fbos[blurred].tex, -1);
    GlbVertex t = vertex_template(b, MODE_GROUP, white);
    entry_uv(b, blurred, (float) bw, (float) bh, uv);
    emit_target_quad(b, &t, bounds[0], bounds[1], (float) bw, (float) bh, uv);
    flush(b);
    fbo_release(b, blurred);
}

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------

GlBackend *glb_create(void) {
    GlBackend *b = calloc(1, sizeof(GlBackend));
    if (!b) return NULL;

    char *vert = concat(assets_path(), "shaders/html_ui.vert");
    char *frag = concat(assets_path(), "shaders/html_ui.frag");
    b->program = shader_compile(vert, frag);
    free(vert);
    free(frag);
    if (!b->program) {
        free(b);
        return NULL;
    }

    b->loc_viewport = glGetUniformLocation(b->program, "u_viewport");
    b->loc_tex = glGetUniformLocation(b->program, "u_tex");
    b->loc_gamma = glGetUniformLocation(b->program, "u_gamma");
    b->loc_cm = glGetUniformLocation(b->program, "u_cm");
    b->loc_cm_offset = glGetUniformLocation(b->program, "u_cm_offset");
    b->loc_opacity = glGetUniformLocation(b->program, "u_opacity");
    b->loc_blur_dir = glGetUniformLocation(b->program, "u_blur_dir");
    b->loc_stencil_pass = glGetUniformLocation(b->program, "u_stencil_pass");
    b->loc_poly_n = glGetUniformLocation(b->program, "u_poly_n");
    b->loc_poly_evenodd = glGetUniformLocation(b->program, "u_poly_evenodd");
    b->loc_poly_edges = glGetUniformLocation(b->program, "u_poly_edges");
    b->loc_blur_clamp = glGetUniformLocation(b->program, "u_blur_clamp");
    b->loc_mask = glGetUniformLocation(b->program, "u_mask");
    b->loc_backdrop = glGetUniformLocation(b->program, "u_backdrop");
    b->loc_blend = glGetUniformLocation(b->program, "u_blend");

    glGenVertexArrays(1, &b->vao);
    glBindVertexArray(b->vao);
    glGenBuffers(1, &b->vbo);
    glGenBuffers(1, &b->ibo);
    glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->ibo);

    b->vbo_cap = GLB_VBO_RING_BYTES;
    b->vbo_off = 0;
    b->ibo_cap = GLB_IBO_RING_BYTES;
    b->ibo_off = 0;
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) b->vbo_cap, NULL, GL_STREAM_DRAW);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) b->ibo_cap, NULL, GL_STREAM_DRAW);

    const GLsizei stride = sizeof(GlbVertex);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, x));
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, u));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *) offsetof(GlbVertex, rgba));
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, p0));
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, p1));
    glEnableVertexAttribArray(5); glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, p2));
    glEnableVertexAttribArray(6); glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, clip));
    glEnableVertexAttribArray(7); glVertexAttribPointer(7, 1, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, clip_r));
    glEnableVertexAttribArray(8); glVertexAttribPointer(8, 1, GL_FLOAT, GL_FALSE, stride, (void *) offsetof(GlbVertex, mode));
    glBindVertexArray(0);

    // gamma LUT: identity until glb_set_text_gamma()
    uint8_t identity[8][256];
    for (int r = 0; r < 8; r++)
        for (int i = 0; i < 256; i++) identity[r][i] = (uint8_t) i;
    glGenTextures(1, &b->gamma_tex);
    glBindTexture(GL_TEXTURE_2D, b->gamma_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 256, 8, 0, GL_RED, GL_UNSIGNED_BYTE, identity);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &b->gradient_tex);
    glBindTexture(GL_TEXTURE_2D, b->gradient_tex);
    uint8_t *grad_zero = calloc((size_t) GLB_GRADIENT_W * (size_t) GLB_GRADIENT_ROWS * 4u, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GLB_GRADIENT_W, GLB_GRADIENT_ROWS, 0, GL_RGBA, GL_UNSIGNED_BYTE, grad_zero);
    free(grad_zero);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_active_texture = 0;

    glUseProgram(b->program);
    glUniform1i(b->loc_tex, 0);
    glUniform1i(b->loc_gamma, 1);
    glUniform1i(b->loc_mask, 2);
    glUniform1i(b->loc_backdrop, 3);
    glUseProgram(0);
    g_active_shader = 0;

    b->batch_nearest = -1;
    return b;
}

void glb_destroy(GlBackend *b) {
    if (!b) return;
    for (int i = 0; i < b->n_fbos; i++) {
        glDeleteFramebuffers(1, &b->fbos[i].fbo);
        glDeleteRenderbuffers(1, &b->fbos[i].rbo);
        glDeleteTextures(1, &b->fbos[i].tex);
    }
    glDeleteTextures(1, &b->gamma_tex);
    glDeleteTextures(1, &b->gradient_tex);
    glDeleteBuffers(1, &b->vbo);
    glDeleteBuffers(1, &b->ibo);
    glDeleteVertexArrays(1, &b->vao);
    glDeleteProgram(b->program);
    if (b->blit_vao) glDeleteVertexArrays(1, &b->blit_vao);
    if (b->blit_program) glDeleteProgram(b->blit_program);
    free(b->verts);
    free(b->idx);
    free(b);
}

void glb_set_image_resolver(GlBackend *b, GlbImageResolver fn, void *user) {
    if (!b) return;
    b->image_resolver = fn;
    b->image_resolver_user = user;
}

void glb_set_lazy_image_resolver(GlBackend *b, GlbLazyImageResolver fn, void *user) {
    if (!b) return;
    b->lazy_resolver = fn;
    b->lazy_resolver_user = user;
}

void glb_set_text_gamma(GlBackend *b, const uint8_t lut[8][256]) {
    if (!b || !lut) return;
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, b->gamma_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 8, GL_RED, GL_UNSIGNED_BYTE, lut);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glActiveTexture(GL_TEXTURE0);
}

void glb_begin(GlBackend *b, int fb_w, int fb_h, float device_scale) {
    if (!b || b->in_frame) return;
    b->in_frame = 1;
    b->fb_w = fb_w;
    b->fb_h = fb_h;
    b->scale = device_scale > 0.0f ? device_scale : 1.0f;
    memset(&b->frame_stats, 0, sizeof(b->frame_stats));
    b->has_draw_bounds = 0;

    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &b->window_fbo);
    b->cull_was_on = glIsEnabled(GL_CULL_FACE);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &b->blend_eq_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &b->blend_eq_a);

    glUseProgram(b->program);
    g_active_shader = b->program;
    glBindVertexArray(b->vao);
    glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->ibo);

    b->nv = b->ni = 0;
    b->batch_tex = 0;
    b->batch_nearest = -1;
    b->bound_tex = 0;

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, b->gamma_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD); // a client's MIN / MAX (canvas `lighten`) would change every blend
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glStencilMask(0xFF);
    glColorMask(1, 1, 1, 1);
    // The window target's stencil is cleared lazily, by the frame's first stencil clip on it
    // (window_stencil_clear): most frames (the in-game HUD) use none, and a full-window clear
    // of the packed depth/stencil buffer was the largest single GPU cost of the page pass.
    b->window_stencil_clean = 0;
    b->window_samples = -1;
    b->gl_scissor_on = 0;
    b->gl_stencil_ref = 0;
    b->clear_saved = 0;
    b->stencil_pass = 0;
    glUniform1i(b->loc_stencil_pass, 0);

    Target t = {(GLuint) b->window_fbo, fb_w, fb_h, 0.0f, 0.0f, -1};
    b->target = t;
    glViewport(0, 0, fb_w, fb_h);
    glUniform2f(b->loc_viewport, (float) fb_w, (float) fb_h);

    b->xform = dl_mat2d_identity();
    b->n_xform = 0;
    memset(&b->clip, 0, sizeof(b->clip));
    b->n_clips = 0;
    b->n_groups = 0;
    b->opacity_mul = 1.0f;
    b->skip_depth = 0;
}

// Paint culling: a primitive whose target-space bounds miss the current scissor (or the
// target) draws nothing, so it is skipped before any vertex is emitted. Scroll containers
// clip with a scissor, so the off-screen part of a long list costs one bounds test per
// item instead of its quads (and its lazy image decode). Conservative: bounds include the
// AA band, shadow blur / spread / offset; unknown extents are never culled.
#define GLB_CULL_PAD 2.0f

static int glyph_bounds(const DlGlyphQuad *q, const int n, const float dx, const float dy, DlRect *out) {
    if (!q || n <= 0) return 0;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < n; i++) {
        x0 = minf(x0, q[i].x); y0 = minf(y0, q[i].y);
        x1 = maxf(x1, q[i].x + q[i].w); y1 = maxf(y1, q[i].y + q[i].h);
    }
    *out = dl_rect(x0 + dx, y0 + dy, x1 - x0, y1 - y0);
    return 1;
}

static int item_culled(const GlBackend *b, const DlItem *it) {
    DlRect r;
    float pad = 0.0f; // local px beyond r
    switch (it->op) {
        case DL_RECT: r = it->u.rect.rect; break;
        case DL_RRECT: r = it->u.rrect.rect; break;
        case DL_BORDER: r = it->u.border.rect; break;
        case DL_IMAGE: r = it->u.image.dst; break;
        case DL_GRADIENT: r = it->u.gradient.rect; break;
        case DL_GLYPHS:
            if (!glyph_bounds(it->u.glyphs.quads, it->u.glyphs.n, 0.0f, 0.0f, &r)) return 0;
            break;
        case DL_TEXT_SHADOW:
            if (!glyph_bounds(it->u.text_shadow.quads, it->u.text_shadow.n, it->u.text_shadow.dx, it->u.text_shadow.dy, &r)) return 0;
            pad = it->u.text_shadow.blur * 1.5f;
            break;
        case DL_BOX_SHADOW:
            r = it->u.box_shadow.rect;
            if (!it->u.box_shadow.inset) {
                r.x += it->u.box_shadow.dx;
                r.y += it->u.box_shadow.dy;
                pad = it->u.box_shadow.blur * 1.5f + fabsf(it->u.box_shadow.spread);
            }
            break;
        default: return 0;
    }
    if (!(r.w >= 0.0f) || !(r.h >= 0.0f)) return 0; // NaN / mirrored: draw it
    float t[4];
    local_rect_bounds(b, dl_rect(r.x - pad, r.y - pad, r.w + 2.0f * pad, r.h + 2.0f * pad), t);
    float lim[4] = {0.0f, 0.0f, (float) b->target.w, (float) b->target.h};
    if (b->clip.scissor_on) memcpy(lim, b->clip.scissor, sizeof(lim));
    return t[2] + GLB_CULL_PAD < lim[0] || t[0] - GLB_CULL_PAD > lim[2] || t[3] + GLB_CULL_PAD < lim[1] || t[1] - GLB_CULL_PAD > lim[3];
}

void glb_submit(GlBackend *b, const DisplayList *list) {
    if (!b || !b->in_frame || !list) return;

    for (int i = 0; i < list->n; i++) {
        const DlItem *it = &list->items[i];

        if (b->skip_depth) {
            if (it->op == DL_PUSH_GROUP) b->skip_depth++;
            else if (it->op == DL_POP_GROUP && --b->skip_depth == 0) pop_group(b);
            continue;
        }

        if (item_is_primitive(it->op) && item_culled(b, it)) {
            b->frame_stats.culled++;
            continue;
        }

        switch (it->op) {
            case DL_RECT:
                draw_rrect(b, it->u.rect.rect, dl_radii_all(0.0f), it->u.rect.color);
                break;
            case DL_RRECT:
                draw_rrect(b, it->u.rrect.rect, it->u.rrect.radii, it->u.rrect.color);
                break;
            case DL_BORDER:
                draw_border(b, it);
                break;
            case DL_IMAGE:
                draw_image(b, it);
                break;
            case DL_GRADIENT:
                draw_gradient(b, it);
                break;
            case DL_GLYPHS:
                draw_glyphs(b, it->u.glyphs.quads, it->u.glyphs.n, it->u.glyphs.color, 0.0f, 0.0f);
                break;
            case DL_BOX_SHADOW:
                draw_box_shadow(b, it);
                break;
            case DL_TEXT_SHADOW:
                if (it->u.text_shadow.blur > 0.0f) draw_text_shadow_blurred(b, it);
                else draw_glyphs(b, it->u.text_shadow.quads, it->u.text_shadow.n, it->u.text_shadow.color, it->u.text_shadow.dx, it->u.text_shadow.dy);
                break;
            case DL_PUSH_CLIP_RECT:
                push_clip_rrect(b, it->u.clip_rect.rect, dl_radii_all(0.0f));
                break;
            case DL_PUSH_CLIP_RRECT:
                push_clip_rrect(b, it->u.clip_rrect.rect, it->u.clip_rrect.radii);
                break;
            case DL_PUSH_CLIP_POLY:
                push_clip_poly(b, it->u.clip_poly.pts, it->u.clip_poly.n, it->u.clip_poly.evenodd);
                break;
            case DL_POP_CLIP:
                pop_clip(b);
                break;
            case DL_PUSH_TRANSFORM:
                if (b->n_xform < GLB_MAX_XFORMS) {
                    b->xform_stack[b->n_xform++] = b->xform;
                    b->xform = mat_mul(&b->xform, &it->u.transform.m);
                }
                break;
            case DL_POP_TRANSFORM:
                if (b->n_xform > 0) b->xform = b->xform_stack[--b->n_xform];
                break;
            case DL_PUSH_GROUP:
                push_group(b, list, i);
                break;
            case DL_POP_GROUP:
                pop_group(b);
                break;
            case DL_MASK_BEGIN:
                begin_mask(b);
                break;
            case DL_BACKDROP:
                draw_backdrop(b, it);
                break;
            case DL_SCROLL_OFFSET: {
                const Mat2D t = {1, 0, 0, 1, it->u.scroll.dx, it->u.scroll.dy};
                b->xform = mat_mul(&b->xform, &t);
                break;
            }
            default:
                break;
        }
    }

    // Unbalanced lists: unwind so the next list starts clean.
    while (b->n_groups) pop_group(b);
    while (b->n_clips) pop_clip(b);
    b->xform = dl_mat2d_identity();
    b->n_xform = 0;
    b->skip_depth = 0;
    b->opacity_mul = 1.0f;
}

void glb_end(GlBackend *b) {
    if (!b || !b->in_frame) return;
    flush(b);
    b->in_frame = 0;
    b->stats = b->frame_stats;

    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint) b->window_fbo);
    glViewport(0, 0, b->fb_w, b->fb_h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glColorMask(1, 1, 1, 1);
    if (b->cull_was_on) glEnable(GL_CULL_FACE);
    if (b->clear_saved) {
        glClearColor(b->saved_clear[0], b->saved_clear[1], b->saved_clear[2], b->saved_clear[3]);
        b->clear_saved = 0;
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquationSeparate((GLenum) b->blend_eq_rgb, (GLenum) b->blend_eq_a);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_active_texture = 0;
}

static int glb_ensure_blit_program(GlBackend *b) {
    if (b->blit_program) return 1;
    if (b->blit_failed) return 0;
#ifdef KN_GLES
    static const char *vs_src =
        "#version 300 es\n"
        "precision highp float;\n"
        "uniform vec4 u_rect;\n"
        "void main() {\n"
        "    vec2 p = vec2((gl_VertexID & 1) == 0 ? u_rect.x : u_rect.z,\n"
        "                  (gl_VertexID & 2) == 0 ? u_rect.y : u_rect.w);\n"
        "    gl_Position = vec4(p, 0.0, 1.0);\n"
        "}\n";
    static const char *fs_src =
        "#version 300 es\n"
        "precision mediump float;\n"
        "uniform sampler2D u_tex;\n"
        "out vec4 frag_color;\n"
        "void main() {\n"
        "    frag_color = texelFetch(u_tex, ivec2(gl_FragCoord.xy), 0);\n"
        "}\n";
#else
    static const char *vs_src =
        "#version 330 core\n"
        "uniform vec4 u_rect;\n"
        "void main() {\n"
        "    vec2 p = vec2((gl_VertexID & 1) == 0 ? u_rect.x : u_rect.z,\n"
        "                  (gl_VertexID & 2) == 0 ? u_rect.y : u_rect.w);\n"
        "    gl_Position = vec4(p, 0.0, 1.0);\n"
        "}\n";
    static const char *fs_src =
        "#version 330 core\n"
        "uniform sampler2D u_tex;\n"
        "out vec4 frag_color;\n"
        "void main() {\n"
        "    frag_color = texelFetch(u_tex, ivec2(gl_FragCoord.xy), 0);\n"
        "}\n";
#endif
    GLuint vs = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(vs, 1, &vs_src, NULL);
    glCompileShader(vs);
    GLint ok = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(vs); b->blit_failed = 1; return 0; }

    GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(fs, 1, &fs_src, NULL);
    glCompileShader(fs);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(vs); glDeleteShader(fs); b->blit_failed = 1; return 0; }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(prog); b->blit_failed = 1; return 0; }

    b->blit_program = prog;
    b->blit_loc_tex = glGetUniformLocation(prog, "u_tex");
    b->blit_loc_rect = glGetUniformLocation(prog, "u_rect");
    glUseProgram(prog);
    glUniform1i(b->blit_loc_tex, 0);
    glGenVertexArrays(1, &b->blit_vao);
    return 1;
}

int glb_get_draw_bounds(const GlBackend *b, int *x0, int *y0, int *x1, int *y1) {
    if (!b || !b->has_draw_bounds || b->fb_w <= 0 || b->fb_h <= 0) return 0;
    int ix0 = (int) floorf(b->draw_min_x) - 1;
    int iy0 = (int) floorf(b->draw_min_y) - 1;
    int ix1 = (int) ceilf(b->draw_max_x) + 1;
    int iy1 = (int) ceilf(b->draw_max_y) + 1;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > b->fb_w) ix1 = b->fb_w;
    if (iy1 > b->fb_h) iy1 = b->fb_h;
    if (ix1 <= ix0 || iy1 <= iy0) return 0;
    if (x0) *x0 = ix0;
    if (y0) *y0 = iy0;
    if (x1) *x1 = ix1;
    if (y1) *y1 = iy1;
    return 1;
}

void glb_blit_rect(GlBackend *b, unsigned tex, int fb_w, int fb_h, int x0, int y0, int x1, int y1) {
    if (!b || !tex || fb_w <= 0 || fb_h <= 0 || b->in_frame) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fb_w) x1 = fb_w;
    if (y1 > fb_h) y1 = fb_h;
    if (x1 <= x0 || y1 <= y0) return;

    const GLint cull_was_on = glIsEnabled(GL_CULL_FACE);
    GLint blend_eq_rgb = GL_FUNC_ADD, blend_eq_a = GL_FUNC_ADD;
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blend_eq_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blend_eq_a);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint) tex);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(1, 1, 1, 1);
    glViewport(0, 0, fb_w, fb_h);

    if (glb_ensure_blit_program(b)) {
        const float nx0 = (float) x0 / (float) fb_w * 2.0f - 1.0f;
        const float nx1 = (float) x1 / (float) fb_w * 2.0f - 1.0f;
        const float ny0 = 1.0f - (float) y1 / (float) fb_h * 2.0f;
        const float ny1 = 1.0f - (float) y0 / (float) fb_h * 2.0f;
        glUseProgram(b->blit_program);
        g_active_shader = b->blit_program;
        glUniform4f(b->blit_loc_rect, nx0, ny0, nx1, ny1);
        glBindVertexArray(b->blit_vao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    } else {
        glUseProgram(b->program);
        g_active_shader = b->program;
        glBindVertexArray(b->vao);
        glBindBuffer(GL_ARRAY_BUFFER, b->vbo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->ibo);
        glUniform2f(b->loc_viewport, (float) fb_w, (float) fb_h);
        glUniform1i(b->loc_stencil_pass, 0);
        if (b->up_poly_n != 0) {
            glUniform1i(b->loc_poly_n, 0);
            b->up_poly_n = 0;
        }
        const float fx0 = (float) x0, fx1 = (float) x1, fy0 = (float) y0, fy1 = (float) y1;
        const float u0 = fx0 / (float) fb_w, u1 = fx1 / (float) fb_w;
        const float v0 = 1.0f - fy0 / (float) fb_h, v1 = 1.0f - fy1 / (float) fb_h;
        GlbVertex v[4];
        memset(v, 0, sizeof(v));
        const float xs[4] = {fx0, fx1, fx1, fx0};
        const float ys[4] = {fy0, fy0, fy1, fy1};
        const float us[4] = {u0, u1, u1, u0};
        const float vs[4] = {v0, v0, v1, v1};
        for (int i = 0; i < 4; i++) {
            v[i].x = xs[i];
            v[i].y = ys[i];
            v[i].u = us[i];
            v[i].v = vs[i];
            v[i].rgba[0] = v[i].rgba[1] = v[i].rgba[2] = v[i].rgba[3] = 255;
            v[i].clip[0] = v[i].clip[1] = -1e7f;
            v[i].clip[2] = v[i].clip[3] = 1e7f;
            v[i].mode = (float) MODE_IMAGE;
        }
        const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
        const size_t vbytes = sizeof(v);
        const size_t ibytes = sizeof(idx);
        if (vbytes > b->vbo_cap) {
            b->vbo_cap = GLB_VBO_RING_BYTES;
            b->vbo_off = 0;
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) b->vbo_cap, NULL, GL_STREAM_DRAW);
        } else if (b->vbo_off + vbytes > b->vbo_cap) {
            b->vbo_off = 0;
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) b->vbo_cap, NULL, GL_STREAM_DRAW);
        }
        const uint32_t base_vertex = (uint32_t) (b->vbo_off / sizeof(GlbVertex));
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr) b->vbo_off, (GLsizeiptr) vbytes, v);
        b->vbo_off += vbytes;
        uint32_t adj[6];
        for (int i = 0; i < 6; i++) adj[i] = idx[i] + base_vertex;
        if (ibytes > b->ibo_cap) {
            b->ibo_cap = GLB_IBO_RING_BYTES;
            b->ibo_off = 0;
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) b->ibo_cap, NULL, GL_STREAM_DRAW);
        } else if (b->ibo_off + ibytes > b->ibo_cap) {
            b->ibo_off = 0;
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) b->ibo_cap, NULL, GL_STREAM_DRAW);
        }
        const size_t draw_ibo_off = b->ibo_off;
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr) draw_ibo_off, (GLsizeiptr) ibytes, adj);
        b->ibo_off += ibytes;
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, (const void *) (uintptr_t) draw_ibo_off);
    }

    b->stats.draw_calls = 1;
    b->stats.vertices = 4;
    b->stats.fbo_passes = 0;
    b->stats.culled = 0;

    if (cull_was_on) glEnable(GL_CULL_FACE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquationSeparate((GLenum) blend_eq_rgb, (GLenum) blend_eq_a);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_active_texture = 0;
}

void glb_blit_fullscreen(GlBackend *b, unsigned tex, int fb_w, int fb_h) {
    glb_blit_rect(b, tex, fb_w, fb_h, 0, 0, fb_w, fb_h);
}

GlbStats glb_stats(const GlBackend *b) {
    GlbStats s = {0, 0, 0, 0};
    return b ? b->stats : s;
}
