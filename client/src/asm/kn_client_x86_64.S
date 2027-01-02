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


/*
 * uint32_t kn_frustum_cull_sphere4_avx2(
 *     const float planes[24],  // %rdi
 *     const float cx[4],       // %rsi
 *     const float cy[4],       // %rdx
 *     const float cz[4],       // %rcx
 *     const float r[4])        // %r8
 *
 * Evaluates 2 frustum planes at a time across all 4 spheres in 256-bit YMM lanes.
 * Matches client/src/scene.c scene_mesh_culled:
 *   culled if a*cx + b*cy + c*cz + d < -r for any of the 6 planes.
 * Returns 4-bit visibility mask in %eax (bit k = 1 if visible, 0 if culled).
 */
    .globl kn_frustum_cull_sphere4_avx2
    .type  kn_frustum_cull_sphere4_avx2, @function
    .p2align 4
kn_frustum_cull_sphere4_avx2:
    vbroadcastf128  (%rsi), %ymm0       /* cx */
    vbroadcastf128  (%rdx), %ymm1       /* cy */
    vbroadcastf128  (%rcx), %ymm2       /* cz */
    vbroadcastf128  (%r8),  %ymm3       /* r */

    vxorps  %ymm6, %ymm6, %ymm6         /* 0.0f */
    vsubps  %ymm3, %ymm6, %ymm3         /* -r */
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

    vfmadd231ps     %ymm0, %ymm7, %ymm10        /* a*cx + d */
    vmulps          %ymm1, %ymm8, %ymm11        /* b*cy */
    vfmadd231ps     %ymm2, %ymm9, %ymm11        /* b*cy + c*cz */
    vaddps          %ymm11, %ymm10, %ymm10      /* dist */
    vcmpltps        %ymm3, %ymm10, %ymm10       /* dist < -r */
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

    vfmadd231ps     %ymm0, %ymm7, %ymm10
    vmulps          %ymm1, %ymm8, %ymm11
    vfmadd231ps     %ymm2, %ymm9, %ymm11
    vaddps          %ymm11, %ymm10, %ymm10
    vcmpltps        %ymm3, %ymm10, %ymm10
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

    vfmadd231ps     %ymm0, %ymm7, %ymm10
    vmulps          %ymm1, %ymm8, %ymm11
    vfmadd231ps     %ymm2, %ymm9, %ymm11
    vaddps          %ymm11, %ymm10, %ymm10
    vcmpltps        %ymm3, %ymm10, %ymm10
    vorps           %ymm10, %ymm15, %ymm15

    /* Collapse both 128-bit lanes and invert culled mask into visible mask. */
    vextractf128    $1, %ymm15, %xmm1
    vorps           %xmm1, %xmm15, %xmm15
    vmovmskps       %xmm15, %eax
    xorl            $0x0f, %eax
    vzeroupper
    ret
    .size kn_frustum_cull_sphere4_avx2, .-kn_frustum_cull_sphere4_avx2


/*
 * void kn_aabb_transform_batch_avx2(
 *     float *out_wmin,      // %rdi (count * 3)
 *     float *out_wmax,      // %rsi (count * 3)
 *     const float *mats,    // %rdx (count * 16, row-major 4x4 affine)
 *     const float *in_lmin, // %rcx (count * 3)
 *     const float *in_lmax, // %r8  (count * 3)
 *     size_t count)         // %r9
 *
 * Recomputes world-space AABBs using Arvo's center/extent transform:
 *   c = 0.5*(lmin + lmax), e = 0.5*(lmax - lmin)
 *   wc = M3x3 * c + t, we = |M3x3| * e
 *   wmin = wc - we, wmax = wc + we
 * Uses exact 3-float loads/stores so no past-the-end bytes are touched.
 * Handles unaligned pointers, arbitrary count, and in-place aliasing.
 */
    .globl kn_aabb_transform_batch_avx2
    .type  kn_aabb_transform_batch_avx2, @function
    .p2align 4
kn_aabb_transform_batch_avx2:
    testq   %r9, %r9
    jz      .Laabb_done

    movl            $0x3f000000, %eax   /* 0.5f */
    vmovd           %eax, %xmm14
    vbroadcastss    %xmm14, %ymm14

    movl            $0x7fffffff, %eax   /* abs mask */
    vmovd           %eax, %xmm15
    vbroadcastss    %xmm15, %ymm15

    cmpq    $2, %r9
    jb      .Laabb_tail

    .p2align 4
