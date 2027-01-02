#ifndef KN_CLIENT_ASM_H
#define KN_CLIENT_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Client rendering SIMD/assembly kernels.
 *
 * Frustum plane convention matches client/src/scene.c (scene_frustum_planes):
 *   planes[24] stores 6 planes as (a, b, c, d) in planes[i*4 + 0..3].
 *   A point (x, y, z) is inside when a*x + b*y + c*z + d >= 0.0f.
 *
 * kn_frustum_cull_aabb4* tests 4 axis-aligned bounding boxes (SoA layout)
 * against all 6 planes using the positive-vertex test and returns a 4-bit
 * visibility mask: bit k is 1 if box k is potentially visible, 0 if culled.
 *
 * kn_frustum_cull_sphere4* tests 4 bounding spheres (SoA layout: center cx/cy/cz
 * and radius r) against all 6 planes and returns a 4-bit visibility mask:
 * bit k is 1 if sphere k is potentially visible (a*cx + b*cy + c*cz + d >= -r
 * for all 6 planes), 0 if culled.
 *
 * kn_xform_vec4_batch* multiplies count packed (x, y, z, w) vertices by a
 * 4x4 column-major matrix mat[16] (col c in mat[c*4 + 0..3], matching GLSL
 * and client/src/scene.c instanced model matrices).
 * Aliasing out_xyzw == in_xyzw is supported.
 *
 * kn_aabb_transform_batch* recomputes count world-space AABBs from local bounds
 * (in_lmin[i*3..i*3+2], in_lmax[i*3..i*3+2]) and row-major 4x4 affine matrices
 * (mats[i*16..i*16+15], translation in m[3], m[7], m[11], matching
 * client/src/scene.c mesh->transform_matrix and client/src/rt/rt_scene.c).
 * Aliasing out_wmin == in_lmin and out_wmax == in_lmax is supported.
 *
 * kn_bvh_ray_slab4* tests one ray (orig, inv_dir, t_max) against 4 SoA AABBs
 * matching client/src/rt/rt_scene.c aabb_hit():
 *   tmin starts at -FLT_MAX, tmax starts at t_max, per-axis slab intervals are
 *   intersected, hit iff max(tmin, 0.0f) <= tmax. Returns a 4-bit hit mask
 *   (bit k = 1 if box k is hit). If out_tmin is non-NULL, writes the signed
 *   entry t (negative when the ray origin lies inside the box) for each lane.
 *
 * kn_bvh_ray_tri4* tests one ray (orig, dir, t_max) against 1..4 contiguous
 * AoS triangles (9 floats per triangle: v0, v1, v2) matching
 * client/src/rt/rt_scene.c tri_hit() Moller-Trumbore rules:
 *   - RT_EPS = 1e-7f; single-sided rejects det < RT_EPS, double-sided rejects
 *     fabsf(det) < RT_EPS; accepts u in [0, 1], w >= 0, u + w <= 1, and
 *     t in (RT_EPS, t_max).
 *   - tri_count is clamped to 4 (returns 0 when tri_count == 0) and only reads
 *     tri_count * 9 floats from tris.
 *   - Returns a 4-bit hit mask (bit k = 1 if triangle k hit). When the mask
 *     is non-zero, writes the closest hit (breaking ties toward the lower lane
 *     index) to any non-NULL out_t, out_u, out_w, out_normal[3] (unnormalized
 *     e1 x e2), and out_index (0..tri_count-1).
 *
 * kn_mat34_xform_pts4* transforms 4 packed (x, y, z) points by a row-major
 * 3x4 affine matrix mat34[12] (translation in m[3], m[7], m[11]), matching
 * client/src/rt/rt_scene.c mat34_point(). Aliasing out_xyz == in_xyz is safe.
 *
 * kn_skin_mat4_blend4* computes a 4-bone weighted linear blend of four 4x4
 * float matrices (layout-agnostic, 16 contiguous floats each):
 *   out[i] = w[0]*m0[i] + w[1]*m1[i] + w[2]*m2[i] + w[3]*m3[i], i = 0..15.
 * Aliasing out with any input matrix or weights array is supported.
 *
 * kn_vfx_step_batch* integrates count SoA particles in place for one step dt:
 *   px[i]   += vx[i] * dt
 *   py[i]   += vy[i] * dt
 *   pz[i]   += vz[i] * dt
 *   vy[i]   -= grav[i] * dt
 *   life[i] -= dt
 * Layout: 8 separate contiguous float arrays of length count (px, py, pz, vx,
 * vy, vz, grav, life). Unaligned pointers and arbitrary count are supported.
 * client/src/vfx.c currently stores VfxSprite/VfxBox/VfxDebris in AoS structs
 * with per-item active/area/wrap branches, so this SoA batch kernel is ready
 * for SoA particle pools without altering vfx.c's AoS layout.
 *
 * kn_gltf_skin_verts* performs 4-bone weighted vertex position and optional
 * normal skinning matching client/src/gltf.c dynamic_upload():
 *   - joint_mats stores joint_count row-major 4x4 matrices (16 floats each).
 *   - joints[i*4 + 0..3] and weights[i*4 + 0..3] give up to 4 bone influences;
 *     influences with w == 0.0f or j >= joint_count are skipped.
 *   - in_pos / out_pos are strided by in_pos_stride_bytes / out_pos_stride_bytes
 *     (e.g., sizeof(vertex) = 20 bytes in gltf.c or 12 bytes tightly packed);
 *     in-place aliasing (out_pos == in_pos, out_normals == in_normals) is safe.
 *   - When in_normals and out_normals are both non-NULL, normals are skinned by
 *     the upper 3x3 and normalized (fallback (0, 1, 0) if len <= 1e-6f; copied
 *     from in_normals if total weight <= 0.0f).
 *
 * kn_pcm_gain_pan_s16* applies stereo gain + constant-gain balance pan with
 * optional saturating mix-add to interleaved int16 stereo frames (L, R):
 *   p = clamp(pan, -1.0f, 1.0f)
 *   gain_l = gain * (p > 0.0f ? 1.0f - p : 1.0f)
 *   gain_r = gain * (p < 0.0f ? 1.0f + p : 1.0f)
 *   acc = (mix_add ? (float)out_lr[i] : 0.0f) + (float)in_lr[i] * gain_ch
 *   out_lr[i] = (int16_t)rintf(clamp(acc, -32768.0f, 32767.0f))
 * Handles arbitrary frame_count, unaligned pointers, and out_lr == in_lr.
 *
 * kn_rgba_premul_tonemap* applies linear gain, premultiply, or unpremultiply
 * to RGBA8 pixels with RGB clamped to [0, 255] (round-to-nearest-even) and A
 * preserved verbatim:
 *   KN_RGBA_MODE_LINEAR_GAIN (0): rgb *= gain
 *   KN_RGBA_MODE_PREMUL      (1): rgb *= (a / 255.0f) * gain
 *   KN_RGBA_MODE_UNPREMUL    (2): rgb = (a > 0) ? rgb * (255.0f / a) * gain : 0
 * Handles arbitrary pixel_count, unaligned pointers, and out_rgba == in_rgba.
 *
 * kn_rgba_box_downsample2x* performs exact integer 2x2 RGBA8 box-filter mipmap
 * downsampling:
 *   out_width = in_width / 2, out_height = in_height / 2
 *   out[c] = (p0[c] + p1[c] + q0[c] + q1[c] + 2) >> 2
 * Trailing odd width/height pixels are ignored; no-op when in_width < 2 or
 * in_height < 2. Supports arbitrary row strides and unaligned pointers.
 *
 * kn_rgba_flip_y* flips an RGBA8 image vertically (row y <-> height - 1 - y).
 * Supports arbitrary width/height, unaligned pointers, out-of-place distinct
 * buffers, and exact in-place aliasing (out_rgba == in_rgba). No-op when
 * width == 0 or height == 0 (or in-place with height < 2).
 *
 * kn_aabb_bounds_pts* computes the component-wise [3] min/max AABB over count
 * 3D float points separated by stride_bytes (12 for tightly packed xyz).
 * NaN coordinates are ignored matching (x < acc) ? x : acc and
 * (x > acc) ? x : acc. When count == 0 (or all coordinates are NaN), writes
 * out_min = {FLT_MAX, FLT_MAX, FLT_MAX} and
 * out_max = {-FLT_MAX, -FLT_MAX, -FLT_MAX}.
 *
 * kn_vec3_normalize_batch* normalizes count tightly packed float[3] vectors:
 *   len = sqrtf(x*x + y*y + z*z)
 *   if (len > 0.0f) out = in * (1.0f / len); else out = in;
 * Handles arbitrary count, zero/NaN vectors, unaligned pointers, and exact
 * in-place aliasing (out_xyz == in_xyz).
 *
 * kn_mat4_mul_batch* multiplies count row-major 4x4 float matrices matching
 * client/src/gltf.c m4_mul():
 *   broadcast_a == 0: out[i] = a[i] * b[i]
 *   broadcast_a != 0: out[i] = a[0] * b[i] (parent * local[i])
 * Handles arbitrary count, unaligned pointers, and aliasing (out == a or
 * out == b).
 *
 * kn_vec3_cross_batch* computes count tightly packed float[3] cross products:
 *   out = a x b = (a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x)
 * Handles arbitrary count, unaligned pointers, and aliasing (out == a,
 * out == b, or out == a == b).
 *
 * kn_mat4_transpose4* transposes 4 contiguous 4x4 float matrices (64 floats):
 *   out[m*16 + c*4 + r] = in[m*16 + r*4 + c] for m = 0..3, r = 0..3, c = 0..3.
 * Handles unaligned pointers and aliasing (out == in or overlapping ranges).
 *
 * kn_mat4_trs_batch* constructs count row-major 4x4 affine TRS matrices
 * (T * R(q) * S, translation in m[3], m[7], m[11]) from separate contiguous
 * translation (count * 3), quaternion (count * 4, x, y, z, w), and scale
 * (count * 3) arrays, matching client/src/gltf.c quaternion rotation order.
 * Raw quaternions are used without normalization. Handles arbitrary count,
 * unaligned pointers, and aliasing (out_mats may alias any input array).
 *
 * kn_aabb_merge_batch* computes the component-wise [3] enclosing union of
 * count AABBs stored as contiguous (min[3], max[3]) float pairs separated by
 * stride_bytes (24 for tightly packed boxes). NaN bounds are ignored matching
 * (x < acc) ? x : acc and (x > acc) ? x : acc. When count == 0 (or all bounds
 * are NaN), writes out_min = {FLT_MAX, FLT_MAX, FLT_MAX} and
 * out_max = {-FLT_MAX, -FLT_MAX, -FLT_MAX}.
 *
 * kn_vec4_dot_batch* computes count 4-component float dot products:
 *   broadcast_b == 0: out[i] = dot(a[i*4..i*4+3], b[i*4..i*4+3])
 *   broadcast_b != 0: out[i] = dot(a[i*4..i*4+3], b[0..3])
 * Handles arbitrary count, unaligned pointers, and aliasing (out == a or
 * out == b).
 *
 * kn_vec3_scale_add_batch* computes count tightly packed float[3] fused
 * scale-add operations:
 *   out[i] = a[i] + s * b[i] for i = 0 .. count*3 - 1.
 * Handles arbitrary count, unaligned pointers, and aliasing (out == a,
 * out == b, or out == a == b).
 *
 * kn_ray_sphere4* tests one ray (orig, dir, t_max) against 4 spheres in SoA
 * layout (cx[4], cy[4], cz[4], r[4]):
 *   oc = orig - center
 *   a  = dot(dir, dir)
 *   b  = dot(oc, dir)
 *   c  = dot(oc, oc) - r*r
 *   disc = b*b - a*c
 *   Rejects if r <= 0.0f, a <= 0.0f, or disc < 0.0f.
 *   t0 = (-b - sqrtf(disc)) / a, t1 = (-b + sqrtf(disc)) / a
 *   Picks the smallest root in (RT_EPS, t_max] (RT_EPS = 1e-7f), so
 *   origin-inside hits return t1, behind-origin spheres miss, and tangent
 *   hits with disc == 0 are accepted.
 *   Returns a 4-bit hit mask (bit k = 1 if sphere k hit). If out_t is non-NULL,
 *   writes the hit t for hit lanes and FLT_MAX for missed lanes.
 *
 * kn_rgba_blend_over* performs exact integer Porter-Duff src-over compositing
 * on count RGBA8 pixels (straight src over straight/alpha dst, standard
 * premultiplied alpha output for RGB and A, or premul=0/1 matching
 * client/src/html/engine/svg.c svg_over):
 *   sa = src[i*4 + 3]
 *   if sa == 0: leave dst[i*4..i*4+3] untouched
 *   if sa == 255: copy src[i*4..i*4+3] to dst[i*4..i*4+3]
 *   else:
 *     inv = 255 - sa
 *     dst[c] = clamp255((src[c] * sa + 127) / 255 + (dst[c] * inv + 127) / 255)
 *     dst[3] = sa + (dst[3] * inv + 127) / 255
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers).
 *
 * kn_rgba_blend_over_premul* performs exact integer Porter-Duff src-over
 * compositing for premultiplied RGBA8 src over premultiplied RGBA8 dst,
 * matching client/src/html/engine/svg.c svg_over(..., premul=1):
 *   sa = src[i*4 + 3]
 *   if sa == 0: leave dst[i*4..i*4+3] untouched (even if src[0..2] != 0)
 *   else:
 *     inv = 255 - sa
 *     dst[c] = clamp255(src[c] + (dst[c] * inv + 127) / 255)
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers). 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_swizzle_bgra* swaps red and blue channels (RGBA <-> BGRA) for count
 * 4-byte pixels while preserving G and A:
 *   dst[0] = src[2], dst[1] = src[1], dst[2] = src[0], dst[3] = src[3].
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers).
 *
 * kn_rgba_fill_u32* fills pixel_count RGBA8 pixels with the 32-bit value
 * rgba_u32 (little-endian memory order R, G, B, A). Handles arbitrary
 * pixel_count and unaligned pointers with exact byte bounds.
 *
 * kn_rgba_unpremul* performs exact round-half-up RGBA8 unpremultiply matching
 * client/src/html/engine/svg.c svg_unpremultiply():
 *   a = src[i*4 + 3]
 *   if a == 0 || a == 255: copy src[i*4..i*4+3] verbatim
 *   else: dst[c] = min(255, (src[c] * 255 + (a >> 1)) / a), dst[3] = a
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers). 0-LSB exact parity
 * across scalar, x86_64 AVX2/FMA, and WASM SIMD128.
 *
 * kn_rgba_bilinear_row* resamples one horizontal RGBA8 row of src_width pixels
 * into dst_width pixels using 16.16 fixed-point coordinates (u_start_q16,
 * u_step_q16) with edge clamping and exact integer weight math:
 *   i0 = min(u >> 16, src_width - 1)
 *   i1 = min((u >> 16) + 1, src_width - 1)
 *   w  = ((u & 0xffff) + 128) >> 8   (in [0, 256])
 *   dst[c] = (s0[c] * (256 - w) + s1[c] * w + 128) >> 8
 * No-op when dst_width == 0 or src_width == 0. Non-overlapping dst/src.
 * 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_blur_h3* applies a 3-tap horizontal RGBA8 blur [1, 2, 1] / 4 with
 * edge clamping and exact (+2) >> 2 rounding across width x height tightly
 * packed rows:
 *   dst[x, c] = (src[clamp(x-1), c] + 2*src[x, c] + src[clamp(x+1), c] + 2) >> 2
 * No-op when width == 0 or height == 0. Out-of-place only (dst_rgba != src_rgba).
 * 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_gray_luma* converts pixel_count RGBA8 pixels to grayscale luma using
 * integer BT.601 weights and keeps alpha verbatim:
 *   y = (77*R + 150*G + 29*B + 128) >> 8
 *   dst = (y, y, y, A)
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers). 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_gamma_lut* remaps R, G, B channels of pixel_count RGBA8 pixels
 * through a 256-entry lookup table while preserving alpha verbatim:
 *   dst = (lut[R], lut[G], lut[B], A)
 * Handles arbitrary pixel_count, unaligned pointers, and exact in-place
 * aliasing (dst_rgba == src_rgba or distinct buffers). 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_blur_v3* applies a 3-tap vertical RGBA8 row blur [1, 2, 1] / 4
 * across width pixels from (row_prev, row_curr, row_next) with exact
 * (+2) >> 2 rounding:
 *   dst[c] = (row_prev[c] + 2*row_curr[c] + row_next[c] + 2) >> 2
 * No-op when width == 0. Safe for edge-clamp row aliasing (row_prev == row_curr,
 * row_next == row_curr) and dst_rgba == row_curr. Pairs with kn_rgba_blur_h3*
 * for separable Gaussian/Bloom/UI blur. 0-LSB exact parity across scalar,
 * x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_add_sat* performs saturating RGBA8 additive blend for bloom, VFX,
 * and lightmap compositing:
 *   dst[c] = min(255, a[c] + b[c])
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba or
 * dst_rgba == b_rgba) and unaligned pointers. 0-LSB exact parity across
 * scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_lerp_u8* performs per-pixel RGBA8 linear interpolation for
 * t in [0, 255] using exact div255 rounding:
 *   x = a[c] * (255 - t) + b[c] * t
 *   dst[c] = (x + 128 + ((x + 128) >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba or
 * dst_rgba == b_rgba) and unaligned pointers. 0-LSB exact parity across
 * scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_mul_tint* performs per-pixel RGBA8 color-tint multiply using exact
 * div255 rounding:
 *   x = src[c] * tint[c]
 *   dst[c] = (x + 128 + ((x + 128) >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec2_dot_batch* computes count 2-component float dot products:
 *   out[i] = a[2*i] * b[2*i] + a[2*i + 1] * b[2*i + 1]
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/-0.0, and
 * aliasing (out == a or out == b). Exact parity across scalar, x86_64 AVX2,
 * and WASM SIMD128.
 *
 * kn_rgba_alpha_scale* scales each pixel's alpha channel while keeping RGB
 * untouched using exact div255 rounding:
 *   x = src[4*i + 3] * scale + 128
 *   dst[4*i + 3] = (x + (x >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec2_len_sq_batch* computes count 2D squared lengths:
 *   out[i] = v[2*i] * v[2*i] + v[2*i + 1] * v[2*i + 1]
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/-0.0/+0.0, and
 * aliasing (out == v). Exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_invert_rgb* inverts R, G, B bytes (XOR 0xFF) while preserving alpha:
 *   dst[4*i + 0..2] = src[4*i + 0..2] ^ 0xFF
 *   dst[4*i + 3]    = src[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec2_norm_batch* normalizes count 2D float vectors:
 *   len_sq = x*x + y*y
 *   if (len_sq > 0.0f) inv = 1.0f / sqrtf(len_sq), out = {x*inv, y*inv}
 *   else out = {0.0f, 0.0f}
 * No-op when count == 0. Handles unaligned pointers, zero/tiny/huge/NaN/Inf/
 * -0.0, and aliasing (out == v). Exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128 with zero libm calls.
 *
 * kn_rgba_threshold_alpha* applies an alpha-cutout threshold mask while
 * keeping RGB bytes unchanged:
 *   dst[4*i + 0..2] = src[4*i + 0..2]
 *   dst[4*i + 3]    = (src[4*i + 3] >= thresh) ? 255 : 0
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec2_lerp_batch* linearly interpolates count 2D float vectors (2 * count
 * floats) using exact non-FMA arithmetic:
 *   out[i] = a[i] + (b[i] - a[i]) * t
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/subnormals/
 * -0.0/+0.0, and aliasing (out == a, out == b, or out == a == b). Bit-exact
 * IEEE-754 parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_set_alpha* sets every pixel's alpha byte to constant alpha (0..255)
 * while keeping R, G, B bytes untouched:
 *   dst[4*i + 0..2] = src[4*i + 0..2]
 *   dst[4*i + 3]    = alpha
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec3_scale_batch* scales count tightly packed 3D float vectors (3 * count
 * floats):
 *   out[i] = v[i] * s
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/subnormals/
 * -0.0/+0.0/overflow, and aliasing (out == v). Bit-exact IEEE-754 parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_brightness_bias* adds signed bias delta (clamped to [-255, 255]) to
 * R, G, B bytes of pixel_count RGBA8 pixels with unsigned saturation while
 * preserving alpha verbatim:
 *   dst[4*i + c] = clamp_u8(src[4*i + c] + delta)  for c in {0, 1, 2}
 *   dst[4*i + 3] = src[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec3_add_batch* adds count tightly packed 3D float vectors (3 * count
 * floats):
 *   out[i] = a[i] + b[i]
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/subnormals/
 * -0.0/+0.0/overflow, and aliasing (out == a, out == b, or a == b). Bit-exact
 * IEEE-754 parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_channel_max_rgb* computes per-pixel m = max(R, G, B) and writes
 * {m, m, m, A} (preserving alpha untouched) for pixel_count RGBA8 pixels.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_vec3_sub_batch* subtracts count tightly packed 3D float vectors (3 * count
 * floats):
 *   out[i] = a[i] - b[i]
 * No-op when count == 0. Handles unaligned pointers, NaN/Inf/subnormals/
 * -0.0/+0.0/overflow, and aliasing (out == a, out == b, or a == b). Bit-exact
 * IEEE-754 parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_channel_min_rgb* computes per-pixel m = min(R, G, B) and writes
 * {m, m, m, A} (preserving alpha untouched) for pixel_count RGBA8 pixels.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_sub_sat* performs saturating RGBA8 difference:
 *   dst[c] = (a[c] > b[c]) ? (a[c] - b[c]) : 0
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_abs_diff* computes exact per-byte absolute difference:
 *   dst[c] = abs((int)a[c] - (int)b[c])
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_avg_u8* computes exact rounded per-byte average:
 *   dst[c] = (a[c] + b[c] + 1) >> 1
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_blend_max* computes exact per-byte lighten blend:
 *   dst[c] = (a[c] > b[c]) ? a[c] : b[c]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_blend_min* computes exact per-byte darken blend:
 *   dst[c] = (a[c] < b[c]) ? a[c] : b[c]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_multiply_u8* computes exact per-byte multiply blend using div255
 * rounding:
 *   x = a[c] * b[c] + 128
 *   dst[c] = (x + (x >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_screen_u8* computes exact per-byte screen blend using div255
 * rounding:
 *   x = a[c] * b[c] + 128
 *   dst[c] = a[c] + b[c] - ((x + (x >> 8)) >> 8)
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_overlay_u8* computes exact per-byte Photoshop/CSS overlay blend
 * using div255 rounding:
 *   if a[c] < 128: dst[c] = div255(2 * a[c] * b[c])
 *   else:          dst[c] = 255 - div255(2 * (255 - a[c]) * (255 - b[c]))
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_hard_light_u8* computes exact per-byte Photoshop/CSS hard-light
 * blend (overlay with a and b swapped, branching on b[c] < 128) using the
 * same exact div255 rounding.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_exclusion_u8* computes exact per-byte Photoshop/CSS exclusion blend:
 *   dst[c] = a[c] + b[c] - 2 * div255(a[c] * b[c])
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == a_rgba,
 * dst_rgba == b_rgba, or a_rgba == b_rgba) and unaligned pointers. 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_clamp_u8* computes exact per-byte unsigned clamp:
 *   dst[c] = min(max(src[c], lo), hi)
 * If lo > hi, lo and hi are swapped first so lo <= hi.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_premul_over_const_alpha* blends premultiplied src over dst with a
 * constant alpha in [0, 255] using exact div255 rounding:
 *   x = src[c] * alpha + dst[c] * (255 - alpha) + 128
 *   dst[c] = (x + (x >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_permute* performs a general 4-channel RGBA byte permute per pixel:
 *   dst[4*i + 0] = src[4*i + (p0 & 3)]
 *   dst[4*i + 1] = src[4*i + (p1 & 3)]
 *   dst[4*i + 2] = src[4*i + (p2 & 3)]
 *   dst[4*i + 3] = src[4*i + (p3 & 3)]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_copy_rgb_keep_alpha* copies R, G, B bytes from src into dst while
 * preserving dst's existing alpha byte:
 *   dst[4*i + 0..2] = src[4*i + 0..2]
 *   dst[4*i + 3]    = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_invert_alpha* inverts only the alpha byte (255 - A, or A ^ 0xFF)
 * while leaving R, G, B bytes untouched:
 *   dst[4*i + 0..2] = src[4*i + 0..2]
 *   dst[4*i + 3]    = 255 - src[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_copy_alpha_only* copies only the alpha byte from src into dst while
 * preserving dst's existing R, G, B bytes:
 *   dst[4*i + 0..2] = dst[4*i + 0..2]
 *   dst[4*i + 3]    = src[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_fill_rgb_keep_alpha* sets every pixel's R, G, B bytes to constant
 * (r, g, b) while preserving dst's existing alpha byte:
 *   dst[4*i + 0..2] = (r, g, b)
 *   dst[4*i + 3]    = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place and unaligned pointers.
 * 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_rgba_soft_mask_u8* multiplies every pixel's alpha channel by a separate
 * 8-bit mask[i] array using exact div255 rounding, preserving R, G, B bytes
 * untouched:
 *   x = src[4*i + 3] * mask[i] + 128
 *   dst[4*i + 0..2] = src[4*i + 0..2]
 *   dst[4*i + 3]    = (x + (x >> 8)) >> 8
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_premul_alpha_const* scales every pixel's R, G, B channels by
 * constant alpha in [0, 255] using exact div255 rounding while leaving the
 * alpha byte untouched:
 *   x = src[4*i + c] * alpha + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = src[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_add_alpha* adds alpha-weighted source RGB onto destination RGB
 * with unsigned 8-bit saturation while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + 128
 *   dst[4*i + c] = min(255, dst[4*i + c] + ((x + (x >> 8)) >> 8)) for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_lerp_alpha* performs per-pixel straight-alpha linear blend on RGB
 * using exact div255 rounding while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + dst[4*i + c] * (255 - sa) + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_add_const_alpha* adds constant-alpha-weighted source RGB onto
 * destination RGB with unsigned 8-bit saturation while leaving destination
 * alpha untouched:
 *   x = src[4*i + c] * alpha + 128
 *   dst[4*i + c] = min(255, dst[4*i + c] + ((x + (x >> 8)) >> 8)) for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_lerp_rgb_keep_alpha* linearly interpolates source and destination
 * RGB by constant t in [0, 255] using exact div255 rounding while leaving
 * destination alpha untouched:
 *   x = src[4*i + c] * t + dst[4*i + c] * (255 - t) + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_sub_alpha* subtracts alpha-weighted source RGB from
 * destination RGB with unsigned 8-bit saturation at 0 while leaving
 * destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + 128
 *   t = (x + (x >> 8)) >> 8
 *   dst[4*i + c] = (dst[4*i + c] > t) ? (dst[4*i + c] - t) : 0  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_sub_const_alpha* subtracts constant-alpha-weighted source RGB
 * from destination RGB with unsigned 8-bit saturation at 0 while leaving
 * destination alpha untouched:
 *   x = src[4*i + c] * alpha + 128
 *   t = (x + (x >> 8)) >> 8
 *   dst[4*i + c] = (dst[4*i + c] > t) ? (dst[4*i + c] - t) : 0  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_multiply_alpha* multiplies source RGB with destination RGB and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   m = div255(src[4*i + c] * dst[4*i + c])
 *   dst[4*i + c] = div255(m * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_screen_alpha* screens source RGB with destination RGB and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   s = 255 - div255((255 - src[4*i + c]) * (255 - dst[4*i + c]))
 *   dst[4*i + c] = div255(s * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_darken_alpha* computes per-pixel min(src.rgb, dst.rgb) and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   d = min(src[4*i + c], dst[4*i + c])
 *   dst[4*i + c] = div255(d * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_lighten_alpha* computes per-pixel max(src.rgb, dst.rgb) and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   l = max(src[4*i + c], dst[4*i + c])
 *   dst[4*i + c] = div255(l * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_difference_alpha* computes per-pixel |src.rgb - dst.rgb| and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   d = |src[4*i + c] - dst[4*i + c]|
 *   dst[4*i + c] = div255(d * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_exclusion_alpha* computes per-pixel exclusion blend and
 * blends the result onto destination RGB using src.a with exact div255 rounding
 * while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   e = src[4*i + c] + dst[4*i + c] - 2 * div255(src[4*i + c] * dst[4*i + c])
 *   dst[4*i + c] = div255(e * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_overlay_alpha* computes per-pixel Photoshop/CSS overlay blend
 * o = overlay(src.rgb, dst.rgb) matching kn_rgba_overlay_u8* (branching on
 * src[4*i + c] < 128) and blends onto destination RGB using src.a with exact
 * div255 rounding while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   if src[4*i + c] < 128: o = div255(2 * src[4*i + c] * dst[4*i + c])
 *   else:                  o = 255 - div255(2 * (255 - src[4*i + c]) * (255 - dst[4*i + c]))
 *   dst[4*i + c] = div255(o * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_hard_light_alpha* computes per-pixel Photoshop/CSS hard-light
 * blend h = hard_light(src.rgb, dst.rgb) matching kn_rgba_hard_light_u8*
 * (branching on dst[4*i + c] < 128) and blends onto destination RGB using
 * src.a with exact div255 rounding while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   if dst[4*i + c] < 128: h = div255(2 * src[4*i + c] * dst[4*i + c])
 *   else:                  h = 255 - div255(2 * (255 - src[4*i + c]) * (255 - dst[4*i + c]))
 *   dst[4*i + c] = div255(h * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_average_alpha* computes per-pixel rounded average
 * m = (src.rgb + dst.rgb + 1) >> 1 (matching kn_rgba_avg_u8*) and blends onto
 * destination RGB using src.a with exact div255 rounding while leaving
 * destination alpha untouched:
 *   sa = src[4*i + 3]
 *   m = (src[4*i + c] + dst[4*i + c] + 1) >> 1
 *   dst[4*i + c] = div255(m * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_negation_alpha* computes per-pixel negation blend
 * n = 255 - |255 - src.rgb - dst.rgb| and blends onto destination RGB using
 * src.a with exact div255 rounding while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   n = 255 - |255 - src[4*i + c] - dst[4*i + c]|
 *   dst[4*i + c] = div255(n * sa + dst[4*i + c] * (255 - sa))  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 *   where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * No-op when pixel_count == 0. Safe in-place (dst_rgba == src_rgba) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 *
 * kn_rgba_blend_linear_burn_alpha* computes per-pixel linear burn
 * lb = max(0, src.rgb + dst.rgb - 255) and blends onto destination RGB using
 * src.a with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_linear_dodge_alpha* computes per-pixel linear dodge
 * ld = min(255, src.rgb + dst.rgb) and blends onto destination RGB using
 * src.a with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_linear_light_alpha* computes per-pixel linear light
 * ll = clamp(dst.rgb + 2 * src.rgb - 255, 0, 255) and blends onto destination
 * RGB using src.a with exact div255 rounding while leaving destination alpha
 * untouched.
 *
 * kn_rgba_blend_pin_light_alpha* computes per-pixel pin light
 * pl = (src.rgb < 128) ? min(dst.rgb, 2 * src.rgb)
 *                      : max(dst.rgb, 2 * src.rgb - 255)
 * and blends onto destination RGB using src.a with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_hard_mix_alpha* computes per-pixel hard mix
 * hm = (src.rgb + dst.rgb >= 255) ? 255 : 0
 * and blends onto destination RGB using src.a with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_phoenix_alpha* computes per-pixel phoenix
 * ph = 255 - abs(src.rgb - dst.rgb)
 * and blends onto destination RGB using src.a with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_grain_extract_alpha* computes per-pixel grain extract
 * ge = clamp(dst.rgb - src.rgb + 128, 0, 255)
 * and blends onto destination RGB using src.a with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_grain_merge_alpha* computes per-pixel grain merge
 * gm = clamp(dst.rgb + src.rgb - 128, 0, 255)
 * and blends onto destination RGB using src.a with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_multiply_const_alpha* computes per-pixel multiply
 * m = div255(src.rgb * dst.rgb) and blends onto destination RGB using constant
 * alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_screen_const_alpha* computes per-pixel screen
 * sc = 255 - div255((255 - src.rgb) * (255 - dst.rgb)) and blends onto
 * destination RGB using constant alpha with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_difference_const_alpha* computes per-pixel difference
 * df = abs(src.rgb - dst.rgb) and blends onto destination RGB using constant
 * alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_exclusion_const_alpha* computes per-pixel exclusion
 * ex = src.rgb + dst.rgb - 2 * div255(src.rgb * dst.rgb) and blends onto
 * destination RGB using constant alpha with exact div255 rounding while
 * leaving destination alpha untouched.
 *
 * kn_rgba_blend_darken_const_alpha* computes per-pixel darken
 * dk = min(src.rgb, dst.rgb) and blends onto destination RGB using constant
 * alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_lighten_const_alpha* computes per-pixel lighten
 * lt = max(src.rgb, dst.rgb) and blends onto destination RGB using constant
 * alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_overlay_const_alpha* computes per-pixel overlay(src.rgb, dst.rgb)
 * (branching on src < 128) and blends onto destination RGB using constant alpha
 * with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_hard_light_const_alpha* computes per-pixel hard light(src.rgb, dst.rgb)
 * (branching on dst < 128) and blends onto destination RGB using constant alpha
 * with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_average_const_alpha* computes per-pixel average
 * av = (src.rgb + dst.rgb + 1) >> 1 and blends onto destination RGB using
 * constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_negation_const_alpha* computes per-pixel negation
 * ng = 255 - abs(255 - src.rgb - dst.rgb) and blends onto destination RGB using
 * constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_linear_burn_const_alpha* computes per-pixel linear burn
 * lb = max(0, src.rgb + dst.rgb - 255) and blends onto destination RGB using
 * constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_linear_dodge_const_alpha* computes per-pixel linear dodge
 * ld = min(255, src.rgb + dst.rgb) and blends onto destination RGB using
 * constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_grain_extract_const_alpha* computes per-pixel grain extract
 * ge = clamp(dst.rgb - src.rgb + 128, 0, 255) and blends onto destination RGB
 * using constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_grain_merge_const_alpha* computes per-pixel grain merge
 * gm = clamp(dst.rgb + src.rgb - 128, 0, 255) and blends onto destination RGB
 * using constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_hard_mix_const_alpha* computes per-pixel hard mix
 * hm = (src.rgb + dst.rgb >= 255) ? 255 : 0 and blends onto destination RGB
 * using constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_phoenix_const_alpha* computes per-pixel phoenix
 * ph = 255 - abs(src.rgb - dst.rgb) and blends onto destination RGB
 * using constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_linear_light_const_alpha* computes per-pixel linear light
 * ll = clamp(dst.rgb + 2 * src.rgb - 255, 0, 255) and blends onto destination RGB
 * using constant alpha with exact div255 rounding while leaving destination alpha untouched.
 *
 * kn_rgba_blend_pin_light_const_alpha* computes per-pixel pin light
 * pl = (src < 128) ? min(dst, 2 * src) : max(dst, 2 * src - 255) and blends onto
 * destination RGB using constant alpha with exact div255 rounding while leaving
 * destination alpha untouched.
 *
 * kn_rgba_blend_max_const_alpha* computes per-pixel max(src.rgb, dst.rgb) and
 * blends onto destination RGB using constant alpha with exact div255 rounding
 * while leaving destination alpha untouched.
 *
 * kn_rgba_blend_min_const_alpha* computes per-pixel min(src.rgb, dst.rgb) and
 * blends onto destination RGB using constant alpha with exact div255 rounding
 * while leaving destination alpha untouched.
 *
 * kn_vec4_scale_batch* scales count 4D float vectors (4 * count floats):
 *   out[i] = in[i] * scale
 * No-op when count == 0. Supports in-place (out == in) and unaligned pointers.
 * 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 *
 * kn_vec4_lerp_batch* linearly interpolates count 4D float vectors (4 * count
 * floats) using exact non-FMA arithmetic:
 *   out[i] = a[i] + (b[i] - a[i]) * t
 * No-op when count == 0. Supports aliasing (out == a, out == b, a == b) and
 * unaligned pointers. 0-LSB exact parity across scalar, x86_64 AVX2, and WASM
 * SIMD128.
 */

enum {
    KN_RGBA_MODE_LINEAR_GAIN = 0,
    KN_RGBA_MODE_PREMUL      = 1,
    KN_RGBA_MODE_UNPREMUL    = 2
};

uint32_t kn_frustum_cull_aabb4_scalar(const float planes[24],
                                      const float minx[4],
                                      const float miny[4],
                                      const float minz[4],
                                      const float maxx[4],
                                      const float maxy[4],
                                      const float maxz[4]);

uint32_t kn_frustum_cull_sphere4_scalar(const float planes[24],
                                        const float cx[4],
                                        const float cy[4],
                                        const float cz[4],
                                        const float r[4]);

void kn_xform_vec4_batch_scalar(float *out_xyzw,
                                const float mat[16],
                                const float *in_xyzw,
                                size_t count);

void kn_aabb_transform_batch_scalar(float *out_wmin,
                                    float *out_wmax,
                                    const float *mats,
                                    const float *in_lmin,
                                    const float *in_lmax,
                                    size_t count);

uint32_t kn_bvh_ray_slab4_scalar(const float orig[3],
                                 const float inv_dir[3],
                                 float t_max,
                                 const float minx[4],
                                 const float miny[4],
                                 const float minz[4],
                                 const float maxx[4],
                                 const float maxy[4],
                                 const float maxz[4],
                                 float out_tmin[4]);

uint32_t kn_bvh_ray_tri4_scalar(const float orig[3],
                                const float dir[3],
                                float t_max,
                                int double_sided,
                                const float *tris,
                                size_t tri_count,
                                float *out_t,
                                float *out_u,
                                float *out_w,
                                float out_normal[3],
                                int *out_index);

void kn_mat34_xform_pts4_scalar(float out_xyz[12],
                                const float mat34[12],
                                const float in_xyz[12]);

void kn_skin_mat4_blend4_scalar(float out[16],
                                const float m0[16],
                                const float m1[16],
                                const float m2[16],
                                const float m3[16],
                                const float weights[4]);

void kn_vfx_step_batch_scalar(float *px,
                              float *py,
                              float *pz,
                              const float *vx,
                              float *vy,
                              const float *vz,
                              const float *grav,
                              float *life,
                              float dt,
                              size_t count);

void kn_gltf_skin_verts_scalar(float *out_pos,
                               size_t out_pos_stride_bytes,
                               float *out_normals,
                               const float *in_pos,
                               size_t in_pos_stride_bytes,
                               const float *in_normals,
                               const uint16_t *joints,
                               const float *weights,
                               const float *joint_mats,
                               size_t joint_count,
                               size_t vertex_count);

void kn_pcm_gain_pan_s16_scalar(int16_t *out_lr,
                                const int16_t *in_lr,
                                size_t frame_count,
                                float gain,
                                float pan,
                                int mix_add);

void kn_rgba_premul_tonemap_scalar(uint8_t *out_rgba,
                                   const uint8_t *in_rgba,
                                   size_t pixel_count,
                                   float gain,
                                   int mode);

void kn_rgba_box_downsample2x_scalar(uint8_t *out_rgba,
                                     size_t out_stride_bytes,
                                     const uint8_t *in_rgba,
                                     size_t in_stride_bytes,
                                     size_t in_width,
                                     size_t in_height);

void kn_rgba_flip_y_scalar(uint8_t *out_rgba,
                           const uint8_t *in_rgba,
                           size_t width,
                           size_t height);

void kn_aabb_bounds_pts_scalar(float out_min[3],
                               float out_max[3],
                               const float *pts,
                               size_t stride_bytes,
                               size_t count);

void kn_vec3_normalize_batch_scalar(float *out_xyz,
                                    const float *in_xyz,
                                    size_t count);

void kn_mat4_mul_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count,
                              int broadcast_a);

void kn_vec3_cross_batch_scalar(float *out_xyz,
                                const float *a_xyz,
                                const float *b_xyz,
                                size_t count);

void kn_mat4_transpose4_scalar(float out[64],
                               const float in[64]);

void kn_mat4_trs_batch_scalar(float *out_mats,
                              const float *trans,
                              const float *quats,
                              const float *scales,
                              size_t count);

void kn_aabb_merge_batch_scalar(float out_min[3],
                                float out_max[3],
                                const float *in_boxes,
                                size_t stride_bytes,
                                size_t count);

void kn_vec4_dot_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count,
                              int broadcast_b);

void kn_vec3_scale_add_batch_scalar(float *out_xyz,
                                    const float *a_xyz,
                                    const float *b_xyz,
                                    float s,
                                    size_t count);

uint32_t kn_ray_sphere4_scalar(const float orig[3],
                               const float dir[3],
                               float t_max,
                               const float cx[4],
                               const float cy[4],
                               const float cz[4],
                               const float r[4],
                               float out_t[4]);

void kn_rgba_blend_over_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_rgba_blend_over_premul_scalar(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_swizzle_bgra_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_fill_u32_scalar(uint8_t *dst_rgba,
                             uint32_t rgba_u32,
                             size_t pixel_count);

void kn_rgba_unpremul_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_bilinear_row_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t dst_width,
                                 size_t src_width,
                                 uint32_t u_start_q16,
                                 uint32_t u_step_q16);

void kn_rgba_blur_h3_scalar(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            size_t width,
                            size_t height);

void kn_rgba_gray_luma_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              size_t pixel_count);

void kn_rgba_gamma_lut_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              size_t pixel_count,
                              const uint8_t lut[256]);

void kn_rgba_blur_v3_scalar(uint8_t *dst_rgba,
                            const uint8_t *row_prev,
                            const uint8_t *row_curr,
                            const uint8_t *row_next,
                            size_t width);

void kn_rgba_add_sat_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count);

void kn_rgba_lerp_u8_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            uint8_t t,
                            size_t pixel_count);

void kn_rgba_mul_tint_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             const uint8_t tint[4],
                             size_t pixel_count);

void kn_vec2_dot_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count);

void kn_rgba_alpha_scale_scalar(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t scale,
                                size_t pixel_count);

void kn_vec2_len_sq_batch_scalar(float *out,
                                 const float *v,
                                 size_t count);

void kn_rgba_invert_rgb_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_vec2_norm_batch_scalar(float *out,
                               const float *v,
                               size_t count);

void kn_rgba_threshold_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    uint8_t thresh,
                                    size_t pixel_count);

void kn_vec2_lerp_batch_scalar(float *out,
                               const float *a,
                               const float *b,
                               float t,
                               size_t count);

void kn_rgba_set_alpha_scalar(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              uint8_t alpha,
                              size_t pixel_count);

void kn_vec3_scale_batch_scalar(float *out,
                                const float *v,
                                float s,
                                size_t count);

void kn_rgba_brightness_bias_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    int delta,
                                    size_t pixel_count);

void kn_vec3_add_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count);

void kn_rgba_channel_max_rgb_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_vec3_sub_batch_scalar(float *out,
                              const float *a,
                              const float *b,
                              size_t count);

void kn_rgba_channel_min_rgb_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_sub_sat_scalar(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count);

void kn_rgba_abs_diff_scalar(uint8_t *dst_rgba,
                             const uint8_t *a_rgba,
                             const uint8_t *b_rgba,
                             size_t pixel_count);

void kn_rgba_avg_u8_scalar(uint8_t *dst_rgba,
                           const uint8_t *a_rgba,
                           const uint8_t *b_rgba,
                           size_t pixel_count);

void kn_rgba_blend_max_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count);

void kn_rgba_blend_min_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count);

void kn_rgba_multiply_u8_scalar(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count);

void kn_rgba_screen_u8_scalar(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count);

void kn_rgba_overlay_u8_scalar(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count);

void kn_rgba_hard_light_u8_scalar(uint8_t *dst_rgba,
                                  const uint8_t *a_rgba,
                                  const uint8_t *b_rgba,
                                  size_t pixel_count);

void kn_rgba_exclusion_u8_scalar(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count);

void kn_rgba_clamp_u8_scalar(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             uint8_t lo,
                             uint8_t hi,
                             size_t pixel_count);

void kn_rgba_premul_over_const_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_permute_scalar(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            uint8_t p0,
                            uint8_t p1,
                            uint8_t p2,
                            uint8_t p3,
                            size_t pixel_count);

void kn_rgba_copy_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_invert_alpha_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_copy_alpha_only_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_fill_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        uint8_t r,
                                        uint8_t g,
                                        uint8_t b,
                                        size_t pixel_count);

void kn_rgba_soft_mask_u8_scalar(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 const uint8_t *mask,
                                 size_t pixel_count);

void kn_rgba_premul_alpha_const_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count);

void kn_rgba_blend_add_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_lerp_alpha_scalar(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_rgba_blend_add_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_lerp_rgb_keep_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t t,
                                        size_t pixel_count);

void kn_rgba_blend_sub_alpha_scalar(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_blend_sub_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_blend_multiply_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_blend_screen_alpha_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_darken_alpha_scalar(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_lighten_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_difference_alpha_scalar(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_exclusion_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_overlay_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_hard_light_alpha_scalar(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_average_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_negation_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_blend_linear_burn_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_linear_dodge_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count);

void kn_rgba_blend_linear_light_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count);

void kn_rgba_blend_pin_light_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_hard_mix_alpha_scalar(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_blend_phoenix_alpha_scalar(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_grain_extract_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count);

void kn_rgba_blend_grain_merge_alpha_scalar(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_multiply_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_blend_screen_const_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_difference_const_alpha_scalar(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_exclusion_const_alpha_scalar(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_darken_const_alpha_scalar(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_lighten_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_overlay_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_hard_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_average_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_negation_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_blend_linear_burn_const_alpha_scalar(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_linear_dodge_const_alpha_scalar(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count);

void kn_rgba_blend_grain_extract_const_alpha_scalar(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count);

void kn_rgba_blend_grain_merge_const_alpha_scalar(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_hard_mix_const_alpha_scalar(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_blend_phoenix_const_alpha_scalar(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_linear_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count);

void kn_rgba_blend_pin_light_const_alpha_scalar(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_max_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_blend_min_const_alpha_scalar(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_vec4_scale_batch_scalar(float *out_xyzw,
                                const float *in_xyzw,
                                float scale,
                                size_t count);

void kn_vec4_lerp_batch_scalar(float *out_xyzw,
                               const float *a_xyzw,
                               const float *b_xyzw,
                               float t,
                               size_t count);

uint32_t kn_frustum_cull_aabb4(const float planes[24],
                               const float minx[4],
                               const float miny[4],
                               const float minz[4],
                               const float maxx[4],
                               const float maxy[4],
                               const float maxz[4]);

uint32_t kn_frustum_cull_sphere4(const float planes[24],
                                 const float cx[4],
                                 const float cy[4],
                                 const float cz[4],
                                 const float r[4]);

void kn_xform_vec4_batch(float *out_xyzw,
                         const float mat[16],
                         const float *in_xyzw,
                         size_t count);

void kn_aabb_transform_batch(float *out_wmin,
                             float *out_wmax,
                             const float *mats,
                             const float *in_lmin,
                             const float *in_lmax,
                             size_t count);

uint32_t kn_bvh_ray_slab4(const float orig[3],
                          const float inv_dir[3],
                          float t_max,
                          const float minx[4],
                          const float miny[4],
                          const float minz[4],
                          const float maxx[4],
                          const float maxy[4],
                          const float maxz[4],
                          float out_tmin[4]);

uint32_t kn_bvh_ray_tri4(const float orig[3],
                         const float dir[3],
                         float t_max,
                         int double_sided,
                         const float *tris,
                         size_t tri_count,
                         float *out_t,
                         float *out_u,
                         float *out_w,
                         float out_normal[3],
                         int *out_index);

void kn_mat34_xform_pts4(float out_xyz[12],
                         const float mat34[12],
                         const float in_xyz[12]);

void kn_skin_mat4_blend4(float out[16],
                         const float m0[16],
                         const float m1[16],
                         const float m2[16],
                         const float m3[16],
                         const float weights[4]);

void kn_vfx_step_batch(float *px,
                       float *py,
                       float *pz,
                       const float *vx,
                       float *vy,
                       const float *vz,
                       const float *grav,
                       float *life,
                       float dt,
                       size_t count);

void kn_gltf_skin_verts(float *out_pos,
                        size_t out_pos_stride_bytes,
                        float *out_normals,
                        const float *in_pos,
                        size_t in_pos_stride_bytes,
                        const float *in_normals,
                        const uint16_t *joints,
                        const float *weights,
                        const float *joint_mats,
                        size_t joint_count,
                        size_t vertex_count);

void kn_pcm_gain_pan_s16(int16_t *out_lr,
                         const int16_t *in_lr,
                         size_t frame_count,
                         float gain,
                         float pan,
                         int mix_add);

void kn_rgba_premul_tonemap(uint8_t *out_rgba,
                            const uint8_t *in_rgba,
                            size_t pixel_count,
                            float gain,
                            int mode);

void kn_rgba_box_downsample2x(uint8_t *out_rgba,
                              size_t out_stride_bytes,
                              const uint8_t *in_rgba,
                              size_t in_stride_bytes,
                              size_t in_width,
                              size_t in_height);

void kn_rgba_flip_y(uint8_t *out_rgba,
                    const uint8_t *in_rgba,
                    size_t width,
                    size_t height);

void kn_aabb_bounds_pts(float out_min[3],
                        float out_max[3],
                        const float *pts,
                        size_t stride_bytes,
                        size_t count);

void kn_vec3_normalize_batch(float *out_xyz,
                             const float *in_xyz,
                             size_t count);

void kn_mat4_mul_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count,
                       int broadcast_a);

void kn_vec3_cross_batch(float *out_xyz,
                         const float *a_xyz,
                         const float *b_xyz,
                         size_t count);

void kn_mat4_transpose4(float out[64],
                        const float in[64]);

void kn_mat4_trs_batch(float *out_mats,
                       const float *trans,
                       const float *quats,
                       const float *scales,
                       size_t count);

void kn_aabb_merge_batch(float out_min[3],
                         float out_max[3],
                         const float *in_boxes,
                         size_t stride_bytes,
                         size_t count);

void kn_vec4_dot_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count,
                       int broadcast_b);

void kn_vec3_scale_add_batch(float *out_xyz,
                             const float *a_xyz,
                             const float *b_xyz,
                             float s,
                             size_t count);

uint32_t kn_ray_sphere4(const float orig[3],
                        const float dir[3],
                        float t_max,
                        const float cx[4],
                        const float cy[4],
                        const float cz[4],
                        const float r[4],
                        float out_t[4]);

void kn_rgba_blend_over(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count);

void kn_rgba_blend_over_premul(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_rgba_swizzle_bgra(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t pixel_count);

void kn_rgba_fill_u32(uint8_t *dst_rgba,
                      uint32_t rgba_u32,
                      size_t pixel_count);

void kn_rgba_unpremul(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      size_t pixel_count);

void kn_rgba_bilinear_row(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t dst_width,
                          size_t src_width,
                          uint32_t u_start_q16,
                          uint32_t u_step_q16);

void kn_rgba_blur_h3(uint8_t *dst_rgba,
                     const uint8_t *src_rgba,
                     size_t width,
                     size_t height);

void kn_rgba_gray_luma(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       size_t pixel_count);

void kn_rgba_gamma_lut(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       size_t pixel_count,
                       const uint8_t lut[256]);

void kn_rgba_blur_v3(uint8_t *dst_rgba,
                     const uint8_t *row_prev,
                     const uint8_t *row_curr,
                     const uint8_t *row_next,
                     size_t width);

void kn_rgba_add_sat(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     size_t pixel_count);

void kn_rgba_lerp_u8(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     uint8_t t,
                     size_t pixel_count);

void kn_rgba_mul_tint(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      const uint8_t tint[4],
                      size_t pixel_count);

void kn_vec2_dot_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count);

void kn_rgba_alpha_scale(uint8_t *dst_rgba,
                         const uint8_t *src_rgba,
                         uint8_t scale,
                         size_t pixel_count);

void kn_vec2_len_sq_batch(float *out,
                          const float *v,
                          size_t count);

void kn_rgba_invert_rgb(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count);

void kn_vec2_norm_batch(float *out,
                        const float *v,
                        size_t count);

void kn_rgba_threshold_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             uint8_t thresh,
                             size_t pixel_count);

void kn_vec2_lerp_batch(float *out,
                        const float *a,
                        const float *b,
                        float t,
                        size_t count);

void kn_rgba_set_alpha(uint8_t *dst_rgba,
                       const uint8_t *src_rgba,
                       uint8_t alpha,
                       size_t pixel_count);

void kn_vec3_scale_batch(float *out,
                         const float *v,
                         float s,
                         size_t count);

void kn_rgba_brightness_bias(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             int delta,
                             size_t pixel_count);

void kn_vec3_add_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count);

void kn_rgba_channel_max_rgb(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_vec3_sub_batch(float *out,
                       const float *a,
                       const float *b,
                       size_t count);

void kn_rgba_channel_min_rgb(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_sub_sat(uint8_t *dst_rgba,
                     const uint8_t *a_rgba,
                     const uint8_t *b_rgba,
                     size_t pixel_count);

void kn_rgba_abs_diff(uint8_t *dst_rgba,
                      const uint8_t *a_rgba,
                      const uint8_t *b_rgba,
                      size_t pixel_count);

void kn_rgba_avg_u8(uint8_t *dst_rgba,
                    const uint8_t *a_rgba,
                    const uint8_t *b_rgba,
                    size_t pixel_count);

void kn_rgba_blend_max(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count);

void kn_rgba_blend_min(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count);

void kn_rgba_multiply_u8(uint8_t *dst_rgba,
                         const uint8_t *a_rgba,
                         const uint8_t *b_rgba,
                         size_t pixel_count);

void kn_rgba_screen_u8(uint8_t *dst_rgba,
                       const uint8_t *a_rgba,
                       const uint8_t *b_rgba,
                       size_t pixel_count);

void kn_rgba_overlay_u8(uint8_t *dst_rgba,
                        const uint8_t *a_rgba,
                        const uint8_t *b_rgba,
                        size_t pixel_count);

void kn_rgba_hard_light_u8(uint8_t *dst_rgba,
                           const uint8_t *a_rgba,
                           const uint8_t *b_rgba,
                           size_t pixel_count);

void kn_rgba_exclusion_u8(uint8_t *dst_rgba,
                          const uint8_t *a_rgba,
                          const uint8_t *b_rgba,
                          size_t pixel_count);

void kn_rgba_clamp_u8(uint8_t *dst_rgba,
                      const uint8_t *src_rgba,
                      uint8_t lo,
                      uint8_t hi,
                      size_t pixel_count);

void kn_rgba_premul_over_const_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     uint8_t alpha,
                                     size_t pixel_count);

void kn_rgba_permute(uint8_t *dst_rgba,
                     const uint8_t *src_rgba,
                     uint8_t p0,
                     uint8_t p1,
                     uint8_t p2,
                     uint8_t p3,
                     size_t pixel_count);

void kn_rgba_copy_rgb_keep_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_invert_alpha(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t pixel_count);

void kn_rgba_copy_alpha_only(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_fill_rgb_keep_alpha(uint8_t *dst_rgba,
                                 uint8_t r,
                                 uint8_t g,
                                 uint8_t b,
                                 size_t pixel_count);

void kn_rgba_soft_mask_u8(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          const uint8_t *mask,
                          size_t pixel_count);

void kn_rgba_premul_alpha_const(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t alpha,
                                size_t pixel_count);

void kn_rgba_blend_add_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_lerp_alpha(uint8_t *dst_rgba,
                        const uint8_t *src_rgba,
                        size_t pixel_count);

void kn_rgba_blend_add_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count);

void kn_rgba_lerp_rgb_keep_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 uint8_t t,
                                 size_t pixel_count);

void kn_rgba_blend_sub_alpha(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_blend_sub_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count);

void kn_rgba_blend_multiply_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_screen_alpha(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count);

void kn_rgba_blend_darken_alpha(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count);

void kn_rgba_blend_lighten_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_blend_difference_alpha(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_blend_exclusion_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count);

void kn_rgba_blend_overlay_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_blend_hard_light_alpha(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_blend_average_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_blend_negation_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_linear_burn_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count);

void kn_rgba_blend_linear_dodge_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_linear_light_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_pin_light_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   size_t pixel_count);

void kn_rgba_blend_hard_mix_alpha(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_phoenix_alpha(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_blend_grain_extract_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_grain_merge_alpha(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count);

void kn_rgba_blend_multiply_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_blend_screen_const_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      uint8_t alpha,
                                      size_t pixel_count);

void kn_rgba_blend_difference_const_alpha(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_blend_exclusion_const_alpha(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         uint8_t alpha,
                                         size_t pixel_count);

void kn_rgba_blend_darken_const_alpha(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      uint8_t alpha,
                                      size_t pixel_count);

void kn_rgba_blend_lighten_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count);

void kn_rgba_blend_overlay_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count);

void kn_rgba_blend_hard_light_const_alpha(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_blend_average_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count);

void kn_rgba_blend_negation_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_blend_linear_burn_const_alpha(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count);

void kn_rgba_blend_linear_dodge_const_alpha(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_grain_extract_const_alpha(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_grain_merge_const_alpha(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count);

void kn_rgba_blend_hard_mix_const_alpha(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_blend_phoenix_const_alpha(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t alpha,
                                       size_t pixel_count);

void kn_rgba_blend_linear_light_const_alpha(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_pin_light_const_alpha(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         uint8_t alpha,
                                         size_t pixel_count);

void kn_rgba_blend_max_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count);

void kn_rgba_blend_min_const_alpha(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t alpha,
                                   size_t pixel_count);

void kn_vec4_scale_batch(float *out_xyzw,
                         const float *in_xyzw,
                         float scale,
                         size_t count);

void kn_vec4_lerp_batch(float *out_xyzw,
                        const float *a_xyzw,
                        const float *b_xyzw,
                        float t,
                        size_t count);

int kn_client_asm_has_avx2_fma(void);
const char *kn_client_asm_backend_name(void);

#if defined(__x86_64__) || defined(_M_X64)
uint32_t kn_frustum_cull_aabb4_avx2(const float planes[24],
                                    const float minx[4],
                                    const float miny[4],
                                    const float minz[4],
                                    const float maxx[4],
                                    const float maxy[4],
                                    const float maxz[4]);

uint32_t kn_frustum_cull_sphere4_avx2(const float planes[24],
                                      const float cx[4],
                                      const float cy[4],
                                      const float cz[4],
                                      const float r[4]);

void kn_xform_vec4_batch_avx2(float *out_xyzw,
                              const float mat[16],
                              const float *in_xyzw,
                              size_t count);

void kn_aabb_transform_batch_avx2(float *out_wmin,
                                  float *out_wmax,
                                  const float *mats,
                                  const float *in_lmin,
                                  const float *in_lmax,
                                  size_t count);

uint32_t kn_bvh_ray_slab4_avx2(const float orig[3],
                               const float inv_dir[3],
                               float t_max,
                               const float minx[4],
                               const float miny[4],
                               const float minz[4],
                               const float maxx[4],
                               const float maxy[4],
                               const float maxz[4],
                               float out_tmin[4]);

uint32_t kn_bvh_ray_tri4_avx2(const float orig[3],
                              const float dir[3],
                              float t_max,
                              int double_sided,
                              const float *tris,
                              size_t tri_count,
                              float *out_t,
                              float *out_u,
                              float *out_w,
                              float out_normal[3],
                              int *out_index);

void kn_mat34_xform_pts4_avx2(float out_xyz[12],
                              const float mat34[12],
                              const float in_xyz[12]);

void kn_skin_mat4_blend4_avx2(float out[16],
                              const float m0[16],
                              const float m1[16],
                              const float m2[16],
                              const float m3[16],
                              const float weights[4]);

void kn_vfx_step_batch_avx2(float *px,
                            float *py,
                            float *pz,
                            const float *vx,
                            float *vy,
                            const float *vz,
                            const float *grav,
                            float *life,
                            float dt,
                            size_t count);

void kn_gltf_skin_verts_avx2(float *out_pos,
                             size_t out_pos_stride_bytes,
                             float *out_normals,
                             const float *in_pos,
                             size_t in_pos_stride_bytes,
                             const float *in_normals,
                             const uint16_t *joints,
                             const float *weights,
                             const float *joint_mats,
                             size_t joint_count,
                             size_t vertex_count);

void kn_pcm_gain_pan_s16_avx2(int16_t *out_lr,
                              const int16_t *in_lr,
                              size_t frame_count,
                              float gain,
                              float pan,
                              int mix_add);

void kn_rgba_premul_tonemap_avx2(uint8_t *out_rgba,
                                 const uint8_t *in_rgba,
                                 size_t pixel_count,
                                 float gain,
                                 int mode);

void kn_rgba_box_downsample2x_avx2(uint8_t *out_rgba,
                                   size_t out_stride_bytes,
                                   const uint8_t *in_rgba,
                                   size_t in_stride_bytes,
                                   size_t in_width,
                                   size_t in_height);

void kn_rgba_flip_y_avx2(uint8_t *out_rgba,
                         const uint8_t *in_rgba,
                         size_t width,
                         size_t height);

void kn_aabb_bounds_pts_avx2(float out_min[3],
                             float out_max[3],
                             const float *pts,
                             size_t stride_bytes,
                             size_t count);

void kn_vec3_normalize_batch_avx2(float *out_xyz,
                                  const float *in_xyz,
                                  size_t count);

void kn_mat4_mul_batch_avx2(float *out,
                            const float *a,
                            const float *b,
                            size_t count,
                            int broadcast_a);

void kn_vec3_cross_batch_avx2(float *out_xyz,
                              const float *a_xyz,
                              const float *b_xyz,
                              size_t count);

void kn_mat4_transpose4_avx2(float out[64],
                             const float in[64]);

void kn_mat4_trs_batch_avx2(float *out_mats,
                            const float *trans,
                            const float *quats,
                            const float *scales,
                            size_t count);

void kn_aabb_merge_batch_avx2(float out_min[3],
                              float out_max[3],
                              const float *in_boxes,
                              size_t stride_bytes,
                              size_t count);

void kn_vec4_dot_batch_avx2(float *out,
                            const float *a,
                            const float *b,
                            size_t count,
                            int broadcast_b);

void kn_vec3_scale_add_batch_avx2(float *out_xyz,
                                  const float *a_xyz,
                                  const float *b_xyz,
                                  float s,
                                  size_t count);

uint32_t kn_ray_sphere4_avx2(const float orig[3],
                             const float dir[3],
                             float t_max,
                             const float cx[4],
                             const float cy[4],
                             const float cz[4],
                             const float r[4],
                             float out_t[4]);

void kn_rgba_blend_over_avx2(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_blend_over_premul_avx2(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_swizzle_bgra_avx2(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_rgba_fill_u32_avx2(uint8_t *dst_rgba,
                           uint32_t rgba_u32,
                           size_t pixel_count);

void kn_rgba_unpremul_avx2(uint8_t *dst_rgba,
                           const uint8_t *src_rgba,
                           size_t pixel_count);

void kn_rgba_bilinear_row_avx2(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t dst_width,
                               size_t src_width,
                               uint32_t u_start_q16,
                               uint32_t u_step_q16);

void kn_rgba_blur_h3_avx2(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          size_t width,
                          size_t height);

void kn_rgba_gray_luma_avx2(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            size_t pixel_count);

void kn_rgba_gamma_lut_avx2(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            size_t pixel_count,
                            const uint8_t lut[256]);

void kn_rgba_blur_v3_avx2(uint8_t *dst_rgba,
                          const uint8_t *row_prev,
                          const uint8_t *row_curr,
                          const uint8_t *row_next,
                          size_t width);

void kn_rgba_add_sat_avx2(uint8_t *dst_rgba,
                          const uint8_t *a_rgba,
                          const uint8_t *b_rgba,
                          size_t pixel_count);

void kn_rgba_lerp_u8_avx2(uint8_t *dst_rgba,
                          const uint8_t *a_rgba,
                          const uint8_t *b_rgba,
                          uint8_t t,
                          size_t pixel_count);

void kn_rgba_mul_tint_avx2(uint8_t *dst_rgba,
                           const uint8_t *src_rgba,
                           const uint8_t tint[4],
                           size_t pixel_count);

void kn_vec2_dot_batch_avx2(float *out,
                            const float *a,
                            const float *b,
                            size_t count);

void kn_rgba_alpha_scale_avx2(uint8_t *dst_rgba,
                              const uint8_t *src_rgba,
                              uint8_t scale,
                              size_t pixel_count);

void kn_vec2_len_sq_batch_avx2(float *out,
                               const float *v,
                               size_t count);

void kn_rgba_invert_rgb_avx2(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_vec2_norm_batch_avx2(float *out,
                             const float *v,
                             size_t count);

void kn_rgba_threshold_alpha_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  uint8_t thresh,
                                  size_t pixel_count);

void kn_vec2_lerp_batch_avx2(float *out,
                             const float *a,
                             const float *b,
                             float t,
                             size_t count);

void kn_rgba_set_alpha_avx2(uint8_t *dst_rgba,
                            const uint8_t *src_rgba,
                            uint8_t alpha,
                            size_t pixel_count);

void kn_vec3_scale_batch_avx2(float *out,
                              const float *v,
                              float s,
                              size_t count);

void kn_rgba_brightness_bias_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  int delta,
                                  size_t pixel_count);

void kn_vec3_add_batch_avx2(float *out,
                            const float *a,
                            const float *b,
                            size_t count);

void kn_rgba_channel_max_rgb_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_vec3_sub_batch_avx2(float *out,
                            const float *a,
                            const float *b,
                            size_t count);

void kn_rgba_channel_min_rgb_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_sub_sat_avx2(uint8_t *dst_rgba,
                          const uint8_t *a_rgba,
                          const uint8_t *b_rgba,
                          size_t pixel_count);

void kn_rgba_abs_diff_avx2(uint8_t *dst_rgba,
                           const uint8_t *a_rgba,
                           const uint8_t *b_rgba,
                           size_t pixel_count);

void kn_rgba_avg_u8_avx2(uint8_t *dst_rgba,
                         const uint8_t *a_rgba,
                         const uint8_t *b_rgba,
                         size_t pixel_count);

void kn_rgba_blend_max_avx2(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count);

void kn_rgba_blend_min_avx2(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count);

void kn_rgba_multiply_u8_avx2(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count);

void kn_rgba_screen_u8_avx2(uint8_t *dst_rgba,
                            const uint8_t *a_rgba,
                            const uint8_t *b_rgba,
                            size_t pixel_count);

void kn_rgba_overlay_u8_avx2(uint8_t *dst_rgba,
                             const uint8_t *a_rgba,
                             const uint8_t *b_rgba,
                             size_t pixel_count);

void kn_rgba_hard_light_u8_avx2(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count);

void kn_rgba_exclusion_u8_avx2(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count);

void kn_rgba_clamp_u8_avx2(uint8_t *dst_rgba,
                           const uint8_t *src_rgba,
                           uint8_t lo,
                           uint8_t hi,
                           size_t pixel_count);

void kn_rgba_premul_over_const_alpha_avx2(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_permute_avx2(uint8_t *dst_rgba,
                          const uint8_t *src_rgba,
                          uint8_t p0,
                          uint8_t p1,
                          uint8_t p2,
                          uint8_t p3,
                          size_t pixel_count);

void kn_rgba_copy_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_invert_alpha_avx2(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t pixel_count);

void kn_rgba_copy_alpha_only_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_fill_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                      uint8_t r,
                                      uint8_t g,
                                      uint8_t b,
                                      size_t pixel_count);

void kn_rgba_soft_mask_u8_avx2(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               const uint8_t *mask,
                               size_t pixel_count);

void kn_rgba_premul_alpha_const_avx2(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     uint8_t alpha,
                                     size_t pixel_count);

void kn_rgba_blend_add_alpha_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_lerp_alpha_avx2(uint8_t *dst_rgba,
                             const uint8_t *src_rgba,
                             size_t pixel_count);

void kn_rgba_blend_add_const_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_lerp_rgb_keep_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      uint8_t t,
                                      size_t pixel_count);

void kn_rgba_blend_sub_alpha_avx2(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_sub_const_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_blend_multiply_alpha_avx2(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_screen_alpha_avx2(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count);

void kn_rgba_blend_darken_alpha_avx2(uint8_t *dst_rgba,
                                     const uint8_t *src_rgba,
                                     size_t pixel_count);

void kn_rgba_blend_lighten_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_difference_alpha_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_blend_exclusion_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_overlay_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_hard_light_alpha_avx2(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_blend_average_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_negation_alpha_avx2(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_linear_burn_alpha_avx2(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_linear_dodge_alpha_avx2(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_linear_light_alpha_avx2(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_pin_light_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        size_t pixel_count);

void kn_rgba_blend_hard_mix_alpha_avx2(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_phoenix_alpha_avx2(uint8_t *dst_rgba,
                                      const uint8_t *src_rgba,
                                      size_t pixel_count);

void kn_rgba_blend_grain_extract_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_grain_merge_alpha_avx2(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_multiply_const_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_screen_const_alpha_avx2(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count);

void kn_rgba_blend_difference_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_blend_exclusion_const_alpha_avx2(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_darken_const_alpha_avx2(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t alpha,
                                           size_t pixel_count);

void kn_rgba_blend_lighten_const_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_overlay_const_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_hard_light_const_alpha_avx2(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_blend_average_const_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_negation_const_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_linear_burn_const_alpha_avx2(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_linear_dodge_const_alpha_avx2(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_grain_extract_const_alpha_avx2(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_grain_merge_const_alpha_avx2(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_hard_mix_const_alpha_avx2(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_phoenix_const_alpha_avx2(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            uint8_t alpha,
                                            size_t pixel_count);

void kn_rgba_blend_linear_light_const_alpha_avx2(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_pin_light_const_alpha_avx2(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              uint8_t alpha,
                                              size_t pixel_count);

void kn_rgba_blend_max_const_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_rgba_blend_min_const_alpha_avx2(uint8_t *dst_rgba,
                                        const uint8_t *src_rgba,
                                        uint8_t alpha,
                                        size_t pixel_count);

void kn_vec4_scale_batch_avx2(float *out_xyzw,
                              const float *in_xyzw,
                              float scale,
                              size_t count);

void kn_vec4_lerp_batch_avx2(float *out_xyzw,
                             const float *a_xyzw,
                             const float *b_xyzw,
                             float t,
                             size_t count);
#endif

#if defined(__wasm_simd128__)
uint32_t kn_frustum_cull_aabb4_wasm_simd(const float planes[24],
                                         const float minx[4],
                                         const float miny[4],
                                         const float minz[4],
                                         const float maxx[4],
                                         const float maxy[4],
                                         const float maxz[4]);

uint32_t kn_frustum_cull_sphere4_wasm_simd(const float planes[24],
                                           const float cx[4],
                                           const float cy[4],
                                           const float cz[4],
                                           const float r[4]);

void kn_xform_vec4_batch_wasm_simd(float *out_xyzw,
                                   const float mat[16],
                                   const float *in_xyzw,
                                   size_t count);

void kn_aabb_transform_batch_wasm_simd(float *out_wmin,
                                       float *out_wmax,
                                       const float *mats,
                                       const float *in_lmin,
                                       const float *in_lmax,
                                       size_t count);

uint32_t kn_bvh_ray_slab4_wasm_simd(const float orig[3],
                                    const float inv_dir[3],
                                    float t_max,
                                    const float minx[4],
                                    const float miny[4],
                                    const float minz[4],
                                    const float maxx[4],
                                    const float maxy[4],
                                    const float maxz[4],
                                    float out_tmin[4]);

uint32_t kn_bvh_ray_tri4_wasm_simd(const float orig[3],
                                   const float dir[3],
                                   float t_max,
                                   int double_sided,
                                   const float *tris,
                                   size_t tri_count,
                                   float *out_t,
                                   float *out_u,
                                   float *out_w,
                                   float out_normal[3],
                                   int *out_index);

void kn_mat34_xform_pts4_wasm_simd(float out_xyz[12],
                                   const float mat34[12],
                                   const float in_xyz[12]);

void kn_skin_mat4_blend4_wasm_simd(float out[16],
                                   const float m0[16],
                                   const float m1[16],
                                   const float m2[16],
                                   const float m3[16],
                                   const float weights[4]);

void kn_vfx_step_batch_wasm_simd(float *px,
                                 float *py,
                                 float *pz,
                                 const float *vx,
                                 float *vy,
                                 const float *vz,
                                 const float *grav,
                                 float *life,
                                 float dt,
                                 size_t count);

void kn_gltf_skin_verts_wasm_simd(float *out_pos,
                                  size_t out_pos_stride_bytes,
                                  float *out_normals,
                                  const float *in_pos,
                                  size_t in_pos_stride_bytes,
                                  const float *in_normals,
                                  const uint16_t *joints,
                                  const float *weights,
                                  const float *joint_mats,
                                  size_t joint_count,
                                  size_t vertex_count);

void kn_pcm_gain_pan_s16_wasm_simd(int16_t *out_lr,
                                   const int16_t *in_lr,
                                   size_t frame_count,
                                   float gain,
                                   float pan,
                                   int mix_add);

void kn_rgba_premul_tonemap_wasm_simd(uint8_t *out_rgba,
                                      const uint8_t *in_rgba,
                                      size_t pixel_count,
                                      float gain,
                                      int mode);

void kn_rgba_box_downsample2x_wasm_simd(uint8_t *out_rgba,
                                        size_t out_stride_bytes,
                                        const uint8_t *in_rgba,
                                        size_t in_stride_bytes,
                                        size_t in_width,
                                        size_t in_height);

void kn_rgba_flip_y_wasm_simd(uint8_t *out_rgba,
                              const uint8_t *in_rgba,
                              size_t width,
                              size_t height);

void kn_aabb_bounds_pts_wasm_simd(float out_min[3],
                                  float out_max[3],
                                  const float *pts,
                                  size_t stride_bytes,
                                  size_t count);

void kn_vec3_normalize_batch_wasm_simd(float *out_xyz,
                                       const float *in_xyz,
                                       size_t count);

void kn_mat4_mul_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count,
                                 int broadcast_a);

void kn_vec3_cross_batch_wasm_simd(float *out_xyz,
                                   const float *a_xyz,
                                   const float *b_xyz,
                                   size_t count);

void kn_mat4_transpose4_wasm_simd(float out[64],
                                  const float in[64]);

void kn_mat4_trs_batch_wasm_simd(float *out_mats,
                                 const float *trans,
                                 const float *quats,
                                 const float *scales,
                                 size_t count);

void kn_aabb_merge_batch_wasm_simd(float out_min[3],
                                   float out_max[3],
                                   const float *in_boxes,
                                   size_t stride_bytes,
                                   size_t count);

void kn_vec4_dot_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count,
                                 int broadcast_b);

void kn_vec3_scale_add_batch_wasm_simd(float *out_xyz,
                                       const float *a_xyz,
                                       const float *b_xyz,
                                       float s,
                                       size_t count);

uint32_t kn_ray_sphere4_wasm_simd(const float orig[3],
                                  const float dir[3],
                                  float t_max,
                                  const float cx[4],
                                  const float cy[4],
                                  const float cz[4],
                                  const float r[4],
                                  float out_t[4]);

void kn_rgba_blend_over_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_over_premul_wasm_simd(uint8_t *dst_rgba,
                                         const uint8_t *src_rgba,
                                         size_t pixel_count);

void kn_rgba_swizzle_bgra_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_fill_u32_wasm_simd(uint8_t *dst_rgba,
                                uint32_t rgba_u32,
                                size_t pixel_count);

void kn_rgba_unpremul_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                size_t pixel_count);

void kn_rgba_bilinear_row_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t dst_width,
                                    size_t src_width,
                                    uint32_t u_start_q16,
                                    uint32_t u_step_q16);

void kn_rgba_blur_h3_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               size_t width,
                               size_t height);

void kn_rgba_gray_luma_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count);

void kn_rgba_gamma_lut_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 size_t pixel_count,
                                 const uint8_t lut[256]);

void kn_rgba_blur_v3_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *row_prev,
                               const uint8_t *row_curr,
                               const uint8_t *row_next,
                               size_t width);

void kn_rgba_add_sat_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count);

void kn_rgba_lerp_u8_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               uint8_t t,
                               size_t pixel_count);

void kn_rgba_mul_tint_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                const uint8_t tint[4],
                                size_t pixel_count);

void kn_vec2_dot_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count);

void kn_rgba_alpha_scale_wasm_simd(uint8_t *dst_rgba,
                                   const uint8_t *src_rgba,
                                   uint8_t scale,
                                   size_t pixel_count);

void kn_vec2_len_sq_batch_wasm_simd(float *out,
                                    const float *v,
                                    size_t count);

void kn_rgba_invert_rgb_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_vec2_norm_batch_wasm_simd(float *out,
                                  const float *v,
                                  size_t count);

void kn_rgba_threshold_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       uint8_t thresh,
                                       size_t pixel_count);

void kn_vec2_lerp_batch_wasm_simd(float *out,
                                  const float *a,
                                  const float *b,
                                  float t,
                                  size_t count);

void kn_rgba_set_alpha_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *src_rgba,
                                 uint8_t alpha,
                                 size_t pixel_count);

void kn_vec3_scale_batch_wasm_simd(float *out,
                                   const float *v,
                                   float s,
                                   size_t count);

void kn_rgba_brightness_bias_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       int delta,
                                       size_t pixel_count);

void kn_vec3_add_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count);

void kn_rgba_channel_max_rgb_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_vec3_sub_batch_wasm_simd(float *out,
                                 const float *a,
                                 const float *b,
                                 size_t count);

void kn_rgba_channel_min_rgb_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_sub_sat_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *a_rgba,
                               const uint8_t *b_rgba,
                               size_t pixel_count);

void kn_rgba_abs_diff_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *a_rgba,
                                const uint8_t *b_rgba,
                                size_t pixel_count);

void kn_rgba_avg_u8_wasm_simd(uint8_t *dst_rgba,
                              const uint8_t *a_rgba,
                              const uint8_t *b_rgba,
                              size_t pixel_count);

void kn_rgba_blend_max_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count);

void kn_rgba_blend_min_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count);

void kn_rgba_multiply_u8_wasm_simd(uint8_t *dst_rgba,
                                   const uint8_t *a_rgba,
                                   const uint8_t *b_rgba,
                                   size_t pixel_count);

void kn_rgba_screen_u8_wasm_simd(uint8_t *dst_rgba,
                                 const uint8_t *a_rgba,
                                 const uint8_t *b_rgba,
                                 size_t pixel_count);

void kn_rgba_overlay_u8_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *a_rgba,
                                  const uint8_t *b_rgba,
                                  size_t pixel_count);

void kn_rgba_hard_light_u8_wasm_simd(uint8_t *dst_rgba,
                                     const uint8_t *a_rgba,
                                     const uint8_t *b_rgba,
                                     size_t pixel_count);

void kn_rgba_exclusion_u8_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *a_rgba,
                                    const uint8_t *b_rgba,
                                    size_t pixel_count);

void kn_rgba_clamp_u8_wasm_simd(uint8_t *dst_rgba,
                                const uint8_t *src_rgba,
                                uint8_t lo,
                                uint8_t hi,
                                size_t pixel_count);

void kn_rgba_premul_over_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               uint8_t alpha,
                                               size_t pixel_count);

void kn_rgba_permute_wasm_simd(uint8_t *dst_rgba,
                               const uint8_t *src_rgba,
                               uint8_t p0,
                               uint8_t p1,
                               uint8_t p2,
                               uint8_t p3,
                               size_t pixel_count);

void kn_rgba_copy_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_invert_alpha_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    size_t pixel_count);

void kn_rgba_copy_alpha_only_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_fill_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           uint8_t r,
                                           uint8_t g,
                                           uint8_t b,
                                           size_t pixel_count);

void kn_rgba_soft_mask_u8_wasm_simd(uint8_t *dst_rgba,
                                    const uint8_t *src_rgba,
                                    const uint8_t *mask,
                                    size_t pixel_count);

void kn_rgba_premul_alpha_const_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          uint8_t alpha,
                                          size_t pixel_count);

void kn_rgba_blend_add_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_lerp_alpha_wasm_simd(uint8_t *dst_rgba,
                                  const uint8_t *src_rgba,
                                  size_t pixel_count);

void kn_rgba_blend_add_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_lerp_rgb_keep_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           uint8_t t,
                                           size_t pixel_count);

void kn_rgba_blend_sub_alpha_wasm_simd(uint8_t *dst_rgba,
                                       const uint8_t *src_rgba,
                                       size_t pixel_count);

void kn_rgba_blend_sub_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_multiply_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_screen_alpha_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_darken_alpha_wasm_simd(uint8_t *dst_rgba,
                                          const uint8_t *src_rgba,
                                          size_t pixel_count);

void kn_rgba_blend_lighten_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_difference_alpha_wasm_simd(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count);

void kn_rgba_blend_exclusion_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count);

void kn_rgba_blend_overlay_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_hard_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                              const uint8_t *src_rgba,
                                              size_t pixel_count);

void kn_rgba_blend_average_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_negation_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_linear_burn_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count);

void kn_rgba_blend_linear_dodge_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count);

void kn_rgba_blend_linear_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                size_t pixel_count);

void kn_rgba_blend_pin_light_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             size_t pixel_count);

void kn_rgba_blend_hard_mix_alpha_wasm_simd(uint8_t *dst_rgba,
                                            const uint8_t *src_rgba,
                                            size_t pixel_count);

void kn_rgba_blend_phoenix_alpha_wasm_simd(uint8_t *dst_rgba,
                                           const uint8_t *src_rgba,
                                           size_t pixel_count);

void kn_rgba_blend_grain_extract_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 size_t pixel_count);

