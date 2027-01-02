/*
 * GNU GAS x86-64 AVX2 / FMA / SSE4.2 math and framing kernels (AT&T syntax).
 * System V AMD64 ABI. Non-executable stack.
 */
#if defined(__x86_64__)

.text

/*
 * void kn_mat4_mul_avx2(float out[16], const float a[16], const float b[16])
 *   %rdi = out, %rsi = a, %rdx = b
 * Row-major multiply matching shared.h:mat4x4: out = a * b.
 * All 4 output rows are accumulated in xmm4..xmm7 before storing, so aliasing
 * between out, a, and b is safe.
 */
.p2align 4
.globl kn_mat4_mul_avx2
.type kn_mat4_mul_avx2, @function
kn_mat4_mul_avx2:
    vmovups   0(%rdx), %xmm0
    vmovups  16(%rdx), %xmm1
    vmovups  32(%rdx), %xmm2
    vmovups  48(%rdx), %xmm3

    /* Row 0 */
    vbroadcastss   0(%rsi), %xmm4
    vmulps        %xmm0, %xmm4, %xmm4
    vbroadcastss   4(%rsi), %xmm8
    vfmadd231ps   %xmm1, %xmm8, %xmm4
    vbroadcastss   8(%rsi), %xmm9
    vfmadd231ps   %xmm2, %xmm9, %xmm4
    vbroadcastss  12(%rsi), %xmm10
    vfmadd231ps   %xmm3, %xmm10, %xmm4

    /* Row 1 */
    vbroadcastss  16(%rsi), %xmm5
    vmulps        %xmm0, %xmm5, %xmm5
    vbroadcastss  20(%rsi), %xmm8
    vfmadd231ps   %xmm1, %xmm8, %xmm5
    vbroadcastss  24(%rsi), %xmm9
    vfmadd231ps   %xmm2, %xmm9, %xmm5
    vbroadcastss  28(%rsi), %xmm10
    vfmadd231ps   %xmm3, %xmm10, %xmm5

    /* Row 2 */
    vbroadcastss  32(%rsi), %xmm6
    vmulps        %xmm0, %xmm6, %xmm6
    vbroadcastss  36(%rsi), %xmm8
    vfmadd231ps   %xmm1, %xmm8, %xmm6
    vbroadcastss  40(%rsi), %xmm9
    vfmadd231ps   %xmm2, %xmm9, %xmm6
    vbroadcastss  44(%rsi), %xmm10
    vfmadd231ps   %xmm3, %xmm10, %xmm6

    /* Row 3 */
    vbroadcastss  48(%rsi), %xmm7
    vmulps        %xmm0, %xmm7, %xmm7
    vbroadcastss  52(%rsi), %xmm8
    vfmadd231ps   %xmm1, %xmm8, %xmm7
    vbroadcastss  56(%rsi), %xmm9
    vfmadd231ps   %xmm2, %xmm9, %xmm7
    vbroadcastss  60(%rsi), %xmm10
    vfmadd231ps   %xmm3, %xmm10, %xmm7

    vmovups %xmm4,  0(%rdi)
    vmovups %xmm5, 16(%rdi)
    vmovups %xmm6, 32(%rdi)
    vmovups %xmm7, 48(%rdi)
    ret
.size kn_mat4_mul_avx2, .-kn_mat4_mul_avx2

/*
 * uint32_t kn_ray_aabb4_avx2(
 *     const float origin[3],   %rdi
 *     const float inv_dir[3],  %rsi
 *     const float minx[4],     %rdx
 *     const float miny[4],     %rcx
 *     const float minz[4],     %r8
 *     const float maxx[4],     %r9
 *     const float maxy[4],     8(%rsp)
 *     const float maxz[4],     16(%rsp)
 *     float t_max,             %xmm0
 *     float out_tmin[4])       24(%rsp)
 *
 * All three axes compute (min - o) * inv in parallel on independent XMM
 * registers (no cross-lane insert/extract or vzeroupper transition penalty).
 * AT&T vminps/vmaxps return the 1st operand on NaN, matching the scalar
 * ternary comparisons when tmin/tmax are placed as the 1st operand.
 */
.p2align 4
.globl kn_ray_aabb4_avx2
.type kn_ray_aabb4_avx2, @function
kn_ray_aabb4_avx2:
    movq  8(%rsp), %r10          /* maxy */
    movq 16(%rsp), %r11          /* maxz */

    vxorps       %xmm1, %xmm1, %xmm1         /* tmin = {0,0,0,0} */
    vshufps      $0x00, %xmm0, %xmm0, %xmm2  /* tmax = {t_max,...} */

    vbroadcastss 0(%rdi), %xmm3
    vbroadcastss 0(%rsi), %xmm4
    vbroadcastss 4(%rdi), %xmm5
    vbroadcastss 4(%rsi), %xmm6
    vbroadcastss 8(%rdi), %xmm7
    vbroadcastss 8(%rsi), %xmm8

    /* Parallel X/Y/Z slab distances (eliminates serial axis stalls). */
    vmovups      (%rdx), %xmm9
    vmovups      (%r9),  %xmm10
    vmovups      (%rcx), %xmm11
    vmovups      (%r10), %xmm12
    vmovups      (%r8),  %xmm13
    vmovups      (%r11), %xmm14

    vsubps       %xmm3, %xmm9,  %xmm9
    vsubps       %xmm3, %xmm10, %xmm10
    vsubps       %xmm5, %xmm11, %xmm11
    vsubps       %xmm5, %xmm12, %xmm12
    vsubps       %xmm7, %xmm13, %xmm13
    vsubps       %xmm7, %xmm14, %xmm14

    vmulps       %xmm4, %xmm9,  %xmm9
    vmulps       %xmm4, %xmm10, %xmm10
    vmulps       %xmm6, %xmm11, %xmm11
    vmulps       %xmm6, %xmm12, %xmm12
    vmulps       %xmm8, %xmm13, %xmm13
    vmulps       %xmm8, %xmm14, %xmm14

    vminps       %xmm10, %xmm9, %xmm3
    vmaxps       %xmm10, %xmm9, %xmm4
    vmaxps       %xmm1,  %xmm3, %xmm1
    vminps       %xmm2,  %xmm4, %xmm2

    vminps       %xmm12, %xmm11, %xmm5
    vmaxps       %xmm12, %xmm11, %xmm6
    vmaxps       %xmm1,  %xmm5,  %xmm1
    vminps       %xmm2,  %xmm6,  %xmm2

    vminps       %xmm14, %xmm13, %xmm7
    vmaxps       %xmm14, %xmm13, %xmm8
    vmaxps       %xmm1,  %xmm7,  %xmm1
    vminps       %xmm2,  %xmm8,  %xmm2

    movq 24(%rsp), %r10          /* out_tmin */
    testq %r10, %r10
    jz .Lray_no_store
    vmovups %xmm1, (%r10)
