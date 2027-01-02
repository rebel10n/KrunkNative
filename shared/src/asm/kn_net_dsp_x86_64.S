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

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
