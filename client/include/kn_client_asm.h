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
 * kn_xform_vec4_batch* multiplies count packed (x, y, z, w) vertices by a
 * 4x4 column-major matrix mat[16] (col c in mat[c*4 + 0..3], matching GLSL
 * and client/src/scene.c instanced model matrices).
 * Aliasing out_xyzw == in_xyzw is supported.
 */

uint32_t kn_frustum_cull_aabb4_scalar(const float planes[24],
                                      const float minx[4],
                                      const float miny[4],
                                      const float minz[4],
                                      const float maxx[4],
                                      const float maxy[4],
                                      const float maxz[4]);

void kn_xform_vec4_batch_scalar(float *out_xyzw,
                                const float mat[16],
                                const float *in_xyzw,
                                size_t count);

uint32_t kn_frustum_cull_aabb4(const float planes[24],
                               const float minx[4],
                               const float miny[4],
                               const float minz[4],
                               const float maxx[4],
                               const float maxy[4],
                               const float maxz[4]);

void kn_xform_vec4_batch(float *out_xyzw,
                         const float mat[16],
                         const float *in_xyzw,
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

void kn_xform_vec4_batch_avx2(float *out_xyzw,
                              const float mat[16],
                              const float *in_xyzw,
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

void kn_xform_vec4_batch_wasm_simd(float *out_xyzw,
                                   const float mat[16],
                                   const float *in_xyzw,
                                   size_t count);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_CLIENT_ASM_H */
