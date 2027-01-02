/*
 * GNU GAS x86-64 AVX2 / FMA audio DSP and delta-XOR codec kernels (AT&T syntax).
 * System V AMD64 ABI. Position-independent (RIP-relative rodata). Non-executable stack.
 */
#if defined(__x86_64__)

.section .rodata
.p2align 2
.Lkn_dsp_neg1:
    .float -1.0
.Lkn_dsp_pos1:
    .float  1.0
.Lkn_dsp_s16_scale:
    .float  32767.0

/*
 * Keiser-Lemire 3-table RFC 3629 UTF-8 lookup constants.
 * Bits: 0x01 TOO_SHORT, 0x02 TOO_LONG (also XORed with must_be_cont),
 * 0x04 OVERLONG_2, 0x08 OVERLONG_3, 0x10 SURROGATE, 0x20 OVERLONG_4,
 * 0x40 TOO_LARGE (F4 90..BF), 0x80 TOO_LARGE_1000 (F5..FF 80..BF).
 */
.p2align 4
.Lkn_utf8_b1_hi:
    .byte 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02
    .byte 0x02, 0x02, 0x02, 0x02, 0x05, 0x01, 0x19, 0xE1
.Lkn_utf8_b1_lo:
    .byte 0x2F, 0x07, 0x03, 0x03, 0x43, 0x83, 0x83, 0x83
    .byte 0x83, 0x83, 0x83, 0x83, 0x83, 0x93, 0x83, 0x83
.Lkn_utf8_b2_hi:
    .byte 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01
    .byte 0xAE, 0xCE, 0xD6, 0xD6, 0x01, 0x01, 0x01, 0x01
.p2align 5
.Lkn_utf8_incomplete:
    .fill 29, 1, 0xFF
    .byte 0xEF, 0xDF, 0xBF
.Lkn_utf8_c0f:
    .byte 0x0F
.Lkn_utf8_cdf:
    .byte 0xDF
.Lkn_utf8_cef:
    .byte 0xEF
.Lkn_utf8_c02:
    .byte 0x02

.p2align 4
.Lkn_hex_lut:
    .ascii "0123456789abcdef"
.Lkn_hex_0f:
    .byte 0x0F

/* Hex decode 2-LUT classifier (hi nibble 3='0'..'9', 4='A'..'F', 6='a'..'f'). */
.p2align 4
.Lkn_hdec_hi:
    .byte 0, 0, 0, 1, 2, 0, 2, 0
    .byte 0, 0, 0, 0, 0, 0, 0, 0
.Lkn_hdec_lo:
    .byte 1, 3, 3, 3, 3, 3, 3, 1
    .byte 1, 1, 0, 0, 0, 0, 0, 0
.Lkn_hdec_off:
    .byte 0, 0, 0, 0, 9, 0, 9, 0
    .byte 0, 0, 0, 0, 0, 0, 0, 0
.Lkn_hdec_mul:
    .word 0x0110
.p2align 4
.Lkn_hdec_scalar_lut:
    .fill 48, 1, 0xFF
    .byte 0, 1, 2, 3, 4, 5, 6, 7, 8, 9
    .fill 7, 1, 0xFF
    .byte 10, 11, 12, 13, 14, 15
    .fill 26, 1, 0xFF
    .byte 10, 11, 12, 13, 14, 15
    .fill 153, 1, 0xFF

/* Standard RFC 4648 base64 encode constants (Mula/Lemire vpshufb). */
.p2align 4
.Lkn_b64_shuf:
    .byte 1, 0, 2, 1, 4, 3, 5, 4, 7, 6, 8, 7, 10, 9, 11, 10
.Lkn_b64_lut:
    .byte 65, 71, -4, -4, -4, -4, -4, -4
    .byte -4, -4, -4, -4, -19, -16, 0, 0
.Lkn_b64_alpha:
    .ascii "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
.Lkn_b64_m0:
    .long 0x0fc0fc00
.Lkn_b64_m1:
    .long 0x04000040
.Lkn_b64_m2:
    .long 0x003f03f0
.Lkn_b64_m3:
    .long 0x01000010
.Lkn_b64_c51:
    .byte 51
.Lkn_b64_c25:
    .byte 25

/* Standard RFC 4648 base64 decode 3-table classifier + packer constants. */
.p2align 4
.Lkn_b64d_hi:
    .byte 0x00, 0x00, 0x03, 0x04, 0x08, 0x10, 0x20, 0x40
    .byte 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
.Lkn_b64d_lo:
    .byte 0x54, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C
    .byte 0x7C, 0x7C, 0x78, 0x29, 0x28, 0x28, 0x28, 0x2A
.Lkn_b64d_off:
    .byte 0, 16, 19, 4, -65, -65, -71, -71
    .byte 0, 0, 0, 0, 0, 0, 0, 0
.Lkn_b64d_pack:
    .byte 2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, 0x80, 0x80, 0x80, 0x80
.Lkn_b64d_m1:
    .long 0x01400140
.Lkn_b64d_m2:
    .long 0x00011000
.Lkn_b64d_slash:
    .byte '/'
.p2align 4
.Lkn_b64d_scalar_lut:
    .fill 43, 1, 0xFF
    .byte 62
    .fill 3, 1, 0xFF
    .byte 63
    .byte 52, 53, 54, 55, 56, 57, 58, 59, 60, 61
    .fill 7, 1, 0xFF
    .byte 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25
    .fill 6, 1, 0xFF
    .byte 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51
    .fill 133, 1, 0xFF

/* URL-safe RFC 4648 base64url decode 3-table classifier ('-'=62, '_'=63). */
.p2align 4
.Lkn_b64ud_hi:
    .byte 0x00, 0x00, 0x01, 0x04, 0x08, 0x12, 0x20, 0x40
    .byte 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
.Lkn_b64ud_lo:
    .byte 0x54, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C, 0x7C
    .byte 0x7C, 0x7C, 0x78, 0x28, 0x28, 0x29, 0x28, 0x2A
.Lkn_b64ud_off:
    .byte 0, 0, 17, 4, -65, -65, -71, -71
    .byte 0, 0, 0, 0, 0, 0, 0, 0
.Lkn_b64ud_us:
    .byte '_'
.p2align 5
.Lkn_b64ud_c33:
    .fill 32, 1, 33
.p2align 4
.Lkn_b64ud_scalar_lut:
    .fill 45, 1, 0xFF
    .byte 62
    .fill 2, 1, 0xFF
    .byte 52, 53, 54, 55, 56, 57, 58, 59, 60, 61
    .fill 7, 1, 0xFF
    .byte 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25
    .fill 4, 1, 0xFF
    .byte 63
    .fill 1, 1, 0xFF
    .byte 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51
    .fill 133, 1, 0xFF

.p2align 4
.Lkn_jes_quote:
    .byte '"'
.Lkn_jes_bslash:
    .byte '\\'
.Lkn_jes_c1f:
    .byte 0x1F

.p2align 4
.Lkn_tl_c40:
    .byte 0x40
.Lkn_tl_c5b:
    .byte 0x5B
.Lkn_tl_c20:
    .byte 0x20
.Lkn_tu_c60:
    .byte 0x60
.Lkn_tu_c7b:
    .byte 0x7B
.Lkn_dig_bias:
    .byte 0xB0
.Lkn_dig_lim:
    .byte 0x89
.Lkn_hex_bias:
    .byte 0xE1
.Lkn_hex_lim:
    .byte 0x85
.Lkn_prn_bias:
    .byte 0xA0
.Lkn_prn_lim:
    .byte 0xDE
.Lkn_alpha_lim:
    .byte 0x99
.Lkn_upper_bias:
    .byte 0xC1
.Lkn_alnum_dlim:
    .byte 0x8A
.Lkn_alnum_alim:
    .byte 0x9A
.p2align 4
.Lkn_ws_lut:
    .byte 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    .byte 0x00, 0x09, 0x0A, 0x00, 0x00, 0x0D, 0x00, 0x00

.text

/*
 * void kn_pcm_mix_clamp_avx2(
 *     float *dst,              %rdi
 *     const float *src,        %rsi
 *     size_t count,            %rdx
 *     float gain)              %xmm0
 *
 * For each sample i in [0, count):
 *   float v = dst[i] + src[i] * gain;
 *   if (v < -1.0f) v = -1.0f;
 *   if (v >  1.0f) v =  1.0f;
 *   dst[i] = v;
 *
 * AT&T vmaxps/vminps return the 2nd source operand on NaN or tie, so placing v
 * as the 2nd source preserves NaN matching the scalar C comparisons.
 */
.p2align 4
.globl kn_pcm_mix_clamp_avx2
.type kn_pcm_mix_clamp_avx2, @function
kn_pcm_mix_clamp_avx2:
    testq %rdx, %rdx
    jz    .Lmix_ret
    testq %rdi, %rdi
    jz    .Lmix_ret
    testq %rsi, %rsi
    jz    .Lmix_ret

    cmpq $8, %rdx
    jb   .Lmix_check4

    vbroadcastss %xmm0, %ymm0
    vbroadcastss .Lkn_dsp_neg1(%rip), %ymm1
    vbroadcastss .Lkn_dsp_pos1(%rip), %ymm2

.p2align 4
.Lmix_loop8:
    vmovups     (%rdi), %ymm3
    vmovups     (%rsi), %ymm4
    vfmadd231ps %ymm0, %ymm4, %ymm3
    vmaxps      %ymm3, %ymm1, %ymm3
    vminps      %ymm3, %ymm2, %ymm3
    vmovups     %ymm3, (%rdi)
    addq        $32, %rdi
    addq        $32, %rsi
    subq        $8, %rdx
    cmpq        $8, %rdx
    jae         .Lmix_loop8

    vzeroupper
    testq %rdx, %rdx
    jz    .Lmix_ret

.Lmix_check4:
    vshufps $0x00, %xmm0, %xmm0, %xmm0
    vbroadcastss .Lkn_dsp_neg1(%rip), %xmm1
    vbroadcastss .Lkn_dsp_pos1(%rip), %xmm2

    cmpq $4, %rdx
    jb   .Lmix_tail1

    vmovups     (%rdi), %xmm3
    vmovups     (%rsi), %xmm4
    vfmadd231ps %xmm0, %xmm4, %xmm3
    vmaxps      %xmm3, %xmm1, %xmm3
    vminps      %xmm3, %xmm2, %xmm3
    vmovups     %xmm3, (%rdi)
    addq        $16, %rdi
    addq        $16, %rsi
    subq        $4, %rdx
    jz          .Lmix_ret

.Lmix_tail1:
    vmovss      (%rdi), %xmm3
    vmovss      (%rsi), %xmm4
    vfmadd231ss %xmm0, %xmm4, %xmm3
    vmaxss      %xmm3, %xmm1, %xmm3
    vminss      %xmm3, %xmm2, %xmm3
    vmovss      %xmm3, (%rdi)
    addq        $4, %rdi
    addq        $4, %rsi
    decq        %rdx
    jnz         .Lmix_tail1

.Lmix_ret:
    ret
.size kn_pcm_mix_clamp_avx2, .-kn_pcm_mix_clamp_avx2

/*
 * void kn_delta_xor_avx2(
 *     uint8_t *dst,            %rdi
 *     const uint8_t *cur,      %rsi
 *     const uint8_t *prev,     %rdx
 *     size_t len)              %rcx
 *
 * Computes dst[i] = cur[i] ^ prev[i] for i in [0, len).
 * 128-byte unrolled AVX2 loop, 32-byte AVX2 loop, 8-byte GPR loop, 1-byte tail.
 */
.p2align 4
.globl kn_delta_xor_avx2
.type kn_delta_xor_avx2, @function
kn_delta_xor_avx2:
    testq %rcx, %rcx
    jz    .Ldxor_ret
    testq %rdi, %rdi
    jz    .Ldxor_ret
    testq %rsi, %rsi
    jz    .Ldxor_ret
    testq %rdx, %rdx
    jz    .Ldxor_ret

    cmpq $32, %rcx
    jb   .Ldxor_tail8

    cmpq $128, %rcx
    jb   .Ldxor_loop32

.p2align 4
.Ldxor_loop128:
    vmovdqu  0(%rsi), %ymm0
    vmovdqu 32(%rsi), %ymm1
    vmovdqu 64(%rsi), %ymm2
    vmovdqu 96(%rsi), %ymm3
    vpxor    0(%rdx), %ymm0, %ymm0
    vpxor   32(%rdx), %ymm1, %ymm1
    vpxor   64(%rdx), %ymm2, %ymm2
    vpxor   96(%rdx), %ymm3, %ymm3
    vmovdqu %ymm0,  0(%rdi)
    vmovdqu %ymm1, 32(%rdi)
    vmovdqu %ymm2, 64(%rdi)
    vmovdqu %ymm3, 96(%rdi)
    addq    $128, %rdi
    addq    $128, %rsi
    addq    $128, %rdx
    subq    $128, %rcx
    cmpq    $128, %rcx
    jae     .Ldxor_loop128

    cmpq $32, %rcx
    jb   .Ldxor_vzero

.p2align 4
.Ldxor_loop32:
    vmovdqu (%rsi), %ymm0
    vpxor   (%rdx), %ymm0, %ymm0
    vmovdqu %ymm0, (%rdi)
    addq    $32, %rdi
    addq    $32, %rsi
    addq    $32, %rdx
    subq    $32, %rcx
    cmpq    $32, %rcx
    jae     .Ldxor_loop32

.Ldxor_vzero:
    vzeroupper

.Ldxor_tail8:
    cmpq $8, %rcx
    jb   .Ldxor_tail1

.p2align 4
.Ldxor_loop8:
    movq (%rsi), %r8
    xorq (%rdx), %r8
    movq %r8, (%rdi)
    addq $8, %rdi
    addq $8, %rsi
    addq $8, %rdx
    subq $8, %rcx
    cmpq $8, %rcx
    jae  .Ldxor_loop8

.Ldxor_tail1:
    testq %rcx, %rcx
    jz    .Ldxor_ret

.p2align 4
.Ldxor_loop1:
    movzbl (%rsi), %r8d
    xorb   (%rdx), %r8b
    movb   %r8b, (%rdi)
    incq   %rdi
    incq   %rsi
    incq   %rdx
    decq   %rcx
    jnz    .Ldxor_loop1

.Ldxor_ret:
    ret
.size kn_delta_xor_avx2, .-kn_delta_xor_avx2

/*
 * void kn_ws_mask_copy_avx2(
 *     uint8_t *dst,            %rdi
 *     const uint8_t *src,      %rsi
 *     size_t len,              %rdx
 *     uint32_t mask)           %ecx
 *
 * Fused copy + RFC 6455 4-byte rotating XOR WebSocket frame masking:
 *   dst[i] = src[i] ^ ((const uint8_t *)&mask)[i & 3]
 * 128-byte unrolled AVX2 loop, 32-byte AVX2 loop, 4-byte GPR loop, 1-byte tail.
 * Safe for unaligned pointers and dst == src.
 */
.p2align 4
.globl kn_ws_mask_copy_avx2
.type kn_ws_mask_copy_avx2, @function
kn_ws_mask_copy_avx2:
    testq %rdx, %rdx
    jz    .Lwsmc_ret
    testq %rdi, %rdi
    jz    .Lwsmc_ret
    testq %rsi, %rsi
    jz    .Lwsmc_ret

    cmpq $32, %rdx
    jb   .Lwsmc_tail4

    vmovd        %ecx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq $128, %rdx
    jb   .Lwsmc_loop32

.p2align 4
.Lwsmc_loop128:
    vpxor    0(%rsi), %ymm0, %ymm1
    vpxor   32(%rsi), %ymm0, %ymm2
    vpxor   64(%rsi), %ymm0, %ymm3
    vpxor   96(%rsi), %ymm0, %ymm4
    vmovdqu %ymm1,  0(%rdi)
    vmovdqu %ymm2, 32(%rdi)
    vmovdqu %ymm3, 64(%rdi)
    vmovdqu %ymm4, 96(%rdi)
    addq    $128, %rsi
    addq    $128, %rdi
    subq    $128, %rdx
    cmpq    $128, %rdx
    jae     .Lwsmc_loop128

    cmpq $32, %rdx
    jb   .Lwsmc_vzero

.p2align 4
.Lwsmc_loop32:
    vpxor   (%rsi), %ymm0, %ymm1
    vmovdqu %ymm1, (%rdi)
    addq    $32, %rsi
    addq    $32, %rdi
    subq    $32, %rdx
    cmpq    $32, %rdx
    jae     .Lwsmc_loop32

.Lwsmc_vzero:
    vzeroupper

.Lwsmc_tail4:
    cmpq $4, %rdx
    jb   .Lwsmc_tail1

.p2align 4
.Lwsmc_loop4:
    movl (%rsi), %r8d
    xorl %ecx, %r8d
    movl %r8d, (%rdi)
    addq $4, %rsi
    addq $4, %rdi
    subq $4, %rdx
    cmpq $4, %rdx
    jae  .Lwsmc_loop4

.Lwsmc_tail1:
    testq %rdx, %rdx
    jz    .Lwsmc_ret

.p2align 4
.Lwsmc_loop1:
    movzbl (%rsi), %r8d
    xorb   %cl, %r8b
    movb   %r8b, (%rdi)
    rorl   $8, %ecx
    incq   %rsi
    incq   %rdi
    decq   %rdx
    jnz    .Lwsmc_loop1

.Lwsmc_ret:
    ret
.size kn_ws_mask_copy_avx2, .-kn_ws_mask_copy_avx2

/*
 * void kn_pcm_f32_to_s16_avx2(
 *     int16_t *dst,            %rdi
 *     const float *src,        %rsi
 *     size_t count)            %rdx
 *
 * Exact 1:1 conversion matching:
 *   dst[i] = (int16_t)(fmaxf(-1.0f, fminf(1.0f, src[i])) * 32767.0f)
 *
 * AT&T vminps/vmaxps return the 1st source operand on NaN or tie.
 * Putting +1.0f first in vminps yields fminf(1.0f, x), so NaN becomes +1.0f;
 * putting -1.0f first in vmaxps yields fmaxf(-1.0f, clamped).
 */
.p2align 4
.globl kn_pcm_f32_to_s16_avx2
.type kn_pcm_f32_to_s16_avx2, @function
kn_pcm_f32_to_s16_avx2:
    testq %rdx, %rdx
    jz    .Lf2s_ret
    testq %rdi, %rdi
    jz    .Lf2s_ret
    testq %rsi, %rsi
    jz    .Lf2s_ret

    cmpq $8, %rdx
    jb   .Lf2s_check4

    vbroadcastss .Lkn_dsp_neg1(%rip), %ymm0
    vbroadcastss .Lkn_dsp_pos1(%rip), %ymm1
    vbroadcastss .Lkn_dsp_s16_scale(%rip), %ymm2

    cmpq $16, %rdx
    jb   .Lf2s_loop8

.p2align 4
.Lf2s_loop16:
    vmovups    0(%rsi), %ymm3
    vmovups   32(%rsi), %ymm4
    vminps     %ymm1, %ymm3, %ymm3
    vminps     %ymm1, %ymm4, %ymm4
    vmaxps     %ymm0, %ymm3, %ymm3
    vmaxps     %ymm0, %ymm4, %ymm4
    vmulps     %ymm2, %ymm3, %ymm3
    vmulps     %ymm2, %ymm4, %ymm4
    vcvttps2dq %ymm3, %ymm3
    vcvttps2dq %ymm4, %ymm4
    vpackssdw  %ymm4, %ymm3, %ymm3
    vpermq     $0xD8, %ymm3, %ymm3
    vmovdqu    %ymm3, (%rdi)
    addq       $64, %rsi
    addq       $32, %rdi
    subq       $16, %rdx
    cmpq       $16, %rdx
    jae        .Lf2s_loop16

    cmpq $8, %rdx
    jb   .Lf2s_vzero

.p2align 4
.Lf2s_loop8:
    vmovups       (%rsi), %ymm3
    vminps        %ymm1, %ymm3, %ymm3
    vmaxps        %ymm0, %ymm3, %ymm3
    vmulps        %ymm2, %ymm3, %ymm3
    vcvttps2dq    %ymm3, %ymm3
    vextracti128  $1, %ymm3, %xmm4
    vpackssdw     %xmm4, %xmm3, %xmm3
    vmovdqu       %xmm3, (%rdi)
    addq          $32, %rsi
    addq          $16, %rdi
    subq          $8, %rdx

.Lf2s_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lf2s_ret

.Lf2s_check4:
    vbroadcastss .Lkn_dsp_neg1(%rip), %xmm0
    vbroadcastss .Lkn_dsp_pos1(%rip), %xmm1
    vbroadcastss .Lkn_dsp_s16_scale(%rip), %xmm2

    cmpq $4, %rdx
    jb   .Lf2s_tail1

    vmovups    (%rsi), %xmm3
    vminps     %xmm1, %xmm3, %xmm3
    vmaxps     %xmm0, %xmm3, %xmm3
    vmulps     %xmm2, %xmm3, %xmm3
    vcvttps2dq %xmm3, %xmm3
    vpackssdw  %xmm3, %xmm3, %xmm3
    vmovq      %xmm3, (%rdi)
    addq       $16, %rsi
    addq       $8, %rdi
    subq       $4, %rdx
    jz         .Lf2s_ret

.Lf2s_tail1:
    vmovss     (%rsi), %xmm3
    vminss     %xmm1, %xmm3, %xmm3
    vmaxss     %xmm0, %xmm3, %xmm3
    vmulss     %xmm2, %xmm3, %xmm3
    vcvttss2si %xmm3, %eax
    movw       %ax, (%rdi)
    addq       $4, %rsi
    addq       $2, %rdi
    decq       %rdx
    jnz        .Lf2s_tail1

.Lf2s_ret:
    ret
.size kn_pcm_f32_to_s16_avx2, .-kn_pcm_f32_to_s16_avx2

/*
 * int kn_utf8_valid_avx2(
 *     const uint8_t *s,        %rdi
 *     size_t len)              %rsi
 *
 * Exact RFC 3629 UTF-8 validator:
 * - Fast 64-byte/iter pure-ASCII bypass using vpor + vpmovmskb.
 * - Full-speed 32-byte/iter Keiser-Lemire AVX2 lookup (vpshufb + vpalignr)
 *   for non-ASCII blocks, returning to the ASCII bypass when clean.
 * - Zero-padded 32-byte stack tail copy (never reads past s + len).
 * Returns 1 if valid UTF-8, 0 otherwise.
 */
.p2align 4
.globl kn_utf8_valid_avx2
.type kn_utf8_valid_avx2, @function
kn_utf8_valid_avx2:
    testq %rsi, %rsi
    jz    .Lutf8_ret_ok
    testq %rdi, %rdi
    jz    .Lutf8_ret_fail

    cmpq $32, %rsi
    jb   .Lutf8_small_check

    cmpq $64, %rsi
    jb   .Lutf8_ascii_32

.p2align 4
.Lutf8_ascii_64:
    vmovdqu    0(%rdi), %ymm0
    vmovdqu   32(%rdi), %ymm1
    vpor      %ymm1, %ymm0, %ymm2
    vpmovmskb %ymm2, %eax
    testl     %eax, %eax
    jnz       .Lutf8_hit_nonascii_64
    addq      $64, %rdi
    subq      $64, %rsi
    cmpq      $64, %rsi
    jae       .Lutf8_ascii_64

.Lutf8_ascii_32:
    cmpq $32, %rsi
    jb   .Lutf8_ascii_tail

    vmovdqu   (%rdi), %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lutf8_init_simd
    addq      $32, %rdi
    subq      $32, %rsi

.Lutf8_ascii_tail:
    testq %rsi, %rsi
    jz    .Lutf8_ret_ok_vzero

    xorl %eax, %eax
    movq %rdi, %r8
    movq %rsi, %rcx
.p2align 4
.Lutf8_ascii_tail_loop:
    movzbl (%r8), %edx
    orl    %edx, %eax
    incq   %r8
    decq   %rcx
    jnz    .Lutf8_ascii_tail_loop
    testl  $0x80, %eax
    jz     .Lutf8_ret_ok_vzero
    jmp    .Lutf8_init_simd_tail

.p2align 4
.Lutf8_small_check:
    xorl %eax, %eax
    movq %rdi, %r8
    movq %rsi, %rcx
.p2align 4
.Lutf8_small_ascii_loop:
    movzbl (%r8), %edx
    orl    %edx, %eax
    incq   %r8
    decq   %rcx
    jnz    .Lutf8_small_ascii_loop
    testl  $0x80, %eax
    jz     .Lutf8_ret_ok
    jmp    .Lutf8_init_simd_tail

.Lutf8_hit_nonascii_64:
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lutf8_init_simd
    vmovdqa   %ymm1, %ymm0
    addq      $32, %rdi
    subq      $32, %rsi

.Lutf8_init_simd:
    vpxor          %ymm1, %ymm1, %ymm1
    vpxor          %ymm2, %ymm2, %ymm2
    vpxor          %ymm3, %ymm3, %ymm3
    vbroadcasti128 .Lkn_utf8_b1_hi(%rip), %ymm4
    vbroadcasti128 .Lkn_utf8_b1_lo(%rip), %ymm5
    vbroadcasti128 .Lkn_utf8_b2_hi(%rip), %ymm6
    vpbroadcastb   .Lkn_utf8_c0f(%rip), %ymm7
    vpbroadcastb   .Lkn_utf8_cdf(%rip), %ymm8
    vpbroadcastb   .Lkn_utf8_cef(%rip), %ymm9
    vpbroadcastb   .Lkn_utf8_c02(%rip), %ymm10
    vpxor          %ymm11, %ymm11, %ymm11
    vmovdqu        .Lkn_utf8_incomplete(%rip), %ymm12
    jmp            .Lutf8_simd_step

.Lutf8_init_simd_tail:
    vpxor          %ymm1, %ymm1, %ymm1
    vpxor          %ymm2, %ymm2, %ymm2
    vpxor          %ymm3, %ymm3, %ymm3
    vbroadcasti128 .Lkn_utf8_b1_hi(%rip), %ymm4
    vbroadcasti128 .Lkn_utf8_b1_lo(%rip), %ymm5
    vbroadcasti128 .Lkn_utf8_b2_hi(%rip), %ymm6
    vpbroadcastb   .Lkn_utf8_c0f(%rip), %ymm7
    vpbroadcastb   .Lkn_utf8_cdf(%rip), %ymm8
    vpbroadcastb   .Lkn_utf8_cef(%rip), %ymm9
    vpbroadcastb   .Lkn_utf8_c02(%rip), %ymm10
    vpxor          %ymm11, %ymm11, %ymm11
    vmovdqu        .Lkn_utf8_incomplete(%rip), %ymm12
    jmp            .Lutf8_simd_tail_copy

.p2align 4
.Lutf8_simd_loop:
    vmovdqu   (%rdi), %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lutf8_simd_step
    vptest    %ymm2, %ymm2
    jnz       .Lutf8_ret_fail_vzero
    vptest    %ymm3, %ymm3
    jnz       .Lutf8_ret_fail_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $64, %rsi
    jae       .Lutf8_ascii_64
    jmp       .Lutf8_ascii_32

.p2align 4
.Lutf8_simd_step:
    vperm2i128 $0x21, %ymm0, %ymm1, %ymm13
    vpalignr   $15, %ymm13, %ymm0, %ymm14
    vpsrlw     $4, %ymm14, %ymm15
    vpand      %ymm7, %ymm15, %ymm15
    vpshufb    %ymm15, %ymm4, %ymm15
    vpand      %ymm7, %ymm14, %ymm14
    vpshufb    %ymm14, %ymm5, %ymm14
    vpand      %ymm14, %ymm15, %ymm15
    vpsrlw     $4, %ymm0, %ymm14
    vpand      %ymm7, %ymm14, %ymm14
    vpshufb    %ymm14, %ymm6, %ymm14
    vpand      %ymm14, %ymm15, %ymm15

    vpalignr   $14, %ymm13, %ymm0, %ymm14
    vpalignr   $13, %ymm13, %ymm0, %ymm13
    vpsubusb   %ymm8, %ymm14, %ymm14
    vpsubusb   %ymm9, %ymm13, %ymm13
    vpor       %ymm13, %ymm14, %ymm14
    vpcmpgtb   %ymm11, %ymm14, %ymm14
    vpand      %ymm10, %ymm14, %ymm14
    vpxor      %ymm14, %ymm15, %ymm15
    vpor       %ymm15, %ymm3, %ymm3

    vpsubusb   %ymm12, %ymm0, %ymm2
    vmovdqa    %ymm0, %ymm1

    addq $32, %rdi
    subq $32, %rsi
    cmpq $32, %rsi
    jae  .Lutf8_simd_loop
    testq %rsi, %rsi
    jz    .Lutf8_done

