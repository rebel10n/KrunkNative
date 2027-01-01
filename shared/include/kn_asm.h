#ifndef KN_ASM_H
#define KN_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Runtime backend capability bitmask returned by kn_asm_cpu_caps(). */
#define KN_ASM_CAP_SSE42        (1u << 0)
#define KN_ASM_CAP_AVX2         (1u << 1)
#define KN_ASM_CAP_FMA          (1u << 2)
#define KN_ASM_CAP_WASM_SIMD128 (1u << 3)

uint32_t kn_asm_cpu_caps(void);
const char *kn_asm_backend_name(void);

/*
 * Row-major 4x4 matrix multiply: out = a * b (matches shared.h mat4x4).
 * Safe when out aliases a and/or b.
 */
void kn_mat4_mul_scalar(float out[16], const float a[16], const float b[16]);
void kn_asm_mat4_mul(float out[16], const float a[16], const float b[16]);

/*
 * Intersect 1 ray against 4 AABBs in SoA layout.
 * inv_dir[k] = 1.0f / dir[k] (IEEE +/-inf allowed for axis-aligned rays).
 * Returns a 4-bit hit mask where bit i is 1 if box i hits within [0, t_max].
 * If out_tmin is non-NULL, writes clamped entry t (>= 0.0f) for each lane.
 */
uint32_t kn_ray_aabb4_scalar(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

uint32_t kn_asm_ray_aabb4(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

/*
 * Castagnoli CRC32C (polynomial 0x1EDC6F41, reflected 0x82F63B78).
 * Inverted on entry and exit so kn_asm_crc32c(0, "123456789", 9) == 0xe3069283u
 * and sequential chunks chain via seed = prev_crc.
 */
uint32_t kn_crc32c_scalar(uint32_t seed, const uint8_t *data, size_t len);
uint32_t kn_asm_crc32c(uint32_t seed, const uint8_t *data, size_t len);

/*
 * RFC 6455 WebSocket payload masking/unmasking in place.
 * Applies buf[i] ^= ((const uint8_t *)&mask)[i & 3].
 */
void kn_ws_unmask_scalar(uint8_t *buf, size_t len, uint32_t mask);
void kn_asm_ws_unmask(uint8_t *buf, size_t len, uint32_t mask);

#if defined(__x86_64__) || defined(_M_X64)
void kn_mat4_mul_avx2(float out[16], const float a[16], const float b[16]);

uint32_t kn_ray_aabb4_avx2(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

uint32_t kn_crc32c_sse42(uint32_t seed, const uint8_t *data, size_t len);
void kn_ws_unmask_avx2(uint8_t *buf, size_t len, uint32_t mask);
#endif

#if defined(__wasm_simd128__)
void kn_mat4_mul_wasm_simd128(float out[16], const float a[16], const float b[16]);

uint32_t kn_ray_aabb4_wasm_simd128(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

void kn_ws_unmask_wasm_simd128(uint8_t *buf, size_t len, uint32_t mask);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_ASM_H */
