/*
 * KrunkNative server-specific packet/codec kernels (x86-64, System V AMD64 ABI).
 * Position-independent (RIP-relative rodata). Non-executable stack.
 *
 * CRC32C and WebSocket payload masking live in shared/include/kn_asm.h
 * (shared/src/asm/kn_math_x86_64.S and shared/src/asm/kn_net_dsp_x86_64.S).
 *
 * Kernels:
 *   void   kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale);
 *   void   kn_srv_unquantize_pos4_avx2(float out[4], const int16_t in_q[4], float inv_scale);
 *   void   kn_srv_quantize_dir4_avx2(int16_t out_q[8], const float yaw[4], const float pitch[4]);
 *   size_t kn_srv_diff_u32_mask_avx2(const uint32_t *cur, const uint32_t *prev,
 *                                    size_t count, uint8_t *out_mask);
 */

#if defined(__x86_64__)

.section .rodata
.p2align 2
.Lkn_srv_abs_mask:    .long 0x7fffffff
.Lkn_srv_sign_mask:   .long 0x80000000
.Lkn_srv_inf:         .long 0x7f800000
.Lkn_srv_half:        .float 0.5
.Lkn_srv_one:         .float 1.0
.Lkn_srv_f32_min_sym: .float -32767.0
.Lkn_srv_f32_max_sym: .float  32767.0
.Lkn_srv_inv_2pi:     .float 0.15915494309189535
.Lkn_srv_two_pi:      .float 6.28318530717958647
.Lkn_srv_neg_half_pi: .float -1.57079632679489662
.Lkn_srv_pos_half_pi: .float  1.57079632679489662
.Lkn_srv_ang_scale:   .float 10430.3783504704527  /* 32767.0f / pi */
.Lkn_srv_i16_min:     .long -32767
.Lkn_srv_i16_max:     .long  32767

.text

/*
 * void kn_srv_quantize_pos4_avx2(int16_t out[4], const float pos[4], float scale)
 *   %rdi  = out (4 signed int16 values, saturated to [-32768, 32767])
 *   %rsi  = pos (4 float32 values)
 *   %xmm0 = scale (float32)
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

/*
 * void kn_srv_unquantize_pos4_avx2(float out[4], const int16_t in_q[4], float inv_scale)
 *   %rdi  = out (4 float32 values)
 *   %rsi  = in_q (4 signed int16 values)
 *   %xmm0 = inv_scale (float32, typically 1.0f / scale)
 */
.globl kn_srv_unquantize_pos4_avx2
.type kn_srv_unquantize_pos4_avx2, @function
.p2align 4
kn_srv_unquantize_pos4_avx2:
    vpmovsxwd    (%rsi), %xmm1
    vcvtdq2ps    %xmm1, %xmm1
    vbroadcastss %xmm0, %xmm0
    vmulps       %xmm0, %xmm1, %xmm1
    vmovups      %xmm1, (%rdi)
    ret
.size kn_srv_unquantize_pos4_avx2, .-kn_srv_unquantize_pos4_avx2

/*
 * void kn_srv_quantize_i16_sym4_avx2(int16_t out[4], const float vals[4], const float scales[4])
 *   %rdi = out (4 signed int16 values, saturated to [-32767, 32767])
 *   %rsi = vals (4 float32 values; NaN/Inf map to 0)
 *   %rdx = scales (4 float32 per-lane scales)
 *
 * Exact IEEE-754 parity with shared/src/net.c sd_quant_i16() (roundf half-away-from-zero).
 */