.Laabb_loop2:
    /* Load lmin[0..1] into ymm0 and lmax[0..1] into ymm1 (3 floats each). */
    vmovsd      0(%rcx), %xmm0
    vinsertps   $0x20, 8(%rcx), %xmm0, %xmm0
    vmovsd      12(%rcx), %xmm1
    vinsertps   $0x20, 20(%rcx), %xmm1, %xmm1
    vinsertf128 $1, %xmm1, %ymm0, %ymm0

    vmovsd      0(%r8), %xmm2
    vinsertps   $0x20, 8(%r8), %xmm2, %xmm2
    vmovsd      12(%r8), %xmm3
    vinsertps   $0x20, 20(%r8), %xmm3, %xmm3
    vinsertf128 $1, %xmm3, %ymm2, %ymm1

    /* Center c and half-extent e for both boxes. */
    vaddps      %ymm1, %ymm0, %ymm2
    vmulps      %ymm14, %ymm2, %ymm2
    vsubps      %ymm0, %ymm1, %ymm3
    vmulps      %ymm14, %ymm3, %ymm3

    vpermilps   $0x00, %ymm2, %ymm4     /* cx */
    vpermilps   $0x55, %ymm2, %ymm5     /* cy */
    vpermilps   $0xAA, %ymm2, %ymm6     /* cz */
    vpermilps   $0x00, %ymm3, %ymm7     /* ex */
    vpermilps   $0x55, %ymm3, %ymm8     /* ey */
    vpermilps   $0xAA, %ymm3, %ymm9     /* ez */

    /* Load rows 0..2 of both row-major matrices and transpose to columns. */
    vmovups     0(%rdx), %xmm0
    vinsertf128 $1, 64(%rdx), %ymm0, %ymm0
    vmovups     16(%rdx), %xmm1
    vinsertf128 $1, 80(%rdx), %ymm1, %ymm1
    vmovups     32(%rdx), %xmm2
    vinsertf128 $1, 96(%rdx), %ymm2, %ymm2

    vxorps      %ymm3, %ymm3, %ymm3
    vunpcklps   %ymm1, %ymm0, %ymm10
    vunpckhps   %ymm1, %ymm0, %ymm11
    vunpcklps   %ymm3, %ymm2, %ymm12
    vunpckhps   %ymm3, %ymm2, %ymm13
    vshufps     $0x44, %ymm12, %ymm10, %ymm0    /* col0 */
    vshufps     $0xEE, %ymm12, %ymm10, %ymm1    /* col1 */
    vshufps     $0x44, %ymm13, %ymm11, %ymm2    /* col2 */
    vshufps     $0xEE, %ymm13, %ymm11, %ymm3    /* col3 (translation) */

    /* wc = col3 + col0*cx + col1*cy + col2*cz */
    vfmadd231ps %ymm0, %ymm4, %ymm3
    vfmadd231ps %ymm1, %ymm5, %ymm3
    vfmadd231ps %ymm2, %ymm6, %ymm3

    /* we = |col0|*ex + |col1|*ey + |col2|*ez */
    vandps      %ymm15, %ymm0, %ymm0
    vandps      %ymm15, %ymm1, %ymm1
    vandps      %ymm15, %ymm2, %ymm2
    vmulps      %ymm0, %ymm7, %ymm10
    vfmadd231ps %ymm1, %ymm8, %ymm10
    vfmadd231ps %ymm2, %ymm9, %ymm10

    vsubps      %ymm10, %ymm3, %ymm11   /* wmin = wc - we */
    vaddps      %ymm10, %ymm3, %ymm12   /* wmax = wc + we */

    vmovsd      %xmm11, 0(%rdi)
    vextractps  $2, %xmm11, 8(%rdi)
    vextractf128 $1, %ymm11, %xmm11
    vmovsd      %xmm11, 12(%rdi)
    vextractps  $2, %xmm11, 20(%rdi)

    vmovsd      %xmm12, 0(%rsi)
    vextractps  $2, %xmm12, 8(%rsi)
    vextractf128 $1, %ymm12, %xmm12
    vmovsd      %xmm12, 12(%rsi)
    vextractps  $2, %xmm12, 20(%rsi)

    addq        $24, %rdi
    addq        $24, %rsi
    addq        $128, %rdx
    addq        $24, %rcx
    addq        $24, %r8
    subq        $2, %r9
    cmpq        $2, %r9
    jae         .Laabb_loop2

