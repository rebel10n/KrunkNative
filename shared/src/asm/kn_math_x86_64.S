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

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
