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

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