.Lray_no_store:
    vcmpleps  %xmm2, %xmm1, %xmm0
    vmovmskps %xmm0, %eax
    ret
.size kn_ray_aabb4_avx2, .-kn_ray_aabb4_avx2

/*
 * uint32_t kn_crc32c_sse42(uint32_t seed, const uint8_t *data, size_t len)
 *   %edi = seed, %rsi = data, %rdx = len
 * Castagnoli CRC32C using hardware SSE4.2 crc32q (8-byte loop) + crc32b tail.
 */
.p2align 4
.globl kn_crc32c_sse42
.type kn_crc32c_sse42, @function
kn_crc32c_sse42:
    movl  %edi, %eax
    notl  %eax                   /* zero-extends %rax upper 32 bits */
    testq %rdx, %rdx
    jz .Lcrc_done
    testq %rsi, %rsi
    jz .Lcrc_done

    cmpq  $8, %rdx
    jb .Lcrc_tail

.p2align 4
.Lcrc_qloop:
    crc32q (%rsi), %rax
    addq   $8, %rsi
    subq   $8, %rdx
    cmpq   $8, %rdx
    jae .Lcrc_qloop

.Lcrc_tail:
    testq %rdx, %rdx
    jz .Lcrc_done

.p2align 4
.Lcrc_bloop:
    crc32b (%rsi), %eax
    incq   %rsi
    decq   %rdx
    jnz .Lcrc_bloop

.Lcrc_done:
    notl %eax
    ret
.size kn_crc32c_sse42, .-kn_crc32c_sse42

/*
 * void kn_ws_unmask_avx2(uint8_t *buf, size_t len, uint32_t mask)
 *   %rdi = buf, %rsi = len, %edx = mask
 * In-place RFC 6455 XOR unmask using 256-bit AVX2 vpxor (32-byte loop + tail).
 */
.p2align 4
.globl kn_ws_unmask_avx2
.type kn_ws_unmask_avx2, @function
kn_ws_unmask_avx2:
    testq %rsi, %rsi
    jz .Lws_ret
    testq %rdi, %rdi
    jz .Lws_ret

    cmpq $32, %rsi
    jb .Lws_tail4

    vmovd        %edx, %xmm0
    vpbroadcastd %xmm0, %ymm0

    cmpq $128, %rsi
    jb .Lws_loop32

.p2align 4
.Lws_loop128:
    vpxor    0(%rdi), %ymm0, %ymm1
    vpxor   32(%rdi), %ymm0, %ymm2
    vpxor   64(%rdi), %ymm0, %ymm3
    vpxor   96(%rdi), %ymm0, %ymm4
    vmovdqu %ymm1,  0(%rdi)
    vmovdqu %ymm2, 32(%rdi)
    vmovdqu %ymm3, 64(%rdi)
    vmovdqu %ymm4, 96(%rdi)
    addq    $128, %rdi
    subq    $128, %rsi
    cmpq    $128, %rsi
    jae .Lws_loop128

    cmpq $32, %rsi
    jb .Lws_vzero

.p2align 4
.Lws_loop32:
    vpxor   (%rdi), %ymm0, %ymm1
    vmovdqu %ymm1, (%rdi)
    addq    $32, %rdi
    subq    $32, %rsi
    cmpq    $32, %rsi
    jae .Lws_loop32

.Lws_vzero:
    vzeroupper

.Lws_tail4:
    cmpq $4, %rsi
    jb .Lws_tail1

.p2align 4
.Lws_loop4:
    xorl %edx, (%rdi)
    addq $4, %rdi
    subq $4, %rsi
    cmpq $4, %rsi
    jae .Lws_loop4

.Lws_tail1:
    testq %rsi, %rsi
    jz .Lws_ret

.p2align 4
.Lws_loop1:
    xorb %dl, (%rdi)
    rorl $8, %edx
    incq %rdi
    decq %rsi
    jnz .Lws_loop1

.Lws_ret:
    ret
.size kn_ws_unmask_avx2, .-kn_ws_unmask_avx2

/*
 * void kn_quat_mul4_avx2(
 *     float ox[4], float oy[4], float oz[4], float ow[4],
 *     const float ax[4], const float ay[4], const float az[4], const float aw[4],
 *     const float bx[4], const float by[4], const float bz[4], const float bw[4])
 *   %rdi=ox, %rsi=oy, %rdx=oz, %rcx=ow
 *   %r8=ax,  %r9=ay,  8(%rsp)=az,  16(%rsp)=aw
 *   24(%rsp)=bx, 32(%rsp)=by, 40(%rsp)=bz, 48(%rsp)=bw
 *
 * 4-wide SoA Hamilton product in (x, y, z, w) layout using XMM AVX2/FMA
 * (no YMM transition penalty). All inputs are loaded before storing, so
 * aliasing between output and input arrays is safe.
 */