.Laabb_tail:
    testq   %r9, %r9
    jz      .Laabb_zero

    vmovsd      0(%rcx), %xmm0
    vinsertps   $0x20, 8(%rcx), %xmm0, %xmm0
    vmovsd      0(%r8), %xmm1
    vinsertps   $0x20, 8(%r8), %xmm1, %xmm1

    vaddps      %xmm1, %xmm0, %xmm2
    vmulps      %xmm14, %xmm2, %xmm2
    vsubps      %xmm0, %xmm1, %xmm3
    vmulps      %xmm14, %xmm3, %xmm3

    vpermilps   $0x00, %xmm2, %xmm4
    vpermilps   $0x55, %xmm2, %xmm5
    vpermilps   $0xAA, %xmm2, %xmm6
    vpermilps   $0x00, %xmm3, %xmm7
    vpermilps   $0x55, %xmm3, %xmm8
    vpermilps   $0xAA, %xmm3, %xmm9

    vmovups     0(%rdx), %xmm0
    vmovups     16(%rdx), %xmm1
    vmovups     32(%rdx), %xmm2
    vxorps      %xmm3, %xmm3, %xmm3
    vunpcklps   %xmm1, %xmm0, %xmm10
    vunpckhps   %xmm1, %xmm0, %xmm11
    vunpcklps   %xmm3, %xmm2, %xmm12
    vunpckhps   %xmm3, %xmm2, %xmm13
    vshufps     $0x44, %xmm12, %xmm10, %xmm0
    vshufps     $0xEE, %xmm12, %xmm10, %xmm1
    vshufps     $0x44, %xmm13, %xmm11, %xmm2
    vshufps     $0xEE, %xmm13, %xmm11, %xmm3

    vfmadd231ps %xmm0, %xmm4, %xmm3
    vfmadd231ps %xmm1, %xmm5, %xmm3
    vfmadd231ps %xmm2, %xmm6, %xmm3

    vandps      %xmm15, %xmm0, %xmm0
    vandps      %xmm15, %xmm1, %xmm1
    vandps      %xmm15, %xmm2, %xmm2
    vmulps      %xmm0, %xmm7, %xmm10
    vfmadd231ps %xmm1, %xmm8, %xmm10
    vfmadd231ps %xmm2, %xmm9, %xmm10

    vsubps      %xmm10, %xmm3, %xmm11
    vaddps      %xmm10, %xmm3, %xmm12

    vmovsd      %xmm11, 0(%rdi)
    vextractps  $2, %xmm11, 8(%rdi)
    vmovsd      %xmm12, 0(%rsi)
    vextractps  $2, %xmm12, 8(%rsi)

.Laabb_zero:
    vzeroupper
.Laabb_done:
    ret
    .size kn_aabb_transform_batch_avx2, .-kn_aabb_transform_batch_avx2


/*
 * uint32_t kn_bvh_ray_slab4_avx2(
 *     const float orig[3],     // %rdi
 *     const float inv_dir[3],  // %rsi
 *     float t_max,             // %xmm0
 *     const float minx[4],     // %rdx
 *     const float miny[4],     // %rcx
 *     const float minz[4],     // %r8
 *     const float maxx[4],     // %r9
 *     const float maxy[4],     // 8(%rsp)
 *     const float maxz[4],     // 16(%rsp)
 *     float out_tmin[4])       // 24(%rsp)
 *
 * 4-wide SoA ray-AABB slab test matching client/src/rt/rt_scene.c aabb_hit().
 * Packs [min, max] in low/high 128-bit lanes of YMM registers so each axis
 * executes one vsubps + one vmulps across all 8 slab planes simultaneously.
 * Returns 4-bit hit mask in %eax (bit k = 1 if max(tmin, 0.0f) <= tmax).
 * Writes signed entry t (negative if origin inside) to out_tmin when non-NULL.
 */
    .globl kn_bvh_ray_slab4_avx2
    .type  kn_bvh_ray_slab4_avx2, @function
    .p2align 4