.Lutf8_simd_tail_copy:
    subq    $40, %rsp
    vmovdqu %ymm11, (%rsp)
    xorl    %ecx, %ecx
.p2align 4
.Lutf8_copy_tail_loop:
    movzbl (%rdi, %rcx), %eax
    movb   %al, (%rsp, %rcx)
    incq   %rcx
    cmpq   %rsi, %rcx
    jb     .Lutf8_copy_tail_loop
    vmovdqu (%rsp), %ymm0
    addq    $40, %rsp
    movl    $32, %esi
    jmp     .Lutf8_simd_step

.Lutf8_done:
    vpor   %ymm2, %ymm3, %ymm3
    vptest %ymm3, %ymm3
    sete   %al
    movzbl %al, %eax
    vzeroupper
    ret

.Lutf8_ret_ok_vzero:
    vzeroupper
.Lutf8_ret_ok:
    movl $1, %eax
    ret

.Lutf8_ret_fail_vzero:
    vzeroupper
.Lutf8_ret_fail:
    xorl %eax, %eax
    ret
.size kn_utf8_valid_avx2, .-kn_utf8_valid_avx2

/*
 * void kn_hex_encode_avx2(
 *     char *out,               %rdi
 *     const uint8_t *in,       %rsi
 *     size_t len)              %rdx
 *
 * Lowercase hexadecimal encoder writing 2 * len ASCII bytes (no NUL byte).
 * 32-byte/iter AVX2 path using vpshufb + vpunpck{l,h}bw + vperm2i128,
 * 16-byte SSE/XMM step, and scalar LUT tail. Safe for unaligned pointers.
 */
.p2align 4
.globl kn_hex_encode_avx2
.type kn_hex_encode_avx2, @function
kn_hex_encode_avx2:
    testq %rdx, %rdx
    jz    .Lhex_ret
    testq %rdi, %rdi
    jz    .Lhex_ret
    testq %rsi, %rsi
    jz    .Lhex_ret

    cmpq $16, %rdx
    jb   .Lhex_tail

    vbroadcasti128 .Lkn_hex_lut(%rip), %ymm4
    vpbroadcastb   .Lkn_hex_0f(%rip), %ymm5

    cmpq $32, %rdx
    jb   .Lhex_step16

.p2align 4
.Lhex_loop32:
    vmovdqu     (%rsi), %ymm0
    vpsrlw      $4, %ymm0, %ymm1
    vpand       %ymm5, %ymm1, %ymm1
    vpand       %ymm5, %ymm0, %ymm2
    vpshufb     %ymm1, %ymm4, %ymm1
    vpshufb     %ymm2, %ymm4, %ymm2
    vpunpcklbw  %ymm2, %ymm1, %ymm3
    vpunpckhbw  %ymm2, %ymm1, %ymm1
    vperm2i128  $0x20, %ymm1, %ymm3, %ymm0
    vperm2i128  $0x31, %ymm1, %ymm3, %ymm1
    vmovdqu     %ymm0,  0(%rdi)
    vmovdqu     %ymm1, 32(%rdi)
    addq        $32, %rsi
    addq        $64, %rdi
    subq        $32, %rdx
    cmpq        $32, %rdx
    jae         .Lhex_loop32

    cmpq $16, %rdx
    jb   .Lhex_vzero

.Lhex_step16:
    vmovdqu    (%rsi), %xmm0
    vpsrlw     $4, %xmm0, %xmm1
    vpand      %xmm5, %xmm1, %xmm1
    vpand      %xmm5, %xmm0, %xmm2
    vpshufb    %xmm1, %xmm4, %xmm1
    vpshufb    %xmm2, %xmm4, %xmm2
    vpunpcklbw %xmm2, %xmm1, %xmm3
    vpunpckhbw %xmm2, %xmm1, %xmm1
    vmovdqu    %xmm3,  0(%rdi)
    vmovdqu    %xmm1, 16(%rdi)
    addq       $16, %rsi
    addq       $32, %rdi
    subq       $16, %rdx

.Lhex_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lhex_ret

.Lhex_tail:
    leaq .Lkn_hex_lut(%rip), %r8
.p2align 4
.Lhex_loop1:
    movzbl (%rsi), %eax
    movl   %eax, %ecx
    shrl   $4, %eax
    andl   $0x0f, %ecx
    movzbl (%r8, %rax), %eax
    movzbl (%r8, %rcx), %ecx
    movb   %al, 0(%rdi)
    movb   %cl, 1(%rdi)
    incq   %rsi
    addq   $2, %rdi
    decq   %rdx
    jnz    .Lhex_loop1

.Lhex_ret:
    ret
.size kn_hex_encode_avx2, .-kn_hex_encode_avx2

/*
 * int kn_hex_decode_avx2(
 *     uint8_t *out,            %rdi
 *     const char *in,          %rsi
 *     size_t len)              %rdx
 *
 * Case-insensitive ASCII hex decoder (0-9, a-f, A-F).
 * 64 ASCII bytes (32 output bytes) per iteration using vpshufb + vpmaddubsw,
 * 32-byte (16 output bytes) step, and 256-entry scalar LUT tail.
 * Validates each chunk before writing to out.
 * Returns (int)(len / 2) on success, 0 when len == 0, -1 on error.
 */
.p2align 4
.globl kn_hex_decode_avx2
.type kn_hex_decode_avx2, @function
kn_hex_decode_avx2:
    testq %rdx, %rdx
    jz    .Lhdec_ret_zero
    testq $1, %rdx
    jnz   .Lhdec_ret_err
    testq %rdi, %rdi
    jz    .Lhdec_ret_err
    testq %rsi, %rsi
    jz    .Lhdec_ret_err

    /* Reject output lengths that overflow signed int. */
    movq  %rdx, %r10
    shrq  $1, %r10
    movl  $0x7fffffff, %eax
    cmpq  %rax, %r10
    ja    .Lhdec_ret_err

    cmpq $32, %rdx
    jb   .Lhdec_tail

    vbroadcasti128 .Lkn_hdec_hi(%rip), %ymm8
    vbroadcasti128 .Lkn_hdec_lo(%rip), %ymm9
    vbroadcasti128 .Lkn_hdec_off(%rip), %ymm10
    vpbroadcastb   .Lkn_hex_0f(%rip), %ymm11
    vpbroadcastw   .Lkn_hdec_mul(%rip), %ymm12
    vpxor          %ymm13, %ymm13, %ymm13

    cmpq $64, %rdx
    jb   .Lhdec_step32

.p2align 4
.Lhdec_loop64:
    vmovdqu  0(%rsi), %ymm0
    vmovdqu 32(%rsi), %ymm4

    /* First 32 ASCII bytes -> 16 output bytes (ymm0 -> ymm3). */
    vpsrlw   $4, %ymm0, %ymm1
    vpand    %ymm11, %ymm1, %ymm1
    vpand    %ymm11, %ymm0, %ymm2
    vpshufb  %ymm1, %ymm8, %ymm3
    vpshufb  %ymm2, %ymm9, %ymm0
    vpand    %ymm0, %ymm3, %ymm3
    vpcmpeqb %ymm13, %ymm3, %ymm3

    vpshufb  %ymm1, %ymm10, %ymm1
    vpaddb   %ymm1, %ymm2, %ymm0

    /* Second 32 ASCII bytes -> 16 output bytes (ymm4 -> ymm7). */
    vpsrlw   $4, %ymm4, %ymm5
    vpand    %ymm11, %ymm5, %ymm5
    vpand    %ymm11, %ymm4, %ymm6
    vpshufb  %ymm5, %ymm8, %ymm7
    vpshufb  %ymm6, %ymm9, %ymm4
    vpand    %ymm4, %ymm7, %ymm7
    vpcmpeqb %ymm13, %ymm7, %ymm7

    vpor      %ymm7, %ymm3, %ymm3
    vpmovmskb %ymm3, %eax
    testl     %eax, %eax
    jnz       .Lhdec_err_vzero

    vpshufb    %ymm5, %ymm10, %ymm5
    vpaddb     %ymm5, %ymm6, %ymm4

    /* AT&T vpmaddubsw: src1(signed=%ymm12), src2(unsigned=%ymm0), dst. */
    vpmaddubsw %ymm12, %ymm0, %ymm0
    vpmaddubsw %ymm12, %ymm4, %ymm4
    vpackuswb  %ymm4, %ymm0, %ymm0
    vpermq     $0xD8, %ymm0, %ymm0
    vmovdqu    %ymm0, (%rdi)

    addq $64, %rsi
    addq $32, %rdi
    subq $64, %rdx
    cmpq $64, %rdx
    jae  .Lhdec_loop64

    cmpq $32, %rdx
    jb   .Lhdec_vzero

.Lhdec_step32:
    vmovdqu   (%rsi), %ymm0
    vpsrlw    $4, %ymm0, %ymm1
    vpand     %ymm11, %ymm1, %ymm1
    vpand     %ymm11, %ymm0, %ymm2
    vpshufb   %ymm1, %ymm8, %ymm3
    vpshufb   %ymm2, %ymm9, %ymm0
    vpand     %ymm0, %ymm3, %ymm3
    vpcmpeqb  %ymm13, %ymm3, %ymm3
    vpmovmskb %ymm3, %eax
    testl     %eax, %eax
    jnz       .Lhdec_err_vzero

    vpshufb      %ymm1, %ymm10, %ymm1
    vpaddb       %ymm1, %ymm2, %ymm0
    vpmaddubsw   %ymm12, %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackuswb    %xmm1, %xmm0, %xmm0
    vmovdqu      %xmm0, (%rdi)

    addq $32, %rsi
    addq $16, %rdi
    subq $32, %rdx

.Lhdec_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lhdec_ret_ok

.Lhdec_tail:
    leaq .Lkn_hdec_scalar_lut(%rip), %r8
.p2align 4
.Lhdec_loop1:
    movzbl (%rsi), %eax
    movzbl 1(%rsi), %ecx
    movzbl (%r8, %rax), %eax
    movzbl (%r8, %rcx), %ecx
    movl   %eax, %r9d
    orl    %ecx, %r9d
    testb  $0x80, %r9b
    jnz    .Lhdec_ret_err
    shll   $4, %eax
    orl    %ecx, %eax
    movb   %al, (%rdi)
    addq   $2, %rsi
    incq   %rdi
    subq   $2, %rdx
    jnz    .Lhdec_loop1

.Lhdec_ret_ok:
    movl %r10d, %eax
    ret

.Lhdec_ret_zero:
    xorl %eax, %eax
    ret

.Lhdec_err_vzero:
    vzeroupper
.Lhdec_ret_err:
    movl $-1, %eax
    ret
.size kn_hex_decode_avx2, .-kn_hex_decode_avx2

/*
 * void kn_base64_encode_avx2(
 *     char *out,               %rdi
 *     const uint8_t *in,       %rsi
 *     size_t len)              %rdx
 *
 * Standard RFC 4648 base64 encoder with '=' padding (no trailing NUL byte).
 * 48B->64B unrolled AVX2 fast path (guarded at >= 52B), 24B->32B AVX2 step
 * (guarded at >= 28B), 12B->16B XMM step (guarded at >= 12B), and scalar tail.
 * Never reads past in + len or before in.
 */
.p2align 4
.globl kn_base64_encode_avx2
.type kn_base64_encode_avx2, @function
kn_base64_encode_avx2:
    testq %rdx, %rdx
    jz    .Lb64_ret
    testq %rdi, %rdi
    jz    .Lb64_ret
    testq %rsi, %rsi
    jz    .Lb64_ret

    cmpq $12, %rdx
    jb   .Lb64_tail

    vbroadcasti128 .Lkn_b64_shuf(%rip), %ymm8
    vbroadcasti128 .Lkn_b64_lut(%rip), %ymm9
    vpbroadcastd   .Lkn_b64_m0(%rip), %ymm10
    vpbroadcastd   .Lkn_b64_m1(%rip), %ymm11
    vpbroadcastd   .Lkn_b64_m2(%rip), %ymm12
    vpbroadcastd   .Lkn_b64_m3(%rip), %ymm13
    vpbroadcastb   .Lkn_b64_c51(%rip), %ymm14
    vpbroadcastb   .Lkn_b64_c25(%rip), %ymm15

    cmpq $52, %rdx
    jb   .Lb64_check28

.p2align 4
.Lb64_loop48:
    vmovdqu      0(%rsi), %xmm0
    vinserti128  $1, 12(%rsi), %ymm0, %ymm0
    vmovdqu      24(%rsi), %xmm4
    vinserti128  $1, 36(%rsi), %ymm4, %ymm4

    vpshufb  %ymm8, %ymm0, %ymm0
    vpshufb  %ymm8, %ymm4, %ymm4

    vpand    %ymm10, %ymm0, %ymm1
    vpmulhuw %ymm11, %ymm1, %ymm1
    vpand    %ymm12, %ymm0, %ymm2
    vpmullw  %ymm13, %ymm2, %ymm2
    vpor     %ymm2, %ymm1, %ymm0

    vpand    %ymm10, %ymm4, %ymm5
    vpmulhuw %ymm11, %ymm5, %ymm5
    vpand    %ymm12, %ymm4, %ymm6
    vpmullw  %ymm13, %ymm6, %ymm6
    vpor     %ymm6, %ymm5, %ymm4

    vpsubusb %ymm14, %ymm0, %ymm1
    vpcmpgtb %ymm15, %ymm0, %ymm2
    vpsubb   %ymm2, %ymm1, %ymm1
    vpshufb  %ymm1, %ymm9, %ymm1
    vpaddb   %ymm1, %ymm0, %ymm0

    vpsubusb %ymm14, %ymm4, %ymm5
    vpcmpgtb %ymm15, %ymm4, %ymm6
    vpsubb   %ymm6, %ymm5, %ymm5
    vpshufb  %ymm5, %ymm9, %ymm5
    vpaddb   %ymm5, %ymm4, %ymm4

    vmovdqu %ymm0,  0(%rdi)
    vmovdqu %ymm4, 32(%rdi)
    addq    $48, %rsi
    addq    $64, %rdi
    subq    $48, %rdx
    cmpq    $52, %rdx
    jae     .Lb64_loop48

.Lb64_check28:
    cmpq $28, %rdx
    jb   .Lb64_check12

    vmovdqu      0(%rsi), %xmm0
    vinserti128  $1, 12(%rsi), %ymm0, %ymm0
    vpshufb      %ymm8, %ymm0, %ymm0
    vpand        %ymm10, %ymm0, %ymm1
    vpmulhuw     %ymm11, %ymm1, %ymm1
    vpand        %ymm12, %ymm0, %ymm2
    vpmullw      %ymm13, %ymm2, %ymm2
    vpor         %ymm2, %ymm1, %ymm0
    vpsubusb     %ymm14, %ymm0, %ymm1
    vpcmpgtb     %ymm15, %ymm0, %ymm2
    vpsubb       %ymm2, %ymm1, %ymm1
    vpshufb      %ymm1, %ymm9, %ymm1
    vpaddb       %ymm1, %ymm0, %ymm0
    vmovdqu      %ymm0, (%rdi)
    addq         $24, %rsi
    addq         $32, %rdi
    subq         $24, %rdx

.Lb64_check12:
    cmpq $12, %rdx
    jb   .Lb64_vzero

.p2align 4
.Lb64_loop12:
    vmovq    0(%rsi), %xmm0
    vpinsrd  $2, 8(%rsi), %xmm0, %xmm0
    vpshufb  %xmm8, %xmm0, %xmm0
    vpand    %xmm10, %xmm0, %xmm1
    vpmulhuw %xmm11, %xmm1, %xmm1
    vpand    %xmm12, %xmm0, %xmm2
    vpmullw  %xmm13, %xmm2, %xmm2
    vpor     %xmm2, %xmm1, %xmm0
    vpsubusb %xmm14, %xmm0, %xmm1
    vpcmpgtb %xmm15, %xmm0, %xmm2
    vpsubb   %xmm2, %xmm1, %xmm1
    vpshufb  %xmm1, %xmm9, %xmm1
    vpaddb   %xmm1, %xmm0, %xmm0
    vmovdqu  %xmm0, (%rdi)
    addq     $12, %rsi
    addq     $16, %rdi
    subq     $12, %rdx
    cmpq     $12, %rdx
    jae      .Lb64_loop12

.Lb64_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lb64_ret

.Lb64_tail:
    leaq .Lkn_b64_alpha(%rip), %r8
    cmpq $3, %rdx
    jb   .Lb64_rem

.p2align 4
.Lb64_loop3:
    movzbl 0(%rsi), %eax
    movzbl 1(%rsi), %ecx
    movzbl 2(%rsi), %r9d
    shll   $16, %eax
    shll   $8, %ecx
    orl    %ecx, %eax
    orl    %r9d, %eax

    movl   %eax, %ecx
    shrl   $18, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 0(%rdi)

    movl   %eax, %ecx
    shrl   $12, %ecx
    andl   $63, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 1(%rdi)

    movl   %eax, %ecx
    shrl   $6, %ecx
    andl   $63, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 2(%rdi)

    andl   $63, %eax
    movzbl (%r8, %rax), %eax
    movb   %al, 3(%rdi)

    addq $3, %rsi
    addq $4, %rdi
    subq $3, %rdx
    cmpq $3, %rdx
    jae  .Lb64_loop3

.Lb64_rem:
    testq %rdx, %rdx
    jz    .Lb64_ret

    movzbl 0(%rsi), %eax
    shll   $16, %eax
    cmpq   $2, %rdx
    jb     .Lb64_rem1
    movzbl 1(%rsi), %ecx
    shll   $8, %ecx
    orl    %ecx, %eax

    movl   %eax, %ecx
    shrl   $18, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 0(%rdi)

    movl   %eax, %ecx
    shrl   $12, %ecx
    andl   $63, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 1(%rdi)

    shrl   $6, %eax
    andl   $63, %eax
    movzbl (%r8, %rax), %eax
    movb   %al, 2(%rdi)
    movb   $'=', 3(%rdi)
    ret

.Lb64_rem1:
    movl   %eax, %ecx
    shrl   $18, %ecx
    movzbl (%r8, %rcx), %ecx
    movb   %cl, 0(%rdi)

    shrl   $12, %eax
    andl   $63, %eax
    movzbl (%r8, %rax), %eax
    movb   %al, 1(%rdi)
    movb   $'=', 2(%rdi)
    movb   $'=', 3(%rdi)

.Lb64_ret:
    ret
.size kn_base64_encode_avx2, .-kn_base64_encode_avx2

/*
 * int kn_base64_decode_avx2(
 *     uint8_t *out,            %rdi
 *     const char *in,          %rsi
 *     size_t len)              %rdx
 *
 * Strict RFC 4648 base64 decoder (A-Z, a-z, 0-9, '+', '/').
 * Validates '=' padding (mod-4 == 0 with at most 2 trailing '=' when padded,
 * or unpadded with len % 4 != 1) and rejects nonzero trailing padding bits.
 * 64B->48B unrolled AVX2 loop, 32B->24B AVX2 step, 16B->12B XMM step, and
 * scalar LUT tail. Never reads past in + len or writes past out + out_len.
 */
.p2align 4
.globl kn_base64_decode_avx2
.type kn_base64_decode_avx2, @function
kn_base64_decode_avx2:
    testq %rdx, %rdx
    jz    .Lb64d_ret_zero
    testq %rdi, %rdi
    jz    .Lb64d_ret_err
    testq %rsi, %rsi
    jz    .Lb64d_ret_err

    /* Strip and validate optional trailing '=' padding. */
    cmpb  $'=', -1(%rsi, %rdx)
    jne   .Lb64d_no_pad
    testq $3, %rdx
    jnz   .Lb64d_ret_err
    decq  %rdx
    cmpb  $'=', -1(%rsi, %rdx)
    jne   .Lb64d_calc_len
    decq  %rdx
    cmpb  $'=', -1(%rsi, %rdx)
    je    .Lb64d_ret_err
    jmp   .Lb64d_calc_len

.Lb64d_no_pad:
    movq %rdx, %rax
    andl $3, %eax
    cmpl $1, %eax
    je   .Lb64d_ret_err

.Lb64d_calc_len:
    movq %rdx, %r8
    shrq $2, %r8
    movl $0x2aaaaaaa, %eax
    cmpq %rax, %r8
    ja   .Lb64d_ret_err
    leaq (%r8, %r8, 2), %r10
    movq %rdx, %r9
    andl $3, %r9d
    testl %r9d, %r9d
    jz   .Lb64d_check_int
    leaq -1(%r10, %r9), %r10

.Lb64d_check_int:
    movl $0x7fffffff, %eax
    cmpq %rax, %r10
    ja   .Lb64d_ret_err

    cmpq $16, %rdx
    jb   .Lb64d_tail

    vbroadcasti128 .Lkn_b64d_hi(%rip), %ymm8
    vbroadcasti128 .Lkn_b64d_lo(%rip), %ymm9
    vbroadcasti128 .Lkn_b64d_off(%rip), %ymm10
    vbroadcasti128 .Lkn_b64d_pack(%rip), %ymm11
    vpbroadcastb   .Lkn_hex_0f(%rip), %ymm12
    vpbroadcastb   .Lkn_b64d_slash(%rip), %ymm13
    vpbroadcastd   .Lkn_b64d_m1(%rip), %ymm14
    vpbroadcastd   .Lkn_b64d_m2(%rip), %ymm15

    cmpq $64, %rdx
    jb   .Lb64d_check32

.p2align 4
.Lb64d_loop64:
    vmovdqu  0(%rsi), %ymm0
    vmovdqu 32(%rsi), %ymm4
    vpxor   %ymm3, %ymm3, %ymm3

    /* Validate chunk 0 (bytes 0..31). */
    vpsrlw   $4, %ymm0, %ymm1
    vpand    %ymm12, %ymm1, %ymm1
    vpand    %ymm12, %ymm0, %ymm2
    vpshufb  %ymm1, %ymm8, %ymm5
    vpshufb  %ymm2, %ymm9, %ymm6
    vpand    %ymm6, %ymm5, %ymm5
    vpcmpeqb %ymm3, %ymm5, %ymm5

    /* Validate chunk 1 (bytes 32..63). */
    vpsrlw   $4, %ymm4, %ymm2
    vpand    %ymm12, %ymm2, %ymm2
    vpand    %ymm12, %ymm4, %ymm6
    vpshufb  %ymm2, %ymm8, %ymm7
    vpshufb  %ymm6, %ymm9, %ymm6
    vpand    %ymm6, %ymm7, %ymm7
    vpcmpeqb %ymm3, %ymm7, %ymm7

    vpor      %ymm7, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    testl     %eax, %eax
    jnz       .Lb64d_err_vzero

    /* Translate chunk 0 -> 24 bytes in xmm0[0..11] + xmm3[0..11]. */
    vpcmpeqb   %ymm13, %ymm0, %ymm6
    vpaddb     %ymm6, %ymm1, %ymm1
    vpshufb    %ymm1, %ymm10, %ymm1
    vpaddb     %ymm1, %ymm0, %ymm0
    vpmaddubsw %ymm14, %ymm0, %ymm0
    vpmaddwd   %ymm15, %ymm0, %ymm0
    vpshufb    %ymm11, %ymm0, %ymm0

    /* Translate chunk 1 -> 24 bytes in xmm4[0..11] + xmm7[0..11]. */
    vpcmpeqb   %ymm13, %ymm4, %ymm6
    vpaddb     %ymm6, %ymm2, %ymm2
    vpshufb    %ymm2, %ymm10, %ymm2
    vpaddb     %ymm2, %ymm4, %ymm4
    vpmaddubsw %ymm14, %ymm4, %ymm4
    vpmaddwd   %ymm15, %ymm4, %ymm4
    vpshufb    %ymm11, %ymm4, %ymm4

    /* Store exactly 24 + 24 = 48 bytes without overlap or overrun. */
    vextracti128 $1, %ymm0, %xmm1
    vpslldq      $12, %xmm1, %xmm2
    vpor         %xmm2, %xmm0, %xmm0
    vpsrldq      $4, %xmm1, %xmm1
    vmovdqu      %xmm0,  0(%rdi)
    vmovq        %xmm1, 16(%rdi)

    vextracti128 $1, %ymm4, %xmm5
    vpslldq      $12, %xmm5, %xmm6
    vpor         %xmm6, %xmm4, %xmm4
    vpsrldq      $4, %xmm5, %xmm5
    vmovdqu      %xmm4, 24(%rdi)
    vmovq        %xmm5, 40(%rdi)

    addq $64, %rsi
    addq $48, %rdi
    subq $64, %rdx
    cmpq $64, %rdx
    jae  .Lb64d_loop64

.Lb64d_check32:
    cmpq $32, %rdx
    jb   .Lb64d_check16

    vmovdqu  (%rsi), %ymm0
    vpxor    %ymm3, %ymm3, %ymm3
    vpsrlw   $4, %ymm0, %ymm1
    vpand    %ymm12, %ymm1, %ymm1
    vpand    %ymm12, %ymm0, %ymm2
    vpshufb  %ymm1, %ymm8, %ymm5
    vpshufb  %ymm2, %ymm9, %ymm6
    vpand    %ymm6, %ymm5, %ymm5
    vpcmpeqb %ymm3, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    testl    %eax, %eax
    jnz      .Lb64d_err_vzero

    vpcmpeqb   %ymm13, %ymm0, %ymm6
    vpaddb     %ymm6, %ymm1, %ymm1
    vpshufb    %ymm1, %ymm10, %ymm1
    vpaddb     %ymm1, %ymm0, %ymm0
    vpmaddubsw %ymm14, %ymm0, %ymm0
    vpmaddwd   %ymm15, %ymm0, %ymm0
    vpshufb    %ymm11, %ymm0, %ymm0

    vextracti128 $1, %ymm0, %xmm1
    vpslldq      $12, %xmm1, %xmm2
    vpor         %xmm2, %xmm0, %xmm0
    vpsrldq      $4, %xmm1, %xmm1
    vmovdqu      %xmm0,  0(%rdi)
    vmovq        %xmm1, 16(%rdi)

    addq $32, %rsi
    addq $24, %rdi
    subq $32, %rdx

.Lb64d_check16:
    cmpq $16, %rdx
    jb   .Lb64d_vzero

    vmovdqu  (%rsi), %xmm0
    vpxor    %xmm3, %xmm3, %xmm3
    vpsrlw   $4, %xmm0, %xmm1
    vpand    %xmm12, %xmm1, %xmm1
    vpand    %xmm12, %xmm0, %xmm2
    vpshufb  %xmm1, %xmm8, %xmm5
    vpshufb  %xmm2, %xmm9, %xmm6
    vpand    %xmm6, %xmm5, %xmm5
    vpcmpeqb %xmm3, %xmm5, %xmm5
    vpmovmskb %xmm5, %eax
    testl    %eax, %eax
    jnz      .Lb64d_err_vzero

    vpcmpeqb   %xmm13, %xmm0, %xmm6
    vpaddb     %xmm6, %xmm1, %xmm1
    vpshufb    %xmm1, %xmm10, %xmm1
    vpaddb     %xmm1, %xmm0, %xmm0
    vpmaddubsw %xmm14, %xmm0, %xmm0
    vpmaddwd   %xmm15, %xmm0, %xmm0
    vpshufb    %xmm11, %xmm0, %xmm0

    vmovq   %xmm0, 0(%rdi)
    vpextrd $2, %xmm0, 8(%rdi)

    addq $16, %rsi
    addq $12, %rdi
    subq $16, %rdx

.Lb64d_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lb64d_ret_ok

.Lb64d_tail:
    leaq .Lkn_b64d_scalar_lut(%rip), %r8
    cmpq $4, %rdx
    jb   .Lb64d_rem