.p2align 4
.globl kn_quat_mul4_avx2
.type kn_quat_mul4_avx2, @function
kn_quat_mul4_avx2:
    movq  8(%rsp), %r10          /* az */
    movq 16(%rsp), %r11          /* aw */
    movq 24(%rsp), %rax          /* bx */

    vmovups (%r8),  %xmm0        /* ax */
    vmovups (%r9),  %xmm1        /* ay */
    vmovups (%r10), %xmm2        /* az */
    vmovups (%r11), %xmm3        /* aw */

    movq 32(%rsp), %r10          /* by */
    movq 40(%rsp), %r11          /* bz */
    vmovups (%rax), %xmm4        /* bx */
    movq 48(%rsp), %rax          /* bw */

    vmovups (%r10), %xmm5        /* by */
    vmovups (%r11), %xmm6        /* bz */
    vmovups (%rax), %xmm7        /* bw */

    /* ox = ax*bw + aw*bx + ay*bz - az*by */
    vmulps       %xmm7, %xmm0, %xmm8
    vfmadd231ps  %xmm4, %xmm3, %xmm8
    vfmadd231ps  %xmm6, %xmm1, %xmm8
    vfnmadd231ps %xmm5, %xmm2, %xmm8

    /* oy = ay*bw + aw*by + az*bx - ax*bz */
    vmulps       %xmm7, %xmm1, %xmm9
    vfmadd231ps  %xmm5, %xmm3, %xmm9
    vfmadd231ps  %xmm4, %xmm2, %xmm9
    vfnmadd231ps %xmm6, %xmm0, %xmm9

    /* oz = az*bw + aw*bz + ax*by - ay*bx */
    vmulps       %xmm7, %xmm2, %xmm10
    vfmadd231ps  %xmm6, %xmm3, %xmm10
    vfmadd231ps  %xmm5, %xmm0, %xmm10
    vfnmadd231ps %xmm4, %xmm1, %xmm10

    /* ow = aw*bw - ax*bx - ay*by - az*bz */
    vmulps       %xmm7, %xmm3, %xmm11
    vfnmadd231ps %xmm4, %xmm0, %xmm11
    vfnmadd231ps %xmm5, %xmm1, %xmm11
    vfnmadd231ps %xmm6, %xmm2, %xmm11

    vmovups %xmm8,  (%rdi)
    vmovups %xmm9,  (%rsi)
    vmovups %xmm10, (%rdx)
    vmovups %xmm11, (%rcx)
    ret
.size kn_quat_mul4_avx2, .-kn_quat_mul4_avx2

/*
 * uint32_t kn_vec3_dot_norm4_avx2(
 *     const float ax[4],   %rdi
 *     const float ay[4],   %rsi
 *     const float az[4],   %rdx
 *     const float bx[4],   %rcx
 *     const float by[4],   %r8
 *     const float bz[4],   %r9
 *     float out_dot[4],    8(%rsp)
 *     float nx[4],         16(%rsp)
 *     float ny[4],         24(%rsp)
 *     float nz[4])         32(%rsp)
 *
 * 4-wide SoA dot product (a . b) and normalization of a with zero-length and
 * non-finite guard. Returns a 4-bit mask where bit i is 1 if 0 < len(a[i]) < +Inf.
 * Uses 128-bit VEX XMM encoding to avoid vzeroupper transition penalties.
 */
.section .rodata
.p2align 4
.Ldn_inf:      .long 0x7f800000
.Ldn_min_nr:   .long 0x03800000 /* 2^-120 */
.Ldn_max_nr:   .long 0x7b800000 /* 2^120 */
.Ldn_half:     .long 0x3f000000 /* 0.5f */
.Ldn_one_half: .long 0x3fc00000 /* 1.5f */
.Ldn_one:      .long 0x3f800000 /* 1.0f */
.text

.p2align 4
.globl kn_vec3_dot_norm4_avx2
.type kn_vec3_dot_norm4_avx2, @function
kn_vec3_dot_norm4_avx2:
    vmovups (%rdi), %xmm0          /* ax */
    vmovups (%rsi), %xmm1          /* ay */
    vmovups (%rdx), %xmm2          /* az */

    vmulps      %xmm0, %xmm0, %xmm3
    vfmadd231ps %xmm1, %xmm1, %xmm3
    vfmadd231ps %xmm2, %xmm2, %xmm3 /* len2 */

    movq  8(%rsp), %r10            /* out_dot */
    testq %r10, %r10
    jz    .Ldn_no_dot

    vmovups     (%rcx), %xmm4      /* bx */
    vmovups     (%r8),  %xmm5      /* by */
    vmovups     (%r9),  %xmm6      /* bz */
    vmulps      %xmm0, %xmm4, %xmm4
    vfmadd231ps %xmm1, %xmm5, %xmm4
    vfmadd231ps %xmm2, %xmm6, %xmm4
    vmovups     %xmm4, (%r10)

.Ldn_no_dot:
    vxorps       %xmm4, %xmm4, %xmm4
    vbroadcastss .Ldn_inf(%rip), %xmm5

    /* AT&T vcmpltps src2, src1, dst checks (src1 < src2); NaN yields 0. */
    vcmpltps    %xmm3, %xmm4, %xmm6 /* 0.0f < len2 */
    vcmpltps    %xmm5, %xmm3, %xmm7 /* len2 < +Inf */
    vandps      %xmm7, %xmm6, %xmm6 /* valid mask */

    vmovmskps   %xmm6, %eax

    movq  16(%rsp), %r10           /* nx */
    movq  24(%rsp), %r11           /* ny */
    movq  32(%rsp), %rcx           /* nz */
    testq %r10, %r10
    jz    .Ldn_ret
    testq %r11, %r11
    jz    .Ldn_ret
    testq %rcx, %rcx
    jz    .Ldn_ret

    /* Fast path: vrsqrtps + 1 Newton-Raphson step (~22-23 bit accuracy).
     * Jump to exact vsqrtps+vdivps if any valid lane is outside [2^-120, 2^120]. */
    vbroadcastss .Ldn_min_nr(%rip), %xmm4
    vbroadcastss .Ldn_max_nr(%rip), %xmm5
    vcmpleps     %xmm3, %xmm4, %xmm4 /* 2^-120 <= len2 */
    vcmpleps     %xmm5, %xmm3, %xmm5 /* len2 <= 2^120 */
    vandps       %xmm5, %xmm4, %xmm4
    vandnps      %xmm6, %xmm4, %xmm4 /* valid && !safe_nr */
    vptest       %xmm4, %xmm4
    jnz          .Ldn_exact

    /* r = r * (1.5 - 0.5 * len2 * r * r) */
    vrsqrtps     %xmm3, %xmm7       /* r0 */
    vbroadcastss .Ldn_half(%rip), %xmm4
    vbroadcastss .Ldn_one_half(%rip), %xmm5
    vmulps       %xmm4, %xmm3, %xmm3 /* 0.5 * len2 */
    vmulps       %xmm7, %xmm7, %xmm4 /* r0 * r0 */
    vfnmadd231ps %xmm3, %xmm4, %xmm5 /* 1.5 - 0.5 * len2 * r0^2 */
    vmulps       %xmm5, %xmm7, %xmm7 /* inv = r1 */
    jmp          .Ldn_apply