kn_bvh_ray_slab4_avx2:
    movq    8(%rsp), %r10       /* maxy */
    movq    16(%rsp), %r11      /* maxz */

    /* Initialize tmin = -FLT_MAX and tmax = t_max across 4 lanes. */
    movl            $0xff7fffff, %eax
    vmovd           %eax, %xmm1
    vbroadcastss    %xmm1, %xmm1            /* tmin = -FLT_MAX */
    vbroadcastss    %xmm0, %xmm2            /* tmax = t_max */

    /* X slab: ymm3 = [minx, maxx] */
    vbroadcastss    0(%rdi), %ymm4          /* ox */
    vbroadcastss    0(%rsi), %ymm5          /* invx */
    vmovups         (%rdx), %xmm3
    vinsertf128     $1, (%r9), %ymm3, %ymm3
    vsubps          %ymm4, %ymm3, %ymm3
    vmulps          %ymm5, %ymm3, %ymm3     /* [t1x, t2x] */
    vextractf128    $1, %ymm3, %xmm6        /* t2x */
    vminps          %xmm6, %xmm3, %xmm7     /* min(t1x, t2x) */
    vmaxps          %xmm6, %xmm3, %xmm8     /* max(t1x, t2x) */
    vmaxps          %xmm7, %xmm1, %xmm1
    vminps          %xmm8, %xmm2, %xmm2

    /* Y slab: ymm3 = [miny, maxy] */
    vbroadcastss    4(%rdi), %ymm4          /* oy */
    vbroadcastss    4(%rsi), %ymm5          /* invy */
    vmovups         (%rcx), %xmm3
    vinsertf128     $1, (%r10), %ymm3, %ymm3
    vsubps          %ymm4, %ymm3, %ymm3
    vmulps          %ymm5, %ymm3, %ymm3     /* [t1y, t2y] */
    vextractf128    $1, %ymm3, %xmm6        /* t2y */
    vminps          %xmm6, %xmm3, %xmm7
    vmaxps          %xmm6, %xmm3, %xmm8
    vmaxps          %xmm7, %xmm1, %xmm1
    vminps          %xmm8, %xmm2, %xmm2

    /* Z slab: ymm3 = [minz, maxz] */
    vbroadcastss    8(%rdi), %ymm4          /* oz */
    vbroadcastss    8(%rsi), %ymm5          /* invz */
    vmovups         (%r8), %xmm3
    vinsertf128     $1, (%r11), %ymm3, %ymm3
    vsubps          %ymm4, %ymm3, %ymm3
    vmulps          %ymm5, %ymm3, %ymm3     /* [t1z, t2z] */
    vextractf128    $1, %ymm3, %xmm6        /* t2z */
    vminps          %xmm6, %xmm3, %xmm7
    vmaxps          %xmm6, %xmm3, %xmm8
    vmaxps          %xmm7, %xmm1, %xmm1
    vminps          %xmm8, %xmm2, %xmm2

    /* Optional store of signed entry t (negative when origin is inside box). */
    movq    24(%rsp), %r10
    testq   %r10, %r10
    jz      .Lslab_no_store
    vmovups %xmm1, (%r10)
.Lslab_no_store:

    /* Hit iff max(tmin, 0.0f) <= tmax (ordered comparison rejects NaN). */
    vxorps      %xmm0, %xmm0, %xmm0
    vmaxps      %xmm0, %xmm1, %xmm1
    vcmpleps    %xmm2, %xmm1, %xmm1
    vmovmskps   %xmm1, %eax
    vzeroupper
    ret
    .size kn_bvh_ray_slab4_avx2, .-kn_bvh_ray_slab4_avx2


/*
 * void kn_skin_mat4_blend4_avx2(
 *     float out[16],           // %rdi
 *     const float m0[16],      // %rsi
 *     const float m1[16],      // %rdx
 *     const float m2[16],      // %rcx
 *     const float m3[16],      // %r8
 *     const float weights[4])  // %r9
 *
 * Computes out[i] = w0*m0[i] + w1*m1[i] + w2*m2[i] + w3*m3[i] for i = 0..15.
 * Loads all inputs before storing so out may alias any matrix or weights.
 */
    .globl kn_skin_mat4_blend4_avx2
    .type  kn_skin_mat4_blend4_avx2, @function
    .p2align 4
