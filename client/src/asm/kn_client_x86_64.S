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


/*
 * uint32_t kn_bvh_ray_tri4_avx2(
 *     const float orig[3],     // %rdi
 *     const float dir[3],      // %rsi
 *     float t_max,             // %xmm0
 *     int double_sided,        // %edx
 *     const float *tris,       // %rcx (tri_count * 9 floats, AoS)
 *     size_t tri_count,        // %r8  (0..4; clamped to 4)
 *     float *out_t,            // %r9
 *     float *out_u,            // 8(%rsp)
 *     float *out_w,            // 16(%rsp)
 *     float out_normal[3],     // 24(%rsp)
 *     int *out_index)          // 32(%rsp)
 *
 * 4-wide Moller-Trumbore ray-triangle intersection matching
 * client/src/rt/rt_scene.c tri_hit(). Loads only tri_count * 9 floats so
 * leaves with 1..3 triangles never read past the end of RtScene.tris.
 * Returns a 4-bit hit mask in %eax and writes the closest hit (breaking ties
 * toward the lower lane index) to any non-NULL output pointer.
 */
    .globl kn_bvh_ray_tri4_avx2
    .type  kn_bvh_ray_tri4_avx2, @function
    .p2align 4
kn_bvh_ray_tri4_avx2:
    testq   %r8, %r8
    jz      .Ltri_miss

    vbroadcastss %xmm0, %xmm0       /* t_max x 4 */

    /* Load lane 0 (always present when tri_count >= 1). */
    vmovss   0(%rcx), %xmm1         /* v0x */
    vmovss   4(%rcx), %xmm2         /* v0y */
    vmovss   8(%rcx), %xmm3         /* v0z */
    vmovss  12(%rcx), %xmm4         /* v1x */
    vmovss  16(%rcx), %xmm5         /* v1y */
    vmovss  20(%rcx), %xmm6         /* v1z */
    vmovss  24(%rcx), %xmm7         /* v2x */
    vmovss  28(%rcx), %xmm8         /* v2y */
    vmovss  32(%rcx), %xmm9         /* v2z */
    movl    $0x01, %r11d

    cmpq    $1, %r8
    je      .Ltri_loaded

    /* Load lane 1 (offset 36 bytes). */
    vinsertps $0x10, 36(%rcx), %xmm1, %xmm1
    vinsertps $0x10, 40(%rcx), %xmm2, %xmm2
    vinsertps $0x10, 44(%rcx), %xmm3, %xmm3
    vinsertps $0x10, 48(%rcx), %xmm4, %xmm4
    vinsertps $0x10, 52(%rcx), %xmm5, %xmm5
    vinsertps $0x10, 56(%rcx), %xmm6, %xmm6
    vinsertps $0x10, 60(%rcx), %xmm7, %xmm7
    vinsertps $0x10, 64(%rcx), %xmm8, %xmm8
    vinsertps $0x10, 68(%rcx), %xmm9, %xmm9
    movl    $0x03, %r11d

    cmpq    $2, %r8
    je      .Ltri_loaded

    /* Load lane 2 (offset 72 bytes). */
    vinsertps $0x20, 72(%rcx), %xmm1, %xmm1
    vinsertps $0x20, 76(%rcx), %xmm2, %xmm2
    vinsertps $0x20, 80(%rcx), %xmm3, %xmm3
    vinsertps $0x20, 84(%rcx), %xmm4, %xmm4
    vinsertps $0x20, 88(%rcx), %xmm5, %xmm5
    vinsertps $0x20, 92(%rcx), %xmm6, %xmm6
    vinsertps $0x20, 96(%rcx), %xmm7, %xmm7
    vinsertps $0x20, 100(%rcx), %xmm8, %xmm8
    vinsertps $0x20, 104(%rcx), %xmm9, %xmm9
    movl    $0x07, %r11d

    cmpq    $3, %r8
    je      .Ltri_loaded

    /* Load lane 3 (offset 108 bytes). */
    vinsertps $0x30, 108(%rcx), %xmm1, %xmm1
    vinsertps $0x30, 112(%rcx), %xmm2, %xmm2
    vinsertps $0x30, 116(%rcx), %xmm3, %xmm3
    vinsertps $0x30, 120(%rcx), %xmm4, %xmm4
    vinsertps $0x30, 124(%rcx), %xmm5, %xmm5
    vinsertps $0x30, 128(%rcx), %xmm6, %xmm6
    vinsertps $0x30, 132(%rcx), %xmm7, %xmm7
    vinsertps $0x30, 136(%rcx), %xmm8, %xmm8
    vinsertps $0x30, 140(%rcx), %xmm9, %xmm9
    movl    $0x0f, %r11d

.Ltri_loaded:
    /* e1 = v1 - v0 (%xmm4..6), e2 = v2 - v0 (%xmm7..9), tv = orig - v0 (%xmm1..3). */
    vsubps      %xmm1, %xmm4, %xmm4
    vsubps      %xmm2, %xmm5, %xmm5
    vsubps      %xmm3, %xmm6, %xmm6
    vsubps      %xmm1, %xmm7, %xmm7
    vsubps      %xmm2, %xmm8, %xmm8
    vsubps      %xmm3, %xmm9, %xmm9

    vbroadcastss 0(%rdi), %xmm10
    vbroadcastss 4(%rdi), %xmm11
    vbroadcastss 8(%rdi), %xmm12
    vsubps      %xmm1, %xmm10, %xmm1
    vsubps      %xmm2, %xmm11, %xmm2
    vsubps      %xmm3, %xmm12, %xmm3

    /* p = dir x e2 (%xmm13..15). */
    vbroadcastss 0(%rsi), %xmm10
    vbroadcastss 4(%rsi), %xmm11
    vbroadcastss 8(%rsi), %xmm12
    vmulps       %xmm9, %xmm11, %xmm13  /* dy * e2z */
    vfnmadd231ps %xmm8, %xmm12, %xmm13  /* - dz * e2y */
    vmulps       %xmm7, %xmm12, %xmm14  /* dz * e2x */
    vfnmadd231ps %xmm9, %xmm10, %xmm14  /* - dx * e2z */
    vmulps       %xmm8, %xmm10, %xmm15  /* dx * e2y */
    vfnmadd231ps %xmm7, %xmm11, %xmm15  /* - dy * e2x */

    /* det = e1 . p (%xmm10). */
    vmulps      %xmm13, %xmm4, %xmm10
    vfmadd231ps %xmm14, %xmm5, %xmm10
    vfmadd231ps %xmm15, %xmm6, %xmm10

    /* Single-sided: det >= RT_EPS; double-sided: |det| >= RT_EPS (1e-7f = 0x33d6bf95). */
    movl        $0x33d6bf95, %eax
    vmovd       %eax, %xmm11
    vbroadcastss %xmm11, %xmm11
    testl       %edx, %edx
    jz          .Ltri_single_sided
    movl        $0x7fffffff, %eax
    vmovd       %eax, %xmm12
    vbroadcastss %xmm12, %xmm12
    vandps      %xmm12, %xmm10, %xmm12
    vcmpleps    %xmm12, %xmm11, %xmm12  /* RT_EPS <= |det| (ordered) */
    jmp         .Ltri_det_mask
.Ltri_single_sided:
    vcmpleps    %xmm10, %xmm11, %xmm12  /* RT_EPS <= det (ordered) */
.Ltri_det_mask:
    vmovmskps   %xmm12, %eax
    andl        %eax, %r11d
    jz          .Ltri_miss

    /* inv = 1.0f / det (%xmm10). */
    movl        $0x3f800000, %eax
    vmovd       %eax, %xmm12
    vbroadcastss %xmm12, %xmm12
    vdivps      %xmm10, %xmm12, %xmm10

    /* u = (tv . p) * inv (%xmm12). */
    vmulps      %xmm13, %xmm1, %xmm12
    vfmadd231ps %xmm14, %xmm2, %xmm12
    vfmadd231ps %xmm15, %xmm3, %xmm12
    vmulps      %xmm10, %xmm12, %xmm12

    vxorps      %xmm13, %xmm13, %xmm13  /* 0.0f */
    movl        $0x3f800000, %eax
    vmovd       %eax, %xmm14
    vbroadcastss %xmm14, %xmm14         /* 1.0f */
    vcmpleps    %xmm12, %xmm13, %xmm15  /* 0.0f <= u */
    vcmpleps    %xmm14, %xmm12, %xmm13  /* u <= 1.0f */
    vandps      %xmm13, %xmm15, %xmm13
    vmovmskps   %xmm13, %eax
    andl        %eax, %r11d
    jz          .Ltri_miss

    /* q = tv x e1 (%xmm13..15). */
    vmulps       %xmm6, %xmm2, %xmm13   /* tvy * e1z */
    vfnmadd231ps %xmm5, %xmm3, %xmm13   /* - tvz * e1y */
    vmulps       %xmm4, %xmm3, %xmm14   /* tvz * e1x */
    vfnmadd231ps %xmm6, %xmm1, %xmm14   /* - tvx * e1z */
    vmulps       %xmm5, %xmm1, %xmm15   /* tvx * e1y */
    vfnmadd231ps %xmm4, %xmm2, %xmm15   /* - tvy * e1x */

    /* w = (dir . q) * inv (%xmm1). */
    vbroadcastss 0(%rsi), %xmm1
    vbroadcastss 4(%rsi), %xmm2
    vbroadcastss 8(%rsi), %xmm3
    vmulps      %xmm13, %xmm1, %xmm1
    vfmadd231ps %xmm14, %xmm2, %xmm1
    vfmadd231ps %xmm15, %xmm3, %xmm1
    vmulps      %xmm10, %xmm1, %xmm1

    vxorps      %xmm2, %xmm2, %xmm2     /* 0.0f */
    vcmpleps    %xmm1, %xmm2, %xmm2     /* 0.0f <= w */
    movl        $0x3f800000, %eax
    vmovd       %eax, %xmm3
    vbroadcastss %xmm3, %xmm3           /* 1.0f */
    vaddps      %xmm12, %xmm1, %xmm11   /* u + w */
    vcmpleps    %xmm3, %xmm11, %xmm11   /* u + w <= 1.0f */
    vandps      %xmm11, %xmm2, %xmm2
    vmovmskps   %xmm2, %eax
    andl        %eax, %r11d
    jz          .Ltri_miss

    /* t = (e2 . q) * inv (%xmm2). */
    vmulps      %xmm13, %xmm7, %xmm2
    vfmadd231ps %xmm14, %xmm8, %xmm2
    vfmadd231ps %xmm15, %xmm9, %xmm2
    vmulps      %xmm10, %xmm2, %xmm2

    movl        $0x33d6bf95, %eax
    vmovd       %eax, %xmm3
    vbroadcastss %xmm3, %xmm3           /* RT_EPS */
    vcmpltps    %xmm2, %xmm3, %xmm3     /* RT_EPS < t (ordered) */
    vcmpltps    %xmm0, %xmm2, %xmm0     /* t < t_max (ordered) */
    vandps      %xmm0, %xmm3, %xmm3
    vmovmskps   %xmm3, %eax
    andl        %eax, %r11d
    jz          .Ltri_miss

    /* Spill t/u/w to local stack buffer; stack args shift by +48 bytes. */
    subq        $48, %rsp
    vmovups     %xmm2,  0(%rsp)         /* t[0..3] */
    vmovups     %xmm12, 16(%rsp)        /* u[0..3] */
    vmovups     %xmm1,  32(%rsp)        /* w[0..3] */

    movl        %r11d, %eax             /* return hit mask */
    bsfl        %r11d, %edx
    movl        %edx, %r10d             /* best_k */
    vmovss      0(%rsp,%rdx,4), %xmm0   /* best_t */
    leal        -1(%r11), %esi
    andl        %esi, %r11d
    jz          .Ltri_store

    .p2align 4
.Ltri_best_loop:
    bsfl        %r11d, %edx
    vmovss      0(%rsp,%rdx,4), %xmm3
    vucomiss    %xmm0, %xmm3
    jae         .Ltri_best_next         /* keep lower lane on tie */
    vmovaps     %xmm3, %xmm0
    movl        %edx, %r10d
.Ltri_best_next:
    leal        -1(%r11), %esi
    andl        %esi, %r11d
    jnz         .Ltri_best_loop

.Ltri_store:
    testq       %r9, %r9
    jz          .Ltri_no_t
    vmovss      %xmm0, (%r9)
.Ltri_no_t:
    movq        56(%rsp), %rsi          /* out_u */
    testq       %rsi, %rsi
    jz          .Ltri_no_u
    vmovss      16(%rsp,%r10,4), %xmm3
    vmovss      %xmm3, (%rsi)
.Ltri_no_u:
    movq        64(%rsp), %rsi          /* out_w */
    testq       %rsi, %rsi
    jz          .Ltri_no_w
    vmovss      32(%rsp,%r10,4), %xmm3
    vmovss      %xmm3, (%rsi)
.Ltri_no_w:
    movq        80(%rsp), %rsi          /* out_index */
    testq       %rsi, %rsi
    jz          .Ltri_no_idx
    movl        %r10d, (%rsi)
.Ltri_no_idx:
    movq        72(%rsp), %rsi          /* out_normal */
    testq       %rsi, %rsi
    jz          .Ltri_done

    /* Compute unnormalized normal = e1 x e2 for winning triangle best_k. */
    imulq       $36, %r10, %r10
    addq        %r10, %rcx
    vmovss      0(%rcx),  %xmm1         /* v0x */
    vmovss      4(%rcx),  %xmm2         /* v0y */
    vmovss      8(%rcx),  %xmm3         /* v0z */
    vmovss      12(%rcx), %xmm4         /* v1x */
    vmovss      16(%rcx), %xmm5         /* v1y */
    vmovss      20(%rcx), %xmm6         /* v1z */
    vmovss      24(%rcx), %xmm7         /* v2x */
    vmovss      28(%rcx), %xmm8         /* v2y */
    vmovss      32(%rcx), %xmm9         /* v2z */
    vsubss      %xmm1, %xmm4, %xmm4     /* e1x */
    vsubss      %xmm2, %xmm5, %xmm5     /* e1y */
    vsubss      %xmm3, %xmm6, %xmm6     /* e1z */
    vsubss      %xmm1, %xmm7, %xmm7     /* e2x */
    vsubss      %xmm2, %xmm8, %xmm8     /* e2y */
    vsubss      %xmm3, %xmm9, %xmm9     /* e2z */

    vmulss       %xmm9, %xmm5, %xmm1    /* e1y * e2z */
    vfnmadd231ss %xmm8, %xmm6, %xmm1    /* - e1z * e2y */
    vmulss       %xmm7, %xmm6, %xmm2    /* e1z * e2x */
    vfnmadd231ss %xmm9, %xmm4, %xmm2    /* - e1x * e2z */
    vmulss       %xmm8, %xmm4, %xmm3    /* e1x * e2y */
    vfnmadd231ss %xmm7, %xmm5, %xmm3    /* - e1y * e2x */

    vmovss      %xmm1, 0(%rsi)
    vmovss      %xmm2, 4(%rsi)
    vmovss      %xmm3, 8(%rsi)

.Ltri_done:
    addq        $48, %rsp
    ret

.Ltri_miss:
    xorl        %eax, %eax
    ret
    .size kn_bvh_ray_tri4_avx2, .-kn_bvh_ray_tri4_avx2


/*
 * void kn_mat34_xform_pts4_avx2(
 *     float out_xyz[12],       // %rdi
 *     const float mat34[12],   // %rsi (row-major 3x4 affine)
 *     const float in_xyz[12])  // %rdx
 *
 * Transforms 4 packed (x, y, z) points using 4-wide XMM SoA registers.
 * All input floats are loaded before any store so out_xyz == in_xyz is safe.
 */
    .globl kn_mat34_xform_pts4_avx2
    .type  kn_mat34_xform_pts4_avx2, @function
    .p2align 4
kn_mat34_xform_pts4_avx2:
    vmovss      0(%rdx),  %xmm0
    vinsertps   $0x10, 12(%rdx), %xmm0, %xmm0
    vinsertps   $0x20, 24(%rdx), %xmm0, %xmm0
    vinsertps   $0x30, 36(%rdx), %xmm0, %xmm0   /* x[0..3] */

    vmovss      4(%rdx),  %xmm1
    vinsertps   $0x10, 16(%rdx), %xmm1, %xmm1
    vinsertps   $0x20, 28(%rdx), %xmm1, %xmm1
    vinsertps   $0x30, 40(%rdx), %xmm1, %xmm1   /* y[0..3] */

    vmovss      8(%rdx),  %xmm2
    vinsertps   $0x10, 20(%rdx), %xmm2, %xmm2
    vinsertps   $0x20, 32(%rdx), %xmm2, %xmm2
    vinsertps   $0x30, 44(%rdx), %xmm2, %xmm2   /* z[0..3] */

    /* Row 0 */
    vbroadcastss 12(%rsi), %xmm3
    vbroadcastss  0(%rsi), %xmm6
    vbroadcastss  4(%rsi), %xmm7
    vbroadcastss  8(%rsi), %xmm8
    vfmadd231ps  %xmm0, %xmm6, %xmm3
    vfmadd231ps  %xmm1, %xmm7, %xmm3
    vfmadd231ps  %xmm2, %xmm8, %xmm3

    /* Row 1 */
    vbroadcastss 28(%rsi), %xmm4
    vbroadcastss 16(%rsi), %xmm6
    vbroadcastss 20(%rsi), %xmm7
    vbroadcastss 24(%rsi), %xmm8
    vfmadd231ps  %xmm0, %xmm6, %xmm4
    vfmadd231ps  %xmm1, %xmm7, %xmm4
    vfmadd231ps  %xmm2, %xmm8, %xmm4

    /* Row 2 */
    vbroadcastss 44(%rsi), %xmm5
    vbroadcastss 32(%rsi), %xmm6
    vbroadcastss 36(%rsi), %xmm7
    vbroadcastss 40(%rsi), %xmm8
    vfmadd231ps  %xmm0, %xmm6, %xmm5
    vfmadd231ps  %xmm1, %xmm7, %xmm5
    vfmadd231ps  %xmm2, %xmm8, %xmm5

    /* Store 4 packed xyz triples without writing past byte 47. */
    vmovss      %xmm3, 0(%rdi)
    vmovss      %xmm4, 4(%rdi)
    vmovss      %xmm5, 8(%rdi)
    vextractps  $1, %xmm3, 12(%rdi)
    vextractps  $1, %xmm4, 16(%rdi)
    vextractps  $1, %xmm5, 20(%rdi)
    vextractps  $2, %xmm3, 24(%rdi)
    vextractps  $2, %xmm4, 28(%rdi)
    vextractps  $2, %xmm5, 32(%rdi)
    vextractps  $3, %xmm3, 36(%rdi)
    vextractps  $3, %xmm4, 40(%rdi)
    vextractps  $3, %xmm5, 44(%rdi)
    ret
    .size kn_mat34_xform_pts4_avx2, .-kn_mat34_xform_pts4_avx2


/*
 * void kn_pcm_gain_pan_s16_avx2(
 *     int16_t *out_lr,        // %rdi
 *     const int16_t *in_lr,   // %rsi
 *     size_t frame_count,     // %rdx
 *     float gain,             // %xmm0
 *     float pan,              // %xmm1
 *     int mix_add)            // %ecx
 *
 * Stereo gain + constant-gain balance pan + optional saturating mix-add on
 * interleaved int16 (L, R) frames. Processes 8 frames (16 samples) per YMM
 * loop, then a 4-frame half-step, then exact 1-frame (4-byte) tail stores.
 * Clamps in float to [-32768.0f, 32767.0f] before vcvtps2dq so extreme gain
 * never wraps through INT32_MIN. Aliasing out_lr == in_lr is safe.
 */
    .globl kn_pcm_gain_pan_s16_avx2
    .type  kn_pcm_gain_pan_s16_avx2, @function
    .p2align 4
kn_pcm_gain_pan_s16_avx2:
    testq       %rdx, %rdx
    jz          .Lgain_ret

    /* Clamp pan to [-1.0f, 1.0f] matching scalar NaN-safe compare order. */
    vxorps      %xmm4, %xmm4, %xmm4         /* 0.0f */
    movl        $0x3f800000, %eax           /* 1.0f */
    vmovd       %eax, %xmm5
    movl        $0xbf800000, %eax           /* -1.0f */
    vmovd       %eax, %xmm6
    vmaxss      %xmm6, %xmm1, %xmm1         /* p = (p > -1) ? p : -1 */
    vminss      %xmm5, %xmm1, %xmm1         /* p = (p < 1) ? p : 1 */

    /* gain_l = gain * (p > 0 ? 1 - p : 1), gain_r = gain * (p < 0 ? 1 + p : 1). */
    vsubss      %xmm1, %xmm5, %xmm2         /* 1 - p */
    vcmpltss    %xmm1, %xmm4, %xmm3         /* 0 < p */
    vblendvps   %xmm3, %xmm2, %xmm5, %xmm2  /* left scale */
    vmulss      %xmm0, %xmm2, %xmm2         /* gain_l */

    vaddss      %xmm1, %xmm5, %xmm3         /* 1 + p */
    vcmpltss    %xmm4, %xmm1, %xmm6         /* p < 0 */
    vblendvps   %xmm6, %xmm3, %xmm5, %xmm3  /* right scale */
    vmulss      %xmm0, %xmm3, %xmm3         /* gain_r */

    /* Pack [gL, gR, gL, gR, gL, gR, gL, gR] into ymm7. */
    vunpcklps   %xmm3, %xmm2, %xmm7
    vpermq      $0x00, %ymm7, %ymm7

    /* Float clamp bounds for exact int16 saturation before vcvtps2dq. */
    movl        $0xc7000000, %eax           /* -32768.0f */
    vmovd       %eax, %xmm5
    vbroadcastss %xmm5, %ymm5
    movl        $0x46fffe00, %eax           /* 32767.0f */
    vmovd       %eax, %xmm6
    vbroadcastss %xmm6, %ymm6

    testl       %ecx, %ecx
    jnz         .Lgain_mix_loop8_chk

    /* Overwrite path (mix_add == 0). */
    cmpq        $8, %rdx
    jb          .Lgain_ow_tail4

    .p2align 4
.Lgain_ow_loop8:
    vpmovsxwd   0(%rsi), %ymm0
    vpmovsxwd   16(%rsi), %ymm1
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm1, %ymm1
    vmulps      %ymm7, %ymm0, %ymm0
    vmulps      %ymm7, %ymm1, %ymm1
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm1, %ymm1
    vminps      %ymm6, %ymm1, %ymm1
    vcvtps2dq   %ymm0, %ymm0
    vcvtps2dq   %ymm1, %ymm1
    vpackssdw   %ymm1, %ymm0, %ymm0
    vpermq      $0xD8, %ymm0, %ymm0
    vmovdqu     %ymm0, 0(%rdi)

    addq        $32, %rsi
    addq        $32, %rdi
    subq        $8, %rdx
    cmpq        $8, %rdx
    jae         .Lgain_ow_loop8

.Lgain_ow_tail4:
    cmpq        $4, %rdx
    jb          .Lgain_ow_tail1

    vpmovsxwd   0(%rsi), %ymm0
    vcvtdq2ps   %ymm0, %ymm0
    vmulps      %ymm7, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vcvtps2dq   %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackssdw   %xmm1, %xmm0, %xmm0
    vmovdqu     %xmm0, 0(%rdi)

    addq        $16, %rsi
    addq        $16, %rdi
    subq        $4, %rdx

.Lgain_ow_tail1:
    testq       %rdx, %rdx
    jz          .Lgain_done

    .p2align 4
.Lgain_ow_loop1:
    vmovd       0(%rsi), %xmm0
    vpmovsxwd   %xmm0, %xmm0
    vcvtdq2ps   %xmm0, %xmm0
    vmulps      %xmm7, %xmm0, %xmm0
    vmaxps      %xmm5, %xmm0, %xmm0
    vminps      %xmm6, %xmm0, %xmm0
    vcvtps2dq   %xmm0, %xmm0
    vpackssdw   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%rdi)

    addq        $4, %rsi
    addq        $4, %rdi
    decq        %rdx
    jnz         .Lgain_ow_loop1
    jmp         .Lgain_done

    /* Mix-add path (mix_add != 0). */
.Lgain_mix_loop8_chk:
    cmpq        $8, %rdx
    jb          .Lgain_mix_tail4

    .p2align 4
.Lgain_mix_loop8:
    vpmovsxwd   0(%rsi), %ymm0
    vpmovsxwd   16(%rsi), %ymm1
    vpmovsxwd   0(%rdi), %ymm2
    vpmovsxwd   16(%rdi), %ymm3
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm1, %ymm1
    vcvtdq2ps   %ymm2, %ymm2
    vcvtdq2ps   %ymm3, %ymm3
    vmulps      %ymm7, %ymm0, %ymm0
    vmulps      %ymm7, %ymm1, %ymm1
    vaddps      %ymm2, %ymm0, %ymm0
    vaddps      %ymm3, %ymm1, %ymm1
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm1, %ymm1
    vminps      %ymm6, %ymm1, %ymm1
    vcvtps2dq   %ymm0, %ymm0
    vcvtps2dq   %ymm1, %ymm1
    vpackssdw   %ymm1, %ymm0, %ymm0
    vpermq      $0xD8, %ymm0, %ymm0
    vmovdqu     %ymm0, 0(%rdi)

    addq        $32, %rsi
    addq        $32, %rdi
    subq        $8, %rdx
    cmpq        $8, %rdx
    jae         .Lgain_mix_loop8

.Lgain_mix_tail4:
    cmpq        $4, %rdx
    jb          .Lgain_mix_tail1

    vpmovsxwd   0(%rsi), %ymm0
    vpmovsxwd   0(%rdi), %ymm2
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm2, %ymm2
    vmulps      %ymm7, %ymm0, %ymm0
    vaddps      %ymm2, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vcvtps2dq   %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackssdw   %xmm1, %xmm0, %xmm0
    vmovdqu     %xmm0, 0(%rdi)

    addq        $16, %rsi
    addq        $16, %rdi
    subq        $4, %rdx

.Lgain_mix_tail1:
    testq       %rdx, %rdx
    jz          .Lgain_done

    .p2align 4
.Lgain_mix_loop1:
    vmovd       0(%rsi), %xmm0
    vmovd       0(%rdi), %xmm2
    vpmovsxwd   %xmm0, %xmm0
    vpmovsxwd   %xmm2, %xmm2
    vcvtdq2ps   %xmm0, %xmm0
    vcvtdq2ps   %xmm2, %xmm2
    vmulps      %xmm7, %xmm0, %xmm0
    vaddps      %xmm2, %xmm0, %xmm0
    vmaxps      %xmm5, %xmm0, %xmm0
    vminps      %xmm6, %xmm0, %xmm0
    vcvtps2dq   %xmm0, %xmm0
    vpackssdw   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%rdi)

    addq        $4, %rsi
    addq        $4, %rdi
    decq        %rdx
    jnz         .Lgain_mix_loop1

.Lgain_done:
    vzeroupper
.Lgain_ret:
    ret
    .size kn_pcm_gain_pan_s16_avx2, .-kn_pcm_gain_pan_s16_avx2


/*
 * void kn_rgba_premul_tonemap_avx2(
 *     uint8_t *out_rgba,       // %rdi
 *     const uint8_t *in_rgba,  // %rsi
 *     size_t pixel_count,      // %rdx
 *     float gain,              // %xmm0
 *     int mode)                // %ecx (0=linear gain, 1=premul, 2=unpremul)
 *
 * Processes 4 RGBA8 pixels (16 bytes) per YMM iteration (2 pixels per YMM
 * register), preserving alpha verbatim via vblendps $0x88. Exact 4-byte
 * loads/stores handle 0..3 tail pixels. Aliasing out_rgba == in_rgba is safe.
 */
    .globl kn_rgba_premul_tonemap_avx2
    .type  kn_rgba_premul_tonemap_avx2, @function
    .p2align 4
kn_rgba_premul_tonemap_avx2:
    testq       %rdx, %rdx
    jz          .Lrgba_ret

    vxorps      %ymm5, %ymm5, %ymm5         /* 0.0f */
    movl        $0x437f0000, %eax           /* 255.0f */
    vmovd       %eax, %xmm6
    vbroadcastss %xmm6, %ymm6

    cmpl        $1, %ecx
    je          .Lrgba_premul
    cmpl        $2, %ecx
    je          .Lrgba_unpremul

    /* Mode 0: linear gain on RGB, preserve A. */
    vbroadcastss %xmm0, %ymm7               /* gain */
    cmpq        $4, %rdx
    jb          .Lrgba_lin_tail1

    .p2align 4
.Lrgba_lin_loop4:
    vpmovzxbd   0(%rsi), %ymm0
    vpmovzxbd   8(%rsi), %ymm1
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm1, %ymm1
    vmulps      %ymm7, %ymm0, %ymm2
    vmulps      %ymm7, %ymm1, %ymm3
    vblendps    $0x88, %ymm0, %ymm2, %ymm0
    vblendps    $0x88, %ymm1, %ymm3, %ymm1
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm1, %ymm1
    vminps      %ymm6, %ymm1, %ymm1
    vcvtps2dq   %ymm0, %ymm0
    vcvtps2dq   %ymm1, %ymm1
    vpackssdw   %ymm1, %ymm0, %ymm0
    vpermq      $0xD8, %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackuswb   %xmm1, %xmm0, %xmm0
    vmovdqu     %xmm0, 0(%rdi)

    addq        $16, %rsi
    addq        $16, %rdi
    subq        $4, %rdx
    cmpq        $4, %rdx
    jae         .Lrgba_lin_loop4

.Lrgba_lin_tail1:
    testq       %rdx, %rdx
    jz          .Lrgba_done

    .p2align 4
.Lrgba_lin_tloop:
    vmovd       0(%rsi), %xmm0
    vpmovzxbd   %xmm0, %xmm0
    vcvtdq2ps   %xmm0, %xmm0
    vmulps      %xmm7, %xmm0, %xmm2
    vblendps    $0x08, %xmm0, %xmm2, %xmm0
    vmaxps      %xmm5, %xmm0, %xmm0
    vminps      %xmm6, %xmm0, %xmm0
    vcvtps2dq   %xmm0, %xmm0
    vpackssdw   %xmm0, %xmm0, %xmm0
    vpackuswb   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%rdi)

    addq        $4, %rsi
    addq        $4, %rdi
    decq        %rdx
    jnz         .Lrgba_lin_tloop
    jmp         .Lrgba_done

    /* Mode 1: premultiply RGB by (A * (1/255)) * gain, preserve A. */
.Lrgba_premul:
    movl        $0x3b808081, %eax           /* 1.0f / 255.0f */
    vmovd       %eax, %xmm7
    vmulss      %xmm0, %xmm7, %xmm7         /* (1/255) * gain */
    vbroadcastss %xmm7, %ymm7

    cmpq        $4, %rdx
    jb          .Lrgba_pm_tail1

    .p2align 4
.Lrgba_pm_loop4:
    vpmovzxbd   0(%rsi), %ymm0
    vpmovzxbd   8(%rsi), %ymm1
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm1, %ymm1
    vpermilps   $0xFF, %ymm0, %ymm2         /* alpha broadcast */
    vpermilps   $0xFF, %ymm1, %ymm3
    vmulps      %ymm7, %ymm2, %ymm2         /* a * inv255 * gain */
    vmulps      %ymm7, %ymm3, %ymm3
    vmulps      %ymm2, %ymm0, %ymm2
    vmulps      %ymm3, %ymm1, %ymm3
    vblendps    $0x88, %ymm0, %ymm2, %ymm0
    vblendps    $0x88, %ymm1, %ymm3, %ymm1
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm1, %ymm1
    vminps      %ymm6, %ymm1, %ymm1
    vcvtps2dq   %ymm0, %ymm0
    vcvtps2dq   %ymm1, %ymm1
    vpackssdw   %ymm1, %ymm0, %ymm0
    vpermq      $0xD8, %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackuswb   %xmm1, %xmm0, %xmm0
    vmovdqu     %xmm0, 0(%rdi)

    addq        $16, %rsi
    addq        $16, %rdi
    subq        $4, %rdx
    cmpq        $4, %rdx
    jae         .Lrgba_pm_loop4

.Lrgba_pm_tail1:
    testq       %rdx, %rdx
    jz          .Lrgba_done

    .p2align 4
.Lrgba_pm_tloop:
    vmovd       0(%rsi), %xmm0
    vpmovzxbd   %xmm0, %xmm0
    vcvtdq2ps   %xmm0, %xmm0
    vpermilps   $0xFF, %xmm0, %xmm2
    vmulps      %xmm7, %xmm2, %xmm2
    vmulps      %xmm2, %xmm0, %xmm2
    vblendps    $0x08, %xmm0, %xmm2, %xmm0
    vmaxps      %xmm5, %xmm0, %xmm0
    vminps      %xmm6, %xmm0, %xmm0
    vcvtps2dq   %xmm0, %xmm0
    vpackssdw   %xmm0, %xmm0, %xmm0
    vpackuswb   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%rdi)

    addq        $4, %rsi
    addq        $4, %rdi
    decq        %rdx
    jnz         .Lrgba_pm_tloop
    jmp         .Lrgba_done

    /* Mode 2: unpremultiply RGB = (A > 0) ? RGB * (255 * gain / A) : 0, preserve A. */
.Lrgba_unpremul:
    vmulss      %xmm6, %xmm0, %xmm7         /* 255.0f * gain */
    vbroadcastss %xmm7, %ymm7
    movl        $0x3f800000, %eax           /* 1.0f safe divisor for A == 0 */
    vmovd       %eax, %xmm8
    vbroadcastss %xmm8, %ymm8

    cmpq        $4, %rdx
    jb          .Lrgba_upm_tail1

    .p2align 4
.Lrgba_upm_loop4:
    vpmovzxbd   0(%rsi), %ymm0
    vpmovzxbd   8(%rsi), %ymm1
    vcvtdq2ps   %ymm0, %ymm0
    vcvtdq2ps   %ymm1, %ymm1
    vpermilps   $0xFF, %ymm0, %ymm2         /* A */
    vpermilps   $0xFF, %ymm1, %ymm3
    vcmpltps    %ymm2, %ymm5, %ymm4         /* 0 < A */
    vcmpltps    %ymm3, %ymm5, %ymm9         /* 0 < A */
    vblendvps   %ymm4, %ymm2, %ymm8, %ymm2  /* safe divisor */
    vblendvps   %ymm9, %ymm3, %ymm8, %ymm3
    vdivps      %ymm2, %ymm7, %ymm2         /* (255 * gain) / safe_A */
    vdivps      %ymm3, %ymm7, %ymm3
    vandps      %ymm4, %ymm2, %ymm2         /* 0 when A == 0 */
    vandps      %ymm9, %ymm3, %ymm3
    vmulps      %ymm2, %ymm0, %ymm2
    vmulps      %ymm3, %ymm1, %ymm3
    vblendps    $0x88, %ymm0, %ymm2, %ymm0
    vblendps    $0x88, %ymm1, %ymm3, %ymm1
    vmaxps      %ymm5, %ymm0, %ymm0
    vminps      %ymm6, %ymm0, %ymm0
    vmaxps      %ymm5, %ymm1, %ymm1
    vminps      %ymm6, %ymm1, %ymm1
    vcvtps2dq   %ymm0, %ymm0
    vcvtps2dq   %ymm1, %ymm1
    vpackssdw   %ymm1, %ymm0, %ymm0
    vpermq      $0xD8, %ymm0, %ymm0
    vextracti128 $1, %ymm0, %xmm1
    vpackuswb   %xmm1, %xmm0, %xmm0
    vmovdqu     %xmm0, 0(%rdi)

    addq        $16, %rsi
    addq        $16, %rdi
    subq        $4, %rdx
    cmpq        $4, %rdx
    jae         .Lrgba_upm_loop4

.Lrgba_upm_tail1:
    testq       %rdx, %rdx
    jz          .Lrgba_done

    .p2align 4
.Lrgba_upm_tloop:
    vmovd       0(%rsi), %xmm0
    vpmovzxbd   %xmm0, %xmm0
    vcvtdq2ps   %xmm0, %xmm0
    vpermilps   $0xFF, %xmm0, %xmm2
    vcmpltps    %xmm2, %xmm5, %xmm4
    vblendvps   %xmm4, %xmm2, %xmm8, %xmm2
    vdivps      %xmm2, %xmm7, %xmm2
    vandps      %xmm4, %xmm2, %xmm2
    vmulps      %xmm2, %xmm0, %xmm2
    vblendps    $0x08, %xmm0, %xmm2, %xmm0
    vmaxps      %xmm5, %xmm0, %xmm0
    vminps      %xmm6, %xmm0, %xmm0
    vcvtps2dq   %xmm0, %xmm0
    vpackssdw   %xmm0, %xmm0, %xmm0
    vpackuswb   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%rdi)

    addq        $4, %rsi
    addq        $4, %rdi
    decq        %rdx
    jnz         .Lrgba_upm_tloop

.Lrgba_done:
    vzeroupper
.Lrgba_ret:
    ret
    .size kn_rgba_premul_tonemap_avx2, .-kn_rgba_premul_tonemap_avx2


/*
 * void kn_rgba_box_downsample2x_avx2(
 *     uint8_t *out_rgba,       // %rdi
 *     size_t out_stride_bytes, // %rsi
 *     const uint8_t *in_rgba,  // %rdx
 *     size_t in_stride_bytes,  // %rcx
 *     size_t in_width,         // %r8
 *     size_t in_height)        // %r9
 *
 * Exact integer 2x2 RGBA8 box-filter downsample: (p0 + p1 + q0 + q1 + 2) >> 2.
 * Processes 4 output pixels (8x2 input pixels) per YMM iteration, then exact
 * 1-output-pixel (2x2 input = 8-byte row loads, 4-byte store) tail loop.
 * Odd trailing width/height pixels are ignored.
 */
    .globl kn_rgba_box_downsample2x_avx2
    .type  kn_rgba_box_downsample2x_avx2, @function
    .p2align 4
kn_rgba_box_downsample2x_avx2:
    shrq        $1, %r8                 /* out_width */
    jz          .Lds_ret
    shrq        $1, %r9                 /* out_height */
    jz          .Lds_ret

    vpxor       %ymm6, %ymm6, %ymm6     /* zero */
    movl        $0x00020002, %eax       /* uint16 rounding bias +2 */
    vmovd       %eax, %xmm7
    vpbroadcastd %xmm7, %ymm7

    .p2align 4
.Lds_row_loop:
    movq        %rdi, %r10              /* out row cursor */
    movq        %rdx, %r11              /* in row0 cursor */
    leaq        (%rdx,%rcx), %rax       /* in row1 cursor */
    pushq       %r8

    cmpq        $4, %r8
    jb          .Lds_col_tail1

    .p2align 4
.Lds_col_loop4:
    vmovdqu     0(%r11), %ymm0          /* row0: p0..p3 | p4..p7 */
    vmovdqu     0(%rax), %ymm1          /* row1: q0..q3 | q4..q7 */

    vpunpcklbw  %ymm6, %ymm0, %ymm2     /* p0, p1 | p4, p5 (u16) */
    vpunpckhbw  %ymm6, %ymm0, %ymm3     /* p2, p3 | p6, p7 (u16) */
    vpunpcklbw  %ymm6, %ymm1, %ymm4     /* q0, q1 | q4, q5 (u16) */
    vpunpckhbw  %ymm6, %ymm1, %ymm5     /* q2, q3 | q6, q7 (u16) */

    vpaddw      %ymm4, %ymm2, %ymm2     /* p0+q0, p1+q1 | p4+q4, p5+q5 */
    vpaddw      %ymm5, %ymm3, %ymm3     /* p2+q2, p3+q3 | p6+q6, p7+q7 */

    vpsrldq     $8, %ymm2, %ymm4        /* p1+q1, 0 | p5+q5, 0 */
    vpsrldq     $8, %ymm3, %ymm5        /* p3+q3, 0 | p7+q7, 0 */
    vpaddw      %ymm4, %ymm2, %ymm2     /* s0, ? | s2, ? */
    vpaddw      %ymm5, %ymm3, %ymm3     /* s1, ? | s3, ? */

    vpunpcklqdq %ymm3, %ymm2, %ymm2     /* s0, s1 | s2, s3 (u16) */
    vpaddw      %ymm7, %ymm2, %ymm2     /* + 2 */
    vpsrlw      $2, %ymm2, %ymm2        /* >> 2 */

    vextracti128 $1, %ymm2, %xmm3       /* o2, o3 (u16) */
    vpackuswb   %xmm3, %xmm2, %xmm2     /* o0, o1, o2, o3 (u8) */
    vmovdqu     %xmm2, 0(%r10)

    addq        $32, %r11
    addq        $32, %rax
    addq        $16, %r10
    subq        $4, %r8
    cmpq        $4, %r8
    jae         .Lds_col_loop4

.Lds_col_tail1:
    testq       %r8, %r8
    jz          .Lds_row_next

    .p2align 4
.Lds_col_tloop:
    vmovq       0(%r11), %xmm0          /* p0, p1 (8 bytes) */
    vmovq       0(%rax), %xmm1          /* q0, q1 (8 bytes) */
    vpmovzxbw   %xmm0, %xmm0
    vpmovzxbw   %xmm1, %xmm1
    vpaddw      %xmm1, %xmm0, %xmm0
    vpsrldq     $8, %xmm0, %xmm1
    vpaddw      %xmm1, %xmm0, %xmm0
    vpaddw      %xmm7, %xmm0, %xmm0
    vpsrlw      $2, %xmm0, %xmm0
    vpackuswb   %xmm0, %xmm0, %xmm0
    vmovd       %xmm0, 0(%r10)

    addq        $8, %r11
    addq        $8, %rax
    addq        $4, %r10
    decq        %r8
    jnz         .Lds_col_tloop

.Lds_row_next:
    popq        %r8
    addq        %rsi, %rdi
    leaq        (%rdx,%rcx,2), %rdx
    decq        %r9
    jnz         .Lds_row_loop

    vzeroupper
.Lds_ret:
    ret
    .size kn_rgba_box_downsample2x_avx2, .-kn_rgba_box_downsample2x_avx2

/*
 * void kn_rgba_flip_y_avx2(
 *     uint8_t       *out_rgba,  // %rdi
 *     const uint8_t *in_rgba,   // %rsi
 *     size_t         width,     // %rdx
 *     size_t         height)    // %rcx
 */
    .globl kn_rgba_flip_y_avx2
    .type  kn_rgba_flip_y_avx2, @function
    .p2align 4
kn_rgba_flip_y_avx2:
    testq       %rdx, %rdx
    jz          .Lfy_ret
    testq       %rcx, %rcx
    jz          .Lfy_ret

    shlq        $2, %rdx            /* row_bytes = width * 4 */
    cmpq        %rsi, %rdi
    je          .Lfy_inplace

    /* Out-of-place: dst = out_rgba, src = in_rgba + (height - 1) * row_bytes */
    leaq        -1(%rcx), %rax
    imulq       %rdx, %rax
    addq        %rax, %rsi

.Lfy_oop_row:
    movq        %rdi, %r8
    movq        %rsi, %r9
    movq        %rdx, %r10

    cmpq        $64, %r10
    jb          .Lfy_oop_chk32
.Lfy_oop_64:
    vmovdqu     0(%r9), %ymm0
    vmovdqu     32(%r9), %ymm1
    vmovdqu     %ymm0, 0(%r8)
    vmovdqu     %ymm1, 32(%r8)
    addq        $64, %r9
    addq        $64, %r8
    subq        $64, %r10
    cmpq        $64, %r10
    jae         .Lfy_oop_64

.Lfy_oop_chk32:
    cmpq        $32, %r10
    jb          .Lfy_oop_chk16
    vmovdqu     0(%r9), %ymm0
    vmovdqu     %ymm0, 0(%r8)
    addq        $32, %r9
    addq        $32, %r8
    subq        $32, %r10

.Lfy_oop_chk16:
    cmpq        $16, %r10
    jb          .Lfy_oop_chk8
    vmovdqu     0(%r9), %xmm0
    vmovdqu     %xmm0, 0(%r8)
    addq        $16, %r9
    addq        $16, %r8
    subq        $16, %r10

.Lfy_oop_chk8:
    cmpq        $8, %r10
    jb          .Lfy_oop_chk4
    movq        0(%r9), %r11
    movq        %r11, 0(%r8)
    addq        $8, %r9
    addq        $8, %r8
    subq        $8, %r10

.Lfy_oop_chk4:
    testq       %r10, %r10
    jz          .Lfy_oop_next
    movl        0(%r9), %r11d
    movl        %r11d, 0(%r8)

.Lfy_oop_next:
    addq        %rdx, %rdi
    subq        %rdx, %rsi
    decq        %rcx
    jnz         .Lfy_oop_row

    vzeroupper
    ret

    .p2align 4
.Lfy_inplace:
    movq        %rcx, %rax
    shrq        $1, %rcx            /* height / 2 row pairs */
    jz          .Lfy_ret
    decq        %rax
    imulq       %rdx, %rax
    leaq        (%rdi,%rax,1), %rsi /* bot_row = out_rgba + (height - 1) * row_bytes */

.Lfy_ip_row:
    movq        %rdi, %r8
    movq        %rsi, %r9
    movq        %rdx, %r10

    cmpq        $32, %r10
    jb          .Lfy_ip_chk16
.Lfy_ip_32:
    vmovdqu     0(%r8), %ymm0
    vmovdqu     0(%r9), %ymm1
    vmovdqu     %ymm1, 0(%r8)
    vmovdqu     %ymm0, 0(%r9)
    addq        $32, %r8
    addq        $32, %r9
    subq        $32, %r10
    cmpq        $32, %r10
    jae         .Lfy_ip_32

.Lfy_ip_chk16:
    cmpq        $16, %r10
    jb          .Lfy_ip_chk8
    vmovdqu     0(%r8), %xmm0
    vmovdqu     0(%r9), %xmm1
    vmovdqu     %xmm1, 0(%r8)
    vmovdqu     %xmm0, 0(%r9)
    addq        $16, %r8
    addq        $16, %r9
    subq        $16, %r10

.Lfy_ip_chk8:
    cmpq        $8, %r10
    jb          .Lfy_ip_chk4
    movq        0(%r8), %rax
    movq        0(%r9), %r11
    movq        %r11, 0(%r8)
    movq        %rax, 0(%r9)
    addq        $8, %r8
    addq        $8, %r9
    subq        $8, %r10

.Lfy_ip_chk4:
    testq       %r10, %r10
    jz          .Lfy_ip_next
    movl        0(%r8), %eax
    movl        0(%r9), %r11d
    movl        %r11d, 0(%r8)
    movl        %eax, 0(%r9)

.Lfy_ip_next:
    addq        %rdx, %rdi
    subq        %rdx, %rsi
    decq        %rcx
    jnz         .Lfy_ip_row

    vzeroupper
.Lfy_ret:
    ret
    .size kn_rgba_flip_y_avx2, .-kn_rgba_flip_y_avx2


/*
 * void kn_aabb_bounds_pts_avx2(
 *     float out_min[3],     // %rdi
 *     float out_max[3],     // %rsi
 *     const float *pts,     // %rdx
 *     size_t stride_bytes,  // %rcx
 *     size_t count)         // %r8
 *
 * Computes component-wise min/max [3] over count 3D float points.
 * Uses AT&T operand order `vminps %acc, %x, %acc` = (x < acc) ? x : acc so
 * NaN inputs leave the accumulator unchanged, matching the scalar kernel.
 * Fast path for stride_bytes == 12 processes 8 points (96 bytes = 3 exact YMM
 * loads) per iteration with zero inner-loop shuffles.
 */
    .globl kn_aabb_bounds_pts_avx2
    .type  kn_aabb_bounds_pts_avx2, @function
    .p2align 4
kn_aabb_bounds_pts_avx2:
    movl            $0x7f7fffff, %eax       /* FLT_MAX */
    vmovd           %eax, %xmm0
    vbroadcastss    %xmm0, %ymm0            /* min acc 0 */
    movl            $0xff7fffff, %eax       /* -FLT_MAX */
    vmovd           %eax, %xmm3
    vbroadcastss    %xmm3, %ymm3            /* max acc 0 */

    testq   %r8, %r8
    jz      .Lab_store_xmm

    cmpq    $12, %rcx
    jne     .Lab_strided

    cmpq    $8, %r8
    jb      .Lab_tail

    vmovaps %ymm0, %ymm1                    /* min acc 1 (offset 8) */
    vmovaps %ymm0, %ymm2                    /* min acc 2 (offset 16) */
    vmovaps %ymm3, %ymm4                    /* max acc 1 (offset 8) */
    vmovaps %ymm3, %ymm5                    /* max acc 2 (offset 16) */

    .p2align 4
.Lab_loop8:
    vmovups 0(%rdx),  %ymm6
    vmovups 32(%rdx), %ymm7
    vmovups 64(%rdx), %ymm8

    vminps  %ymm0, %ymm6, %ymm0
    vminps  %ymm1, %ymm7, %ymm1
    vminps  %ymm2, %ymm8, %ymm2
    vmaxps  %ymm3, %ymm6, %ymm3
    vmaxps  %ymm4, %ymm7, %ymm4
    vmaxps  %ymm5, %ymm8, %ymm5

    addq    $96, %rdx
    subq    $8, %r8
    cmpq    $8, %r8
    jae     .Lab_loop8

    /*
     * Reduce 24 interleaved lanes:
     *   ymm0 = [x0 y0 z0 x1 | y1 z1 x2 y2]
     *   ymm1 = [z2 x3 y3 z3 | x4 y4 z4 x5]
     *   ymm2 = [y5 z5 x6 y6 | z6 x7 y7 z7]
     */
    vextractf128    $1, %ymm1, %xmm6
    vminps          %xmm0, %xmm6, %xmm6     /* xyzx */
    vextractf128    $1, %ymm0, %xmm7
    vminps          %xmm2, %xmm7, %xmm7     /* yzxy */
    vextractf128    $1, %ymm2, %xmm8
    vminps          %xmm1, %xmm8, %xmm8     /* zxyz */

    vpermilps       $0x03, %xmm6, %xmm9
    vminss          %xmm9, %xmm6, %xmm6     /* [x, y, z, ?] */
    vpermilps       $0x03, %xmm7, %xmm9
    vminss          %xmm9, %xmm7, %xmm7     /* [y, z, x, ?] */
    vpermilps       $0x12, %xmm7, %xmm7     /* [x, y, z, ?] */
    vpermilps       $0x03, %xmm8, %xmm9
    vminss          %xmm9, %xmm8, %xmm8     /* [z, x, y, ?] */
    vpermilps       $0x09, %xmm8, %xmm8     /* [x, y, z, ?] */
    vminps          %xmm7, %xmm6, %xmm0
    vminps          %xmm8, %xmm0, %xmm0

    vextractf128    $1, %ymm4, %xmm6
    vmaxps          %xmm3, %xmm6, %xmm6     /* xyzx */
    vextractf128    $1, %ymm3, %xmm7
    vmaxps          %xmm5, %xmm7, %xmm7     /* yzxy */
    vextractf128    $1, %ymm5, %xmm8
    vmaxps          %xmm4, %xmm8, %xmm8     /* zxyz */

    vpermilps       $0x03, %xmm6, %xmm9
    vmaxss          %xmm9, %xmm6, %xmm6
    vpermilps       $0x03, %xmm7, %xmm9
    vmaxss          %xmm9, %xmm7, %xmm7
    vpermilps       $0x12, %xmm7, %xmm7
    vpermilps       $0x03, %xmm8, %xmm9
    vmaxss          %xmm9, %xmm8, %xmm8
    vpermilps       $0x09, %xmm8, %xmm8
    vmaxps          %xmm7, %xmm6, %xmm3
    vmaxps          %xmm8, %xmm3, %xmm3

.Lab_tail:
    testq   %r8, %r8
    jz      .Lab_store_xmm

    .p2align 4
.Lab_strided:
    vmovsd      0(%rdx), %xmm6
    vinsertps   $0x20, 8(%rdx), %xmm6, %xmm6
    vminps      %xmm0, %xmm6, %xmm0
    vmaxps      %xmm3, %xmm6, %xmm3
    addq        %rcx, %rdx
    decq        %r8
    jnz         .Lab_strided

.Lab_store_xmm:
    vmovsd      %xmm0, 0(%rdi)
    vextractps  $2, %xmm0, 8(%rdi)
    vmovsd      %xmm3, 0(%rsi)
    vextractps  $2, %xmm3, 8(%rsi)
    vzeroupper
    ret
    .size kn_aabb_bounds_pts_avx2, .-kn_aabb_bounds_pts_avx2


/*
 * void kn_vec3_normalize_batch_avx2(
 *     float *out_xyz,        // %rdi
 *     const float *in_xyz,   // %rsi
 *     size_t count)          // %rdx
 *
 * Batch-normalizes count tightly packed float[3] vectors.
 * Guard `len > 0.0f` leaves zero/NaN vectors unchanged verbatim.
 * Processes 8 vectors (96 bytes = 3 exact YMM loads) per iteration with
 * full IEEE sqrt + div precision and safe out_xyz == in_xyz aliasing.
 */
    .globl kn_vec3_normalize_batch_avx2
    .type  kn_vec3_normalize_batch_avx2, @function
    .p2align 4
kn_vec3_normalize_batch_avx2:
    testq   %rdx, %rdx
    jz      .Lvn_ret

    vxorps          %ymm14, %ymm14, %ymm14  /* 0.0f */
    movl            $0x3f800000, %eax       /* 1.0f */
    vmovd           %eax, %xmm15
    vbroadcastss    %xmm15, %ymm15

    cmpq    $8, %rdx
    jb      .Lvn_tail

    .p2align 4
.Lvn_loop8:
    vmovups 0(%rsi),  %ymm0                 /* x0 y0 z0 x1 | y1 z1 x2 y2 */
    vmovups 32(%rsi), %ymm1                 /* z2 x3 y3 z3 | x4 y4 z4 x5 */
    vmovups 64(%rsi), %ymm2                 /* y5 z5 x6 y6 | z6 x7 y7 z7 */

    /* Regroup into two symmetric 4-vec3 blocks (0..3 in lo, 4..7 in hi). */
    vperm2f128  $0x30, %ymm1, %ymm0, %ymm3  /* a = [x0 y0 z0 x1 | x4 y4 z4 x5] */
    vperm2f128  $0x21, %ymm2, %ymm0, %ymm4  /* b = [y1 z1 x2 y2 | y5 z5 x6 y6] */
    vperm2f128  $0x30, %ymm2, %ymm1, %ymm5  /* c = [z2 x3 y3 z3 | z6 x7 y7 z7] */

    /* AoS3 -> SoA3 per 128-bit lane. */
    vblendps    $0x44, %ymm4, %ymm3, %ymm6  /* [x0 y0 x2 x1] */
    vblendps    $0x22, %ymm5, %ymm6, %ymm6  /* [x0 x3 x2 x1] */
    vpermilps   $0x6C, %ymm6, %ymm6         /* X = [x0 x1 x2 x3 | x4 x5 x6 x7] */

    vblendps    $0x22, %ymm3, %ymm4, %ymm7  /* [y1 y0 x2 y2] */
    vblendps    $0x44, %ymm5, %ymm7, %ymm7  /* [y1 y0 y3 y2] */
    vpermilps   $0xB1, %ymm7, %ymm7         /* Y = [y0 y1 y2 y3 | y4 y5 y6 y7] */

    vblendps    $0x22, %ymm4, %ymm5, %ymm8  /* [z2 z1 y3 z3] */
    vblendps    $0x44, %ymm3, %ymm8, %ymm8  /* [z2 z1 z0 z3] */
    vpermilps   $0xC6, %ymm8, %ymm8         /* Z = [z0 z1 z2 z3 | z4 z5 z6 z7] */

    vmulps      %ymm6, %ymm6, %ymm9         /* x*x */
    vfmadd231ps %ymm7, %ymm7, %ymm9         /* + y*y */
    vfmadd231ps %ymm8, %ymm8, %ymm9         /* + z*z */
    vsqrtps     %ymm9, %ymm9                /* len */

    vcmpltps    %ymm9, %ymm14, %ymm10       /* mask: 0.0f < len */
    vblendvps   %ymm10, %ymm9, %ymm15, %ymm9 /* safe_len */
    vdivps      %ymm9, %ymm15, %ymm9        /* 1.0f / safe_len */
    vblendvps   %ymm10, %ymm9, %ymm15, %ymm9 /* scale = (len > 0) ? inv : 1.0f */

    vmulps      %ymm9, %ymm6, %ymm6
    vmulps      %ymm9, %ymm7, %ymm7
    vmulps      %ymm9, %ymm8, %ymm8

    /* SoA3 -> AoS3 using the same self-inverse permutations. */
    vpermilps   $0x6C, %ymm6, %ymm6         /* [x0 x3 x2 x1] */
    vpermilps   $0xB1, %ymm7, %ymm7         /* [y1 y0 y3 y2] */
    vpermilps   $0xC6, %ymm8, %ymm8         /* [z2 z1 z0 z3] */

    vblendps    $0x22, %ymm7, %ymm6, %ymm3  /* [x0 y0 x2 x1] */
    vblendps    $0x44, %ymm8, %ymm3, %ymm3  /* a = [x0 y0 z0 x1 | x4 y4 z4 x5] */

    vblendps    $0x22, %ymm8, %ymm7, %ymm4  /* [y1 z1 y3 y2] */
    vblendps    $0x44, %ymm6, %ymm4, %ymm4  /* b = [y1 z1 x2 y2 | y5 z5 x6 y6] */

    vblendps    $0x22, %ymm6, %ymm8, %ymm5  /* [z2 x3 z0 z3] */
    vblendps    $0x44, %ymm7, %ymm5, %ymm5  /* c = [z2 x3 y3 z3 | z6 x7 y7 z7] */

    vperm2f128  $0x20, %ymm4, %ymm3, %ymm0  /* [a.lo, b.lo] */
    vperm2f128  $0x30, %ymm3, %ymm5, %ymm1  /* [c.lo, a.hi] */
    vperm2f128  $0x31, %ymm5, %ymm4, %ymm2  /* [b.hi, c.hi] */

    vmovups %ymm0, 0(%rdi)
    vmovups %ymm1, 32(%rdi)
    vmovups %ymm2, 64(%rdi)

    addq    $96, %rsi
    addq    $96, %rdi
    subq    $8, %rdx
    cmpq    $8, %rdx
    jae     .Lvn_loop8

.Lvn_tail:
    testq   %rdx, %rdx
    jz      .Lvn_done

    .p2align 4
.Lvn_tloop:
    vmovsd      0(%rsi), %xmm0
    vinsertps   $0x20, 8(%rsi), %xmm0, %xmm0 /* [x, y, z, 0] */
    vinsertps   $0x38, %xmm0, %xmm0, %xmm0   /* zero lane 3 */
    vmulps      %xmm0, %xmm0, %xmm1          /* [x^2, y^2, z^2, 0] */
    vhaddps     %xmm1, %xmm1, %xmm1
    vhaddps     %xmm1, %xmm1, %xmm1          /* len2 broadcast */
    vsqrtss     %xmm1, %xmm1, %xmm1          /* len */
    vcmpltss    %xmm1, %xmm14, %xmm2         /* 0.0f < len */
    vblendvps   %xmm2, %xmm1, %xmm15, %xmm1
    vdivss      %xmm1, %xmm15, %xmm1
    vblendvps   %xmm2, %xmm1, %xmm15, %xmm1
    vpermilps   $0x00, %xmm1, %xmm1
    vmulps      %xmm1, %xmm0, %xmm0

    vmovsd      %xmm0, 0(%rdi)
    vextractps  $2, %xmm0, 8(%rdi)

    addq    $12, %rsi
    addq    $12, %rdi
    decq    %rdx
    jnz     .Lvn_tloop

.Lvn_done:
    vzeroupper
.Lvn_ret:
    ret
    .size kn_vec3_normalize_batch_avx2, .-kn_vec3_normalize_batch_avx2


/*
 * void kn_mat4_mul_batch_avx2(
 *     float *out,        // %rdi (count * 16)
 *     const float *a,    // %rsi (count * 16, or 16 when broadcast_a != 0)
 *     const float *b,    // %rdx (count * 16)
 *     size_t count,      // %rcx
 *     int broadcast_a)   // %r8d
 *
 * Row-major 4x4 matrix multiply matching client/src/gltf.c m4_mul():
 *   out_row[i] = sum_k a[i,k] * b_row[k].
 * Supports unaligned pointers and aliasing (out == a, out == b, out == a == b).
 */
    .globl kn_mat4_mul_batch_avx2
    .type  kn_mat4_mul_batch_avx2, @function
    .p2align 4
kn_mat4_mul_batch_avx2:
    testq   %rcx, %rcx
    jz      .Lmm_ret

    testl   %r8d, %r8d
    jnz     .Lmm_bcast_entry

    .p2align 4
.Lmm_pair_loop:
    /* Load A and B completely before storing out so aliasing is always safe. */
    vmovups         0(%rsi),  %ymm4         /* A row0, row1 */
    vmovups         32(%rsi), %ymm5         /* A row2, row3 */
    vbroadcastf128  0(%rdx),  %ymm0         /* B row0 */
    vbroadcastf128  16(%rdx), %ymm1         /* B row1 */
    vbroadcastf128  32(%rdx), %ymm2         /* B row2 */
    vbroadcastf128  48(%rdx), %ymm3         /* B row3 */

    vpermilps   $0x00, %ymm4, %ymm6
    vpermilps   $0x55, %ymm4, %ymm7
    vpermilps   $0xAA, %ymm4, %ymm8
    vpermilps   $0xFF, %ymm4, %ymm9
    vmulps      %ymm0, %ymm6, %ymm10
    vfmadd231ps %ymm1, %ymm7, %ymm10
    vfmadd231ps %ymm2, %ymm8, %ymm10
    vfmadd231ps %ymm3, %ymm9, %ymm10

    vpermilps   $0x00, %ymm5, %ymm6
    vpermilps   $0x55, %ymm5, %ymm7
    vpermilps   $0xAA, %ymm5, %ymm8
    vpermilps   $0xFF, %ymm5, %ymm9
    vmulps      %ymm0, %ymm6, %ymm11
    vfmadd231ps %ymm1, %ymm7, %ymm11
    vfmadd231ps %ymm2, %ymm8, %ymm11
    vfmadd231ps %ymm3, %ymm9, %ymm11

    vmovups     %ymm10, 0(%rdi)
    vmovups     %ymm11, 32(%rdi)

    addq    $64, %rdi
    addq    $64, %rsi
    addq    $64, %rdx
    decq    %rcx
    jnz     .Lmm_pair_loop

    vzeroupper
    ret

    .p2align 4
.Lmm_bcast_entry:
    /* Hoist A outside the loop; also makes out == a safe. */
    vmovups 0(%rsi),  %ymm4                 /* A row0, row1 */
    vmovups 32(%rsi), %ymm5                 /* A row2, row3 */
    vpermilps   $0x00, %ymm4, %ymm6
    vpermilps   $0x55, %ymm4, %ymm7
    vpermilps   $0xAA, %ymm4, %ymm8
    vpermilps   $0xFF, %ymm4, %ymm9
    vpermilps   $0x00, %ymm5, %ymm12
    vpermilps   $0x55, %ymm5, %ymm13
    vpermilps   $0xAA, %ymm5, %ymm14
    vpermilps   $0xFF, %ymm5, %ymm15

    .p2align 4
.Lmm_bcast_loop:
    vbroadcastf128  0(%rdx),  %ymm0
    vbroadcastf128  16(%rdx), %ymm1
    vbroadcastf128  32(%rdx), %ymm2
    vbroadcastf128  48(%rdx), %ymm3

    vmulps      %ymm0, %ymm6, %ymm10
    vfmadd231ps %ymm1, %ymm7, %ymm10
    vfmadd231ps %ymm2, %ymm8, %ymm10
    vfmadd231ps %ymm3, %ymm9, %ymm10

    vmulps      %ymm0, %ymm12, %ymm11
    vfmadd231ps %ymm1, %ymm13, %ymm11
    vfmadd231ps %ymm2, %ymm14, %ymm11
    vfmadd231ps %ymm3, %ymm15, %ymm11

    vmovups     %ymm10, 0(%rdi)
    vmovups     %ymm11, 32(%rdi)

    addq    $64, %rdi
    addq    $64, %rdx
    decq    %rcx
    jnz     .Lmm_bcast_loop

    vzeroupper
.Lmm_ret:
    ret
    .size kn_mat4_mul_batch_avx2, .-kn_mat4_mul_batch_avx2


/*
 * void kn_vec3_cross_batch_avx2(
 *     float *out_xyz,        // %rdi
 *     const float *a_xyz,    // %rsi
 *     const float *b_xyz,    // %rdx
 *     size_t count)          // %rcx
 *
 * Computes count tightly packed float[3] cross products (out = a x b).
 * Processes 8 vectors (96 bytes = 3 exact YMM loads per input) per iteration
 * using self-inverse AoS3 <-> SoA3 permutations.
 * Handles unaligned pointers, arbitrary count, and exact aliasing
 * (out == a, out == b, or out == a == b).
 */
    .globl kn_vec3_cross_batch_avx2
    .type  kn_vec3_cross_batch_avx2, @function
    .p2align 4
kn_vec3_cross_batch_avx2:
    testq   %rcx, %rcx
    jz      .Lvc_ret

    cmpq    $8, %rcx
    jb      .Lvc_tail

    .p2align 4
.Lvc_loop8:
    /* Load 8 A vectors and convert AoS3 -> SoA3 into ymm13(ax), ymm14(ay), ymm15(az). */
    vmovups 0(%rsi),  %ymm0
    vmovups 32(%rsi), %ymm1
    vmovups 64(%rsi), %ymm2

    vperm2f128  $0x30, %ymm1, %ymm0, %ymm3  /* [x0 y0 z0 x1 | x4 y4 z4 x5] */
    vperm2f128  $0x21, %ymm2, %ymm0, %ymm4  /* [y1 z1 x2 y2 | y5 z5 x6 y6] */
    vperm2f128  $0x30, %ymm2, %ymm1, %ymm5  /* [z2 x3 y3 z3 | z6 x7 y7 z7] */

    vblendps    $0x44, %ymm4, %ymm3, %ymm13
    vblendps    $0x22, %ymm5, %ymm13, %ymm13
    vpermilps   $0x6C, %ymm13, %ymm13       /* ax */

    vblendps    $0x22, %ymm3, %ymm4, %ymm14
    vblendps    $0x44, %ymm5, %ymm14, %ymm14
    vpermilps   $0xB1, %ymm14, %ymm14       /* ay */

    vblendps    $0x22, %ymm4, %ymm5, %ymm15
    vblendps    $0x44, %ymm3, %ymm15, %ymm15
    vpermilps   $0xC6, %ymm15, %ymm15       /* az */

    /* Load 8 B vectors and convert AoS3 -> SoA3 into ymm6(bx), ymm7(by), ymm8(bz). */
    vmovups 0(%rdx),  %ymm0
    vmovups 32(%rdx), %ymm1
    vmovups 64(%rdx), %ymm2

    vperm2f128  $0x30, %ymm1, %ymm0, %ymm3
    vperm2f128  $0x21, %ymm2, %ymm0, %ymm4
    vperm2f128  $0x30, %ymm2, %ymm1, %ymm5

    vblendps    $0x44, %ymm4, %ymm3, %ymm6
    vblendps    $0x22, %ymm5, %ymm6, %ymm6
    vpermilps   $0x6C, %ymm6, %ymm6         /* bx */

    vblendps    $0x22, %ymm3, %ymm4, %ymm7
    vblendps    $0x44, %ymm5, %ymm7, %ymm7
    vpermilps   $0xB1, %ymm7, %ymm7         /* by */

    vblendps    $0x22, %ymm4, %ymm5, %ymm8
    vblendps    $0x44, %ymm3, %ymm8, %ymm8
    vpermilps   $0xC6, %ymm8, %ymm8         /* bz */

    /* cx = ay*bz - az*by, cy = az*bx - ax*bz, cz = ax*by - ay*bx. */
    vmulps      %ymm15, %ymm7, %ymm0
    vfmsub231ps %ymm14, %ymm8, %ymm0        /* cx */

    vmulps      %ymm13, %ymm8, %ymm1
    vfmsub231ps %ymm15, %ymm6, %ymm1        /* cy */

    vmulps      %ymm14, %ymm6, %ymm2
    vfmsub231ps %ymm13, %ymm7, %ymm2        /* cz */

    /* SoA3 -> AoS3 using the same self-inverse permutations. */
    vpermilps   $0x6C, %ymm0, %ymm0
    vpermilps   $0xB1, %ymm1, %ymm1
    vpermilps   $0xC6, %ymm2, %ymm2

    vblendps    $0x22, %ymm1, %ymm0, %ymm3
    vblendps    $0x44, %ymm2, %ymm3, %ymm3

    vblendps    $0x22, %ymm2, %ymm1, %ymm4
    vblendps    $0x44, %ymm0, %ymm4, %ymm4

    vblendps    $0x22, %ymm0, %ymm2, %ymm5
    vblendps    $0x44, %ymm1, %ymm5, %ymm5

    vperm2f128  $0x20, %ymm4, %ymm3, %ymm0
    vperm2f128  $0x30, %ymm3, %ymm5, %ymm1
    vperm2f128  $0x31, %ymm5, %ymm4, %ymm2

    vmovups %ymm0, 0(%rdi)
    vmovups %ymm1, 32(%rdi)
    vmovups %ymm2, 64(%rdi)

    addq    $96, %rsi
    addq    $96, %rdx
    addq    $96, %rdi
    subq    $8, %rcx
    cmpq    $8, %rcx
    jae     .Lvc_loop8

.Lvc_tail:
    testq   %rcx, %rcx
    jz      .Lvc_done

    .p2align 4
.Lvc_tloop:
    vmovsd      0(%rsi), %xmm0
    vinsertps   $0x20, 8(%rsi), %xmm0, %xmm0 /* [ax, ay, az, 0] */
    vmovsd      0(%rdx), %xmm1
    vinsertps   $0x20, 8(%rdx), %xmm1, %xmm1 /* [bx, by, bz, 0] */

    vpermilps   $0xC9, %xmm0, %xmm2          /* a.yzx */
    vpermilps   $0xD2, %xmm1, %xmm3          /* b.zxy */
    vpermilps   $0xD2, %xmm0, %xmm4          /* a.zxy */
    vpermilps   $0xC9, %xmm1, %xmm5          /* b.yzx */

    vmulps      %xmm5, %xmm4, %xmm0          /* a.zxy * b.yzx */
    vfmsub231ps %xmm3, %xmm2, %xmm0          /* a.yzx * b.zxy - a.zxy * b.yzx */

    vmovsd      %xmm0, 0(%rdi)
    vextractps  $2, %xmm0, 8(%rdi)

    addq    $12, %rsi
    addq    $12, %rdx
    addq    $12, %rdi
    decq    %rcx
    jnz     .Lvc_tloop

.Lvc_done:
    vzeroupper
.Lvc_ret:
    ret
    .size kn_vec3_cross_batch_avx2, .-kn_vec3_cross_batch_avx2


/*
 * void kn_mat4_transpose4_avx2(
 *     float out[64],      // %rdi
 *     const float in[64]) // %rsi
 *
 * Transposes 4 contiguous 4x4 float matrices simultaneously (two pairs in
 * 256-bit YMM lanes). Loads all 4 matrices into registers before storing so
 * out == in and arbitrary overlap within the 64-float span are safe.
 */
    .globl kn_mat4_transpose4_avx2
    .type  kn_mat4_transpose4_avx2, @function
    .p2align 4
kn_mat4_transpose4_avx2:
    /* Load pair 0: matrices 0 (lo 128) and 1 (hi 128). */
    vmovups     0(%rsi), %xmm0
    vinsertf128 $1, 64(%rsi), %ymm0, %ymm0
    vmovups     16(%rsi), %xmm1
    vinsertf128 $1, 80(%rsi), %ymm1, %ymm1
    vmovups     32(%rsi), %xmm2
    vinsertf128 $1, 96(%rsi), %ymm2, %ymm2
    vmovups     48(%rsi), %xmm3
    vinsertf128 $1, 112(%rsi), %ymm3, %ymm3

    /* Load pair 1: matrices 2 (lo 128) and 3 (hi 128). */
    vmovups     128(%rsi), %xmm8
    vinsertf128 $1, 192(%rsi), %ymm8, %ymm8
    vmovups     144(%rsi), %xmm9
    vinsertf128 $1, 208(%rsi), %ymm9, %ymm9
    vmovups     160(%rsi), %xmm10
    vinsertf128 $1, 224(%rsi), %ymm10, %ymm10
    vmovups     176(%rsi), %xmm11
    vinsertf128 $1, 240(%rsi), %ymm11, %ymm11

    /* Transpose pair 0 in place into ymm0..ymm3. */
    vunpcklps   %ymm1, %ymm0, %ymm4
    vunpckhps   %ymm1, %ymm0, %ymm5
    vunpcklps   %ymm3, %ymm2, %ymm6
    vunpckhps   %ymm3, %ymm2, %ymm7
    vshufps     $0x44, %ymm6, %ymm4, %ymm0
    vshufps     $0xEE, %ymm6, %ymm4, %ymm1
    vshufps     $0x44, %ymm7, %ymm5, %ymm2
    vshufps     $0xEE, %ymm7, %ymm5, %ymm3

    /* Transpose pair 1 in place into ymm8..ymm11. */
    vunpcklps   %ymm9, %ymm8, %ymm4
    vunpckhps   %ymm9, %ymm8, %ymm5
    vunpcklps   %ymm11, %ymm10, %ymm6
    vunpckhps   %ymm11, %ymm10, %ymm7
    vshufps     $0x44, %ymm6, %ymm4, %ymm8
    vshufps     $0xEE, %ymm6, %ymm4, %ymm9
    vshufps     $0x44, %ymm7, %ymm5, %ymm10
    vshufps     $0xEE, %ymm7, %ymm5, %ymm11

    /* Store pair 0. */
    vmovups       %xmm0, 0(%rdi)
    vextractf128  $1, %ymm0, 64(%rdi)
    vmovups       %xmm1, 16(%rdi)
    vextractf128  $1, %ymm1, 80(%rdi)
    vmovups       %xmm2, 32(%rdi)
    vextractf128  $1, %ymm2, 96(%rdi)
    vmovups       %xmm3, 48(%rdi)
    vextractf128  $1, %ymm3, 112(%rdi)

    /* Store pair 1. */
    vmovups       %xmm8, 128(%rdi)
    vextractf128  $1, %ymm8, 192(%rdi)
    vmovups       %xmm9, 144(%rdi)
    vextractf128  $1, %ymm9, 208(%rdi)
    vmovups       %xmm10, 160(%rdi)
    vextractf128  $1, %ymm10, 224(%rdi)
    vmovups       %xmm11, 176(%rdi)
    vextractf128  $1, %ymm11, 240(%rdi)

    vzeroupper
    ret
    .size kn_mat4_transpose4_avx2, .-kn_mat4_transpose4_avx2


/*
 * void kn_mat4_trs_batch_avx2(
 *     float *out_mats,      // %rdi (count * 16, row-major 4x4)
 *     const float *trans,   // %rsi (count * 3)
 *     const float *quats,   // %rdx (count * 4, x, y, z, w)
 *     const float *scales,  // %rcx (count * 3)
 *     size_t count)         // %r8
 *
 * Constructs count row-major 4x4 TRS matrices (T * R(q) * S, translation in
 * m[3], m[7], m[11]) matching client/src/gltf.c quaternion rotation order.
 * Processes 8 matrices per YMM iteration with zero stack spills and full
 * aliasing safety (all inputs loaded before storing).
 */
    .globl kn_mat4_trs_batch_avx2
    .type  kn_mat4_trs_batch_avx2, @function
    .p2align 4
kn_mat4_trs_batch_avx2:
    testq   %r8, %r8
    jz      .Ltrs_ret

    movl    $0x3f800000, %eax   /* 1.0f */

    cmpq    $8, %r8
    jb      .Ltrs_tail

    .p2align 4
.Ltrs_loop8:
    /* Load 8 quaternions and transpose AoS4 -> SoA4 into ymm0(x), ymm1(y), ymm2(z), ymm3(w). */
    vmovups     0(%rdx), %xmm4
    vinsertf128 $1, 64(%rdx), %ymm4, %ymm4
    vmovups     16(%rdx), %xmm5
    vinsertf128 $1, 80(%rdx), %ymm5, %ymm5
    vmovups     32(%rdx), %xmm6
    vinsertf128 $1, 96(%rdx), %ymm6, %ymm6
    vmovups     48(%rdx), %xmm7
    vinsertf128 $1, 112(%rdx), %ymm7, %ymm7

    vunpcklps   %ymm5, %ymm4, %ymm8
    vunpckhps   %ymm5, %ymm4, %ymm9
    vunpcklps   %ymm7, %ymm6, %ymm10
    vunpckhps   %ymm7, %ymm6, %ymm11
    vshufps     $0x44, %ymm10, %ymm8, %ymm0     /* x */
    vshufps     $0xEE, %ymm10, %ymm8, %ymm1     /* y */
    vshufps     $0x44, %ymm11, %ymm9, %ymm2     /* z */
    vshufps     $0xEE, %ymm11, %ymm9, %ymm3     /* w */

    /* Products matching scalar quat-to-matrix formula (no FMA for bit parity). */
    vaddps      %ymm0, %ymm0, %ymm4             /* x2 */
    vaddps      %ymm1, %ymm1, %ymm5             /* y2 */
    vaddps      %ymm2, %ymm2, %ymm6             /* z2 */

    vmulps      %ymm4, %ymm3, %ymm13            /* wx */
    vmulps      %ymm5, %ymm3, %ymm14            /* wy */
    vmulps      %ymm6, %ymm3, %ymm15            /* wz */

    vmulps      %ymm5, %ymm1, %ymm7             /* yy */
    vmulps      %ymm6, %ymm1, %ymm8             /* yz */
    vmulps      %ymm6, %ymm2, %ymm9             /* zz */
    vmulps      %ymm4, %ymm0, %ymm10            /* xx */
    vmulps      %ymm5, %ymm0, %ymm11            /* xy */
    vmulps      %ymm6, %ymm0, %ymm12            /* xz */

    /* Rotation entries (unscaled). */
    vmovd           %eax, %xmm0
    vbroadcastss    %xmm0, %ymm0                /* 1.0f */

    vaddps      %ymm9, %ymm7, %ymm1             /* yy + zz */
    vsubps      %ymm1, %ymm0, %ymm1             /* r00 */
    vsubps      %ymm15, %ymm11, %ymm2           /* r01 = xy - wz */
    vaddps      %ymm14, %ymm12, %ymm3           /* r02 = xz + wy */

    vaddps      %ymm15, %ymm11, %ymm4           /* r10 = xy + wz */
    vaddps      %ymm9, %ymm10, %ymm5            /* xx + zz */
    vsubps      %ymm5, %ymm0, %ymm5             /* r11 */
    vsubps      %ymm13, %ymm8, %ymm6            /* r12 = yz - wx */

    vsubps      %ymm14, %ymm12, %ymm12          /* r20 = xz - wy */
    vaddps      %ymm13, %ymm8, %ymm8            /* r21 = yz + wx */
    vaddps      %ymm7, %ymm10, %ymm10           /* xx + yy */
    vsubps      %ymm10, %ymm0, %ymm10           /* r22 */

    /* Deinterleave 8 scales (96 bytes) into ymm0(sx), ymm7(sy), ymm9(sz). */
    vmovups     0(%rcx),  %ymm0
    vmovups     32(%rcx), %ymm7
    vmovups     64(%rcx), %ymm9

    vperm2f128  $0x30, %ymm7, %ymm0, %ymm11
    vperm2f128  $0x21, %ymm9, %ymm0, %ymm13
    vperm2f128  $0x30, %ymm9, %ymm7, %ymm14

    vblendps    $0x44, %ymm13, %ymm11, %ymm0
    vblendps    $0x22, %ymm14, %ymm0, %ymm0
    vpermilps   $0x6C, %ymm0, %ymm0             /* sx */

    vblendps    $0x22, %ymm11, %ymm13, %ymm7
    vblendps    $0x44, %ymm14, %ymm7, %ymm7
    vpermilps   $0xB1, %ymm7, %ymm7             /* sy */

    vblendps    $0x22, %ymm13, %ymm14, %ymm9
    vblendps    $0x44, %ymm11, %ymm9, %ymm9
    vpermilps   $0xC6, %ymm9, %ymm9             /* sz */

    vmulps      %ymm0, %ymm1, %ymm1             /* m00 */
    vmulps      %ymm0, %ymm4, %ymm4             /* m10 */
    vmulps      %ymm0, %ymm12, %ymm12           /* m20 */

    vmulps      %ymm7, %ymm2, %ymm2             /* m01 */
    vmulps      %ymm7, %ymm5, %ymm5             /* m11 */
    vmulps      %ymm7, %ymm8, %ymm8             /* m21 */

    vmulps      %ymm9, %ymm3, %ymm3             /* m02 */
    vmulps      %ymm9, %ymm6, %ymm6             /* m12 */
    vmulps      %ymm9, %ymm10, %ymm10           /* m22 */

    /* Deinterleave 8 translations (96 bytes) into ymm13(tx), ymm14(ty), ymm15(tz). */
    vmovups     0(%rsi),  %ymm0
    vmovups     32(%rsi), %ymm7
    vmovups     64(%rsi), %ymm9

    vperm2f128  $0x30, %ymm7, %ymm0, %ymm11
    vperm2f128  $0x21, %ymm9, %ymm0, %ymm13
    vperm2f128  $0x30, %ymm9, %ymm7, %ymm14

    vblendps    $0x44, %ymm13, %ymm11, %ymm0
    vblendps    $0x22, %ymm14, %ymm0, %ymm0
    vpermilps   $0x6C, %ymm0, %ymm0             /* tx */

    vblendps    $0x22, %ymm11, %ymm13, %ymm7
    vblendps    $0x44, %ymm14, %ymm7, %ymm7
    vpermilps   $0xB1, %ymm7, %ymm7             /* ty */

    vblendps    $0x22, %ymm13, %ymm14, %ymm9
    vblendps    $0x44, %ymm11, %ymm9, %ymm9
    vpermilps   $0xC6, %ymm9, %ymm15            /* tz */

    vmovaps     %ymm0, %ymm13                   /* tx */
    vmovaps     %ymm7, %ymm14                   /* ty */

    /* Store row 0: (m00, m01, m02, tx). */
    vunpcklps   %ymm2, %ymm1, %ymm0
    vunpckhps   %ymm2, %ymm1, %ymm7
    vunpcklps   %ymm13, %ymm3, %ymm9
    vunpckhps   %ymm13, %ymm3, %ymm11
    vshufps     $0x44, %ymm9, %ymm0, %ymm1
    vshufps     $0xEE, %ymm9, %ymm0, %ymm2
    vshufps     $0x44, %ymm11, %ymm7, %ymm3
    vshufps     $0xEE, %ymm11, %ymm7, %ymm13
    vmovups       %xmm1, 0(%rdi)
    vextractf128  $1, %ymm1, 256(%rdi)
    vmovups       %xmm2, 64(%rdi)
    vextractf128  $1, %ymm2, 320(%rdi)
    vmovups       %xmm3, 128(%rdi)
    vextractf128  $1, %ymm3, 384(%rdi)
    vmovups       %xmm13, 192(%rdi)
    vextractf128  $1, %ymm13, 448(%rdi)

    /* Store row 1: (m10, m11, m12, ty). */
    vunpcklps   %ymm5, %ymm4, %ymm0
    vunpckhps   %ymm5, %ymm4, %ymm7
    vunpcklps   %ymm14, %ymm6, %ymm9
    vunpckhps   %ymm14, %ymm6, %ymm11
    vshufps     $0x44, %ymm9, %ymm0, %ymm4
    vshufps     $0xEE, %ymm9, %ymm0, %ymm5
    vshufps     $0x44, %ymm11, %ymm7, %ymm6
    vshufps     $0xEE, %ymm11, %ymm7, %ymm14
    vmovups       %xmm4, 16(%rdi)
    vextractf128  $1, %ymm4, 272(%rdi)
    vmovups       %xmm5, 80(%rdi)
    vextractf128  $1, %ymm5, 336(%rdi)
    vmovups       %xmm6, 144(%rdi)
    vextractf128  $1, %ymm6, 400(%rdi)
    vmovups       %xmm14, 208(%rdi)
    vextractf128  $1, %ymm14, 464(%rdi)

    /* Store row 2: (m20, m21, m22, tz). */
    vunpcklps   %ymm8, %ymm12, %ymm0
    vunpckhps   %ymm8, %ymm12, %ymm7
    vunpcklps   %ymm15, %ymm10, %ymm9
    vunpckhps   %ymm15, %ymm10, %ymm11
    vshufps     $0x44, %ymm9, %ymm0, %ymm12
    vshufps     $0xEE, %ymm9, %ymm0, %ymm8
    vshufps     $0x44, %ymm11, %ymm7, %ymm10
    vshufps     $0xEE, %ymm11, %ymm7, %ymm15
    vmovups       %xmm12, 32(%rdi)
    vextractf128  $1, %ymm12, 288(%rdi)
    vmovups       %xmm8, 96(%rdi)
    vextractf128  $1, %ymm8, 352(%rdi)
    vmovups       %xmm10, 160(%rdi)
    vextractf128  $1, %ymm10, 416(%rdi)
    vmovups       %xmm15, 224(%rdi)
    vextractf128  $1, %ymm15, 480(%rdi)

    /* Store row 3: (0, 0, 0, 1). */
    vxorps      %xmm0, %xmm0, %xmm0
    vinsertps   $0x30, %xmm0, %xmm0, %xmm0
    vmovd       %eax, %xmm1
    vinsertps   $0x30, %xmm1, %xmm0, %xmm0
    vmovups     %xmm0, 48(%rdi)
    vmovups     %xmm0, 112(%rdi)
    vmovups     %xmm0, 176(%rdi)
    vmovups     %xmm0, 240(%rdi)
    vmovups     %xmm0, 304(%rdi)
    vmovups     %xmm0, 368(%rdi)
    vmovups     %xmm0, 432(%rdi)
    vmovups     %xmm0, 496(%rdi)

    addq    $96, %rsi
    addq    $128, %rdx
    addq    $96, %rcx
    addq    $512, %rdi
    subq    $8, %r8
    cmpq    $8, %r8
    jae     .Ltrs_loop8

.Ltrs_tail:
    testq   %r8, %r8
    jz      .Ltrs_done

    vmovd   %eax, %xmm14            /* 1.0f */
    vxorps  %xmm15, %xmm15, %xmm15  /* 0.0f */
    vinsertps $0x30, %xmm14, %xmm15, %xmm15 /* [0, 0, 0, 1] */

    .p2align 4
.Ltrs_tloop:
    vmovups 0(%rdx), %xmm0          /* [x, y, z, w] */
    vmovsd  0(%rcx), %xmm11
    vinsertps $0x20, 8(%rcx), %xmm11, %xmm11 /* [sx, sy, sz, 0] */
    vmovsd  0(%rsi), %xmm12
    vinsertps $0x20, 8(%rsi), %xmm12, %xmm12 /* [tx, ty, tz, 0] */

    vaddss  %xmm0, %xmm0, %xmm4     /* x2 */
    vpermilps $0x55, %xmm0, %xmm1   /* y */
    vpermilps $0xAA, %xmm0, %xmm2   /* z */
    vpermilps $0xFF, %xmm0, %xmm3   /* w */
    vaddss  %xmm1, %xmm1, %xmm5     /* y2 */
    vaddss  %xmm2, %xmm2, %xmm6     /* z2 */

    vmulss  %xmm4, %xmm0, %xmm7     /* xx */
    vmulss  %xmm5, %xmm0, %xmm8     /* xy */
    vmulss  %xmm6, %xmm0, %xmm9     /* xz */
    vmulss  %xmm5, %xmm1, %xmm10    /* yy */
    vmulss  %xmm6, %xmm1, %xmm13    /* yz */
    vmulss  %xmm6, %xmm2, %xmm1     /* zz */

    vmulss  %xmm4, %xmm3, %xmm4     /* wx */
    vmulss  %xmm5, %xmm3, %xmm5     /* wy */
    vmulss  %xmm6, %xmm3, %xmm6     /* wz */

    vpermilps $0x00, %xmm11, %xmm0  /* sx */
    vpermilps $0x55, %xmm11, %xmm2  /* sy */
    vpermilps $0xAA, %xmm11, %xmm3  /* sz */

    /* Row 0 */
    vaddss  %xmm1, %xmm10, %xmm11
    vsubss  %xmm11, %xmm14, %xmm11
    vmulss  %xmm0, %xmm11, %xmm11
    vmovss  %xmm11, 0(%rdi)

    vsubss  %xmm6, %xmm8, %xmm11
    vmulss  %xmm2, %xmm11, %xmm11
    vmovss  %xmm11, 4(%rdi)

    vaddss  %xmm5, %xmm9, %xmm11
    vmulss  %xmm3, %xmm11, %xmm11
    vmovss  %xmm11, 8(%rdi)

    vmovss  %xmm12, 12(%rdi)

    /* Row 1 */
    vaddss  %xmm6, %xmm8, %xmm11
    vmulss  %xmm0, %xmm11, %xmm11
    vmovss  %xmm11, 16(%rdi)

    vaddss  %xmm1, %xmm7, %xmm11
    vsubss  %xmm11, %xmm14, %xmm11
    vmulss  %xmm2, %xmm11, %xmm11
    vmovss  %xmm11, 20(%rdi)

    vsubss  %xmm4, %xmm13, %xmm11
    vmulss  %xmm3, %xmm11, %xmm11
    vmovss  %xmm11, 24(%rdi)

    vextractps $1, %xmm12, 28(%rdi)

    /* Row 2 */
    vsubss  %xmm5, %xmm9, %xmm11
    vmulss  %xmm0, %xmm11, %xmm11
    vmovss  %xmm11, 32(%rdi)

    vaddss  %xmm4, %xmm13, %xmm11
    vmulss  %xmm2, %xmm11, %xmm11
    vmovss  %xmm11, 36(%rdi)

    vaddss  %xmm10, %xmm7, %xmm11
    vsubss  %xmm11, %xmm14, %xmm11
    vmulss  %xmm3, %xmm11, %xmm11
    vmovss  %xmm11, 40(%rdi)

    vextractps $2, %xmm12, 44(%rdi)

    /* Row 3 */
    vmovups %xmm15, 48(%rdi)

    addq    $12, %rsi
    addq    $16, %rdx
    addq    $12, %rcx
    addq    $64, %rdi
    decq    %r8
    jnz     .Ltrs_tloop

.Ltrs_done:
    vzeroupper
.Ltrs_ret:
    ret
    .size kn_mat4_trs_batch_avx2, .-kn_mat4_trs_batch_avx2


/*
 * void kn_aabb_merge_batch_avx2(
 *     float out_min[3],     // %rdi
 *     float out_max[3],     // %rsi
 *     const float *in_boxes,// %rdx (min[3], max[3] pairs)
 *     size_t stride_bytes,  // %rcx (24 when tightly packed)
 *     size_t count)         // %r8
 *
 * Merges count AABBs into one enclosing [3] min/max box.
 * Uses AT&T operand order `vminps %acc, %x, %acc` = (x < acc) ? x : acc so
 * NaN inputs leave the accumulator unchanged, matching the scalar kernel.
 * Fast path for stride_bytes == 24 processes 4 boxes (96 bytes = 3 exact YMM
 * loads) per iteration with zero inner-loop shuffles.
 */
    .globl kn_aabb_merge_batch_avx2
    .type  kn_aabb_merge_batch_avx2, @function
    .p2align 4
kn_aabb_merge_batch_avx2:
    movl            $0x7f7fffff, %eax       /* FLT_MAX */
    vmovd           %eax, %xmm0
    vbroadcastss    %xmm0, %ymm0            /* min acc 0 */
    movl            $0xff7fffff, %eax       /* -FLT_MAX */
    vmovd           %eax, %xmm3
    vbroadcastss    %xmm3, %ymm3            /* max acc 0 */

    testq   %r8, %r8
    jz      .Lam_store_xmm

    cmpq    $24, %rcx
    jne     .Lam_strided

    cmpq    $4, %r8
    jb      .Lam_tail

    vmovaps %ymm0, %ymm1                    /* min acc 1 (offset 32) */
    vmovaps %ymm0, %ymm2                    /* min acc 2 (offset 64) */
    vmovaps %ymm3, %ymm4                    /* max acc 1 (offset 32) */
    vmovaps %ymm3, %ymm5                    /* max acc 2 (offset 64) */

    .p2align 4
.Lam_loop4:
    vmovups 0(%rdx),  %ymm6
    vmovups 32(%rdx), %ymm7
    vmovups 64(%rdx), %ymm8

    vminps  %ymm0, %ymm6, %ymm0
    vminps  %ymm1, %ymm7, %ymm1
    vminps  %ymm2, %ymm8, %ymm2
    vmaxps  %ymm3, %ymm6, %ymm3
    vmaxps  %ymm4, %ymm7, %ymm4
    vmaxps  %ymm5, %ymm8, %ymm5

    addq    $96, %rdx
    subq    $4, %r8
    cmpq    $4, %r8
    jae     .Lam_loop4

    /*
     * Reduce fixed-polarity lanes:
     *   phase 0: [mn0x mn0y mn0z mx0x | mx0y mx0z mn1x mn1y]
     *   phase 1: [mn1z mx1x mx1y mx1z | mn2x mn2y mn2z mx2x]
     *   phase 2: [mx2y mx2z mn3x mn3y | mn3z mx3x mx3y mx3z]
     */
    vextractf128    $1, %ymm0, %xmm7        /* [_, _, mn1x, mn1y] */
    vextractf128    $1, %ymm1, %xmm9        /* [mn2x, mn2y, mn2z, _] */
    vextractf128    $1, %ymm2, %xmm11       /* [mn3z, _, _, _] */
    vminps          %xmm9, %xmm0, %xmm0     /* [min02x, min02y, min02z, _] */
    vshufps         $0x0E, %xmm1, %xmm7, %xmm7   /* [mn1x, mn1y, mn1z, mn1z] */
    vshufps         $0x0E, %xmm11, %xmm2, %xmm10 /* [mn3x, mn3y, mn3z, mn3z] */
    vminps          %xmm10, %xmm7, %xmm7    /* [min13x, min13y, min13z, _] */
    vminps          %xmm7, %xmm0, %xmm0     /* [min_x, min_y, min_z, _] */

    vextractf128    $1, %ymm3, %xmm7        /* [mx0y, mx0z, _, _] */
    vextractf128    $1, %ymm4, %xmm9        /* [_, _, _, mx2x] */
    vextractf128    $1, %ymm5, %xmm11       /* [_, mx3x, mx3y, mx3z] */
    vmaxps          %xmm9, %xmm3, %xmm3     /* [_, _, _, max02x] */
    vmaxps          %xmm5, %xmm7, %xmm7     /* [max02y, max02z, _, _] */
    vshufps         $0x4F, %xmm7, %xmm3, %xmm3   /* [max02x, max02x, max02y, max02z] */
    vpermilps       $0xF9, %xmm3, %xmm3          /* [max02x, max02y, max02z, max02z] */
    vmaxps          %xmm11, %xmm4, %xmm4    /* [_, max13x, max13y, max13z] */
    vpermilps       $0xF9, %xmm4, %xmm4          /* [max13x, max13y, max13z, max13z] */
    vmaxps          %xmm4, %xmm3, %xmm3     /* [max_x, max_y, max_z, _] */

.Lam_tail:
    testq   %r8, %r8
    jz      .Lam_store_xmm

    .p2align 4
.Lam_strided:
    vmovsd      0(%rdx), %xmm6
    vinsertps   $0x20, 8(%rdx), %xmm6, %xmm6
    vmovsd      12(%rdx), %xmm7
    vinsertps   $0x20, 20(%rdx), %xmm7, %xmm7
    vminps      %xmm0, %xmm6, %xmm0
    vmaxps      %xmm3, %xmm7, %xmm3
    addq        %rcx, %rdx
    decq        %r8
    jnz         .Lam_strided

.Lam_store_xmm:
    vmovsd      %xmm0, 0(%rdi)
    vextractps  $2, %xmm0, 8(%rdi)
    vmovsd      %xmm3, 0(%rsi)
    vextractps  $2, %xmm3, 8(%rsi)
    vzeroupper
    ret
    .size kn_aabb_merge_batch_avx2, .-kn_aabb_merge_batch_avx2


/*
 * void kn_vec4_dot_batch_avx2(
 *     float *out,         // %rdi (count floats)
 *     const float *a,     // %rsi (count * 4 floats)
 *     const float *b,     // %rdx (count * 4 floats, or 4 floats if broadcast_b)
 *     size_t count,       // %rcx
 *     int broadcast_b)    // %r8d
 *
 * Computes 8 4-component float dot products per YMM iteration with zero stack
 * usage. Broadcast mode transposes AoS4 -> SoA4 and runs 1 vmulps + 3 FMA.
 * General mode runs 4 vmulps + pure shuffle/add tree (no slow vhaddps).
 * Loads all inputs of each batch before storing so out == a and out == b work.
 */
    .globl kn_vec4_dot_batch_avx2
    .type  kn_vec4_dot_batch_avx2, @function
    .p2align 4
kn_vec4_dot_batch_avx2:
    testq   %rcx, %rcx
    jz      .Lvdot_ret

    testl   %r8d, %r8d
    jnz     .Lvdot_bcast

    cmpq    $8, %rcx
    jb      .Lvdot_tail

    vmovdqu .Lvdot_perm(%rip), %ymm15

    .p2align 4
.Lvdot_loop8:
    vmovups     0(%rsi),  %ymm0
    vmovups     32(%rsi), %ymm1
    vmovups     64(%rsi), %ymm2
    vmovups     96(%rsi), %ymm3

    vmulps      0(%rdx),  %ymm0, %ymm0      /* [v0 | v1] */
    vmulps      32(%rdx), %ymm1, %ymm1      /* [v2 | v3] */
    vmulps      64(%rdx), %ymm2, %ymm2      /* [v4 | v5] */
    vmulps      96(%rdx), %ymm3, %ymm3      /* [v6 | v7] */

    vshufps     $0x88, %ymm1, %ymm0, %ymm4  /* [x0 z0 x2 z2 | x1 z1 x3 z3] */
    vshufps     $0xDD, %ymm1, %ymm0, %ymm5  /* [y0 w0 y2 w2 | y1 w1 y3 w3] */
    vaddps      %ymm5, %ymm4, %ymm0         /* [x0+y0 z0+w0 x2+y2 z2+w2 | ...] */

    vshufps     $0x88, %ymm3, %ymm2, %ymm6  /* [x4 z4 x6 z6 | x5 z5 x7 z7] */
    vshufps     $0xDD, %ymm3, %ymm2, %ymm7  /* [y4 w4 y6 w6 | y5 w5 y7 w7] */
    vaddps      %ymm7, %ymm6, %ymm2         /* [x4+y4 z4+w4 x6+y6 z6+w6 | ...] */

    vshufps     $0x88, %ymm2, %ymm0, %ymm4  /* [xy0 xy2 xy4 xy6 | xy1 xy3 xy5 xy7] */
    vshufps     $0xDD, %ymm2, %ymm0, %ymm5  /* [zw0 zw2 zw4 zw6 | zw1 zw3 zw5 zw7] */
    vaddps      %ymm5, %ymm4, %ymm0         /* [d0 d2 d4 d6 | d1 d3 d5 d7] */

    vpermd      %ymm0, %ymm15, %ymm0        /* [d0 d1 d2 d3 d4 d5 d6 d7] */
    vmovups     %ymm0, 0(%rdi)

    addq    $128, %rsi
    addq    $128, %rdx
    addq    $32,  %rdi
    subq    $8,   %rcx
    cmpq    $8,   %rcx
    jae     .Lvdot_loop8

.Lvdot_tail:
    testq   %rcx, %rcx
    jz      .Lvdot_done

    .p2align 4
.Lvdot_tloop:
    vmovups     0(%rsi), %xmm0
    vmulps      0(%rdx), %xmm0, %xmm0
    vshufps     $0x4E, %xmm0, %xmm0, %xmm1  /* [z w x y] */
    vaddps      %xmm1, %xmm0, %xmm0         /* [x+z y+w _ _] */
    vshufps     $0x01, %xmm0, %xmm0, %xmm1  /* [y+w _ _ _] */
    vaddss      %xmm1, %xmm0, %xmm0         /* [x+y+z+w] */
    vmovss      %xmm0, 0(%rdi)

    addq    $16, %rsi
    addq    $16, %rdx
    addq    $4,  %rdi
    decq    %rcx
    jnz     .Lvdot_tloop

.Lvdot_done:
    vzeroupper
.Lvdot_ret:
    ret

.Lvdot_bcast:
    vbroadcastss 0(%rdx),  %ymm12           /* bx */
    vbroadcastss 4(%rdx),  %ymm13           /* by */
    vbroadcastss 8(%rdx),  %ymm14           /* bz */
    vbroadcastss 12(%rdx), %ymm15           /* bw */
    vmovups      0(%rdx),  %xmm11           /* b for tail */

    cmpq    $8, %rcx
    jb      .Lvdot_btail

    .p2align 4
.Lvdot_bloop8:
    vmovups     0(%rsi),  %xmm0
    vinsertf128 $1, 64(%rsi),  %ymm0, %ymm0
    vmovups     16(%rsi), %xmm1
    vinsertf128 $1, 80(%rsi),  %ymm1, %ymm1
    vmovups     32(%rsi), %xmm2
    vinsertf128 $1, 96(%rsi),  %ymm2, %ymm2
    vmovups     48(%rsi), %xmm3
    vinsertf128 $1, 112(%rsi), %ymm3, %ymm3

    vunpcklps   %ymm1, %ymm0, %ymm4
    vunpckhps   %ymm1, %ymm0, %ymm5
    vunpcklps   %ymm3, %ymm2, %ymm6
    vunpckhps   %ymm3, %ymm2, %ymm7
    vshufps     $0x44, %ymm6, %ymm4, %ymm0  /* x[0..7] */
    vshufps     $0xEE, %ymm6, %ymm4, %ymm1  /* y[0..7] */
    vshufps     $0x44, %ymm7, %ymm5, %ymm2  /* z[0..7] */
    vshufps     $0xEE, %ymm7, %ymm5, %ymm3  /* w[0..7] */

    vmulps      %ymm12, %ymm0, %ymm0
    vfmadd231ps %ymm13, %ymm1, %ymm0
    vfmadd231ps %ymm14, %ymm2, %ymm0
    vfmadd231ps %ymm15, %ymm3, %ymm0
    vmovups     %ymm0, 0(%rdi)

    addq    $128, %rsi
    addq    $32,  %rdi
    subq    $8,   %rcx
    cmpq    $8,   %rcx
    jae     .Lvdot_bloop8

.Lvdot_btail:
    testq   %rcx, %rcx
    jz      .Lvdot_done

    .p2align 4
.Lvdot_btloop:
    vmovups     0(%rsi), %xmm0
    vmulps      %xmm11, %xmm0, %xmm0
    vshufps     $0x4E, %xmm0, %xmm0, %xmm1
    vaddps      %xmm1, %xmm0, %xmm0
    vshufps     $0x01, %xmm0, %xmm0, %xmm1
    vaddss      %xmm1, %xmm0, %xmm0
    vmovss      %xmm0, 0(%rdi)

    addq    $16, %rsi
    addq    $4,  %rdi
    decq    %rcx
    jnz     .Lvdot_btloop

    vzeroupper
    ret
    .size kn_vec4_dot_batch_avx2, .-kn_vec4_dot_batch_avx2


/*
 * void kn_vec3_scale_add_batch_avx2(
 *     float *out_xyz,      // %rdi (count * 3 floats)
 *     const float *a_xyz,  // %rsi (count * 3 floats)
 *     const float *b_xyz,  // %rdx (count * 3 floats)
 *     float s,             // %xmm0
 *     size_t count)        // %rcx
 *
 * Computes out[i] = a[i] + s * b[i] for i = 0 .. count*3 - 1 using fused
 * AVX2+FMA. Unrolled 4x YMM (32 floats / 128 bytes per iter) with 8-float YMM,
 * 4-float XMM, and scalar tails. Zero stack usage; safe for out == a,
 * out == b, and out == a == b.
 */
    .globl kn_vec3_scale_add_batch_avx2
    .type  kn_vec3_scale_add_batch_avx2, @function
    .p2align 4
kn_vec3_scale_add_batch_avx2:
    leaq    (%rcx,%rcx,2), %rcx             /* count * 3 floats */
    testq   %rcx, %rcx
    jz      .Lvsa_ret

    vbroadcastss %xmm0, %ymm0               /* s x 8 */

    cmpq    $32, %rcx
    jb      .Lvsa_loop8_chk

    .p2align 4
.Lvsa_loop32:
    vmovups     0(%rsi),  %ymm1
    vmovups     32(%rsi), %ymm2
    vmovups     64(%rsi), %ymm3
    vmovups     96(%rsi), %ymm4
    vfmadd231ps 0(%rdx),  %ymm0, %ymm1
    vfmadd231ps 32(%rdx), %ymm0, %ymm2
    vfmadd231ps 64(%rdx), %ymm0, %ymm3
    vfmadd231ps 96(%rdx), %ymm0, %ymm4
    vmovups     %ymm1, 0(%rdi)
    vmovups     %ymm2, 32(%rdi)
    vmovups     %ymm3, 64(%rdi)
    vmovups     %ymm4, 96(%rdi)

    addq    $128, %rsi
    addq    $128, %rdx
    addq    $128, %rdi
    subq    $32,  %rcx
    cmpq    $32,  %rcx
    jae     .Lvsa_loop32

.Lvsa_loop8_chk:
    cmpq    $8, %rcx
    jb      .Lvsa_tail4

    .p2align 4
.Lvsa_loop8:
    vmovups     0(%rsi), %ymm1
    vfmadd231ps 0(%rdx), %ymm0, %ymm1
    vmovups     %ymm1, 0(%rdi)

    addq    $32, %rsi
    addq    $32, %rdx
    addq    $32, %rdi
    subq    $8,  %rcx
    cmpq    $8,  %rcx
    jae     .Lvsa_loop8

.Lvsa_tail4:
    cmpq    $4, %rcx
    jb      .Lvsa_tail1

    vmovups     0(%rsi), %xmm1
    vfmadd231ps 0(%rdx), %xmm0, %xmm1
    vmovups     %xmm1, 0(%rdi)

    addq    $16, %rsi
    addq    $16, %rdx
    addq    $16, %rdi
    subq    $4,  %rcx

.Lvsa_tail1:
    testq   %rcx, %rcx
    jz      .Lvsa_done

    .p2align 4
.Lvsa_tloop:
    vmovss      0(%rsi), %xmm1
    vfmadd231ss 0(%rdx), %xmm0, %xmm1
    vmovss      %xmm1, 0(%rdi)

    addq    $4, %rsi
    addq    $4, %rdx
    addq    $4, %rdi
    decq    %rcx
    jnz     .Lvsa_tloop

.Lvsa_done:
    vzeroupper
.Lvsa_ret:
    ret
    .size kn_vec3_scale_add_batch_avx2, .-kn_vec3_scale_add_batch_avx2


/*
 * uint32_t kn_ray_sphere4_avx2(
 *     const float orig[3],     // %rdi
 *     const float dir[3],      // %rsi
 *     float t_max,             // %xmm0
 *     const float cx[4],       // %rdx
 *     const float cy[4],       // %rcx
 *     const float cz[4],       // %r8
 *     const float r[4],        // %r9
 *     float out_t[4])          // 8(%rsp)
 *
 * 4-wide analytic ray-sphere intersection (SoA layout). Handles origin-inside,
 * tangent (disc == 0), behind-origin, t_max, zero/negative radius, zero dir,
 * and NaN inputs (ordered comparisons reject NaNs). Returns 4-bit hit mask in
 * %eax; writes closest root in (1e-7f, t_max] (or FLT_MAX on miss) to out_t
 * when non-NULL. Zero stack usage; safe for unaligned pointers.
 */
    .globl kn_ray_sphere4_avx2
    .type  kn_ray_sphere4_avx2, @function
    .p2align 4
kn_ray_sphere4_avx2:
    movq            8(%rsp), %r10           /* out_t */

    vbroadcastss    0(%rdi), %xmm1          /* ox */
    vbroadcastss    4(%rdi), %xmm2          /* oy */
    vbroadcastss    8(%rdi), %xmm3          /* oz */
    vbroadcastss    0(%rsi), %xmm4          /* dx */
    vbroadcastss    4(%rsi), %xmm5          /* dy */
    vbroadcastss    8(%rsi), %xmm6          /* dz */

    vsubps          0(%rdx), %xmm1, %xmm1   /* ocx */
    vsubps          0(%rcx), %xmm2, %xmm2   /* ocy */
    vsubps          0(%r8),  %xmm3, %xmm3   /* ocz */

    /* a = dx*dx + dy*dy + dz*dz */
    vmulps          %xmm4, %xmm4, %xmm7
    vfmadd231ps     %xmm5, %xmm5, %xmm7
    vfmadd231ps     %xmm6, %xmm6, %xmm7     /* a */

    /* b = ocx*dx + ocy*dy + ocz*dz */
    vmulps          %xmm1, %xmm4, %xmm8
    vfmadd231ps     %xmm2, %xmm5, %xmm8
    vfmadd231ps     %xmm3, %xmm6, %xmm8     /* b */

    /* c = ocx*ocx + ocy*ocy + ocz*ocz - r*r */
    vmovups         0(%r9), %xmm9           /* r */
    vmulps          %xmm9, %xmm9, %xmm10    /* r*r */
    vmulps          %xmm1, %xmm1, %xmm1
    vfmadd231ps     %xmm2, %xmm2, %xmm1
    vfmadd231ps     %xmm3, %xmm3, %xmm1
    vsubps          %xmm10, %xmm1, %xmm1    /* c */

    /* disc = b*b - a*c */
    vmulps          %xmm8, %xmm8, %xmm2
    vfnmadd231ps    %xmm7, %xmm1, %xmm2     /* disc */

    /* valid = (r > 0) & (a > 0) & (disc >= 0) (ordered) */
    vxorps          %xmm11, %xmm11, %xmm11  /* 0.0f */
    vcmpltps        %xmm9,  %xmm11, %xmm9   /* 0 < r */
    vcmpltps        %xmm7,  %xmm11, %xmm12  /* 0 < a */
    vcmpleps        %xmm2,  %xmm11, %xmm13  /* 0 <= disc */
    vandps          %xmm12, %xmm9,  %xmm9
    vandps          %xmm13, %xmm9,  %xmm9   /* valid */

    /* sq = sqrt(max(disc, 0)), inv_a = 1.0f / a */
    vmaxps          %xmm11, %xmm2, %xmm2
    vsqrtps         %xmm2, %xmm2            /* sq */
    movl            $0x3f800000, %eax       /* 1.0f */
    vmovd           %eax, %xmm12
    vbroadcastss    %xmm12, %xmm12
    vdivps          %xmm7, %xmm12, %xmm12   /* inv_a */

    /* t0 = (-b - sq) * inv_a, t1 = (-b + sq) * inv_a */
    vxorps          %xmm11, %xmm11, %xmm11
    vsubps          %xmm8, %xmm11, %xmm8    /* -b */
    vsubps          %xmm2, %xmm8,  %xmm1    /* -b - sq */
    vaddps          %xmm2, %xmm8,  %xmm2    /* -b + sq */
    vmulps          %xmm12, %xmm1, %xmm1    /* t0 */
    vmulps          %xmm12, %xmm2, %xmm2    /* t1 */

    /* m0 = valid & (t0 > RT_EPS) & (t0 <= t_max) */
    /* m1 = valid & (t1 > RT_EPS) & (t1 <= t_max) */
    vbroadcastss    %xmm0, %xmm0            /* t_max */
    movl            $0x33d6bf95, %eax       /* 1e-7f */
    vmovd           %eax, %xmm3
    vbroadcastss    %xmm3, %xmm3            /* RT_EPS */

    vcmpltps        %xmm1, %xmm3, %xmm4     /* RT_EPS < t0 */
    vcmpleps        %xmm0, %xmm1, %xmm5     /* t0 <= t_max */
    vandps          %xmm5, %xmm4, %xmm4
    vandps          %xmm9, %xmm4, %xmm4     /* m0 */

    vcmpltps        %xmm2, %xmm3, %xmm6     /* RT_EPS < t1 */
    vcmpleps        %xmm0, %xmm2, %xmm7     /* t1 <= t_max */
    vandps          %xmm7, %xmm6, %xmm6
    vandps          %xmm9, %xmm6, %xmm6     /* m1 */

    vorps           %xmm6, %xmm4, %xmm8     /* hit */
    testq           %r10, %r10
    jz              .Lrsph_ret

    movl            $0x7f7fffff, %eax       /* FLT_MAX */
    vmovd           %eax, %xmm9
    vbroadcastss    %xmm9, %xmm9
    vblendvps       %xmm6, %xmm2, %xmm9, %xmm9  /* m1 ? t1 : FLT_MAX */
    vblendvps       %xmm4, %xmm1, %xmm9, %xmm9  /* m0 ? t0 : (m1 ? t1 : FLT_MAX) */
    vmovups         %xmm9, 0(%r10)

.Lrsph_ret:
    vmovmskps       %xmm8, %eax
    ret
    .size kn_ray_sphere4_avx2, .-kn_ray_sphere4_avx2


/*
 * void kn_rgba_blend_over_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Exact integer Porter-Duff src-over RGBA8 composite matching
 * client/src/html/engine/svg.c svg_over:
 *   sa = src[3], inv = 255 - sa
 *   out_rgb = min(255, (src_rgb * sa + 127) / 255 + (dst_rgb * inv + 127) / 255)
 *   out_a   = min(255, sa + (dst_a * inv + 127) / 255)
 * Uses exact uint16_t division trick ((x + 128) + ((x + 128) >> 8)) >> 8,
 * proven bit-exact for all x in [0, 65025] with zero overflow.
 * Processes 4 pixels (16 bytes) per YMM iteration, then 1-pixel tail.
 * Zero stack usage; safe for dst == src and unaligned pointers.
 */
    .globl kn_rgba_blend_over_avx2
    .type  kn_rgba_blend_over_avx2, @function
    .p2align 4
kn_rgba_blend_over_avx2:
    testq           %rdx, %rdx
    jz              .Lover_ret

    movl            $0x00ff00ff, %eax
    vmovd           %eax, %xmm7
    vpbroadcastd    %xmm7, %ymm7            /* 255 (u16x16) */

    movl            $0x00800080, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* 128 (u16x16) */

    vmovdqa         .Lover_ashuf(%rip), %ymm8
    vmovdqa         .Lover_amask(%rip), %ymm9

    cmpq            $4, %rdx
    jb              .Lover_tail1

    .p2align 4
.Lover_loop4:
    /* Load 4 src pixels and 4 dst pixels with exact 8-byte lane loads (no over-read). */
    vmovq           0(%rsi), %xmm1          /* s0, s1 */
    vmovq           8(%rsi), %xmm2          /* s2, s3 */
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vinserti128     $1, %xmm2, %ymm1, %ymm0 /* s u16: [p0,p1 | p2,p3] */

    vmovq           0(%rdi), %xmm4          /* d0, d1 */
    vmovq           8(%rdi), %xmm5          /* d2, d3 */
    vpmovzxbw       %xmm4, %xmm4
    vpmovzxbw       %xmm5, %xmm5
    vinserti128     $1, %xmm5, %ymm4, %ymm3 /* d u16: [p0,p1 | p2,p3] */

    vpshufb         %ymm8, %ymm0, %ymm1     /* sa broadcast per pixel */
    vpsubw          %ymm1, %ymm7, %ymm2     /* inv = 255 - sa */

    vpmullw         %ymm1, %ymm0, %ymm0     /* src * sa (max 65025) */
    vpmullw         %ymm2, %ymm3, %ymm3     /* dst * inv (max 65025) */

    /* Exact (x + 127) / 255 = ((x + 128) + ((x + 128) >> 8)) >> 8 */
    vpaddw          %ymm6, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm4
    vpaddw          %ymm4, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0        /* src_term */

    vpaddw          %ymm6, %ymm3, %ymm3
    vpsrlw          $8, %ymm3, %ymm5
    vpaddw          %ymm5, %ymm3, %ymm3
    vpsrlw          $8, %ymm3, %ymm3        /* dst_term */

    /* Replace alpha lane of src_term with sa. */
    vpblendvb       %ymm9, %ymm1, %ymm0, %ymm0

    vpaddw          %ymm3, %ymm0, %ymm0     /* sum (u16, max 510) */
    vpminuw         %ymm7, %ymm0, %ymm0     /* clamp to 255 */

    vextracti128    $1, %ymm0, %xmm1
    vpackuswb       %xmm1, %xmm0, %xmm0     /* 4 packed RGBA8 pixels */
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx
    cmpq            $4, %rdx
    jae             .Lover_loop4

.Lover_tail1:
    testq           %rdx, %rdx
    jz              .Lover_done

    .p2align 4
.Lover_tloop:
    vmovd           0(%rsi), %xmm0
    vpmovzxbw       %xmm0, %xmm0            /* s u16 */
    vmovd           0(%rdi), %xmm3
    vpmovzxbw       %xmm3, %xmm3            /* d u16 */

    vpshufb         %xmm8, %xmm0, %xmm1     /* sa broadcast */
    vpsubw          %xmm1, %xmm7, %xmm2     /* inv = 255 - sa */

    vpmullw         %xmm1, %xmm0, %xmm0
    vpmullw         %xmm2, %xmm3, %xmm3

    vpaddw          %xmm6, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm4
    vpaddw          %xmm4, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpaddw          %xmm6, %xmm3, %xmm3
    vpsrlw          $8, %xmm3, %xmm5
    vpaddw          %xmm5, %xmm3, %xmm3
    vpsrlw          $8, %xmm3, %xmm3

    vpblendvb       %xmm9, %xmm1, %xmm0, %xmm0

    vpaddw          %xmm3, %xmm0, %xmm0
    vpminuw         %xmm7, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lover_tloop

.Lover_done:
    vzeroupper
.Lover_ret:
    ret
    .size kn_rgba_blend_over_avx2, .-kn_rgba_blend_over_avx2


/*
 * void kn_rgba_blend_over_premul_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Exact integer Porter-Duff src-over compositing for premultiplied RGBA8 src
 * over premultiplied RGBA8 dst, matching client/src/html/engine/svg.c
 * svg_over(..., premul=1):
 *   sa = src[3]
 *   if sa == 0: leave dst[0..3] untouched (even if src[0..2] != 0)
 *   else: dst[c] = min(255, src[c] + (dst[c] * (255 - sa) + 127) / 255)
 * Uses exact uint16_t division ((x + 128) + ((x + 128) >> 8)) >> 8 (exact for
 * all x in [0, 65025], and div255(d * 255) == d for all d in [0, 255]).
 * Masking src to 0 when sa == 0 preserves dst verbatim without a blend.
 * Processes 8 pixels (32 bytes) per YMM iteration, then 4px, then 1px tail.
 * Zero stack usage; zero over-read; safe for dst == src and unaligned ptrs.
 */
    .globl kn_rgba_blend_over_premul_avx2
    .type  kn_rgba_blend_over_premul_avx2, @function
    .p2align 4
kn_rgba_blend_over_premul_avx2:
    testq           %rdx, %rdx
    jz              .Loverpm_ret

    movl            $0x00ff00ff, %eax
    vmovd           %eax, %xmm7
    vpbroadcastd    %xmm7, %ymm7            /* 255 (u16x16) */

    movl            $0x00800080, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* 128 (u16x16) */

    vpxor           %ymm10, %ymm10, %ymm10  /* 0 (u16x16) */
    vmovdqa         .Lover_ashuf(%rip), %ymm8

    cmpq            $8, %rdx
    jb              .Loverpm_tail4

    .p2align 4
.Loverpm_loop8:
    /* Load all 8 src and 8 dst pixels before storing (safe for dst == src). */
    vpmovzxbw       0(%rsi),  %ymm0         /* s[0..3] u16 */
    vpmovzxbw       16(%rsi), %ymm1         /* s[4..7] u16 */
    vpmovzxbw       0(%rdi),  %ymm2         /* d[0..3] u16 */
    vpmovzxbw       16(%rdi), %ymm3         /* d[4..7] u16 */

    vpshufb         %ymm8, %ymm0, %ymm4     /* sa0 */
    vpcmpeqw        %ymm10, %ymm4, %ymm5    /* sa0 == 0 */
    vpandn          %ymm0, %ymm5, %ymm0     /* s0 = (sa0 == 0) ? 0 : s0 */
    vpsubw          %ymm4, %ymm7, %ymm4     /* inv0 = 255 - sa0 */
    vpmullw         %ymm4, %ymm2, %ymm2     /* d0 * inv0 */
    vpaddw          %ymm6, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm5
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2        /* div255(d0 * inv0) */
    vpaddw          %ymm2, %ymm0, %ymm0     /* s0 + dst_term0 (0..510) */

    vpshufb         %ymm8, %ymm1, %ymm4     /* sa1 */
    vpcmpeqw        %ymm10, %ymm4, %ymm5    /* sa1 == 0 */
    vpandn          %ymm1, %ymm5, %ymm1     /* s1 = (sa1 == 0) ? 0 : s1 */
    vpsubw          %ymm4, %ymm7, %ymm4     /* inv1 = 255 - sa1 */
    vpmullw         %ymm4, %ymm3, %ymm3     /* d1 * inv1 */
    vpaddw          %ymm6, %ymm3, %ymm3
    vpsrlw          $8, %ymm3, %ymm5
    vpaddw          %ymm5, %ymm3, %ymm3
    vpsrlw          $8, %ymm3, %ymm3        /* div255(d1 * inv1) */
    vpaddw          %ymm3, %ymm1, %ymm1     /* s1 + dst_term1 (0..510) */

    vpackuswb       %ymm1, %ymm0, %ymm0     /* [p0p1, p4p5 | p2p3, p6p7] */
    vpermq          $0xd8, %ymm0, %ymm0     /* [p0p1, p2p3 | p4p5, p6p7] */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Loverpm_loop8

.Loverpm_tail4:
    cmpq            $4, %rdx
    jb              .Loverpm_tail1

    vpmovzxbw       0(%rsi), %ymm0
    vpmovzxbw       0(%rdi), %ymm2

    vpshufb         %ymm8, %ymm0, %ymm4
    vpcmpeqw        %ymm10, %ymm4, %ymm5
    vpandn          %ymm0, %ymm5, %ymm0
    vpsubw          %ymm4, %ymm7, %ymm4
    vpmullw         %ymm4, %ymm2, %ymm2
    vpaddw          %ymm6, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm5
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2
    vpaddw          %ymm2, %ymm0, %ymm0

    vextracti128    $1, %ymm0, %xmm1
    vpackuswb       %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Loverpm_tail1:
    testq           %rdx, %rdx
    jz              .Loverpm_done

    .p2align 4
.Loverpm_tloop:
    vmovd           0(%rsi), %xmm0
    vpmovzxbw       %xmm0, %xmm0
    vmovd           0(%rdi), %xmm2
    vpmovzxbw       %xmm2, %xmm2

    vpshufb         %xmm8, %xmm0, %xmm4
    vpcmpeqw        %xmm10, %xmm4, %xmm5
    vpandn          %xmm0, %xmm5, %xmm0
    vpsubw          %xmm4, %xmm7, %xmm4
    vpmullw         %xmm4, %xmm2, %xmm2
    vpaddw          %xmm6, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm5
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2
    vpaddw          %xmm2, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Loverpm_tloop

.Loverpm_done:
    vzeroupper
.Loverpm_ret:
    ret
    .size kn_rgba_blend_over_premul_avx2, .-kn_rgba_blend_over_premul_avx2


/*
 * void kn_rgba_swizzle_bgra_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Swaps R and B channels (RGBA <-> BGRA) for pixel_count 4-byte pixels while
 * preserving G and A. Processes 8 pixels (32 bytes) per YMM iteration via
 * vpshufb, then a 4-pixel XMM step, then 1-pixel tail.
 * Zero stack usage; zero over-read; safe for dst == src and unaligned pointers.
 */
    .globl kn_rgba_swizzle_bgra_avx2
    .type  kn_rgba_swizzle_bgra_avx2, @function
    .p2align 4
kn_rgba_swizzle_bgra_avx2:
    testq           %rdx, %rdx
    jz              .Lswz_ret

    vmovdqa         .Lswz_bgra(%rip), %ymm1

    cmpq            $8, %rdx
    jb              .Lswz_tail4

    .p2align 4
.Lswz_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpshufb         %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lswz_loop8

.Lswz_tail4:
    cmpq            $4, %rdx
    jb              .Lswz_tail1

    vmovdqu         0(%rsi), %xmm0
    vpshufb         %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lswz_tail1:
    testq           %rdx, %rdx
    jz              .Lswz_done

    .p2align 4
.Lswz_tloop:
    vmovd           0(%rsi), %xmm0
    vpshufb         %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lswz_tloop

.Lswz_done:
    vzeroupper
.Lswz_ret:
    ret
    .size kn_rgba_swizzle_bgra_avx2, .-kn_rgba_swizzle_bgra_avx2


/*
 * void kn_rgba_fill_u32_avx2(
 *     uint8_t *dst_rgba,  // %rdi
 *     uint32_t rgba_u32,  // %esi
 *     size_t pixel_count) // %rdx
 *
 * Fills pixel_count RGBA8 pixels with rgba_u32 using 32B/iter YMM vpbroadcastd
 * stores with exact 16B/8B/4B tail. Zero stack usage; unaligned safe.
 */
    .globl kn_rgba_fill_u32_avx2
    .type  kn_rgba_fill_u32_avx2, @function
    .p2align 4
kn_rgba_fill_u32_avx2:
    testq           %rdx, %rdx
    jz              .Lfill_ret

    vmovd           %esi, %xmm0
    vpbroadcastd    %xmm0, %ymm0

    cmpq            $8, %rdx
    jb              .Lfill_tail4

    .p2align 4
.Lfill_loop8:
    vmovdqu         %ymm0, 0(%rdi)
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lfill_loop8

.Lfill_tail4:
    cmpq            $4, %rdx
    jb              .Lfill_tail2
    vmovdqu         %xmm0, 0(%rdi)
    addq            $16, %rdi
    subq            $4, %rdx

.Lfill_tail2:
    cmpq            $2, %rdx
    jb              .Lfill_tail1
    vmovq           %xmm0, 0(%rdi)
    addq            $8, %rdi
    subq            $2, %rdx

.Lfill_tail1:
    testq           %rdx, %rdx
    jz              .Lfill_done
    movl            %esi, 0(%rdi)

.Lfill_done:
    vzeroupper
.Lfill_ret:
    ret
    .size kn_rgba_fill_u32_avx2, .-kn_rgba_fill_u32_avx2


/*
 * void kn_rgba_unpremul_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Exact unpremultiply RGBA8 matching client/src/html/engine/svg.c
 * svg_unpremultiply() round-half-up:
 *   a = src[3]
 *   if a == 0 || a == 255: preserve RGB and A verbatim
 *   else: dst[c] = min(255, (src[c] * 255 + (a >> 1)) / a), dst[3] = a
 * Uses 4px/iter YMM float reciprocal with exact bias eps = 2^-12 (0x39800000),
 * proven 0-LSB bit-exact across all 65,536 (c, a) pairs for both fused FMA
 * and unfused arithmetic. Zero stack usage; zero over-read; safe for
 * dst == src and unaligned pointers.
 */
    .globl kn_rgba_unpremul_avx2
    .type  kn_rgba_unpremul_avx2, @function
    .p2align 4
kn_rgba_unpremul_avx2:
    testq           %rdx, %rdx
    jz              .Lunpm_ret

    movl            $255, %eax
    vmovd           %eax, %xmm10
    vpbroadcastd    %xmm10, %xmm10          /* 255 (u32x4) */

    movl            $1, %eax
    vmovd           %eax, %xmm11
    vpbroadcastd    %xmm11, %xmm11          /* 1 (u32x4) */

    movl            $0x3f800000, %eax       /* 1.0f */
    vmovd           %eax, %xmm12
    vbroadcastss    %xmm12, %xmm12

    movl            $0x39800000, %eax       /* 1.0f / 4096.0f */
    vmovd           %eax, %xmm13
    vbroadcastss    %xmm13, %ymm13

    movl            $0x437f0000, %eax       /* 255.0f */
    vmovd           %eax, %xmm14
    vbroadcastss    %xmm14, %ymm14

    movl            $0xff000000, %eax       /* alpha byte preserve mask */
    vmovd           %eax, %xmm15
    vpbroadcastd    %xmm15, %xmm15

    cmpq            $4, %rdx
    jb              .Lunpm_tail1

    .p2align 4
.Lunpm_loop4:
    vmovdqu         0(%rsi), %xmm0          /* p0, p1, p2, p3 */
    vpsrld          $24, %xmm0, %xmm2       /* a = [a0, a1, a2, a3] */

    /* preserve_mask = (a == 0) | (a == 255) | 0xff000000 */
    vpxor           %xmm3, %xmm3, %xmm3
    vpcmpeqd        %xmm3, %xmm2, %xmm3
    vpcmpeqd        %xmm10, %xmm2, %xmm1
    vpor            %xmm1, %xmm3, %xmm3
    vpor            %xmm15, %xmm3, %xmm3

    vpsrld          $1, %xmm2, %xmm7        /* half = a >> 1 */
    vpmaxud         %xmm11, %xmm2, %xmm4    /* a_safe = max(a, 1) */
    vcvtdq2ps       %xmm4, %xmm4
    vdivps          %xmm4, %xmm12, %xmm4    /* inv = 1.0f / a_safe */

    /* Expand p0,p1 -> ymm5 (8xi32) and p2,p3 -> ymm6 (8xi32). */
    vpmovzxbd       %xmm0, %ymm5
    vpsrldq         $8, %xmm0, %xmm1
    vpmovzxbd       %xmm1, %ymm6

    /* c * 255 = (c << 8) - c */
    vpslld          $8, %ymm5, %ymm8
    vpsubd          %ymm5, %ymm8, %ymm5
    vpslld          $8, %ymm6, %ymm8
    vpsubd          %ymm6, %ymm8, %ymm6

    /* Add half = a >> 1 per pixel. */
    vpshufd         $0x00, %xmm7, %xmm8
    vpshufd         $0x55, %xmm7, %xmm9
    vinserti128     $1, %xmm9, %ymm8, %ymm8
    vpaddd          %ymm8, %ymm5, %ymm5

    vpshufd         $0xaa, %xmm7, %xmm8
    vpshufd         $0xff, %xmm7, %xmm9
    vinserti128     $1, %xmm9, %ymm8, %ymm8
    vpaddd          %ymm8, %ymm6, %ymm6

    /* fnum * inv + 2^-12, clamped to [0, 255] before signed pack. */
    vcvtdq2ps       %ymm5, %ymm5
    vcvtdq2ps       %ymm6, %ymm6

    vpermilps       $0x00, %xmm4, %xmm8
    vpermilps       $0x55, %xmm4, %xmm9
    vinsertf128     $1, %xmm9, %ymm8, %ymm8
    vfmadd213ps     %ymm13, %ymm8, %ymm5
    vminps          %ymm14, %ymm5, %ymm5

    vpermilps       $0xaa, %xmm4, %xmm8
    vpermilps       $0xff, %xmm4, %xmm9
    vinsertf128     $1, %xmm9, %ymm8, %ymm8
    vfmadd213ps     %ymm13, %ymm8, %ymm6
    vminps          %ymm14, %ymm6, %ymm6

    /* Truncate and pack [p0, p1 | p2, p3] back to u8x16 in order. */
    vcvttps2dq      %ymm5, %ymm5
    vcvttps2dq      %ymm6, %ymm6
    vpackusdw       %ymm6, %ymm5, %ymm5     /* lo=[p0,p2], hi=[p1,p3] u16 */
    vextracti128    $1, %ymm5, %xmm6        /* [p1,p3] u16 */
    vpackuswb       %xmm6, %xmm5, %xmm5     /* [p0,p2,p1,p3] u8 */
    vpshufd         $0xd8, %xmm5, %xmm5     /* [p0,p1,p2,p3] u8 */

    /* Preserve original RGB when a == 0 || a == 255, and A always. */
    vpblendvb       %xmm3, %xmm0, %xmm5, %xmm5
    vmovdqu         %xmm5, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx
    cmpq            $4, %rdx
    jae             .Lunpm_loop4

.Lunpm_tail1:
    testq           %rdx, %rdx
    jz              .Lunpm_done

    .p2align 4
.Lunpm_tloop:
    vmovd           0(%rsi), %xmm0
    vpsrld          $24, %xmm0, %xmm2
    vpxor           %xmm3, %xmm3, %xmm3
    vpcmpeqd        %xmm3, %xmm2, %xmm3
    vpcmpeqd        %xmm10, %xmm2, %xmm1
    vpor            %xmm1, %xmm3, %xmm3
    vpor            %xmm15, %xmm3, %xmm3

    vpsrld          $1, %xmm2, %xmm7
    vpmaxud         %xmm11, %xmm2, %xmm4
    vcvtdq2ps       %xmm4, %xmm4
    vdivss          %xmm4, %xmm12, %xmm4
    vpermilps       $0x00, %xmm4, %xmm4

    vpmovzxbd       %xmm0, %xmm5
    vpslld          $8, %xmm5, %xmm8
    vpsubd          %xmm5, %xmm8, %xmm5
    vpshufd         $0x00, %xmm7, %xmm7
    vpaddd          %xmm7, %xmm5, %xmm5
    vcvtdq2ps       %xmm5, %xmm5
    vfmadd213ps     %xmm13, %xmm4, %xmm5
    vminps          %xmm14, %xmm5, %xmm5
    vcvttps2dq      %xmm5, %xmm5
    vpackusdw       %xmm5, %xmm5, %xmm5
    vpackuswb       %xmm5, %xmm5, %xmm5

    vpblendvb       %xmm3, %xmm0, %xmm5, %xmm5
    vmovd           %xmm5, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lunpm_tloop

.Lunpm_done:
    vzeroupper
.Lunpm_ret:
    ret
    .size kn_rgba_unpremul_avx2, .-kn_rgba_unpremul_avx2


/*
 * void kn_rgba_bilinear_row_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t dst_width,        // %rdx
 *     size_t src_width,        // %rcx
 *     uint32_t u_start_q16,    // %r8d
 *     uint32_t u_step_q16)     // %r9d
 *
 * Horizontal bilinear RGBA8 row resampling with edge clamping and exact
 * integer 8-bit weights w = ((u & 0xffff) + 128) >> 8 in [0, 256]:
 *   dst[c] = (s0[c] * (256 - w) + s1[c] * w + 128) >> 8
 * Max intermediate sum is 255*256 + 128 = 65408 <= 65535 (zero u16 overflow).
 * 0-LSB exact parity with kn_rgba_bilinear_row_scalar. Zero stack usage;
 * zero over-read; safe for unaligned pointers.
 */
    .globl kn_rgba_bilinear_row_avx2
    .type  kn_rgba_bilinear_row_avx2, @function
    .p2align 4
kn_rgba_bilinear_row_avx2:
    testq           %rdx, %rdx
    jz              .Lbil_ret
    testq           %rcx, %rcx
    jz              .Lbil_ret

    movl            %r8d, %r8d              /* zero-extend u to 64-bit */
    movl            %r9d, %r9d              /* zero-extend u_step to 64-bit */
    decq            %rcx                    /* max_idx = src_width - 1 */

    movl            $0x01000100, %eax
    vmovd           %eax, %xmm7
    vpbroadcastd    %xmm7, %ymm7            /* 256 (u16x16) */

    movl            $0x00800080, %eax
    vmovd           %eax, %xmm8
    vpbroadcastd    %xmm8, %ymm8            /* 128 (u16x16) */

    vmovdqa         .Lbil_wshuf(%rip), %ymm9

    cmpq            $4, %rdx
    jb              .Lbil_tail1

    .p2align 4
.Lbil_loop4:
    /* Pixel 0 */
    movq            %r8, %rax
    shrq            $16, %rax
    movq            %rax, %r10
    cmpq            %rcx, %r10
    cmovaq          %rcx, %r10
    incq            %rax
    cmpq            %rcx, %rax
    cmovaq          %rcx, %rax
    movzwl          %r8w, %r11d
    addl            $128, %r11d
    shrl            $8, %r11d
    addq            %r9, %r8
    vmovd           (%rsi,%r10,4), %xmm0
    vmovd           (%rsi,%rax,4), %xmm1
    vmovd           %r11d, %xmm2

    /* Pixel 1 */
    movq            %r8, %rax
    shrq            $16, %rax
    movq            %rax, %r10
    cmpq            %rcx, %r10
    cmovaq          %rcx, %r10
    incq            %rax
    cmpq            %rcx, %rax
    cmovaq          %rcx, %rax
    movzwl          %r8w, %r11d
    addl            $128, %r11d
    shrl            $8, %r11d
    addq            %r9, %r8
    vpinsrd         $1, (%rsi,%r10,4), %xmm0, %xmm0
    vpinsrd         $1, (%rsi,%rax,4), %xmm1, %xmm1
    vpinsrd         $2, %r11d, %xmm2, %xmm2

    /* Pixel 2 */
    movq            %r8, %rax
    shrq            $16, %rax
    movq            %rax, %r10
    cmpq            %rcx, %r10
    cmovaq          %rcx, %r10
    incq            %rax
    cmpq            %rcx, %rax
    cmovaq          %rcx, %rax
    movzwl          %r8w, %r11d
    addl            $128, %r11d
    shrl            $8, %r11d
    addq            %r9, %r8
    vmovd           (%rsi,%r10,4), %xmm3
    vmovd           (%rsi,%rax,4), %xmm4
    vmovd           %r11d, %xmm5

    /* Pixel 3 */
    movq            %r8, %rax
    shrq            $16, %rax
    movq            %rax, %r10
    cmpq            %rcx, %r10
    cmovaq          %rcx, %r10
    incq            %rax
    cmpq            %rcx, %rax
    cmovaq          %rcx, %rax
    movzwl          %r8w, %r11d
    addl            $128, %r11d
    shrl            $8, %r11d
    addq            %r9, %r8
    vpinsrd         $1, (%rsi,%r10,4), %xmm3, %xmm3
    vpinsrd         $1, (%rsi,%rax,4), %xmm4, %xmm4
    vpinsrd         $2, %r11d, %xmm5, %xmm5

    /* Expand 4 pairs of RGBA8 pixels to u16x16 and interpolate. */
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm3, %xmm3
    vinserti128     $1, %xmm3, %ymm0, %ymm0 /* s0 */

    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm4, %xmm4
    vinserti128     $1, %xmm4, %ymm1, %ymm1 /* s1 */

    vinserti128     $1, %xmm5, %ymm2, %ymm2
    vpshufb         %ymm9, %ymm2, %ymm2     /* w in [0, 256] */
    vpsubw          %ymm2, %ymm7, %ymm3     /* inv = 256 - w */

    vpmullw         %ymm3, %ymm0, %ymm0
    vpmullw         %ymm2, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm8, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vextracti128    $1, %ymm0, %xmm1
    vpackuswb       %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    subq            $4, %rdx
    cmpq            $4, %rdx
    jae             .Lbil_loop4

.Lbil_tail1:
    testq           %rdx, %rdx
    jz              .Lbil_done

    .p2align 4
.Lbil_tloop:
    movq            %r8, %rax
    shrq            $16, %rax
    movq            %rax, %r10
    cmpq            %rcx, %r10
    cmovaq          %rcx, %r10
    incq            %rax
    cmpq            %rcx, %rax
    cmovaq          %rcx, %rax
    movzwl          %r8w, %r11d
    addl            $128, %r11d
    shrl            $8, %r11d
    addq            %r9, %r8

    vmovd           (%rsi,%r10,4), %xmm0
    vmovd           (%rsi,%rax,4), %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vmovd           %r11d, %xmm2
    vpshufb         %xmm9, %xmm2, %xmm2
    vpsubw          %xmm2, %xmm7, %xmm3

    vpmullw         %xmm3, %xmm0, %xmm0
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm8, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    decq            %rdx
    jnz             .Lbil_tloop

.Lbil_done:
    vzeroupper
.Lbil_ret:
    ret
    .size kn_rgba_bilinear_row_avx2, .-kn_rgba_bilinear_row_avx2


/*
 * void kn_rgba_blur_h3_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t width,            // %rdx
 *     size_t height)           // %rcx
 *
 * 3-tap horizontal RGBA8 blur [1, 2, 1] / 4 with edge clamping and exact
 * (+2) >> 2 rounding across tightly packed width x height rows.
 * Out-of-place only (dst != src). Max intermediate sum = 255*4 + 2 = 1022
 * (fits in u16 with zero overflow). Zero stack usage; zero over-read;
 * 0-LSB exact parity with kn_rgba_blur_h3_scalar.
 */
    .globl kn_rgba_blur_h3_avx2
    .type  kn_rgba_blur_h3_avx2, @function
    .p2align 4
kn_rgba_blur_h3_avx2:
    testq           %rdx, %rdx
    jz              .Lblur3_ret
    testq           %rcx, %rcx
    jz              .Lblur3_ret

    cmpq            $1, %rdx
    jne             .Lblur3_ge2

    .p2align 4
.Lblur3_w1:
    movl            0(%rsi), %eax
    movl            %eax, 0(%rdi)
    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lblur3_w1
    ret

.Lblur3_ge2:
    movl            $0x00020002, %eax
    vmovd           %eax, %xmm7
    vpbroadcastd    %xmm7, %ymm7            /* 2 (u16x16) */

    .p2align 4
.Lblur3_row:
    /* Left edge (x = 0): clamp xl = 0 -> (3*src[0] + src[1] + 2) >> 2 */
    vmovd           0(%rsi), %xmm0
    vmovd           4(%rsi), %xmm2
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm2, %xmm2
    vpsllw          $1, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm2, %xmm0, %xmm0
    vpaddw          %xmm7, %xmm0, %xmm0
    vpsrlw          $2, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    movq            %rdx, %r8
    subq            $2, %r8                 /* rem_interior = width - 2 */

    cmpq            $8, %r8
    jb              .Lblur3_tail4

    .p2align 4
.Lblur3_loop8:
    vpmovzxbw       -4(%rsi), %ymm0
    vpmovzxbw        0(%rsi), %ymm1
    vpmovzxbw        4(%rsi), %ymm2
    vpsllw          $1, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm2, %ymm0, %ymm0
    vpaddw          %ymm7, %ymm0, %ymm0
    vpsrlw          $2, %ymm0, %ymm0

    vpmovzxbw       12(%rsi), %ymm3
    vpmovzxbw       16(%rsi), %ymm4
    vpmovzxbw       20(%rsi), %ymm5
    vpsllw          $1, %ymm4, %ymm4
    vpaddw          %ymm4, %ymm3, %ymm3
    vpaddw          %ymm5, %ymm3, %ymm3
    vpaddw          %ymm7, %ymm3, %ymm3
    vpsrlw          $2, %ymm3, %ymm3

    vpackuswb       %ymm3, %ymm0, %ymm0
    vpermq          $0xd8, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %r8
    cmpq            $8, %r8
    jae             .Lblur3_loop8

.Lblur3_tail4:
    cmpq            $4, %r8
    jb              .Lblur3_tail1

    vpmovzxbw       -4(%rsi), %ymm0
    vpmovzxbw        0(%rsi), %ymm1
    vpmovzxbw        4(%rsi), %ymm2
    vpsllw          $1, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm2, %ymm0, %ymm0
    vpaddw          %ymm7, %ymm0, %ymm0
    vpsrlw          $2, %ymm0, %ymm0

    vextracti128    $1, %ymm0, %xmm1
    vpackuswb       %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %r8

.Lblur3_tail1:
    testq           %r8, %r8
    jz              .Lblur3_right

    .p2align 4
.Lblur3_tloop:
    vmovd           -4(%rsi), %xmm0
    vmovd            0(%rsi), %xmm1
    vmovd            4(%rsi), %xmm2
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpsllw          $1, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm2, %xmm0, %xmm0
    vpaddw          %xmm7, %xmm0, %xmm0
    vpsrlw          $2, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %r8
    jnz             .Lblur3_tloop

.Lblur3_right:
    /* Right edge (x = width - 1): clamp xr = x -> (src[-1] + 3*src[0] + 2) >> 2 */
    vmovd           -4(%rsi), %xmm0
    vmovd            0(%rsi), %xmm2
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm2, %xmm2
    vpsllw          $1, %xmm2, %xmm1
    vpaddw          %xmm1, %xmm2, %xmm2
    vpaddw          %xmm2, %xmm0, %xmm0
    vpaddw          %xmm7, %xmm0, %xmm0
    vpsrlw          $2, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lblur3_row

    vzeroupper
.Lblur3_ret:
    ret
    .size kn_rgba_blur_h3_avx2, .-kn_rgba_blur_h3_avx2


/*
 * void kn_rgba_gray_luma_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Converts RGBA8 to grayscale luma ((77*R + 150*G + 29*B + 128) >> 8),
 * preserving alpha verbatim. Masks each pixel into u16 pairs [R, B] and
 * [G, A] inside 256-bit YMM lanes and runs two in-lane vpmaddwd ops
 * ([77, 29] and [150, 0]) for 8 pixels per instruction stream with zero
 * cross-lane shuffles. Processes 16 px/iter, 8 px, 4 px, then 1 px tail.
 * Zero stack usage; zero over-read; safe for dst == src and unaligned pointers.
 */
    .globl kn_rgba_gray_luma_avx2
    .type  kn_rgba_gray_luma_avx2, @function
    .p2align 4
kn_rgba_gray_luma_avx2:
    testq           %rdx, %rdx
    jz              .Lluma_ret

    movl            $0xff000000, %eax
    vmovd           %eax, %xmm10
    vpbroadcastd    %xmm10, %ymm10          /* alpha mask */

    movl            $0x00ff00ff, %eax
    vmovd           %eax, %xmm11
    vpbroadcastd    %xmm11, %ymm11          /* u16 RB/GA byte mask */

    movl            $((29 << 16) | 77), %eax
    vmovd           %eax, %xmm12
    vpbroadcastd    %xmm12, %ymm12          /* [77, 29] weights */

    movl            $150, %eax
    vmovd           %eax, %xmm13
    vpbroadcastd    %xmm13, %ymm13          /* [150, 0] weights */

    movl            $128, %eax
    vmovd           %eax, %xmm14
    vpbroadcastd    %xmm14, %ymm14          /* rounding bias 128 */

    vmovdqa         .Lluma_shuf(%rip), %ymm15

    cmpq            $16, %rdx
    jb              .Lluma_tail8

    .p2align 4
.Lluma_loop16:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         32(%rsi), %ymm4

    vpand           %ymm11, %ymm0, %ymm1    /* [R, B] lo */
    vpsrld          $8, %ymm0, %ymm2
    vpand           %ymm11, %ymm2, %ymm2    /* [G, A] lo */
    vpmaddwd        %ymm12, %ymm1, %ymm1    /* 77*R + 29*B */
    vpmaddwd        %ymm13, %ymm2, %ymm2    /* 150*G */

    vpand           %ymm11, %ymm4, %ymm5    /* [R, B] hi */
    vpsrld          $8, %ymm4, %ymm6
    vpand           %ymm11, %ymm6, %ymm6    /* [G, A] hi */
    vpmaddwd        %ymm12, %ymm5, %ymm5
    vpmaddwd        %ymm13, %ymm6, %ymm6

    vpaddd          %ymm2, %ymm1, %ymm1
    vpaddd          %ymm14, %ymm1, %ymm1
    vpsrld          $8, %ymm1, %ymm1
    vpshufb         %ymm15, %ymm1, %ymm1
    vpand           %ymm10, %ymm0, %ymm0
    vpor            %ymm0, %ymm1, %ymm1

    vpaddd          %ymm6, %ymm5, %ymm5
    vpaddd          %ymm14, %ymm5, %ymm5
    vpsrld          $8, %ymm5, %ymm5
    vpshufb         %ymm15, %ymm5, %ymm5
    vpand           %ymm10, %ymm4, %ymm4
    vpor            %ymm4, %ymm5, %ymm5

    vmovdqu         %ymm1, 0(%rdi)
    vmovdqu         %ymm5, 32(%rdi)

    addq            $64, %rsi
    addq            $64, %rdi
    subq            $16, %rdx
    cmpq            $16, %rdx
    jae             .Lluma_loop16

.Lluma_tail8:
    cmpq            $8, %rdx
    jb              .Lluma_tail4

    vmovdqu         0(%rsi), %ymm0
    vpand           %ymm11, %ymm0, %ymm1
    vpsrld          $8, %ymm0, %ymm2
    vpand           %ymm11, %ymm2, %ymm2
    vpmaddwd        %ymm12, %ymm1, %ymm1
    vpmaddwd        %ymm13, %ymm2, %ymm2
    vpaddd          %ymm2, %ymm1, %ymm1
    vpaddd          %ymm14, %ymm1, %ymm1
    vpsrld          $8, %ymm1, %ymm1
    vpshufb         %ymm15, %ymm1, %ymm1
    vpand           %ymm10, %ymm0, %ymm0
    vpor            %ymm0, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx

.Lluma_tail4:
    cmpq            $4, %rdx
    jb              .Lluma_tail1

    vmovdqu         0(%rsi), %xmm0
    vpand           %xmm11, %xmm0, %xmm1
    vpsrld          $8, %xmm0, %xmm2
    vpand           %xmm11, %xmm2, %xmm2
    vpmaddwd        %xmm12, %xmm1, %xmm1
    vpmaddwd        %xmm13, %xmm2, %xmm2
    vpaddd          %xmm2, %xmm1, %xmm1
    vpaddd          %xmm14, %xmm1, %xmm1
    vpsrld          $8, %xmm1, %xmm1
    vpshufb         %xmm15, %xmm1, %xmm1
    vpand           %xmm10, %xmm0, %xmm0
    vpor            %xmm0, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lluma_tail1:
    testq           %rdx, %rdx
    jz              .Lluma_done

    .p2align 4
.Lluma_tloop:
    vmovd           0(%rsi), %xmm0
    vpand           %xmm11, %xmm0, %xmm1
    vpsrld          $8, %xmm0, %xmm2
    vpand           %xmm11, %xmm2, %xmm2
    vpmaddwd        %xmm12, %xmm1, %xmm1
    vpmaddwd        %xmm13, %xmm2, %xmm2
    vpaddd          %xmm2, %xmm1, %xmm1
    vpaddd          %xmm14, %xmm1, %xmm1
    vpsrld          $8, %xmm1, %xmm1
    vpshufb         %xmm15, %xmm1, %xmm1
    vpand           %xmm10, %xmm0, %xmm0
    vpor            %xmm0, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lluma_tloop

.Lluma_done:
    vzeroupper
.Lluma_ret:
    ret
    .size kn_rgba_gray_luma_avx2, .-kn_rgba_gray_luma_avx2


/*
 * void kn_rgba_gamma_lut_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count,      // %rdx
 *     const uint8_t lut[256])  // %rcx
 *
 * Remaps R, G, B bytes of each RGBA8 pixel through a 256-entry LUT while
 * preserving alpha verbatim. Uses a 16-slice vpshufb + 4-level vpblendvb
 * binary mux tree over 8 px/iter (YMM) and 4 px (XMM), falling back to a
 * zero-stack 1 px GPR tail for pixel_count < 16 or remainder pixels.
 * Zero over-read past lut[255] or src end; safe in-place dst == src and
 * unaligned pointers; 0-LSB exact parity with kn_rgba_gamma_lut_scalar.
 */
    .globl kn_rgba_gamma_lut_avx2
    .type  kn_rgba_gamma_lut_avx2, @function
    .p2align 4
kn_rgba_gamma_lut_avx2:
    testq           %rdx, %rdx
    jz              .Lgam_ret
    cmpq            $16, %rdx
    jb              .Lgam_small

    pushq           %rbp
    movq            %rsp, %rbp
    andq            $-32, %rsp
    subq            $512, %rsp

    /* Broadcast each 16-byte LUT slice to both 128-bit lanes (32B aligned). */
    vbroadcasti128    0(%rcx), %ymm7
    vmovdqa         %ymm7,   0(%rsp)
    vbroadcasti128   16(%rcx), %ymm8
    vmovdqa         %ymm8,  32(%rsp)
    vbroadcasti128   32(%rcx), %ymm9
    vmovdqa         %ymm9,  64(%rsp)
    vbroadcasti128   48(%rcx), %ymm10
    vmovdqa         %ymm10,  96(%rsp)
    vbroadcasti128   64(%rcx), %ymm7
    vmovdqa         %ymm7, 128(%rsp)
    vbroadcasti128   80(%rcx), %ymm8
    vmovdqa         %ymm8, 160(%rsp)
    vbroadcasti128   96(%rcx), %ymm9
    vmovdqa         %ymm9, 192(%rsp)
    vbroadcasti128  112(%rcx), %ymm10
    vmovdqa         %ymm10, 224(%rsp)
    vbroadcasti128  128(%rcx), %ymm7
    vmovdqa         %ymm7, 256(%rsp)
    vbroadcasti128  144(%rcx), %ymm8
    vmovdqa         %ymm8, 288(%rsp)
    vbroadcasti128  160(%rcx), %ymm9
    vmovdqa         %ymm9, 320(%rsp)
    vbroadcasti128  176(%rcx), %ymm10
    vmovdqa         %ymm10, 352(%rsp)
    vbroadcasti128  192(%rcx), %ymm7
    vmovdqa         %ymm7, 384(%rsp)
    vbroadcasti128  208(%rcx), %ymm8
    vmovdqa         %ymm8, 416(%rsp)
    vbroadcasti128  224(%rcx), %ymm9
    vmovdqa         %ymm9, 448(%rsp)
    vbroadcasti128  240(%rcx), %ymm10
    vmovdqa         %ymm10, 480(%rsp)

    movl            $0x0f0f0f0f, %eax
    vmovd           %eax, %xmm5
    vpbroadcastd    %xmm5, %ymm5            /* low-nibble mask 0x0f */

    movl            $0x80000000, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* alpha-byte MSB select mask */

    .p2align 4
.Lgam_loop8:
    vmovdqu         0(%rsi), %ymm0          /* v (also bit-7 blend mask) */
    vpand           %ymm5, %ymm0, %ymm1     /* lo = v & 0x0f */
    vpsllw          $3, %ymm0, %ymm2        /* m4: bit 4 at MSB of each byte */
    vpsllw          $2, %ymm0, %ymm3        /* m5: bit 5 at MSB of each byte */
    vpsllw          $1, %ymm0, %ymm4        /* m6: bit 6 at MSB of each byte */

    /* Slices 0..3 -> q0 in ymm7 */
    vmovdqa           0(%rsp), %ymm7
    vmovdqa          32(%rsp), %ymm8
    vmovdqa          64(%rsp), %ymm9
    vmovdqa          96(%rsp), %ymm10
    vpshufb         %ymm1, %ymm7, %ymm7
    vpshufb         %ymm1, %ymm8, %ymm8
    vpshufb         %ymm1, %ymm9, %ymm9
    vpshufb         %ymm1, %ymm10, %ymm10
    vpblendvb       %ymm2, %ymm8, %ymm7, %ymm7
    vpblendvb       %ymm2, %ymm10, %ymm9, %ymm9
    vpblendvb       %ymm3, %ymm9, %ymm7, %ymm7

    /* Slices 4..7 -> q1 in ymm11, half0 in ymm7 */
    vmovdqa         128(%rsp), %ymm11
    vmovdqa         160(%rsp), %ymm12
    vmovdqa         192(%rsp), %ymm13
    vmovdqa         224(%rsp), %ymm14
    vpshufb         %ymm1, %ymm11, %ymm11
    vpshufb         %ymm1, %ymm12, %ymm12
    vpshufb         %ymm1, %ymm13, %ymm13
    vpshufb         %ymm1, %ymm14, %ymm14
    vpblendvb       %ymm2, %ymm12, %ymm11, %ymm11
    vpblendvb       %ymm2, %ymm14, %ymm13, %ymm13
    vpblendvb       %ymm3, %ymm13, %ymm11, %ymm11
    vpblendvb       %ymm4, %ymm11, %ymm7, %ymm7

    /* Slices 8..11 -> q2 in ymm8 */
    vmovdqa         256(%rsp), %ymm8
    vmovdqa         288(%rsp), %ymm9
    vmovdqa         320(%rsp), %ymm10
    vmovdqa         352(%rsp), %ymm11
    vpshufb         %ymm1, %ymm8, %ymm8
    vpshufb         %ymm1, %ymm9, %ymm9
    vpshufb         %ymm1, %ymm10, %ymm10
    vpshufb         %ymm1, %ymm11, %ymm11
    vpblendvb       %ymm2, %ymm9, %ymm8, %ymm8
    vpblendvb       %ymm2, %ymm11, %ymm10, %ymm10
    vpblendvb       %ymm3, %ymm10, %ymm8, %ymm8

    /* Slices 12..15 -> q3 in ymm12, half1 in ymm8 */
    vmovdqa         384(%rsp), %ymm12
    vmovdqa         416(%rsp), %ymm13
    vmovdqa         448(%rsp), %ymm14
    vmovdqa         480(%rsp), %ymm15
    vpshufb         %ymm1, %ymm12, %ymm12
    vpshufb         %ymm1, %ymm13, %ymm13
    vpshufb         %ymm1, %ymm14, %ymm14
    vpshufb         %ymm1, %ymm15, %ymm15
    vpblendvb       %ymm2, %ymm13, %ymm12, %ymm12
    vpblendvb       %ymm2, %ymm15, %ymm14, %ymm14
    vpblendvb       %ymm3, %ymm14, %ymm12, %ymm12
    vpblendvb       %ymm4, %ymm12, %ymm8, %ymm8

    vpblendvb       %ymm0, %ymm8, %ymm7, %ymm7
    vpblendvb       %ymm6, %ymm0, %ymm7, %ymm7
    vmovdqu         %ymm7, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lgam_loop8

    cmpq            $4, %rdx
    jb              .Lgam_done_vec

    vmovdqu         0(%rsi), %xmm0
    vpand           %xmm5, %xmm0, %xmm1
    vpsllw          $3, %xmm0, %xmm2
    vpsllw          $2, %xmm0, %xmm3
    vpsllw          $1, %xmm0, %xmm4

    vmovdqa           0(%rsp), %xmm7
    vmovdqa          32(%rsp), %xmm8
    vmovdqa          64(%rsp), %xmm9
    vmovdqa          96(%rsp), %xmm10
    vpshufb         %xmm1, %xmm7, %xmm7
    vpshufb         %xmm1, %xmm8, %xmm8
    vpshufb         %xmm1, %xmm9, %xmm9
    vpshufb         %xmm1, %xmm10, %xmm10
    vpblendvb       %xmm2, %xmm8, %xmm7, %xmm7
    vpblendvb       %xmm2, %xmm10, %xmm9, %xmm9
    vpblendvb       %xmm3, %xmm9, %xmm7, %xmm7

    vmovdqa         128(%rsp), %xmm11
    vmovdqa         160(%rsp), %xmm12
    vmovdqa         192(%rsp), %xmm13
    vmovdqa         224(%rsp), %xmm14
    vpshufb         %xmm1, %xmm11, %xmm11
    vpshufb         %xmm1, %xmm12, %xmm12
    vpshufb         %xmm1, %xmm13, %xmm13
    vpshufb         %xmm1, %xmm14, %xmm14
    vpblendvb       %xmm2, %xmm12, %xmm11, %xmm11
    vpblendvb       %xmm2, %xmm14, %xmm13, %xmm13
    vpblendvb       %xmm3, %xmm13, %xmm11, %xmm11
    vpblendvb       %xmm4, %xmm11, %xmm7, %xmm7

    vmovdqa         256(%rsp), %xmm8
    vmovdqa         288(%rsp), %xmm9
    vmovdqa         320(%rsp), %xmm10
    vmovdqa         352(%rsp), %xmm11
    vpshufb         %xmm1, %xmm8, %xmm8
    vpshufb         %xmm1, %xmm9, %xmm9
    vpshufb         %xmm1, %xmm10, %xmm10
    vpshufb         %xmm1, %xmm11, %xmm11
    vpblendvb       %xmm2, %xmm9, %xmm8, %xmm8
    vpblendvb       %xmm2, %xmm11, %xmm10, %xmm10
    vpblendvb       %xmm3, %xmm10, %xmm8, %xmm8

    vmovdqa         384(%rsp), %xmm12
    vmovdqa         416(%rsp), %xmm13
    vmovdqa         448(%rsp), %xmm14
    vmovdqa         480(%rsp), %xmm15
    vpshufb         %xmm1, %xmm12, %xmm12
    vpshufb         %xmm1, %xmm13, %xmm13
    vpshufb         %xmm1, %xmm14, %xmm14
    vpshufb         %xmm1, %xmm15, %xmm15
    vpblendvb       %xmm2, %xmm13, %xmm12, %xmm12
    vpblendvb       %xmm2, %xmm15, %xmm14, %xmm14
    vpblendvb       %xmm3, %xmm14, %xmm12, %xmm12
    vpblendvb       %xmm4, %xmm12, %xmm8, %xmm8

    vpblendvb       %xmm0, %xmm8, %xmm7, %xmm7
    vpblendvb       %xmm6, %xmm0, %xmm7, %xmm7
    vmovdqu         %xmm7, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lgam_done_vec:
    vzeroupper
    movq            %rbp, %rsp
    popq            %rbp

    testq           %rdx, %rdx
    jz              .Lgam_ret

.Lgam_small:
    .p2align 4
.Lgam_tloop:
    movzbl          0(%rsi), %r8d
    movzbl          1(%rsi), %r9d
    movzbl          2(%rsi), %r10d
    movzbl          3(%rsi), %r11d
    movzbl          (%rcx,%r8), %r8d
    movzbl          (%rcx,%r9), %r9d
    movzbl          (%rcx,%r10), %r10d
    movb            %r8b, 0(%rdi)
    movb            %r9b, 1(%rdi)
    movb            %r10b, 2(%rdi)
    movb            %r11b, 3(%rdi)
    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lgam_tloop

.Lgam_ret:
    ret
    .size kn_rgba_gamma_lut_avx2, .-kn_rgba_gamma_lut_avx2


/*
 * void kn_rgba_blur_v3_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *row_prev, // %rsi
 *     const uint8_t *row_curr, // %rdx
 *     const uint8_t *row_next, // %rcx
 *     size_t width)            // %r8
 *
 * 3-tap vertical RGBA8 row blur [1, 2, 1] / 4 with exact (+2) >> 2 rounding:
 *   dst[c] = (row_prev[c] + 2*row_curr[c] + row_next[c] + 2) >> 2
 * Processes 8 px/iter (YMM, in-lane u16 unpack/pack with zero cross-lane
 * shuffles), 4 px (XMM), then 1 px tail. Max sum = 255*4 + 2 = 1022 <= 65535.
 * Zero stack usage; zero over-read; safe for row_prev == row_curr,
 * row_next == row_curr, and dst_rgba == row_curr. 0-LSB exact parity.
 */
    .globl kn_rgba_blur_v3_avx2
    .type  kn_rgba_blur_v3_avx2, @function
    .p2align 4
kn_rgba_blur_v3_avx2:
    testq           %r8, %r8
    jz              .Lbv3_ret

    movl            $0x00020002, %eax
    vmovd           %eax, %xmm7
    vpbroadcastd    %xmm7, %ymm7            /* 2 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for unpack */

    cmpq            $8, %r8
    jb              .Lbv3_tail4

    .p2align 4
.Lbv3_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdx), %ymm1
    vmovdqu         0(%rcx), %ymm2

    /* Low bytes of each 128-bit lane (bytes 0..7 and 16..23) */
    vpunpcklbw      %ymm6, %ymm0, %ymm3
    vpunpcklbw      %ymm6, %ymm1, %ymm4
    vpunpcklbw      %ymm6, %ymm2, %ymm5
    vpsllw          $1, %ymm4, %ymm4
    vpaddw          %ymm4, %ymm3, %ymm3
    vpaddw          %ymm5, %ymm3, %ymm3
    vpaddw          %ymm7, %ymm3, %ymm3
    vpsrlw          $2, %ymm3, %ymm3

    /* High bytes of each 128-bit lane (bytes 8..15 and 24..31) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpunpckhbw      %ymm6, %ymm2, %ymm2
    vpsllw          $1, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm2, %ymm0, %ymm0
    vpaddw          %ymm7, %ymm0, %ymm0
    vpsrlw          $2, %ymm0, %ymm0

    /* In-lane pack restores exact byte order [0..7, 8..15, 16..23, 24..31]. */
    vpackuswb       %ymm0, %ymm3, %ymm3
    vmovdqu         %ymm3, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    addq            $32, %rcx
    subq            $8, %r8
    cmpq            $8, %r8
    jae             .Lbv3_loop8

.Lbv3_tail4:
    cmpq            $4, %r8
    jb              .Lbv3_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1
    vmovdqu         0(%rcx), %xmm2

    vpunpcklbw      %xmm6, %xmm0, %xmm3
    vpunpcklbw      %xmm6, %xmm1, %xmm4
    vpunpcklbw      %xmm6, %xmm2, %xmm5
    vpsllw          $1, %xmm4, %xmm4
    vpaddw          %xmm4, %xmm3, %xmm3
    vpaddw          %xmm5, %xmm3, %xmm3
    vpaddw          %xmm7, %xmm3, %xmm3
    vpsrlw          $2, %xmm3, %xmm3

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpunpckhbw      %xmm6, %xmm2, %xmm2
    vpsllw          $1, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm2, %xmm0, %xmm0
    vpaddw          %xmm7, %xmm0, %xmm0
    vpsrlw          $2, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm3, %xmm3
    vmovdqu         %xmm3, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    addq            $16, %rcx
    subq            $4, %r8

.Lbv3_tail1:
    testq           %r8, %r8
    jz              .Lbv3_done

    .p2align 4
.Lbv3_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vmovd           0(%rcx), %xmm2
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpsllw          $1, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm2, %xmm0, %xmm0
    vpaddw          %xmm7, %xmm0, %xmm0
    vpsrlw          $2, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    addq            $4, %rcx
    decq            %r8
    jnz             .Lbv3_tloop

.Lbv3_done:
    vzeroupper
.Lbv3_ret:
    ret
    .size kn_rgba_blur_v3_avx2, .-kn_rgba_blur_v3_avx2


/*
 * void kn_rgba_add_sat_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *a_rgba,   // %rsi
 *     const uint8_t *b_rgba,   // %rdx
 *     size_t pixel_count)      // %rcx
 *
 * Saturating RGBA8 additive blend (32B/iter YMM vpaddusb, 16B XMM, 4B tail):
 *   dst[c] = min(255, a[c] + b[c])
 * Zero stack usage; zero over-read; safe in-place dst == a or dst == b.
 */
    .globl kn_rgba_add_sat_avx2
    .type  kn_rgba_add_sat_avx2, @function
    .p2align 4
kn_rgba_add_sat_avx2:
    testq           %rcx, %rcx
    jz              .Ladd_ret

    cmpq            $8, %rcx
    jb              .Ladd_tail4

    .p2align 4
.Ladd_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpaddusb        0(%rdx), %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Ladd_loop8

.Ladd_tail4:
    cmpq            $4, %rcx
    jb              .Ladd_tail1

    vmovdqu         0(%rsi), %xmm0
    vpaddusb        0(%rdx), %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Ladd_tail1:
    testq           %rcx, %rcx
    jz              .Ladd_done

    .p2align 4
.Ladd_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpaddusb        %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Ladd_tloop

.Ladd_done:
    vzeroupper
.Ladd_ret:
    ret
    .size kn_rgba_add_sat_avx2, .-kn_rgba_add_sat_avx2


/*
 * void kn_rgba_lerp_u8_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *a_rgba,   // %rsi
 *     const uint8_t *b_rgba,   // %rdx
 *     uint8_t t,               // %cl
 *     size_t pixel_count)      // %r8
 *
 * Per-pixel RGBA8 linear interpolation with exact div255 rounding:
 *   x = a * (255 - t) + b * t
 *   dst = (x + 128 + ((x + 128) >> 8)) >> 8
 * Processes 8 px/iter (YMM), 4 px (XMM), then 1 px tail. Max intermediate
 * value is 65025 + 128 + 254 = 65407 <= 65535 (unsigned u16 exact).
 * Zero stack usage; zero over-read; safe in-place dst == a or dst == b.
 */
    .globl kn_rgba_lerp_u8_avx2
    .type  kn_rgba_lerp_u8_avx2, @function
    .p2align 4
kn_rgba_lerp_u8_avx2:
    testq           %r8, %r8
    jz              .Llerp_ret

    movzbl          %cl, %eax               /* zero-extend uint8_t t */
    movl            $255, %r9d
    subl            %eax, %r9d              /* inv = 255 - t */

    vmovd           %r9d, %xmm4
    vpbroadcastw    %xmm4, %ymm4            /* inv (u16x16) */
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* t (u16x16) */
    movl            $128, %eax
    vmovd           %eax, %xmm6
    vpbroadcastw    %xmm6, %ymm6            /* 128 (u16x16) */
    vpxor           %ymm7, %ymm7, %ymm7     /* zero for unpack */

    cmpq            $8, %r8
    jb              .Llerp_tail4

    .p2align 4
.Llerp_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdx), %ymm1

    /* Low bytes of each 128-bit lane */
    vpunpcklbw      %ymm7, %ymm0, %ymm2
    vpunpcklbw      %ymm7, %ymm1, %ymm3
    vpmullw         %ymm4, %ymm2, %ymm2
    vpmullw         %ymm5, %ymm3, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpaddw          %ymm6, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane */
    vpunpckhbw      %ymm7, %ymm0, %ymm0
    vpunpckhbw      %ymm7, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm0, %ymm0
    vpmullw         %ymm5, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm6, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm2
    vmovdqu         %ymm2, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %r8
    cmpq            $8, %r8
    jae             .Llerp_loop8

.Llerp_tail4:
    cmpq            $4, %r8
    jb              .Llerp_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1

    vpunpcklbw      %xmm7, %xmm0, %xmm2
    vpunpcklbw      %xmm7, %xmm1, %xmm3
    vpmullw         %xmm4, %xmm2, %xmm2
    vpmullw         %xmm5, %xmm3, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpaddw          %xmm6, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm7, %xmm0, %xmm0
    vpunpckhbw      %xmm7, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm0, %xmm0
    vpmullw         %xmm5, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm6, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm2
    vmovdqu         %xmm2, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %r8

.Llerp_tail1:
    testq           %r8, %r8
    jz              .Llerp_done

    .p2align 4
.Llerp_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm4, %xmm0, %xmm0
    vpmullw         %xmm5, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm6, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %r8
    jnz             .Llerp_tloop

.Llerp_done:
    vzeroupper
.Llerp_ret:
    ret
    .size kn_rgba_lerp_u8_avx2, .-kn_rgba_lerp_u8_avx2


/*
 * void kn_rgba_mul_tint_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     const uint8_t tint[4],   // %rdx
 *     size_t pixel_count)      // %rcx
 *
 * Per-pixel RGBA8 color-tint multiply with exact div255 rounding:
 *   x = src[c] * tint[c]
 *   dst[c] = (x + 128 + ((x + 128) >> 8)) >> 8
 * Processes 8 px/iter (YMM), 4 px (XMM), then 1 px tail. Max intermediate
 * value is 65025 + 128 + 254 = 65407 <= 65535 (unsigned u16 exact).
 * Zero stack usage; zero over-read; safe in-place dst == src or dst == tint.
 */
    .globl kn_rgba_mul_tint_avx2
    .type  kn_rgba_mul_tint_avx2, @function
    .p2align 4
kn_rgba_mul_tint_avx2:
    testq           %rcx, %rcx
    jz              .Lmtint_ret

    /* Expand 4-byte RGBA tint into 4 u16 lanes and broadcast qword to YMM. */
    vmovd           0(%rdx), %xmm4
    vpmovzxbw       %xmm4, %xmm4
    vpbroadcastq    %xmm4, %ymm4            /* [t0,t1,t2,t3] x 4 (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lmtint_tail4

    .p2align 4
.Lmtint_loop8:
    vmovdqu         0(%rsi), %ymm0

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm1
    vpmullw         %ymm4, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm2
    vpaddw          %ymm2, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpmullw         %ymm4, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm3
    vpaddw          %ymm3, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lmtint_loop8

.Lmtint_tail4:
    cmpq            $4, %rcx
    jb              .Lmtint_tail1

    vmovdqu         0(%rsi), %xmm0

    vpunpcklbw      %xmm6, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpmullw         %xmm4, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm3
    vpaddw          %xmm3, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lmtint_tail1:
    testq           %rcx, %rcx
    jz              .Lmtint_done

    .p2align 4
.Lmtint_tloop:
    vmovd           0(%rsi), %xmm0
    vpmovzxbw       %xmm0, %xmm0
    vpmullw         %xmm4, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lmtint_tloop

.Lmtint_done:
    vzeroupper
.Lmtint_ret:
    ret
    .size kn_rgba_mul_tint_avx2, .-kn_rgba_mul_tint_avx2


/*
 * void kn_vec2_dot_batch_avx2(
 *     float *out,         // %rdi (count floats)
 *     const float *a,     // %rsi (count * 2 floats)
 *     const float *b,     // %rdx (count * 2 floats)
 *     size_t count)       // %rcx
 *
 * Computes 8 2D float dot products per YMM iteration:
 *   out[i] = a[2*i] * b[2*i] + a[2*i + 1] * b[2*i + 1]
 * Uses vmulps + vshufps + vaddps + vpermpd (no vhaddps, no FMA rounding
 * drift vs scalar/SSE, exact IEEE-754 parity including NaN/Inf/-0.0).
 * Handles 4-pair XMM tail and 1-pair scalar tail. Zero stack usage.
 * Safe for out == a or out == b.
 */
    .globl kn_vec2_dot_batch_avx2
    .type  kn_vec2_dot_batch_avx2, @function
    .p2align 4
kn_vec2_dot_batch_avx2:
    testq           %rcx, %rcx
    jz              .Lv2dot_ret

    cmpq            $8, %rcx
    jb              .Lv2dot_tail4

    .p2align 4
.Lv2dot_loop8:
    vmovups         0(%rsi),  %ymm0
    vmovups         32(%rsi), %ymm1
    vmulps          0(%rdx),  %ymm0, %ymm0      /* [px0,py0,px1,py1 | px2,py2,px3,py3] */
    vmulps          32(%rdx), %ymm1, %ymm1      /* [px4,py4,px5,py5 | px6,py6,px7,py7] */

    vshufps         $0x88, %ymm1, %ymm0, %ymm2  /* [px0,px1,px4,px5 | px2,px3,px6,px7] */
    vshufps         $0xDD, %ymm1, %ymm0, %ymm3  /* [py0,py1,py4,py5 | py2,py3,py6,py7] */
    vaddps          %ymm3, %ymm2, %ymm0         /* [d0,d1,d4,d5     | d2,d3,d6,d7] */
    vpermpd         $0xD8, %ymm0, %ymm0         /* [d0,d1,d2,d3     | d4,d5,d6,d7] */
    vmovups         %ymm0, 0(%rdi)

    addq            $64, %rsi
    addq            $64, %rdx
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lv2dot_loop8

.Lv2dot_tail4:
    cmpq            $4, %rcx
    jb              .Lv2dot_tail1

    vmovups         0(%rsi),  %xmm0
    vmovups         16(%rsi), %xmm1
    vmulps          0(%rdx),  %xmm0, %xmm0      /* [px0,py0,px1,py1] */
    vmulps          16(%rdx), %xmm1, %xmm1      /* [px2,py2,px3,py3] */

    vshufps         $0x88, %xmm1, %xmm0, %xmm2  /* [px0,px1,px2,px3] */
    vshufps         $0xDD, %xmm1, %xmm0, %xmm3  /* [py0,py1,py2,py3] */
    vaddps          %xmm3, %xmm2, %xmm0         /* [d0,d1,d2,d3] */
    vmovups         %xmm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdx
    addq            $16, %rdi
    subq            $4, %rcx

.Lv2dot_tail1:
    testq           %rcx, %rcx
    jz              .Lv2dot_done

    .p2align 4
.Lv2dot_tloop:
    vmovss          0(%rsi), %xmm0
    vmovss          4(%rsi), %xmm1
    vmulss          0(%rdx), %xmm0, %xmm0
    vmulss          4(%rdx), %xmm1, %xmm1
    vaddss          %xmm1, %xmm0, %xmm0
    vmovss          %xmm0, 0(%rdi)

    addq            $8, %rsi
    addq            $8, %rdx
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lv2dot_tloop

.Lv2dot_done:
    vzeroupper
.Lv2dot_ret:
    ret
    .size kn_vec2_dot_batch_avx2, .-kn_vec2_dot_batch_avx2


/*
 * void kn_rgba_alpha_scale_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t scale,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Scales each pixel's alpha channel while keeping RGB untouched using exact
 * div255 rounding:
 *   x = src[4*i + 3] * scale + 128
 *   dst[4*i + 3] = (x + (x >> 8)) >> 8
 * Shifts alpha into the low u16 lane of each dword so u16 arithmetic handles
 * max value 65025 + 128 + 254 = 65407 <= 65535 without unpack/pack.
 * Processes 8 px/iter (YMM), 4 px (XMM), then 1 px tail. Zero stack usage;
 * zero over-read; safe in-place dst == src.
 */
    .globl kn_rgba_alpha_scale_avx2
    .type  kn_rgba_alpha_scale_avx2, @function
    .p2align 4
kn_rgba_alpha_scale_avx2:
    testq           %rcx, %rcx
    jz              .Lascale_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4            /* scale (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* RGB keep mask */

    cmpq            $8, %rcx
    jb              .Lascale_tail4

    .p2align 4
.Lascale_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpsrld          $24, %ymm0, %ymm1       /* [a, 0] per dword */
    vpmullw         %ymm4, %ymm1, %ymm1     /* low u16: a * scale */
    vpaddw          %ymm5, %ymm1, %ymm1     /* low u16: a * scale + 128 */
    vpsrlw          $8, %ymm1, %ymm2
    vpaddw          %ymm2, %ymm1, %ymm1     /* low u16: tmp + (tmp >> 8) */
    vpsrlw          $8, %ymm1, %ymm1        /* low u16: scaled alpha */
    vpslld          $24, %ymm1, %ymm1       /* move to byte 3; clears low 24b */
    vpand           %ymm6, %ymm0, %ymm0     /* clear old alpha */
    vpor            %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lascale_loop8

.Lascale_tail4:
    cmpq            $4, %rcx
    jb              .Lascale_tail1

    vmovdqu         0(%rsi), %xmm0
    vpsrld          $24, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpslld          $24, %xmm1, %xmm1
    vpand           %xmm6, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lascale_tail1:
    testq           %rcx, %rcx
    jz              .Lascale_done

    .p2align 4
.Lascale_tloop:
    vmovd           0(%rsi), %xmm0
    vpsrld          $24, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpslld          $24, %xmm1, %xmm1
    vpand           %xmm6, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lascale_tloop

.Lascale_done:
    vzeroupper
.Lascale_ret:
    ret
    .size kn_rgba_alpha_scale_avx2, .-kn_rgba_alpha_scale_avx2


/*
 * void kn_vec2_len_sq_batch_avx2(
 *     float *out,         // %rdi (count floats)
 *     const float *v,     // %rsi (count * 2 floats)
 *     size_t count)       // %rdx
 *
 * Computes 8 2D squared lengths per YMM iteration:
 *   out[i] = v[2*i] * v[2*i] + v[2*i + 1] * v[2*i + 1]
 * Uses vmulps + vshufps + vaddps + vpermpd (no vhaddps, no FMA rounding
 * drift vs scalar/SSE, bit-exact IEEE-754 parity including NaN/Inf/-0.0/+0.0).
 * Handles 4-pair XMM tail and 1-pair scalar tail. Zero stack usage.
 * Safe for out == v.
 */
    .globl kn_vec2_len_sq_batch_avx2
    .type  kn_vec2_len_sq_batch_avx2, @function
    .p2align 4
kn_vec2_len_sq_batch_avx2:
    testq           %rdx, %rdx
    jz              .Lv2lsq_ret

    cmpq            $8, %rdx
    jb              .Lv2lsq_tail4

    .p2align 4
.Lv2lsq_loop8:
    vmovups         0(%rsi),  %ymm0
    vmovups         32(%rsi), %ymm1
    vmulps          %ymm0, %ymm0, %ymm0         /* [x0^2,y0^2,x1^2,y1^2 | x2^2,y2^2,x3^2,y3^2] */
    vmulps          %ymm1, %ymm1, %ymm1         /* [x4^2,y4^2,x5^2,y5^2 | x6^2,y6^2,x7^2,y7^2] */

    vshufps         $0x88, %ymm1, %ymm0, %ymm2  /* [x0^2,x1^2,x4^2,x5^2 | x2^2,x3^2,x6^2,x7^2] */
    vshufps         $0xDD, %ymm1, %ymm0, %ymm3  /* [y0^2,y1^2,y4^2,y5^2 | y2^2,y3^2,y6^2,y7^2] */
    vaddps          %ymm3, %ymm2, %ymm0         /* [s0,s1,s4,s5         | s2,s3,s6,s7] */
    vpermpd         $0xD8, %ymm0, %ymm0         /* [s0,s1,s2,s3         | s4,s5,s6,s7] */
    vmovups         %ymm0, 0(%rdi)

    addq            $64, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lv2lsq_loop8

.Lv2lsq_tail4:
    cmpq            $4, %rdx
    jb              .Lv2lsq_tail1

    vmovups         0(%rsi),  %xmm0
    vmovups         16(%rsi), %xmm1
    vmulps          %xmm0, %xmm0, %xmm0
    vmulps          %xmm1, %xmm1, %xmm1

    vshufps         $0x88, %xmm1, %xmm0, %xmm2
    vshufps         $0xDD, %xmm1, %xmm0, %xmm3
    vaddps          %xmm3, %xmm2, %xmm0
    vmovups         %xmm0, 0(%rdi)

    addq            $32, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lv2lsq_tail1:
    testq           %rdx, %rdx
    jz              .Lv2lsq_done

    .p2align 4
.Lv2lsq_tloop:
    vmovss          0(%rsi), %xmm0
    vmovss          4(%rsi), %xmm1
    vmulss          %xmm0, %xmm0, %xmm0
    vmulss          %xmm1, %xmm1, %xmm1
    vaddss          %xmm1, %xmm0, %xmm0
    vmovss          %xmm0, 0(%rdi)

    addq            $8, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lv2lsq_tloop

.Lv2lsq_done:
    vzeroupper
.Lv2lsq_ret:
    ret
    .size kn_vec2_len_sq_batch_avx2, .-kn_vec2_len_sq_batch_avx2


/*
 * void kn_rgba_invert_rgb_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * XORs R, G, B bytes with 0xFF while preserving alpha bytes using a broadcast
 * 0x00FFFFFF mask. Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM
 * tail, and 1 px (4 B) scalar tail. Zero stack usage; safe in-place dst==src;
 * zero over-read; 0-LSB exact.
 */
    .globl kn_rgba_invert_rgb_avx2
    .type  kn_rgba_invert_rgb_avx2, @function
    .p2align 4
kn_rgba_invert_rgb_avx2:
    testq           %rdx, %rdx
    jz              .Linv_ret

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm4
    vpbroadcastd    %xmm4, %ymm4

    cmpq            $8, %rdx
    jb              .Linv_tail4

    .p2align 4
.Linv_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpxor           %ymm4, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Linv_loop8

.Linv_tail4:
    cmpq            $4, %rdx
    jb              .Linv_tail1

    vmovdqu         0(%rsi), %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Linv_tail1:
    testq           %rdx, %rdx
    jz              .Linv_done

    .p2align 4
.Linv_tloop:
    vmovd           0(%rsi), %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Linv_tloop

.Linv_done:
    vzeroupper
.Linv_ret:
    ret
    .size kn_rgba_invert_rgb_avx2, .-kn_rgba_invert_rgb_avx2


/*
 * void kn_vec2_norm_batch_avx2(
 *     float *out,         // %rdi (count * 2 floats)
 *     const float *v,     // %rsi (count * 2 floats)
 *     size_t count)       // %rdx
 *
 * Normalizes 8 2D float vectors per YMM iteration:
 *   len_sq = x*x + y*y
 *   if (len_sq > 0.0f) inv = 1.0f / sqrt(len_sq), out = {x*inv, y*inv}
 *   else out = {+0.0f, +0.0f}
 * Computes 1 vsqrtps + 1 vdivps per 8 pairs by compacting len_sq via vshufps
 * and expanding inv/mask via vunpcklps/vunpckhps (zero cross-lane shuffles).
 * Handles 4-pair XMM tail and 1-pair scalar tail. Zero stack usage; zero libm;
 * safe for out == v.
 */
    .globl kn_vec2_norm_batch_avx2
    .type  kn_vec2_norm_batch_avx2, @function
    .p2align 4
kn_vec2_norm_batch_avx2:
    testq           %rdx, %rdx
    jz              .Lv2n_ret

    vxorps          %ymm15, %ymm15, %ymm15      /* 0.0f */
    movl            $0x3f800000, %eax           /* 1.0f */
    vmovd           %eax, %xmm14
    vbroadcastss    %xmm14, %ymm14

    cmpq            $8, %rdx
    jb              .Lv2n_tail4

    .p2align 4
.Lv2n_loop8:
    vmovups         0(%rsi),  %ymm0             /* [x0,y0,x1,y1 | x2,y2,x3,y3] */
    vmovups         32(%rsi), %ymm1             /* [x4,y4,x5,y5 | x6,y6,x7,y7] */
    vmulps          %ymm0, %ymm0, %ymm2         /* squares 0..3 */
    vmulps          %ymm1, %ymm1, %ymm3         /* squares 4..7 */

    vshufps         $0x88, %ymm3, %ymm2, %ymm4  /* [x0^2,x1^2,x4^2,x5^2 | x2^2,x3^2,x6^2,x7^2] */
    vshufps         $0xDD, %ymm3, %ymm2, %ymm5  /* [y0^2,y1^2,y4^2,y5^2 | y2^2,y3^2,y6^2,y7^2] */
    vaddps          %ymm5, %ymm4, %ymm4         /* [lsq0,lsq1,lsq4,lsq5 | lsq2,lsq3,lsq6,lsq7] */

    vcmpltps        %ymm4, %ymm15, %ymm5        /* mask: 0.0f < lsq (false for 0, -0, NaN) */
    vsqrtps         %ymm4, %ymm4                /* len */
    vblendvps       %ymm5, %ymm4, %ymm14, %ymm4 /* safe_len = (lsq > 0) ? len : 1.0f */
    vdivps          %ymm4, %ymm14, %ymm4        /* inv = 1.0f / safe_len */

    vunpcklps       %ymm4, %ymm4, %ymm6         /* [inv0,inv0,inv1,inv1 | inv2,inv2,inv3,inv3] */
    vunpckhps       %ymm4, %ymm4, %ymm7         /* [inv4,inv4,inv5,inv5 | inv6,inv6,inv7,inv7] */
    vunpcklps       %ymm5, %ymm5, %ymm8         /* [m0,m0,m1,m1 | m2,m2,m3,m3] */
    vunpckhps       %ymm5, %ymm5, %ymm9         /* [m4,m4,m5,m5 | m6,m6,m7,m7] */

    vmulps          %ymm6, %ymm0, %ymm0
    vmulps          %ymm7, %ymm1, %ymm1
    vandps          %ymm8, %ymm0, %ymm0
    vandps          %ymm9, %ymm1, %ymm1

    vmovups         %ymm0, 0(%rdi)
    vmovups         %ymm1, 32(%rdi)

    addq            $64, %rsi
    addq            $64, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lv2n_loop8

.Lv2n_tail4:
    cmpq            $4, %rdx
    jb              .Lv2n_tail1

    vmovups         0(%rsi),  %xmm0
    vmovups         16(%rsi), %xmm1
    vmulps          %xmm0, %xmm0, %xmm2
    vmulps          %xmm1, %xmm1, %xmm3

    vshufps         $0x88, %xmm3, %xmm2, %xmm4
    vshufps         $0xDD, %xmm3, %xmm2, %xmm5
    vaddps          %xmm5, %xmm4, %xmm4

    vcmpltps        %xmm4, %xmm15, %xmm5
    vsqrtps         %xmm4, %xmm4
    vblendvps       %xmm5, %xmm4, %xmm14, %xmm4
    vdivps          %xmm4, %xmm14, %xmm4

    vunpcklps       %xmm4, %xmm4, %xmm6
    vunpckhps       %xmm4, %xmm4, %xmm7
    vunpcklps       %xmm5, %xmm5, %xmm8
    vunpckhps       %xmm5, %xmm5, %xmm9

    vmulps          %xmm6, %xmm0, %xmm0
    vmulps          %xmm7, %xmm1, %xmm1
    vandps          %xmm8, %xmm0, %xmm0
    vandps          %xmm9, %xmm1, %xmm1

    vmovups         %xmm0, 0(%rdi)
    vmovups         %xmm1, 16(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $4, %rdx

.Lv2n_tail1:
    testq           %rdx, %rdx
    jz              .Lv2n_done

    .p2align 4
.Lv2n_tloop:
    vmovss          0(%rsi), %xmm0
    vmovss          4(%rsi), %xmm1
    vmulss          %xmm0, %xmm0, %xmm2
    vmulss          %xmm1, %xmm1, %xmm3
    vaddss          %xmm3, %xmm2, %xmm2
    vcomiss         %xmm15, %xmm2
    jbe             .Lv2n_tzero
    vsqrtss         %xmm2, %xmm2, %xmm2
    vdivss          %xmm2, %xmm14, %xmm2
    vmulss          %xmm2, %xmm0, %xmm0
    vmulss          %xmm2, %xmm1, %xmm1
    vmovss          %xmm0, 0(%rdi)
    vmovss          %xmm1, 4(%rdi)
    jmp             .Lv2n_tnext
.Lv2n_tzero:
    vmovss          %xmm15, 0(%rdi)
    vmovss          %xmm15, 4(%rdi)
.Lv2n_tnext:
    addq            $8, %rsi
    addq            $8, %rdi
    decq            %rdx
    jnz             .Lv2n_tloop

.Lv2n_done:
    vzeroupper
.Lv2n_ret:
    ret
    .size kn_vec2_norm_batch_avx2, .-kn_vec2_norm_batch_avx2


/*
 * void kn_rgba_threshold_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t thresh,          // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Applies an alpha-cutout threshold mask while keeping RGB unchanged:
 *   dst[4*i + 3] = (src[4*i + 3] >= thresh) ? 255 : 0
 * Compares shifted unsigned alpha against (int32_t)thresh - 1 in [-1, 254]
 * via signed vpcmpgtd. Processes 8 px (32 B) per YMM iteration, 4 px (16 B)
 * XMM tail, and 1 px (4 B) scalar tail. Zero stack usage; safe in-place
 * dst == src; zero over-read; 0-LSB exact.
 */
    .globl kn_rgba_threshold_alpha_avx2
    .type  kn_rgba_threshold_alpha_avx2, @function
    .p2align 4
kn_rgba_threshold_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lta_ret

    movzbl          %dl, %eax
    decl            %eax                    /* thresh - 1 in [-1, 254] */
    vmovd           %eax, %xmm4
    vpbroadcastd    %xmm4, %ymm4

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm5
    vpbroadcastd    %xmm5, %ymm5            /* RGB keep mask */

    movl            $0xff000000, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* alpha 255 mask */

    cmpq            $8, %rcx
    jb              .Lta_tail4

    .p2align 4
.Lta_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpsrld          $24, %ymm0, %ymm1       /* a in [0, 255] */
    vpcmpgtd        %ymm4, %ymm1, %ymm1     /* 0xffffffff if a >= thresh else 0 */
    vpand           %ymm6, %ymm1, %ymm1     /* 0xff000000 if a >= thresh else 0 */
    vpand           %ymm5, %ymm0, %ymm0     /* keep RGB, clear old alpha */
    vpor            %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lta_loop8

.Lta_tail4:
    cmpq            $4, %rcx
    jb              .Lta_tail1

    vmovdqu         0(%rsi), %xmm0
    vpsrld          $24, %xmm0, %xmm1
    vpcmpgtd        %xmm4, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rcx

.Lta_tail1:
    testq           %rcx, %rcx
    jz              .Lta_done

    .p2align 4
.Lta_tloop:
    vmovd           0(%rsi), %xmm0
    vpsrld          $24, %xmm0, %xmm1
    vpcmpgtd        %xmm4, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lta_tloop

.Lta_done:
    vzeroupper
.Lta_ret:
    ret
    .size kn_rgba_threshold_alpha_avx2, .-kn_rgba_threshold_alpha_avx2


/*
 * void kn_vec2_lerp_batch_avx2(
 *     float *out,         // %rdi (count * 2 floats)
 *     const float *a,     // %rsi (count * 2 floats)
 *     const float *b,     // %rdx (count * 2 floats)
 *     float t,            // %xmm0
 *     size_t count)       // %rcx (number of 2D pairs)
 *
 * Computes out[i] = a[i] + (b[i] - a[i]) * t over 2 * count floats using exact
 * non-FMA vsubps + vmulps + vaddps so scalar, AVX2, and WASM SIMD128 match
 * bit-for-bit including NaN, Inf, subnormals, and -0.0/+0.0.
 * Processes 4 pairs (8 floats / 32 B) per YMM iteration, 2 pairs (16 B) XMM
 * tail, and 1 pair (8 B) vmovsd tail. Zero stack usage; safe for out == a,
 * out == b, or out == a == b.
 */
    .globl kn_vec2_lerp_batch_avx2
    .type  kn_vec2_lerp_batch_avx2, @function
    .p2align 4
kn_vec2_lerp_batch_avx2:
    testq           %rcx, %rcx
    jz              .Lv2l_ret

    vbroadcastss    %xmm0, %ymm3            /* t x 8 */

    cmpq            $4, %rcx
    jb              .Lv2l_tail2

    .p2align 4
.Lv2l_loop4:
    vmovups         0(%rsi), %ymm0          /* a */
    vmovups         0(%rdx), %ymm1          /* b */
    vsubps          %ymm0, %ymm1, %ymm2     /* b - a */
    vmulps          %ymm3, %ymm2, %ymm2     /* (b - a) * t */
    vaddps          %ymm2, %ymm0, %ymm0     /* a + (b - a) * t */
    vmovups         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $4, %rcx
    cmpq            $4, %rcx
    jae             .Lv2l_loop4

.Lv2l_tail2:
    cmpq            $2, %rcx
    jb              .Lv2l_tail1

    vmovups         0(%rsi), %xmm0
    vmovups         0(%rdx), %xmm1
    vsubps          %xmm0, %xmm1, %xmm2
    vmulps          %xmm3, %xmm2, %xmm2
    vaddps          %xmm2, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $2, %rcx

.Lv2l_tail1:
    testq           %rcx, %rcx
    jz              .Lv2l_done

    vmovsd          0(%rsi), %xmm0
    vmovsd          0(%rdx), %xmm1
    vsubps          %xmm0, %xmm1, %xmm2
    vmulps          %xmm3, %xmm2, %xmm2
    vaddps          %xmm2, %xmm0, %xmm0
    vmovsd          %xmm0, 0(%rdi)

.Lv2l_done:
    vzeroupper
.Lv2l_ret:
    ret
    .size kn_vec2_lerp_batch_avx2, .-kn_vec2_lerp_batch_avx2


/*
 * void kn_rgba_set_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t alpha,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Sets every pixel's alpha byte to constant alpha (0..255) while preserving
 * R, G, B via vpand(0x00FFFFFF) | vpor(alpha << 24). Processes 8 px (32 B)
 * per YMM iteration, 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail.
 * Zero stack usage; safe in-place dst == src; zero over-read; 0-LSB exact.
 */
    .globl kn_rgba_set_alpha_avx2
    .type  kn_rgba_set_alpha_avx2, @function
    .p2align 4
kn_rgba_set_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lsa_ret

    movzbl          %dl, %eax
    shll            $24, %eax
    vmovd           %eax, %xmm4
    vpbroadcastd    %xmm4, %ymm4            /* alpha << 24 */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm5
    vpbroadcastd    %xmm5, %ymm5            /* RGB keep mask */

    cmpq            $8, %rcx
    jb              .Lsa_tail4

    .p2align 4
.Lsa_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpand           %ymm5, %ymm0, %ymm0
    vpor            %ymm4, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lsa_loop8

.Lsa_tail4:
    cmpq            $4, %rcx
    jb              .Lsa_tail1

    vmovdqu         0(%rsi), %xmm0
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm4, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rcx

.Lsa_tail1:
    testq           %rcx, %rcx
    jz              .Lsa_done

    .p2align 4
.Lsa_tloop:
    vmovd           0(%rsi), %xmm0
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm4, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lsa_tloop

.Lsa_done:
    vzeroupper
.Lsa_ret:
    ret
    .size kn_rgba_set_alpha_avx2, .-kn_rgba_set_alpha_avx2


/*
 * void kn_vec3_scale_batch_avx2(
 *     float *out,         // %rdi (count * 3 floats)
 *     const float *v,     // %rsi (count * 3 floats)
 *     float s,            // %xmm0
 *     size_t count)       // %rdx (number of 3D triples)
 *
 * Computes out[i] = v[i] * s over 3 * count floats. Processes 8 floats (32 B)
 * per YMM iteration, 4 floats (16 B) XMM tail, and 1 float (4 B) scalar tail.
 * Zero stack usage; safe in-place out == v; bit-exact IEEE-754 parity
 * including NaN, Inf, -0.0, +0.0, subnormals, and overflow.
 */
    .globl kn_vec3_scale_batch_avx2
    .type  kn_vec3_scale_batch_avx2, @function
    .p2align 4
kn_vec3_scale_batch_avx2:
    testq           %rdx, %rdx
    jz              .Lv3s_ret

    leaq            (%rdx,%rdx,2), %rdx     /* n = count * 3 floats */
    vbroadcastss    %xmm0, %ymm1            /* s x 8 */

    cmpq            $8, %rdx
    jb              .Lv3s_tail4

    .p2align 4
.Lv3s_loop8:
    vmovups         0(%rsi), %ymm0
    vmulps          %ymm1, %ymm0, %ymm0     /* v * s */
    vmovups         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lv3s_loop8

.Lv3s_tail4:
    cmpq            $4, %rdx
    jb              .Lv3s_tail1

    vmovups         0(%rsi), %xmm0
    vmulps          %xmm1, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lv3s_tail1:
    testq           %rdx, %rdx
    jz              .Lv3s_done

    .p2align 4
.Lv3s_tloop:
    vmovss          0(%rsi), %xmm0
    vmulss          %xmm1, %xmm0, %xmm0
    vmovss          %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lv3s_tloop

.Lv3s_done:
    vzeroupper
.Lv3s_ret:
    ret
    .size kn_vec3_scale_batch_avx2, .-kn_vec3_scale_batch_avx2


/*
 * void kn_rgba_brightness_bias_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     int delta,               // %edx (signed bias, clamped to [-255, 255])
 *     size_t pixel_count)      // %rcx
 *
 * Adds signed bias delta to R, G, B bytes with unsigned saturation while
 * preserving alpha verbatim by setting the alpha bias lane to 0.
 * Uses vpaddusb for delta >= 0 and vpsubusb for delta < 0.
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe in-place dst == src; zero
 * over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_brightness_bias_avx2
    .type  kn_rgba_brightness_bias_avx2, @function
    .p2align 4
kn_rgba_brightness_bias_avx2:
    testq           %rcx, %rcx
    jz              .Lrbb_ret

    testl           %edx, %edx
    js              .Lrbb_neg

    cmpl            $255, %edx
    jle             .Lrbb_pos_ok
    movl            $255, %edx
.Lrbb_pos_ok:
    imull           $0x00010101, %edx, %eax /* 0x00_mag_mag_mag */
    vmovd           %eax, %xmm1
    vpbroadcastd    %xmm1, %ymm1

    cmpq            $8, %rcx
    jb              .Lrbb_pos_tail4

    .p2align 4
.Lrbb_pos_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpaddusb        %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lrbb_pos_loop8

.Lrbb_pos_tail4:
    cmpq            $4, %rcx
    jb              .Lrbb_pos_tail1

    vmovdqu         0(%rsi), %xmm0
    vpaddusb        %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rcx

.Lrbb_pos_tail1:
    testq           %rcx, %rcx
    jz              .Lrbb_done

    .p2align 4
.Lrbb_pos_tloop:
    vmovd           0(%rsi), %xmm0
    vpaddusb        %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lrbb_pos_tloop
    jmp             .Lrbb_done

.Lrbb_neg:
    cmpl            $-255, %edx
    jge             .Lrbb_neg_ok
    movl            $-255, %edx
.Lrbb_neg_ok:
    negl            %edx
    imull           $0x00010101, %edx, %eax /* 0x00_mag_mag_mag */
    vmovd           %eax, %xmm1
    vpbroadcastd    %xmm1, %ymm1

    cmpq            $8, %rcx
    jb              .Lrbb_neg_tail4

    .p2align 4
.Lrbb_neg_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpsubusb        %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lrbb_neg_loop8

.Lrbb_neg_tail4:
    cmpq            $4, %rcx
    jb              .Lrbb_neg_tail1

    vmovdqu         0(%rsi), %xmm0
    vpsubusb        %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rcx

.Lrbb_neg_tail1:
    testq           %rcx, %rcx
    jz              .Lrbb_done

    .p2align 4
.Lrbb_neg_tloop:
    vmovd           0(%rsi), %xmm0
    vpsubusb        %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lrbb_neg_tloop

.Lrbb_done:
    vzeroupper
.Lrbb_ret:
    ret
    .size kn_rgba_brightness_bias_avx2, .-kn_rgba_brightness_bias_avx2


/*
 * void kn_vec3_add_batch_avx2(
 *     float *out,         // %rdi (count * 3 floats)
 *     const float *a,     // %rsi (count * 3 floats)
 *     const float *b,     // %rdx (count * 3 floats)
 *     size_t count)       // %rcx (number of 3D triples)
 *
 * Computes out[i] = a[i] + b[i] over 3 * count floats. Processes 8 floats
 * (32 B) per YMM iteration, 4 floats (16 B) XMM tail, and 1 float (4 B)
 * scalar tail. Zero stack usage; safe aliasing out == a, out == b, or
 * a == b; bit-exact IEEE-754 parity including NaN, Inf, -0.0, +0.0,
 * subnormals, and overflow.
 */
    .globl kn_vec3_add_batch_avx2
    .type  kn_vec3_add_batch_avx2, @function
    .p2align 4
kn_vec3_add_batch_avx2:
    testq           %rcx, %rcx
    jz              .Lv3a_ret

    leaq            (%rcx,%rcx,2), %rcx     /* n = count * 3 floats */

    cmpq            $8, %rcx
    jb              .Lv3a_tail4

    .p2align 4
.Lv3a_loop8:
    vmovups         0(%rsi), %ymm0
    vmovups         0(%rdx), %ymm1
    vaddps          %ymm1, %ymm0, %ymm0     /* a + b */
    vmovups         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdx
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lv3a_loop8

.Lv3a_tail4:
    cmpq            $4, %rcx
    jb              .Lv3a_tail1

    vmovups         0(%rsi), %xmm0
    vmovups         0(%rdx), %xmm1
    vaddps          %xmm1, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdx
    addq            $16, %rdi
    subq            $4, %rcx

.Lv3a_tail1:
    testq           %rcx, %rcx
    jz              .Lv3a_done

    .p2align 4
.Lv3a_tloop:
    vmovss          0(%rsi), %xmm0
    vmovss          0(%rdx), %xmm1
    vaddss          %xmm1, %xmm0, %xmm0
    vmovss          %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdx
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lv3a_tloop

.Lv3a_done:
    vzeroupper
.Lv3a_ret:
    ret
    .size kn_vec3_add_batch_avx2, .-kn_vec3_add_batch_avx2


/*
 * void kn_rgba_channel_max_rgb_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel m = max(R, G, B) and writes {m, m, m, A} while keeping
 * the alpha byte untouched. Uses two in-lane RGB rotations (vpshufb) and two
 * unsigned byte max ops (vpmaxub). Processes 8 px (32 B) per YMM iteration,
 * 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail. Zero stack usage; safe
 * in-place dst == src; zero over-read; 0-LSB exact parity across scalar,
 * x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_channel_max_rgb_avx2
    .type  kn_rgba_channel_max_rgb_avx2, @function
    .p2align 4
kn_rgba_channel_max_rgb_avx2:
    testq           %rdx, %rdx
    jz              .Lcmrgb_ret

    vmovdqa         .Lcmrgb_rot1(%rip), %ymm4
    vmovdqa         .Lcmrgb_rot2(%rip), %ymm5

    cmpq            $8, %rdx
    jb              .Lcmrgb_tail4

    .p2align 4
.Lcmrgb_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpshufb         %ymm4, %ymm0, %ymm1     /* [G, B, R, A] */
    vpshufb         %ymm5, %ymm0, %ymm2     /* [B, R, G, A] */
    vpmaxub         %ymm1, %ymm0, %ymm0
    vpmaxub         %ymm2, %ymm0, %ymm0     /* [m, m, m, A] */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lcmrgb_loop8

.Lcmrgb_tail4:
    cmpq            $4, %rdx
    jb              .Lcmrgb_tail1

    vmovdqu         0(%rsi), %xmm0
    vpshufb         %xmm4, %xmm0, %xmm1
    vpshufb         %xmm5, %xmm0, %xmm2
    vpmaxub         %xmm1, %xmm0, %xmm0
    vpmaxub         %xmm2, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lcmrgb_tail1:
    testq           %rdx, %rdx
    jz              .Lcmrgb_done

    .p2align 4
.Lcmrgb_tloop:
    vmovd           0(%rsi), %xmm0
    vpshufb         %xmm4, %xmm0, %xmm1
    vpshufb         %xmm5, %xmm0, %xmm2
    vpmaxub         %xmm1, %xmm0, %xmm0
    vpmaxub         %xmm2, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lcmrgb_tloop

.Lcmrgb_done:
    vzeroupper
.Lcmrgb_ret:
    ret
    .size kn_rgba_channel_max_rgb_avx2, .-kn_rgba_channel_max_rgb_avx2


/*
 * void kn_vec3_sub_batch_avx2(
 *     float *out,         // %rdi (count * 3 floats)
 *     const float *a,     // %rsi (count * 3 floats)
 *     const float *b,     // %rdx (count * 3 floats)
 *     size_t count)       // %rcx (number of 3D triples)
 *
 * Computes out[i] = a[i] - b[i] over 3 * count floats. Processes 8 floats
 * (32 B) per YMM iteration, 4 floats (16 B) XMM tail, and 1 float (4 B)
 * scalar tail. Zero stack usage; safe aliasing out == a, out == b, or
 * a == b; bit-exact IEEE-754 parity including NaN, Inf, -0.0, +0.0,
 * subnormals, and overflow.
 */
    .globl kn_vec3_sub_batch_avx2
    .type  kn_vec3_sub_batch_avx2, @function
    .p2align 4
kn_vec3_sub_batch_avx2:
    testq           %rcx, %rcx
    jz              .Lv3sub_ret

    leaq            (%rcx,%rcx,2), %rcx     /* n = count * 3 floats */

    cmpq            $8, %rcx
    jb              .Lv3sub_tail4

    .p2align 4
.Lv3sub_loop8:
    vmovups         0(%rsi), %ymm0
    vmovups         0(%rdx), %ymm1
    vsubps          %ymm1, %ymm0, %ymm0     /* a - b */
    vmovups         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdx
    addq            $32, %rdi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lv3sub_loop8

.Lv3sub_tail4:
    cmpq            $4, %rcx
    jb              .Lv3sub_tail1

    vmovups         0(%rsi), %xmm0
    vmovups         0(%rdx), %xmm1
    vsubps          %xmm1, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdx
    addq            $16, %rdi
    subq            $4, %rcx

.Lv3sub_tail1:
    testq           %rcx, %rcx
    jz              .Lv3sub_done

    .p2align 4
.Lv3sub_tloop:
    vmovss          0(%rsi), %xmm0
    vmovss          0(%rdx), %xmm1
    vsubss          %xmm1, %xmm0, %xmm0
    vmovss          %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdx
    addq            $4, %rdi
    decq            %rcx
    jnz             .Lv3sub_tloop

.Lv3sub_done:
    vzeroupper
.Lv3sub_ret:
    ret
    .size kn_vec3_sub_batch_avx2, .-kn_vec3_sub_batch_avx2


/*
 * void kn_rgba_channel_min_rgb_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel m = min(R, G, B) and writes {m, m, m, A} while keeping
 * the alpha byte untouched. Reuses .Lcmrgb_rot1/.Lcmrgb_rot2 in-lane RGB
 * rotations (vpshufb) and two unsigned byte min ops (vpminub). Processes
 * 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px (4 B) scalar
 * tail. Zero stack usage; safe in-place dst == src; zero over-read; 0-LSB
 * exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_channel_min_rgb_avx2
    .type  kn_rgba_channel_min_rgb_avx2, @function
    .p2align 4
kn_rgba_channel_min_rgb_avx2:
    testq           %rdx, %rdx
    jz              .Lcminrgb_ret

    vmovdqa         .Lcmrgb_rot1(%rip), %ymm4
    vmovdqa         .Lcmrgb_rot2(%rip), %ymm5

    cmpq            $8, %rdx
    jb              .Lcminrgb_tail4

    .p2align 4
.Lcminrgb_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpshufb         %ymm4, %ymm0, %ymm1     /* [G, B, R, A] */
    vpshufb         %ymm5, %ymm0, %ymm2     /* [B, R, G, A] */
    vpminub         %ymm1, %ymm0, %ymm0
    vpminub         %ymm2, %ymm0, %ymm0     /* [m, m, m, A] */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rsi
    addq            $32, %rdi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lcminrgb_loop8

.Lcminrgb_tail4:
    cmpq            $4, %rdx
    jb              .Lcminrgb_tail1

    vmovdqu         0(%rsi), %xmm0
    vpshufb         %xmm4, %xmm0, %xmm1
    vpshufb         %xmm5, %xmm0, %xmm2
    vpminub         %xmm1, %xmm0, %xmm0
    vpminub         %xmm2, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rsi
    addq            $16, %rdi
    subq            $4, %rdx

.Lcminrgb_tail1:
    testq           %rdx, %rdx
    jz              .Lcminrgb_done

    .p2align 4
.Lcminrgb_tloop:
    vmovd           0(%rsi), %xmm0
    vpshufb         %xmm4, %xmm0, %xmm1
    vpshufb         %xmm5, %xmm0, %xmm2
    vpminub         %xmm1, %xmm0, %xmm0
    vpminub         %xmm2, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rsi
    addq            $4, %rdi
    decq            %rdx
    jnz             .Lcminrgb_tloop

.Lcminrgb_done:
    vzeroupper
.Lcminrgb_ret:
    ret
    .size kn_rgba_channel_min_rgb_avx2, .-kn_rgba_channel_min_rgb_avx2


/*
 * void kn_rgba_sub_sat_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes saturating unsigned byte difference dst[i] = max(0, a[i] - b[i])
 * using vpsubusb. Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM
 * tail, and 1 px (4 B) scalar tail. Zero stack usage; safe aliasing
 * dst == a, dst == b, or a == b; zero over-read; 0-LSB exact parity across
 * scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_sub_sat_avx2
    .type  kn_rgba_sub_sat_avx2, @function
    .p2align 4
kn_rgba_sub_sat_avx2:
    testq           %rcx, %rcx
    jz              .Lsub_ret

    cmpq            $8, %rcx
    jb              .Lsub_tail4

    .p2align 4
.Lsub_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpsubusb        0(%rdx), %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lsub_loop8

.Lsub_tail4:
    cmpq            $4, %rcx
    jb              .Lsub_tail1

    vmovdqu         0(%rsi), %xmm0
    vpsubusb        0(%rdx), %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lsub_tail1:
    testq           %rcx, %rcx
    jz              .Lsub_done

    .p2align 4
.Lsub_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpsubusb        %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lsub_tloop

.Lsub_done:
    vzeroupper
.Lsub_ret:
    ret
    .size kn_rgba_sub_sat_avx2, .-kn_rgba_sub_sat_avx2


/*
 * void kn_rgba_abs_diff_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte absolute difference dst[i] = abs(a[i] - b[i])
 * using branchless vpmaxub + vpminub + vpsubb. Processes 8 px (32 B) per
 * YMM iteration, 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail. Zero
 * stack usage; safe aliasing dst == a, dst == b, or a == b; zero over-read;
 * 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_abs_diff_avx2
    .type  kn_rgba_abs_diff_avx2, @function
    .p2align 4
kn_rgba_abs_diff_avx2:
    testq           %rcx, %rcx
    jz              .Labsd_ret

    cmpq            $8, %rcx
    jb              .Labsd_tail4

    .p2align 4
.Labsd_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdx), %ymm1
    vpmaxub         %ymm1, %ymm0, %ymm2
    vpminub         %ymm1, %ymm0, %ymm3
    vpsubb          %ymm3, %ymm2, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Labsd_loop8

.Labsd_tail4:
    cmpq            $4, %rcx
    jb              .Labsd_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1
    vpmaxub         %xmm1, %xmm0, %xmm2
    vpminub         %xmm1, %xmm0, %xmm3
    vpsubb          %xmm3, %xmm2, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Labsd_tail1:
    testq           %rcx, %rcx
    jz              .Labsd_done

    .p2align 4
.Labsd_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpmaxub         %xmm1, %xmm0, %xmm2
    vpminub         %xmm1, %xmm0, %xmm3
    vpsubb          %xmm3, %xmm2, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Labsd_tloop

.Labsd_done:
    vzeroupper
.Labsd_ret:
    ret
    .size kn_rgba_abs_diff_avx2, .-kn_rgba_abs_diff_avx2


/*
 * void kn_rgba_avg_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact rounded per-byte average dst[i] = (a[i] + b[i] + 1) >> 1
 * using single-instruction vpavgb. Processes 8 px (32 B) per YMM iteration,
 * 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail. Zero stack usage; safe
 * aliasing dst == a, dst == b, or a == b; zero over-read; 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_avg_u8_avx2
    .type  kn_rgba_avg_u8_avx2, @function
    .p2align 4
kn_rgba_avg_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lavgu8_ret

    cmpq            $8, %rcx
    jb              .Lavgu8_tail4

    .p2align 4
.Lavgu8_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpavgb          0(%rdx), %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lavgu8_loop8

.Lavgu8_tail4:
    cmpq            $4, %rcx
    jb              .Lavgu8_tail1

    vmovdqu         0(%rsi), %xmm0
    vpavgb          0(%rdx), %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lavgu8_tail1:
    testq           %rcx, %rcx
    jz              .Lavgu8_done

    .p2align 4
.Lavgu8_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpavgb          %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lavgu8_tloop

.Lavgu8_done:
    vzeroupper
.Lavgu8_ret:
    ret
    .size kn_rgba_avg_u8_avx2, .-kn_rgba_avg_u8_avx2


/*
 * void kn_rgba_blend_max_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte lighten blend dst[i] = max(a[i], b[i]) using
 * single-instruction vpmaxub. Processes 8 px (32 B) per YMM iteration,
 * 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail. Zero stack usage; safe
 * aliasing dst == a, dst == b, or a == b; zero over-read; 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_blend_max_avx2
    .type  kn_rgba_blend_max_avx2, @function
    .p2align 4
kn_rgba_blend_max_avx2:
    testq           %rcx, %rcx
    jz              .Lbmax_ret

    cmpq            $8, %rcx
    jb              .Lbmax_tail4

    .p2align 4
.Lbmax_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpmaxub         0(%rdx), %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lbmax_loop8

.Lbmax_tail4:
    cmpq            $4, %rcx
    jb              .Lbmax_tail1

    vmovdqu         0(%rsi), %xmm0
    vpmaxub         0(%rdx), %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lbmax_tail1:
    testq           %rcx, %rcx
    jz              .Lbmax_done

    .p2align 4
.Lbmax_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpmaxub         %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lbmax_tloop

.Lbmax_done:
    vzeroupper
.Lbmax_ret:
    ret
    .size kn_rgba_blend_max_avx2, .-kn_rgba_blend_max_avx2


/*
 * void kn_rgba_blend_min_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte darken blend dst[i] = min(a[i], b[i]) using
 * single-instruction vpminub. Processes 8 px (32 B) per YMM iteration,
 * 4 px (16 B) XMM tail, and 1 px (4 B) scalar tail. Zero stack usage; safe
 * aliasing dst == a, dst == b, or a == b; zero over-read; 0-LSB exact parity
 * across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_blend_min_avx2
    .type  kn_rgba_blend_min_avx2, @function
    .p2align 4
kn_rgba_blend_min_avx2:
    testq           %rcx, %rcx
    jz              .Lbmin_ret

    cmpq            $8, %rcx
    jb              .Lbmin_tail4

    .p2align 4
.Lbmin_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpminub         0(%rdx), %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lbmin_loop8

.Lbmin_tail4:
    cmpq            $4, %rcx
    jb              .Lbmin_tail1

    vmovdqu         0(%rsi), %xmm0
    vpminub         0(%rdx), %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lbmin_tail1:
    testq           %rcx, %rcx
    jz              .Lbmin_done

    .p2align 4
.Lbmin_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpminub         %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lbmin_tloop

.Lbmin_done:
    vzeroupper
.Lbmin_ret:
    ret
    .size kn_rgba_blend_min_avx2, .-kn_rgba_blend_min_avx2


/*
 * void kn_rgba_multiply_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte multiply blend dst[i] = div255(a[i] * b[i]) using
 * u16 exact rounding ((x + 128 + ((x + 128) >> 8)) >> 8). Max intermediate
 * value is 65025 + 128 + 254 = 65407 <= 65535 (unsigned u16 exact).
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe aliasing dst == a, dst == b, or
 * a == b; zero over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 */
    .globl kn_rgba_multiply_u8_avx2
    .type  kn_rgba_multiply_u8_avx2, @function
    .p2align 4
kn_rgba_multiply_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lmul8_ret

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lmul8_tail4

    .p2align 4
.Lmul8_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdx), %ymm1

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm2
    vpunpcklbw      %ymm6, %ymm1, %ymm3
    vpmullw         %ymm3, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpmullw         %ymm1, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lmul8_loop8

.Lmul8_tail4:
    cmpq            $4, %rcx
    jb              .Lmul8_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1

    vpunpcklbw      %xmm6, %xmm0, %xmm2
    vpunpcklbw      %xmm6, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lmul8_tail1:
    testq           %rcx, %rcx
    jz              .Lmul8_done

    .p2align 4
.Lmul8_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lmul8_tloop

.Lmul8_done:
    vzeroupper
.Lmul8_ret:
    ret
    .size kn_rgba_multiply_u8_avx2, .-kn_rgba_multiply_u8_avx2


/*
 * void kn_rgba_screen_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte screen blend:
 *   dst[i] = 255 - div255((255 - a[i]) * (255 - b[i]))
 * which equals a[i] + b[i] - div255(a[i] * b[i]) for all 65536 (a, b) pairs
 * using u16 exact rounding ((x + 128 + ((x + 128) >> 8)) >> 8). Processes
 * 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px (4 B) scalar
 * tail. Zero stack usage; safe aliasing dst == a, dst == b, or a == b; zero
 * over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_screen_u8_avx2
    .type  kn_rgba_screen_u8_avx2, @function
    .p2align 4
kn_rgba_screen_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lscr8_ret

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for unpack */
    vpcmpeqb        %ymm7, %ymm7, %ymm7     /* 0xff (u8x32) */

    cmpq            $8, %rcx
    jb              .Lscr8_tail4

    .p2align 4
.Lscr8_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdx), %ymm1
    vpxor           %ymm7, %ymm0, %ymm0     /* 255 - a */
    vpxor           %ymm7, %ymm1, %ymm1     /* 255 - b */

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm2
    vpunpcklbw      %ymm6, %ymm1, %ymm3
    vpmullw         %ymm3, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpmullw         %ymm1, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0
    vpxor           %ymm7, %ymm0, %ymm0     /* 255 - div255(...) */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lscr8_loop8

.Lscr8_tail4:
    cmpq            $4, %rcx
    jb              .Lscr8_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1
    vpxor           %xmm7, %xmm0, %xmm0
    vpxor           %xmm7, %xmm1, %xmm1

    vpunpcklbw      %xmm6, %xmm0, %xmm2
    vpunpcklbw      %xmm6, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vpxor           %xmm7, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lscr8_tail1:
    testq           %rcx, %rcx
    jz              .Lscr8_done

    .p2align 4
.Lscr8_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpxor           %xmm7, %xmm0, %xmm0
    vpxor           %xmm7, %xmm1, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vpxor           %xmm7, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lscr8_tloop

.Lscr8_done:
    vzeroupper
.Lscr8_ret:
    ret
    .size kn_rgba_screen_u8_avx2, .-kn_rgba_screen_u8_avx2


/*
 * void kn_rgba_overlay_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte Photoshop/CSS overlay blend:
 *   if a < 128: div255(2 * a * b)
 *   else:       255 - div255(2 * (255 - a) * (255 - b))
 * using branchless byte mask = (0 > (int8_t)a) ? 0xFF : 0x00, am = a ^ mask
 * (0..127), am2 = am + am (0..254), bm = b ^ mask (0..255), exact u16 div255
 * ((x + 128 + ((x + 128) >> 8)) >> 8), and dst = d ^ mask. Max intermediate
 * value is 2*127*255 + 128 + 253 = 65151 <= 65535 (unsigned u16 exact).
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe aliasing dst == a, dst == b, or
 * a == b; zero over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 */
    .globl kn_rgba_overlay_u8_avx2
    .type  kn_rgba_overlay_u8_avx2, @function
    .p2align 4
kn_rgba_overlay_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lovl8_ret

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for compare/unpack */

    cmpq            $8, %rcx
    jb              .Lovl8_tail4

    .p2align 4
.Lovl8_loop8:
    vmovdqu         0(%rsi), %ymm0          /* a */
    vmovdqu         0(%rdx), %ymm1          /* b */
    vpcmpgtb        %ymm0, %ymm6, %ymm4     /* mask = (a >= 128) ? 0xFF : 0x00 */
    vpxor           %ymm4, %ymm0, %ymm0     /* am in 0..127 */
    vpxor           %ymm4, %ymm1, %ymm1     /* bm in 0..255 */
    vpaddb          %ymm0, %ymm0, %ymm0     /* am2 = 2 * am in 0..254 */

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm2
    vpunpcklbw      %ymm6, %ymm1, %ymm3
    vpmullw         %ymm3, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpmullw         %ymm1, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0
    vpxor           %ymm4, %ymm0, %ymm0     /* d ^ mask */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lovl8_loop8

.Lovl8_tail4:
    cmpq            $4, %rcx
    jb              .Lovl8_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1
    vpcmpgtb        %xmm0, %xmm6, %xmm4
    vpxor           %xmm4, %xmm0, %xmm0
    vpxor           %xmm4, %xmm1, %xmm1
    vpaddb          %xmm0, %xmm0, %xmm0

    vpunpcklbw      %xmm6, %xmm0, %xmm2
    vpunpcklbw      %xmm6, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lovl8_tail1:
    testq           %rcx, %rcx
    jz              .Lovl8_done

    .p2align 4
.Lovl8_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpcmpgtb        %xmm0, %xmm6, %xmm4
    vpxor           %xmm4, %xmm0, %xmm0
    vpxor           %xmm4, %xmm1, %xmm1
    vpaddb          %xmm0, %xmm0, %xmm0
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lovl8_tloop

.Lovl8_done:
    vzeroupper
.Lovl8_ret:
    ret
    .size kn_rgba_overlay_u8_avx2, .-kn_rgba_overlay_u8_avx2


/*
 * void kn_rgba_hard_light_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte Photoshop/CSS hard-light blend (overlay with a and
 * b swapped):
 *   if b < 128: div255(2 * a * b)
 *   else:       255 - div255(2 * (255 - a) * (255 - b))
 * using branchless byte mask = (0 > (int8_t)b) ? 0xFF : 0x00, bm = b ^ mask
 * (0..127), bm2 = bm + bm (0..254), am = a ^ mask (0..255), exact u16 div255
 * ((x + 128 + ((x + 128) >> 8)) >> 8), and dst = d ^ mask. Max intermediate
 * value is 2*127*255 + 128 + 253 = 65151 <= 65535 (unsigned u16 exact).
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe aliasing dst == a, dst == b, or
 * a == b; zero over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 */
    .globl kn_rgba_hard_light_u8_avx2
    .type  kn_rgba_hard_light_u8_avx2, @function
    .p2align 4
kn_rgba_hard_light_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lhlt8_ret

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for compare/unpack */

    cmpq            $8, %rcx
    jb              .Lhlt8_tail4

    .p2align 4
.Lhlt8_loop8:
    vmovdqu         0(%rdx), %ymm0          /* b (control) */
    vmovdqu         0(%rsi), %ymm1          /* a */
    vpcmpgtb        %ymm0, %ymm6, %ymm4     /* mask = (b >= 128) ? 0xFF : 0x00 */
    vpxor           %ymm4, %ymm0, %ymm0     /* bm in 0..127 */
    vpxor           %ymm4, %ymm1, %ymm1     /* am in 0..255 */
    vpaddb          %ymm0, %ymm0, %ymm0     /* bm2 = 2 * bm in 0..254 */

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm2
    vpunpcklbw      %ymm6, %ymm1, %ymm3
    vpmullw         %ymm3, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpmullw         %ymm1, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0
    vpxor           %ymm4, %ymm0, %ymm0     /* d ^ mask */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lhlt8_loop8

.Lhlt8_tail4:
    cmpq            $4, %rcx
    jb              .Lhlt8_tail1

    vmovdqu         0(%rdx), %xmm0
    vmovdqu         0(%rsi), %xmm1
    vpcmpgtb        %xmm0, %xmm6, %xmm4
    vpxor           %xmm4, %xmm0, %xmm0
    vpxor           %xmm4, %xmm1, %xmm1
    vpaddb          %xmm0, %xmm0, %xmm0

    vpunpcklbw      %xmm6, %xmm0, %xmm2
    vpunpcklbw      %xmm6, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lhlt8_tail1:
    testq           %rcx, %rcx
    jz              .Lhlt8_done

    .p2align 4
.Lhlt8_tloop:
    vmovd           0(%rdx), %xmm0
    vmovd           0(%rsi), %xmm1
    vpcmpgtb        %xmm0, %xmm6, %xmm4
    vpxor           %xmm4, %xmm0, %xmm0
    vpxor           %xmm4, %xmm1, %xmm1
    vpaddb          %xmm0, %xmm0, %xmm0
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vpxor           %xmm4, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lhlt8_tloop

.Lhlt8_done:
    vzeroupper
.Lhlt8_ret:
    ret
    .size kn_rgba_hard_light_u8_avx2, .-kn_rgba_hard_light_u8_avx2


/*
 * void kn_rgba_exclusion_u8_avx2(
 *     uint8_t *dst_rgba,     // %rdi
 *     const uint8_t *a_rgba, // %rsi
 *     const uint8_t *b_rgba, // %rdx
 *     size_t pixel_count)    // %rcx
 *
 * Computes exact per-byte Photoshop/CSS exclusion blend:
 *   dst[i] = a[i] + b[i] - 2 * div255(a[i] * b[i])
 * where div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8.
 * Max intermediate value is 255*255 + 128 + 254 = 65407 <= 65535 (unsigned
 * u16 exact). Since 0 <= a + b - 2*div255(a*b) <= 255 for all byte pairs,
 * computing (a + b) - (d + d) mod 256 yields the exact byte result.
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe aliasing dst == a, dst == b, or
 * a == b; zero over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and
 * WASM SIMD128.
 */
    .globl kn_rgba_exclusion_u8_avx2
    .type  kn_rgba_exclusion_u8_avx2, @function
    .p2align 4
kn_rgba_exclusion_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lexcl8_ret

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */
    vpxor           %ymm6, %ymm6, %ymm6     /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lexcl8_tail4

    .p2align 4
.Lexcl8_loop8:
    vmovdqu         0(%rsi), %ymm0          /* a */
    vmovdqu         0(%rdx), %ymm1          /* b */
    vpaddb          %ymm1, %ymm0, %ymm4     /* a + b mod 256 */

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm6, %ymm0, %ymm2
    vpunpcklbw      %ymm6, %ymm1, %ymm3
    vpmullw         %ymm3, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm6, %ymm0, %ymm0
    vpunpckhbw      %ymm6, %ymm1, %ymm1
    vpmullw         %ymm1, %ymm0, %ymm0
    vpaddw          %ymm5, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0     /* d = div255(a * b) */
    vpaddb          %ymm0, %ymm0, %ymm0     /* 2 * d mod 256 */
    vpsubb          %ymm0, %ymm4, %ymm0     /* a + b - 2 * d */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lexcl8_loop8

.Lexcl8_tail4:
    cmpq            $4, %rcx
    jb              .Lexcl8_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdx), %xmm1
    vpaddb          %xmm1, %xmm0, %xmm4

    vpunpcklbw      %xmm6, %xmm0, %xmm2
    vpunpcklbw      %xmm6, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm6, %xmm0, %xmm0
    vpunpckhbw      %xmm6, %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vpaddb          %xmm0, %xmm0, %xmm0
    vpsubb          %xmm0, %xmm4, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $16, %rdx
    subq            $4, %rcx

.Lexcl8_tail1:
    testq           %rcx, %rcx
    jz              .Lexcl8_done

    .p2align 4
.Lexcl8_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdx), %xmm1
    vpaddb          %xmm1, %xmm0, %xmm4
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm1, %xmm0, %xmm0
    vpaddw          %xmm5, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vpaddb          %xmm0, %xmm0, %xmm0
    vpsubb          %xmm0, %xmm4, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    addq            $4, %rdx
    decq            %rcx
    jnz             .Lexcl8_tloop

.Lexcl8_done:
    vzeroupper
.Lexcl8_ret:
    ret
    .size kn_rgba_exclusion_u8_avx2, .-kn_rgba_exclusion_u8_avx2


/*
 * void kn_rgba_clamp_u8_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t lo,              // %dl
 *     uint8_t hi,              // %cl
 *     size_t pixel_count)      // %r8
 *
 * Computes exact per-byte unsigned clamp:
 *   dst[i] = min(max(src[i], lo), hi)
 * Swaps lo and hi when lo > hi to match scalar.
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack usage; safe in-place dst == src; zero
 * over-read; 0-LSB exact parity across scalar, x86_64 AVX2, and WASM SIMD128.
 */
    .globl kn_rgba_clamp_u8_avx2
    .type  kn_rgba_clamp_u8_avx2, @function
    .p2align 4
kn_rgba_clamp_u8_avx2:
    testq           %r8, %r8
    jz              .Lclmp8_ret

    movzbl          %dl, %edx
    movzbl          %cl, %ecx
    cmpl            %ecx, %edx
    jbe             .Lclmp8_ordered
    xchgl           %edx, %ecx
.Lclmp8_ordered:
    vmovd           %edx, %xmm2
    vpbroadcastb    %xmm2, %ymm2            /* lo (u8x32) */
    vmovd           %ecx, %xmm3
    vpbroadcastb    %xmm3, %ymm3            /* hi (u8x32) */

    cmpq            $8, %r8
    jb              .Lclmp8_tail4

    .p2align 4
.Lclmp8_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpmaxub         %ymm2, %ymm0, %ymm0
    vpminub         %ymm3, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %r8
    cmpq            $8, %r8
    jae             .Lclmp8_loop8

.Lclmp8_tail4:
    cmpq            $4, %r8
    jb              .Lclmp8_tail1

    vmovdqu         0(%rsi), %xmm0
    vpmaxub         %xmm2, %xmm0, %xmm0
    vpminub         %xmm3, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %r8

.Lclmp8_tail1:
    testq           %r8, %r8
    jz              .Lclmp8_done

    .p2align 4
.Lclmp8_tloop:
    vmovd           0(%rsi), %xmm0
    vpmaxub         %xmm2, %xmm0, %xmm0
    vpminub         %xmm3, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %r8
    jnz             .Lclmp8_tloop

.Lclmp8_done:
    vzeroupper
.Lclmp8_ret:
    ret
    .size kn_rgba_clamp_u8_avx2, .-kn_rgba_clamp_u8_avx2


/*
 * void kn_rgba_premul_over_const_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t alpha,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Blends src over dst with constant alpha in [0, 255] using exact div255:
 *   x = src[i] * alpha + dst[i] * (255 - alpha) + 128
 *   dst[i] = (x + (x >> 8)) >> 8
 * Max intermediate value is 255*255 + 128 + 254 = 65407 <= 65535 (unsigned
 * u16 exact). Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail,
 * and 1 px (4 B) scalar tail. Zero stack usage; safe in-place dst == src;
 * zero over-read; 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_premul_over_const_alpha_avx2
    .type  kn_rgba_premul_over_const_alpha_avx2, @function
    .p2align 4
kn_rgba_premul_over_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lpoca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4            /* alpha (u16x16) */

    movl            $255, %r8d
    subl            %eax, %r8d
    vmovd           %r8d, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 255 - alpha (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm6
    vpbroadcastw    %xmm6, %ymm6            /* 128 (u16x16) */
    vpxor           %ymm7, %ymm7, %ymm7     /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lpoca_tail4

    .p2align 4
.Lpoca_loop8:
    vmovdqu         0(%rsi), %ymm0          /* src */
    vmovdqu         0(%rdi), %ymm1          /* dst */

    /* Low bytes of each 128-bit lane (px 0,1 and px 4,5) */
    vpunpcklbw      %ymm7, %ymm0, %ymm2
    vpunpcklbw      %ymm7, %ymm1, %ymm3
    vpmullw         %ymm4, %ymm2, %ymm2
    vpmullw         %ymm5, %ymm3, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpaddw          %ymm6, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    /* High bytes of each 128-bit lane (px 2,3 and px 6,7) */
    vpunpckhbw      %ymm7, %ymm0, %ymm0
    vpunpckhbw      %ymm7, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm0, %ymm0
    vpmullw         %ymm5, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpaddw          %ymm6, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm1
    vpaddw          %ymm1, %ymm0, %ymm0
    vpsrlw          $8, %ymm0, %ymm0

    vpackuswb       %ymm0, %ymm2, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lpoca_loop8

.Lpoca_tail4:
    cmpq            $4, %rcx
    jb              .Lpoca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm1

    vpunpcklbw      %xmm7, %xmm0, %xmm2
    vpunpcklbw      %xmm7, %xmm1, %xmm3
    vpmullw         %xmm4, %xmm2, %xmm2
    vpmullw         %xmm5, %xmm3, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpaddw          %xmm6, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpunpckhbw      %xmm7, %xmm0, %xmm0
    vpunpckhbw      %xmm7, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm0, %xmm0
    vpmullw         %xmm5, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm6, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0

    vpackuswb       %xmm0, %xmm2, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lpoca_tail1:
    testq           %rcx, %rcx
    jz              .Lpoca_done

    .p2align 4
.Lpoca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpmovzxbw       %xmm1, %xmm1
    vpmullw         %xmm4, %xmm0, %xmm0
    vpmullw         %xmm5, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpaddw          %xmm6, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm1
    vpaddw          %xmm1, %xmm0, %xmm0
    vpsrlw          $8, %xmm0, %xmm0
    vpackuswb       %xmm0, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lpoca_tloop

.Lpoca_done:
    vzeroupper
.Lpoca_ret:
    ret
    .size kn_rgba_premul_over_const_alpha_avx2, .-kn_rgba_premul_over_const_alpha_avx2


/*
 * void kn_rgba_permute_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t p0,              // %dl
 *     uint8_t p1,              // %cl
 *     uint8_t p2,              // %r8b
 *     uint8_t p3,              // %r9b
 *     size_t pixel_count)      // 8(%rsp)
 *
 * General 4-channel RGBA byte permute per pixel via vpshufb:
 *   dst[4*i + c] = src[4*i + (perm[c] & 3)]
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack allocation; safe in-place dst == src; zero
 * over-read; 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_permute_avx2
    .type  kn_rgba_permute_avx2, @function
    .p2align 4
kn_rgba_permute_avx2:
    movq            8(%rsp), %rax
    testq           %rax, %rax
    jz              .Lperm_ret

    andl            $3, %edx
    andl            $3, %ecx
    andl            $3, %r8d
    andl            $3, %r9d
    shll            $8, %ecx
    orl             %ecx, %edx
    shll            $16, %r8d
    orl             %r8d, %edx
    shll            $24, %r9d
    orl             %r9d, %edx

    vmovd           %edx, %xmm2
    vpbroadcastd    %xmm2, %ymm2
    vpaddb          .Lperm_off(%rip), %ymm2, %ymm2

    cmpq            $8, %rax
    jb              .Lperm_tail4

    .p2align 4
.Lperm_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpshufb         %ymm2, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rax
    cmpq            $8, %rax
    jae             .Lperm_loop8

.Lperm_tail4:
    cmpq            $4, %rax
    jb              .Lperm_tail1

    vmovdqu         0(%rsi), %xmm0
    vpshufb         %xmm2, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rax

.Lperm_tail1:
    testq           %rax, %rax
    jz              .Lperm_done

    .p2align 4
.Lperm_tloop:
    vmovd           0(%rsi), %xmm0
    vpshufb         %xmm2, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rax
    jnz             .Lperm_tloop

.Lperm_done:
    vzeroupper
.Lperm_ret:
    ret
    .size kn_rgba_permute_avx2, .-kn_rgba_permute_avx2


/*
 * void kn_rgba_copy_rgb_keep_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Copies R, G, B bytes from src into dst while preserving dst's existing alpha
 * byte using 0x00FFFFFF / ~0x00FFFFFF masks (vpand / vpandn / vpor).
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack allocation; safe in-place dst == src; zero
 * over-read; 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_copy_rgb_keep_alpha_avx2
    .type  kn_rgba_copy_rgb_keep_alpha_avx2, @function
    .p2align 4
kn_rgba_copy_rgb_keep_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lcrka_ret

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm2
    vpbroadcastd    %xmm2, %ymm2            /* RGB mask (0x00FFFFFF) */

    cmpq            $8, %rdx
    jb              .Lcrka_tail4

    .p2align 4
.Lcrka_loop8:
    vmovdqu         0(%rsi), %ymm0          /* src */
    vmovdqu         0(%rdi), %ymm1          /* dst */
    vpand           %ymm2, %ymm0, %ymm0     /* src RGB */
    vpandn          %ymm1, %ymm2, %ymm1     /* dst A (~0x00FFFFFF & dst) */
    vpor            %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lcrka_loop8

.Lcrka_tail4:
    cmpq            $4, %rdx
    jb              .Lcrka_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm1
    vpand           %xmm2, %xmm0, %xmm0
    vpandn          %xmm1, %xmm2, %xmm1
    vpor            %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lcrka_tail1:
    testq           %rdx, %rdx
    jz              .Lcrka_done

    .p2align 4
.Lcrka_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm1
    vpand           %xmm2, %xmm0, %xmm0
    vpandn          %xmm1, %xmm2, %xmm1
    vpor            %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lcrka_tloop

.Lcrka_done:
    vzeroupper
.Lcrka_ret:
    ret
    .size kn_rgba_copy_rgb_keep_alpha_avx2, .-kn_rgba_copy_rgb_keep_alpha_avx2


/*
 * void kn_rgba_invert_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Inverts only the alpha byte (dst[4*i+3] = 255 - src[4*i+3] = A ^ 0xFF)
 * while leaving R, G, B untouched via vpbroadcastd(0xFF000000) + vpxor.
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack allocation; safe in-place dst == src; zero
 * over-read; 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_invert_alpha_avx2
    .type  kn_rgba_invert_alpha_avx2, @function
    .p2align 4
kn_rgba_invert_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Linva_ret

    movl            $0xff000000, %eax
    vmovd           %eax, %xmm2
    vpbroadcastd    %xmm2, %ymm2            /* Alpha mask (0xFF000000) */

    cmpq            $8, %rdx
    jb              .Linva_tail4

    .p2align 4
.Linva_loop8:
    vmovdqu         0(%rsi), %ymm0
    vpxor           %ymm2, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Linva_loop8

.Linva_tail4:
    cmpq            $4, %rdx
    jb              .Linva_tail1

    vmovdqu         0(%rsi), %xmm0
    vpxor           %xmm2, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Linva_tail1:
    testq           %rdx, %rdx
    jz              .Linva_done

    .p2align 4
.Linva_tloop:
    vmovd           0(%rsi), %xmm0
    vpxor           %xmm2, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Linva_tloop

.Linva_done:
    vzeroupper
.Linva_ret:
    ret
    .size kn_rgba_invert_alpha_avx2, .-kn_rgba_invert_alpha_avx2


/*
 * void kn_rgba_copy_alpha_only_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Copies only the alpha byte from src into dst while preserving dst's existing
 * R, G, B bytes using vpand/vpor with 0xFF000000 and 0x00FFFFFF masks.
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack allocation; safe aliasing dst == src; zero
 * over-read; 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_copy_alpha_only_avx2
    .type  kn_rgba_copy_alpha_only_avx2, @function
    .p2align 4
kn_rgba_copy_alpha_only_avx2:
    testq           %rdx, %rdx
    jz              .Lcao_ret

    movl            $0xff000000, %eax
    vmovd           %eax, %xmm2
    vpbroadcastd    %xmm2, %ymm2            /* Alpha mask (0xFF000000) */
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm3
    vpbroadcastd    %xmm3, %ymm3            /* RGB mask (0x00FFFFFF) */

    cmpq            $8, %rdx
    jb              .Lcao_tail4

    .p2align 4
.Lcao_loop8:
    vmovdqu         0(%rsi), %ymm0          /* src */
    vmovdqu         0(%rdi), %ymm1          /* dst */
    vpand           %ymm2, %ymm0, %ymm0     /* src A */
    vpand           %ymm3, %ymm1, %ymm1     /* dst RGB */
    vpor            %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lcao_loop8

.Lcao_tail4:
    cmpq            $4, %rdx
    jb              .Lcao_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm1
    vpand           %xmm2, %xmm0, %xmm0
    vpand           %xmm3, %xmm1, %xmm1
    vpor            %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lcao_tail1:
    testq           %rdx, %rdx
    jz              .Lcao_done

    .p2align 4
.Lcao_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm1
    vpand           %xmm2, %xmm0, %xmm0
    vpand           %xmm3, %xmm1, %xmm1
    vpor            %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lcao_tloop

.Lcao_done:
    vzeroupper
.Lcao_ret:
    ret
    .size kn_rgba_copy_alpha_only_avx2, .-kn_rgba_copy_alpha_only_avx2


/*
 * void kn_rgba_fill_rgb_keep_alpha_avx2(
 *     uint8_t *dst_rgba,   // %rdi
 *     uint8_t r,           // %esi
 *     uint8_t g,           // %edx
 *     uint8_t b,           // %ecx
 *     size_t pixel_count)  // %r8
 *
 * Sets every pixel's R, G, B bytes to constant (r, g, b) while preserving
 * dst's existing alpha byte via vpand(0xFF000000) + vpor(rgb_packed).
 * Processes 8 px (32 B) per YMM iteration, 4 px (16 B) XMM tail, and 1 px
 * (4 B) scalar tail. Zero stack allocation; safe in-place; zero over-read;
 * 0-LSB exact parity with scalar.
 */
    .globl kn_rgba_fill_rgb_keep_alpha_avx2
    .type  kn_rgba_fill_rgb_keep_alpha_avx2, @function
    .p2align 4
kn_rgba_fill_rgb_keep_alpha_avx2:
    testq           %r8, %r8
    jz              .Lfrka_ret

    movzbl          %sil, %eax              /* r */
    movzbl          %dl, %r9d               /* g */
    shll            $8, %r9d
    orl             %r9d, %eax
    movzbl          %cl, %r9d               /* b */
    shll            $16, %r9d
    orl             %r9d, %eax              /* rgb_packed = r | (g<<8) | (b<<16) */
    vmovd           %eax, %xmm3
    vpbroadcastd    %xmm3, %ymm3

    movl            $0xff000000, %eax
    vmovd           %eax, %xmm2
    vpbroadcastd    %xmm2, %ymm2            /* Alpha mask (0xFF000000) */

    cmpq            $8, %r8
    jb              .Lfrka_tail4

    .p2align 4
.Lfrka_loop8:
    vmovdqu         0(%rdi), %ymm0
    vpand           %ymm2, %ymm0, %ymm0     /* dst A */
    vpor            %ymm3, %ymm0, %ymm0     /* constant RGB | dst A */
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    subq            $8, %r8
    cmpq            $8, %r8
    jae             .Lfrka_loop8

.Lfrka_tail4:
    cmpq            $4, %r8
    jb              .Lfrka_tail1

    vmovdqu         0(%rdi), %xmm0
    vpand           %xmm2, %xmm0, %xmm0
    vpor            %xmm3, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    subq            $4, %r8

.Lfrka_tail1:
    testq           %r8, %r8
    jz              .Lfrka_done

    .p2align 4
.Lfrka_tloop:
    vmovd           0(%rdi), %xmm0
    vpand           %xmm2, %xmm0, %xmm0
    vpor            %xmm3, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    decq            %r8
    jnz             .Lfrka_tloop

.Lfrka_done:
    vzeroupper
.Lfrka_ret:
    ret
    .size kn_rgba_fill_rgb_keep_alpha_avx2, .-kn_rgba_fill_rgb_keep_alpha_avx2


/*
 * void kn_rgba_soft_mask_u8_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     const uint8_t *mask,     // %rdx
 *     size_t pixel_count)      // %rcx
 *
 * Multiplies every pixel's alpha channel by a separate 8-bit mask[i] array
 * using exact div255 rounding, preserving R, G, B untouched:
 *   x = src[4*i + 3] * mask[i] + 128
 *   dst[4*i + 3] = (x + (x >> 8)) >> 8
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B + 1 B mask) tail.
 * Zero stack allocation; safe in-place dst == src; zero over-read; 0-LSB
 * exact parity with scalar.
 */
    .globl kn_rgba_soft_mask_u8_avx2
    .type  kn_rgba_soft_mask_u8_avx2, @function
    .p2align 4
kn_rgba_soft_mask_u8_avx2:
    testq           %rcx, %rcx
    jz              .Lsmask_ret

    movl            $128, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4            /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm5
    vpbroadcastd    %xmm5, %ymm5            /* RGB keep mask */

    cmpq            $8, %rcx
    jb              .Lsmask_tail4

    .p2align 4
.Lsmask_loop8:
    vmovdqu         0(%rsi), %ymm0          /* 8 src pixels */
    vpmovzxbd       0(%rdx), %ymm2          /* 8 mask bytes -> 8 u32 lanes */
    vpsrld          $24, %ymm0, %ymm1       /* [a, 0] per dword */
    vpmullw         %ymm2, %ymm1, %ymm1     /* low u16: a * mask */
    vpaddw          %ymm4, %ymm1, %ymm1     /* low u16: a * mask + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1     /* low u16: x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1        /* low u16: masked alpha */
    vpslld          $24, %ymm1, %ymm1       /* move to byte 3; clear low 24b */
    vpand           %ymm5, %ymm0, %ymm0     /* keep src RGB */
    vpor            %ymm1, %ymm0, %ymm0
    vmovdqu         %ymm0, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    addq            $8, %rdx
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lsmask_loop8

.Lsmask_tail4:
    cmpq            $4, %rcx
    jb              .Lsmask_tail1

    vmovdqu         0(%rsi), %xmm0
    vpmovzxbd       0(%rdx), %xmm2          /* 4 mask bytes -> 4 u32 lanes */
    vpsrld          $24, %xmm0, %xmm1
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm4, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpslld          $24, %xmm1, %xmm1
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovdqu         %xmm0, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    addq            $4, %rdx
    subq            $4, %rcx

.Lsmask_tail1:
    testq           %rcx, %rcx
    jz              .Lsmask_done

    .p2align 4
.Lsmask_tloop:
    vmovd           0(%rsi), %xmm0
    movzbl          0(%rdx), %eax
    vmovd           %eax, %xmm2
    vpsrld          $24, %xmm0, %xmm1
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm4, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpslld          $24, %xmm1, %xmm1
    vpand           %xmm5, %xmm0, %xmm0
    vpor            %xmm1, %xmm0, %xmm0
    vmovd           %xmm0, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    incq            %rdx
    decq            %rcx
    jnz             .Lsmask_tloop

.Lsmask_done:
    vzeroupper
.Lsmask_ret:
    ret
    .size kn_rgba_soft_mask_u8_avx2, .-kn_rgba_soft_mask_u8_avx2


/*
 * void kn_rgba_premul_alpha_const_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t alpha,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Scales R, G, B bytes by constant alpha in [0, 255] using exact div255
 * rounding while leaving the A byte untouched:
 *   x = src[4*i + c] * alpha + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = src[4*i + 3]
 * Max intermediate value is 255*255 + 128 + 254 = 65407 <= 65535 (unsigned
 * u16 exact). Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail.
 * Zero stack allocation; safe in-place dst == src; zero over-read; 0-LSB
 * exact parity with scalar.
 */
    .globl kn_rgba_premul_alpha_const_avx2
    .type  kn_rgba_premul_alpha_const_avx2, @function
    .p2align 4
kn_rgba_premul_alpha_const_avx2:
    testq           %rcx, %rcx
    jz              .Lpacon_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4            /* alpha (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5            /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6            /* RGB mask */
    vpxor           %ymm7, %ymm7, %ymm7     /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lpacon_tail4

    .p2align 4
.Lpacon_loop8:
    vmovdqu         0(%rsi), %ymm0          /* src */

    vpunpcklbw      %ymm7, %ymm0, %ymm1
    vpmullw         %ymm4, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm2
    vpaddw          %ymm2, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpunpckhbw      %ymm7, %ymm0, %ymm2
    vpmullw         %ymm4, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2

    vpackuswb       %ymm2, %ymm1, %ymm1
    vpand           %ymm6, %ymm1, %ymm1     /* scaled RGB */
    vpandn          %ymm0, %ymm6, %ymm0     /* original src A */
    vpor            %ymm0, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lpacon_loop8

.Lpacon_tail4:
    cmpq            $4, %rcx
    jb              .Lpacon_tail1

    vmovdqu         0(%rsi), %xmm0

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpmullw         %xmm4, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm0, %xmm6, %xmm0
    vpor            %xmm0, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lpacon_tail1:
    testq           %rcx, %rcx
    jz              .Lpacon_done

    .p2align 4
.Lpacon_tloop:
    vmovd           0(%rsi), %xmm0
    vpmovzxbw       %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm0, %xmm6, %xmm0
    vpor            %xmm0, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lpacon_tloop

.Lpacon_done:
    vzeroupper
.Lpacon_ret:
    ret
    .size kn_rgba_premul_alpha_const_avx2, .-kn_rgba_premul_alpha_const_avx2


/*
 * void kn_rgba_blend_add_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Adds alpha-weighted source RGB onto destination RGB with unsigned 8-bit
 * saturation while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + 128
 *   dst[4*i + c] = min(255, dst[4*i + c] + ((x + (x >> 8)) >> 8))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_add_alpha_avx2
    .type  kn_rgba_blend_add_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_add_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbaa_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask (zero alpha) */
    vpxor           %ymm7, %ymm7, %ymm7         /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbaa_tail4

    .p2align 4
.Lbaa_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm7, %ymm0, %ymm1         /* src lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpmullw         %ymm3, %ymm1, %ymm1         /* src_lo * sa_lo */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm7, %ymm0, %ymm2         /* src hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpmullw         %ymm3, %ymm2, %ymm2         /* src_hi * sa_hi */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* scaled src u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* clear alpha -> +0 to dst.a */
    vpaddusb        %ymm1, %ymm8, %ymm8         /* sat add onto dst.rgb */
    vmovdqu         %ymm8, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbaa_loop8

.Lbaa_tail4:
    cmpq            $4, %rdx
    jb              .Lbaa_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpshufb         %xmm4, %xmm2, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpaddusb        %xmm1, %xmm8, %xmm8
    vmovdqu         %xmm8, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbaa_tail1:
    testq           %rdx, %rdx
    jz              .Lbaa_done

    .p2align 4
.Lbaa_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpaddusb        %xmm1, %xmm8, %xmm8
    vmovd           %xmm8, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbaa_tloop

.Lbaa_done:
    vzeroupper
.Lbaa_ret:
    ret
    .size kn_rgba_blend_add_alpha_avx2, .-kn_rgba_blend_add_alpha_avx2


/*
 * void kn_rgba_lerp_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Performs per-pixel straight-alpha linear blend on RGB using exact div255
 * rounding while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + dst[4*i + c] * (255 - sa) + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_lerp_alpha_avx2
    .type  kn_rgba_lerp_alpha_avx2, @function
    .p2align 4
kn_rgba_lerp_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lla_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lla_tail4

    .p2align 4
.Lla_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm14, %ymm0, %ymm1        /* src lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo u16 */
    vpmullw         %ymm3, %ymm1, %ymm1         /* src_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm14, %ymm0, %ymm2        /* src hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi u16 */
    vpmullw         %ymm3, %ymm2, %ymm2         /* src_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lla_loop8

.Lla_tail4:
    cmpq            $4, %rdx
    jb              .Lla_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpshufb         %xmm4, %xmm2, %xmm3
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lla_tail1:
    testq           %rdx, %rdx
    jz              .Lla_done

    .p2align 4
.Lla_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lla_tloop

.Lla_done:
    vzeroupper
.Lla_ret:
    ret
    .size kn_rgba_lerp_alpha_avx2, .-kn_rgba_lerp_alpha_avx2


/*
 * void kn_rgba_blend_add_const_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t alpha,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Adds constant-alpha-weighted source RGB onto destination RGB with unsigned
 * 8-bit saturation while leaving destination alpha untouched:
 *   x = src[4*i + c] * alpha + 128
 *   dst[4*i + c] = min(255, dst[4*i + c] + ((x + (x >> 8)) >> 8))
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_add_const_alpha_avx2
    .type  kn_rgba_blend_add_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_add_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lbaca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4                /* alpha (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask (zero alpha) */
    vpxor           %ymm7, %ymm7, %ymm7         /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lbaca_tail4

    .p2align 4
.Lbaca_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm7, %ymm0, %ymm1         /* src lo u16 */
    vpmullw         %ymm4, %ymm1, %ymm1         /* src_lo * alpha */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm7, %ymm0, %ymm2         /* src hi u16 */
    vpmullw         %ymm4, %ymm2, %ymm2         /* src_hi * alpha */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* scaled src u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* clear alpha -> +0 to dst.a */
    vpaddusb        %ymm1, %ymm8, %ymm8         /* sat add onto dst.rgb */
    vmovdqu         %ymm8, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lbaca_loop8

.Lbaca_tail4:
    cmpq            $4, %rcx
    jb              .Lbaca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpmullw         %xmm4, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpaddusb        %xmm1, %xmm8, %xmm8
    vmovdqu         %xmm8, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lbaca_tail1:
    testq           %rcx, %rcx
    jz              .Lbaca_done

    .p2align 4
.Lbaca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpaddusb        %xmm1, %xmm8, %xmm8
    vmovd           %xmm8, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lbaca_tloop

.Lbaca_done:
    vzeroupper
.Lbaca_ret:
    ret
    .size kn_rgba_blend_add_const_alpha_avx2, .-kn_rgba_blend_add_const_alpha_avx2


/*
 * void kn_rgba_lerp_rgb_keep_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t t,               // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Linearly interpolates source and destination RGB by constant t in [0, 255]
 * using exact div255 rounding while leaving destination alpha untouched:
 *   x = src[4*i + c] * t + dst[4*i + c] * (255 - t) + 128
 *   dst[4*i + c] = (x + (x >> 8)) >> 8  for c in {0, 1, 2}
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_lerp_rgb_keep_alpha_avx2
    .type  kn_rgba_lerp_rgb_keep_alpha_avx2, @function
    .p2align 4
kn_rgba_lerp_rgb_keep_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Llrka_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4                /* t (u16x16) */

    movl            $255, %r8d
    subl            %eax, %r8d
    vmovd           %r8d, %xmm11
    vpbroadcastw    %xmm11, %ymm11              /* 255 - t (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */
    vpxor           %ymm7, %ymm7, %ymm7         /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Llrka_tail4

    .p2align 4
.Llrka_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm7, %ymm0, %ymm1         /* src lo u16 */
    vpunpcklbw      %ymm7, %ymm8, %ymm9         /* dst lo u16 */
    vpmullw         %ymm4, %ymm1, %ymm1         /* src_lo * t */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * (255 - t) */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm7, %ymm0, %ymm2         /* src hi u16 */
    vpunpckhbw      %ymm7, %ymm8, %ymm10        /* dst hi u16 */
    vpmullw         %ymm4, %ymm2, %ymm2         /* src_hi * t */
    vpmullw         %ymm11, %ymm10, %ymm10      /* dst_hi * (255 - t) */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Llrka_loop8

.Llrka_tail4:
    cmpq            $4, %rcx
    jb              .Llrka_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpunpcklbw      %xmm7, %xmm8, %xmm9
    vpmullw         %xmm4, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpunpckhbw      %xmm7, %xmm8, %xmm10
    vpmullw         %xmm4, %xmm2, %xmm2
    vpmullw         %xmm11, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Llrka_tail1:
    testq           %rcx, %rcx
    jz              .Llrka_done

    .p2align 4
.Llrka_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpmullw         %xmm4, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Llrka_tloop

.Llrka_done:
    vzeroupper
.Llrka_ret:
    ret
    .size kn_rgba_lerp_rgb_keep_alpha_avx2, .-kn_rgba_lerp_rgb_keep_alpha_avx2


/*
 * void kn_rgba_blend_sub_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Subtracts alpha-weighted source RGB from destination RGB with unsigned
 * 8-bit saturation at 0 while leaving destination alpha untouched:
 *   sa = src[4*i + 3]
 *   x = src[4*i + c] * sa + 128
 *   t = (x + (x >> 8)) >> 8
 *   dst[4*i + c] = max(0, dst[4*i + c] - t)  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_sub_alpha_avx2
    .type  kn_rgba_blend_sub_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_sub_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbsa_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask (zero alpha) */
    vpxor           %ymm7, %ymm7, %ymm7         /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbsa_tail4

    .p2align 4
.Lbsa_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm7, %ymm0, %ymm1         /* src lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpmullw         %ymm3, %ymm1, %ymm1         /* src_lo * sa_lo */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm7, %ymm0, %ymm2         /* src hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpmullw         %ymm3, %ymm2, %ymm2         /* src_hi * sa_hi */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* scaled src u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* clear alpha -> -0 from dst.a */
    vpsubusb        %ymm1, %ymm8, %ymm8         /* sat sub from dst.rgb */
    vmovdqu         %ymm8, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbsa_loop8

.Lbsa_tail4:
    cmpq            $4, %rdx
    jb              .Lbsa_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpshufb         %xmm4, %xmm2, %xmm3
    vpmullw         %xmm3, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm8
    vmovdqu         %xmm8, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbsa_tail1:
    testq           %rdx, %rdx
    jz              .Lbsa_done

    .p2align 4
.Lbsa_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm3, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm8
    vmovd           %xmm8, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbsa_tloop

.Lbsa_done:
    vzeroupper
.Lbsa_ret:
    ret
    .size kn_rgba_blend_sub_alpha_avx2, .-kn_rgba_blend_sub_alpha_avx2


/*
 * void kn_rgba_blend_sub_const_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     uint8_t alpha,           // %dl
 *     size_t pixel_count)      // %rcx
 *
 * Subtracts constant-alpha-weighted source RGB from destination RGB with
 * unsigned 8-bit saturation at 0 while leaving destination alpha untouched:
 *   x = src[4*i + c] * alpha + 128
 *   t = (x + (x >> 8)) >> 8
 *   dst[4*i + c] = max(0, dst[4*i + c] - t)  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_sub_const_alpha_avx2
    .type  kn_rgba_blend_sub_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_sub_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lbsca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4                /* alpha (u16x16) */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask (zero alpha) */
    vpxor           %ymm7, %ymm7, %ymm7         /* zero for unpack */

    cmpq            $8, %rcx
    jb              .Lbsca_tail4

    .p2align 4
.Lbsca_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    vpunpcklbw      %ymm7, %ymm0, %ymm1         /* src lo u16 */
    vpmullw         %ymm4, %ymm1, %ymm1         /* src_lo * alpha */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1         /* x + (x >> 8) */
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    vpunpckhbw      %ymm7, %ymm0, %ymm2         /* src hi u16 */
    vpmullw         %ymm4, %ymm2, %ymm2         /* src_hi * alpha */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2         /* x + (x >> 8) */
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* scaled src u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* clear alpha -> -0 from dst.a */
    vpsubusb        %ymm1, %ymm8, %ymm8         /* sat sub from dst.rgb */
    vmovdqu         %ymm8, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lbsca_loop8

.Lbsca_tail4:
    cmpq            $4, %rcx
    jb              .Lbsca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm7, %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm7, %xmm0, %xmm2
    vpmullw         %xmm4, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm8
    vmovdqu         %xmm8, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lbsca_tail1:
    testq           %rcx, %rcx
    jz              .Lbsca_done

    .p2align 4
.Lbsca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmullw         %xmm4, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm8
    vmovd           %xmm8, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lbsca_tloop

.Lbsca_done:
    vzeroupper
.Lbsca_ret:
    ret
    .size kn_rgba_blend_sub_const_alpha_avx2, .-kn_rgba_blend_sub_const_alpha_avx2


/*
 * void kn_rgba_blend_multiply_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel multiply blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   m = div255(src[4*i + c] * dst[4*i + c])
 *   dst[4*i + c] = div255(m * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_multiply_alpha_avx2
    .type  kn_rgba_blend_multiply_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_multiply_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbma_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbma_tail4

    .p2align 4
.Lbma_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm1        /* src lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpmullw         %ymm9, %ymm1, %ymm1         /* src_lo * dst_lo */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* m lo */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* m_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm2        /* src hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpmullw         %ymm10, %ymm2, %ymm2        /* src_hi * dst_hi */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm12
    vpaddw          %ymm12, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* m hi */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* m_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbma_loop8

.Lbma_tail4:
    cmpq            $4, %rdx
    jb              .Lbma_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpshufb         %xmm4, %xmm2, %xmm3
    vpmullw         %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm12
    vpaddw          %xmm12, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbma_tail1:
    testq           %rdx, %rdx
    jz              .Lbma_done

    .p2align 4
.Lbma_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbma_tloop

.Lbma_done:
    vzeroupper
.Lbma_ret:
    ret
    .size kn_rgba_blend_multiply_alpha_avx2, .-kn_rgba_blend_multiply_alpha_avx2


/*
 * void kn_rgba_blend_screen_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel screen blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   s = 255 - div255((255 - src[4*i + c]) * (255 - dst[4*i + c]))
 *   dst[4*i + c] = div255(s * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_screen_alpha_avx2
    .type  kn_rgba_blend_screen_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_screen_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbsra_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbsra_tail4

    .p2align 4
.Lbsra_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm1        /* src lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpsubw          %ymm1, %ymm7, %ymm1         /* 255 - src_lo */
    vpsubw          %ymm9, %ymm7, %ymm11        /* 255 - dst_lo */
    vpmullw         %ymm11, %ymm1, %ymm1        /* (255 - src) * (255 - dst) */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255(...) */
    vpsubw          %ymm1, %ymm7, %ymm1         /* s lo */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* s_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm2        /* src hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpsubw          %ymm2, %ymm7, %ymm2         /* 255 - src_hi */
    vpsubw          %ymm10, %ymm7, %ymm12       /* 255 - dst_hi */
    vpmullw         %ymm12, %ymm2, %ymm2        /* (255 - src) * (255 - dst) */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm12
    vpaddw          %ymm12, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255(...) */
    vpsubw          %ymm2, %ymm7, %ymm2         /* s hi */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* s_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbsra_loop8

.Lbsra_tail4:
    cmpq            $4, %rdx
    jb              .Lbsra_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpsubw          %xmm1, %xmm7, %xmm1
    vpsubw          %xmm9, %xmm7, %xmm11
    vpmullw         %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm1, %xmm7, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpshufb         %xmm4, %xmm2, %xmm3
    vpsubw          %xmm2, %xmm7, %xmm2
    vpsubw          %xmm10, %xmm7, %xmm12
    vpmullw         %xmm12, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm12
    vpaddw          %xmm12, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2
    vpsubw          %xmm2, %xmm7, %xmm2
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbsra_tail1:
    testq           %rdx, %rdx
    jz              .Lbsra_done

    .p2align 4
.Lbsra_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpsubw          %xmm1, %xmm7, %xmm1
    vpsubw          %xmm9, %xmm7, %xmm11
    vpmullw         %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm1, %xmm7, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbsra_tloop

.Lbsra_done:
    vzeroupper
.Lbsra_ret:
    ret
    .size kn_rgba_blend_screen_alpha_avx2, .-kn_rgba_blend_screen_alpha_avx2


/*
 * void kn_rgba_blend_darken_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel darken blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   d = min(src[4*i + c], dst[4*i + c])
 *   dst[4*i + c] = div255(d * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_darken_alpha_avx2
    .type  kn_rgba_blend_darken_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_darken_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbda_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbda_tail4

    .p2align 4
.Lbda_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpminub         %ymm8, %ymm0, %ymm13        /* min(src, dst) */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm3        /* src lo u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm13, %ymm1       /* d lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* d_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm3        /* src hi u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm13, %ymm2       /* d hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* d_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbda_loop8

.Lbda_tail4:
    cmpq            $4, %rdx
    jb              .Lbda_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm13

    vpunpcklbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpcklbw      %xmm14, %xmm13, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpckhbw      %xmm14, %xmm13, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbda_tail1:
    testq           %rdx, %rdx
    jz              .Lbda_done

    .p2align 4
.Lbda_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm13
    vpmovzxbw       %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpmovzxbw       %xmm13, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbda_tloop

.Lbda_done:
    vzeroupper
.Lbda_ret:
    ret
    .size kn_rgba_blend_darken_alpha_avx2, .-kn_rgba_blend_darken_alpha_avx2


/*
 * void kn_rgba_blend_lighten_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel lighten blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   l = max(src[4*i + c], dst[4*i + c])
 *   dst[4*i + c] = div255(l * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_lighten_alpha_avx2
    .type  kn_rgba_blend_lighten_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_lighten_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbla_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbla_tail4

    .p2align 4
.Lbla_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpmaxub         %ymm8, %ymm0, %ymm13        /* max(src, dst) */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm3        /* src lo u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm13, %ymm1       /* l lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* l_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm3        /* src hi u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm13, %ymm2       /* l hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* l_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbla_loop8

.Lbla_tail4:
    cmpq            $4, %rdx
    jb              .Lbla_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm13

    vpunpcklbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpcklbw      %xmm14, %xmm13, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpckhbw      %xmm14, %xmm13, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbla_tail1:
    testq           %rdx, %rdx
    jz              .Lbla_done

    .p2align 4
.Lbla_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm13
    vpmovzxbw       %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpmovzxbw       %xmm13, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbla_tloop

.Lbla_done:
    vzeroupper
.Lbla_ret:
    ret
    .size kn_rgba_blend_lighten_alpha_avx2, .-kn_rgba_blend_lighten_alpha_avx2


/*
 * void kn_rgba_blend_difference_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel difference blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   d = |src[4*i + c] - dst[4*i + c]|
 *   dst[4*i + c] = div255(d * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Max intermediate u16 value is 255*255 + 128 + 254 = 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_difference_alpha_avx2
    .type  kn_rgba_blend_difference_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_difference_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbdfa_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbdfa_tail4

    .p2align 4
.Lbdfa_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpmaxub         %ymm8, %ymm0, %ymm13        /* max(src, dst) */
    vpminub         %ymm8, %ymm0, %ymm15        /* min(src, dst) */
    vpsubb          %ymm15, %ymm13, %ymm13      /* |src - dst| */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm3        /* src lo u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm13, %ymm1       /* d lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* d_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm3        /* src hi u16 */
    vpshufb         %ymm4, %ymm3, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm13, %ymm2       /* d hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* d_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbdfa_loop8

.Lbdfa_tail4:
    cmpq            $4, %rdx
    jb              .Lbdfa_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm13
    vpminub         %xmm8, %xmm0, %xmm15
    vpsubb          %xmm15, %xmm13, %xmm13

    vpunpcklbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpcklbw      %xmm14, %xmm13, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpunpckhbw      %xmm14, %xmm13, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbdfa_tail1:
    testq           %rdx, %rdx
    jz              .Lbdfa_done

    .p2align 4
.Lbdfa_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm13
    vpminub         %xmm8, %xmm0, %xmm15
    vpsubb          %xmm15, %xmm13, %xmm13
    vpmovzxbw       %xmm0, %xmm3
    vpshufb         %xmm4, %xmm3, %xmm3
    vpmovzxbw       %xmm13, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbdfa_tloop

.Lbdfa_done:
    vzeroupper
.Lbdfa_ret:
    ret
    .size kn_rgba_blend_difference_alpha_avx2, .-kn_rgba_blend_difference_alpha_avx2


/*
 * void kn_rgba_blend_exclusion_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel exclusion blend on RGB and linearly blends with src.a:
 *   sa = src[4*i + 3]
 *   e = src[4*i + c] + dst[4*i + c] - 2 * div255(src[4*i + c] * dst[4*i + c])
 *   dst[4*i + c] = div255(e * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Since 0 <= e <= 255 for all byte pairs, e stays exact in u16 without
 * intermediate pack/unpack, and max blend u16 value is 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_exclusion_alpha_avx2
    .type  kn_rgba_blend_exclusion_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_exclusion_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbea_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbea_tail4

    .p2align 4
.Lbea_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm1        /* src lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm9        /* dst lo u16 */
    vpshufb         %ymm4, %ymm1, %ymm3         /* sa lo u16 */
    vpmullw         %ymm9, %ymm1, %ymm2         /* src_lo * dst_lo */
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm11
    vpaddw          %ymm11, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* p_lo = div255(s*d) */
    vpaddw          %ymm9, %ymm1, %ymm1         /* s_lo + d_lo */
    vpaddw          %ymm2, %ymm2, %ymm2         /* 2 * p_lo */
    vpsubw          %ymm2, %ymm1, %ymm1         /* e_lo */
    vpsubw          %ymm3, %ymm7, %ymm11        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm1, %ymm1         /* e_lo * sa */
    vpmullw         %ymm11, %ymm9, %ymm9        /* dst_lo * inv */
    vpaddw          %ymm9, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm2        /* src hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm10       /* dst hi u16 */
    vpshufb         %ymm4, %ymm2, %ymm3         /* sa hi u16 */
    vpmullw         %ymm10, %ymm2, %ymm13       /* src_hi * dst_hi */
    vpaddw          %ymm5, %ymm13, %ymm13       /* + 128 */
    vpsrlw          $8, %ymm13, %ymm12
    vpaddw          %ymm12, %ymm13, %ymm13
    vpsrlw          $8, %ymm13, %ymm13          /* p_hi = div255(s*d) */
    vpaddw          %ymm10, %ymm2, %ymm2        /* s_hi + d_hi */
    vpaddw          %ymm13, %ymm13, %ymm13      /* 2 * p_hi */
    vpsubw          %ymm13, %ymm2, %ymm2        /* e_hi */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm2, %ymm2         /* e_hi * sa */
    vpmullw         %ymm12, %ymm10, %ymm10      /* dst_hi * inv */
    vpaddw          %ymm10, %ymm2, %ymm2
    vpaddw          %ymm5, %ymm2, %ymm2         /* + 128 */
    vpsrlw          $8, %ymm2, %ymm3
    vpaddw          %ymm3, %ymm2, %ymm2
    vpsrlw          $8, %ymm2, %ymm2            /* div255 hi */

    vpackuswb       %ymm2, %ymm1, %ymm1         /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbea_loop8

.Lbea_tail4:
    cmpq            $4, %rdx
    jb              .Lbea_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm1
    vpunpcklbw      %xmm14, %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm9, %xmm1, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm11
    vpaddw          %xmm11, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm2, %xmm2, %xmm2
    vpsubw          %xmm2, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm2
    vpunpckhbw      %xmm14, %xmm8, %xmm10
    vpshufb         %xmm4, %xmm2, %xmm3
    vpmullw         %xmm10, %xmm2, %xmm13
    vpaddw          %xmm5, %xmm13, %xmm13
    vpsrlw          $8, %xmm13, %xmm12
    vpaddw          %xmm12, %xmm13, %xmm13
    vpsrlw          $8, %xmm13, %xmm13
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm13, %xmm13, %xmm13
    vpsubw          %xmm13, %xmm2, %xmm2
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm2, %xmm2
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm2, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm3
    vpaddw          %xmm3, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2

    vpackuswb       %xmm2, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbea_tail1:
    testq           %rdx, %rdx
    jz              .Lbea_done

    .p2align 4
.Lbea_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm1
    vpmovzxbw       %xmm8, %xmm9
    vpshufb         %xmm4, %xmm1, %xmm3
    vpmullw         %xmm9, %xmm1, %xmm2
    vpaddw          %xmm5, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm11
    vpaddw          %xmm11, %xmm2, %xmm2
    vpsrlw          $8, %xmm2, %xmm2
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm2, %xmm2, %xmm2
    vpsubw          %xmm2, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm11, %xmm9, %xmm9
    vpaddw          %xmm9, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbea_tloop

.Lbea_done:
    vzeroupper
.Lbea_ret:
    ret
    .size kn_rgba_blend_exclusion_alpha_avx2, .-kn_rgba_blend_exclusion_alpha_avx2


/*
 * void kn_rgba_blend_overlay_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel overlay(src.rgb, dst.rgb) matching
 * kn_rgba_overlay_u8_scalar (branching on src < 128) and blends onto dst.rgb
 * using src.a with exact div255 rounding while leaving dst.a untouched:
 *   sa = src[4*i + 3]
 *   if src < 128: o = div255(2 * src * dst)
 *   else:         o = 255 - div255(2 * (255 - src) * (255 - dst))
 *   dst[4*i + c] = div255(o * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Branchless mask = (0 > (int8_t)src) ? 0xFF : 0x00, sm = src ^ mask (0..127),
 * dm = dst ^ mask (0..255), sm2 = sm + sm (0..254). Max overlay u16 value is
 * 2*127*255 + 128 + 253 = 65151 <= 65535; max blend u16 value is 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_overlay_alpha_avx2
    .type  kn_rgba_blend_overlay_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_overlay_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lboa_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for compare/unpack */

    cmpq            $8, %rdx
    jb              .Lboa_tail4

    .p2align 4
.Lboa_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpcmpgtb        %ymm0, %ymm14, %ymm9        /* mask = (src >= 128) ? 0xFF : 0x00 */
    vpxor           %ymm9, %ymm0, %ymm1         /* sm in 0..127 */
    vpxor           %ymm9, %ymm8, %ymm2         /* dm in 0..255 */
    vpaddb          %ymm1, %ymm1, %ymm1         /* sm2 in 0..254 */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm1, %ymm10       /* sm2 lo u16 */
    vpunpcklbw      %ymm14, %ymm2, %ymm11       /* dm lo u16 */
    vpmullw         %ymm11, %ymm10, %ymm10      /* sm2 * dm */
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* raw o lo u16 */
    vpunpcklbw      %ymm14, %ymm9, %ymm11       /* mask lo u16 (0x0000/0x00FF) */
    vpxor           %ymm11, %ymm10, %ymm10      /* o lo u16 */

    vpunpcklbw      %ymm14, %ymm0, %ymm11       /* src lo u16 */
    vpshufb         %ymm4, %ymm11, %ymm3        /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm11       /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm10, %ymm10       /* o_lo * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_lo * inv */
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm1, %ymm1        /* sm2 hi u16 */
    vpunpckhbw      %ymm14, %ymm2, %ymm2        /* dm hi u16 */
    vpmullw         %ymm2, %ymm1, %ymm1         /* sm2 * dm */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm2
    vpaddw          %ymm2, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* raw o hi u16 */
    vpunpckhbw      %ymm14, %ymm9, %ymm9        /* mask hi u16 (0x0000/0x00FF) */
    vpxor           %ymm9, %ymm1, %ymm1         /* o hi u16 */

    vpunpckhbw      %ymm14, %ymm0, %ymm0        /* src hi u16 */
    vpshufb         %ymm4, %ymm0, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm11       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm1, %ymm1         /* o_hi * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_hi * inv */
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 hi */

    vpackuswb       %ymm1, %ymm10, %ymm1        /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lboa_loop8

.Lboa_tail4:
    cmpq            $4, %rdx
    jb              .Lboa_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpcmpgtb        %xmm0, %xmm14, %xmm9
    vpxor           %xmm9, %xmm0, %xmm1
    vpxor           %xmm9, %xmm8, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm2, %xmm11
    vpmullw         %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm9, %xmm11
    vpxor           %xmm11, %xmm10, %xmm10

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lboa_tail1:
    testq           %rdx, %rdx
    jz              .Lboa_done

    .p2align 4
.Lboa_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpcmpgtb        %xmm0, %xmm14, %xmm9
    vpxor           %xmm9, %xmm0, %xmm1
    vpxor           %xmm9, %xmm8, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmovzxbw       %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1

    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lboa_tloop

.Lboa_done:
    vzeroupper
.Lboa_ret:
    ret
    .size kn_rgba_blend_overlay_alpha_avx2, .-kn_rgba_blend_overlay_alpha_avx2


/*
 * void kn_rgba_blend_hard_light_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel hard_light(src.rgb, dst.rgb) matching
 * kn_rgba_hard_light_u8_scalar (branching on dst < 128) and blends onto
 * dst.rgb using src.a with exact div255 rounding while leaving dst.a
 * untouched:
 *   sa = src[4*i + 3]
 *   if dst < 128: h = div255(2 * src * dst)
 *   else:         h = 255 - div255(2 * (255 - src) * (255 - dst))
 *   dst[4*i + c] = div255(h * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Branchless mask = (0 > (int8_t)dst) ? 0xFF : 0x00, dm = dst ^ mask (0..127),
 * sm = src ^ mask (0..255), dm2 = dm + dm (0..254). Max hard-light u16 value
 * is 2*127*255 + 128 + 253 = 65151 <= 65535; max blend u16 value is 65407 <= 65535.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_hard_light_alpha_avx2
    .type  kn_rgba_blend_hard_light_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_hard_light_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbha_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for compare/unpack */

    cmpq            $8, %rdx
    jb              .Lbha_tail4

    .p2align 4
.Lbha_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpcmpgtb        %ymm8, %ymm14, %ymm9        /* mask = (dst >= 128) ? 0xFF : 0x00 */
    vpxor           %ymm9, %ymm8, %ymm1         /* dm in 0..127 */
    vpxor           %ymm9, %ymm0, %ymm2         /* sm in 0..255 */
    vpaddb          %ymm1, %ymm1, %ymm1         /* dm2 in 0..254 */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm1, %ymm10       /* dm2 lo u16 */
    vpunpcklbw      %ymm14, %ymm2, %ymm11       /* sm lo u16 */
    vpmullw         %ymm11, %ymm10, %ymm10      /* dm2 * sm */
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* raw h lo u16 */
    vpunpcklbw      %ymm14, %ymm9, %ymm11       /* mask lo u16 (0x0000/0x00FF) */
    vpxor           %ymm11, %ymm10, %ymm10      /* h lo u16 */

    vpunpcklbw      %ymm14, %ymm0, %ymm11       /* src lo u16 */
    vpshufb         %ymm4, %ymm11, %ymm3        /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm11       /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm10, %ymm10       /* h_lo * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_lo * inv */
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm1, %ymm1        /* dm2 hi u16 */
    vpunpckhbw      %ymm14, %ymm2, %ymm2        /* sm hi u16 */
    vpmullw         %ymm2, %ymm1, %ymm1         /* dm2 * sm */
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm2
    vpaddw          %ymm2, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* raw h hi u16 */
    vpunpckhbw      %ymm14, %ymm9, %ymm9        /* mask hi u16 (0x0000/0x00FF) */
    vpxor           %ymm9, %ymm1, %ymm1         /* h hi u16 */

    vpunpckhbw      %ymm14, %ymm0, %ymm0        /* src hi u16 */
    vpshufb         %ymm4, %ymm0, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm11       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm1, %ymm1         /* h_hi * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_hi * inv */
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 hi */

    vpackuswb       %ymm1, %ymm10, %ymm1        /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbha_loop8

.Lbha_tail4:
    cmpq            $4, %rdx
    jb              .Lbha_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpcmpgtb        %xmm8, %xmm14, %xmm9
    vpxor           %xmm9, %xmm8, %xmm1
    vpxor           %xmm9, %xmm0, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm2, %xmm11
    vpmullw         %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm9, %xmm11
    vpxor           %xmm11, %xmm10, %xmm10

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbha_tail1:
    testq           %rdx, %rdx
    jz              .Lbha_done

    .p2align 4
.Lbha_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpcmpgtb        %xmm8, %xmm14, %xmm9
    vpxor           %xmm9, %xmm8, %xmm1
    vpxor           %xmm9, %xmm0, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm2
    vpaddw          %xmm2, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmovzxbw       %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1

    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbha_tloop

.Lbha_done:
    vzeroupper
.Lbha_ret:
    ret
    .size kn_rgba_blend_hard_light_alpha_avx2, .-kn_rgba_blend_hard_light_alpha_avx2


/*
 * void kn_rgba_blend_average_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel rounded average m = (src.rgb + dst.rgb + 1) >> 1
 * (matching kn_rgba_avg_u8_scalar) via vpavgb and blends onto dst.rgb using
 * src.a with exact div255 rounding while leaving dst.a untouched:
 *   sa = src[4*i + 3]
 *   m = (src[4*i + c] + dst[4*i + c] + 1) >> 1
 *   dst[4*i + c] = div255(m * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_average_alpha_avx2
    .type  kn_rgba_blend_average_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_average_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbava_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbava_tail4

    .p2align 4
.Lbava_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpavgb          %ymm8, %ymm0, %ymm1         /* m = (src + dst + 1) >> 1 */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm11       /* src lo u16 */
    vpshufb         %ymm4, %ymm11, %ymm3        /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm1, %ymm10       /* m lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm11       /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm10, %ymm10       /* m_lo * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_lo * inv */
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm0        /* src hi u16 */
    vpshufb         %ymm4, %ymm0, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm1, %ymm1        /* m hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm11       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm1, %ymm1         /* m_hi * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_hi * inv */
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 hi */

    vpackuswb       %ymm1, %ymm10, %ymm1        /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbava_loop8

.Lbava_tail4:
    cmpq            $4, %rdx
    jb              .Lbava_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpavgb          %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbava_tail1:
    testq           %rdx, %rdx
    jz              .Lbava_done

    .p2align 4
.Lbava_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpavgb          %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbava_tloop

.Lbava_done:
    vzeroupper
.Lbava_ret:
    ret
    .size kn_rgba_blend_average_alpha_avx2, .-kn_rgba_blend_average_alpha_avx2


/*
 * void kn_rgba_blend_negation_alpha_avx2(
 *     uint8_t *dst_rgba,       // %rdi
 *     const uint8_t *src_rgba, // %rsi
 *     size_t pixel_count)      // %rdx
 *
 * Computes per-pixel negation blend n = 255 - |255 - src.rgb - dst.rgb|
 * and blends onto dst.rgb using src.a with exact div255 rounding while
 * leaving dst.a untouched:
 *   sa = src[4*i + 3]
 *   n = 255 - |255 - src[4*i + c] - dst[4*i + c]|
 *   dst[4*i + c] = div255(n * sa + dst[4*i + c] * (255 - sa))  (c=0,1,2)
 *   dst[4*i + 3] = dst[4*i + 3]
 *   div255(x) = ((x + 128) + ((x + 128) >> 8)) >> 8
 * Exact byte identity: 255 - |255 - s - d| = (max(s^255, d) - min(s^255, d)) ^ 255.
 * Processes 8 px/iter (YMM), 4 px (XMM), and 1 px (4 B) tail. Zero stack
 * allocation; safe aliasing dst == src; zero over-read; 0-LSB exact parity.
 */
    .globl kn_rgba_blend_negation_alpha_avx2
    .type  kn_rgba_blend_negation_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_negation_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lbna_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4   /* broadcast u16 alpha per px */

    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 (u16x16) */

    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */

    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 (u16x16) */
    vpcmpeqd        %ymm13, %ymm13, %ymm13      /* all 0xFF bytes */
    vpxor           %ymm14, %ymm14, %ymm14      /* zero for unpack */

    cmpq            $8, %rdx
    jb              .Lbna_tail4

    .p2align 4
.Lbna_loop8:
    vmovdqu         0(%rsi), %ymm0              /* src */
    vmovdqu         0(%rdi), %ymm8              /* dst */
    vpxor           %ymm13, %ymm0, %ymm1        /* 255 - src */
    vpmaxub         %ymm8, %ymm1, %ymm2         /* max(255 - src, dst) */
    vpminub         %ymm8, %ymm1, %ymm1         /* min(255 - src, dst) */
    vpsubb          %ymm1, %ymm2, %ymm1         /* |255 - src - dst| */
    vpxor           %ymm13, %ymm1, %ymm1        /* n = 255 - |255 - src - dst| */

    /* Low half (pixels 0..3) */
    vpunpcklbw      %ymm14, %ymm0, %ymm11       /* src lo u16 */
    vpshufb         %ymm4, %ymm11, %ymm3        /* sa lo u16 */
    vpunpcklbw      %ymm14, %ymm1, %ymm10       /* n lo u16 */
    vpunpcklbw      %ymm14, %ymm8, %ymm11       /* dst lo u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa lo */
    vpmullw         %ymm3, %ymm10, %ymm10       /* n_lo * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_lo * inv */
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10       /* + 128 */
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10          /* div255 lo */

    /* High half (pixels 4..7) */
    vpunpckhbw      %ymm14, %ymm0, %ymm0        /* src hi u16 */
    vpshufb         %ymm4, %ymm0, %ymm3         /* sa hi u16 */
    vpunpckhbw      %ymm14, %ymm1, %ymm1        /* n hi u16 */
    vpunpckhbw      %ymm14, %ymm8, %ymm11       /* dst hi u16 */
    vpsubw          %ymm3, %ymm7, %ymm12        /* 255 - sa hi */
    vpmullw         %ymm3, %ymm1, %ymm1         /* n_hi * sa */
    vpmullw         %ymm12, %ymm11, %ymm11      /* dst_hi * inv */
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1         /* + 128 */
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1            /* div255 hi */

    vpackuswb       %ymm1, %ymm10, %ymm1        /* blended u8 */
    vpand           %ymm6, %ymm1, %ymm1         /* blended RGB */
    vpandn          %ymm8, %ymm6, %ymm8         /* original dst A */
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lbna_loop8

.Lbna_tail4:
    cmpq            $4, %rdx
    jb              .Lbna_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpxor           %xmm13, %xmm0, %xmm1
    vpmaxub         %xmm8, %xmm1, %xmm2
    vpminub         %xmm8, %xmm1, %xmm1
    vpsubb          %xmm1, %xmm2, %xmm1
    vpxor           %xmm13, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lbna_tail1:
    testq           %rdx, %rdx
    jz              .Lbna_done

    .p2align 4
.Lbna_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpxor           %xmm13, %xmm0, %xmm1
    vpmaxub         %xmm8, %xmm1, %xmm2
    vpminub         %xmm8, %xmm1, %xmm1
    vpsubb          %xmm1, %xmm2, %xmm1
    vpxor           %xmm13, %xmm1, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lbna_tloop

.Lbna_done:
    vzeroupper
.Lbna_ret:
    ret
    .size kn_rgba_blend_negation_alpha_avx2, .-kn_rgba_blend_negation_alpha_avx2

/*
 * void kn_rgba_blend_linear_burn_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   lb = max(0, src + dst - 255) = psubusb(dst, ~src)
 *   dst.rgb = div255(lb * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_burn_alpha_avx2
    .type  kn_rgba_blend_linear_burn_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_burn_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Llba_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpcmpeqd        %ymm13, %ymm13, %ymm13
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Llba_tail4

    .p2align 4
.Llba_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpxor           %ymm13, %ymm0, %ymm1        /* 255 - src */
    vpsubusb        %ymm1, %ymm8, %ymm1         /* lb = max(0, dst - (255 - src)) */

    vpunpcklbw      %ymm14, %ymm0, %ymm11
    vpshufb         %ymm4, %ymm11, %ymm3
    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm0
    vpshufb         %ymm4, %ymm0, %ymm3
    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Llba_loop8

.Llba_tail4:
    cmpq            $4, %rdx
    jb              .Llba_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpxor           %xmm13, %xmm0, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Llba_tail1:
    testq           %rdx, %rdx
    jz              .Llba_done

    .p2align 4
.Llba_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpxor           %xmm13, %xmm0, %xmm1
    vpsubusb        %xmm1, %xmm8, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Llba_tloop

.Llba_done:
    vzeroupper
.Llba_ret:
    ret
    .size kn_rgba_blend_linear_burn_alpha_avx2, .-kn_rgba_blend_linear_burn_alpha_avx2

/*
 * void kn_rgba_blend_linear_dodge_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   ld = min(255, src + dst) = paddusb(src, dst)
 *   dst.rgb = div255(ld * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_dodge_alpha_avx2
    .type  kn_rgba_blend_linear_dodge_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_dodge_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Llda_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Llda_tail4

    .p2align 4
.Llda_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpaddusb        %ymm8, %ymm0, %ymm1         /* ld = min(255, src + dst) */

    vpunpcklbw      %ymm14, %ymm0, %ymm11
    vpshufb         %ymm4, %ymm11, %ymm3
    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm0
    vpshufb         %ymm4, %ymm0, %ymm3
    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Llda_loop8

.Llda_tail4:
    cmpq            $4, %rdx
    jb              .Llda_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Llda_tail1:
    testq           %rdx, %rdx
    jz              .Llda_done

    .p2align 4
.Llda_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Llda_tloop

.Llda_done:
    vzeroupper
.Llda_ret:
    ret
    .size kn_rgba_blend_linear_dodge_alpha_avx2, .-kn_rgba_blend_linear_dodge_alpha_avx2

/*
 * void kn_rgba_blend_linear_light_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   ll = clamp(dst + 2*src - 255, 0, 255)
 *   dst.rgb = div255(ll * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_light_alpha_avx2
    .type  kn_rgba_blend_linear_light_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_light_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Llla_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Llla_tail4

    .p2align 4
.Llla_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    /* low 4 pixels */
    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm10
    vpaddw          %ymm11, %ymm10, %ymm10
    vpsubw          %ymm7, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    /* high 4 pixels */
    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm1
    vpaddw          %ymm11, %ymm1, %ymm1
    vpsubw          %ymm7, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Llla_loop8

.Llla_tail4:
    cmpq            $4, %rdx
    jb              .Llla_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm10
    vpaddw          %xmm11, %xmm10, %xmm10
    vpsubw          %xmm7, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Llla_tail1:
    testq           %rdx, %rdx
    jz              .Llla_done

    .p2align 4
.Llla_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Llla_tloop

.Llla_done:
    vzeroupper
.Llla_ret:
    ret
    .size kn_rgba_blend_linear_light_alpha_avx2, .-kn_rgba_blend_linear_light_alpha_avx2

/*
 * void kn_rgba_blend_pin_light_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   pl = (src < 128) ? min(dst, 2*src) : max(dst, 2*src - 255)
 *   dst.rgb = div255(pl * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_pin_light_alpha_avx2
    .type  kn_rgba_blend_pin_light_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_pin_light_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lpla_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Lpla_tail4

    .p2align 4
.Lpla_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    /* low 4 pixels */
    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm10        /* two_s */
    vpminsw         %ymm11, %ymm10, %ymm13      /* min(d, two_s) */
    vpsubw          %ymm7, %ymm10, %ymm10       /* two_s - 255 */
    vpmaxsw         %ymm11, %ymm10, %ymm10      /* max(d, two_s - 255) */
    vpcmpgtw        %ymm9, %ymm5, %ymm15        /* 128 > s */
    vpblendvb       %ymm15, %ymm13, %ymm10, %ymm10
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    /* high 4 pixels */
    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm1
    vpminsw         %ymm11, %ymm1, %ymm13
    vpsubw          %ymm7, %ymm1, %ymm1
    vpmaxsw         %ymm11, %ymm1, %ymm1
    vpcmpgtw        %ymm9, %ymm5, %ymm15
    vpblendvb       %ymm15, %ymm13, %ymm1, %ymm1
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lpla_loop8

.Lpla_tail4:
    cmpq            $4, %rdx
    jb              .Lpla_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm10
    vpminsw         %xmm11, %xmm10, %xmm13
    vpsubw          %xmm7, %xmm10, %xmm10
    vpmaxsw         %xmm11, %xmm10, %xmm10
    vpcmpgtw        %xmm9, %xmm5, %xmm15
    vpblendvb       %xmm15, %xmm13, %xmm10, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpminsw         %xmm11, %xmm1, %xmm13
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm11, %xmm1, %xmm1
    vpcmpgtw        %xmm9, %xmm5, %xmm15
    vpblendvb       %xmm15, %xmm13, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lpla_tail1:
    testq           %rdx, %rdx
    jz              .Lpla_done

    .p2align 4
.Lpla_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpminsw         %xmm11, %xmm1, %xmm13
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm11, %xmm1, %xmm1
    vpcmpgtw        %xmm9, %xmm5, %xmm15
    vpblendvb       %xmm15, %xmm13, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lpla_tloop

.Lpla_done:
    vzeroupper
.Lpla_ret:
    ret
    .size kn_rgba_blend_pin_light_alpha_avx2, .-kn_rgba_blend_pin_light_alpha_avx2

/*
 * void kn_rgba_blend_hard_mix_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   hm = (src + dst >= 255) ? 255 : 0
 *   dst.rgb = div255(hm * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_hard_mix_alpha_avx2
    .type  kn_rgba_blend_hard_mix_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_hard_mix_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lhma_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14
    vpcmpeqd        %ymm13, %ymm13, %ymm13

    cmpq            $8, %rdx
    jb              .Lhma_tail4

    .p2align 4
.Lhma_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpaddusb        %ymm8, %ymm0, %ymm1
    vpcmpeqb        %ymm13, %ymm1, %ymm1        /* 0xff if src+dst>=255 else 0 */

    vpunpcklbw      %ymm14, %ymm0, %ymm11
    vpshufb         %ymm4, %ymm11, %ymm3
    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm0
    vpshufb         %ymm4, %ymm0, %ymm3
    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lhma_loop8

.Lhma_tail4:
    cmpq            $4, %rdx
    jb              .Lhma_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1
    vpcmpeqb        %xmm13, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lhma_tail1:
    testq           %rdx, %rdx
    jz              .Lhma_done

    .p2align 4
.Lhma_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1
    vpcmpeqb        %xmm13, %xmm1, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lhma_tloop

.Lhma_done:
    vzeroupper
.Lhma_ret:
    ret
    .size kn_rgba_blend_hard_mix_alpha_avx2, .-kn_rgba_blend_hard_mix_alpha_avx2

/*
 * void kn_rgba_blend_phoenix_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   ph = 255 - abs(src - dst) = ~((max(s,d) - min(s,d)))
 *   dst.rgb = div255(ph * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_phoenix_alpha_avx2
    .type  kn_rgba_blend_phoenix_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_phoenix_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lpha_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14
    vpcmpeqd        %ymm13, %ymm13, %ymm13

    cmpq            $8, %rdx
    jb              .Lpha_tail4

    .p2align 4
.Lpha_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpmaxub         %ymm8, %ymm0, %ymm1
    vpminub         %ymm8, %ymm0, %ymm9
    vpsubb          %ymm9, %ymm1, %ymm1
    vpxor           %ymm13, %ymm1, %ymm1        /* 255 - |s - d| */

    vpunpcklbw      %ymm14, %ymm0, %ymm11
    vpshufb         %ymm4, %ymm11, %ymm3
    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm0
    vpshufb         %ymm4, %ymm0, %ymm3
    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lpha_loop8

.Lpha_tail4:
    cmpq            $4, %rdx
    jb              .Lpha_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm13, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm0, %xmm11
    vpshufb         %xmm4, %xmm11, %xmm3
    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lpha_tail1:
    testq           %rdx, %rdx
    jz              .Lpha_done

    .p2align 4
.Lpha_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm13, %xmm1, %xmm1
    vpmovzxbw       %xmm0, %xmm0
    vpshufb         %xmm4, %xmm0, %xmm3
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lpha_tloop

.Lpha_done:
    vzeroupper
.Lpha_ret:
    ret
    .size kn_rgba_blend_phoenix_alpha_avx2, .-kn_rgba_blend_phoenix_alpha_avx2

/*
 * void kn_rgba_blend_grain_extract_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   ge = clamp(dst - src + 128, 0, 255)
 *   dst.rgb = div255(ge * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_grain_extract_alpha_avx2
    .type  kn_rgba_blend_grain_extract_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_grain_extract_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lgea_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Lgea_tail4

    .p2align 4
.Lgea_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm11, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm11, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lgea_loop8

.Lgea_tail4:
    cmpq            $4, %rdx
    jb              .Lgea_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lgea_tail1:
    testq           %rdx, %rdx
    jz              .Lgea_done

    .p2align 4
.Lgea_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lgea_tloop

.Lgea_done:
    vzeroupper
.Lgea_ret:
    ret
    .size kn_rgba_blend_grain_extract_alpha_avx2, .-kn_rgba_blend_grain_extract_alpha_avx2

/*
 * void kn_rgba_blend_grain_merge_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, size_t pixel_count)
 *   gm = clamp(dst + src - 128, 0, 255)
 *   dst.rgb = div255(gm * sa + dst * (255 - sa)), dst.a untouched
 */
    .globl kn_rgba_blend_grain_merge_alpha_avx2
    .type  kn_rgba_blend_grain_merge_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_grain_merge_alpha_avx2:
    testq           %rdx, %rdx
    jz              .Lgma_ret

    vmovdqa         .Lover_ashuf(%rip), %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rdx
    jb              .Lgma_tail4

    .p2align 4
.Lgma_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm11, %ymm10
    vpsubw          %ymm5, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm3
    vpaddw          %ymm3, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpshufb         %ymm4, %ymm9, %ymm3
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm11, %ymm1
    vpsubw          %ymm5, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpsubw          %ymm3, %ymm7, %ymm12
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm12, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm3
    vpaddw          %ymm3, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rdx
    cmpq            $8, %rdx
    jae             .Lgma_loop8

.Lgma_tail4:
    cmpq            $4, %rdx
    jb              .Lgma_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm10
    vpsubw          %xmm5, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm3
    vpaddw          %xmm3, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm1
    vpsubw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rdx

.Lgma_tail1:
    testq           %rdx, %rdx
    jz              .Lgma_done

    .p2align 4
.Lgma_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpshufb         %xmm4, %xmm9, %xmm3
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm1
    vpsubw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpsubw          %xmm3, %xmm7, %xmm12
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm12, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm3
    vpaddw          %xmm3, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rdx
    jnz             .Lgma_tloop

.Lgma_done:
    vzeroupper
.Lgma_ret:
    ret
    .size kn_rgba_blend_grain_merge_alpha_avx2, .-kn_rgba_blend_grain_merge_alpha_avx2

/*
 * void kn_rgba_blend_multiply_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   m = div255(src * dst)
 *   dst.rgb = div255(m * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_multiply_const_alpha_avx2
    .type  kn_rgba_blend_multiply_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_multiply_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lmca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3                /* alpha */
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4                /* 255 - alpha */
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 */
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lmca_tail4

    .p2align 4
.Lmca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm11, %ymm9, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm11, %ymm9, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lmca_loop8

.Lmca_tail4:
    cmpq            $4, %rcx
    jb              .Lmca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lmca_tail1:
    testq           %rcx, %rcx
    jz              .Lmca_done

    .p2align 4
.Lmca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lmca_tloop

.Lmca_done:
    vzeroupper
.Lmca_ret:
    ret
    .size kn_rgba_blend_multiply_const_alpha_avx2, .-kn_rgba_blend_multiply_const_alpha_avx2

/*
 * void kn_rgba_blend_screen_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   sc = 255 - div255((255 - src) * (255 - dst))
 *   dst.rgb = div255(sc * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_screen_const_alpha_avx2
    .type  kn_rgba_blend_screen_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_screen_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lsca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3                /* alpha */
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4                /* 255 - alpha */
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5                /* 128 */
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6                /* RGB mask */
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7                /* 255 */
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lsca_tail4

    .p2align 4
.Lsca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm7, %ymm10
    vpsubw          %ymm11, %ymm7, %ymm12
    vpmullw         %ymm12, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10
    vpsubw          %ymm10, %ymm7, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm7, %ymm1
    vpsubw          %ymm11, %ymm7, %ymm12
    vpmullw         %ymm12, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1
    vpsubw          %ymm1, %ymm7, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lsca_loop8

.Lsca_tail4:
    cmpq            $4, %rcx
    jb              .Lsca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm7, %xmm10
    vpsubw          %xmm11, %xmm7, %xmm12
    vpmullw         %xmm12, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpsubw          %xmm10, %xmm7, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm7, %xmm1
    vpsubw          %xmm11, %xmm7, %xmm12
    vpmullw         %xmm12, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm1, %xmm7, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lsca_tail1:
    testq           %rcx, %rcx
    jz              .Lsca_done

    .p2align 4
.Lsca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm9, %xmm7, %xmm1
    vpsubw          %xmm11, %xmm7, %xmm12
    vpmullw         %xmm12, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpsubw          %xmm1, %xmm7, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lsca_tloop

.Lsca_done:
    vzeroupper
.Lsca_ret:
    ret
    .size kn_rgba_blend_screen_const_alpha_avx2, .-kn_rgba_blend_screen_const_alpha_avx2

/*
 * void kn_rgba_blend_difference_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   df = max(src, dst) - min(src, dst)
 *   dst.rgb = div255(df * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_difference_const_alpha_avx2
    .type  kn_rgba_blend_difference_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_difference_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Ldca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Ldca_tail4

    .p2align 4
.Ldca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpmaxub         %ymm8, %ymm0, %ymm1
    vpminub         %ymm8, %ymm0, %ymm9
    vpsubb          %ymm9, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Ldca_loop8

.Ldca_tail4:
    cmpq            $4, %rcx
    jb              .Ldca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Ldca_tail1:
    testq           %rcx, %rcx
    jz              .Ldca_done

    .p2align 4
.Ldca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Ldca_tloop

.Ldca_done:
    vzeroupper
.Ldca_ret:
    ret
    .size kn_rgba_blend_difference_const_alpha_avx2, .-kn_rgba_blend_difference_const_alpha_avx2

/*
 * void kn_rgba_blend_exclusion_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ex = src + dst - 2 * div255(src * dst)
 *   dst.rgb = div255(ex * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_exclusion_const_alpha_avx2
    .type  kn_rgba_blend_exclusion_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_exclusion_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Leca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Leca_tail4

    .p2align 4
.Leca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm11, %ymm9, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10
    vpaddw          %ymm10, %ymm10, %ymm10
    vpaddw          %ymm11, %ymm9, %ymm9
    vpsubw          %ymm10, %ymm9, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm11, %ymm9, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1
    vpaddw          %ymm1, %ymm1, %ymm1
    vpaddw          %ymm11, %ymm9, %ymm9
    vpsubw          %ymm1, %ymm9, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Leca_loop8

.Leca_tail4:
    cmpq            $4, %rcx
    jb              .Leca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpaddw          %xmm10, %xmm10, %xmm10
    vpaddw          %xmm11, %xmm9, %xmm9
    vpsubw          %xmm10, %xmm9, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm1, %xmm1
    vpaddw          %xmm11, %xmm9, %xmm9
    vpsubw          %xmm1, %xmm9, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Leca_tail1:
    testq           %rcx, %rcx
    jz              .Leca_done

    .p2align 4
.Leca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm11, %xmm9, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpaddw          %xmm1, %xmm1, %xmm1
    vpaddw          %xmm11, %xmm9, %xmm9
    vpsubw          %xmm1, %xmm9, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Leca_tloop

.Leca_done:
    vzeroupper
.Leca_ret:
    ret
    .size kn_rgba_blend_exclusion_const_alpha_avx2, .-kn_rgba_blend_exclusion_const_alpha_avx2

/*
 * void kn_rgba_blend_darken_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   dk = min(src, dst)
 *   dst.rgb = div255(dk * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_darken_const_alpha_avx2
    .type  kn_rgba_blend_darken_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_darken_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Ldkca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Ldkca_tail4

    .p2align 4
.Ldkca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpminub         %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Ldkca_loop8

.Ldkca_tail4:
    cmpq            $4, %rcx
    jb              .Ldkca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Ldkca_tail1:
    testq           %rcx, %rcx
    jz              .Ldkca_done

    .p2align 4
.Ldkca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Ldkca_tloop

.Ldkca_done:
    vzeroupper
.Ldkca_ret:
    ret
    .size kn_rgba_blend_darken_const_alpha_avx2, .-kn_rgba_blend_darken_const_alpha_avx2

/*
 * void kn_rgba_blend_lighten_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   lt = max(src, dst)
 *   dst.rgb = div255(lt * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_lighten_const_alpha_avx2
    .type  kn_rgba_blend_lighten_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_lighten_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lltca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lltca_tail4

    .p2align 4
.Lltca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpmaxub         %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lltca_loop8

.Lltca_tail4:
    cmpq            $4, %rcx
    jb              .Lltca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lltca_tail1:
    testq           %rcx, %rcx
    jz              .Lltca_done

    .p2align 4
.Lltca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lltca_tloop

.Lltca_done:
    vzeroupper
.Lltca_ret:
    ret
    .size kn_rgba_blend_lighten_const_alpha_avx2, .-kn_rgba_blend_lighten_const_alpha_avx2

/*
 * void kn_rgba_blend_overlay_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   mask = (0 > (int8_t)src) ? 0xFF : 0x00, o = div255((2*(src^mask))*(dst^mask)) ^ mask
 *   dst.rgb = div255(o * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_overlay_const_alpha_avx2
    .type  kn_rgba_blend_overlay_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_overlay_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Loca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Loca_tail4

    .p2align 4
.Loca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpcmpgtb        %ymm0, %ymm14, %ymm9
    vpxor           %ymm9, %ymm0, %ymm1
    vpxor           %ymm9, %ymm8, %ymm2
    vpaddb          %ymm1, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm2, %ymm11
    vpmullw         %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10
    vpunpcklbw      %ymm14, %ymm9, %ymm11
    vpxor           %ymm11, %ymm10, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm2, %ymm2
    vpmullw         %ymm2, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm9, %ymm9
    vpxor           %ymm9, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Loca_loop8

.Loca_tail4:
    cmpq            $4, %rcx
    jb              .Loca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpcmpgtb        %xmm0, %xmm14, %xmm9
    vpxor           %xmm9, %xmm0, %xmm1
    vpxor           %xmm9, %xmm8, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm2, %xmm11
    vpmullw         %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm9, %xmm11
    vpxor           %xmm11, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Loca_tail1:
    testq           %rcx, %rcx
    jz              .Loca_done

    .p2align 4
.Loca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpcmpgtb        %xmm0, %xmm14, %xmm9
    vpxor           %xmm9, %xmm0, %xmm1
    vpxor           %xmm9, %xmm8, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmovzxbw       %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Loca_tloop

.Loca_done:
    vzeroupper
.Loca_ret:
    ret
    .size kn_rgba_blend_overlay_const_alpha_avx2, .-kn_rgba_blend_overlay_const_alpha_avx2

/*
 * void kn_rgba_blend_hard_light_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   mask = (0 > (int8_t)dst) ? 0xFF : 0x00, h = div255((2*(dst^mask))*(src^mask)) ^ mask
 *   dst.rgb = div255(h * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_hard_light_const_alpha_avx2
    .type  kn_rgba_blend_hard_light_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_hard_light_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lhlca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lhlca_tail4

    .p2align 4
.Lhlca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpcmpgtb        %ymm8, %ymm14, %ymm9
    vpxor           %ymm9, %ymm8, %ymm1
    vpxor           %ymm9, %ymm0, %ymm2
    vpaddb          %ymm1, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm2, %ymm11
    vpmullw         %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10
    vpunpcklbw      %ymm14, %ymm9, %ymm11
    vpxor           %ymm11, %ymm10, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm2, %ymm2
    vpmullw         %ymm2, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm9, %ymm9
    vpxor           %ymm9, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lhlca_loop8

.Lhlca_tail4:
    cmpq            $4, %rcx
    jb              .Lhlca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpcmpgtb        %xmm8, %xmm14, %xmm9
    vpxor           %xmm9, %xmm8, %xmm1
    vpxor           %xmm9, %xmm0, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm2, %xmm11
    vpmullw         %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm9, %xmm11
    vpxor           %xmm11, %xmm10, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lhlca_tail1:
    testq           %rcx, %rcx
    jz              .Lhlca_done

    .p2align 4
.Lhlca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpcmpgtb        %xmm8, %xmm14, %xmm9
    vpxor           %xmm9, %xmm8, %xmm1
    vpxor           %xmm9, %xmm0, %xmm2
    vpaddb          %xmm1, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm2, %xmm2
    vpmullw         %xmm2, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpmovzxbw       %xmm9, %xmm9
    vpxor           %xmm9, %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lhlca_tloop

.Lhlca_done:
    vzeroupper
.Lhlca_ret:
    ret
    .size kn_rgba_blend_hard_light_const_alpha_avx2, .-kn_rgba_blend_hard_light_const_alpha_avx2

/*
 * void kn_rgba_blend_average_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   av = (src + dst + 1) >> 1
 *   dst.rgb = div255(av * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_average_const_alpha_avx2
    .type  kn_rgba_blend_average_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_average_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lavca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lavca_tail4

    .p2align 4
.Lavca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpavgb          %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lavca_loop8

.Lavca_tail4:
    cmpq            $4, %rcx
    jb              .Lavca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpavgb          %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lavca_tail1:
    testq           %rcx, %rcx
    jz              .Lavca_done

    .p2align 4
.Lavca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpavgb          %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lavca_tloop

.Lavca_done:
    vzeroupper
.Lavca_ret:
    ret
    .size kn_rgba_blend_average_const_alpha_avx2, .-kn_rgba_blend_average_const_alpha_avx2

/*
 * void kn_rgba_blend_negation_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ng = 255 - abs(255 - src - dst) = ~abs((~src) - dst)
 *   dst.rgb = div255(ng * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_negation_const_alpha_avx2
    .type  kn_rgba_blend_negation_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_negation_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lngca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpcmpeqb        %ymm15, %ymm15, %ymm15
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lngca_tail4

    .p2align 4
.Lngca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpxor           %ymm15, %ymm0, %ymm0
    vpmaxub         %ymm8, %ymm0, %ymm1
    vpminub         %ymm8, %ymm0, %ymm9
    vpsubb          %ymm9, %ymm1, %ymm1
    vpxor           %ymm15, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lngca_loop8

.Lngca_tail4:
    cmpq            $4, %rcx
    jb              .Lngca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm15, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lngca_tail1:
    testq           %rcx, %rcx
    jz              .Lngca_done

    .p2align 4
.Lngca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm15, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lngca_tloop

.Lngca_done:
    vzeroupper
.Lngca_ret:
    ret
    .size kn_rgba_blend_negation_const_alpha_avx2, .-kn_rgba_blend_negation_const_alpha_avx2

/*
 * void kn_rgba_blend_linear_burn_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   lb = max(0, src + dst - 255) = vpsubusb(~src, dst)
 *   dst.rgb = div255(lb * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_burn_const_alpha_avx2
    .type  kn_rgba_blend_linear_burn_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_burn_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Llbca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpcmpeqb        %ymm15, %ymm15, %ymm15
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Llbca_tail4

    .p2align 4
.Llbca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpxor           %ymm15, %ymm0, %ymm0
    vpsubusb        %ymm0, %ymm8, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Llbca_loop8

.Llbca_tail4:
    cmpq            $4, %rcx
    jb              .Llbca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpsubusb        %xmm0, %xmm8, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Llbca_tail1:
    testq           %rcx, %rcx
    jz              .Llbca_done

    .p2align 4
.Llbca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpsubusb        %xmm0, %xmm8, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Llbca_tloop

.Llbca_done:
    vzeroupper
.Llbca_ret:
    ret
    .size kn_rgba_blend_linear_burn_const_alpha_avx2, .-kn_rgba_blend_linear_burn_const_alpha_avx2

/*
 * void kn_rgba_blend_linear_dodge_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ld = min(255, src + dst) = vpaddusb(src, dst)
 *   dst.rgb = div255(ld * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_dodge_const_alpha_avx2
    .type  kn_rgba_blend_linear_dodge_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_dodge_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lldca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lldca_tail4

    .p2align 4
.Lldca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpaddusb        %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lldca_loop8

.Lldca_tail4:
    cmpq            $4, %rcx
    jb              .Lldca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lldca_tail1:
    testq           %rcx, %rcx
    jz              .Lldca_done

    .p2align 4
.Lldca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpaddusb        %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lldca_tloop

.Lldca_done:
    vzeroupper
.Lldca_ret:
    ret
    .size kn_rgba_blend_linear_dodge_const_alpha_avx2, .-kn_rgba_blend_linear_dodge_const_alpha_avx2

/*
 * void kn_rgba_blend_grain_extract_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ge = clamp(dst - src + 128, 0, 255)
 *   dst.rgb = div255(ge * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_grain_extract_const_alpha_avx2
    .type  kn_rgba_blend_grain_extract_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_grain_extract_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lgeca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lgeca_tail4

    .p2align 4
.Lgeca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm11, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpsubw          %ymm9, %ymm11, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lgeca_loop8

.Lgeca_tail4:
    cmpq            $4, %rcx
    jb              .Lgeca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lgeca_tail1:
    testq           %rcx, %rcx
    jz              .Lgeca_done

    .p2align 4
.Lgeca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpsubw          %xmm9, %xmm11, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lgeca_tloop

.Lgeca_done:
    vzeroupper
.Lgeca_ret:
    ret
    .size kn_rgba_blend_grain_extract_const_alpha_avx2, .-kn_rgba_blend_grain_extract_const_alpha_avx2

/*
 * void kn_rgba_blend_grain_merge_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   gm = clamp(dst + src - 128, 0, 255)
 *   dst.rgb = div255(gm * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_grain_merge_const_alpha_avx2
    .type  kn_rgba_blend_grain_merge_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_grain_merge_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lgmca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lgmca_tail4

    .p2align 4
.Lgmca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm11, %ymm10
    vpsubw          %ymm5, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm11, %ymm1
    vpsubw          %ymm5, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lgmca_loop8

.Lgmca_tail4:
    cmpq            $4, %rcx
    jb              .Lgmca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm10
    vpsubw          %xmm5, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm1
    vpsubw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lgmca_tail1:
    testq           %rcx, %rcx
    jz              .Lgmca_done

    .p2align 4
.Lgmca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm11, %xmm1
    vpsubw          %xmm5, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lgmca_tloop

.Lgmca_done:
    vzeroupper
.Lgmca_ret:
    ret
    .size kn_rgba_blend_grain_merge_const_alpha_avx2, .-kn_rgba_blend_grain_merge_const_alpha_avx2

/*
 * void kn_rgba_blend_hard_mix_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   hm = (src + dst >= 255) ? 255 : 0 = (min(~src, dst) == ~src)
 *   dst.rgb = div255(hm * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_hard_mix_const_alpha_avx2
    .type  kn_rgba_blend_hard_mix_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_hard_mix_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lhmca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpcmpeqb        %ymm15, %ymm15, %ymm15
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lhmca_tail4

    .p2align 4
.Lhmca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpxor           %ymm15, %ymm0, %ymm0
    vpminub         %ymm8, %ymm0, %ymm1
    vpcmpeqb        %ymm0, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lhmca_loop8

.Lhmca_tail4:
    cmpq            $4, %rcx
    jb              .Lhmca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpminub         %xmm8, %xmm0, %xmm1
    vpcmpeqb        %xmm0, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lhmca_tail1:
    testq           %rcx, %rcx
    jz              .Lhmca_done

    .p2align 4
.Lhmca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpxor           %xmm15, %xmm0, %xmm0
    vpminub         %xmm8, %xmm0, %xmm1
    vpcmpeqb        %xmm0, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lhmca_tloop

.Lhmca_done:
    vzeroupper
.Lhmca_ret:
    ret
    .size kn_rgba_blend_hard_mix_const_alpha_avx2, .-kn_rgba_blend_hard_mix_const_alpha_avx2

/*
 * void kn_rgba_blend_phoenix_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ph = 255 - abs(src - dst) = ~(max(src, dst) - min(src, dst))
 *   dst.rgb = div255(ph * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_phoenix_const_alpha_avx2
    .type  kn_rgba_blend_phoenix_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_phoenix_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lphca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpcmpeqb        %ymm15, %ymm15, %ymm15
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lphca_tail4

    .p2align 4
.Lphca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpmaxub         %ymm8, %ymm0, %ymm1
    vpminub         %ymm8, %ymm0, %ymm9
    vpsubb          %ymm9, %ymm1, %ymm1
    vpxor           %ymm15, %ymm1, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lphca_loop8

.Lphca_tail4:
    cmpq            $4, %rcx
    jb              .Lphca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm15, %xmm1, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lphca_tail1:
    testq           %rcx, %rcx
    jz              .Lphca_done

    .p2align 4
.Lphca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpminub         %xmm8, %xmm0, %xmm9
    vpsubb          %xmm9, %xmm1, %xmm1
    vpxor           %xmm15, %xmm1, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lphca_tloop

.Lphca_done:
    vzeroupper
.Lphca_ret:
    ret
    .size kn_rgba_blend_phoenix_const_alpha_avx2, .-kn_rgba_blend_phoenix_const_alpha_avx2

/*
 * void kn_rgba_blend_linear_light_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   ll = clamp(dst + 2 * src - 255, 0, 255)
 *   dst.rgb = div255(ll * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_linear_light_const_alpha_avx2
    .type  kn_rgba_blend_linear_light_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_linear_light_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lllca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lllca_tail4

    .p2align 4
.Lllca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm10
    vpaddw          %ymm11, %ymm10, %ymm10
    vpsubw          %ymm7, %ymm10, %ymm10
    vpmaxsw         %ymm14, %ymm10, %ymm10
    vpminsw         %ymm7, %ymm10, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm1
    vpaddw          %ymm11, %ymm1, %ymm1
    vpsubw          %ymm7, %ymm1, %ymm1
    vpmaxsw         %ymm14, %ymm1, %ymm1
    vpminsw         %ymm7, %ymm1, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lllca_loop8

.Lllca_tail4:
    cmpq            $4, %rcx
    jb              .Lllca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm10
    vpaddw          %xmm11, %xmm10, %xmm10
    vpsubw          %xmm7, %xmm10, %xmm10
    vpmaxsw         %xmm14, %xmm10, %xmm10
    vpminsw         %xmm7, %xmm10, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lllca_tail1:
    testq           %rcx, %rcx
    jz              .Lllca_done

    .p2align 4
.Lllca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpaddw          %xmm11, %xmm1, %xmm1
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm14, %xmm1, %xmm1
    vpminsw         %xmm7, %xmm1, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lllca_tloop

.Lllca_done:
    vzeroupper
.Lllca_ret:
    ret
    .size kn_rgba_blend_linear_light_const_alpha_avx2, .-kn_rgba_blend_linear_light_const_alpha_avx2

/*
 * void kn_rgba_blend_pin_light_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   pl = (src < 128) ? min(dst, 2 * src) : max(dst, 2 * src - 255)
 *   dst.rgb = div255(pl * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_pin_light_const_alpha_avx2
    .type  kn_rgba_blend_pin_light_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_pin_light_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lplca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    movl            $255, %eax
    vmovd           %eax, %xmm7
    vpbroadcastw    %xmm7, %ymm7
    movl            $127, %eax
    vmovd           %eax, %xmm15
    vpbroadcastw    %xmm15, %ymm15
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lplca_tail4

    .p2align 4
.Lplca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8

    vpunpcklbw      %ymm14, %ymm0, %ymm9
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm10
    vpminsw         %ymm10, %ymm11, %ymm12
    vpsubw          %ymm7, %ymm10, %ymm10
    vpmaxsw         %ymm10, %ymm11, %ymm10
    vpcmpgtw        %ymm15, %ymm9, %ymm13
    vpblendvb       %ymm13, %ymm10, %ymm12, %ymm10
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm0, %ymm9
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpaddw          %ymm9, %ymm9, %ymm1
    vpminsw         %ymm1, %ymm11, %ymm12
    vpsubw          %ymm7, %ymm1, %ymm1
    vpmaxsw         %ymm1, %ymm11, %ymm1
    vpcmpgtw        %ymm15, %ymm9, %ymm13
    vpblendvb       %ymm13, %ymm1, %ymm12, %ymm1
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lplca_loop8

.Lplca_tail4:
    cmpq            $4, %rcx
    jb              .Lplca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8

    vpunpcklbw      %xmm14, %xmm0, %xmm9
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm10
    vpminsw         %xmm10, %xmm11, %xmm12
    vpsubw          %xmm7, %xmm10, %xmm10
    vpmaxsw         %xmm10, %xmm11, %xmm10
    vpcmpgtw        %xmm15, %xmm9, %xmm13
    vpblendvb       %xmm13, %xmm10, %xmm12, %xmm10
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm0, %xmm9
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpminsw         %xmm1, %xmm11, %xmm12
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm1, %xmm11, %xmm1
    vpcmpgtw        %xmm15, %xmm9, %xmm13
    vpblendvb       %xmm13, %xmm1, %xmm12, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lplca_tail1:
    testq           %rcx, %rcx
    jz              .Lplca_done

    .p2align 4
.Lplca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmovzxbw       %xmm0, %xmm9
    vpmovzxbw       %xmm8, %xmm11
    vpaddw          %xmm9, %xmm9, %xmm1
    vpminsw         %xmm1, %xmm11, %xmm12
    vpsubw          %xmm7, %xmm1, %xmm1
    vpmaxsw         %xmm1, %xmm11, %xmm1
    vpcmpgtw        %xmm15, %xmm9, %xmm13
    vpblendvb       %xmm13, %xmm1, %xmm12, %xmm1
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lplca_tloop

.Lplca_done:
    vzeroupper
.Lplca_ret:
    ret
    .size kn_rgba_blend_pin_light_const_alpha_avx2, .-kn_rgba_blend_pin_light_const_alpha_avx2

/*
 * void kn_rgba_blend_max_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   mx = max(src, dst)
 *   dst.rgb = div255(mx * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_max_const_alpha_avx2
    .type  kn_rgba_blend_max_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_max_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lmxca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lmxca_tail4

    .p2align 4
.Lmxca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpmaxub         %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lmxca_loop8

.Lmxca_tail4:
    cmpq            $4, %rcx
    jb              .Lmxca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lmxca_tail1:
    testq           %rcx, %rcx
    jz              .Lmxca_done

    .p2align 4
.Lmxca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpmaxub         %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lmxca_tloop

.Lmxca_done:
    vzeroupper
.Lmxca_ret:
    ret
    .size kn_rgba_blend_max_const_alpha_avx2, .-kn_rgba_blend_max_const_alpha_avx2

/*
 * void kn_rgba_blend_min_const_alpha_avx2(
 *     uint8_t *dst_rgba, const uint8_t *src_rgba, uint8_t alpha, size_t pixel_count)
 *   mn = min(src, dst)
 *   dst.rgb = div255(mn * alpha + dst * (255 - alpha)), dst.a untouched
 */
    .globl kn_rgba_blend_min_const_alpha_avx2
    .type  kn_rgba_blend_min_const_alpha_avx2, @function
    .p2align 4
kn_rgba_blend_min_const_alpha_avx2:
    testq           %rcx, %rcx
    jz              .Lmnca_ret

    movzbl          %dl, %eax
    vmovd           %eax, %xmm3
    vpbroadcastw    %xmm3, %ymm3
    movl            $255, %eax
    subl            %edx, %eax
    movzbl          %al, %eax
    vmovd           %eax, %xmm4
    vpbroadcastw    %xmm4, %ymm4
    movl            $128, %eax
    vmovd           %eax, %xmm5
    vpbroadcastw    %xmm5, %ymm5
    movl            $0x00ffffff, %eax
    vmovd           %eax, %xmm6
    vpbroadcastd    %xmm6, %ymm6
    vpxor           %ymm14, %ymm14, %ymm14

    cmpq            $8, %rcx
    jb              .Lmnca_tail4

    .p2align 4
.Lmnca_loop8:
    vmovdqu         0(%rsi), %ymm0
    vmovdqu         0(%rdi), %ymm8
    vpminub         %ymm8, %ymm0, %ymm1

    vpunpcklbw      %ymm14, %ymm1, %ymm10
    vpunpcklbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm10, %ymm10
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm10, %ymm10
    vpaddw          %ymm5, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm12
    vpaddw          %ymm12, %ymm10, %ymm10
    vpsrlw          $8, %ymm10, %ymm10

    vpunpckhbw      %ymm14, %ymm1, %ymm1
    vpunpckhbw      %ymm14, %ymm8, %ymm11
    vpmullw         %ymm3, %ymm1, %ymm1
    vpmullw         %ymm4, %ymm11, %ymm11
    vpaddw          %ymm11, %ymm1, %ymm1
    vpaddw          %ymm5, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm12
    vpaddw          %ymm12, %ymm1, %ymm1
    vpsrlw          $8, %ymm1, %ymm1

    vpackuswb       %ymm1, %ymm10, %ymm1
    vpand           %ymm6, %ymm1, %ymm1
    vpandn          %ymm8, %ymm6, %ymm8
    vpor            %ymm8, %ymm1, %ymm1
    vmovdqu         %ymm1, 0(%rdi)

    addq            $32, %rdi
    addq            $32, %rsi
    subq            $8, %rcx
    cmpq            $8, %rcx
    jae             .Lmnca_loop8

.Lmnca_tail4:
    cmpq            $4, %rcx
    jb              .Lmnca_tail1

    vmovdqu         0(%rsi), %xmm0
    vmovdqu         0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm1

    vpunpcklbw      %xmm14, %xmm1, %xmm10
    vpunpcklbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm10, %xmm10
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm10, %xmm10
    vpaddw          %xmm5, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm12
    vpaddw          %xmm12, %xmm10, %xmm10
    vpsrlw          $8, %xmm10, %xmm10

    vpunpckhbw      %xmm14, %xmm1, %xmm1
    vpunpckhbw      %xmm14, %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1

    vpackuswb       %xmm1, %xmm10, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovdqu         %xmm1, 0(%rdi)

    addq            $16, %rdi
    addq            $16, %rsi
    subq            $4, %rcx

.Lmnca_tail1:
    testq           %rcx, %rcx
    jz              .Lmnca_done

    .p2align 4
.Lmnca_tloop:
    vmovd           0(%rsi), %xmm0
    vmovd           0(%rdi), %xmm8
    vpminub         %xmm8, %xmm0, %xmm1
    vpmovzxbw       %xmm1, %xmm1
    vpmovzxbw       %xmm8, %xmm11
    vpmullw         %xmm3, %xmm1, %xmm1
    vpmullw         %xmm4, %xmm11, %xmm11
    vpaddw          %xmm11, %xmm1, %xmm1
    vpaddw          %xmm5, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm12
    vpaddw          %xmm12, %xmm1, %xmm1
    vpsrlw          $8, %xmm1, %xmm1
    vpackuswb       %xmm1, %xmm1, %xmm1
    vpand           %xmm6, %xmm1, %xmm1
    vpandn          %xmm8, %xmm6, %xmm8
    vpor            %xmm8, %xmm1, %xmm1
    vmovd           %xmm1, 0(%rdi)

    addq            $4, %rdi
    addq            $4, %rsi
    decq            %rcx
    jnz             .Lmnca_tloop

.Lmnca_done:
    vzeroupper
.Lmnca_ret:
    ret
    .size kn_rgba_blend_min_const_alpha_avx2, .-kn_rgba_blend_min_const_alpha_avx2

/*
 * void kn_vec4_scale_batch_avx2(float *out_xyzw, const float *in_xyzw,
 *                               float scale, size_t count)
 * rdi = out, rsi = in, xmm0 = scale, rdx = count
 */
    .globl kn_vec4_scale_batch_avx2
    .type  kn_vec4_scale_batch_avx2, @function
    .p2align 4
kn_vec4_scale_batch_avx2:
    testq           %rdx, %rdx
    jz              .Lv4s_ret

    vbroadcastss    %xmm0, %ymm1

    cmpq            $2, %rdx
    jb              .Lv4s_tail1

    .p2align 4
.Lv4s_loop2:
    vmovups         0(%rsi), %ymm0
    vmulps          %ymm1, %ymm0, %ymm0
    vmovups         %ymm0, 0(%rdi)
    addq            $32, %rdi
    addq            $32, %rsi
    subq            $2, %rdx
    cmpq            $2, %rdx
    jae             .Lv4s_loop2

.Lv4s_tail1:
    testq           %rdx, %rdx
    jz              .Lv4s_done
    vmovups         0(%rsi), %xmm0
    vmulps          %xmm1, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

.Lv4s_done:
    vzeroupper
.Lv4s_ret:
    ret
    .size kn_vec4_scale_batch_avx2, .-kn_vec4_scale_batch_avx2

/*
 * void kn_vec4_lerp_batch_avx2(float *out_xyzw, const float *a_xyzw,
 *                              const float *b_xyzw, float t, size_t count)
 * rdi = out, rsi = a, rdx = b, xmm0 = t, rcx = count
 * Exact non-FMA: out[i] = a[i] + (b[i] - a[i]) * t
 */
    .globl kn_vec4_lerp_batch_avx2
    .type  kn_vec4_lerp_batch_avx2, @function
    .p2align 4
kn_vec4_lerp_batch_avx2:
    testq           %rcx, %rcx
    jz              .Lv4l_ret

    vbroadcastss    %xmm0, %ymm3

    cmpq            $2, %rcx
    jb              .Lv4l_tail1

    .p2align 4
.Lv4l_loop2:
    vmovups         0(%rsi), %ymm0
    vmovups         0(%rdx), %ymm1
    vsubps          %ymm0, %ymm1, %ymm2
    vmulps          %ymm3, %ymm2, %ymm2
    vaddps          %ymm2, %ymm0, %ymm0
    vmovups         %ymm0, 0(%rdi)
    addq            $32, %rdi
    addq            $32, %rsi
    addq            $32, %rdx
    subq            $2, %rcx
    cmpq            $2, %rcx
    jae             .Lv4l_loop2

.Lv4l_tail1:
    testq           %rcx, %rcx
    jz              .Lv4l_done
    vmovups         0(%rsi), %xmm0
    vmovups         0(%rdx), %xmm1
    vsubps          %xmm0, %xmm1, %xmm2
    vmulps          %xmm3, %xmm2, %xmm2
    vaddps          %xmm2, %xmm0, %xmm0
    vmovups         %xmm0, 0(%rdi)

.Lv4l_done:
    vzeroupper
.Lv4l_ret:
    ret
    .size kn_vec4_lerp_batch_avx2, .-kn_vec4_lerp_batch_avx2

.section .rodata
    .p2align 5
.Lvdot_perm:
    .long 0, 4, 1, 5, 2, 6, 3, 7
    .p2align 5
.Lover_ashuf:
    .byte 6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15
    .byte 6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15
    .p2align 5
.Lover_amask:
    .word 0x0000, 0x0000, 0x0000, 0xffff, 0x0000, 0x0000, 0x0000, 0xffff
    .word 0x0000, 0x0000, 0x0000, 0xffff, 0x0000, 0x0000, 0x0000, 0xffff
    .p2align 5
.Lswz_bgra:
    .byte 2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15
    .byte 2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15
    .p2align 5
.Lbil_wshuf:
    .byte 0, 1, 0, 1, 0, 1, 0, 1, 8, 9, 8, 9, 8, 9, 8, 9
    .byte 0, 1, 0, 1, 0, 1, 0, 1, 8, 9, 8, 9, 8, 9, 8, 9
    .p2align 5
.Lluma_shuf:
    .byte 0, 0, 0, 0x80, 4, 4, 4, 0x80, 8, 8, 8, 0x80, 12, 12, 12, 0x80
    .byte 0, 0, 0, 0x80, 4, 4, 4, 0x80, 8, 8, 8, 0x80, 12, 12, 12, 0x80
    .p2align 5
.Lcmrgb_rot1:
    .byte 1, 2, 0, 3, 5, 6, 4, 7, 9, 10, 8, 11, 13, 14, 12, 15
    .byte 1, 2, 0, 3, 5, 6, 4, 7, 9, 10, 8, 11, 13, 14, 12, 15
    .p2align 5
.Lcmrgb_rot2:
    .byte 2, 0, 1, 3, 6, 4, 5, 7, 10, 8, 9, 11, 14, 12, 13, 15
    .byte 2, 0, 1, 3, 6, 4, 5, 7, 10, 8, 9, 11, 14, 12, 13, 15
    .p2align 5
.Lperm_off:
    .byte 0, 0, 0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12
    .byte 0, 0, 0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12

#endif

.section .note.GNU-stack,"",@progbits