.p2align 4
.Lb64d_loop4:
    movzbl 0(%rsi), %eax
    movzbl 1(%rsi), %ecx
    movsbl (%r8, %rax), %eax
    movsbl (%r8, %rcx), %ecx
    movzbl 2(%rsi), %r9d
    movzbl 3(%rsi), %r11d
    movsbl (%r8, %r9), %r9d
    movsbl (%r8, %r11), %r11d

    shll $18, %eax
    shll $12, %ecx
    shll $6, %r9d
    orl  %ecx, %eax
    orl  %r9d, %eax
    /* movsbl turns 0xFF into -1; any shift keeps bit 31 set, valid max is 0x00FFFFFF. */
    orl  %r11d, %eax
    js   .Lb64d_ret_err
    movl %eax, %ecx
    shrl $16, %ecx
    movb %cl, 0(%rdi)
    movl %eax, %ecx
    shrl $8, %ecx
    movb %cl, 1(%rdi)
    movb %al, 2(%rdi)

    addq $4, %rsi
    addq $3, %rdi
    subq $4, %rdx
    cmpq $4, %rdx
    jae  .Lb64d_loop4

.Lb64d_rem:
    testq %rdx, %rdx
    jz    .Lb64d_ret_ok

    movzbl 0(%rsi), %eax
    movzbl 1(%rsi), %ecx
    movzbl (%r8, %rax), %eax
    movzbl (%r8, %rcx), %ecx
    movl   %eax, %r11d
    orl    %ecx, %r11d
    testb  $0x80, %r11b
    jnz    .Lb64d_ret_err

    cmpq $3, %rdx
    je   .Lb64d_rem3

    /* rem == 2: 1 output byte, low 4 bits of c1 must be 0. */
    testl $0x0f, %ecx
    jnz   .Lb64d_ret_err
    shll  $2, %eax
    shrl  $4, %ecx
    orl   %ecx, %eax
    movb  %al, 0(%rdi)
    movl  %r10d, %eax
    ret

.Lb64d_rem3:
    movzbl 2(%rsi), %r9d
    movzbl (%r8, %r9), %r9d
    testb  $0x80, %r9b
    jnz    .Lb64d_ret_err
    /* rem == 3: 2 output bytes, low 2 bits of c2 must be 0. */
    testl $0x03, %r9d
    jnz   .Lb64d_ret_err
    shll  $12, %eax
    shll  $6, %ecx
    orl   %ecx, %eax
    orl   %r9d, %eax
    movl  %eax, %ecx
    shrl  $10, %ecx
    movb  %cl, 0(%rdi)
    shrl  $2, %eax
    movb  %al, 1(%rdi)

.Lb64d_ret_ok:
    movl %r10d, %eax
    ret

.Lb64d_ret_zero:
    xorl %eax, %eax
    ret

.Lb64d_err_vzero:
    vzeroupper
.Lb64d_ret_err:
    movl $-1, %eax
    ret
.size kn_base64_decode_avx2, .-kn_base64_decode_avx2

/*
 * int kn_base64url_decode_avx2(
 *     uint8_t *out,            %rdi
 *     const char *in,          %rsi
 *     size_t len)              %rdx
 *
 * Strict RFC 4648 URL-safe base64url decoder (A-Z, a-z, 0-9, '-', '_').
 * Rejects '+'/'/', bad '=' padding, len % 4 == 1, and nonzero trailing bits.
 * 64B->48B unrolled AVX2 loop, 32B->24B AVX2 step, 16B->12B XMM step, and
 * 256-entry movsbl scalar LUT tail. Never reads past in + len or writes past
 * out + out_len.
 */
.p2align 4
.globl kn_base64url_decode_avx2
.type kn_base64url_decode_avx2, @function
kn_base64url_decode_avx2:
    testq %rdx, %rdx
    jz    .Lb64ud_ret_zero
    testq %rdi, %rdi
    jz    .Lb64ud_ret_err
    testq %rsi, %rsi
    jz    .Lb64ud_ret_err

    /* Strip and validate optional trailing '=' padding. */
    cmpb  $'=', -1(%rsi, %rdx)
    jne   .Lb64ud_no_pad
    testq $3, %rdx
    jnz   .Lb64ud_ret_err
    decq  %rdx
    cmpb  $'=', -1(%rsi, %rdx)
    jne   .Lb64ud_calc_len
    decq  %rdx
    cmpb  $'=', -1(%rsi, %rdx)
    je    .Lb64ud_ret_err
    jmp   .Lb64ud_calc_len

.Lb64ud_no_pad:
    movq %rdx, %rax
    andl $3, %eax
    cmpl $1, %eax
    je   .Lb64ud_ret_err

.Lb64ud_calc_len:
    movq %rdx, %r8
    shrq $2, %r8
    movl $0x2aaaaaaa, %eax
    cmpq %rax, %r8
    ja   .Lb64ud_ret_err
    leaq (%r8, %r8, 2), %r10
    movq %rdx, %r9
    andl $3, %r9d
    testl %r9d, %r9d
    jz   .Lb64ud_check_int
    leaq -1(%r10, %r9), %r10

.Lb64ud_check_int:
    movl $0x7fffffff, %eax
    cmpq %rax, %r10
    ja   .Lb64ud_ret_err

    cmpq $16, %rdx
    jb   .Lb64ud_tail

    vbroadcasti128 .Lkn_b64ud_hi(%rip), %ymm8
    vbroadcasti128 .Lkn_b64ud_lo(%rip), %ymm9
    vbroadcasti128 .Lkn_b64ud_off(%rip), %ymm10
    vbroadcasti128 .Lkn_b64d_pack(%rip), %ymm11
    vpbroadcastb   .Lkn_hex_0f(%rip), %ymm12
    vpbroadcastb   .Lkn_b64ud_us(%rip), %ymm13
    vpbroadcastd   .Lkn_b64d_m1(%rip), %ymm14
    vpbroadcastd   .Lkn_b64d_m2(%rip), %ymm15

    cmpq $64, %rdx
    jb   .Lb64ud_check32

.p2align 4
.Lb64ud_loop64:
    vmovdqu  0(%rsi), %ymm0
    vmovdqu 32(%rsi), %ymm4
    vpxor   %ymm3, %ymm3, %ymm3

    /* Validate chunk 0 (bytes 0..31). */
    vpsrlw   $4, %ymm0, %ymm1
    vpand    %ymm12, %ymm1, %ymm1
    vpand    %ymm12, %ymm0, %ymm2
    vpshufb  %ymm1, %ymm8, %ymm5
    vpshufb  %ymm2, %ymm9, %ymm6
    vpand    %ymm6, %ymm5, %ymm5
    vpcmpeqb %ymm3, %ymm5, %ymm5

    /* Validate chunk 1 (bytes 32..63). */
    vpsrlw   $4, %ymm4, %ymm2
    vpand    %ymm12, %ymm2, %ymm2
    vpand    %ymm12, %ymm4, %ymm6
    vpshufb  %ymm2, %ymm8, %ymm7
    vpshufb  %ymm6, %ymm9, %ymm6
    vpand    %ymm6, %ymm7, %ymm7
    vpcmpeqb %ymm3, %ymm7, %ymm7

    vpor      %ymm7, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    testl     %eax, %eax
    jnz       .Lb64ud_err_vzero

    /* Translate chunk 0 -> 24 bytes ('_' uses hi=5 offset -65 + 33 = -32). */
    vpcmpeqb   %ymm13, %ymm0, %ymm6
    vpshufb    %ymm1, %ymm10, %ymm1
    vpand      .Lkn_b64ud_c33(%rip), %ymm6, %ymm6
    vpaddb     %ymm6, %ymm1, %ymm1
    vpaddb     %ymm1, %ymm0, %ymm0
    vpmaddubsw %ymm14, %ymm0, %ymm0
    vpmaddwd   %ymm15, %ymm0, %ymm0
    vpshufb    %ymm11, %ymm0, %ymm0

    /* Translate chunk 1 -> 24 bytes. */
    vpcmpeqb   %ymm13, %ymm4, %ymm6
    vpshufb    %ymm2, %ymm10, %ymm2
    vpand      .Lkn_b64ud_c33(%rip), %ymm6, %ymm6
    vpaddb     %ymm6, %ymm2, %ymm2
    vpaddb     %ymm2, %ymm4, %ymm4
    vpmaddubsw %ymm14, %ymm4, %ymm4
    vpmaddwd   %ymm15, %ymm4, %ymm4
    vpshufb    %ymm11, %ymm4, %ymm4

    /* Store 24 + 24 = 48 bytes without overlap or overrun. */
    vextracti128 $1, %ymm0, %xmm1
    vpslldq      $12, %xmm1, %xmm2
    vpor         %xmm2, %xmm0, %xmm0
    vpsrldq      $4, %xmm1, %xmm1
    vmovdqu      %xmm0,  0(%rdi)
    vmovq        %xmm1, 16(%rdi)

    vextracti128 $1, %ymm4, %xmm5
    vpslldq      $12, %xmm5, %xmm6
    vpor         %xmm6, %xmm4, %xmm4
    vpsrldq      $4, %xmm5, %xmm5
    vmovdqu      %xmm4, 24(%rdi)
    vmovq        %xmm5, 40(%rdi)

    addq $64, %rsi
    addq $48, %rdi
    subq $64, %rdx
    cmpq $64, %rdx
    jae  .Lb64ud_loop64

.Lb64ud_check32:
    cmpq $32, %rdx
    jb   .Lb64ud_check16

    vmovdqu   (%rsi), %ymm0
    vpxor     %ymm3, %ymm3, %ymm3
    vpsrlw    $4, %ymm0, %ymm1
    vpand     %ymm12, %ymm1, %ymm1
    vpand     %ymm12, %ymm0, %ymm2
    vpshufb   %ymm1, %ymm8, %ymm5
    vpshufb   %ymm2, %ymm9, %ymm6
    vpand     %ymm6, %ymm5, %ymm5
    vpcmpeqb  %ymm3, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    testl     %eax, %eax
    jnz       .Lb64ud_err_vzero

    vpcmpeqb   %ymm13, %ymm0, %ymm6
    vpshufb    %ymm1, %ymm10, %ymm1
    vpand      .Lkn_b64ud_c33(%rip), %ymm6, %ymm6
    vpaddb     %ymm6, %ymm1, %ymm1
    vpaddb     %ymm1, %ymm0, %ymm0
    vpmaddubsw %ymm14, %ymm0, %ymm0
    vpmaddwd   %ymm15, %ymm0, %ymm0
    vpshufb    %ymm11, %ymm0, %ymm0

    vextracti128 $1, %ymm0, %xmm1
    vpslldq      $12, %xmm1, %xmm2
    vpor         %xmm2, %xmm0, %xmm0
    vpsrldq      $4, %xmm1, %xmm1
    vmovdqu      %xmm0,  0(%rdi)
    vmovq        %xmm1, 16(%rdi)

    addq $32, %rsi
    addq $24, %rdi
    subq $32, %rdx

.Lb64ud_check16:
    cmpq $16, %rdx
    jb   .Lb64ud_vzero

    vmovdqu   (%rsi), %xmm0
    vpxor     %xmm3, %xmm3, %xmm3
    vpsrlw    $4, %xmm0, %xmm1
    vpand     %xmm12, %xmm1, %xmm1
    vpand     %xmm12, %xmm0, %xmm2
    vpshufb   %xmm1, %xmm8, %xmm5
    vpshufb   %xmm2, %xmm9, %xmm6
    vpand     %xmm6, %xmm5, %xmm5
    vpcmpeqb  %xmm3, %xmm5, %xmm5
    vpmovmskb %xmm5, %eax
    testl     %eax, %eax
    jnz       .Lb64ud_err_vzero

    vpcmpeqb   %xmm13, %xmm0, %xmm6
    vpshufb    %xmm1, %xmm10, %xmm1
    vpand      .Lkn_b64ud_c33(%rip), %xmm6, %xmm6
    vpaddb     %xmm6, %xmm1, %xmm1
    vpaddb     %xmm1, %xmm0, %xmm0
    vpmaddubsw %xmm14, %xmm0, %xmm0
    vpmaddwd   %xmm15, %xmm0, %xmm0
    vpshufb    %xmm11, %xmm0, %xmm0

    vmovq   %xmm0, 0(%rdi)
    vpextrd $2, %xmm0, 8(%rdi)

    addq $16, %rsi
    addq $12, %rdi
    subq $16, %rdx

.Lb64ud_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Lb64ud_ret_ok

.Lb64ud_tail:
    leaq .Lkn_b64ud_scalar_lut(%rip), %r8
    cmpq $4, %rdx
    jb   .Lb64ud_rem

.p2align 4
.Lb64ud_loop4:
    movzbl 0(%rsi), %eax
    movzbl 1(%rsi), %ecx
    movsbl (%r8, %rax), %eax
    movsbl (%r8, %rcx), %ecx
    movzbl 2(%rsi), %r9d
    movzbl 3(%rsi), %r11d
    movsbl (%r8, %r9), %r9d
    movsbl (%r8, %r11), %r11d

    shll $18, %eax
    shll $12, %ecx
    shll $6, %r9d
    orl  %ecx, %eax
    orl  %r9d, %eax
    orl  %r11d, %eax
    js   .Lb64ud_ret_err
    movl %eax, %ecx
    shrl $16, %ecx
    movb %cl, 0(%rdi)
    movl %eax, %ecx
    shrl $8, %ecx
    movb %cl, 1(%rdi)
    movb %al, 2(%rdi)

    addq $4, %rsi
    addq $3, %rdi
    subq $4, %rdx
    cmpq $4, %rdx
    jae  .Lb64ud_loop4

.Lb64ud_rem:
    testq %rdx, %rdx
    jz    .Lb64ud_ret_ok

    movzbl 0(%rsi), %eax
    movzbl 1(%rsi), %ecx
    movzbl (%r8, %rax), %eax
    movzbl (%r8, %rcx), %ecx
    movl   %eax, %r11d
    orl    %ecx, %r11d
    testb  $0x80, %r11b
    jnz    .Lb64ud_ret_err

    cmpq $3, %rdx
    je   .Lb64ud_rem3

    testl $0x0f, %ecx
    jnz   .Lb64ud_ret_err
    shll  $2, %eax
    shrl  $4, %ecx
    orl   %ecx, %eax
    movb  %al, 0(%rdi)
    movl  %r10d, %eax
    ret

.Lb64ud_rem3:
    movzbl 2(%rsi), %r9d
    movzbl (%r8, %r9), %r9d
    testb  $0x80, %r9b
    jnz    .Lb64ud_ret_err
    testl  $0x03, %r9d
    jnz    .Lb64ud_ret_err
    shll   $12, %eax
    shll   $6, %ecx
    orl    %ecx, %eax
    orl    %r9d, %eax
    movl   %eax, %ecx
    shrl   $10, %ecx
    movb   %cl, 0(%rdi)
    shrl   $2, %eax
    movb   %al, 1(%rdi)

.Lb64ud_ret_ok:
    movl %r10d, %eax
    ret

.Lb64ud_ret_zero:
    xorl %eax, %eax
    ret

.Lb64ud_err_vzero:
    vzeroupper
.Lb64ud_ret_err:
    movl $-1, %eax
    ret
.size kn_base64url_decode_avx2, .-kn_base64url_decode_avx2

/*
 * size_t kn_json_escape_scan_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Scans s[0..len-1] for the first byte requiring JSON string escaping:
 * '"' (0x22), '\\' (0x5C), or control bytes < 0x20 (unsigned).
 * 32B/iter AVX2 vpmovmskb loop, 16B XMM step, and scalar byte tail.
 * Returns index in [0, len), or len if clean (0 if s == NULL or len == 0).
 */
.p2align 4
.globl kn_json_escape_scan_avx2
.type kn_json_escape_scan_avx2, @function
kn_json_escape_scan_avx2:
    testq %rsi, %rsi
    jz    .Ljes_ret_zero
    testq %rdi, %rdi
    jz    .Ljes_ret_zero

    xorl %ecx, %ecx
    movq %rsi, %rdx

    cmpq $32, %rdx
    jb   .Ljes_check16

    vpbroadcastb .Lkn_jes_quote(%rip), %ymm1
    vpbroadcastb .Lkn_jes_bslash(%rip), %ymm2
    vpbroadcastb .Lkn_jes_c1f(%rip), %ymm3
    vpxor        %ymm4, %ymm4, %ymm4

.p2align 4
.Ljes_loop32:
    vmovdqu   (%rdi, %rcx), %ymm0
    vpcmpeqb  %ymm1, %ymm0, %ymm5
    vpcmpeqb  %ymm2, %ymm0, %ymm6
    vpsubusb  %ymm3, %ymm0, %ymm7
    vpcmpeqb  %ymm4, %ymm7, %ymm7
    vpor      %ymm6, %ymm5, %ymm5
    vpor      %ymm7, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    testl     %eax, %eax
    jnz       .Ljes_found_vzero
    addq      $32, %rcx
    subq      $32, %rdx
    cmpq      $32, %rdx
    jae       .Ljes_loop32

    cmpq $16, %rdx
    jb   .Ljes_vzero

    vmovdqu   (%rdi, %rcx), %xmm0
    vpcmpeqb  %xmm1, %xmm0, %xmm5
    vpcmpeqb  %xmm2, %xmm0, %xmm6
    vpsubusb  %xmm3, %xmm0, %xmm7
    vpcmpeqb  %xmm4, %xmm7, %xmm7
    vpor      %xmm6, %xmm5, %xmm5
    vpor      %xmm7, %xmm5, %xmm5
    vpmovmskb %xmm5, %eax
    testl     %eax, %eax
    jnz       .Ljes_found_vzero
    addq      $16, %rcx
    subq      $16, %rdx

.Ljes_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Ljes_ret_cur
    jmp   .Ljes_tail

.Ljes_check16:
    cmpq $16, %rdx
    jb   .Ljes_tail

    vpbroadcastb .Lkn_jes_quote(%rip), %xmm1
    vpbroadcastb .Lkn_jes_bslash(%rip), %xmm2
    vpbroadcastb .Lkn_jes_c1f(%rip), %xmm3
    vpxor        %xmm4, %xmm4, %xmm4

    vmovdqu   (%rdi, %rcx), %xmm0
    vpcmpeqb  %xmm1, %xmm0, %xmm5
    vpcmpeqb  %xmm2, %xmm0, %xmm6
    vpsubusb  %xmm3, %xmm0, %xmm7
    vpcmpeqb  %xmm4, %xmm7, %xmm7
    vpor      %xmm6, %xmm5, %xmm5
    vpor      %xmm7, %xmm5, %xmm5
    vpmovmskb %xmm5, %eax
    testl     %eax, %eax
    jnz       .Ljes_found_xmm
    addq      $16, %rcx
    subq      $16, %rdx
    jz        .Ljes_ret_cur

.p2align 4
.Ljes_tail:
    movzbl (%rdi, %rcx), %eax
    cmpl   $0x20, %eax
    jb     .Ljes_ret_cur
    cmpl   $'"', %eax
    je     .Ljes_ret_cur
    cmpl   $'\\', %eax
    je     .Ljes_ret_cur
    incq   %rcx
    decq   %rdx
    jnz    .Ljes_tail

.Ljes_ret_cur:
    movq %rcx, %rax
    ret

.Ljes_found_vzero:
    vzeroupper
.Ljes_found_xmm:
    bsfl %eax, %eax
    addq %rcx, %rax
    ret

.Ljes_ret_zero:
    xorl %eax, %eax
    ret
.size kn_json_escape_scan_avx2, .-kn_json_escape_scan_avx2

/*
 * void kn_ascii_tolower_avx2(
 *     char *dst,               %rdi
 *     const char *src,         %rsi
 *     size_t len)              %rdx
 *
 * Lowercases ASCII bytes 'A'..'Z' (0x41..0x5A) to 'a'..'z' (0x61..0x7A);
 * copies all other bytes 0x00..0xFF unchanged.
 * 32B/iter AVX2 vpcmpgtb range test + vpaddb 0x20, 16B XMM step, byte tail.
 * Safe in-place (dst == src) and for unaligned pointers.
 */
.p2align 4
.globl kn_ascii_tolower_avx2
.type kn_ascii_tolower_avx2, @function
kn_ascii_tolower_avx2:
    testq %rdx, %rdx
    jz    .Ltl_ret
    testq %rdi, %rdi
    jz    .Ltl_ret
    testq %rsi, %rsi
    jz    .Ltl_ret

    cmpq $32, %rdx
    jb   .Ltl_check16

    vpbroadcastb .Lkn_tl_c40(%rip), %ymm1
    vpbroadcastb .Lkn_tl_c5b(%rip), %ymm2
    vpbroadcastb .Lkn_tl_c20(%rip), %ymm3

.p2align 4
.Ltl_loop32:
    vmovdqu  (%rsi), %ymm0
    vpcmpgtb %ymm1, %ymm0, %ymm4
    vpcmpgtb %ymm0, %ymm2, %ymm5
    vpand    %ymm5, %ymm4, %ymm4
    vpand    %ymm3, %ymm4, %ymm4
    vpaddb   %ymm4, %ymm0, %ymm0
    vmovdqu  %ymm0, (%rdi)
    addq     $32, %rsi
    addq     $32, %rdi
    subq     $32, %rdx
    cmpq     $32, %rdx
    jae      .Ltl_loop32

    cmpq $16, %rdx
    jb   .Ltl_vzero

    vmovdqu  (%rsi), %xmm0
    vpcmpgtb %xmm1, %xmm0, %xmm4
    vpcmpgtb %xmm0, %xmm2, %xmm5
    vpand    %xmm5, %xmm4, %xmm4
    vpand    %xmm3, %xmm4, %xmm4
    vpaddb   %xmm4, %xmm0, %xmm0
    vmovdqu  %xmm0, (%rdi)
    addq     $16, %rsi
    addq     $16, %rdi
    subq     $16, %rdx

.Ltl_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Ltl_ret
    jmp   .Ltl_tail

.Ltl_check16:
    cmpq $16, %rdx
    jb   .Ltl_tail

    vpbroadcastb .Lkn_tl_c40(%rip), %xmm1
    vpbroadcastb .Lkn_tl_c5b(%rip), %xmm2
    vpbroadcastb .Lkn_tl_c20(%rip), %xmm3

    vmovdqu  (%rsi), %xmm0
    vpcmpgtb %xmm1, %xmm0, %xmm4
    vpcmpgtb %xmm0, %xmm2, %xmm5
    vpand    %xmm5, %xmm4, %xmm4
    vpand    %xmm3, %xmm4, %xmm4
    vpaddb   %xmm4, %xmm0, %xmm0
    vmovdqu  %xmm0, (%rdi)
    addq     $16, %rsi
    addq     $16, %rdi
    subq     $16, %rdx
    jz       .Ltl_ret

.p2align 4
.Ltl_tail:
    movzbl (%rsi), %eax
    leal   -'A'(%rax), %ecx
    cmpb   $26, %cl
    jae    .Ltl_store
    addl   $0x20, %eax
.Ltl_store:
    movb   %al, (%rdi)
    incq   %rsi
    incq   %rdi
    decq   %rdx
    jnz    .Ltl_tail

.Ltl_ret:
    ret
.size kn_ascii_tolower_avx2, .-kn_ascii_tolower_avx2

/*
 * void kn_ascii_toupper_avx2(
 *     char *dst,               %rdi
 *     const char *src,         %rsi
 *     size_t len)              %rdx
 *
 * Uppercases ASCII bytes 'a'..'z' (0x61..0x7A) to 'A'..'Z' (0x41..0x5A);
 * copies all other bytes 0x00..0xFF unchanged.
 * 32B/iter AVX2 vpcmpgtb range test + vpsubb 0x20, 16B XMM step, byte tail.
 * Safe in-place (dst == src) and for unaligned pointers.
 */
.p2align 4
.globl kn_ascii_toupper_avx2
.type kn_ascii_toupper_avx2, @function
kn_ascii_toupper_avx2:
    testq %rdx, %rdx
    jz    .Ltu_ret
    testq %rdi, %rdi
    jz    .Ltu_ret
    testq %rsi, %rsi
    jz    .Ltu_ret

    cmpq $32, %rdx
    jb   .Ltu_check16

    vpbroadcastb .Lkn_tu_c60(%rip), %ymm1
    vpbroadcastb .Lkn_tu_c7b(%rip), %ymm2
    vpbroadcastb .Lkn_tl_c20(%rip), %ymm3

.p2align 4
.Ltu_loop32:
    vmovdqu  (%rsi), %ymm0
    vpcmpgtb %ymm1, %ymm0, %ymm4
    vpcmpgtb %ymm0, %ymm2, %ymm5
    vpand    %ymm5, %ymm4, %ymm4
    vpand    %ymm3, %ymm4, %ymm4
    vpsubb   %ymm4, %ymm0, %ymm0
    vmovdqu  %ymm0, (%rdi)
    addq     $32, %rsi
    addq     $32, %rdi
    subq     $32, %rdx
    cmpq     $32, %rdx
    jae      .Ltu_loop32

    cmpq $16, %rdx
    jb   .Ltu_vzero

    vmovdqu  (%rsi), %xmm0
    vpcmpgtb %xmm1, %xmm0, %xmm4
    vpcmpgtb %xmm0, %xmm2, %xmm5
    vpand    %xmm5, %xmm4, %xmm4
    vpand    %xmm3, %xmm4, %xmm4
    vpsubb   %xmm4, %xmm0, %xmm0
    vmovdqu  %xmm0, (%rdi)
    addq     $16, %rsi
    addq     $16, %rdi
    subq     $16, %rdx

.Ltu_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Ltu_ret
    jmp   .Ltu_tail

.Ltu_check16:
    cmpq $16, %rdx
    jb   .Ltu_tail

    vpbroadcastb .Lkn_tu_c60(%rip), %xmm1
    vpbroadcastb .Lkn_tu_c7b(%rip), %xmm2
    vpbroadcastb .Lkn_tl_c20(%rip), %xmm3

    vmovdqu  (%rsi), %xmm0
    vpcmpgtb %xmm1, %xmm0, %xmm4
    vpcmpgtb %xmm0, %xmm2, %xmm5
    vpand    %xmm5, %xmm4, %xmm4
    vpand    %xmm3, %xmm4, %xmm4
    vpsubb   %xmm4, %xmm0, %xmm0
    vmovdqu  %xmm0, (%rdi)
    addq     $16, %rsi
    addq     $16, %rdi
    subq     $16, %rdx
    jz       .Ltu_ret

.p2align 4
.Ltu_tail:
    movzbl (%rsi), %eax
    leal   -'a'(%rax), %ecx
    cmpb   $26, %cl
    jae    .Ltu_store
    subl   $0x20, %eax
.Ltu_store:
    movb   %al, (%rdi)
    incq   %rsi
    incq   %rdi
    decq   %rdx
    jnz    .Ltu_tail

.Ltu_ret:
    ret
.size kn_ascii_toupper_avx2, .-kn_ascii_toupper_avx2

/*
 * size_t kn_memchr2_avx2(
 *     const void *s,           %rdi
 *     size_t len,              %rsi
 *     uint8_t a,               %edx (%dl)
 *     uint8_t b)               %ecx (%cl)
 *
 * Scans s[0..len-1] for the first occurrence of byte a or byte b.
 * 32B/iter AVX2 vpcmpeqb + vpmovmskb loop, 16B XMM step, byte tail.
 * Returns index in [0, len), or len if not found (0 if s == NULL or len == 0).
 */
.p2align 4
.globl kn_memchr2_avx2
.type kn_memchr2_avx2, @function
kn_memchr2_avx2:
    testq %rsi, %rsi
    jz    .Lmc2_ret_zero
    testq %rdi, %rdi
    jz    .Lmc2_ret_zero

    xorl %r8d, %r8d

    cmpq $32, %rsi
    jb   .Lmc2_check16

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %ymm1
    vmovd        %ecx, %xmm2
    vpbroadcastb %xmm2, %ymm2