void kn_rgba_blend_grain_merge_alpha_wasm_simd(uint8_t *dst_rgba,
                                               const uint8_t *src_rgba,
                                               size_t pixel_count);

void kn_rgba_blend_multiply_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_screen_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_difference_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count);

void kn_rgba_blend_exclusion_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count);

void kn_rgba_blend_darken_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                const uint8_t *src_rgba,
                                                uint8_t alpha,
                                                size_t pixel_count);

void kn_rgba_blend_lighten_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_overlay_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_hard_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                    const uint8_t *src_rgba,
                                                    uint8_t alpha,
                                                    size_t pixel_count);

void kn_rgba_blend_average_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_negation_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_linear_burn_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count);

void kn_rgba_blend_linear_dodge_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count);

void kn_rgba_blend_grain_extract_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                       const uint8_t *src_rgba,
                                                       uint8_t alpha,
                                                       size_t pixel_count);

void kn_rgba_blend_grain_merge_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                     const uint8_t *src_rgba,
                                                     uint8_t alpha,
                                                     size_t pixel_count);

void kn_rgba_blend_hard_mix_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                  const uint8_t *src_rgba,
                                                  uint8_t alpha,
                                                  size_t pixel_count);

void kn_rgba_blend_phoenix_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                 const uint8_t *src_rgba,
                                                 uint8_t alpha,
                                                 size_t pixel_count);

void kn_rgba_blend_linear_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                      const uint8_t *src_rgba,
                                                      uint8_t alpha,
                                                      size_t pixel_count);

void kn_rgba_blend_pin_light_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                                   const uint8_t *src_rgba,
                                                   uint8_t alpha,
                                                   size_t pixel_count);

void kn_rgba_blend_max_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_rgba_blend_min_const_alpha_wasm_simd(uint8_t *dst_rgba,
                                             const uint8_t *src_rgba,
                                             uint8_t alpha,
                                             size_t pixel_count);

void kn_vec4_scale_batch_wasm_simd(float *out_xyzw,
                                   const float *in_xyzw,
                                   float scale,
                                   size_t count);

void kn_vec4_lerp_batch_wasm_simd(float *out_xyzw,
                                  const float *a_xyzw,
                                  const float *b_xyzw,
                                  float t,
                                  size_t count);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_CLIENT_ASM_H */