kn_skin_mat4_blend4_avx2:
    vbroadcastss    0(%r9),  %ymm4      /* w0 */
    vbroadcastss    4(%r9),  %ymm5      /* w1 */
    vbroadcastss    8(%r9),  %ymm6      /* w2 */
    vbroadcastss    12(%r9), %ymm7      /* w3 */

    vmovups     0(%rsi),  %ymm0         /* m0[0..7] */
    vmovups     32(%rsi), %ymm8         /* m0[8..15] */
    vmovups     0(%rdx),  %ymm1         /* m1[0..7] */
    vmovups     32(%rdx), %ymm9         /* m1[8..15] */
    vmovups     0(%rcx),  %ymm2         /* m2[0..7] */
    vmovups     32(%rcx), %ymm10        /* m2[8..15] */
    vmovups     0(%r8),   %ymm3         /* m3[0..7] */
    vmovups     32(%r8),  %ymm11        /* m3[8..15] */

    vmulps      %ymm4, %ymm0,  %ymm12   /* w0 * m0[0..7] */
    vmulps      %ymm4, %ymm8,  %ymm13   /* w0 * m0[8..15] */
    vfmadd231ps %ymm5, %ymm1,  %ymm12   /* + w1 * m1[0..7] */
    vfmadd231ps %ymm5, %ymm9,  %ymm13   /* + w1 * m1[8..15] */
    vfmadd231ps %ymm6, %ymm2,  %ymm12   /* + w2 * m2[0..7] */
    vfmadd231ps %ymm6, %ymm10, %ymm13   /* + w2 * m2[8..15] */
    vfmadd231ps %ymm7, %ymm3,  %ymm12   /* + w3 * m3[0..7] */
    vfmadd231ps %ymm7, %ymm11, %ymm13   /* + w3 * m3[8..15] */

    vmovups     %ymm12, 0(%rdi)
    vmovups     %ymm13, 32(%rdi)
    vzeroupper
    ret
    .size kn_skin_mat4_blend4_avx2, .-kn_skin_mat4_blend4_avx2


/*
 * void kn_vfx_step_batch_avx2(
 *     float *px,         // %rdi
 *     float *py,         // %rsi
 *     float *pz,         // %rdx
 *     const float *vx,   // %rcx
 *     float *vy,         // %r8
 *     const float *vz,   // %r9
 *     const float *grav, // 8(%rsp)
 *     float *life,       // 16(%rsp)
 *     float dt,          // %xmm0
 *     size_t count)      // 24(%rsp)
 *
 * Batched SoA particle integration (8-wide YMM + 4-wide XMM + scalar tail):
 *   px += vx*dt, py += vy*dt, pz += vz*dt, vy -= grav*dt, life -= dt.
 */
    .globl kn_vfx_step_batch_avx2
    .type  kn_vfx_step_batch_avx2, @function
    .p2align 4
kn_vfx_step_batch_avx2:
    movq    24(%rsp), %rax      /* count */
    testq   %rax, %rax
    jz      .Lvfx_ret

    pushq   %rbx
    movq    16(%rsp), %r10      /* grav (+8 after push) */
    movq    24(%rsp), %r11      /* life (+8 after push) */
    xorq    %rbx, %rbx          /* byte offset */

    vbroadcastss %xmm0, %ymm0   /* dt x 8 */

    cmpq    $8, %rax
    jb      .Lvfx_tail4

    .p2align 4