.Ldn_exact:
    vsqrtps      %xmm3, %xmm3       /* len */
    vbroadcastss .Ldn_one(%rip), %xmm7
    vdivps       %xmm3, %xmm7, %xmm7

.Ldn_apply:
    vandps      %xmm6, %xmm7, %xmm7
    vmulps      %xmm7, %xmm0, %xmm0
    vmulps      %xmm7, %xmm1, %xmm1
    vmulps      %xmm7, %xmm2, %xmm2

    vandps      %xmm6, %xmm0, %xmm0
    vandps      %xmm6, %xmm1, %xmm1
    vandps      %xmm6, %xmm2, %xmm2

    vmovups     %xmm0, (%r10)
    vmovups     %xmm1, (%r11)
    vmovups     %xmm2, (%rcx)

.Ldn_ret:
    ret
.size kn_vec3_dot_norm4_avx2, .-kn_vec3_dot_norm4_avx2

/*
 * int kn_mat4_invert_avx2(float out[16], const float m[16])
 *   %rdi = out, %rsi = m
 * 2x2 block Cramer/cofactor 4x4 matrix inverse using 128-bit VEX AVX2/FMA
 * (no YMM transition penalty). Returns 1 if invertible, 0 if singular
 * (|det| < 1e-12f or non-finite). Safe when out == m; leaves out untouched
 * when singular.
 */
.section .rodata
.p2align 4
.Linv_eps:      .long 0x2b8cbccc /* 1e-12f */
.Linv_abs_mask: .long 0x7fffffff
.Linv_inf:      .long 0x7f800000
.Linv_one:      .long 0x3f800000
.p2align 4
.Linv_sign_adj: .long 0x00000000, 0x80000000, 0x80000000, 0x00000000
.text