.p2align 4
.Lmc2_loop32:
    vmovdqu   (%rdi, %r8), %ymm0
    vpcmpeqb  %ymm1, %ymm0, %ymm3
    vpcmpeqb  %ymm2, %ymm0, %ymm4
    vpor      %ymm4, %ymm3, %ymm3
    vpmovmskb %ymm3, %eax
    testl     %eax, %eax
    jnz       .Lmc2_found_vzero
    addq      $32, %r8
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lmc2_loop32

    cmpq $16, %rsi
    jb   .Lmc2_vzero

    vmovdqu   (%rdi, %r8), %xmm0
    vpcmpeqb  %xmm1, %xmm0, %xmm3
    vpcmpeqb  %xmm2, %xmm0, %xmm4
    vpor      %xmm4, %xmm3, %xmm3
    vpmovmskb %xmm3, %eax
    testl     %eax, %eax
    jnz       .Lmc2_found_vzero
    addq      $16, %r8
    subq      $16, %rsi

.Lmc2_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lmc2_ret_cur
    jmp   .Lmc2_tail

.Lmc2_check16:
    cmpq $16, %rsi
    jb   .Lmc2_tail

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %xmm1
    vmovd        %ecx, %xmm2
    vpbroadcastb %xmm2, %xmm2

    vmovdqu   (%rdi, %r8), %xmm0
    vpcmpeqb  %xmm1, %xmm0, %xmm3
    vpcmpeqb  %xmm2, %xmm0, %xmm4
    vpor      %xmm4, %xmm3, %xmm3
    vpmovmskb %xmm3, %eax
    testl     %eax, %eax
    jnz       .Lmc2_found_xmm
    addq      $16, %r8
    subq      $16, %rsi
    jz        .Lmc2_ret_cur

.p2align 4
.Lmc2_tail:
    movzbl (%rdi, %r8), %eax
    cmpb   %dl, %al
    je     .Lmc2_ret_cur
    cmpb   %cl, %al
    je     .Lmc2_ret_cur
    incq   %r8
    decq   %rsi
    jnz    .Lmc2_tail

.Lmc2_ret_cur:
    movq %r8, %rax
    ret

.Lmc2_found_vzero:
    vzeroupper
.Lmc2_found_xmm:
    bsfl %eax, %eax
    addq %r8, %rax
    ret

.Lmc2_ret_zero:
    xorl %eax, %eax
    ret
.size kn_memchr2_avx2, .-kn_memchr2_avx2

/*
 * size_t kn_memchr1_avx2(
 *     const void *s,           %rdi
 *     size_t len,              %rsi
 *     uint8_t a)               %edx (%dl)
 *
 * Scans s[0..len-1] for the first occurrence of byte a.
 * 32B/iter AVX2 vpcmpeqb + vpmovmskb + bsfl loop, 16B XMM step, byte tail.
 * Returns index in [0, len), or len if not found (0 if s == NULL or len == 0).
 */
.p2align 4
.globl kn_memchr1_avx2
.type kn_memchr1_avx2, @function
kn_memchr1_avx2:
    testq %rsi, %rsi
    jz    .Lmc1_ret_zero
    testq %rdi, %rdi
    jz    .Lmc1_ret_zero

    xorl %r8d, %r8d

    cmpq $32, %rsi
    jb   .Lmc1_check16

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %ymm1

.p2align 4
.Lmc1_loop32:
    vpcmpeqb  (%rdi, %r8), %ymm1, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lmc1_found_vzero
    addq      $32, %r8
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lmc1_loop32

    cmpq $16, %rsi
    jb   .Lmc1_vzero

    vpcmpeqb  (%rdi, %r8), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    testl     %eax, %eax
    jnz       .Lmc1_found_vzero
    addq      $16, %r8
    subq      $16, %rsi

.Lmc1_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lmc1_ret_cur
    jmp   .Lmc1_tail

.Lmc1_check16:
    cmpq $16, %rsi
    jb   .Lmc1_tail

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %xmm1

    vpcmpeqb  (%rdi, %r8), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    testl     %eax, %eax
    jnz       .Lmc1_found_xmm
    addq      $16, %r8
    subq      $16, %rsi
    jz        .Lmc1_ret_cur

.p2align 4
.Lmc1_tail:
    cmpb %dl, (%rdi, %r8)
    je   .Lmc1_ret_cur
    incq %r8
    decq %rsi
    jnz  .Lmc1_tail

.Lmc1_ret_cur:
    movq %r8, %rax
    ret

.Lmc1_found_vzero:
    vzeroupper
.Lmc1_found_xmm:
    bsfl %eax, %eax
    addq %r8, %rax
    ret

.Lmc1_ret_zero:
    xorl %eax, %eax
    ret
.size kn_memchr1_avx2, .-kn_memchr1_avx2

/*
 * int kn_ascii_eq_ci_avx2(
 *     const char *a,           %rdi
 *     const char *b,           %rsi
 *     size_t len)              %rdx
 *
 * Case-insensitive ASCII byte equality check over len bytes using exact
 * ['A'..'Z'] | 0x20 folding (does not stop at NUL).
 * Bytes differ only if (a ^ b) has bits outside (is_alpha(a | 0x20) ? 0x20 : 0).
 * 32B/iter AVX2 loop, 16B XMM step, byte tail.
 * Returns 1 if equal, 0 otherwise (1 if len == 0; 0 if len > 0 and NULL ptr).
 */
.p2align 4
.globl kn_ascii_eq_ci_avx2
.type kn_ascii_eq_ci_avx2, @function
kn_ascii_eq_ci_avx2:
    testq %rdx, %rdx
    jz    .Laec_ret_true
    testq %rdi, %rdi
    jz    .Laec_ret_false
    testq %rsi, %rsi
    jz    .Laec_ret_false
    cmpq  %rsi, %rdi
    je    .Laec_ret_true

    cmpq $32, %rdx
    jb   .Laec_check16

    vpbroadcastb .Lkn_tl_c20(%rip), %ymm5
    vpbroadcastb .Lkn_tu_c60(%rip), %ymm6
    vpbroadcastb .Lkn_tu_c7b(%rip), %ymm7

.p2align 4
.Laec_loop32:
    vmovdqu  (%rdi), %ymm0
    vpxor    (%rsi), %ymm0, %ymm2
    vpor     %ymm5, %ymm0, %ymm3
    vpcmpgtb %ymm6, %ymm3, %ymm4
    vpcmpgtb %ymm3, %ymm7, %ymm3
    vpand    %ymm3, %ymm4, %ymm4
    vpand    %ymm5, %ymm4, %ymm4
    vpandn   %ymm2, %ymm4, %ymm2
    vptest   %ymm2, %ymm2
    jnz      .Laec_ret_false_vzero
    addq     $32, %rdi
    addq     $32, %rsi
    subq     $32, %rdx
    cmpq     $32, %rdx
    jae      .Laec_loop32

    cmpq $16, %rdx
    jb   .Laec_vzero

    vmovdqu  (%rdi), %xmm0
    vpxor    (%rsi), %xmm0, %xmm2
    vpor     %xmm5, %xmm0, %xmm3
    vpcmpgtb %xmm6, %xmm3, %xmm4
    vpcmpgtb %xmm3, %xmm7, %xmm3
    vpand    %xmm3, %xmm4, %xmm4
    vpand    %xmm5, %xmm4, %xmm4
    vpandn   %xmm2, %xmm4, %xmm2
    vptest   %xmm2, %xmm2
    jnz      .Laec_ret_false_vzero
    addq     $16, %rdi
    addq     $16, %rsi
    subq     $16, %rdx

.Laec_vzero:
    vzeroupper
    testq %rdx, %rdx
    jz    .Laec_ret_true
    jmp   .Laec_tail

.Laec_check16:
    cmpq $16, %rdx
    jb   .Laec_tail

    vpbroadcastb .Lkn_tl_c20(%rip), %xmm5
    vpbroadcastb .Lkn_tu_c60(%rip), %xmm6
    vpbroadcastb .Lkn_tu_c7b(%rip), %xmm7

    vmovdqu  (%rdi), %xmm0
    vpxor    (%rsi), %xmm0, %xmm2
    vpor     %xmm5, %xmm0, %xmm3
    vpcmpgtb %xmm6, %xmm3, %xmm4
    vpcmpgtb %xmm3, %xmm7, %xmm3
    vpand    %xmm3, %xmm4, %xmm4
    vpand    %xmm5, %xmm4, %xmm4
    vpandn   %xmm2, %xmm4, %xmm2
    vptest   %xmm2, %xmm2
    jnz      .Laec_ret_false
    addq     $16, %rdi
    addq     $16, %rsi
    subq     $16, %rdx
    jz       .Laec_ret_true

.p2align 4
.Laec_tail:
    movzbl (%rdi), %eax
    movzbl (%rsi), %ecx
    leal   -'A'(%rax), %r8d
    cmpb   $26, %r8b
    jae    .Laec_ta_done
    orl    $0x20, %eax
.Laec_ta_done:
    leal   -'A'(%rcx), %r8d
    cmpb   $26, %r8b
    jae    .Laec_tb_done
    orl    $0x20, %ecx
.Laec_tb_done:
    cmpl   %ecx, %eax
    jne    .Laec_ret_false
    incq   %rdi
    incq   %rsi
    decq   %rdx
    jnz    .Laec_tail

.Laec_ret_true:
    movl $1, %eax
    ret

.Laec_ret_false_vzero:
    vzeroupper
.Laec_ret_false:
    xorl %eax, %eax
    ret
.size kn_ascii_eq_ci_avx2, .-kn_ascii_eq_ci_avx2

/*
 * int kn_memcmp_eq_avx2(
 *     const void *a,           %rdi
 *     const void *b,           %rsi
 *     size_t len)              %rdx
 *
 * Exact byte-equality check over len bytes (does not stop at NUL).
 * 32B/iter AVX2 vpcmpeqb + vpmovmskb loop with overlapping final 32B check for
 * len >= 32, and non-overreading 16/8/4/2/1 checks for len < 32.
 * Returns 1 if equal, 0 otherwise (1 if len == 0; 0 if len > 0 and NULL ptr).
 */
.p2align 4
.globl kn_memcmp_eq_avx2
.type kn_memcmp_eq_avx2, @function
kn_memcmp_eq_avx2:
    testq %rdx, %rdx
    jz    .Lmeq_ret_true
    testq %rdi, %rdi
    jz    .Lmeq_ret_false
    testq %rsi, %rsi
    jz    .Lmeq_ret_false
    cmpq  %rsi, %rdi
    je    .Lmeq_ret_true

    cmpq $32, %rdx
    jb   .Lmeq_check16

.p2align 4
.Lmeq_loop32:
    vmovdqu   (%rdi), %ymm0
    vpcmpeqb  (%rsi), %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    cmpl      $-1, %eax
    jne       .Lmeq_ret_false_vzero
    addq      $32, %rdi
    addq      $32, %rsi
    subq      $32, %rdx
    cmpq      $32, %rdx
    jae       .Lmeq_loop32

    testq     %rdx, %rdx
    jz        .Lmeq_ret_true_vzero

    /* Safe overlapping tail load: original length >= 32. */
    vmovdqu   -32(%rdi, %rdx), %ymm0
    vpcmpeqb  -32(%rsi, %rdx), %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    cmpl      $-1, %eax
    jne       .Lmeq_ret_false_vzero

.Lmeq_ret_true_vzero:
    vzeroupper
.Lmeq_ret_true:
    movl $1, %eax
    ret

.Lmeq_check16:
    cmpq $16, %rdx
    jb   .Lmeq_check8
    vmovdqu   (%rdi), %xmm0
    vpcmpeqb  (%rsi), %xmm0, %xmm0
    vpmovmskb %xmm0, %eax
    cmpl      $0xFFFF, %eax
    jne       .Lmeq_ret_false
    addq      $16, %rdi
    addq      $16, %rsi
    subq      $16, %rdx
    jz        .Lmeq_ret_true

.Lmeq_check8:
    cmpq $8, %rdx
    jb   .Lmeq_check4
    movq (%rdi), %rax
    cmpq (%rsi), %rax
    jne  .Lmeq_ret_false
    addq $8, %rdi
    addq $8, %rsi
    subq $8, %rdx
    jz   .Lmeq_ret_true

.Lmeq_check4:
    cmpq $4, %rdx
    jb   .Lmeq_check2
    movl (%rdi), %eax
    cmpl (%rsi), %eax
    jne  .Lmeq_ret_false
    addq $4, %rdi
    addq $4, %rsi
    subq $4, %rdx
    jz   .Lmeq_ret_true

.Lmeq_check2:
    cmpq  $2, %rdx
    jb    .Lmeq_check1
    movzwl (%rdi), %eax
    cmpw  (%rsi), %ax
    jne   .Lmeq_ret_false
    addq  $2, %rdi
    addq  $2, %rsi
    subq  $2, %rdx
    jz    .Lmeq_ret_true

.Lmeq_check1:
    movzbl (%rdi), %eax
    cmpb   (%rsi), %al
    jne    .Lmeq_ret_false
    movl   $1, %eax
    ret

.Lmeq_ret_false_vzero:
    vzeroupper
.Lmeq_ret_false:
    xorl %eax, %eax
    ret
.size kn_memcmp_eq_avx2, .-kn_memcmp_eq_avx2

/*
 * size_t kn_byte_count_avx2(
 *     const void *s,           %rdi
 *     size_t len,              %rsi
 *     uint8_t needle)          %edx (%dl)
 *
 * Counts occurrences of byte needle in s[0..len-1].
 * 32B/iter AVX2 vpcmpeqb + vpmovmskb + popcnt loop, 16B XMM step, byte tail.
 * Returns 0 when s == NULL or len == 0.
 */
.p2align 4
.globl kn_byte_count_avx2
.type kn_byte_count_avx2, @function
kn_byte_count_avx2:
    xorl %r8d, %r8d
    testq %rsi, %rsi
    jz    .Lbc_ret
    testq %rdi, %rdi
    jz    .Lbc_ret

    cmpq $32, %rsi
    jb   .Lbc_check16

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %ymm1

.p2align 4
.Lbc_loop32:
    vpcmpeqb  (%rdi), %ymm1, %ymm0
    vpmovmskb %ymm0, %eax
    popcntl   %eax, %eax
    addq      %rax, %r8
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbc_loop32

    cmpq $16, %rsi
    jb   .Lbc_vzero

    vpcmpeqb  (%rdi), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    popcntl   %eax, %eax
    addq      %rax, %r8
    addq      $16, %rdi
    subq      $16, %rsi

.Lbc_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbc_ret
    jmp   .Lbc_tail

.Lbc_check16:
    cmpq $16, %rsi
    jb   .Lbc_tail

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %xmm1

    vpcmpeqb  (%rdi), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    popcntl   %eax, %eax
    addq      %rax, %r8
    addq      $16, %rdi
    subq      $16, %rsi
    jz        .Lbc_ret

.p2align 4
.Lbc_tail:
    cmpb   %dl, (%rdi)
    sete   %al
    movzbl %al, %eax
    addq   %rax, %r8
    incq   %rdi
    decq   %rsi
    jnz    .Lbc_tail

.Lbc_ret:
    movq %r8, %rax
    ret
.size kn_byte_count_avx2, .-kn_byte_count_avx2

/*
 * size_t kn_memchr_not_avx2(
 *     const void *s,           %rdi
 *     size_t len,              %rsi
 *     uint8_t needle)          %edx (%dl)
 *
 * Scans s[0..len-1] for the first byte != needle.
 * 32B/iter AVX2 vpcmpeqb + vpmovmskb loop, 16B XMM step, byte tail.
 * Returns index in [0, len), or len if all bytes equal needle (0 on NULL/len=0).
 */
.p2align 4
.globl kn_memchr_not_avx2
.type kn_memchr_not_avx2, @function
kn_memchr_not_avx2:
    testq %rsi, %rsi
    jz    .Lmcn_ret_zero
    testq %rdi, %rdi
    jz    .Lmcn_ret_zero

    xorl %r8d, %r8d

    cmpq $32, %rsi
    jb   .Lmcn_check16

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %ymm1

.p2align 4
.Lmcn_loop32:
    vpcmpeqb  (%rdi, %r8), %ymm1, %ymm0
    vpmovmskb %ymm0, %eax
    cmpl      $-1, %eax
    jne       .Lmcn_found_vzero
    addq      $32, %r8
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lmcn_loop32

    cmpq $16, %rsi
    jb   .Lmcn_vzero

    vpcmpeqb  (%rdi, %r8), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    cmpl      $0xFFFF, %eax
    jne       .Lmcn_found_vzero
    addq      $16, %r8
    subq      $16, %rsi

.Lmcn_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lmcn_ret_cur
    jmp   .Lmcn_tail

.Lmcn_check16:
    cmpq $16, %rsi
    jb   .Lmcn_tail

    vmovd        %edx, %xmm1
    vpbroadcastb %xmm1, %xmm1

    vpcmpeqb  (%rdi, %r8), %xmm1, %xmm0
    vpmovmskb %xmm0, %eax
    cmpl      $0xFFFF, %eax
    jne       .Lmcn_found_xmm
    addq      $16, %r8
    subq      $16, %rsi
    jz        .Lmcn_ret_cur

.p2align 4
.Lmcn_tail:
    cmpb %dl, (%rdi, %r8)
    jne  .Lmcn_ret_cur
    incq %r8
    decq %rsi
    jnz  .Lmcn_tail

.Lmcn_ret_cur:
    movq %r8, %rax
    ret

.Lmcn_found_vzero:
    vzeroupper
.Lmcn_found_xmm:
    notl %eax
    bsfl %eax, %eax
    addq %r8, %rax
    ret

.Lmcn_ret_zero:
    xorl %eax, %eax
    ret
.size kn_memchr_not_avx2, .-kn_memchr_not_avx2

/*
 * void kn_xor_key_stream_avx2(
 *     uint8_t *out,            %rdi
 *     const uint8_t *a,        %rsi
 *     const uint8_t *b,        %rdx
 *     size_t len)              %rcx
 *
 * Computes out[i] = a[i] ^ b[i] for i in [0, len).
 * 32B/iter AVX2 vpxor loop, 16B XMM step, 8B GPR loop, 1B tail.
 * Alias-safe for out == a, out == b, a == b, and out == a == b.
 */
.p2align 4
.globl kn_xor_key_stream_avx2
.type kn_xor_key_stream_avx2, @function
kn_xor_key_stream_avx2:
    testq %rcx, %rcx
    jz    .Lxks_ret
    testq %rdi, %rdi
    jz    .Lxks_ret
    testq %rsi, %rsi
    jz    .Lxks_ret
    testq %rdx, %rdx
    jz    .Lxks_ret

    cmpq $32, %rcx
    jb   .Lxks_check16

.p2align 4
.Lxks_loop32:
    vmovdqu (%rsi), %ymm0
    vpxor   (%rdx), %ymm0, %ymm0
    vmovdqu %ymm0, (%rdi)
    addq    $32, %rdi
    addq    $32, %rsi
    addq    $32, %rdx
    subq    $32, %rcx
    cmpq    $32, %rcx
    jae     .Lxks_loop32

    cmpq $16, %rcx
    jb   .Lxks_vzero

    vmovdqu (%rsi), %xmm0
    vpxor   (%rdx), %xmm0, %xmm0
    vmovdqu %xmm0, (%rdi)
    addq    $16, %rdi
    addq    $16, %rsi
    addq    $16, %rdx
    subq    $16, %rcx

.Lxks_vzero:
    vzeroupper
    jmp .Lxks_tail8

.Lxks_check16:
    cmpq $16, %rcx
    jb   .Lxks_tail8

    vmovdqu (%rsi), %xmm0
    vpxor   (%rdx), %xmm0, %xmm0
    vmovdqu %xmm0, (%rdi)
    addq    $16, %rdi
    addq    $16, %rsi
    addq    $16, %rdx
    subq    $16, %rcx

.Lxks_tail8:
    cmpq $8, %rcx
    jb   .Lxks_tail1

.p2align 4
.Lxks_loop8:
    movq (%rsi), %r8
    xorq (%rdx), %r8
    movq %r8, (%rdi)
    addq $8, %rdi
    addq $8, %rsi
    addq $8, %rdx
    subq $8, %rcx
    cmpq $8, %rcx
    jae  .Lxks_loop8

.Lxks_tail1:
    testq %rcx, %rcx
    jz    .Lxks_ret

.p2align 4
.Lxks_loop1:
    movzbl (%rsi), %r8d
    xorb   (%rdx), %r8b
    movb   %r8b, (%rdi)
    incq   %rdi
    incq   %rsi
    incq   %rdx
    decq   %rcx
    jnz    .Lxks_loop1

.Lxks_ret:
    ret
.size kn_xor_key_stream_avx2, .-kn_xor_key_stream_avx2

/*
 * int kn_byte_minmax_avx2(
 *     const void *s,           %rdi
 *     size_t len,              %rsi
 *     uint8_t *out_min,        %rdx
 *     uint8_t *out_max)        %rcx
 *
 * Computes min and max unsigned byte values across s[0..len-1] in one pass.
 * 32B/iter AVX2 vpminub + vpmaxub loop, 16B XMM step, branchless byte tail.
 * Returns 1 if len > 0 and s != NULL, 0 otherwise (leaving outputs untouched).
 * Zero stack usage.
 */
.p2align 4
.globl kn_byte_minmax_avx2
.type kn_byte_minmax_avx2, @function
kn_byte_minmax_avx2:
    testq %rsi, %rsi
    jz    .Lbmm_ret_zero
    testq %rdi, %rdi
    jz    .Lbmm_ret_zero

    cmpq $32, %rsi
    jb   .Lbmm_check16

    cmpq $64, %rsi
    jb   .Lbmm_init32

    vmovdqu  0(%rdi), %ymm0
    vmovdqu 32(%rdi), %ymm4
    vmovdqa %ymm0, %ymm1
    vmovdqa %ymm4, %ymm5
    addq    $64, %rdi
    subq    $64, %rsi
    cmpq    $128, %rsi
    jb      .Lbmm_loop64_check

.p2align 4
.Lbmm_loop128:
    vmovdqu  0(%rdi), %ymm2
    vmovdqu 32(%rdi), %ymm3
    vmovdqu 64(%rdi), %ymm6
    vmovdqu 96(%rdi), %ymm7
    vpminub %ymm2, %ymm0, %ymm0
    vpmaxub %ymm2, %ymm1, %ymm1
    vpminub %ymm3, %ymm4, %ymm4
    vpmaxub %ymm3, %ymm5, %ymm5
    vpminub %ymm6, %ymm0, %ymm0
    vpmaxub %ymm6, %ymm1, %ymm1
    vpminub %ymm7, %ymm4, %ymm4
    vpmaxub %ymm7, %ymm5, %ymm5
    addq    $128, %rdi
    subq    $128, %rsi
    cmpq    $128, %rsi
    jae     .Lbmm_loop128

.Lbmm_loop64_check:
    cmpq $64, %rsi
    jb   .Lbmm_merge64
    vmovdqu  0(%rdi), %ymm2
    vmovdqu 32(%rdi), %ymm3
    vpminub %ymm2, %ymm0, %ymm0
    vpmaxub %ymm2, %ymm1, %ymm1
    vpminub %ymm3, %ymm4, %ymm4
    vpmaxub %ymm3, %ymm5, %ymm5
    addq    $64, %rdi
    subq    $64, %rsi

.Lbmm_merge64:
    vpminub %ymm4, %ymm0, %ymm0
    vpmaxub %ymm5, %ymm1, %ymm1
    cmpq    $32, %rsi
    jb      .Lbmm_fold_ymm
    jmp     .Lbmm_loop32

.Lbmm_init32:
    vmovdqu (%rdi), %ymm0
    vmovdqa %ymm0, %ymm1
    addq    $32, %rdi
    subq    $32, %rsi
    cmpq    $32, %rsi
    jb      .Lbmm_fold_ymm

.p2align 4
.Lbmm_loop32:
    vmovdqu (%rdi), %ymm2
    vpminub %ymm2, %ymm0, %ymm0
    vpmaxub %ymm2, %ymm1, %ymm1
    addq    $32, %rdi
    subq    $32, %rsi
    cmpq    $32, %rsi
    jae     .Lbmm_loop32

.Lbmm_fold_ymm:
    vextracti128 $1, %ymm0, %xmm2
    vextracti128 $1, %ymm1, %xmm3
    vpminub      %xmm2, %xmm0, %xmm0
    vpmaxub      %xmm3, %xmm1, %xmm1
    vzeroupper

    cmpq $16, %rsi
    jb   .Lbmm_reduce_xmm

    vmovdqu (%rdi), %xmm2
    vpminub %xmm2, %xmm0, %xmm0
    vpmaxub %xmm2, %xmm1, %xmm1
    addq    $16, %rdi
    subq    $16, %rsi
    jmp     .Lbmm_reduce_xmm

.Lbmm_check16:
    cmpq $16, %rsi
    jb   .Lbmm_small

    vmovdqu (%rdi), %xmm0
    vmovdqa %xmm0, %xmm1
    addq    $16, %rdi
    subq    $16, %rsi

.Lbmm_reduce_xmm:
    vpsrldq $8, %xmm0, %xmm2
    vpsrldq $8, %xmm1, %xmm3
    vpminub %xmm2, %xmm0, %xmm0
    vpmaxub %xmm3, %xmm1, %xmm1
    vpsrldq $4, %xmm0, %xmm2
    vpsrldq $4, %xmm1, %xmm3
    vpminub %xmm2, %xmm0, %xmm0
    vpmaxub %xmm3, %xmm1, %xmm1
    vpsrldq $2, %xmm0, %xmm2
    vpsrldq $2, %xmm1, %xmm3
    vpminub %xmm2, %xmm0, %xmm0
    vpmaxub %xmm3, %xmm1, %xmm1
    vpsrldq $1, %xmm0, %xmm2
    vpsrldq $1, %xmm1, %xmm3
    vpminub %xmm2, %xmm0, %xmm0
    vpmaxub %xmm3, %xmm1, %xmm1
    vmovd   %xmm0, %r8d
    vmovd   %xmm1, %r9d
    movzbl  %r8b, %r8d
    movzbl  %r9b, %r9d
    testq   %rsi, %rsi
    jz      .Lbmm_store
    jmp     .Lbmm_tail

.Lbmm_small:
    movzbl (%rdi), %r8d
    movl   %r8d, %r9d
    incq   %rdi
    decq   %rsi
    jz     .Lbmm_store

.p2align 4
.Lbmm_tail:
    movzbl (%rdi), %eax
    cmpl   %r8d, %eax
    cmovbl %eax, %r8d
    cmpl   %r9d, %eax
    cmoval %eax, %r9d
    incq   %rdi
    decq   %rsi
    jnz    .Lbmm_tail

.Lbmm_store:
    testq %rdx, %rdx
    jz    .Lbmm_store_max
    movb  %r8b, (%rdx)
.Lbmm_store_max:
    testq %rcx, %rcx
    jz    .Lbmm_ret_one
    movb  %r9b, (%rcx)
.Lbmm_ret_one:
    movl  $1, %eax
    ret

.Lbmm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_byte_minmax_avx2, .-kn_byte_minmax_avx2

/*
 * int kn_mem_is_zero_avx2(
 *     const void *s,           %rdi
 *     size_t len)              %rsi
 *
 * Checks whether every byte in s[0..len-1] is 0x00.
 * 32B/iter AVX2 vptest loop with immediate early-exit on first non-zero 32B
 * chunk, 16B XMM step, byte tail. Zero stack usage.
 * Returns 1 when all bytes are 0 (or len == 0), 0 otherwise (or s == NULL with len > 0).
 */
.p2align 4
.globl kn_mem_is_zero_avx2
.type kn_mem_is_zero_avx2, @function
kn_mem_is_zero_avx2:
    testq %rsi, %rsi
    jz    .Lmiz_ret_one
    testq %rdi, %rdi
    jz    .Lmiz_ret_zero

    cmpq $32, %rsi
    jb   .Lmiz_check16

.p2align 4
.Lmiz_loop32:
    vmovdqu (%rdi), %ymm0
    vptest  %ymm0, %ymm0
    jnz     .Lmiz_ret_zero_vzero
    addq    $32, %rdi
    subq    $32, %rsi
    cmpq    $32, %rsi
    jae     .Lmiz_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Lmiz_ret_one

