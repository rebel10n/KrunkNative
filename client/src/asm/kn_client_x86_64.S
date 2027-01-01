#if defined(__x86_64__) && (defined(__linux__) || defined(__unix__)) && !defined(__EMSCRIPTEN__)

    .text

/*
 * uint32_t kn_frustum_cull_aabb4_avx2(
 *     const float planes[24],  // %rdi
 *     const float minx[4],     // %rsi
 *     const float miny[4],     // %rdx
 *     const float minz[4],     // %rcx
 *     const float maxx[4],     // %r8
 *     const float maxy[4],     // %r9
 *     const float maxz[4])     // 8(%rsp)
 *
 * Evaluates 2 frustum planes at a time across all 4 AABBs in 256-bit YMM lanes.
 * Inside test matches scene_frustum_planes: a*px + b*py + c*pz + d >= 0.0f.
 * Returns 4-bit visibility mask in %eax (bit k = 1 if visible, 0 if culled).
 */
    .globl kn_frustum_cull_aabb4_avx2
    .type  kn_frustum_cull_aabb4_avx2, @function
    .p2align 4
kn_frustum_cull_aabb4_avx2:
    movq    8(%rsp), %r10

    /* Broadcast 4-box SoA bounds into both 128-bit lanes of YMM registers. */
    vbroadcastf128  (%rsi), %ymm0       /* minx */
    vbroadcastf128  (%rdx), %ymm1       /* miny */
    vbroadcastf128  (%rcx), %ymm2       /* minz */
    vbroadcastf128  (%r8),  %ymm3       /* maxx */
    vbroadcastf128  (%r9),  %ymm4       /* maxy */
    vbroadcastf128  (%r10), %ymm5       /* maxz */

    vxorps  %ymm6, %ymm6, %ymm6         /* 0.0f */
    vxorps  %ymm15, %ymm15, %ymm15      /* culled mask accumulator */

    /* Plane pair 0: planes[0] in low lane, planes[1] in high lane. */
    vbroadcastss    0(%rdi),  %xmm7
    vbroadcastss    16(%rdi), %xmm8
    vinsertf128     $1, %xmm8, %ymm7, %ymm7     /* a0, a1 */

    vbroadcastss    4(%rdi),  %xmm8
    vbroadcastss    20(%rdi), %xmm9
    vinsertf128     $1, %xmm9, %ymm8, %ymm8     /* b0, b1 */

    vbroadcastss    8(%rdi),  %xmm9
    vbroadcastss    24(%rdi), %xmm10
    vinsertf128     $1, %xmm10, %ymm9, %ymm9    /* c0, c1 */

    vbroadcastss    12(%rdi), %xmm10
    vbroadcastss    28(%rdi), %xmm11
    vinsertf128     $1, %xmm11, %ymm10, %ymm10  /* d0, d1 */

    /* vblendvps %mask, %src_neg, %src_pos, %dst (sign bit 1 -> min, 0 -> max). */
    vblendvps       %ymm7, %ymm0, %ymm3, %ymm11
    vblendvps       %ymm8, %ymm1, %ymm4, %ymm12
    vblendvps       %ymm9, %ymm2, %ymm5, %ymm13

    vfmadd231ps     %ymm7, %ymm11, %ymm10       /* a*px + d */
    vmulps          %ymm8, %ymm12, %ymm12       /* b*py */
    vfmadd231ps     %ymm9, %ymm13, %ymm12       /* b*py + c*pz */
    vaddps          %ymm12, %ymm10, %ymm10      /* dist */
    vcmpltps        %ymm6, %ymm10, %ymm10       /* dist < 0.0f */
    vorps           %ymm10, %ymm15, %ymm15

    /* Plane pair 1: planes[2] in low lane, planes[3] in high lane. */
    vbroadcastss    32(%rdi), %xmm7
    vbroadcastss    48(%rdi), %xmm8
    vinsertf128     $1, %xmm8, %ymm7, %ymm7

    vbroadcastss    36(%rdi), %xmm8
    vbroadcastss    52(%rdi), %xmm9
    vinsertf128     $1, %xmm9, %ymm8, %ymm8

    vbroadcastss    40(%rdi), %xmm9
    vbroadcastss    56(%rdi), %xmm10
    vinsertf128     $1, %xmm10, %ymm9, %ymm9

    vbroadcastss    44(%rdi), %xmm10
    vbroadcastss    60(%rdi), %xmm11
    vinsertf128     $1, %xmm11, %ymm10, %ymm10

    vblendvps       %ymm7, %ymm0, %ymm3, %ymm11
    vblendvps       %ymm8, %ymm1, %ymm4, %ymm12
    vblendvps       %ymm9, %ymm2, %ymm5, %ymm13

    vfmadd231ps     %ymm7, %ymm11, %ymm10
    vmulps          %ymm8, %ymm12, %ymm12
    vfmadd231ps     %ymm9, %ymm13, %ymm12
    vaddps          %ymm12, %ymm10, %ymm10
    vcmpltps        %ymm6, %ymm10, %ymm10
    vorps           %ymm10, %ymm15, %ymm15

    /* Plane pair 2: planes[4] in low lane, planes[5] in high lane. */
    vbroadcastss    64(%rdi), %xmm7
    vbroadcastss    80(%rdi), %xmm8
    vinsertf128     $1, %xmm8, %ymm7, %ymm7

    vbroadcastss    68(%rdi), %xmm8
    vbroadcastss    84(%rdi), %xmm9
    vinsertf128     $1, %xmm9, %ymm8, %ymm8

    vbroadcastss    72(%rdi), %xmm9
    vbroadcastss    88(%rdi), %xmm10
    vinsertf128     $1, %xmm10, %ymm9, %ymm9

    vbroadcastss    76(%rdi), %xmm10
    vbroadcastss    92(%rdi), %xmm11
    vinsertf128     $1, %xmm11, %ymm10, %ymm10

    vblendvps       %ymm7, %ymm0, %ymm3, %ymm11
    vblendvps       %ymm8, %ymm1, %ymm4, %ymm12
    vblendvps       %ymm9, %ymm2, %ymm5, %ymm13

    vfmadd231ps     %ymm7, %ymm11, %ymm10
    vmulps          %ymm8, %ymm12, %ymm12
    vfmadd231ps     %ymm9, %ymm13, %ymm12
    vaddps          %ymm12, %ymm10, %ymm10
    vcmpltps        %ymm6, %ymm10, %ymm10
    vorps           %ymm10, %ymm15, %ymm15

    /* Collapse both 128-bit lanes and invert culled mask into visible mask. */
    vextractf128    $1, %ymm15, %xmm1
    vorps           %xmm1, %xmm15, %xmm15
    vmovmskps       %xmm15, %eax
    xorl            $0x0f, %eax
    vzeroupper
    ret
    .size kn_frustum_cull_aabb4_avx2, .-kn_frustum_cull_aabb4_avx2