.Lvfx_loop8:
    vmovups      (%rcx,%rbx), %ymm1     /* vx */
    vmovups      (%rdi,%rbx), %ymm2     /* px */
    vfmadd231ps  %ymm0, %ymm1, %ymm2    /* px + vx * dt */
    vmovups      %ymm2, (%rdi,%rbx)

    vmovups      (%r8,%rbx),  %ymm3     /* vy */
    vmovups      (%rsi,%rbx), %ymm4     /* py */
    vfmadd231ps  %ymm0, %ymm3, %ymm4    /* py + vy * dt */
    vmovups      %ymm4, (%rsi,%rbx)

    vmovups      (%r10,%rbx), %ymm5     /* grav */
    vfnmadd231ps %ymm0, %ymm5, %ymm3    /* vy - grav * dt */
    vmovups      %ymm3, (%r8,%rbx)

    vmovups      (%r9,%rbx),  %ymm6     /* vz */
    vmovups      (%rdx,%rbx), %ymm7     /* pz */
    vfmadd231ps  %ymm0, %ymm6, %ymm7    /* pz + vz * dt */
    vmovups      %ymm7, (%rdx,%rbx)

    vmovups      (%r11,%rbx), %ymm8     /* life */
    vsubps       %ymm0, %ymm8, %ymm8    /* life - dt */
    vmovups      %ymm8, (%r11,%rbx)

    addq         $32, %rbx
    subq         $8, %rax
    cmpq         $8, %rax
    jae          .Lvfx_loop8

.Lvfx_tail4:
    cmpq    $4, %rax
    jb      .Lvfx_tail1

    vmovups      (%rcx,%rbx), %xmm1
    vmovups      (%rdi,%rbx), %xmm2
    vfmadd231ps  %xmm0, %xmm1, %xmm2
    vmovups      %xmm2, (%rdi,%rbx)

    vmovups      (%r8,%rbx),  %xmm3
    vmovups      (%rsi,%rbx), %xmm4
    vfmadd231ps  %xmm0, %xmm3, %xmm4
    vmovups      %xmm4, (%rsi,%rbx)

    vmovups      (%r10,%rbx), %xmm5
    vfnmadd231ps %xmm0, %xmm5, %xmm3
    vmovups      %xmm3, (%r8,%rbx)

    vmovups      (%r9,%rbx),  %xmm6
    vmovups      (%rdx,%rbx), %xmm7
    vfmadd231ps  %xmm0, %xmm6, %xmm7
    vmovups      %xmm7, (%rdx,%rbx)

    vmovups      (%r11,%rbx), %xmm8
    vsubps       %xmm0, %xmm8, %xmm8
    vmovups      %xmm8, (%r11,%rbx)

    addq         $16, %rbx
    subq         $4, %rax

.Lvfx_tail1:
    testq   %rax, %rax
    jz      .Lvfx_done

    .p2align 4
.Lvfx_loop1:
    vmovss       (%rcx,%rbx), %xmm1
    vmovss       (%rdi,%rbx), %xmm2
    vfmadd231ss  %xmm0, %xmm1, %xmm2
    vmovss       %xmm2, (%rdi,%rbx)

    vmovss       (%r8,%rbx),  %xmm3
    vmovss       (%rsi,%rbx), %xmm4
    vfmadd231ss  %xmm0, %xmm3, %xmm4
    vmovss       %xmm4, (%rsi,%rbx)

    vmovss       (%r10,%rbx), %xmm5
    vfnmadd231ss %xmm0, %xmm5, %xmm3
    vmovss       %xmm3, (%r8,%rbx)

    vmovss       (%r9,%rbx),  %xmm6
    vmovss       (%rdx,%rbx), %xmm7
    vfmadd231ss  %xmm0, %xmm6, %xmm7
    vmovss       %xmm7, (%rdx,%rbx)

    vmovss       (%r11,%rbx), %xmm8
    vsubss       %xmm0, %xmm8, %xmm8
    vmovss       %xmm8, (%r11,%rbx)

    addq         $4, %rbx
    decq         %rax
    jnz          .Lvfx_loop1

.Lvfx_done:
    vzeroupper
    popq    %rbx
.Lvfx_ret:
    ret
    .size kn_vfx_step_batch_avx2, .-kn_vfx_step_batch_avx2


/*
 * void kn_gltf_skin_verts_avx2(
 *     float *out_pos,              // %rdi
 *     size_t out_pos_stride_bytes, // %rsi
 *     float *out_normals,          // %rdx
 *     const float *in_pos,         // %rcx
 *     size_t in_pos_stride_bytes,  // %r8
 *     const float *in_normals,     // %r9
 *     const uint16_t *joints,      // 8(%rsp)
 *     const float *weights,        // 16(%rsp)
 *     const float *joint_mats,     // 24(%rsp)
 *     size_t joint_count,          // 32(%rsp)
 *     size_t vertex_count)         // 40(%rsp)
 *
 * 4-bone weighted vertex position and optional normal transform matching
 * client/src/gltf.c dynamic_upload(). Blends the active 3x4 row-major bone
 * matrices in YMM/XMM registers once per vertex, then transforms position
 * (and normal if both normal pointers are non-NULL). Uses exact 3-float
 * loads/stores so strided vertex structs (e.g. tex_coord) are never touched.
 */
    .globl kn_gltf_skin_verts_avx2
    .type  kn_gltf_skin_verts_avx2, @function
    .p2align 4