.Lmiz_check16:
    cmpq    $16, %rsi
    jb      .Lmiz_tail
    vmovdqu (%rdi), %xmm0
    vptest  %xmm0, %xmm0
    jnz     .Lmiz_ret_zero
    addq    $16, %rdi
    subq    $16, %rsi
    jz      .Lmiz_ret_one

.p2align 4
.Lmiz_tail:
    cmpb $0, (%rdi)
    jne  .Lmiz_ret_zero
    incq %rdi
    decq %rsi
    jnz  .Lmiz_tail

.Lmiz_ret_one:
    movl $1, %eax
    ret

.Lmiz_ret_zero_vzero:
    vzeroupper
.Lmiz_ret_zero:
    xorl %eax, %eax
    ret
.size kn_mem_is_zero_avx2, .-kn_mem_is_zero_avx2

/*
 * int kn_ascii_all_digits_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is in
 * ['0'..'9'] (0x30..0x39), else 0.
 * Unsigned range check via biased signed compare:
 *   t = (uint8_t)c - 0x30  -> in [0..9] iff (uint8_t)t < 10
 *   (int8_t)(t - 0x80) > (int8_t)(10 - 1 - 0x80)  <=>  (int8_t)(c + 0xB0) > (int8_t)0x89
 *   Wait: c - 0x30 - 0x80 = c - 0xB0 = c + 0x50 mod 256!
 *   Verify:
 *     c = 0x30 ('0'): 0x30 - 0xB0 = 0x80 (-128), > -119 (0x89) is false (valid)
 *     c = 0x39 ('9'): 0x39 - 0xB0 = 0x89 (-119), > -119 (0x89) is false (valid)
 *     c = 0x3A (':'): 0x3A - 0xB0 = 0x8A (-118), > -119 (0x89) is true  (invalid)
 *     c = 0x2F ('/'): 0x2F - 0xB0 = 0x7F (+127), > -119 (0x89) is true  (invalid)
 *     c = 0xFF      : 0xFF - 0xB0 = 0x4F (+79),  > -119 (0x89) is true  (invalid)
 *     c = 0x00      : 0x00 - 0xB0 = 0x50 (+80),  > -119 (0x89) is true  (invalid)
 *   AT&T vpcmpgtb src, dst_cmp, res computes (signed dst_cmp > signed src).
 *   So vpcmpgtb %ymm2(0x89), %ymm0(c - 0xB0), %ymm0 gives 0xFF on non-digit bytes.
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack usage.
 */
.p2align 4
.globl kn_ascii_all_digits_avx2
.type kn_ascii_all_digits_avx2, @function
kn_ascii_all_digits_avx2:
    testq %rsi, %rsi
    jz    .Ldig_ret_zero
    testq %rdi, %rdi
    jz    .Ldig_ret_zero

    cmpq $32, %rsi
    jb   .Ldig_check16

    vpbroadcastb .Lkn_dig_bias(%rip), %ymm1
    vpbroadcastb .Lkn_dig_lim(%rip), %ymm2

.p2align 4
.Ldig_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm0
    vpcmpgtb  %ymm2, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Ldig_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Ldig_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Ldig_ret_one

.Ldig_check16:
    cmpq $16, %rsi
    jb   .Ldig_tail

    vpbroadcastb .Lkn_dig_bias(%rip), %xmm1
    vpbroadcastb .Lkn_dig_lim(%rip), %xmm2
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm0
    vpcmpgtb     %xmm2, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Ldig_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Ldig_ret_one

.p2align 4
.Ldig_tail:
    movzbl (%rdi), %eax
    subl   $0x30, %eax
    cmpl   $9, %eax
    ja     .Ldig_ret_zero
    incq   %rdi
    decq   %rsi
    jnz    .Ldig_tail

.Ldig_ret_one:
    movl $1, %eax
    ret

.Ldig_ret_zero_vzero:
    vzeroupper
.Ldig_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_digits_avx2, .-kn_ascii_all_digits_avx2

/*
 * uint32_t kn_u32_sum_avx2(
 *     const uint32_t *data,    %rdi
 *     size_t count)            %rsi
 *
 * Wrapping 32-bit unsigned sum over count uint32_t elements.
 * 8x uint32_t/iter AVX2 vpaddd loop (16x unrolled dual-accumulator fast path),
 * 4x XMM step, horizontal reduction, scalar tail. Zero stack usage.
 * Returns 0 when count == 0 or data == NULL.
 */
.p2align 4
.globl kn_u32_sum_avx2
.type kn_u32_sum_avx2, @function
kn_u32_sum_avx2:
    testq %rsi, %rsi
    jz    .Lu32s_ret_zero
    testq %rdi, %rdi
    jz    .Lu32s_ret_zero

    cmpq $8, %rsi
    jb   .Lu32s_check4

    vpxor %ymm0, %ymm0, %ymm0
    cmpq  $16, %rsi
    jb    .Lu32s_loop8

    vpxor %ymm1, %ymm1, %ymm1

.p2align 4
.Lu32s_loop16:
    vpaddd  0(%rdi), %ymm0, %ymm0
    vpaddd 32(%rdi), %ymm1, %ymm1
    addq   $64, %rdi
    subq   $16, %rsi
    cmpq   $16, %rsi
    jae    .Lu32s_loop16

    vpaddd %ymm1, %ymm0, %ymm0
    cmpq   $8, %rsi
    jb     .Lu32s_fold_ymm

.p2align 4
.Lu32s_loop8:
    vpaddd (%rdi), %ymm0, %ymm0
    addq   $32, %rdi
    subq   $8, %rsi
    cmpq   $8, %rsi
    jae    .Lu32s_loop8

.Lu32s_fold_ymm:
    vextracti128 $1, %ymm0, %xmm1
    vpaddd       %xmm1, %xmm0, %xmm0
    vzeroupper

    cmpq $4, %rsi
    jb   .Lu32s_reduce_xmm
    vpaddd (%rdi), %xmm0, %xmm0
    addq   $16, %rdi
    subq   $4, %rsi
    jmp    .Lu32s_reduce_xmm

.Lu32s_check4:
    cmpq $4, %rsi
    jb   .Lu32s_small

    vmovdqu (%rdi), %xmm0
    addq    $16, %rdi
    subq    $4, %rsi

.Lu32s_reduce_xmm:
    vpsrldq $8, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vpsrldq $4, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vmovd   %xmm0, %eax
    testq   %rsi, %rsi
    jz      .Lu32s_ret
    jmp     .Lu32s_tail

.Lu32s_small:
    xorl %eax, %eax

.p2align 4
.Lu32s_tail:
    addl (%rdi), %eax
    addq $4, %rdi
    decq %rsi
    jnz  .Lu32s_tail

.Lu32s_ret:
    ret

.Lu32s_ret_zero:
    xorl %eax, %eax
    ret
.size kn_u32_sum_avx2, .-kn_u32_sum_avx2

/*
 * int kn_ascii_all_hex_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * hex digit ('0'..'9', 'a'..'f', 'A'..'F'), else 0.
 * Case-fold via (c | 0x20) maps 'A'..'F' onto 'a'..'f' with zero false
 * positives. Two biased unsigned range checks via vpsubb + vpcmpgtb:
 *   not_dig   = (int8)(c - 0xB0) > (int8)0x89
 *   not_alpha = (int8)((c | 0x20) - 0xE1) > (int8)0x85
 *   invalid   = not_dig & not_alpha
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_hex_avx2
.type kn_ascii_all_hex_avx2, @function
kn_ascii_all_hex_avx2:
    testq %rsi, %rsi
    jz    .Lahex_ret_zero
    testq %rdi, %rdi
    jz    .Lahex_ret_zero

    cmpq $32, %rsi
    jb   .Lahex_check16

    vpbroadcastb .Lkn_dig_bias(%rip), %ymm1
    vpbroadcastb .Lkn_dig_lim(%rip), %ymm2
    vpbroadcastb .Lkn_tl_c20(%rip), %ymm3
    vpbroadcastb .Lkn_hex_bias(%rip), %ymm4
    vpbroadcastb .Lkn_hex_lim(%rip), %ymm5

.p2align 4
.Lahex_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm6
    vpcmpgtb  %ymm2, %ymm6, %ymm6
    vpor      %ymm3, %ymm0, %ymm0
    vpsubb    %ymm4, %ymm0, %ymm0
    vpcmpgtb  %ymm5, %ymm0, %ymm0
    vpand     %ymm6, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lahex_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lahex_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Lahex_ret_one

.Lahex_check16:
    cmpq $16, %rsi
    jb   .Lahex_tail

    vpbroadcastb .Lkn_dig_bias(%rip), %xmm1
    vpbroadcastb .Lkn_dig_lim(%rip), %xmm2
    vpbroadcastb .Lkn_tl_c20(%rip), %xmm3
    vpbroadcastb .Lkn_hex_bias(%rip), %xmm4
    vpbroadcastb .Lkn_hex_lim(%rip), %xmm5
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm6
    vpcmpgtb     %xmm2, %xmm6, %xmm6
    vpor         %xmm3, %xmm0, %xmm0
    vpsubb       %xmm4, %xmm0, %xmm0
    vpcmpgtb     %xmm5, %xmm0, %xmm0
    vpand        %xmm6, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Lahex_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Lahex_ret_one

.p2align 4
.Lahex_tail:
    movzbl (%rdi), %eax
    leal   -0x30(%rax), %ecx
    cmpl   $9, %ecx
    jbe    .Lahex_tail_ok
    orl    $0x20, %eax
    subl   $0x61, %eax
    cmpl   $5, %eax
    ja     .Lahex_ret_zero
.Lahex_tail_ok:
    incq   %rdi
    decq   %rsi
    jnz    .Lahex_tail

.Lahex_ret_one:
    movl $1, %eax
    ret

.Lahex_ret_zero_vzero:
    vzeroupper
.Lahex_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_hex_avx2, .-kn_ascii_all_hex_avx2

/*
 * int kn_u32_minmax_avx2(
 *     const uint32_t *data,    %rdi
 *     size_t count,            %rsi
 *     uint32_t *out_min,       %rdx
 *     uint32_t *out_max)       %rcx
 *
 * Single-pass unsigned 32-bit min/max across count elements.
 * 8x uint32_t/iter AVX2 vpminud + vpmaxud loop, 4x XMM step, horizontal
 * reduction, scalar tail. Zero stack usage.
 * Returns 1 if count > 0 and data != NULL, else 0 leaving outputs untouched.
 * Handles NULL out_min/out_max and out_min == out_max.
 */
.p2align 4
.globl kn_u32_minmax_avx2
.type kn_u32_minmax_avx2, @function
kn_u32_minmax_avx2:
    testq %rsi, %rsi
    jz    .Lu32mm_ret_zero
    testq %rdi, %rdi
    jz    .Lu32mm_ret_zero

    cmpq $8, %rsi
    jb   .Lu32mm_check4

    vmovdqu (%rdi), %ymm0
    vmovdqa %ymm0, %ymm1
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jb      .Lu32mm_fold_ymm

.p2align 4
.Lu32mm_loop8:
    vmovdqu (%rdi), %ymm2
    vpminud %ymm2, %ymm0, %ymm0
    vpmaxud %ymm2, %ymm1, %ymm1
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jae     .Lu32mm_loop8

.Lu32mm_fold_ymm:
    vextracti128 $1, %ymm0, %xmm2
    vpminud      %xmm2, %xmm0, %xmm0
    vextracti128 $1, %ymm1, %xmm3
    vpmaxud      %xmm3, %xmm1, %xmm1
    vzeroupper

    cmpq $4, %rsi
    jb   .Lu32mm_reduce_xmm
    vmovdqu (%rdi), %xmm2
    vpminud %xmm2, %xmm0, %xmm0
    vpmaxud %xmm2, %xmm1, %xmm1
    addq    $16, %rdi
    subq    $4, %rsi
    jmp     .Lu32mm_reduce_xmm

.Lu32mm_check4:
    cmpq $4, %rsi
    jb   .Lu32mm_small
    vmovdqu (%rdi), %xmm0
    vmovdqa %xmm0, %xmm1
    addq    $16, %rdi
    subq    $4, %rsi

.Lu32mm_reduce_xmm:
    vpshufd $0xEE, %xmm0, %xmm2
    vpminud %xmm2, %xmm0, %xmm0
    vpshufd $0x55, %xmm0, %xmm2
    vpminud %xmm2, %xmm0, %xmm0
    vmovd   %xmm0, %r8d

    vpshufd $0xEE, %xmm1, %xmm3
    vpmaxud %xmm3, %xmm1, %xmm1
    vpshufd $0x55, %xmm1, %xmm3
    vpmaxud %xmm3, %xmm1, %xmm1
    vmovd   %xmm1, %r9d

    testq %rsi, %rsi
    jz    .Lu32mm_store
    jmp   .Lu32mm_tail

.Lu32mm_small:
    movl (%rdi), %r8d
    movl %r8d, %r9d
    addq $4, %rdi
    decq %rsi
    jz   .Lu32mm_store

.p2align 4
.Lu32mm_tail:
    movl   (%rdi), %eax
    cmpl   %r8d, %eax
    cmovbl %eax, %r8d
    cmpl   %r9d, %eax
    cmoval %eax, %r9d
    addq   $4, %rdi
    decq   %rsi
    jnz    .Lu32mm_tail

.Lu32mm_store:
    testq %rdx, %rdx
    jz    .Lu32mm_store_max
    movl  %r8d, (%rdx)
.Lu32mm_store_max:
    testq %rcx, %rcx
    jz    .Lu32mm_ret_one
    movl  %r9d, (%rcx)
.Lu32mm_ret_one:
    movl  $1, %eax
    ret

.Lu32mm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_u32_minmax_avx2, .-kn_u32_minmax_avx2

/*
 * int kn_ascii_all_printable_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is in
 * [0x20..0x7E], else 0.
 * Unsigned range check via biased signed compare:
 *   t = (uint8_t)c - 0x20  -> in [0..0x5E] iff (uint8_t)t <= 0x5E
 *   (int8_t)(c - 0xA0) > (int8_t)0xDE (-34) identifies non-printable bytes.
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_printable_avx2
.type kn_ascii_all_printable_avx2, @function
kn_ascii_all_printable_avx2:
    testq %rsi, %rsi
    jz    .Laprn_ret_zero
    testq %rdi, %rdi
    jz    .Laprn_ret_zero

    cmpq $32, %rsi
    jb   .Laprn_check16

    vpbroadcastb .Lkn_prn_bias(%rip), %ymm1
    vpbroadcastb .Lkn_prn_lim(%rip), %ymm2

.p2align 4
.Laprn_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm0
    vpcmpgtb  %ymm2, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Laprn_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Laprn_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Laprn_ret_one

.Laprn_check16:
    cmpq $16, %rsi
    jb   .Laprn_tail

    vpbroadcastb .Lkn_prn_bias(%rip), %xmm1
    vpbroadcastb .Lkn_prn_lim(%rip), %xmm2
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm0
    vpcmpgtb     %xmm2, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Laprn_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Laprn_ret_one

.p2align 4
.Laprn_tail:
    movzbl (%rdi), %eax
    subl   $0x20, %eax
    cmpl   $0x5E, %eax
    ja     .Laprn_ret_zero
    incq   %rdi
    decq   %rsi
    jnz    .Laprn_tail

.Laprn_ret_one:
    movl $1, %eax
    ret

.Laprn_ret_zero_vzero:
    vzeroupper
.Laprn_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_printable_avx2, .-kn_ascii_all_printable_avx2

/*
 * size_t kn_u32_eq_count_avx2(
 *     const uint32_t *data,    %rdi
 *     size_t count,            %rsi
 *     uint32_t needle)         %edx
 *
 * Counts exact occurrences of needle in data[0..count-1].
 * 8x uint32_t/iter AVX2 vpcmpeqd + vpmovmskb + popcntl (4 bits per matching
 * lane, shifted right by 2 once after vector loops), 4x XMM step, scalar tail.
 * Zero stack usage. Returns 0 when count == 0 or data == NULL.
 */
.p2align 4
.globl kn_u32_eq_count_avx2
.type kn_u32_eq_count_avx2, @function
kn_u32_eq_count_avx2:
    xorl  %eax, %eax
    testq %rsi, %rsi
    jz    .Lu32eq_ret
    testq %rdi, %rdi
    jz    .Lu32eq_ret

    cmpq $8, %rsi
    jb   .Lu32eq_check4

    vmovd        %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

.p2align 4
.Lu32eq_loop8:
    vpcmpeqd  (%rdi), %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32eq_loop8

    cmpq $4, %rsi
    jb   .Lu32eq_vzero

    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32eq_vzero:
    vzeroupper
    shrq  $2, %rax
    testq %rsi, %rsi
    jz    .Lu32eq_ret
    jmp   .Lu32eq_tail

.Lu32eq_check4:
    cmpq $4, %rsi
    jb   .Lu32eq_tail

    vmovd     %edx, %xmm0
    vpshufd   $0x00, %xmm0, %xmm0
    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $2, %ecx
    movq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi
    jz        .Lu32eq_ret

.p2align 4
.Lu32eq_tail:
    cmpl   %edx, (%rdi)
    sete   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Lu32eq_tail

.Lu32eq_ret:
    ret
.size kn_u32_eq_count_avx2, .-kn_u32_eq_count_avx2

/*
 * int kn_ascii_all_alpha_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * letter ('A'..'Z' or 'a'..'z'), else 0.
 * Case-fold via (c | 0x20) maps 'A'..'Z' onto 'a'..'z' with zero false
 * positives. Biased unsigned range check:
 *   (int8_t)((c | 0x20) - 0xE1) > (int8_t)0x99 (-103)
 * identifies non-alpha bytes.
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_alpha_avx2
.type kn_ascii_all_alpha_avx2, @function
kn_ascii_all_alpha_avx2:
    testq %rsi, %rsi
    jz    .Laalp_ret_zero
    testq %rdi, %rdi
    jz    .Laalp_ret_zero

    cmpq $32, %rsi
    jb   .Laalp_check16

    vpbroadcastb .Lkn_tl_c20(%rip), %ymm1
    vpbroadcastb .Lkn_hex_bias(%rip), %ymm2
    vpbroadcastb .Lkn_alpha_lim(%rip), %ymm3

.p2align 4
.Laalp_loop32:
    vmovdqu   (%rdi), %ymm0
    vpor      %ymm1, %ymm0, %ymm0
    vpsubb    %ymm2, %ymm0, %ymm0
    vpcmpgtb  %ymm3, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Laalp_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Laalp_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Laalp_ret_one

.Laalp_check16:
    cmpq $16, %rsi
    jb   .Laalp_tail

    vpbroadcastb .Lkn_tl_c20(%rip), %xmm1
    vpbroadcastb .Lkn_hex_bias(%rip), %xmm2
    vpbroadcastb .Lkn_alpha_lim(%rip), %xmm3
    vmovdqu      (%rdi), %xmm0
    vpor         %xmm1, %xmm0, %xmm0
    vpsubb       %xmm2, %xmm0, %xmm0
    vpcmpgtb     %xmm3, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Laalp_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Laalp_ret_one

.p2align 4
.Laalp_tail:
    movzbl (%rdi), %eax
    orl    $0x20, %eax
    subl   $0x61, %eax
    cmpl   $25, %eax
    ja     .Laalp_ret_zero
    incq   %rdi
    decq   %rsi
    jnz    .Laalp_tail

.Laalp_ret_one:
    movl $1, %eax
    ret

.Laalp_ret_zero_vzero:
    vzeroupper
.Laalp_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_alpha_avx2, .-kn_ascii_all_alpha_avx2

/*
 * void kn_byte_replace_avx2(
 *     uint8_t *dst,            %rdi
 *     const uint8_t *src,      %rsi
 *     size_t len,              %rdx
 *     uint8_t from,            %ecx
 *     uint8_t to)              %r8d
 *
 * Copies src[0..len-1] to dst[0..len-1], replacing every byte equal to from
 * with to. Safe when dst == src (in-place). Zero stack usage.
 * 32B/iter AVX2 vpcmpeqb + vpblendvb loop, 16B XMM step, byte tail.
 */
.p2align 4
.globl kn_byte_replace_avx2
.type kn_byte_replace_avx2, @function
kn_byte_replace_avx2:
    testq %rdx, %rdx
    jz    .Lbrep_ret
    testq %rdi, %rdi
    jz    .Lbrep_ret
    testq %rsi, %rsi
    jz    .Lbrep_ret

    movzbl %cl, %ecx
    movzbl %r8b, %r8d

    cmpq $32, %rdx
    jb   .Lbrep_check16

    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %ymm1
    vmovd        %r8d, %xmm2
    vpbroadcastb %xmm2, %ymm2

.p2align 4
.Lbrep_loop32:
    vmovdqu   (%rsi), %ymm3
    vpcmpeqb  %ymm1, %ymm3, %ymm0
    vpblendvb %ymm0, %ymm2, %ymm3, %ymm3
    vmovdqu   %ymm3, (%rdi)
    addq      $32, %rsi
    addq      $32, %rdi
    subq      $32, %rdx
    cmpq      $32, %rdx
    jae       .Lbrep_loop32

    vzeroupper
    cmpq $16, %rdx
    jae  .Lbrep_step16
    testq %rdx, %rdx
    jz    .Lbrep_ret
    jmp   .Lbrep_tail

.Lbrep_check16:
    cmpq $16, %rdx
    jb   .Lbrep_tail

    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %xmm1
    vmovd        %r8d, %xmm2
    vpbroadcastb %xmm2, %xmm2

.Lbrep_step16:
    vmovdqu   (%rsi), %xmm3
    vpcmpeqb  %xmm1, %xmm3, %xmm0
    vpblendvb %xmm0, %xmm2, %xmm3, %xmm3
    vmovdqu   %xmm3, (%rdi)
    addq      $16, %rsi
    addq      $16, %rdi
    subq      $16, %rdx
    jz        .Lbrep_ret

.p2align 4
.Lbrep_tail:
    movzbl (%rsi), %eax
    cmpl   %ecx, %eax
    cmovel %r8d, %eax
    movb   %al, (%rdi)
    incq   %rsi
    incq   %rdi
    decq   %rdx
    jnz    .Lbrep_tail

.Lbrep_ret:
    ret
.size kn_byte_replace_avx2, .-kn_byte_replace_avx2

/*
 * int kn_ascii_all_alnum_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is ASCII
 * alphanumeric ('0'..'9', 'A'..'Z', or 'a'..'z'), else 0.
 * Biased unsigned range checks:
 *   is_digit: (int8_t)0x8A > (int8_t)(c - 0xB0)
 *   is_alpha: (int8_t)0x9A > (int8_t)((c | 0x20) - 0xE1)
 * Combined via vpor + vpmovmskb; early exit on first non-alnum chunk.
 * 32B/iter AVX2 loop, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_alnum_avx2
.type kn_ascii_all_alnum_avx2, @function
kn_ascii_all_alnum_avx2:
    testq %rsi, %rsi
    jz    .Laaln_ret_zero
    testq %rdi, %rdi
    jz    .Laaln_ret_zero

    cmpq $32, %rsi
    jb   .Laaln_check16

    vpbroadcastb .Lkn_dig_bias(%rip), %ymm1
    vpbroadcastb .Lkn_alnum_dlim(%rip), %ymm2
    vpbroadcastb .Lkn_tl_c20(%rip), %ymm3
    vpbroadcastb .Lkn_hex_bias(%rip), %ymm4
    vpbroadcastb .Lkn_alnum_alim(%rip), %ymm7

.p2align 4
.Laaln_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm5
    vpcmpgtb  %ymm5, %ymm2, %ymm5
    vpor      %ymm3, %ymm0, %ymm6
    vpsubb    %ymm4, %ymm6, %ymm6
    vpcmpgtb  %ymm6, %ymm7, %ymm6
    vpor      %ymm6, %ymm5, %ymm5
    vpmovmskb %ymm5, %eax
    cmpl      $-1, %eax
    jne       .Laaln_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Laaln_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Laaln_ret_one

.Laaln_check16:
    cmpq $16, %rsi
    jb   .Laaln_tail

    vpbroadcastb .Lkn_dig_bias(%rip), %xmm1
    vpbroadcastb .Lkn_alnum_dlim(%rip), %xmm2
    vpbroadcastb .Lkn_tl_c20(%rip), %xmm3
    vpbroadcastb .Lkn_hex_bias(%rip), %xmm4
    vpbroadcastb .Lkn_alnum_alim(%rip), %xmm7
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm5
    vpcmpgtb     %xmm5, %xmm2, %xmm5
    vpor         %xmm3, %xmm0, %xmm6
    vpsubb       %xmm4, %xmm6, %xmm6
    vpcmpgtb     %xmm6, %xmm7, %xmm6
    vpor         %xmm6, %xmm5, %xmm5
    vpmovmskb    %xmm5, %eax
    cmpl         $0xFFFF, %eax
    jne          .Laaln_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Laaln_ret_one

.p2align 4
.Laaln_tail:
    movzbl (%rdi), %eax
    leal   -0x30(%rax), %ecx
    cmpl   $9, %ecx
    jbe    .Laaln_tail_next
    orl    $0x20, %eax
    subl   $0x61, %eax
    cmpl   $25, %eax
    ja     .Laaln_ret_zero
.Laaln_tail_next:
    incq   %rdi
    decq   %rsi
    jnz    .Laaln_tail

.Laaln_ret_one:
    movl $1, %eax
    ret

.Laaln_ret_zero_vzero:
    vzeroupper
.Laaln_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_alnum_avx2, .-kn_ascii_all_alnum_avx2

/*
 * size_t kn_ascii_trim_left_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns the index of the first byte not in {' ', '\t', '\n', '\r'}, or len
 * if all bytes are ASCII whitespace. Returns 0 when len == 0 or s == NULL.
 * Uses vpshufb 16-byte LUT indexed by low nibble (vpshufb zeroes lanes with
 * bit 7 set and ignores bits 6..4) + vpcmpeqb; non-zero entries match only
 * 0x20, 0x09, 0x0A, 0x0D and 0x00 cannot match any byte with low nibble != 0.
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_trim_left_avx2
.type kn_ascii_trim_left_avx2, @function
kn_ascii_trim_left_avx2:
    testq %rsi, %rsi
    jz    .Latrm_ret_zero
    testq %rdi, %rdi
    jz    .Latrm_ret_zero

    movq %rdi, %r8

    cmpq $32, %rsi
    jb   .Latrm_check16

    vbroadcasti128 .Lkn_ws_lut(%rip), %ymm1

.p2align 4
.Latrm_loop32:
    vmovdqu   (%rdi), %ymm0
    vpshufb   %ymm0, %ymm1, %ymm2
    vpcmpeqb  %ymm0, %ymm2, %ymm2
    vpmovmskb %ymm2, %eax
    cmpl      $-1, %eax
    jne       .Latrm_found_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Latrm_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Latrm_done

.Latrm_check16:
    cmpq $16, %rsi
    jb   .Latrm_tail

    vmovdqa   .Lkn_ws_lut(%rip), %xmm1
    vmovdqu   (%rdi), %xmm0
    vpshufb   %xmm0, %xmm1, %xmm2
    vpcmpeqb  %xmm0, %xmm2, %xmm2
    vpmovmskb %xmm2, %eax
    cmpl      $0xFFFF, %eax
    jne       .Latrm_found_xmm
    addq      $16, %rdi
    subq      $16, %rsi
    jz        .Latrm_done

.p2align 4
.Latrm_tail:
    movl $0x13, %ecx
.p2align 4
.Latrm_tail_loop:
    movzbl (%rdi), %eax
    cmpl   $0x20, %eax
    je     .Latrm_tail_next
    subl   $0x09, %eax
    cmpl   $0x04, %eax
    ja     .Latrm_done
    btl    %eax, %ecx
    jnc    .Latrm_done
.Latrm_tail_next:
    incq   %rdi
    decq   %rsi
    jnz    .Latrm_tail_loop

.Latrm_done:
    subq %r8, %rdi
    movq %rdi, %rax
    ret

.Latrm_found_vzero:
    vzeroupper
.Latrm_found_xmm:
    notl %eax
    bsfl %eax, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    ret

.Latrm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_trim_left_avx2, .-kn_ascii_trim_left_avx2

/*
 * size_t kn_ascii_trim_right_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Scans s[0..len-1] backward past trailing ASCII whitespace (' ', '\t', '\n',
 * '\r') and returns the trimmed length in [0, len]. Returns 0 when len == 0
 * or s == NULL. Reuses .Lkn_ws_lut via vpshufb + vpcmpeqb.
 * 32B/iter YMM backward scan with early exit, 16B XMM step, byte tail.
 * Zero stack usage.
 */