.p2align 4
.globl kn_mat4_invert_avx2
.type kn_mat4_invert_avx2, @function
kn_mat4_invert_avx2:
    vmovups   0(%rsi), %xmm12       /* r0 */
    vmovups  16(%rsi), %xmm13       /* r1 */
    vmovups  32(%rsi), %xmm14       /* r2 */
    vmovups  48(%rsi), %xmm15       /* r3 */

    /* Extract 2x2 blocks A, B, C, D */
    vshufps  $0x44, %xmm13, %xmm12, %xmm0 /* A = [m00, m01, m10, m11] */
    vshufps  $0xEE, %xmm13, %xmm12, %xmm1 /* B = [m02, m03, m12, m13] */
    vshufps  $0x44, %xmm15, %xmm14, %xmm2 /* C = [m20, m21, m30, m31] */
    vshufps  $0xEE, %xmm15, %xmm14, %xmm3 /* D = [m22, m23, m32, m33] */

    /* det_sub = [|A|, |B|, |C|, |D|] */
    vshufps  $0x88, %xmm14, %xmm12, %xmm4 /* [A0, B0, C0, D0] */
    vshufps  $0xDD, %xmm15, %xmm13, %xmm5 /* [A3, B3, C3, D3] */
    vshufps  $0xDD, %xmm14, %xmm12, %xmm6 /* [A1, B1, C1, D1] */
    vshufps  $0x88, %xmm15, %xmm13, %xmm7 /* [A2, B2, C2, D2] */
    vmulps   %xmm5, %xmm4, %xmm4
    vfnmadd231ps %xmm7, %xmm6, %xmm4      /* xmm4 = det_sub */

    /* AB = adj(A) * B */
    vshufps  $0x0F, %xmm0, %xmm0, %xmm11  /* [A3, A3, A0, A0] */
    vshufps  $0xA5, %xmm0, %xmm0, %xmm12  /* [A1, A1, A2, A2] */
    vshufps  $0x4E, %xmm1, %xmm1, %xmm13  /* [B2, B3, B0, B1] */
    vmulps   %xmm1, %xmm11, %xmm5
    vfnmadd231ps %xmm13, %xmm12, %xmm5    /* xmm5 = AB */

    /* DC = adj(D) * C */
    vshufps  $0x0F, %xmm3, %xmm3, %xmm11  /* [D3, D3, D0, D0] */
    vshufps  $0xA5, %xmm3, %xmm3, %xmm12  /* [D1, D1, D2, D2] */
    vshufps  $0x4E, %xmm2, %xmm2, %xmm13  /* [C2, C3, C0, C1] */
    vmulps   %xmm2, %xmm11, %xmm6
    vfnmadd231ps %xmm13, %xmm12, %xmm6    /* xmm6 = DC */

    /* X = |D| * A - B * DC */
    vshufps  $0xFF, %xmm4, %xmm4, %xmm11  /* |D| */
    vmulps   %xmm0, %xmm11, %xmm7
    vmovsldup %xmm1, %xmm12               /* [B0, B0, B2, B2] */
    vmovshdup %xmm1, %xmm13               /* [B1, B1, B3, B3] */
    vshufps  $0x44, %xmm6, %xmm6, %xmm14  /* [DC0, DC1, DC0, DC1] */
    vshufps  $0xEE, %xmm6, %xmm6, %xmm15  /* [DC2, DC3, DC2, DC3] */
    vfnmadd231ps %xmm14, %xmm12, %xmm7
    vfnmadd231ps %xmm15, %xmm13, %xmm7    /* xmm7 = X */

    /* W = |A| * D - C * AB */
    vshufps  $0x00, %xmm4, %xmm4, %xmm11  /* |A| */
    vmulps   %xmm3, %xmm11, %xmm8
    vmovsldup %xmm2, %xmm12               /* [C0, C0, C2, C2] */
    vmovshdup %xmm2, %xmm13               /* [C1, C1, C3, C3] */
    vshufps  $0x44, %xmm5, %xmm5, %xmm14  /* [AB0, AB1, AB0, AB1] */
    vshufps  $0xEE, %xmm5, %xmm5, %xmm15  /* [AB2, AB3, AB2, AB3] */
    vfnmadd231ps %xmm14, %xmm12, %xmm8
    vfnmadd231ps %xmm15, %xmm13, %xmm8    /* xmm8 = W */

    /* Y = |B| * C - D * adj(AB) */
    vshufps  $0x55, %xmm4, %xmm4, %xmm11  /* |B| */
    vmulps   %xmm2, %xmm11, %xmm9
    vshufps  $0x33, %xmm5, %xmm5, %xmm12  /* [AB3, AB0, AB3, AB0] */
    vshufps  $0x66, %xmm5, %xmm5, %xmm13  /* [AB2, AB1, AB2, AB1] */
    vshufps  $0xB1, %xmm3, %xmm3, %xmm14  /* [D1, D0, D3, D2] */
    vfnmadd231ps %xmm12, %xmm3, %xmm9     /* |B|*C - D * AB_3030 */
    vfmadd231ps  %xmm13, %xmm14, %xmm9    /* + D_1032 * AB_2121 */

    /* Z = |C| * B - A * adj(DC) */
    vshufps  $0xAA, %xmm4, %xmm4, %xmm11  /* |C| */
    vmulps   %xmm1, %xmm11, %xmm10
    vshufps  $0x33, %xmm6, %xmm6, %xmm12  /* [DC3, DC0, DC3, DC0] */
    vshufps  $0x66, %xmm6, %xmm6, %xmm13  /* [DC2, DC1, DC2, DC1] */
    vshufps  $0xB1, %xmm0, %xmm0, %xmm14  /* [A1, A0, A3, A2] */
    vfnmadd231ps %xmm12, %xmm0, %xmm10    /* |C|*B - A * DC_3030 */
    vfmadd231ps  %xmm13, %xmm14, %xmm10   /* + A_1032 * DC_2121 */

    /* det = |A|*|D| + |B|*|C| - tr(AB * DC) */
    vshufps  $0xD8, %xmm6, %xmm6, %xmm11  /* [DC0, DC2, DC1, DC3] */
    vmulps   %xmm11, %xmm5, %xmm11
    vhaddps  %xmm11, %xmm11, %xmm11
    vhaddps  %xmm11, %xmm11, %xmm11       /* tr(AB * DC) in lane 0 */

    vshufps  $0x00, %xmm4, %xmm4, %xmm12  /* |A| */
    vshufps  $0xFF, %xmm4, %xmm4, %xmm13  /* |D| */
    vshufps  $0x55, %xmm4, %xmm4, %xmm14  /* |B| */
    vshufps  $0xAA, %xmm4, %xmm4, %xmm15  /* |C| */
    vmulss   %xmm13, %xmm12, %xmm12       /* |A|*|D| */
    vfmadd231ss %xmm15, %xmm14, %xmm12    /* |A|*|D| + |B|*|C| */
    vsubss   %xmm11, %xmm12, %xmm12       /* det */

    /* Reject singular (|det| < 1e-12f) or non-finite (|det| >= +Inf or NaN). */
    vbroadcastss .Linv_abs_mask(%rip), %xmm13
    vandps   %xmm13, %xmm12, %xmm13
    vucomiss .Linv_eps(%rip), %xmm13
    jb       .Linv_singular
    jp       .Linv_singular
    vucomiss .Linv_inf(%rip), %xmm13
    jae      .Linv_singular

    vmovss   .Linv_one(%rip), %xmm14
    vdivss   %xmm12, %xmm14, %xmm14       /* 1.0f / det */
    vshufps  $0x00, %xmm14, %xmm14, %xmm14
    vxorps   .Linv_sign_adj(%rip), %xmm14, %xmm14 /* [+inv, -inv, -inv, +inv] */

    /* Apply adjugate permutation [3, 1, 2, 0] and scale by [+inv, -inv, -inv, +inv]. */
    vshufps  $0x27, %xmm7,  %xmm7,  %xmm7
    vshufps  $0x27, %xmm9,  %xmm9,  %xmm9
    vshufps  $0x27, %xmm10, %xmm10, %xmm10
    vshufps  $0x27, %xmm8,  %xmm8,  %xmm8

    vmulps   %xmm14, %xmm7,  %xmm7        /* P */
    vmulps   %xmm14, %xmm9,  %xmm9        /* Q */
    vmulps   %xmm14, %xmm10, %xmm10       /* R */
    vmulps   %xmm14, %xmm8,  %xmm8        /* S */

    vshufps  $0x44, %xmm9,  %xmm7,  %xmm0 /* out row 0 */
    vshufps  $0xEE, %xmm9,  %xmm7,  %xmm1 /* out row 1 */
    vshufps  $0x44, %xmm8,  %xmm10, %xmm2 /* out row 2 */
    vshufps  $0xEE, %xmm8,  %xmm10, %xmm3 /* out row 3 */

    vmovups  %xmm0,  0(%rdi)
    vmovups  %xmm1, 16(%rdi)
    vmovups  %xmm2, 32(%rdi)
    vmovups  %xmm3, 48(%rdi)
    movl     $1, %eax
    ret

.Linv_singular:
    xorl     %eax, %eax
    ret
.size kn_mat4_invert_avx2, .-kn_mat4_invert_avx2

/*
 * void kn_vec3_lerp_batch_avx2(
 *     float *out_xyz,      %rdi
 *     const float *a_xyz,  %rsi
 *     const float *b_xyz,  %rdx
 *     float t,             %xmm0
 *     size_t count)        %rcx
 *
 * Computes out_xyz[i] = a_xyz[i] + (b_xyz[i] - a_xyz[i]) * t for 3*count floats.
 * 8-wide YMM (2x unrolled 16-float + 8-float) + 4-wide XMM + scalar tail.
 * Aliasing-safe when out_xyz == a_xyz or out_xyz == b_xyz.
 */
