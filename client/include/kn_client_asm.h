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
 * kn_skin_mat4_blend4* computes a 4-bone weighted linear blend of four 4x4
 * float matrices (layout-agnostic, 16 contiguous floats each):
 *   out[i] = w[0]*m0[i] + w[1]*m1[i] + w[2]*m2[i] + w[3]*m3[i], i = 0..15.
 * Aliasing out with any input matrix or weights array is supported.
 */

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

void kn_skin_mat4_blend4_scalar(float out[16],
                                const float m0[16],
                                const float m1[16],
                                const float m2[16],
                                const float m3[16],
                                const float weights[4]);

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

void kn_skin_mat4_blend4(float out[16],
                         const float m0[16],
                         const float m1[16],
                         const float m2[16],
                         const float m3[16],
                         const float weights[4]);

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

void kn_skin_mat4_blend4_avx2(float out[16],
                              const float m0[16],
                              const float m1[16],
                              const float m2[16],
                              const float m3[16],
                              const float weights[4]);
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

void kn_skin_mat4_blend4_wasm_simd(float out[16],
                                   const float m0[16],
                                   const float m1[16],
                                   const float m2[16],
                                   const float m3[16],
                                   const float weights[4]);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_CLIENT_ASM_H */