.p2align 4
.globl kn_ascii_trim_right_avx2
.type kn_ascii_trim_right_avx2, @function
kn_ascii_trim_right_avx2:
    testq %rsi, %rsi
    jz    .Latrr_ret_zero
    testq %rdi, %rdi
    jz    .Latrr_ret_zero

    cmpq $32, %rsi
    jb   .Latrr_check16

    vbroadcasti128 .Lkn_ws_lut(%rip), %ymm1

.p2align 4
.Latrr_loop32:
    vmovdqu   -32(%rdi, %rsi), %ymm0
    vpshufb   %ymm0, %ymm1, %ymm2
    vpcmpeqb  %ymm0, %ymm2, %ymm2
    vpmovmskb %ymm2, %eax
    cmpl      $-1, %eax
    jne       .Latrr_found_vzero
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Latrr_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Latrr_ret_zero

.Latrr_check16:
    cmpq $16, %rsi
    jb   .Latrr_tail

    vmovdqa   .Lkn_ws_lut(%rip), %xmm1
    vmovdqu   -16(%rdi, %rsi), %xmm0
    vpshufb   %xmm0, %xmm1, %xmm2
    vpcmpeqb  %xmm0, %xmm2, %xmm2
    vpmovmskb %xmm2, %eax
    cmpl      $0xFFFF, %eax
    jne       .Latrr_found_xmm
    subq      $16, %rsi
    jz        .Latrr_ret_zero

.Latrr_tail:
    movl $0x13, %ecx
.p2align 4
.Latrr_tail_loop:
    movzbl -1(%rdi, %rsi), %eax
    cmpl   $0x20, %eax
    je     .Latrr_tail_next
    subl   $0x09, %eax
    cmpl   $0x04, %eax
    ja     .Latrr_done
    btl    %eax, %ecx
    jnc    .Latrr_done
.Latrr_tail_next:
    decq   %rsi
    jnz    .Latrr_tail_loop

.Latrr_done:
    movq %rsi, %rax
    ret

.Latrr_found_vzero:
    vzeroupper
    notl %eax
    bsrl %eax, %eax
    leaq -31(%rsi, %rax), %rax
    ret

.Latrr_found_xmm:
    xorl $0xFFFF, %eax
    bsrl %eax, %eax
    leaq -15(%rsi, %rax), %rax
    ret

.Latrr_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_trim_right_avx2, .-kn_ascii_trim_right_avx2

/*
 * int kn_u16_minmax_avx2(
 *     const uint16_t *data,    %rdi
 *     size_t count,            %rsi
 *     uint16_t *out_min,       %rdx
 *     uint16_t *out_max)       %rcx
 *
 * Single-pass unsigned 16-bit min/max across count elements.
 * 16x uint16_t/iter AVX2 vpminuw + vpmaxuw loop, 8x XMM step, horizontal
 * reduction, scalar tail. Zero stack usage.
 * Returns 1 if count > 0 and data != NULL, else 0 leaving outputs untouched.
 * Handles NULL out_min/out_max and out_min == out_max (max written last).
 */
.p2align 4
.globl kn_u16_minmax_avx2
.type kn_u16_minmax_avx2, @function
kn_u16_minmax_avx2:
    testq %rsi, %rsi
    jz    .Lu16mm_ret_zero
    testq %rdi, %rdi
    jz    .Lu16mm_ret_zero

    cmpq $16, %rsi
    jb   .Lu16mm_check8

    vmovdqu (%rdi), %ymm0
    vmovdqa %ymm0, %ymm1
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jb      .Lu16mm_fold_ymm

.p2align 4
.Lu16mm_loop16:
    vmovdqu (%rdi), %ymm2
    vpminuw %ymm2, %ymm0, %ymm0
    vpmaxuw %ymm2, %ymm1, %ymm1
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jae     .Lu16mm_loop16

.Lu16mm_fold_ymm:
    vextracti128 $1, %ymm0, %xmm2
    vpminuw      %xmm2, %xmm0, %xmm0
    vextracti128 $1, %ymm1, %xmm3
    vpmaxuw      %xmm3, %xmm1, %xmm1
    vzeroupper

    cmpq $8, %rsi
    jb   .Lu16mm_reduce_xmm
    vmovdqu (%rdi), %xmm2
    vpminuw %xmm2, %xmm0, %xmm0
    vpmaxuw %xmm2, %xmm1, %xmm1
    addq    $16, %rdi
    subq    $8, %rsi
    jmp     .Lu16mm_reduce_xmm

.Lu16mm_check8:
    cmpq $8, %rsi
    jb   .Lu16mm_small
    vmovdqu (%rdi), %xmm0
    vmovdqa %xmm0, %xmm1
    addq    $16, %rdi
    subq    $8, %rsi

.Lu16mm_reduce_xmm:
    vpshufd  $0xEE, %xmm0, %xmm2
    vpminuw  %xmm2, %xmm0, %xmm0
    vpshufd  $0x55, %xmm0, %xmm2
    vpminuw  %xmm2, %xmm0, %xmm0
    vpshuflw $0x01, %xmm0, %xmm2
    vpminuw  %xmm2, %xmm0, %xmm0
    vmovd    %xmm0, %r8d
    movzwl   %r8w, %r8d

    vpshufd  $0xEE, %xmm1, %xmm3
    vpmaxuw  %xmm3, %xmm1, %xmm1
    vpshufd  $0x55, %xmm1, %xmm3
    vpmaxuw  %xmm3, %xmm1, %xmm1
    vpshuflw $0x01, %xmm1, %xmm3
    vpmaxuw  %xmm3, %xmm1, %xmm1
    vmovd    %xmm1, %r9d
    movzwl   %r9w, %r9d

    testq %rsi, %rsi
    jz    .Lu16mm_store
    jmp   .Lu16mm_tail

.Lu16mm_small:
    movzwl (%rdi), %r8d
    movl   %r8d, %r9d
    addq   $2, %rdi
    decq   %rsi
    jz     .Lu16mm_store

.p2align 4
.Lu16mm_tail:
    movzwl (%rdi), %eax
    cmpl   %r8d, %eax
    cmovbl %eax, %r8d
    cmpl   %r9d, %eax
    cmoval %eax, %r9d
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16mm_tail

.Lu16mm_store:
    testq %rdx, %rdx
    jz    .Lu16mm_store_max
    movw  %r8w, (%rdx)
.Lu16mm_store_max:
    testq %rcx, %rcx
    jz    .Lu16mm_ret_one
    movw  %r9w, (%rcx)
.Lu16mm_ret_one:
    movl  $1, %eax
    ret

.Lu16mm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_u16_minmax_avx2, .-kn_u16_minmax_avx2

/*
 * int kn_i16_minmax_avx2(
 *     const int16_t *data,     %rdi
 *     size_t count,            %rsi
 *     int16_t *out_min,        %rdx
 *     int16_t *out_max)        %rcx
 *
 * Single-pass signed 16-bit min/max across count elements.
 * 16x int16_t/iter AVX2 vpminsw + vpmaxsw loop, 8x XMM step, horizontal
 * reduction, scalar tail. Zero stack usage.
 * Returns 1 if count > 0 and data != NULL, else 0 leaving outputs untouched.
 * Handles NULL out_min/out_max and out_min == out_max (max written last).
 */
.p2align 4
.globl kn_i16_minmax_avx2
.type kn_i16_minmax_avx2, @function
kn_i16_minmax_avx2:
    testq %rsi, %rsi
    jz    .Li16mm_ret_zero
    testq %rdi, %rdi
    jz    .Li16mm_ret_zero

    cmpq $16, %rsi
    jb   .Li16mm_check8

    vmovdqu (%rdi), %ymm0
    vmovdqa %ymm0, %ymm1
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jb      .Li16mm_fold_ymm

.p2align 4
.Li16mm_loop16:
    vmovdqu (%rdi), %ymm2
    vpminsw %ymm2, %ymm0, %ymm0
    vpmaxsw %ymm2, %ymm1, %ymm1
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jae     .Li16mm_loop16

.Li16mm_fold_ymm:
    vextracti128 $1, %ymm0, %xmm2
    vpminsw      %xmm2, %xmm0, %xmm0
    vextracti128 $1, %ymm1, %xmm3
    vpmaxsw      %xmm3, %xmm1, %xmm1
    vzeroupper

    cmpq $8, %rsi
    jb   .Li16mm_reduce_xmm
    vmovdqu (%rdi), %xmm2
    vpminsw %xmm2, %xmm0, %xmm0
    vpmaxsw %xmm2, %xmm1, %xmm1
    addq    $16, %rdi
    subq    $8, %rsi
    jmp     .Li16mm_reduce_xmm

.Li16mm_check8:
    cmpq $8, %rsi
    jb   .Li16mm_small
    vmovdqu (%rdi), %xmm0
    vmovdqa %xmm0, %xmm1
    addq    $16, %rdi
    subq    $8, %rsi

.Li16mm_reduce_xmm:
    vpshufd  $0xEE, %xmm0, %xmm2
    vpminsw  %xmm2, %xmm0, %xmm0
    vpshufd  $0x55, %xmm0, %xmm2
    vpminsw  %xmm2, %xmm0, %xmm0
    vpshuflw $0x01, %xmm0, %xmm2
    vpminsw  %xmm2, %xmm0, %xmm0
    vmovd    %xmm0, %r8d
    movswl   %r8w, %r8d

    vpshufd  $0xEE, %xmm1, %xmm3
    vpmaxsw  %xmm3, %xmm1, %xmm1
    vpshufd  $0x55, %xmm1, %xmm3
    vpmaxsw  %xmm3, %xmm1, %xmm1
    vpshuflw $0x01, %xmm1, %xmm3
    vpmaxsw  %xmm3, %xmm1, %xmm1
    vmovd    %xmm1, %r9d
    movswl   %r9w, %r9d

    testq %rsi, %rsi
    jz    .Li16mm_store
    jmp   .Li16mm_tail

.Li16mm_small:
    movswl (%rdi), %r8d
    movl   %r8d, %r9d
    addq   $2, %rdi
    decq   %rsi
    jz     .Li16mm_store

.p2align 4
.Li16mm_tail:
    movswl (%rdi), %eax
    cmpl   %r8d, %eax
    cmovll %eax, %r8d
    cmpl   %r9d, %eax
    cmovgl %eax, %r9d
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16mm_tail

.Li16mm_store:
    testq %rdx, %rdx
    jz    .Li16mm_store_max
    movw  %r8w, (%rdx)
.Li16mm_store_max:
    testq %rcx, %rcx
    jz    .Li16mm_ret_one
    movw  %r9w, (%rcx)
.Li16mm_ret_one:
    movl  $1, %eax
    ret

.Li16mm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_i16_minmax_avx2, .-kn_i16_minmax_avx2

/*
 * uint16_t kn_i16_abs_max_avx2(
 *     const int16_t *data,     %rdi
 *     size_t count)            %rsi
 *
 * Computes max absolute value [0, 32768] across count signed 16-bit elements
 * as uint16_t. vpabsw maps INT16_MIN (-32768) to 0x8000 (32768 unsigned),
 * and vpmaxuw compares unsigned 16-bit lanes without signed overflow.
 * 16x int16_t/iter AVX2 loop, 8x XMM step, horizontal reduction, scalar tail.
 * Returns 0 when count == 0 or data == NULL. Zero stack usage.
 */
.p2align 4
.globl kn_i16_abs_max_avx2
.type kn_i16_abs_max_avx2, @function
kn_i16_abs_max_avx2:
    testq %rsi, %rsi
    jz    .Li16am_ret_zero
    testq %rdi, %rdi
    jz    .Li16am_ret_zero

    cmpq $16, %rsi
    jb   .Li16am_check8

    vmovdqu (%rdi), %ymm0
    vpabsw  %ymm0, %ymm0
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jb      .Li16am_fold_ymm

.p2align 4
.Li16am_loop16:
    vmovdqu (%rdi), %ymm1
    vpabsw  %ymm1, %ymm1
    vpmaxuw %ymm1, %ymm0, %ymm0
    addq    $32, %rdi
    subq    $16, %rsi
    cmpq    $16, %rsi
    jae     .Li16am_loop16

.Li16am_fold_ymm:
    vextracti128 $1, %ymm0, %xmm1
    vpmaxuw      %xmm1, %xmm0, %xmm0
    vzeroupper

    cmpq $8, %rsi
    jb   .Li16am_reduce_xmm
    vmovdqu (%rdi), %xmm1
    vpabsw  %xmm1, %xmm1
    vpmaxuw %xmm1, %xmm0, %xmm0
    addq    $16, %rdi
    subq    $8, %rsi
    jmp     .Li16am_reduce_xmm

.Li16am_check8:
    cmpq $8, %rsi
    jb   .Li16am_small
    vmovdqu (%rdi), %xmm0
    vpabsw  %xmm0, %xmm0
    addq    $16, %rdi
    subq    $8, %rsi

.Li16am_reduce_xmm:
    vpshufd  $0xEE, %xmm0, %xmm1
    vpmaxuw  %xmm1, %xmm0, %xmm0
    vpshufd  $0x55, %xmm0, %xmm1
    vpmaxuw  %xmm1, %xmm0, %xmm0
    vpshuflw $0x01, %xmm0, %xmm1
    vpmaxuw  %xmm1, %xmm0, %xmm0
    vmovd    %xmm0, %eax
    movzwl   %ax, %eax
    testq    %rsi, %rsi
    jz       .Li16am_ret
    jmp      .Li16am_tail

.Li16am_small:
    xorl %eax, %eax

.p2align 4
.Li16am_tail:
    movswl (%rdi), %ecx
    movl   %ecx, %edx
    negl   %edx
    testl  %ecx, %ecx
    cmovsl %edx, %ecx
    cmpl   %eax, %ecx
    cmoval %ecx, %eax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16am_tail

.Li16am_ret:
    ret

.Li16am_ret_zero:
    xorl %eax, %eax
    ret
.size kn_i16_abs_max_avx2, .-kn_i16_abs_max_avx2

/*
 * int kn_ascii_all_upper_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * uppercase letter ('A'..'Z', 0x41..0x5A), else 0.
 * Biased unsigned range check via vpsubb + vpcmpgtb:
 *   (int8_t)(c - 0xC1) > (int8_t)0x99 (-103)
 * identifies bytes outside ['A'..'Z'].
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_upper_avx2
.type kn_ascii_all_upper_avx2, @function
kn_ascii_all_upper_avx2:
    testq %rsi, %rsi
    jz    .Laupp_ret_zero
    testq %rdi, %rdi
    jz    .Laupp_ret_zero

    cmpq $32, %rsi
    jb   .Laupp_check16

    vpbroadcastb .Lkn_upper_bias(%rip), %ymm1
    vpbroadcastb .Lkn_alpha_lim(%rip), %ymm2

.p2align 4
.Laupp_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm0
    vpcmpgtb  %ymm2, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Laupp_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Laupp_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Laupp_ret_one

.Laupp_check16:
    cmpq $16, %rsi
    jb   .Laupp_tail

    vpbroadcastb .Lkn_upper_bias(%rip), %xmm1
    vpbroadcastb .Lkn_alpha_lim(%rip), %xmm2
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm0
    vpcmpgtb     %xmm2, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Laupp_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Laupp_ret_one

.p2align 4
.Laupp_tail:
    movzbl (%rdi), %eax
    subl   $0x41, %eax
    cmpl   $25, %eax
    ja     .Laupp_ret_zero
    incq   %rdi
    decq   %rsi
    jnz    .Laupp_tail

.Laupp_ret_one:
    movl $1, %eax
    ret

.Laupp_ret_zero_vzero:
    vzeroupper
.Laupp_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_upper_avx2, .-kn_ascii_all_upper_avx2

/*
 * int kn_ascii_all_lower_avx2(
 *     const char *s,           %rdi
 *     size_t len)              %rsi
 *
 * Returns 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * lowercase letter ('a'..'z', 0x61..0x7A), else 0.
 * Biased unsigned range check via vpsubb + vpcmpgtb:
 *   (int8_t)(c - 0xE1) > (int8_t)0x99 (-103)
 * identifies bytes outside ['a'..'z'].
 * 32B/iter AVX2 loop with early exit, 16B XMM step, byte tail. Zero stack.
 */
.p2align 4
.globl kn_ascii_all_lower_avx2
.type kn_ascii_all_lower_avx2, @function
kn_ascii_all_lower_avx2:
    testq %rsi, %rsi
    jz    .Lalow_ret_zero
    testq %rdi, %rdi
    jz    .Lalow_ret_zero

    cmpq $32, %rsi
    jb   .Lalow_check16

    vpbroadcastb .Lkn_hex_bias(%rip), %ymm1
    vpbroadcastb .Lkn_alpha_lim(%rip), %ymm2

.p2align 4
.Lalow_loop32:
    vmovdqu   (%rdi), %ymm0
    vpsubb    %ymm1, %ymm0, %ymm0
    vpcmpgtb  %ymm2, %ymm0, %ymm0
    vpmovmskb %ymm0, %eax
    testl     %eax, %eax
    jnz       .Lalow_ret_zero_vzero
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lalow_loop32

    vzeroupper
    testq %rsi, %rsi
    jz    .Lalow_ret_one

.Lalow_check16:
    cmpq $16, %rsi
    jb   .Lalow_tail

    vpbroadcastb .Lkn_hex_bias(%rip), %xmm1
    vpbroadcastb .Lkn_alpha_lim(%rip), %xmm2
    vmovdqu      (%rdi), %xmm0
    vpsubb       %xmm1, %xmm0, %xmm0
    vpcmpgtb     %xmm2, %xmm0, %xmm0
    vpmovmskb    %xmm0, %eax
    testl        %eax, %eax
    jnz          .Lalow_ret_zero
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Lalow_ret_one

.p2align 4
.Lalow_tail:
    movzbl (%rdi), %eax
    subl   $0x61, %eax
    cmpl   $25, %eax
    ja     .Lalow_ret_zero
    incq   %rdi
    decq   %rsi
    jnz    .Lalow_tail

.Lalow_ret_one:
    movl $1, %eax
    ret

.Lalow_ret_zero_vzero:
    vzeroupper
.Lalow_ret_zero:
    xorl %eax, %eax
    ret
.size kn_ascii_all_lower_avx2, .-kn_ascii_all_lower_avx2

/*
 * int kn_i32_minmax_avx2(
 *     const int32_t *data,     %rdi
 *     size_t count,            %rsi
 *     int32_t *out_min,        %rdx
 *     int32_t *out_max)        %rcx
 *
 * Single-pass signed 32-bit min/max across count elements.
 * 8x int32_t/iter AVX2 vpminsd + vpmaxsd loop, 4x XMM step, horizontal
 * reduction, scalar tail. Zero stack usage.
 * Returns 1 if count > 0 and data != NULL, else 0 leaving outputs untouched.
 * Handles NULL out_min/out_max and out_min == out_max.
 */
.p2align 4
.globl kn_i32_minmax_avx2
.type kn_i32_minmax_avx2, @function
kn_i32_minmax_avx2:
    testq %rsi, %rsi
    jz    .Li32mm_ret_zero
    testq %rdi, %rdi
    jz    .Li32mm_ret_zero

    cmpq $8, %rsi
    jb   .Li32mm_check4

    vmovdqu (%rdi), %ymm0
    vmovdqa %ymm0, %ymm1
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jb      .Li32mm_fold_ymm

.p2align 4
.Li32mm_loop8:
    vmovdqu (%rdi), %ymm2
    vpminsd %ymm2, %ymm0, %ymm0
    vpmaxsd %ymm2, %ymm1, %ymm1
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jae     .Li32mm_loop8

.Li32mm_fold_ymm:
    vextracti128 $1, %ymm0, %xmm2
    vpminsd      %xmm2, %xmm0, %xmm0
    vextracti128 $1, %ymm1, %xmm3
    vpmaxsd      %xmm3, %xmm1, %xmm1
    vzeroupper

    cmpq $4, %rsi
    jb   .Li32mm_reduce_xmm
    vmovdqu (%rdi), %xmm2
    vpminsd %xmm2, %xmm0, %xmm0
    vpmaxsd %xmm2, %xmm1, %xmm1
    addq    $16, %rdi
    subq    $4, %rsi
    jmp     .Li32mm_reduce_xmm

.Li32mm_check4:
    cmpq $4, %rsi
    jb   .Li32mm_small
    vmovdqu (%rdi), %xmm0
    vmovdqa %xmm0, %xmm1
    addq    $16, %rdi
    subq    $4, %rsi

.Li32mm_reduce_xmm:
    vpshufd $0xEE, %xmm0, %xmm2
    vpminsd %xmm2, %xmm0, %xmm0
    vpshufd $0x55, %xmm0, %xmm2
    vpminsd %xmm2, %xmm0, %xmm0
    vmovd   %xmm0, %r8d

    vpshufd $0xEE, %xmm1, %xmm3
    vpmaxsd %xmm3, %xmm1, %xmm1
    vpshufd $0x55, %xmm1, %xmm3
    vpmaxsd %xmm3, %xmm1, %xmm1
    vmovd   %xmm1, %r9d

    testq %rsi, %rsi
    jz    .Li32mm_store
    jmp   .Li32mm_tail

.Li32mm_small:
    movl (%rdi), %r8d
    movl %r8d, %r9d
    addq $4, %rdi
    decq %rsi
    jz   .Li32mm_store

.p2align 4
.Li32mm_tail:
    movl   (%rdi), %eax
    cmpl   %r8d, %eax
    cmovll %eax, %r8d
    cmpl   %r9d, %eax
    cmovgl %eax, %r9d
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32mm_tail

.Li32mm_store:
    testq %rdx, %rdx
    jz    .Li32mm_store_max
    movl  %r8d, (%rdx)
.Li32mm_store_max:
    testq %rcx, %rcx
    jz    .Li32mm_ret_one
    movl  %r9d, (%rcx)
.Li32mm_ret_one:
    movl  $1, %eax
    ret

.Li32mm_ret_zero:
    xorl %eax, %eax
    ret
.size kn_i32_minmax_avx2, .-kn_i32_minmax_avx2

/*
 * uint32_t kn_i32_abs_max_avx2(
 *     const int32_t *data,     %rdi
 *     size_t count)            %rsi
 *
 * Computes max absolute value [0, 2147483648u] across count signed 32-bit
 * elements as uint32_t. vpabsd maps INT32_MIN (-2147483648) to 0x80000000
 * (2147483648u unsigned), and vpmaxud compares unsigned 32-bit lanes without
 * signed overflow.
 * 8x int32_t/iter AVX2 loop, 4x XMM step, horizontal reduction, scalar tail.
 * Returns 0 when count == 0 or data == NULL. Zero stack usage.
 */
.p2align 4
.globl kn_i32_abs_max_avx2
.type kn_i32_abs_max_avx2, @function
kn_i32_abs_max_avx2:
    testq %rsi, %rsi
    jz    .Li32am_ret_zero
    testq %rdi, %rdi
    jz    .Li32am_ret_zero

    cmpq $8, %rsi
    jb   .Li32am_check4

    vmovdqu (%rdi), %ymm0
    vpabsd  %ymm0, %ymm0
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jb      .Li32am_fold_ymm

.p2align 4
.Li32am_loop8:
    vmovdqu (%rdi), %ymm1
    vpabsd  %ymm1, %ymm1
    vpmaxud %ymm1, %ymm0, %ymm0
    addq    $32, %rdi
    subq    $8, %rsi
    cmpq    $8, %rsi
    jae     .Li32am_loop8

.Li32am_fold_ymm:
    vextracti128 $1, %ymm0, %xmm1
    vpmaxud      %xmm1, %xmm0, %xmm0
    vzeroupper

    cmpq $4, %rsi
    jb   .Li32am_reduce_xmm
    vmovdqu (%rdi), %xmm1
    vpabsd  %xmm1, %xmm1
    vpmaxud %xmm1, %xmm0, %xmm0
    addq    $16, %rdi
    subq    $4, %rsi
    jmp     .Li32am_reduce_xmm

.Li32am_check4:
    cmpq $4, %rsi
    jb   .Li32am_small
    vmovdqu (%rdi), %xmm0
    vpabsd  %xmm0, %xmm0
    addq    $16, %rdi
    subq    $4, %rsi

.Li32am_reduce_xmm:
    vpshufd $0xEE, %xmm0, %xmm1
    vpmaxud %xmm1, %xmm0, %xmm0
    vpshufd $0x55, %xmm0, %xmm1
    vpmaxud %xmm1, %xmm0, %xmm0
    vmovd   %xmm0, %eax
    testq   %rsi, %rsi
    jz      .Li32am_ret
    jmp     .Li32am_tail

.Li32am_small:
    xorl %eax, %eax

.p2align 4
.Li32am_tail:
    movl   (%rdi), %ecx
    movl   %ecx, %edx
    negl   %edx
    testl  %ecx, %ecx
    cmovsl %edx, %ecx
    cmpl   %eax, %ecx
    cmoval %ecx, %eax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32am_tail

.Li32am_ret:
    ret

.Li32am_ret_zero:
    xorl %eax, %eax
    ret
.size kn_i32_abs_max_avx2, .-kn_i32_abs_max_avx2

/*
 * uint32_t kn_u16_sum_u32_avx2(
 *     const uint16_t *data,    %rdi
 *     size_t count)            %rsi
 *
 * Wrapping 32-bit unsigned sum over count uint16_t elements.
 * Uses signed bias (u ^ 0x8000 = u - 32768 in [-32768, 32767]) so vpmaddwd
 * with all-1s int16_t widens and pairwise-sums into exact int32_t without
 * overflow, then adds (vec_count << 15) mod 2^32 after reduction.
 * 32x uint16_t/iter unrolled AVX2 loop, 16x YMM step, 8x XMM step,
 * scalar tail. Zero stack usage, zero rodata.
 * Returns 0 when count == 0 or data == NULL.
 */
.p2align 4
.globl kn_u16_sum_u32_avx2
.type kn_u16_sum_u32_avx2, @function
kn_u16_sum_u32_avx2:
    xorl  %eax, %eax
    testq %rsi, %rsi
    jz    .Lu16s_ret
    testq %rdi, %rdi
    jz    .Lu16s_ret

    cmpq $8, %rsi
    jb   .Lu16s_tail

    movq     %rsi, %rcx
    vpcmpeqw %ymm5, %ymm5, %ymm5
    vpsrlw   $15, %ymm5, %ymm5
    vpsllw   $15, %ymm5, %ymm4

    cmpq $16, %rsi
    jb   .Lu16s_only8

    vpxor %ymm0, %ymm0, %ymm0
    vpxor %ymm1, %ymm1, %ymm1

    cmpq $32, %rsi
    jb   .Lu16s_check16

.p2align 4
.Lu16s_loop32:
    vpxor    0(%rdi), %ymm4, %ymm2
    vpxor   32(%rdi), %ymm4, %ymm3
    vpmaddwd %ymm5, %ymm2, %ymm2
    vpmaddwd %ymm5, %ymm3, %ymm3
    vpaddd   %ymm2, %ymm0, %ymm0
    vpaddd   %ymm3, %ymm1, %ymm1
    addq     $64, %rdi
    subq     $32, %rsi
    cmpq     $32, %rsi
    jae      .Lu16s_loop32

    vpaddd %ymm1, %ymm0, %ymm0

.Lu16s_check16:
    cmpq $16, %rsi
    jb   .Lu16s_check8_ymm
    vpxor    (%rdi), %ymm4, %ymm2
    vpmaddwd %ymm5, %ymm2, %ymm2
    vpaddd   %ymm2, %ymm0, %ymm0
    addq     $32, %rdi
    subq     $16, %rsi