.p2align 4
.globl kn_vec3_lerp_batch_avx2
.type kn_vec3_lerp_batch_avx2, @function
kn_vec3_lerp_batch_avx2:
    testq %rdi, %rdi
    jz    .Llerp_ret
    testq %rsi, %rsi
    jz    .Llerp_ret
    testq %rdx, %rdx
    jz    .Llerp_ret
    testq %rcx, %rcx
    jz    .Llerp_ret

    leaq  (%rcx, %rcx, 2), %rcx     /* n = count * 3 floats */

    cmpq  $8, %rcx
    jb    .Llerp_xmm_setup

    vbroadcastss %xmm0, %ymm0

    cmpq  $16, %rcx
    jb    .Llerp_loop8

.p2align 4
.Llerp_loop16:
    vmovups       0(%rsi), %ymm1
    vmovups       0(%rdx), %ymm2
    vmovups      32(%rsi), %ymm3
    vmovups      32(%rdx), %ymm4
    vsubps       %ymm1, %ymm2, %ymm2
    vsubps       %ymm3, %ymm4, %ymm4
    vfmadd231ps  %ymm0, %ymm2, %ymm1
    vfmadd231ps  %ymm0, %ymm4, %ymm3
    vmovups      %ymm1,  0(%rdi)
    vmovups      %ymm3, 32(%rdi)
    addq         $64, %rsi
    addq         $64, %rdx
    addq         $64, %rdi
    subq         $16, %rcx
    cmpq         $16, %rcx
    jae          .Llerp_loop16

    cmpq  $8, %rcx
    jb    .Llerp_vzero

.p2align 4
.Llerp_loop8:
    vmovups      (%rsi), %ymm1
    vmovups      (%rdx), %ymm2
    vsubps       %ymm1, %ymm2, %ymm2
    vfmadd231ps  %ymm0, %ymm2, %ymm1
    vmovups      %ymm1, (%rdi)
    addq         $32, %rsi
    addq         $32, %rdx
    addq         $32, %rdi
    subq         $8, %rcx
    cmpq         $8, %rcx
    jae          .Llerp_loop8

.Llerp_vzero:
    vzeroupper
    jmp   .Llerp_tail4

.Llerp_xmm_setup:
    vbroadcastss %xmm0, %xmm0

.Llerp_tail4:
    cmpq  $4, %rcx
    jb    .Llerp_tail1

    vmovups      (%rsi), %xmm1
    vmovups      (%rdx), %xmm2
    vsubps       %xmm1, %xmm2, %xmm2
    vfmadd231ps  %xmm0, %xmm2, %xmm1
    vmovups      %xmm1, (%rdi)
    addq         $16, %rsi
    addq         $16, %rdx
    addq         $16, %rdi
    subq         $4, %rcx

.Llerp_tail1:
    testq %rcx, %rcx
    jz    .Llerp_ret

.p2align 4
.Llerp_loop1:
    vmovss       (%rsi), %xmm1
    vmovss       (%rdx), %xmm2
    vsubss       %xmm1, %xmm2, %xmm2
    vfmadd231ss  %xmm0, %xmm2, %xmm1
    vmovss       %xmm1, (%rdi)
    addq         $4, %rsi
    addq         $4, %rdx
    addq         $4, %rdi
    decq         %rcx
    jnz          .Llerp_loop1

.Llerp_ret:
    ret
.size kn_vec3_lerp_batch_avx2, .-kn_vec3_lerp_batch_avx2

/*
 * void kn_quat_slerp4_avx2(
 *     float ox[4], float oy[4], float oz[4], float ow[4],
 *     const float ax[4], const float ay[4], const float az[4], const float aw[4],
 *     const float bx[4], const float by[4], const float bz[4], const float bw[4],
 *     float t)
 *   %rdi=ox, %rsi=oy, %rdx=oz, %rcx=ow
 *   %r8=ax,  %r9=ay,  8(%rsp)=az,  16(%rsp)=aw
 *   24(%rsp)=bx, 32(%rsp)=by, 40(%rsp)=bz, 48(%rsp)=bw
 *   %xmm0=t
 *
 * 4-wide SoA normalized quaternion slerp using 128-bit VEX AVX2/FMA
 * (no YMM transition penalty, no libm calls).
 * - Zero-length / non-finite input quaternions fall back to identity (0,0,0,1).
 * - Shortest-path dot sign flip when dot < 0.
 * - Linear blend fallback when dot > 0.9995f.
 * - Degree-7 minimax acos(x)/sqrt(1-x) (max err ~2.9e-8 on [0,1]).
 * - Range-reduced degree-9 odd minimax sin(r) (max err ~6.6e-9 on [-pi/2,pi/2]).
 * - Output re-normalized with identity fallback.
 * - Aliasing-safe when output pointers alias a and/or b.
 */
.section .rodata
.p2align 4
.Lsl_zero:      .long 0x00000000
.Lsl_one:       .long 0x3f800000
.Lsl_inf:       .long 0x7f800000
.Lsl_sign:      .long 0x80000000
.Lsl_thresh:    .long 0x3f7fdf3b /* 0.9995f */
.Lsl_inv_pi:    .long 0x3ea2f983 /* 1/pi */
.Lsl_pi_hi:     .long 0x40490fdb /* pi high */
.Lsl_pi_lo:     .long 0xb3bbbd2e /* pi low */
.Lsl_acos7:     .long 0xba9ed32c
.Lsl_acos6:     .long 0x3bd4b6d4
.Lsl_acos5:     .long 0xbc89f63f
.Lsl_acos4:     .long 0x3cfbacf6
.Lsl_acos3:     .long 0xbd4d44a8
.Lsl_acos2:     .long 0x3db6354d
.Lsl_acos1:     .long 0xbe5bbf9e
.Lsl_acos0:     .long 0x3fc90fda
.Lsl_sin4:      .long 0x362ed369
.Lsl_sin3:      .long 0xb94fb66d
.Lsl_sin2:      .long 0x3c088758
.Lsl_sin1:      .long 0xbe2aaaa5
.text