.globl kn_srv_quantize_i16_sym4_avx2
.type kn_srv_quantize_i16_sym4_avx2, @function
.p2align 4
kn_srv_quantize_i16_sym4_avx2:
    vmovups      (%rsi), %xmm0
    vbroadcastss .Lkn_srv_abs_mask(%rip), %xmm2
    vbroadcastss .Lkn_srv_inf(%rip), %xmm3
    vandps       %xmm2, %xmm0, %xmm4                /* |v| */
    vcmpps       $1, %xmm3, %xmm4, %xmm4            /* LT_OS: finite mask */
    vandps       %xmm4, %xmm0, %xmm0                /* non-finite -> +0.0f */

    vmulps       (%rdx), %xmm0, %xmm0               /* s = v_fin * scale */
    vbroadcastss .Lkn_srv_f32_min_sym(%rip), %xmm2
    vbroadcastss .Lkn_srv_f32_max_sym(%rip), %xmm3
    vmaxps       %xmm2, %xmm0, %xmm0                /* clamp >= -32767.0f */
    vminps       %xmm3, %xmm0, %xmm0                /* clamp <=  32767.0f */

    vroundps     $0x0b, %xmm0, %xmm1                /* t = trunc(s), suppress exc */
    vsubps       %xmm1, %xmm0, %xmm4                /* diff = s - t */
    vbroadcastss .Lkn_srv_abs_mask(%rip), %xmm2
    vandps       %xmm2, %xmm4, %xmm4                /* |s - t| */
    vbroadcastss .Lkn_srv_half(%rip), %xmm3
    vcmpleps     %xmm4, %xmm3, %xmm4                /* 0.5f <= |s - t| */

    vbroadcastss .Lkn_srv_sign_mask(%rip), %xmm2
    vandps       %xmm2, %xmm0, %xmm2                /* sign(s) */
    vbroadcastss .Lkn_srv_one(%rip), %xmm3
    vorps        %xmm3, %xmm2, %xmm2                /* copysign(1.0f, s) */
    vandps       %xmm4, %xmm2, %xmm2                /* bump */

    vaddps       %xmm2, %xmm1, %xmm1                /* rounded integer in [-32767, 32767] */
    vcvttps2dq   %xmm1, %xmm1
    vpackssdw    %xmm1, %xmm1, %xmm1
    vmovq        %xmm1, (%rdi)
    ret
.size kn_srv_quantize_i16_sym4_avx2, .-kn_srv_quantize_i16_sym4_avx2

/*
 * void kn_srv_quantize_dir4_avx2(int16_t out_q[8], const float yaw[4], const float pitch[4])
 *   %rdi = out_q (interleaved [y0, p0, y1, p1, y2, p2, y3, p3], [-32767, 32767])
 *   %rsi = yaw (4 float32 radians, wrapped to [-pi, pi])
 *   %rdx = pitch (4 float32 radians, clamped to [-pi/2, pi/2])
 *
 * Non-finite inputs (NaN, +/-Inf) are masked to 0 before range reduction.
 * Uses 256-bit YMM for finite masking, scaling, conversion, and int32 clamping.
 */