.Lu16s_check8_ymm:
    cmpq $8, %rsi
    jb   .Lu16s_fold_ymm
    vpxor        (%rdi), %xmm4, %xmm2
    vpmaddwd     %xmm5, %xmm2, %xmm2
    vextracti128 $1, %ymm0, %xmm1
    vpaddd       %xmm1, %xmm0, %xmm0
    vpaddd       %xmm2, %xmm0, %xmm0
    addq         $16, %rdi
    subq         $8, %rsi
    jmp          .Lu16s_vzero

.Lu16s_only8:
    vpxor    (%rdi), %xmm4, %xmm0
    vpmaddwd %xmm5, %xmm0, %xmm0
    addq     $16, %rdi
    subq     $8, %rsi
    jmp      .Lu16s_vzero

.Lu16s_fold_ymm:
    vextracti128 $1, %ymm0, %xmm1
    vpaddd       %xmm1, %xmm0, %xmm0

.Lu16s_vzero:
    vzeroupper
    vpshufd $0xEE, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vpshufd $0x55, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vmovd   %xmm0, %eax

    subl %esi, %ecx
    shll $15, %ecx
    addl %ecx, %eax

    testq %rsi, %rsi
    jz    .Lu16s_ret

.p2align 4
.Lu16s_tail:
    movzwl (%rdi), %ecx
    addl   %ecx, %eax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16s_tail

.Lu16s_ret:
    ret
.size kn_u16_sum_u32_avx2, .-kn_u16_sum_u32_avx2

/*
 * size_t kn_u16_eq_count_avx2(
 *     const uint16_t *data,    %rdi
 *     size_t count,            %rsi
 *     uint16_t needle)         %edx
 *
 * Counts exact occurrences of needle in data[0..count-1].
 * 16x uint16_t/iter AVX2 vpcmpeqw + vpmovmskb + popcntl (2 bits per matching
 * lane, shifted right by 1 once after vector loops), 8x XMM step, scalar tail.
 * Zero stack usage. Returns 0 when count == 0 or data == NULL.
 */
.p2align 4
.globl kn_u16_eq_count_avx2
.type kn_u16_eq_count_avx2, @function
kn_u16_eq_count_avx2:
    xorl  %eax, %eax
    testq %rsi, %rsi
    jz    .Lu16eq_ret
    testq %rdi, %rdi
    jz    .Lu16eq_ret

    movzwl %dx, %edx
    cmpq   $16, %rsi
    jb     .Lu16eq_check8

    vmovd        %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

.p2align 4
.Lu16eq_loop16:
    vpcmpeqw  (%rdi), %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16eq_loop16

    cmpq $8, %rsi
    jb   .Lu16eq_vzero

    vpcmpeqw  (%rdi), %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16eq_vzero:
    vzeroupper
    shrq  $1, %rax
    testq %rsi, %rsi
    jz    .Lu16eq_ret
    jmp   .Lu16eq_tail

.Lu16eq_check8:
    cmpq $8, %rsi
    jb   .Lu16eq_tail

    vmovd        %edx, %xmm0
    vpbroadcastw %xmm0, %xmm0
    vpcmpeqw     (%rdi), %xmm0, %xmm1
    vpmovmskb    %xmm1, %ecx
    popcntl      %ecx, %ecx
    shrl         $1, %ecx
    movq         %rcx, %rax
    addq         $16, %rdi
    subq         $8, %rsi
    jz           .Lu16eq_ret

.p2align 4
.Lu16eq_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    sete   %r8b
    movzbl %r8b, %r8d
    addq   %r8, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16eq_tail

.Lu16eq_ret:
    ret
.size kn_u16_eq_count_avx2, .-kn_u16_eq_count_avx2

/*
 * int32_t kn_i16_sum_i32_avx2(
 *     const int16_t *data,     %rdi
 *     size_t count)            %rsi
 *
 * Wrapping 32-bit signed sum over count int16_t elements (exact when
 * |sum| <= INT32_MAX). Uses vpmaddwd with all-1s int16_t and vpaddd in YMM.
 * 32x int16_t/iter unrolled AVX2 loop, 16x YMM step, 8x XMM step, scalar tail.
 * Zero stack usage, zero rodata. Returns 0 when count == 0 or data == NULL.
 */
.p2align 4
.globl kn_i16_sum_i32_avx2
.type kn_i16_sum_i32_avx2, @function
kn_i16_sum_i32_avx2:
    xorl  %eax, %eax
    testq %rsi, %rsi
    jz    .Li16s_ret
    testq %rdi, %rdi
    jz    .Li16s_ret

    cmpq $8, %rsi
    jb   .Li16s_tail

    vpcmpeqw %ymm5, %ymm5, %ymm5
    vpsrlw   $15, %ymm5, %ymm5

    cmpq $16, %rsi
    jb   .Li16s_only8

    vpxor %ymm0, %ymm0, %ymm0

    cmpq $32, %rsi
    jb   .Li16s_check16

    vpxor %ymm1, %ymm1, %ymm1

.p2align 4
.Li16s_loop32:
    vpmaddwd  0(%rdi), %ymm5, %ymm2
    vpmaddwd 32(%rdi), %ymm5, %ymm3
    vpaddd   %ymm2, %ymm0, %ymm0
    vpaddd   %ymm3, %ymm1, %ymm1
    addq     $64, %rdi
    subq     $32, %rsi
    cmpq     $32, %rsi
    jae      .Li16s_loop32

    vpaddd %ymm1, %ymm0, %ymm0

.Li16s_check16:
    cmpq $16, %rsi
    jb   .Li16s_check8_ymm
    vpmaddwd (%rdi), %ymm5, %ymm2
    vpaddd   %ymm2, %ymm0, %ymm0
    addq     $32, %rdi
    subq     $16, %rsi

.Li16s_check8_ymm:
    cmpq $8, %rsi
    jb   .Li16s_fold_ymm
    vpmaddwd     (%rdi), %xmm5, %xmm2
    vextracti128 $1, %ymm0, %xmm1
    vpaddd       %xmm1, %xmm0, %xmm0
    vpaddd       %xmm2, %xmm0, %xmm0
    addq         $16, %rdi
    subq         $8, %rsi
    jmp          .Li16s_vzero

.Li16s_only8:
    vpmaddwd (%rdi), %xmm5, %xmm0
    addq     $16, %rdi
    subq     $8, %rsi
    jmp      .Li16s_vzero

.Li16s_fold_ymm:
    vextracti128 $1, %ymm0, %xmm1
    vpaddd       %xmm1, %xmm0, %xmm0

.Li16s_vzero:
    vzeroupper
    vpshufd $0xEE, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vpshufd $0x55, %xmm0, %xmm1
    vpaddd  %xmm1, %xmm0, %xmm0
    vmovd   %xmm0, %eax

    testq %rsi, %rsi
    jz    .Li16s_ret

.p2align 4
.Li16s_tail:
    movswl (%rdi), %ecx
    addl   %ecx, %eax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16s_tail

.Li16s_ret:
    ret
.size kn_i16_sum_i32_avx2, .-kn_i16_sum_i32_avx2

/*
 * size_t kn_byte_find_gt_avx2(
 *     const void *buf,         %rdi
 *     size_t n,                %rsi
 *     uint8_t threshold)       %edx
 *
 * Returns index of the first uint8_t strictly greater than threshold in
 * buf[0..n-1], or n if none is found (including n == 0 or buf == NULL).
 * Unsigned compare via XOR 0x80 + vpcmpgtb + vpmovmskb + bsfl.
 * 32B/iter YMM loop, 16B XMM step, scalar tail. Zero stack usage, zero rodata.
 */
.p2align 4
.globl kn_byte_find_gt_avx2
.type kn_byte_find_gt_avx2, @function
kn_byte_find_gt_avx2:
    movq   %rsi, %rax
    testq  %rsi, %rsi
    jz     .Lbfg_ret_n
    testq  %rdi, %rdi
    jz     .Lbfg_ret_n

    movzbl %dl, %edx
    cmpl   $255, %edx
    je     .Lbfg_ret_n

    movq   %rdi, %r8
    cmpq   $32, %rsi
    jb     .Lbfg_check16

    movl         $0x80808080, %ecx
    vmovd        %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    movl         %edx, %ecx
    xorl         $0x80, %ecx
    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %ymm1

.p2align 4
.Lbfg_loop32:
    vpxor     (%rdi), %ymm2, %ymm0
    vpcmpgtb  %ymm1, %ymm0, %ymm0
    vpmovmskb %ymm0, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfg_hit_ymm
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbfg_loop32

    cmpq $16, %rsi
    jb   .Lbfg_vzero

    vpxor     (%rdi), %xmm2, %xmm0
    vpcmpgtb  %xmm1, %xmm0, %xmm0
    vpmovmskb %xmm0, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfg_hit_ymm
    addq      $16, %rdi
    subq      $16, %rsi

.Lbfg_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbfg_ret_n
    jmp   .Lbfg_tail

.Lbfg_hit_ymm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    vzeroupper
    ret

.Lbfg_check16:
    cmpq $16, %rsi
    jb   .Lbfg_tail

    movl         $0x80808080, %ecx
    vmovd        %ecx, %xmm2
    vpbroadcastd %xmm2, %xmm2
    movl         %edx, %ecx
    xorl         $0x80, %ecx
    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %xmm1
    vpxor        (%rdi), %xmm2, %xmm0
    vpcmpgtb     %xmm1, %xmm0, %xmm0
    vpmovmskb    %xmm0, %ecx
    testl        %ecx, %ecx
    jnz          .Lbfg_hit_xmm
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Lbfg_ret_n

.p2align 4
.Lbfg_tail:
    movzbl (%rdi), %ecx
    cmpl   %edx, %ecx
    ja     .Lbfg_hit_tail
    incq   %rdi
    decq   %rsi
    jnz    .Lbfg_tail

.Lbfg_ret_n:
    ret

.Lbfg_hit_xmm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    ret

.Lbfg_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    ret
.size kn_byte_find_gt_avx2, .-kn_byte_find_gt_avx2

/*
 * size_t kn_byte_find_lt_avx2(
 *     const void *buf,         %rdi
 *     size_t n,                %rsi
 *     uint8_t threshold)       %edx
 *
 * Returns index of the first uint8_t strictly less than threshold in
 * buf[0..n-1], or n if none is found (including n == 0, buf == NULL, or
 * threshold == 0).
 * Unsigned compare via XOR 0x80 + vpcmpgtb + vpmovmskb + bsfl.
 * 32B/iter YMM loop, 16B XMM step, scalar tail. Zero stack usage, zero rodata.
 */
.p2align 4
.globl kn_byte_find_lt_avx2
.type kn_byte_find_lt_avx2, @function
kn_byte_find_lt_avx2:
    movq   %rsi, %rax
    testq  %rsi, %rsi
    jz     .Lbfl_ret_n
    testq  %rdi, %rdi
    jz     .Lbfl_ret_n

    movzbl %dl, %edx
    testl  %edx, %edx
    jz     .Lbfl_ret_n

    movq   %rdi, %r8
    cmpq   $32, %rsi
    jb     .Lbfl_check16

    movl         $0x80808080, %ecx
    vmovd        %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    movl         %edx, %ecx
    xorl         $0x80, %ecx
    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %ymm1

.p2align 4
.Lbfl_loop32:
    vpxor     (%rdi), %ymm2, %ymm0
    vpcmpgtb  %ymm0, %ymm1, %ymm0
    vpmovmskb %ymm0, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfl_hit_ymm
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbfl_loop32

    cmpq $16, %rsi
    jb   .Lbfl_vzero

    vpxor     (%rdi), %xmm2, %xmm0
    vpcmpgtb  %xmm0, %xmm1, %xmm0
    vpmovmskb %xmm0, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfl_hit_ymm
    addq      $16, %rdi
    subq      $16, %rsi

.Lbfl_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbfl_ret_n
    jmp   .Lbfl_tail

.Lbfl_hit_ymm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    vzeroupper
    ret

.Lbfl_check16:
    cmpq $16, %rsi
    jb   .Lbfl_tail

    movl         $0x80808080, %ecx
    vmovd        %ecx, %xmm2
    vpbroadcastd %xmm2, %xmm2
    movl         %edx, %ecx
    xorl         $0x80, %ecx
    vmovd        %ecx, %xmm1
    vpbroadcastb %xmm1, %xmm1
    vpxor        (%rdi), %xmm2, %xmm0
    vpcmpgtb     %xmm0, %xmm1, %xmm0
    vpmovmskb    %xmm0, %ecx
    testl        %ecx, %ecx
    jnz          .Lbfl_hit_xmm
    addq         $16, %rdi
    subq         $16, %rsi
    jz           .Lbfl_ret_n

.p2align 4
.Lbfl_tail:
    movzbl (%rdi), %ecx
    cmpl   %edx, %ecx
    jb     .Lbfl_hit_tail
    incq   %rdi
    decq   %rsi
    jnz    .Lbfl_tail

.Lbfl_ret_n:
    ret

.Lbfl_hit_xmm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    ret

.Lbfl_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    ret
.size kn_byte_find_lt_avx2, .-kn_byte_find_lt_avx2

/*
 * size_t kn_u32_find_eq_avx2(
 *     const uint32_t *buf,     %rdi
 *     size_t n,                %rsi
 *     uint32_t needle)         %edx
 *
 * Returns index of the first uint32_t equal to needle in buf[0..n-1],
 * or n if none is found (including n == 0 or buf == NULL).
 * 8 u32/iter YMM loop via vpcmpeqd + vmovmskps + bsfl, 4 u32/iter XMM step,
 * scalar tail. Zero stack usage, zero rodata.
 */
.p2align 4
.globl kn_u32_find_eq_avx2
.type kn_u32_find_eq_avx2, @function
kn_u32_find_eq_avx2:
    movq  %rsi, %rax
    testq %rsi, %rsi
    jz    .Lu32fe_ret_n
    testq %rdi, %rdi
    jz    .Lu32fe_ret_n

    movq %rdi, %r8
    cmpq $8, %rsi
    jb   .Lu32fe_check4

    vmovd        %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

.p2align 4
.Lu32fe_loop8:
    vpcmpeqd  (%rdi), %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fe_hit_ymm
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32fe_loop8

    cmpq $4, %rsi
    jb   .Lu32fe_vzero

    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fe_hit_ymm
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32fe_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32fe_ret_n
    jmp   .Lu32fe_tail

.Lu32fe_hit_ymm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    vzeroupper
    ret

.Lu32fe_check4:
    cmpq $4, %rsi
    jb   .Lu32fe_tail

    vmovd     %edx, %xmm0
    vpshufd   $0x00, %xmm0, %xmm0
    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fe_hit_xmm
    addq      $16, %rdi
    subq      $4, %rsi
    jz        .Lu32fe_ret_n

.p2align 4
.Lu32fe_tail:
    cmpl %edx, (%rdi)
    je   .Lu32fe_hit_tail
    addq $4, %rdi
    decq %rsi
    jnz  .Lu32fe_tail

.Lu32fe_ret_n:
    ret

.Lu32fe_hit_xmm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Lu32fe_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_u32_find_eq_avx2, .-kn_u32_find_eq_avx2

/*
 * size_t kn_u32_find_ne_avx2(
 *     const uint32_t *buf,     %rdi
 *     size_t n,                %rsi
 *     uint32_t needle)         %edx
 *
 * Returns index of the first uint32_t not equal to needle in buf[0..n-1],
 * or n if all equal needle (including n == 0 or buf == NULL).
 * 8 u32/iter YMM loop via vpcmpeqd + vmovmskps + xor $0xff + bsfl,
 * 4 u32/iter XMM step (xor $0x0f), scalar tail. Zero stack usage, zero rodata.
 */
.p2align 4
.globl kn_u32_find_ne_avx2
.type kn_u32_find_ne_avx2, @function
kn_u32_find_ne_avx2:
    movq  %rsi, %rax
    testq %rsi, %rsi
    jz    .Lu32fne_ret_n
    testq %rdi, %rdi
    jz    .Lu32fne_ret_n

    movq %rdi, %r8
    cmpq $8, %rsi
    jb   .Lu32fne_check4

    vmovd        %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

.p2align 4
.Lu32fne_loop8:
    vpcmpeqd  (%rdi), %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    xorl      $0xff, %ecx
    jnz       .Lu32fne_hit_ymm
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32fne_loop8

    cmpq $4, %rsi
    jb   .Lu32fne_vzero

    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    xorl      $0x0f, %ecx
    jnz       .Lu32fne_hit_ymm
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32fne_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32fne_ret_n
    jmp   .Lu32fne_tail

.Lu32fne_hit_ymm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    vzeroupper
    ret

.Lu32fne_check4:
    cmpq $4, %rsi
    jb   .Lu32fne_tail

    vmovd     %edx, %xmm0
    vpshufd   $0x00, %xmm0, %xmm0
    vpcmpeqd  (%rdi), %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    xorl      $0x0f, %ecx
    jnz       .Lu32fne_hit_xmm
    addq      $16, %rdi
    subq      $4, %rsi
    jz        .Lu32fne_ret_n

.p2align 4
.Lu32fne_tail:
    cmpl %edx, (%rdi)
    jne  .Lu32fne_hit_tail
    addq $4, %rdi
    decq %rsi
    jnz  .Lu32fne_tail

.Lu32fne_ret_n:
    ret

.Lu32fne_hit_xmm:
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Lu32fne_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_u32_find_ne_avx2, .-kn_u32_find_ne_avx2

/*
 * size_t kn_u16_find_eq_avx2(
 *     const uint16_t *buf,     %rdi
 *     size_t n,                %rsi
 *     uint16_t needle)         %edx
 *
 * Returns index of the first uint16_t equal to needle in buf[0..n-1],
 * or n if none is found (including n == 0 or buf == NULL).
 * 16 u16/iter YMM loop via vpcmpeqw + vpmovmskb + bsfl + shr $1,
 * 8 u16/iter XMM step, scalar tail. Zero stack usage, zero rodata.
 */
.p2align 4
.globl kn_u16_find_eq_avx2
.type kn_u16_find_eq_avx2, @function
kn_u16_find_eq_avx2:
    movq   %rsi, %rax
    testq  %rsi, %rsi
    jz     .Lu16fe_ret_n
    testq  %rdi, %rdi
    jz     .Lu16fe_ret_n

    movzwl %dx, %edx
    movq   %rdi, %r8
    cmpq   $16, %rsi
    jb     .Lu16fe_check8

    vmovd        %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

.p2align 4
.Lu16fe_loop16:
    vpcmpeqw  (%rdi), %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fe_hit_ymm
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16fe_loop16

    cmpq $8, %rsi
    jb   .Lu16fe_vzero

    vpcmpeqw  (%rdi), %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fe_hit_ymm
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16fe_vzero:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16fe_ret_n
    jmp   .Lu16fe_tail

.Lu16fe_hit_ymm:
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    vzeroupper
    ret

.Lu16fe_check8:
    cmpq $8, %rsi
    jb   .Lu16fe_tail

    vmovd        %edx, %xmm0
    vpbroadcastw %xmm0, %xmm0
    vpcmpeqw     (%rdi), %xmm0, %xmm1
    vpmovmskb    %xmm1, %ecx
    testl        %ecx, %ecx
    jnz          .Lu16fe_hit_xmm
    addq         $16, %rdi
    subq         $8, %rsi
    jz           .Lu16fe_ret_n

.p2align 4
.Lu16fe_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    je     .Lu16fe_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16fe_tail

.Lu16fe_ret_n:
    ret

.Lu16fe_hit_xmm:
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Lu16fe_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_u16_find_eq_avx2, .-kn_u16_find_eq_avx2

/* size_t kn_u16_find_ne_avx2(const uint16_t *buf, size_t n, uint16_t needle) */
.globl kn_u16_find_ne_avx2
.type kn_u16_find_ne_avx2, @function
.p2align 4
kn_u16_find_ne_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lu16fn_ret_n
    testq %rsi, %rsi
    jz    .Lu16fn_ret_n

    movq   %rdi, %r8
    movzwl %dx, %edx
    vmovd  %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq $16, %rsi
    jb   .Lu16fn_xmm_chk

.p2align 4
.Lu16fn_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    xorl      $-1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fn_hit_ymm
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16fn_ymm

.Lu16fn_xmm_chk:
    cmpq $8, %rsi
    jb   .Lu16fn_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    xorl      $0xFFFF, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fn_hit_xmm
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16fn_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16fn_ret_n

.p2align 4
.Lu16fn_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    jne    .Lu16fn_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16fn_tail

.Lu16fn_ret_n:
    ret

.Lu16fn_hit_ymm:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Lu16fn_hit_xmm:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Lu16fn_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_u16_find_ne_avx2, .-kn_u16_find_ne_avx2

/* size_t kn_byte_count_gt_avx2(const void *buf, size_t n, uint8_t threshold) */
.globl kn_byte_count_gt_avx2
.type kn_byte_count_gt_avx2, @function
.p2align 4
kn_byte_count_gt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lbcg_done
    testq %rsi, %rsi
    jz    .Lbcg_done
    movzbl %dl, %edx
    cmpl  $255, %edx
    je    .Lbcg_done

    xorl  $0x80, %edx
    vmovd %edx, %xmm0
    vpbroadcastb %xmm0, %ymm0
    movl  $0x80, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastb %xmm2, %ymm2
    xorl  $0x80, %edx

    cmpq  $32, %rsi
    jb    .Lbcg_xmm_chk

.p2align 4
.Lbcg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtb  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbcg_ymm

.Lbcg_xmm_chk:
    cmpq  $16, %rsi
    jb    .Lbcg_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtb  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $16, %rsi

.Lbcg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbcg_done

.p2align 4
.Lbcg_tail:
    movzbl (%rdi), %ecx
    cmpl   %edx, %ecx
    seta   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    incq   %rdi
    decq   %rsi
    jnz    .Lbcg_tail

.Lbcg_done:
    ret
.size kn_byte_count_gt_avx2, .-kn_byte_count_gt_avx2

/* size_t kn_byte_count_lt_avx2(const void *buf, size_t n, uint8_t threshold) */
.globl kn_byte_count_lt_avx2
.type kn_byte_count_lt_avx2, @function
.p2align 4
kn_byte_count_lt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lbcl_done
    testq %rsi, %rsi
    jz    .Lbcl_done
    movzbl %dl, %edx
    testl %edx, %edx
    jz    .Lbcl_done

    xorl  $0x80, %edx
    vmovd %edx, %xmm0
    vpbroadcastb %xmm0, %ymm0
    movl  $0x80, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastb %xmm2, %ymm2
    xorl  $0x80, %edx

    cmpq  $32, %rsi
    jb    .Lbcl_xmm_chk

.p2align 4
.Lbcl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtb  %ymm1, %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbcl_ymm

.Lbcl_xmm_chk:
    cmpq  $16, %rsi
    jb    .Lbcl_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtb  %xmm1, %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $16, %rsi

.Lbcl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbcl_done

.p2align 4
.Lbcl_tail:
    movzbl (%rdi), %ecx
    cmpl   %edx, %ecx
    setb   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    incq   %rdi
    decq   %rsi
    jnz    .Lbcl_tail

.Lbcl_done:
    ret
.size kn_byte_count_lt_avx2, .-kn_byte_count_lt_avx2

/* size_t kn_u32_count_gt_avx2(const uint32_t *buf, size_t n, uint32_t threshold) */
.globl kn_u32_count_gt_avx2
.type kn_u32_count_gt_avx2, @function
.p2align 4
kn_u32_count_gt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lu32cg_done
    testq %rsi, %rsi
    jz    .Lu32cg_done
    cmpl  $-1, %edx
    je    .Lu32cg_done

    movl  $0x80000000, %ecx
    xorl  %ecx, %edx
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0
    vmovd %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    xorl  %ecx, %edx

    cmpq  $8, %rsi
    jb    .Lu32cg_xmm_chk

.p2align 4
.Lu32cg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32cg_ymm

.Lu32cg_xmm_chk:
    cmpq  $4, %rsi
    jb    .Lu32cg_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32cg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32cg_done

.p2align 4
.Lu32cg_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    seta   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Lu32cg_tail

.Lu32cg_done:
    ret
.size kn_u32_count_gt_avx2, .-kn_u32_count_gt_avx2

/* size_t kn_u32_count_lt_avx2(const uint32_t *buf, size_t n, uint32_t threshold) */
.globl kn_u32_count_lt_avx2
.type kn_u32_count_lt_avx2, @function
.p2align 4
kn_u32_count_lt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lu32cl_done
    testq %rsi, %rsi
    jz    .Lu32cl_done
    testl %edx, %edx
    jz    .Lu32cl_done

    movl  $0x80000000, %ecx
    xorl  %ecx, %edx
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0
    vmovd %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    xorl  %ecx, %edx

    cmpq  $8, %rsi
    jb    .Lu32cl_xmm_chk

.p2align 4
.Lu32cl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtd  %ymm1, %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32cl_ymm

.Lu32cl_xmm_chk:
    cmpq  $4, %rsi
    jb    .Lu32cl_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtd  %xmm1, %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32cl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32cl_done

.p2align 4
.Lu32cl_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    setb   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Lu32cl_tail

.Lu32cl_done:
    ret
.size kn_u32_count_lt_avx2, .-kn_u32_count_lt_avx2

/* size_t kn_u16_count_gt_avx2(const uint16_t *buf, size_t n, uint16_t threshold) */
.globl kn_u16_count_gt_avx2
.type kn_u16_count_gt_avx2, @function
.p2align 4
kn_u16_count_gt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lu16cg_done
    testq %rsi, %rsi
    jz    .Lu16cg_done
    movzwl %dx, %edx
    cmpl  $0xffff, %edx
    je    .Lu16cg_done

    xorl  $0x8000, %edx
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0
    movl  $0x8000, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastw %xmm2, %ymm2
    xorl  $0x8000, %edx

    cmpq  $16, %rsi
    jb    .Lu16cg_xmm_chk

.p2align 4
.Lu16cg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16cg_ymm

.Lu16cg_xmm_chk:
    cmpq  $8, %rsi
    jb    .Lu16cg_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16cg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16cg_done

.p2align 4
.Lu16cg_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    seta   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16cg_tail

.Lu16cg_done:
    ret
.size kn_u16_count_gt_avx2, .-kn_u16_count_gt_avx2

/* size_t kn_u16_count_lt_avx2(const uint16_t *buf, size_t n, uint16_t threshold) */
.globl kn_u16_count_lt_avx2
.type kn_u16_count_lt_avx2, @function
.p2align 4
kn_u16_count_lt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lu16cl_done
    testq %rsi, %rsi
    jz    .Lu16cl_done
    movzwl %dx, %edx
    testl %edx, %edx
    jz    .Lu16cl_done

    xorl  $0x8000, %edx
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0
    movl  $0x8000, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastw %xmm2, %ymm2
    xorl  $0x8000, %edx

    cmpq  $16, %rsi
    jb    .Lu16cl_xmm_chk

.p2align 4
.Lu16cl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtw  %ymm1, %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16cl_ymm

.Lu16cl_xmm_chk:
    cmpq  $8, %rsi
    jb    .Lu16cl_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtw  %xmm1, %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16cl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16cl_done

.p2align 4
.Lu16cl_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    setb   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16cl_tail

.Lu16cl_done:
    ret
.size kn_u16_count_lt_avx2, .-kn_u16_count_lt_avx2

/* size_t kn_u32_find_gt_avx2(const uint32_t *buf, size_t n, uint32_t threshold) */
.globl kn_u32_find_gt_avx2
.type kn_u32_find_gt_avx2, @function
.p2align 4
kn_u32_find_gt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lu32fg_ret
    testq %rsi, %rsi
    jz    .Lu32fg_ret
    cmpl  $-1, %edx
    je    .Lu32fg_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    movl  $0x80000000, %ecx
    xorl  %ecx, %edx
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0
    vmovd %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    xorl  %ecx, %edx

    cmpq  $8, %rsi
    jb    .Lu32fg_xmm_chk

.p2align 4
.Lu32fg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fg_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32fg_ymm

.Lu32fg_xmm_chk:
    cmpq  $4, %rsi
    jb    .Lu32fg_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fg_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32fg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32fg_miss

.p2align 4
.Lu32fg_tail:
    movl (%rdi), %ecx
    cmpl %edx, %ecx
    ja   .Lu32fg_hit_tail
    addq $4, %rdi
    decq %rsi
    jnz  .Lu32fg_tail

