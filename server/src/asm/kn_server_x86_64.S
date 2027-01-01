/*
 * KrunkNative server-specific packet/codec kernels (x86-64, System V AMD64 ABI).
 *
 * CRC32C and WebSocket payload masking live in shared/include/kn_asm.h
 * (shared/src/asm/kn_math_x86_64.S). Only server-specific kernels belong here.
 *
 * Kernel:
 *   void kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale);
 */

.text

/*
 * void kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale)
 *   rdi  = out (4 signed int16 values, saturated to [-32768, 32767])
 *   rsi  = pos (4 float32 values)
 *   xmm0 = scale (float32)
 */
.globl kn_srv_quantize_pos4_avx2
.type kn_srv_quantize_pos4_avx2, @function
.p2align 4
kn_srv_quantize_pos4_avx2:
    vbroadcastss %xmm0, %xmm0
    vmovups      (%rsi), %xmm1
    vmulps       %xmm0, %xmm1, %xmm1
    vcvtps2dq    %xmm1, %xmm1
    vpackssdw    %xmm1, %xmm1, %xmm1
    vmovq        %xmm1, (%rdi)
    ret
.size kn_srv_quantize_pos4_avx2, .-kn_srv_quantize_pos4_avx2

.section .note.GNU-stack,"",@progbits