.globl kn_srv_quantize_dir4_avx2
.type kn_srv_quantize_dir4_avx2, @function
.p2align 4
kn_srv_quantize_dir4_avx2:
    vmovups      (%rsi), %xmm0                      /* yaw[0..3] */
    vmovups      (%rdx), %xmm1                      /* pitch[0..3] */
    vinsertf128  $1, %xmm1, %ymm0, %ymm0            /* [yaw0..3, pitch0..3] */

    vbroadcastss .Lkn_srv_abs_mask(%rip), %ymm2
    vbroadcastss .Lkn_srv_inf(%rip), %ymm3
    vandps       %ymm2, %ymm0, %ymm4                /* |angle| */
    vcmpps       $1, %ymm3, %ymm4, %ymm4            /* LT_OS: 1 iff finite */
    vandps       %ymm4, %ymm0, %ymm0                /* non-finite -> +0.0f */

    /* Extract pitch (high 128), clamp pitch to [-pi/2, pi/2]. */
    vextractf128 $1, %ymm0, %xmm1
    vbroadcastss .Lkn_srv_neg_half_pi(%rip), %xmm2
    vbroadcastss .Lkn_srv_pos_half_pi(%rip), %xmm3
    vmaxps       %xmm2, %xmm1, %xmm1
    vminps       %xmm3, %xmm1, %xmm1

    /* Wrap yaw (low 128) to [-pi, pi]: y -= rint(y * (1/2pi)) * 2pi. */
    vbroadcastss .Lkn_srv_inv_2pi(%rip), %xmm2
    vbroadcastss .Lkn_srv_two_pi(%rip), %xmm3
    vmulps       %xmm2, %xmm0, %xmm4
    vroundps     $0x08, %xmm4, %xmm4                /* nearest-even, suppress exc */
    vmulps       %xmm3, %xmm4, %xmm4
    vsubps       %xmm4, %xmm0, %xmm0

    /* Combine wrapped yaw + clamped pitch back into YMM for batched scale/quant/clamp. */
    vinsertf128  $1, %xmm1, %ymm0, %ymm0
    vbroadcastss .Lkn_srv_ang_scale(%rip), %ymm2
    vbroadcastss .Lkn_srv_i16_min(%rip), %ymm3
    vbroadcastss .Lkn_srv_i16_max(%rip), %ymm4
    vmulps       %ymm2, %ymm0, %ymm0
    vcvtps2dq    %ymm0, %ymm0
    vpmaxsd      %ymm3, %ymm0, %ymm0
    vpminsd      %ymm4, %ymm0, %ymm0

    /* Interleave [y0,p0,y1,p1,y2,p2,y3,p3] and pack int32 -> int16. */
    vextracti128 $1, %ymm0, %xmm1                   /* pitch_i32[0..3] */
    vpunpckldq   %xmm1, %xmm0, %xmm2                /* [y0, p0, y1, p1] */
    vpunpckhdq   %xmm1, %xmm0, %xmm3                /* [y2, p2, y3, p3] */
    vpackssdw    %xmm3, %xmm2, %xmm2                /* 8 x int16 */
    vmovdqu      %xmm2, (%rdi)
    vzeroupper
    ret
.size kn_srv_quantize_dir4_avx2, .-kn_srv_quantize_dir4_avx2

/*
 * size_t kn_srv_diff_u32_mask_avx2(
 *     const uint32_t *cur,     %rdi
 *     const uint32_t *prev,    %rsi
 *     size_t count,            %rdx
 *     uint8_t *out_mask)       %rcx
 *
 * 8-wide AVX2 vpcmpeqd + vmovmskps dirty-field bitmask detection.
 * Bit (i & 7) of out_mask[i >> 3] is 1 when cur[i] != prev[i], else 0.
 * Unused high bits in the trailing byte are cleared to 0.
 * Returns the total number of differing fields.
 */
.globl kn_srv_diff_u32_mask_avx2
.type kn_srv_diff_u32_mask_avx2, @function
.p2align 4
kn_srv_diff_u32_mask_avx2:
    xorl  %eax, %eax            /* total differing count */
    testq %rdx, %rdx
    jz    .Ldiff_ret
    testq %rdi, %rdi
    jz    .Ldiff_ret
    testq %rsi, %rsi
    jz    .Ldiff_ret

    cmpq $8, %rdx
    jb   .Ldiff_tail

    cmpq $32, %rdx
    jb   .Ldiff_loop8

    testq %rcx, %rcx
    jz    .Ldiff_loop32_nomask