kn_gltf_skin_verts_avx2:
    movq    40(%rsp), %rax      /* vertex_count */
    testq   %rax, %rax
    jz      .Lskin_ret

    pushq   %rbx
    pushq   %rbp
    pushq   %r12
    pushq   %r13

    /* +32 bytes pushed -> stack args at 40, 48, 56, 64, 72(%rsp) */
    movq    40(%rsp), %r10      /* joints */
    movq    48(%rsp), %r11      /* weights */
    movq    56(%rsp), %rbx      /* joint_mats */
    movq    64(%rsp), %rbp      /* joint_count */
    movq    %rax,     %r12      /* vertex_count */

    /* has_normals = (out_normals != NULL && in_normals != NULL) */
    xorq    %r13, %r13
    testq   %rdx, %rdx
    jz      .Lskin_norm_flag_done
    testq   %r9, %r9
    setnz   %r13b
.Lskin_norm_flag_done:

    vxorps      %xmm15, %xmm15, %xmm15          /* 0.0f */
    movl        $0x3f800000, %eax               /* 1.0f */
    vmovd       %eax, %xmm14
    movl        $0x358637bd, %eax               /* 1e-6f */
    vmovd       %eax, %xmm13
    vinsertps   $0x10, %xmm14, %xmm15, %xmm12   /* fallback normal (0, 1, 0, 0) */

    .p2align 4
.Lskin_loop:
    vxorps  %ymm0, %ymm0, %ymm0     /* blended rows 0..1 */
    vxorps  %xmm1, %xmm1, %xmm1     /* blended row 2 */
    vxorps  %xmm2, %xmm2, %xmm2     /* total weight */

    /* Influence 0 */
    vmovss      0(%r11), %xmm3
    vucomiss    %xmm15, %xmm3
    je          .Lskin_k1
    movzwq      0(%r10), %rax
    cmpq        %rbp, %rax
    jae         .Lskin_k1
    shlq        $6, %rax
    addq        %rbx, %rax
    vbroadcastss %xmm3, %ymm4
    vfmadd231ps 0(%rax),  %ymm4, %ymm0
    vfmadd231ps 32(%rax), %xmm4, %xmm1
    vaddss      %xmm3, %xmm2, %xmm2

.Lskin_k1:
    vmovss      4(%r11), %xmm3
    vucomiss    %xmm15, %xmm3
    je          .Lskin_k2
    movzwq      2(%r10), %rax
    cmpq        %rbp, %rax
    jae         .Lskin_k2
    shlq        $6, %rax
    addq        %rbx, %rax
    vbroadcastss %xmm3, %ymm4
    vfmadd231ps 0(%rax),  %ymm4, %ymm0
    vfmadd231ps 32(%rax), %xmm4, %xmm1
    vaddss      %xmm3, %xmm2, %xmm2

.Lskin_k2:
    vmovss      8(%r11), %xmm3
    vucomiss    %xmm15, %xmm3
    je          .Lskin_k3
    movzwq      4(%r10), %rax
    cmpq        %rbp, %rax
    jae         .Lskin_k3
    shlq        $6, %rax
    addq        %rbx, %rax
    vbroadcastss %xmm3, %ymm4
    vfmadd231ps 0(%rax),  %ymm4, %ymm0
    vfmadd231ps 32(%rax), %xmm4, %xmm1
    vaddss      %xmm3, %xmm2, %xmm2

.Lskin_k3:
    vmovss      12(%r11), %xmm3
    vucomiss    %xmm15, %xmm3
    je          .Lskin_apply
    movzwq      6(%r10), %rax
    cmpq        %rbp, %rax
    jae         .Lskin_apply
    shlq        $6, %rax
    addq        %rbx, %rax
    vbroadcastss %xmm3, %ymm4
    vfmadd231ps 0(%rax),  %ymm4, %ymm0
    vfmadd231ps 32(%rax), %xmm4, %xmm1
    vaddss      %xmm3, %xmm2, %xmm2