/*
 * void kn_xform_vec4_batch_avx2(
 *     float *out_xyzw,         // %rdi
 *     const float mat[16],     // %rsi (column-major 4x4)
 *     const float *in_xyzw,    // %rdx
 *     size_t count)            // %rcx
 *
 * Transforms count vec4 vertices: out = mat * in.
 * Handles unaligned pointers, arbitrary count, and in-place aliasing.
 */
    .globl kn_xform_vec4_batch_avx2
    .type  kn_xform_vec4_batch_avx2, @function
    .p2align 4
kn_xform_vec4_batch_avx2:
    testq   %rcx, %rcx
    jz      .Lxform_done

    /* Duplicate all 4 matrix columns into both 128-bit lanes of YMM0..YMM3. */
    vbroadcastf128  0(%rsi),  %ymm0     /* col 0 */
    vbroadcastf128  16(%rsi), %ymm1     /* col 1 */
    vbroadcastf128  32(%rsi), %ymm2     /* col 2 */
    vbroadcastf128  48(%rsi), %ymm3     /* col 3 */

    cmpq    $4, %rcx
    jb      .Lxform_pair

    .p2align 4
.Lxform_loop4:
    /* Load 4 vertices before storing either pair to stay safe for out == in. */
    vmovups     0(%rdx),  %ymm4
    vmovups     32(%rdx), %ymm10

    vpermilps   $0x00, %ymm4, %ymm5
    vpermilps   $0x55, %ymm4, %ymm6
    vpermilps   $0xAA, %ymm4, %ymm7
    vpermilps   $0xFF, %ymm4, %ymm8
    vmulps      %ymm0, %ymm5, %ymm9
    vfmadd231ps %ymm1, %ymm6, %ymm9
    vfmadd231ps %ymm2, %ymm7, %ymm9
    vfmadd231ps %ymm3, %ymm8, %ymm9

    vpermilps   $0x00, %ymm10, %ymm11
    vpermilps   $0x55, %ymm10, %ymm12
    vpermilps   $0xAA, %ymm10, %ymm13
    vpermilps   $0xFF, %ymm10, %ymm14
    vmulps      %ymm0, %ymm11, %ymm15
    vfmadd231ps %ymm1, %ymm12, %ymm15
    vfmadd231ps %ymm2, %ymm13, %ymm15
    vfmadd231ps %ymm3, %ymm14, %ymm15

    vmovups     %ymm9,  0(%rdi)
    vmovups     %ymm15, 32(%rdi)

    addq        $64, %rdx
    addq        $64, %rdi
    subq        $4, %rcx
    cmpq        $4, %rcx
    jae         .Lxform_loop4

.Lxform_pair:
    cmpq    $2, %rcx
    jb      .Lxform_tail

    vmovups     0(%rdx), %ymm4
    vpermilps   $0x00, %ymm4, %ymm5
    vpermilps   $0x55, %ymm4, %ymm6
    vpermilps   $0xAA, %ymm4, %ymm7
    vpermilps   $0xFF, %ymm4, %ymm8
    vmulps      %ymm0, %ymm5, %ymm9
    vfmadd231ps %ymm1, %ymm6, %ymm9
    vfmadd231ps %ymm2, %ymm7, %ymm9
    vfmadd231ps %ymm3, %ymm8, %ymm9
    vmovups     %ymm9, 0(%rdi)

    addq        $32, %rdx
    addq        $32, %rdi
    subq        $2, %rcx

.Lxform_tail:
    testq   %rcx, %rcx
    jz      .Lxform_zero

    vbroadcastss    0(%rdx),  %xmm5
    vbroadcastss    4(%rdx),  %xmm6
    vbroadcastss    8(%rdx),  %xmm7
    vbroadcastss    12(%rdx), %xmm8
    vmulps          %xmm0, %xmm5, %xmm9
    vfmadd231ps     %xmm1, %xmm6, %xmm9
    vfmadd231ps     %xmm2, %xmm7, %xmm9
    vfmadd231ps     %xmm3, %xmm8, %xmm9
    vmovups         %xmm9, 0(%rdi)

.Lxform_zero:
    vzeroupper
.Lxform_done:
    ret
    .size kn_xform_vec4_batch_avx2, .-kn_xform_vec4_batch_avx2

#endif

.section .note.GNU-stack,"",@progbits