.p2align 4
.Ldiff_loop32:
    vmovdqu    0(%rdi), %ymm0
    vmovdqu   32(%rdi), %ymm1
    vmovdqu   64(%rdi), %ymm2
    vmovdqu   96(%rdi), %ymm3
    vpcmpeqd   0(%rsi), %ymm0, %ymm0
    vpcmpeqd  32(%rsi), %ymm1, %ymm1
    vpcmpeqd  64(%rsi), %ymm2, %ymm2
    vpcmpeqd  96(%rsi), %ymm3, %ymm3
    vmovmskps %ymm0, %r8d
    vmovmskps %ymm1, %r9d
    vmovmskps %ymm2, %r10d
    vmovmskps %ymm3, %r11d
    xorl      $0xff, %r8d
    xorl      $0xff, %r9d
    xorl      $0xff, %r10d
    xorl      $0xff, %r11d
    movb      %r8b,  0(%rcx)
    movb      %r9b,  1(%rcx)
    movb      %r10b, 2(%rcx)
    movb      %r11b, 3(%rcx)
    shll      $8, %r9d
    orl       %r9d, %r8d
    shll      $16, %r10d
    orl       %r10d, %r8d
    shll      $24, %r11d
    orl       %r11d, %r8d
    popcntl   %r8d, %r8d
    addq      %r8, %rax
    addq      $128, %rdi
    addq      $128, %rsi
    addq      $4, %rcx
    subq      $32, %rdx
    cmpq      $32, %rdx
    jae       .Ldiff_loop32
    jmp       .Ldiff_check8

.p2align 4
.Ldiff_loop32_nomask:
    vmovdqu    0(%rdi), %ymm0
    vmovdqu   32(%rdi), %ymm1
    vmovdqu   64(%rdi), %ymm2
    vmovdqu   96(%rdi), %ymm3
    vpcmpeqd   0(%rsi), %ymm0, %ymm0
    vpcmpeqd  32(%rsi), %ymm1, %ymm1
    vpcmpeqd  64(%rsi), %ymm2, %ymm2
    vpcmpeqd  96(%rsi), %ymm3, %ymm3
    vmovmskps %ymm0, %r8d
    vmovmskps %ymm1, %r9d
    vmovmskps %ymm2, %r10d
    vmovmskps %ymm3, %r11d
    xorl      $0xff, %r8d
    xorl      $0xff, %r9d
    xorl      $0xff, %r10d
    xorl      $0xff, %r11d
    shll      $8, %r9d
    orl       %r9d, %r8d
    shll      $16, %r10d
    orl       %r10d, %r8d
    shll      $24, %r11d
    orl       %r11d, %r8d
    popcntl   %r8d, %r8d
    addq      %r8, %rax
    addq      $128, %rdi
    addq      $128, %rsi
    subq      $32, %rdx
    cmpq      $32, %rdx
    jae       .Ldiff_loop32_nomask

.Ldiff_check8:
    cmpq $8, %rdx
    jb   .Ldiff_vzero

.p2align 4
.Ldiff_loop8:
    vmovdqu   (%rdi), %ymm0
    vpcmpeqd  (%rsi), %ymm0, %ymm0
    vmovmskps %ymm0, %r8d
    xorl      $0xff, %r8d
    testq     %rcx, %rcx
    jz        .Ldiff_loop8_nostore
    movb      %r8b, (%rcx)
    incq      %rcx
.Ldiff_loop8_nostore:
    popcntl   %r8d, %r8d
    addq      %r8, %rax
    addq      $32, %rdi
    addq      $32, %rsi
    subq      $8, %rdx
    cmpq      $8, %rdx
    jae       .Ldiff_loop8

.Ldiff_vzero:
    vzeroupper

.Ldiff_tail:
    testq %rdx, %rdx
    jz    .Ldiff_ret
    xorl  %r8d, %r8d            /* partial mask byte */
    xorl  %r9d, %r9d            /* bit index 0..6 */

.p2align 4
.Ldiff_tail_loop:
    movl  (%rdi), %r10d
    cmpl  (%rsi), %r10d
    je    .Ldiff_tail_eq
    btsl  %r9d, %r8d
    incq  %rax
.Ldiff_tail_eq:
    addq  $4, %rdi
    addq  $4, %rsi
    incl  %r9d
    decq  %rdx
    jnz   .Ldiff_tail_loop

    testq %rcx, %rcx
    jz    .Ldiff_ret
    movb  %r8b, (%rcx)

.Ldiff_ret:
    ret
.size kn_srv_diff_u32_mask_avx2, .-kn_srv_diff_u32_mask_avx2

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