.Lskin_apply:
    vucomiss    %xmm15, %xmm2
    jbe         .Lskin_zero_total

    /* Load p = [px, py, pz, 1.0f] into both 128-bit lanes of ymm5. */
    vmovsd      0(%rcx), %xmm5
    vinsertps   $0x20, 8(%rcx), %xmm5, %xmm5
    vinsertps   $0x30, %xmm14, %xmm5, %xmm5
    vinsertf128 $1, %xmm5, %ymm5, %ymm5

    vmulps      %ymm0, %ymm5, %ymm6     /* [r0*p | r1*p] */
    vmulps      %xmm1, %xmm5, %xmm7     /* [r2*p] */
    vextractf128 $1, %ymm6, %xmm8
    vhaddps     %xmm8, %xmm6, %xmm6
    vhaddps     %xmm7, %xmm7, %xmm7
    vhaddps     %xmm7, %xmm6, %xmm6     /* [px_o, py_o, pz_o, pz_o] */

    vdivss      %xmm2, %xmm14, %xmm3    /* inv_total = 1.0f / total */
    vbroadcastss %xmm3, %xmm3
    vmulps      %xmm3, %xmm6, %xmm6
    vmovsd      %xmm6, 0(%rdi)
    vextractps  $2, %xmm6, 8(%rdi)

    testq       %r13, %r13
    jz          .Lskin_next

    /* Load n = [nx, ny, nz, 0.0f] into both 128-bit lanes of ymm5. */
    vmovsd      0(%r9), %xmm5
    vinsertps   $0x20, 8(%r9), %xmm5, %xmm5
    vinsertf128 $1, %xmm5, %ymm5, %ymm5

    vmulps      %ymm0, %ymm5, %ymm6
    vmulps      %xmm1, %xmm5, %xmm7
    vextractf128 $1, %ymm6, %xmm8
    vhaddps     %xmm8, %xmm6, %xmm6
    vhaddps     %xmm7, %xmm7, %xmm7
    vhaddps     %xmm7, %xmm6, %xmm6     /* [nx_o, ny_o, nz_o, nz_o] */

    vdpps       $0x71, %xmm6, %xmm6, %xmm8
    vsqrtss     %xmm8, %xmm8, %xmm8     /* len */
    vucomiss    %xmm13, %xmm8
    jbe         .Lskin_norm_fallback

    vdivss      %xmm8, %xmm14, %xmm8    /* inv_len = 1.0f / len */
    vbroadcastss %xmm8, %xmm8
    vmulps      %xmm8, %xmm6, %xmm6
    vmovsd      %xmm6, 0(%rdx)
    vextractps  $2, %xmm6, 8(%rdx)
    jmp         .Lskin_next

.Lskin_norm_fallback:
    vmovsd      %xmm12, 0(%rdx)
    vextractps  $2, %xmm12, 8(%rdx)
    jmp         .Lskin_next

.Lskin_zero_total:
    cmpq        %rcx, %rdi
    je          .Lskin_zero_norm
    vmovsd      0(%rcx), %xmm5
    vmovss      8(%rcx), %xmm6
    vmovsd      %xmm5, 0(%rdi)
    vmovss      %xmm6, 8(%rdi)
.Lskin_zero_norm:
    testq       %r13, %r13
    jz          .Lskin_next
    cmpq        %r9, %rdx
    je          .Lskin_next
    vmovsd      0(%r9), %xmm5
    vmovss      8(%r9), %xmm6
    vmovsd      %xmm5, 0(%rdx)
    vmovss      %xmm6, 8(%rdx)

.Lskin_next:
    addq        %rsi, %rdi
    addq        %r8,  %rcx
    addq        $12,  %rdx
    addq        $12,  %r9
    addq        $8,   %r10
    addq        $16,  %r11
    decq        %r12
    jnz         .Lskin_loop

    vzeroupper
    popq    %r13
    popq    %r12
    popq    %rbp
    popq    %rbx
.Lskin_ret:
    ret
    .size kn_gltf_skin_verts_avx2, .-kn_gltf_skin_verts_avx2

#endif

.section .note.GNU-stack,"",@progbits
