#ifndef KN_SERVER_ASM_H
#define KN_SERVER_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Server-specific SIMD/ASM hot-path kernels (snapshot quantization,
 * dequantization, and entity delta-compression dirty-field bitmasking).
 *
 * CRC32C and WebSocket payload masking live in shared/include/kn_asm.h.
 */

/* Quantize 4 float32 coordinates to signed int16 (nearest-even, saturated to [-32768, 32767]). */
void kn_srv_quantize_pos4_scalar(int16_t out[4], const float pos[4], float scale);
void kn_asm_srv_quantize_pos4(int16_t out[4], const float pos[4], float scale);

/* Inverse of quantize_pos4: out[i] = (float)in_q[i] * inv_scale. */
void kn_srv_unquantize_pos4_scalar(float out[4], const int16_t in_q[4], float inv_scale);
void kn_asm_srv_unquantize_pos4(float out[4], const int16_t in_q[4], float inv_scale);

/*
 * Quantize 4 float32 values with per-lane scales to signed int16 using
 * round-half-away-from-zero (roundf), non-finite -> 0, and symmetric clamp
 * to [-32767, 32767]. Matches shared/src/net.c sd_quant_i16() bit-for-bit.
 */
void kn_srv_quantize_i16_sym4_scalar(int16_t out[4], const float vals[4], const float scales[4]);
void kn_asm_srv_quantize_i16_sym4(int16_t out[4], const float vals[4], const float scales[4]);

/*
 * Batch-quantize 4 yaw/pitch radian pairs into interleaved int16[8]:
 *   out_q[2*i + 0] = quantize_i16(wrap_pi(yaw[i]) * (32767.0f / pi))
 *   out_q[2*i + 1] = quantize_i16(clamp(pitch[i], -pi/2, pi/2) * (32767.0f / pi))
 * Outputs are saturated to [-32767, 32767]; non-finite inputs produce 0.
 */
void kn_srv_quantize_dir4_scalar(int16_t out_q[8], const float yaw[4], const float pitch[4]);
void kn_asm_srv_quantize_dir4(int16_t out_q[8], const float yaw[4], const float pitch[4]);

/*
 * Compare count uint32_t fields (cur[i] != prev[i]) and pack dirty bits into
 * out_mask (ceil(count / 8) bytes, bit (i & 7) of out_mask[i >> 3] == 1 when
 * cur[i] != prev[i]). Unused high bits in the final byte are cleared to 0.
 * out_mask may be NULL if only the differing-field count is needed.
 * Returns the number of differing fields.
 */
size_t kn_srv_diff_u32_mask_scalar(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask);
size_t kn_asm_srv_diff_u32_mask(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask);

#if defined(__x86_64__) || defined(_M_X64)
void kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale);
void kn_srv_unquantize_pos4_avx2(float out[4], const int16_t in_q[4], float inv_scale);
void kn_srv_quantize_i16_sym4_avx2(int16_t out[4], const float vals[4], const float scales[4]);
void kn_srv_quantize_dir4_avx2(int16_t out_q[8], const float yaw[4], const float pitch[4]);
size_t kn_srv_diff_u32_mask_avx2(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask);
#endif

#if defined(__wasm_simd128__)
void kn_srv_quantize_pos4_wasm_simd128(int16_t out[4], const float pos[4], float scale);
void kn_srv_unquantize_pos4_wasm_simd128(float out[4], const int16_t in_q[4], float inv_scale);
void kn_srv_quantize_i16_sym4_wasm_simd128(int16_t out[4], const float vals[4], const float scales[4]);
void kn_srv_quantize_dir4_wasm_simd128(int16_t out_q[8], const float yaw[4], const float pitch[4]);
size_t kn_srv_diff_u32_mask_wasm_simd128(
    const uint32_t *cur,
    const uint32_t *prev,
    size_t count,
    uint8_t *out_mask);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_SERVER_ASM_H */