.p2align 4
.globl kn_quat_slerp4_avx2
.type kn_quat_slerp4_avx2, @function
kn_quat_slerp4_avx2:
    /* Load stack args before adjusting %rsp. */
    movq  8(%rsp), %r10          /* az */
    movq 16(%rsp), %r11          /* aw */
    vmovups (%r8),  %xmm1        /* ax */
    vmovups (%r9),  %xmm2        /* ay */
    vmovups (%r10), %xmm3        /* az */
    vmovups (%r11), %xmm4        /* aw */

    movq 24(%rsp), %r8           /* bx */
    movq 32(%rsp), %r9           /* by */
    movq 40(%rsp), %r10          /* bz */
    movq 48(%rsp), %r11          /* bw */
    vmovups (%r8),  %xmm5        /* bx */
    vmovups (%r9),  %xmm6        /* by */
    vmovups (%r10), %xmm7        /* bz */
    vmovups (%r11), %xmm8        /* bw */

    /* Broadcast t into xmm0, stash normalized a and b on stack (152 bytes aligns %rsp to 16B). */
    subq    $152, %rsp
    vshufps $0x00, %xmm0, %xmm0, %xmm0
    vmovaps %xmm0, 128(%rsp)     /* t */

    vxorps       %xmm12, %xmm12, %xmm12
    vbroadcastss .Lsl_one(%rip), %xmm13
    vbroadcastss .Lsl_inf(%rip), %xmm14

    /* Normalize a; invalid (len2 <= 0 or !isfinite) -> (0,0,0,1). */
    vmulps       %xmm1, %xmm1, %xmm9
    vfmadd231ps  %xmm2, %xmm2, %xmm9
    vfmadd231ps  %xmm3, %xmm3, %xmm9
    vfmadd231ps  %xmm4, %xmm4, %xmm9
    vcmpltps     %xmm9, %xmm12, %xmm10   /* 0 < len2 */
    vcmpltps     %xmm14, %xmm9, %xmm11   /* len2 < +inf */
    vandps       %xmm11, %xmm10, %xmm10  /* valid_a */
    vsqrtps      %xmm9, %xmm9
    vdivps       %xmm9, %xmm13, %xmm9    /* 1 / len_a */
    vandps       %xmm10, %xmm9, %xmm9
    vmulps       %xmm9, %xmm1, %xmm1
    vmulps       %xmm9, %xmm2, %xmm2
    vmulps       %xmm9, %xmm3, %xmm3
    vmulps       %xmm9, %xmm4, %xmm4
    vblendvps    %xmm10, %xmm4, %xmm13, %xmm4
    vandps       %xmm10, %xmm1, %xmm1
    vandps       %xmm10, %xmm2, %xmm2
    vandps       %xmm10, %xmm3, %xmm3

    /* Normalize b; invalid -> (0,0,0,1). */
    vmulps       %xmm5, %xmm5, %xmm9
    vfmadd231ps  %xmm6, %xmm6, %xmm9
    vfmadd231ps  %xmm7, %xmm7, %xmm9
    vfmadd231ps  %xmm8, %xmm8, %xmm9
    vcmpltps     %xmm9, %xmm12, %xmm10
    vcmpltps     %xmm14, %xmm9, %xmm11
    vandps       %xmm11, %xmm10, %xmm10  /* valid_b */
    vsqrtps      %xmm9, %xmm9
    vdivps       %xmm9, %xmm13, %xmm9
    vandps       %xmm10, %xmm9, %xmm9
    vmulps       %xmm9, %xmm5, %xmm5
    vmulps       %xmm9, %xmm6, %xmm6
    vmulps       %xmm9, %xmm7, %xmm7
    vmulps       %xmm9, %xmm8, %xmm8
    vblendvps    %xmm10, %xmm8, %xmm13, %xmm8
    vandps       %xmm10, %xmm5, %xmm5
    vandps       %xmm10, %xmm6, %xmm6
    vandps       %xmm10, %xmm7, %xmm7

    /* dot = a . b */
    vmulps       %xmm5, %xmm1, %xmm9
    vfmadd231ps  %xmm6, %xmm2, %xmm9
    vfmadd231ps  %xmm7, %xmm3, %xmm9
    vfmadd231ps  %xmm8, %xmm4, %xmm9

    /* Shortest path: if dot < 0, negate b and dot. */
    vbroadcastss .Lsl_sign(%rip), %xmm11
    vandps       %xmm11, %xmm9, %xmm10   /* sign bit of dot (0x80000000 if dot < 0) */
    vxorps       %xmm10, %xmm9, %xmm9    /* dot = |dot| */
    vxorps       %xmm10, %xmm5, %xmm5
    vxorps       %xmm10, %xmm6, %xmm6
    vxorps       %xmm10, %xmm7, %xmm7
    vxorps       %xmm10, %xmm8, %xmm8

    /* Clamp dot to [0, 1]. */
    vminps       %xmm13, %xmm9, %xmm9
    vmaxps       %xmm12, %xmm9, %xmm9

    /* Save normalized a and sign-flipped normalized b. */
    vmovaps      %xmm1,  0(%rsp)
    vmovaps      %xmm2, 16(%rsp)
    vmovaps      %xmm3, 32(%rsp)
    vmovaps      %xmm4, 48(%rsp)
    vmovaps      %xmm5, 64(%rsp)
    vmovaps      %xmm6, 80(%rsp)
    vmovaps      %xmm7, 96(%rsp)
    vmovaps      %xmm8, 112(%rsp)

    /* linear_mask = (dot > 0.9995f) */
    vbroadcastss .Lsl_thresh(%rip), %xmm10
    vcmpltps     %xmm9, %xmm10, %xmm15   /* 0.9995 < dot */

    /* Clamp safe dot for slerp branch (avoid division by 0 if any lane is linear). */
    vminps       %xmm10, %xmm9, %xmm0    /* safe_dot = min(dot, 0.9995) */

    /* sqrt(1 - safe_dot) and inv_sin_theta = 1 / sqrt(1 - safe_dot^2). */
    vsubps       %xmm0, %xmm13, %xmm1    /* 1 - safe_dot */
    vsqrtps      %xmm1, %xmm2            /* sqrt(1 - safe_dot) */
    vaddps       %xmm0, %xmm13, %xmm3    /* 1 + safe_dot */
    vmulps       %xmm3, %xmm1, %xmm3     /* 1 - safe_dot^2 */
    vsqrtps      %xmm3, %xmm3            /* sin(theta) */
    vdivps       %xmm3, %xmm13, %xmm3    /* inv_sin = 1 / sin(theta) */

    /* Degree-7 Horner polynomial P(safe_dot) for acos(x) / sqrt(1-x). */
    vbroadcastss .Lsl_acos7(%rip), %xmm4
    vbroadcastss .Lsl_acos6(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos5(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos4(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos3(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos2(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos1(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vbroadcastss .Lsl_acos0(%rip), %xmm5
    vfmadd213ps  %xmm5, %xmm0, %xmm4
    vmulps       %xmm4, %xmm2, %xmm0     /* theta = sqrt(1 - safe_dot) * P(safe_dot) */

    /* x0 = (1 - t) * theta, x1 = t * theta */
    vmovaps      128(%rsp), %xmm1        /* t */
    vsubps       %xmm1, %xmm13, %xmm2    /* 1 - t */
    vmulps       %xmm0, %xmm2, %xmm4     /* x0 = (1 - t) * theta */
    vmulps       %xmm0, %xmm1, %xmm5     /* x1 = t * theta */

    /* Range-reduced sin(x0) using Cody-Waite pi_hi/pi_lo and degree-9 odd poly. */
    vbroadcastss .Lsl_inv_pi(%rip), %xmm6
    vbroadcastss .Lsl_pi_hi(%rip), %xmm7
    vbroadcastss .Lsl_pi_lo(%rip), %xmm8
    vbroadcastss .Lsl_sign(%rip), %xmm11

    vmulps       %xmm6, %xmm4, %xmm9
    vroundps     $0x08, %xmm9, %xmm9     /* k = round_nearest_even(x0 / pi) */
    vcvtps2dq    %xmm9, %xmm10
    vpslld       $31, %xmm10, %xmm10     /* sign flip mask if k is odd */
    vfnmadd231ps %xmm7, %xmm9, %xmm4     /* x0 - k*pi_hi */
    vfnmadd231ps %xmm8, %xmm9, %xmm4     /* r = x0 - k*pi_hi - k*pi_lo */
    vxorps       %xmm10, %xmm4, %xmm4    /* r = (k & 1) ? -r : r */
    vmulps       %xmm4, %xmm4, %xmm9     /* r2 */
    vbroadcastss .Lsl_sin4(%rip), %xmm10
    vbroadcastss .Lsl_sin3(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vbroadcastss .Lsl_sin2(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vbroadcastss .Lsl_sin1(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vfmadd213ps  %xmm13, %xmm9, %xmm10
    vmulps       %xmm10, %xmm4, %xmm4    /* sin(x0) */
    vmulps       %xmm3, %xmm4, %xmm4     /* s0 = sin(x0) * inv_sin */

    /* Range-reduced sin(x1). */
    vmulps       %xmm6, %xmm5, %xmm9
    vroundps     $0x08, %xmm9, %xmm9
    vcvtps2dq    %xmm9, %xmm10
    vpslld       $31, %xmm10, %xmm10
    vfnmadd231ps %xmm7, %xmm9, %xmm5
    vfnmadd231ps %xmm8, %xmm9, %xmm5
    vxorps       %xmm10, %xmm5, %xmm5
    vmulps       %xmm5, %xmm5, %xmm9
    vbroadcastss .Lsl_sin4(%rip), %xmm10
    vbroadcastss .Lsl_sin3(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vbroadcastss .Lsl_sin2(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vbroadcastss .Lsl_sin1(%rip), %xmm12
    vfmadd213ps  %xmm12, %xmm9, %xmm10
    vfmadd213ps  %xmm13, %xmm9, %xmm10
    vmulps       %xmm10, %xmm5, %xmm5    /* sin(x1) */
    vmulps       %xmm3, %xmm5, %xmm5     /* s1 = sin(x1) * inv_sin */

    /* Blend linear weights (1-t, t) where dot > 0.9995f. */
    vblendvps    %xmm15, %xmm2, %xmm4, %xmm4 /* s0 */
    vblendvps    %xmm15, %xmm1, %xmm5, %xmm5 /* s1 */

    /* Blend normalized a and b. */
    vmovaps      0(%rsp), %xmm0
    vmulps       %xmm4, %xmm0, %xmm0
    vfmadd231ps  64(%rsp), %xmm5, %xmm0  /* rx */

    vmovaps      16(%rsp), %xmm1
    vmulps       %xmm4, %xmm1, %xmm1
    vfmadd231ps  80(%rsp), %xmm5, %xmm1  /* ry */

    vmovaps      32(%rsp), %xmm2
    vmulps       %xmm4, %xmm2, %xmm2
    vfmadd231ps  96(%rsp), %xmm5, %xmm2  /* rz */

    vmovaps      48(%rsp), %xmm3
    vmulps       %xmm4, %xmm3, %xmm3
    vfmadd231ps  112(%rsp), %xmm5, %xmm3 /* rw */

    /* Re-normalize output; invalid -> identity (0,0,0,1). */
    vxorps       %xmm12, %xmm12, %xmm12
    vmulps       %xmm0, %xmm0, %xmm9
    vfmadd231ps  %xmm1, %xmm1, %xmm9
    vfmadd231ps  %xmm2, %xmm2, %xmm9
    vfmadd231ps  %xmm3, %xmm3, %xmm9
    vcmpltps     %xmm9, %xmm12, %xmm10
    vcmpltps     %xmm14, %xmm9, %xmm11
    vandps       %xmm11, %xmm10, %xmm10
    vsqrtps      %xmm9, %xmm9
    vdivps       %xmm9, %xmm13, %xmm9
    vandps       %xmm10, %xmm9, %xmm9
    vmulps       %xmm9, %xmm0, %xmm0
    vmulps       %xmm9, %xmm1, %xmm1
    vmulps       %xmm9, %xmm2, %xmm2
    vmulps       %xmm9, %xmm3, %xmm3
    vblendvps    %xmm10, %xmm3, %xmm13, %xmm3
    vandps       %xmm10, %xmm0, %xmm0
    vandps       %xmm10, %xmm1, %xmm1
    vandps       %xmm10, %xmm2, %xmm2

    vmovups      %xmm0, (%rdi)
    vmovups      %xmm1, (%rsi)
    vmovups      %xmm2, (%rdx)
    vmovups      %xmm3, (%rcx)

    addq         $152, %rsp
    ret
.size kn_quat_slerp4_avx2, .-kn_quat_slerp4_avx2

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