.Lu32fg_miss:
    movq %r9, %rax
.Lu32fg_ret:
    ret

.Lu32fg_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Lu32fg_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_u32_find_gt_avx2, .-kn_u32_find_gt_avx2

/* size_t kn_u32_find_lt_avx2(const uint32_t *buf, size_t n, uint32_t threshold) */
.globl kn_u32_find_lt_avx2
.type kn_u32_find_lt_avx2, @function
.p2align 4
kn_u32_find_lt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lu32fl_ret
    testq %rsi, %rsi
    jz    .Lu32fl_ret
    testl %edx, %edx
    jz    .Lu32fl_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    movl  $0x80000000, %ecx
    xorl  %ecx, %edx
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0
    vmovd %ecx, %xmm2
    vpbroadcastd %xmm2, %ymm2
    xorl  %ecx, %edx

    cmpq  $8, %rsi
    jb    .Lu32fl_xmm_chk

.p2align 4
.Lu32fl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtd  %ymm1, %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fl_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Lu32fl_ymm

.Lu32fl_xmm_chk:
    cmpq  $4, %rsi
    jb    .Lu32fl_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtd  %xmm1, %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu32fl_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Lu32fl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu32fl_miss

.p2align 4
.Lu32fl_tail:
    movl (%rdi), %ecx
    cmpl %edx, %ecx
    jb   .Lu32fl_hit_tail
    addq $4, %rdi
    decq %rsi
    jnz  .Lu32fl_tail

.Lu32fl_miss:
    movq %r9, %rax
.Lu32fl_ret:
    ret

.Lu32fl_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Lu32fl_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_u32_find_lt_avx2, .-kn_u32_find_lt_avx2

/* size_t kn_u16_find_gt_avx2(const uint16_t *buf, size_t n, uint16_t threshold) */
.globl kn_u16_find_gt_avx2
.type kn_u16_find_gt_avx2, @function
.p2align 4
kn_u16_find_gt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lu16fg_ret
    testq %rsi, %rsi
    jz    .Lu16fg_ret
    movzwl %dx, %edx
    cmpl  $0xffff, %edx
    je    .Lu16fg_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    xorl  $0x8000, %edx
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0
    movl  $0x8000, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastw %xmm2, %ymm2
    xorl  $0x8000, %edx

    cmpq  $16, %rsi
    jb    .Lu16fg_xmm_chk

.p2align 4
.Lu16fg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fg_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16fg_ymm

.Lu16fg_xmm_chk:
    cmpq  $8, %rsi
    jb    .Lu16fg_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fg_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16fg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16fg_miss

.p2align 4
.Lu16fg_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    ja     .Lu16fg_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16fg_tail

.Lu16fg_miss:
    movq %r9, %rax
.Lu16fg_ret:
    ret

.Lu16fg_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Lu16fg_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_u16_find_gt_avx2, .-kn_u16_find_gt_avx2

/* size_t kn_u16_find_lt_avx2(const uint16_t *buf, size_t n, uint16_t threshold) */
.globl kn_u16_find_lt_avx2
.type kn_u16_find_lt_avx2, @function
.p2align 4
kn_u16_find_lt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lu16fl_ret
    testq %rsi, %rsi
    jz    .Lu16fl_ret
    movzwl %dx, %edx
    testl %edx, %edx
    jz    .Lu16fl_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    xorl  $0x8000, %edx
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0
    movl  $0x8000, %ecx
    vmovd %ecx, %xmm2
    vpbroadcastw %xmm2, %ymm2
    xorl  $0x8000, %edx

    cmpq  $16, %rsi
    jb    .Lu16fl_xmm_chk

.p2align 4
.Lu16fl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpxor     %ymm2, %ymm1, %ymm1
    vpcmpgtw  %ymm1, %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fl_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Lu16fl_ymm

.Lu16fl_xmm_chk:
    cmpq  $8, %rsi
    jb    .Lu16fl_vzu
    vmovdqu   (%rdi), %xmm1
    vpxor     %xmm2, %xmm1, %xmm1
    vpcmpgtw  %xmm1, %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lu16fl_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Lu16fl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lu16fl_miss

.p2align 4
.Lu16fl_tail:
    movzwl (%rdi), %ecx
    cmpl   %edx, %ecx
    jb     .Lu16fl_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16fl_tail

.Lu16fl_miss:
    movq %r9, %rax
.Lu16fl_ret:
    ret

.Lu16fl_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Lu16fl_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_u16_find_lt_avx2, .-kn_u16_find_lt_avx2

/* size_t kn_i16_count_gt_avx2(const int16_t *buf, size_t n, int16_t threshold) */
.globl kn_i16_count_gt_avx2
.type kn_i16_count_gt_avx2, @function
.p2align 4
kn_i16_count_gt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li16cg_done
    testq %rsi, %rsi
    jz    .Li16cg_done
    movswl %dx, %edx
    cmpl  $0x7fff, %edx
    je    .Li16cg_done

    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16cg_xmm_chk

.p2align 4
.Li16cg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16cg_ymm

.Li16cg_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16cg_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Li16cg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16cg_done

.p2align 4
.Li16cg_tail:
    movswl (%rdi), %ecx
    cmpl   %edx, %ecx
    setg   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16cg_tail

.Li16cg_done:
    ret
.size kn_i16_count_gt_avx2, .-kn_i16_count_gt_avx2

/* size_t kn_i16_count_lt_avx2(const int16_t *buf, size_t n, int16_t threshold) */
.globl kn_i16_count_lt_avx2
.type kn_i16_count_lt_avx2, @function
.p2align 4
kn_i16_count_lt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li16cl_done
    testq %rsi, %rsi
    jz    .Li16cl_done
    movswl %dx, %edx
    cmpl  $-32768, %edx
    je    .Li16cl_done

    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16cl_xmm_chk

.p2align 4
.Li16cl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtw  %ymm1, %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16cl_ymm

.Li16cl_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16cl_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtw  %xmm1, %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Li16cl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16cl_done

.p2align 4
.Li16cl_tail:
    movswl (%rdi), %ecx
    cmpl   %edx, %ecx
    setl   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16cl_tail

.Li16cl_done:
    ret
.size kn_i16_count_lt_avx2, .-kn_i16_count_lt_avx2

/* size_t kn_i16_find_gt_avx2(const int16_t *buf, size_t n, int16_t threshold) */
.globl kn_i16_find_gt_avx2
.type kn_i16_find_gt_avx2, @function
.p2align 4
kn_i16_find_gt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li16fg_ret
    testq %rsi, %rsi
    jz    .Li16fg_ret
    movswl %dx, %edx
    cmpl  $0x7fff, %edx
    je    .Li16fg_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16fg_xmm_chk

.p2align 4
.Li16fg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fg_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16fg_ymm

.Li16fg_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16fg_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fg_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Li16fg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16fg_miss

.p2align 4
.Li16fg_tail:
    movswl (%rdi), %ecx
    cmpl   %edx, %ecx
    jg     .Li16fg_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16fg_tail

.Li16fg_miss:
    movq %r9, %rax
.Li16fg_ret:
    ret

.Li16fg_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Li16fg_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_i16_find_gt_avx2, .-kn_i16_find_gt_avx2

/* size_t kn_i16_find_lt_avx2(const int16_t *buf, size_t n, int16_t threshold) */
.globl kn_i16_find_lt_avx2
.type kn_i16_find_lt_avx2, @function
.p2align 4
kn_i16_find_lt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li16fl_ret
    testq %rsi, %rsi
    jz    .Li16fl_ret
    movswl %dx, %edx
    cmpl  $-32768, %edx
    je    .Li16fl_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16fl_xmm_chk

.p2align 4
.Li16fl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtw  %ymm1, %ymm0, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fl_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16fl_ymm

.Li16fl_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16fl_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtw  %xmm1, %xmm0, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fl_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Li16fl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16fl_miss

.p2align 4
.Li16fl_tail:
    movswl (%rdi), %ecx
    cmpl   %edx, %ecx
    jl     .Li16fl_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16fl_tail

.Li16fl_miss:
    movq %r9, %rax
.Li16fl_ret:
    ret

.Li16fl_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Li16fl_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_i16_find_lt_avx2, .-kn_i16_find_lt_avx2

/* size_t kn_i32_count_gt_avx2(const int32_t *buf, size_t n, int32_t threshold) */
.globl kn_i32_count_gt_avx2
.type kn_i32_count_gt_avx2, @function
.p2align 4
kn_i32_count_gt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li32cg_done
    testq %rsi, %rsi
    jz    .Li32cg_done
    cmpl  $0x7fffffff, %edx
    je    .Li32cg_done

    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32cg_xmm_chk

.p2align 4
.Li32cg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32cg_ymm

.Li32cg_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32cg_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Li32cg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32cg_done

.p2align 4
.Li32cg_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    setg   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32cg_tail

.Li32cg_done:
    ret
.size kn_i32_count_gt_avx2, .-kn_i32_count_gt_avx2

/* size_t kn_i32_count_lt_avx2(const int32_t *buf, size_t n, int32_t threshold) */
.globl kn_i32_count_lt_avx2
.type kn_i32_count_lt_avx2, @function
.p2align 4
kn_i32_count_lt_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li32cl_done
    testq %rsi, %rsi
    jz    .Li32cl_done
    cmpl  $0x80000000, %edx
    je    .Li32cl_done

    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32cl_xmm_chk

.p2align 4
.Li32cl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtd  %ymm1, %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32cl_ymm

.Li32cl_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32cl_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtd  %xmm1, %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Li32cl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32cl_done

.p2align 4
.Li32cl_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    setl   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32cl_tail

.Li32cl_done:
    ret
.size kn_i32_count_lt_avx2, .-kn_i32_count_lt_avx2

/* size_t kn_i32_find_gt_avx2(const int32_t *buf, size_t n, int32_t threshold) */
.globl kn_i32_find_gt_avx2
.type kn_i32_find_gt_avx2, @function
.p2align 4
kn_i32_find_gt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li32fg_ret
    testq %rsi, %rsi
    jz    .Li32fg_ret
    cmpl  $0x7fffffff, %edx
    je    .Li32fg_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32fg_xmm_chk

.p2align 4
.Li32fg_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fg_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32fg_ymm

.Li32fg_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32fg_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fg_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Li32fg_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32fg_miss

.p2align 4
.Li32fg_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    jg     .Li32fg_hit_tail
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32fg_tail

.Li32fg_miss:
    movq %r9, %rax
.Li32fg_ret:
    ret

.Li32fg_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Li32fg_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_i32_find_gt_avx2, .-kn_i32_find_gt_avx2

/* size_t kn_i32_find_lt_avx2(const int32_t *buf, size_t n, int32_t threshold) */
.globl kn_i32_find_lt_avx2
.type kn_i32_find_lt_avx2, @function
.p2align 4
kn_i32_find_lt_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li32fl_ret
    testq %rsi, %rsi
    jz    .Li32fl_ret
    cmpl  $0x80000000, %edx
    je    .Li32fl_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32fl_xmm_chk

.p2align 4
.Li32fl_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpgtd  %ymm1, %ymm0, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fl_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32fl_ymm

.Li32fl_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32fl_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpgtd  %xmm1, %xmm0, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fl_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Li32fl_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32fl_miss

.p2align 4
.Li32fl_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    jl     .Li32fl_hit_tail
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32fl_tail

.Li32fl_miss:
    movq %r9, %rax
.Li32fl_ret:
    ret

.Li32fl_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Li32fl_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_i32_find_lt_avx2, .-kn_i32_find_lt_avx2

/* int64_t kn_i32_sum_avx2(const int32_t *buf, size_t n) */
.globl kn_i32_sum_avx2
.type kn_i32_sum_avx2, @function
.p2align 4
kn_i32_sum_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li32sm_done
    testq %rsi, %rsi
    jz    .Li32sm_done

    vpxor %ymm0, %ymm0, %ymm0
    vpxor %ymm1, %ymm1, %ymm1

    cmpq  $8, %rsi
    jb    .Li32sm_xmm_chk

.p2align 4
.Li32sm_ymm:
    vpmovsxdq (%rdi), %ymm2
    vpaddq    %ymm2, %ymm0, %ymm0
    vpmovsxdq 16(%rdi), %ymm3
    vpaddq    %ymm3, %ymm1, %ymm1
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32sm_ymm

    vpaddq    %ymm1, %ymm0, %ymm0

.Li32sm_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32sm_red
    vpmovsxdq (%rdi), %ymm2
    vpaddq    %ymm2, %ymm0, %ymm0
    addq      $16, %rdi
    subq      $4, %rsi

.Li32sm_red:
    vextracti128 $1, %ymm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vpshufd      $0xee, %xmm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vmovq        %xmm0, %rax
    vzeroupper

    testq %rsi, %rsi
    jz    .Li32sm_done

.p2align 4
.Li32sm_tail:
    movslq (%rdi), %rcx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32sm_tail

.Li32sm_done:
    ret
.size kn_i32_sum_avx2, .-kn_i32_sum_avx2

/* size_t kn_i32_eq_count_avx2(const int32_t *buf, size_t n, int32_t val) */
.globl kn_i32_eq_count_avx2
.type kn_i32_eq_count_avx2, @function
.p2align 4
kn_i32_eq_count_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li32eq_done
    testq %rsi, %rsi
    jz    .Li32eq_done

    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32eq_xmm_chk

.p2align 4
.Li32eq_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32eq_ymm

.Li32eq_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32eq_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    popcntl   %ecx, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $4, %rsi

.Li32eq_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32eq_done

.p2align 4
.Li32eq_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    sete   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32eq_tail

.Li32eq_done:
    ret
.size kn_i32_eq_count_avx2, .-kn_i32_eq_count_avx2

/* size_t kn_i32_find_eq_avx2(const int32_t *buf, size_t n, int32_t val) */
.globl kn_i32_find_eq_avx2
.type kn_i32_find_eq_avx2, @function
.p2align 4
kn_i32_find_eq_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li32fe_ret
    testq %rsi, %rsi
    jz    .Li32fe_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32fe_xmm_chk

.p2align 4
.Li32fe_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fe_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32fe_ymm

.Li32fe_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32fe_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li32fe_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Li32fe_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32fe_miss

.p2align 4
.Li32fe_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    je     .Li32fe_hit_tail
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32fe_tail

.Li32fe_miss:
    movq %r9, %rax
.Li32fe_ret:
    ret

.Li32fe_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Li32fe_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_i32_find_eq_avx2, .-kn_i32_find_eq_avx2

/* size_t kn_i32_find_ne_avx2(const int32_t *buf, size_t n, int32_t val) */
.globl kn_i32_find_ne_avx2
.type kn_i32_find_ne_avx2, @function
.p2align 4
kn_i32_find_ne_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li32fn_ret
    testq %rsi, %rsi
    jz    .Li32fn_ret

    movq  %rdi, %r8
    movq  %rsi, %r9
    vmovd %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq  $8, %rsi
    jb    .Li32fn_xmm_chk

.p2align 4
.Li32fn_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqd  %ymm0, %ymm1, %ymm1
    vmovmskps %ymm1, %ecx
    xorl      $0xff, %ecx
    jnz       .Li32fn_hit_vec
    addq      $32, %rdi
    subq      $8, %rsi
    cmpq      $8, %rsi
    jae       .Li32fn_ymm

.Li32fn_xmm_chk:
    cmpq  $4, %rsi
    jb    .Li32fn_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqd  %xmm0, %xmm1, %xmm1
    vmovmskps %xmm1, %ecx
    xorl      $0x0f, %ecx
    jnz       .Li32fn_hit_vec
    addq      $16, %rdi
    subq      $4, %rsi

.Li32fn_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li32fn_miss

.p2align 4
.Li32fn_tail:
    movl   (%rdi), %ecx
    cmpl   %edx, %ecx
    jne    .Li32fn_hit_tail
    addq   $4, %rdi
    decq   %rsi
    jnz    .Li32fn_tail

.Li32fn_miss:
    movq %r9, %rax
.Li32fn_ret:
    ret

.Li32fn_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    shrq $2, %rdi
    addq %rdi, %rax
    ret

.Li32fn_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $2, %rax
    ret
.size kn_i32_find_ne_avx2, .-kn_i32_find_ne_avx2

/* size_t kn_i16_eq_count_avx2(const int16_t *buf, size_t n, int16_t val) */
.globl kn_i16_eq_count_avx2
.type kn_i16_eq_count_avx2, @function
.p2align 4
kn_i16_eq_count_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Li16eq_done
    testq %rsi, %rsi
    jz    .Li16eq_done

    movzwl %dx, %ecx
    vmovd  %ecx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16eq_xmm_chk

.p2align 4
.Li16eq_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16eq_ymm

.Li16eq_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16eq_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    popcntl   %ecx, %ecx
    shrl      $1, %ecx
    addq      %rcx, %rax
    addq      $16, %rdi
    subq      $8, %rsi

.Li16eq_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16eq_done

.p2align 4
.Li16eq_tail:
    movw   (%rdi), %cx
    cmpw   %dx, %cx
    sete   %cl
    movzbl %cl, %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16eq_tail

.Li16eq_done:
    ret
.size kn_i16_eq_count_avx2, .-kn_i16_eq_count_avx2

/* size_t kn_i16_find_eq_avx2(const int16_t *buf, size_t n, int16_t val) */
.globl kn_i16_find_eq_avx2
.type kn_i16_find_eq_avx2, @function
.p2align 4
kn_i16_find_eq_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li16fe_ret
    testq %rsi, %rsi
    jz    .Li16fe_ret

    movq   %rdi, %r8
    movq   %rsi, %r9
    movzwl %dx, %ecx
    vmovd  %ecx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16fe_xmm_chk

.p2align 4
.Li16fe_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fe_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16fe_ymm

.Li16fe_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16fe_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Li16fe_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Li16fe_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16fe_miss

.p2align 4
.Li16fe_tail:
    movw   (%rdi), %cx
    cmpw   %dx, %cx
    je     .Li16fe_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16fe_tail

.Li16fe_miss:
    movq %r9, %rax
.Li16fe_ret:
    ret

.Li16fe_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Li16fe_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_i16_find_eq_avx2, .-kn_i16_find_eq_avx2

/* size_t kn_i16_find_ne_avx2(const int16_t *buf, size_t n, int16_t val) */
.globl kn_i16_find_ne_avx2
.type kn_i16_find_ne_avx2, @function
.p2align 4
kn_i16_find_ne_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Li16fn_ret
    testq %rsi, %rsi
    jz    .Li16fn_ret

    movq   %rdi, %r8
    movq   %rsi, %r9
    movzwl %dx, %ecx
    vmovd  %ecx, %xmm0
    vpbroadcastw %xmm0, %ymm0

    cmpq  $16, %rsi
    jb    .Li16fn_xmm_chk

.p2align 4
.Li16fn_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqw  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    notl      %ecx
    testl     %ecx, %ecx
    jnz       .Li16fn_hit_vec
    addq      $32, %rdi
    subq      $16, %rsi
    cmpq      $16, %rsi
    jae       .Li16fn_ymm

.Li16fn_xmm_chk:
    cmpq  $8, %rsi
    jb    .Li16fn_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqw  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    xorl      $0xffff, %ecx
    jnz       .Li16fn_hit_vec
    addq      $16, %rdi
    subq      $8, %rsi

.Li16fn_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Li16fn_miss

.p2align 4
.Li16fn_tail:
    movw   (%rdi), %cx
    cmpw   %dx, %cx
    jne    .Li16fn_hit_tail
    addq   $2, %rdi
    decq   %rsi
    jnz    .Li16fn_tail

.Li16fn_miss:
    movq %r9, %rax
.Li16fn_ret:
    ret

.Li16fn_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    shrl $1, %eax
    subq %r8, %rdi
    shrq $1, %rdi
    addq %rdi, %rax
    ret

.Li16fn_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    shrq $1, %rax
    ret
.size kn_i16_find_ne_avx2, .-kn_i16_find_ne_avx2

/* size_t kn_byte_find_ne_avx2(const uint8_t *buf, size_t n, uint8_t val) */
.globl kn_byte_find_ne_avx2
.type kn_byte_find_ne_avx2, @function
.p2align 4
kn_byte_find_ne_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lbfn_ret
    testq %rsi, %rsi
    jz    .Lbfn_ret

    movq   %rdi, %r8
    movq   %rsi, %r9
    movzbl %dl, %ecx
    vmovd  %ecx, %xmm0
    vpbroadcastb %xmm0, %ymm0

    cmpq  $32, %rsi
    jb    .Lbfn_xmm_chk

.p2align 4
.Lbfn_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqb  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    notl      %ecx
    testl     %ecx, %ecx
    jnz       .Lbfn_hit_vec
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbfn_ymm

.Lbfn_xmm_chk:
    cmpq  $16, %rsi
    jb    .Lbfn_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqb  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    xorl      $0xffff, %ecx
    jnz       .Lbfn_hit_vec
    addq      $16, %rdi
    subq      $16, %rsi

.Lbfn_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbfn_miss

.p2align 4
.Lbfn_tail:
    movb (%rdi), %cl
    cmpb %dl, %cl
    jne  .Lbfn_hit_tail
    incq %rdi
    decq %rsi
    jnz  .Lbfn_tail

.Lbfn_miss:
    movq %r9, %rax
.Lbfn_ret:
    ret

.Lbfn_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    ret

.Lbfn_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    ret
.size kn_byte_find_ne_avx2, .-kn_byte_find_ne_avx2

/* uint64_t kn_byte_sum_u64_avx2(const uint8_t *buf, size_t n) */
.globl kn_byte_sum_u64_avx2
.type kn_byte_sum_u64_avx2, @function
.p2align 4
kn_byte_sum_u64_avx2:
    xorq  %rax, %rax
    testq %rdi, %rdi
    jz    .Lbsum_done
    testq %rsi, %rsi
    jz    .Lbsum_done

    vpxor %ymm0, %ymm0, %ymm0
    vpxor %ymm15, %ymm15, %ymm15

    cmpq  $32, %rsi
    jb    .Lbsum_xmm_chk

.p2align 4
.Lbsum_ymm:
    vmovdqu (%rdi), %ymm1
    vpsadbw %ymm15, %ymm1, %ymm1
    vpaddq  %ymm1, %ymm0, %ymm0
    addq    $32, %rdi
    subq    $32, %rsi
    cmpq    $32, %rsi
    jae     .Lbsum_ymm

.Lbsum_xmm_chk:
    cmpq  $16, %rsi
    jb    .Lbsum_red
    vmovdqu (%rdi), %xmm1
    vpsadbw %xmm15, %xmm1, %xmm1
    vpaddq  %ymm1, %ymm0, %ymm0
    addq    $16, %rdi
    subq    $16, %rsi

.Lbsum_red:
    vextracti128 $1, %ymm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vpshufd      $0xee, %xmm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vmovq        %xmm0, %rax
    vzeroupper

    testq %rsi, %rsi
    jz    .Lbsum_done

.p2align 4
.Lbsum_tail:
    movzbl (%rdi), %ecx
    addq   %rcx, %rax
    incq   %rdi
    decq   %rsi
    jnz    .Lbsum_tail

.Lbsum_done:
    ret
.size kn_byte_sum_u64_avx2, .-kn_byte_sum_u64_avx2

/*
 * size_t kn_byte_find_eq_avx2(const uint8_t *buf, size_t n, uint8_t val)
 * rdi = buf, rsi = n, dl = val
 * Returns index of first byte == val, or n if not found / NULL / empty.
 */
.globl kn_byte_find_eq_avx2
.type kn_byte_find_eq_avx2, @function
.p2align 4
kn_byte_find_eq_avx2:
    movq  %rsi, %rax
    testq %rdi, %rdi
    jz    .Lbfe_ret
    testq %rsi, %rsi
    jz    .Lbfe_ret

    movq         %rdi, %r8
    movq         %rsi, %r9
    movzbl       %dl, %ecx
    vmovd        %ecx, %xmm0
    vpbroadcastb %xmm0, %ymm0

    cmpq  $32, %rsi
    jb    .Lbfe_xmm_chk

.p2align 4
.Lbfe_ymm:
    vmovdqu   (%rdi), %ymm1
    vpcmpeqb  %ymm0, %ymm1, %ymm1
    vpmovmskb %ymm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfe_hit_vec
    addq      $32, %rdi
    subq      $32, %rsi
    cmpq      $32, %rsi
    jae       .Lbfe_ymm

.Lbfe_xmm_chk:
    cmpq  $16, %rsi
    jb    .Lbfe_vzu
    vmovdqu   (%rdi), %xmm1
    vpcmpeqb  %xmm0, %xmm1, %xmm1
    vpmovmskb %xmm1, %ecx
    testl     %ecx, %ecx
    jnz       .Lbfe_hit_vec
    addq      $16, %rdi
    subq      $16, %rsi

.Lbfe_vzu:
    vzeroupper
    testq %rsi, %rsi
    jz    .Lbfe_miss

.p2align 4
.Lbfe_tail:
    movb (%rdi), %cl
    cmpb %dl, %cl
    je   .Lbfe_hit_tail
    incq %rdi
    decq %rsi
    jnz  .Lbfe_tail

.Lbfe_miss:
    movq %r9, %rax
.Lbfe_ret:
    ret

.Lbfe_hit_vec:
    vzeroupper
    bsfl %ecx, %eax
    subq %r8, %rdi
    addq %rdi, %rax
    ret

.Lbfe_hit_tail:
    movq %rdi, %rax
    subq %r8, %rax
    ret
.size kn_byte_find_eq_avx2, .-kn_byte_find_eq_avx2

/*
 * uint64_t kn_u16_sum_u64_avx2(const uint16_t *buf, size_t n)
 * rdi = buf, rsi = n
 * Exact unsigned widening reduction via vpmovzxwd + vpaddd + vpmovzxdq + vpaddq.
 */
.globl kn_u16_sum_u64_avx2
.type kn_u16_sum_u64_avx2, @function
.p2align 4
kn_u16_sum_u64_avx2:
    xorl  %eax, %eax
    testq %rdi, %rdi
    jz    .Lu16s64_done
    testq %rsi, %rsi
    jz    .Lu16s64_done

    vpxor %ymm0, %ymm0, %ymm0

    cmpq  $16, %rsi
    jb    .Lu16s64_chk8

.p2align 4
.Lu16s64_loop16:
    vmovdqu       (%rdi), %xmm1
    vmovdqu       16(%rdi), %xmm2
    vpmovzxwd     %xmm1, %ymm1
    vpmovzxwd     %xmm2, %ymm2
    vpaddd        %ymm2, %ymm1, %ymm1
    vextracti128  $1, %ymm1, %xmm2
    vpmovzxdq     %xmm1, %ymm1
    vpmovzxdq     %xmm2, %ymm2
    vpaddq        %ymm1, %ymm0, %ymm0
    vpaddq        %ymm2, %ymm0, %ymm0
    addq          $32, %rdi
    subq          $16, %rsi
    cmpq          $16, %rsi
    jae           .Lu16s64_loop16

.Lu16s64_chk8:
    cmpq  $8, %rsi
    jb    .Lu16s64_red
    vmovdqu       (%rdi), %xmm1
    vpmovzxwd     %xmm1, %ymm1
    vextracti128  $1, %ymm1, %xmm2
    vpmovzxdq     %xmm1, %ymm1
    vpmovzxdq     %xmm2, %ymm2
    vpaddq        %ymm1, %ymm0, %ymm0
    vpaddq        %ymm2, %ymm0, %ymm0
    addq          $16, %rdi
    subq          $8, %rsi

.Lu16s64_red:
    vextracti128 $1, %ymm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vpshufd      $0xee, %xmm0, %xmm1
    vpaddq       %xmm1, %xmm0, %xmm0
    vmovq        %xmm0, %rax
    vzeroupper

    testq %rsi, %rsi
    jz    .Lu16s64_done

.p2align 4
.Lu16s64_tail:
    movzwl (%rdi), %ecx
    addq   %rcx, %rax
    addq   $2, %rdi
    decq   %rsi
    jnz    .Lu16s64_tail

.Lu16s64_done:
    ret
.size kn_u16_sum_u64_avx2, .-kn_u16_sum_u64_avx2

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
