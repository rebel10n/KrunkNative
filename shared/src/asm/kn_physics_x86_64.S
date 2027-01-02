/*
 * GNU GAS x86-64 AVX2 / FMA physics kernels (AT&T syntax).
 * System V AMD64 ABI. Non-executable stack.
 */
#if defined(__x86_64__)

.text

/*
 * uint32_t kn_aabb_overlap4_avx2(
 *     const float qmin[3],     %rdi
 *     const float qmax[3],     %rsi
 *     const float minx[4],     %rdx
 *     const float miny[4],     %rcx
 *     const float minz[4],     %r8
 *     const float maxx[4],     %r9
 *     const float maxy[4],     8(%rsp)
 *     const float maxz[4])     16(%rsp)
 *
 * Inclusive 4-lane SoA AABB overlap: qmin <= bmax && qmax >= bmin on X, Y, Z.
 * Returns a 4-bit mask where bit i is 1 if box i overlaps the query box.
 * Uses 128-bit VEX XMM encoding to avoid vzeroupper transition penalties.
 */
.p2align 4
.globl kn_aabb_overlap4_avx2
.type kn_aabb_overlap4_avx2, @function
kn_aabb_overlap4_avx2:
    movq  8(%rsp), %r10          /* maxy */
    movq 16(%rsp), %r11          /* maxz */

    vbroadcastss 0(%rdi), %xmm0  /* qmin.x */
    vbroadcastss 0(%rsi), %xmm1  /* qmax.x */
    vbroadcastss 4(%rdi), %xmm2  /* qmin.y */
    vbroadcastss 4(%rsi), %xmm3  /* qmax.y */
    vbroadcastss 8(%rdi), %xmm4  /* qmin.z */
    vbroadcastss 8(%rsi), %xmm5  /* qmax.z */

    vmovups (%rdx), %xmm6        /* minx */
    vmovups (%r9),  %xmm7        /* maxx */
    vmovups (%rcx), %xmm8        /* miny */
    vmovups (%r10), %xmm9        /* maxy */
    vmovups (%r8),  %xmm10       /* minz */
    vmovups (%r11), %xmm11       /* maxz */

    /* AT&T vcmpleps src2, src1, dst checks (src1 <= src2); NaN yields 0. */
    vcmpleps %xmm7,  %xmm0, %xmm0    /* qmin.x <= maxx */
    vcmpleps %xmm1,  %xmm6, %xmm6    /* minx <= qmax.x */
    vcmpleps %xmm9,  %xmm2, %xmm2    /* qmin.y <= maxy */
    vcmpleps %xmm3,  %xmm8, %xmm8    /* miny <= qmax.y */
    vcmpleps %xmm11, %xmm4, %xmm4    /* qmin.z <= maxz */
    vcmpleps %xmm5,  %xmm10, %xmm10  /* minz <= qmax.z */

    vandps %xmm6,  %xmm0, %xmm0
    vandps %xmm8,  %xmm2, %xmm2
    vandps %xmm10, %xmm4, %xmm4
    vandps %xmm2,  %xmm0, %xmm0
    vandps %xmm4,  %xmm0, %xmm0

    vmovmskps %xmm0, %eax
    ret
.size kn_aabb_overlap4_avx2, .-kn_aabb_overlap4_avx2

/*
 * uint32_t kn_vec3_dist_sq4_avx2(
 *     const float p[3],        %rdi
 *     const float px[4],       %rsi
 *     const float py[4],       %rdx
 *     const float pz[4],       %rcx
 *     float max_dist_sq,       %xmm0
 *     float out_dist_sq[4])    %r8
 *
 * Computes d2[i] = (px[i]-p[0])^2 + (py[i]-p[1])^2 + (pz[i]-p[2])^2
 * using FMA (vfmadd231ps) and returns a 4-bit mask where d2[i] <= max_dist_sq.
 */
.p2align 4
.globl kn_vec3_dist_sq4_avx2
.type kn_vec3_dist_sq4_avx2, @function
kn_vec3_dist_sq4_avx2:
    vbroadcastss 0(%rdi), %xmm1
    vbroadcastss 4(%rdi), %xmm2
    vbroadcastss 8(%rdi), %xmm3

    vmovups (%rsi), %xmm4
    vmovups (%rdx), %xmm5
    vmovups (%rcx), %xmm6

    vsubps %xmm1, %xmm4, %xmm4
    vsubps %xmm2, %xmm5, %xmm5
    vsubps %xmm3, %xmm6, %xmm6

    vmulps      %xmm4, %xmm4, %xmm4
    vfmadd231ps %xmm5, %xmm5, %xmm4
    vfmadd231ps %xmm6, %xmm6, %xmm4

    testq   %r8, %r8
    jz      .Ldist_no_store
    vmovups %xmm4, (%r8)
.Ldist_no_store:
    vshufps   $0x00, %xmm0, %xmm0, %xmm0
    vcmpleps  %xmm0, %xmm4, %xmm0
    vmovmskps %xmm0, %eax
    ret
.size kn_vec3_dist_sq4_avx2, .-kn_vec3_dist_sq4_avx2

/*
 * void kn_vel_integrate_batch_avx2(
 *     float *px,               %rdi
 *     float *py,               %rsi
 *     float *pz,               %rdx
 *     float *vx,               %rcx
 *     float *vy,               %r8
 *     float *vz,               %r9
 *     size_t count,            8(%rsp)
 *     float dt,                %xmm0
 *     float gravity,           %xmm1
 *     float damping)           %xmm2
 *
 * For each element i in [0, count):
 *   vy[i] += gravity * dt;
 *   vx[i] *= damping;
 *   vy[i] *= damping;
 *   vz[i] *= damping;
 *   px[i] += vx[i] * dt;
 *   py[i] += vy[i] * dt;
 *   pz[i] += vz[i] * dt;
 *
 * 256-bit AVX2/FMA 8-wide loop + 128-bit 4-wide step + scalar tail.
 */
.p2align 4
.globl kn_vel_integrate_batch_avx2
.type kn_vel_integrate_batch_avx2, @function
kn_vel_integrate_batch_avx2:
    movq  8(%rsp), %r10          /* count */
    testq %r10, %r10
    jz    .Lvel_ret
    testq %rdi, %rdi
    jz    .Lvel_ret
    testq %rsi, %rsi
    jz    .Lvel_ret
    testq %rdx, %rdx
    jz    .Lvel_ret
    testq %rcx, %rcx
    jz    .Lvel_ret
    testq %r8, %r8
    jz    .Lvel_ret
    testq %r9, %r9
    jz    .Lvel_ret

    vmulss %xmm0, %xmm1, %xmm3   /* g_dt = gravity * dt */

    cmpq $8, %r10
    jb   .Lvel_check4

    vbroadcastss %xmm0, %ymm0    /* dt */
    vbroadcastss %xmm2, %ymm2    /* damping */
    vbroadcastss %xmm3, %ymm3    /* gravity * dt */

.p2align 4
.Lvel_loop8:
    vmovups (%rcx), %ymm4        /* vx */
    vmovups (%r8),  %ymm5        /* vy */
    vmovups (%r9),  %ymm6        /* vz */

    vaddps  %ymm3, %ymm5, %ymm5  /* vy += gravity * dt */
    vmulps  %ymm2, %ymm4, %ymm4  /* vx *= damping */
    vmulps  %ymm2, %ymm5, %ymm5  /* vy *= damping */
    vmulps  %ymm2, %ymm6, %ymm6  /* vz *= damping */

    vmovups %ymm4, (%rcx)
    vmovups %ymm5, (%r8)
    vmovups %ymm6, (%r9)

    vmovups (%rdi), %ymm7        /* px */
    vmovups (%rsi), %ymm8        /* py */
    vmovups (%rdx), %ymm9        /* pz */

    vfmadd231ps %ymm0, %ymm4, %ymm7 /* px += vx * dt */
    vfmadd231ps %ymm0, %ymm5, %ymm8 /* py += vy * dt */
    vfmadd231ps %ymm0, %ymm6, %ymm9 /* pz += vz * dt */

    vmovups %ymm7, (%rdi)
    vmovups %ymm8, (%rsi)
    vmovups %ymm9, (%rdx)

    addq $32, %rdi
    addq $32, %rsi
    addq $32, %rdx
    addq $32, %rcx
    addq $32, %r8
    addq $32, %r9
    subq $8, %r10
    cmpq $8, %r10
    jae  .Lvel_loop8

    vzeroupper
    testq %r10, %r10
    jz    .Lvel_ret

.Lvel_check4:
    cmpq $4, %r10
    jb   .Lvel_tail1

    vshufps $0x00, %xmm0, %xmm0, %xmm0
    vshufps $0x00, %xmm2, %xmm2, %xmm2
    vshufps $0x00, %xmm3, %xmm3, %xmm3

    vmovups (%rcx), %xmm4
    vmovups (%r8),  %xmm5
    vmovups (%r9),  %xmm6

    vaddps  %xmm3, %xmm5, %xmm5
    vmulps  %xmm2, %xmm4, %xmm4
    vmulps  %xmm2, %xmm5, %xmm5
    vmulps  %xmm2, %xmm6, %xmm6

    vmovups %xmm4, (%rcx)
    vmovups %xmm5, (%r8)
    vmovups %xmm6, (%r9)

    vmovups (%rdi), %xmm7
    vmovups (%rsi), %xmm8
    vmovups (%rdx), %xmm9

    vfmadd231ps %xmm0, %xmm4, %xmm7
    vfmadd231ps %xmm0, %xmm5, %xmm8
    vfmadd231ps %xmm0, %xmm6, %xmm9

    vmovups %xmm7, (%rdi)
    vmovups %xmm8, (%rsi)
    vmovups %xmm9, (%rdx)

    addq $16, %rdi
    addq $16, %rsi
    addq $16, %rdx
    addq $16, %rcx
    addq $16, %r8
    addq $16, %r9
    subq $4, %r10
    jz   .Lvel_ret

.Lvel_tail1:
    vmovss (%rcx), %xmm4
    vmovss (%r8),  %xmm5
    vmovss (%r9),  %xmm6

    vaddss %xmm3, %xmm5, %xmm5
    vmulss %xmm2, %xmm4, %xmm4
    vmulss %xmm2, %xmm5, %xmm5
    vmulss %xmm2, %xmm6, %xmm6

    vmovss %xmm4, (%rcx)
    vmovss %xmm5, (%r8)
    vmovss %xmm6, (%r9)

    vmovss (%rdi), %xmm7
    vmovss (%rsi), %xmm8
    vmovss (%rdx), %xmm9

    vfmadd231ss %xmm0, %xmm4, %xmm7
    vfmadd231ss %xmm0, %xmm5, %xmm8
    vfmadd231ss %xmm0, %xmm6, %xmm9

    vmovss %xmm7, (%rdi)
    vmovss %xmm8, (%rsi)
    vmovss %xmm9, (%rdx)

    addq $4, %rdi
    addq $4, %rsi
    addq $4, %rdx
    addq $4, %rcx
    addq $4, %r8
    addq $4, %r9
    decq %r10
    jnz  .Lvel_tail1

.Lvel_ret:
    ret
.size kn_vel_integrate_batch_avx2, .-kn_vel_integrate_batch_avx2

/*
 * uint32_t kn_ray_obb4_avx2(
 *     const float origin[3],    %rdi
 *     const float dir[3],       %rsi
 *     const KnObb4Soa *boxes,   %rdx
 *     float t_max,              %xmm0
 *     float out_tmin[4])        %rcx
 *
 * KnObb4Soa layout (128 bytes):
 *   0: center_x[4], 16: center_z[4], 32: cos_y[4], 48: sin_y[4],
 *   64: half_x[4], 80: half_z[4], 96: min_y[4], 112: max_y[4].
 *
 * Transforms world ray into each box's local frame (inverse rotateY matching
 * map_spatial_ray_box) and runs parallel X/Y/Z slab tests on 128-bit XMM
 * registers (no vzeroupper transition penalty). Parallel rays (local dir == 0)
 * are handled cleanly without NaN asymmetry on grazing planes.
 */
.section .rodata
.p2align 4
.Lobb_sign_bit: .long 0x80000000
.text

.p2align 4
.globl kn_ray_obb4_avx2
.type kn_ray_obb4_avx2, @function
kn_ray_obb4_avx2:
    /* Initial tmin = 0, tmax = t_max */
    vxorps       %xmm1, %xmm1, %xmm1
    vshufps      $0x00, %xmm0, %xmm0, %xmm2

    /* World -> local XZ transform for origin and dir (4 boxes in parallel). */
    vbroadcastss 0(%rdi), %xmm3          /* origin.x */
    vbroadcastss 8(%rdi), %xmm4          /* origin.z */
    vsubps        0(%rdx), %xmm3, %xmm3  /* dx = origin.x - center_x */
    vsubps       16(%rdx), %xmm4, %xmm4  /* dz = origin.z - center_z */

    vmovups      32(%rdx), %xmm5         /* cos_y */
    vmovups      48(%rdx), %xmm6         /* sin_y */

    vmulps       %xmm5, %xmm3, %xmm7     /* dx * cos_y */
    vfnmadd231ps %xmm6, %xmm4, %xmm7     /* ox = dx*cos_y - dz*sin_y */
    vmulps       %xmm6, %xmm3, %xmm8     /* dx * sin_y */
    vfmadd231ps  %xmm5, %xmm4, %xmm8     /* oz = dx*sin_y + dz*cos_y */

    vbroadcastss 0(%rsi), %xmm3          /* dir.x */
    vbroadcastss 8(%rsi), %xmm4          /* dir.z */
    vmulps       %xmm5, %xmm3, %xmm9     /* dir.x * cos_y */
    vfnmadd231ps %xmm6, %xmm4, %xmm9     /* rdx = dir.x*cos_y - dir.z*sin_y */
    vmulps       %xmm6, %xmm3, %xmm10    /* dir.x * sin_y */
    vfmadd231ps  %xmm5, %xmm4, %xmm10    /* rdz = dir.x*sin_y + dir.z*cos_y */

    /* Accumulate parallel-outside miss mask in xmm15 (0 = ok, all-1s = miss). */
    vxorps       %xmm15, %xmm15, %xmm15
    vxorps       %xmm0, %xmm0, %xmm0     /* zero */

    /* ---- X slab: [-half_x, +half_x], ox=xmm7, rdx=xmm9 ---- */
    vmovups      64(%rdx), %xmm11        /* half_x */
    vbroadcastss .Lobb_sign_bit(%rip), %xmm3
    vxorps       %xmm3, %xmm11, %xmm12   /* -half_x */

    vcmpeqps     %xmm0, %xmm9, %xmm3     /* par_x = (rdx == 0) */
    vcmpltps     %xmm12, %xmm7, %xmm4    /* ox < -half_x */
    vcmpltps     %xmm7, %xmm11, %xmm5    /* half_x < ox */
    vorps        %xmm5, %xmm4, %xmm4
    vandps       %xmm3, %xmm4, %xmm4
    vorps        %xmm4, %xmm15, %xmm15

    vsubps       %xmm7, %xmm12, %xmm4    /* -half_x - ox */
    vsubps       %xmm7, %xmm11, %xmm5    /*  half_x - ox */
    vdivps       %xmm9, %xmm4, %xmm4     /* tx1 */
    vdivps       %xmm9, %xmm5, %xmm5     /* tx2 */
    vminps       %xmm5, %xmm4, %xmm6     /* txlo */
    vmaxps       %xmm5, %xmm4, %xmm11    /* txhi */
    vmaxps       %xmm1, %xmm6, %xmm6     /* cand_tmin */
    vminps       %xmm2, %xmm11, %xmm11   /* cand_tmax */
    vblendvps    %xmm3, %xmm1, %xmm6, %xmm1
    vblendvps    %xmm3, %xmm2, %xmm11, %xmm2

    /* ---- Z slab: [-half_z, +half_z], oz=xmm8, rdz=xmm10 ---- */
    vmovups      80(%rdx), %xmm11        /* half_z */
    vbroadcastss .Lobb_sign_bit(%rip), %xmm3
    vxorps       %xmm3, %xmm11, %xmm12   /* -half_z */

    vcmpeqps     %xmm0, %xmm10, %xmm3    /* par_z = (rdz == 0) */
    vcmpltps     %xmm12, %xmm8, %xmm4    /* oz < -half_z */
    vcmpltps     %xmm8, %xmm11, %xmm5    /* half_z < oz */
    vorps        %xmm5, %xmm4, %xmm4
    vandps       %xmm3, %xmm4, %xmm4
    vorps        %xmm4, %xmm15, %xmm15

    vsubps       %xmm8, %xmm12, %xmm4    /* -half_z - oz */
    vsubps       %xmm8, %xmm11, %xmm5    /*  half_z - oz */
    vdivps       %xmm10, %xmm4, %xmm4    /* tz1 */
    vdivps       %xmm10, %xmm5, %xmm5    /* tz2 */
    vminps       %xmm5, %xmm4, %xmm6     /* tzlo */
    vmaxps       %xmm5, %xmm4, %xmm11    /* tzhi */
    vmaxps       %xmm1, %xmm6, %xmm6     /* cand_tmin */
    vminps       %xmm2, %xmm11, %xmm11   /* cand_tmax */
    vblendvps    %xmm3, %xmm1, %xmm6, %xmm1
    vblendvps    %xmm3, %xmm2, %xmm11, %xmm2

    /* ---- Y slab: [min_y, max_y], oy=origin[1], rdy=dir[1] ---- */
    vbroadcastss 4(%rdi), %xmm7          /* oy */
    vbroadcastss 4(%rsi), %xmm9          /* rdy */
    vmovups      96(%rdx), %xmm12        /* min_y */
    vmovups      112(%rdx), %xmm11       /* max_y */

    vcmpeqps     %xmm0, %xmm9, %xmm3     /* par_y = (rdy == 0) */
    vcmpltps     %xmm12, %xmm7, %xmm4    /* oy < min_y */
    vcmpltps     %xmm7, %xmm11, %xmm5    /* max_y < oy */
    vorps        %xmm5, %xmm4, %xmm4
    vandps       %xmm3, %xmm4, %xmm4
    vorps        %xmm4, %xmm15, %xmm15

    vsubps       %xmm7, %xmm12, %xmm4    /* min_y - oy */
    vsubps       %xmm7, %xmm11, %xmm5    /* max_y - oy */
    vdivps       %xmm9, %xmm4, %xmm4     /* ty1 */
    vdivps       %xmm9, %xmm5, %xmm5     /* ty2 */
    vminps       %xmm5, %xmm4, %xmm6     /* tylo */
    vmaxps       %xmm5, %xmm4, %xmm11    /* tyhi */
    vmaxps       %xmm1, %xmm6, %xmm6     /* cand_tmin */
    vminps       %xmm2, %xmm11, %xmm11   /* cand_tmax */
    vblendvps    %xmm3, %xmm1, %xmm6, %xmm1
    vblendvps    %xmm3, %xmm2, %xmm11, %xmm2

    testq        %rcx, %rcx
    jz           .Lobb_no_store
    vmovups      %xmm1, (%rcx)
.Lobb_no_store:
    vcmpleps     %xmm2, %xmm1, %xmm0     /* tmin <= tmax (NaN yields 0) */
    vandnps      %xmm0, %xmm15, %xmm0    /* !par_miss && (tmin <= tmax) */
    vmovmskps    %xmm0, %eax
    ret
.size kn_ray_obb4_avx2, .-kn_ray_obb4_avx2

/*
 * size_t kn_aabb_sweep_batch_avx2(
 *     const float qmin[3],   %rdi
 *     const float qmax[3],   %rsi
 *     const float delta[3],  %rdx
 *     const float *minx,     %rcx
 *     const float *miny,     %r8
 *     const float *minz,     %r9
 *     const float *maxx,     8(%rsp)
 *     const float *maxy,     16(%rsp)
 *     const float *maxz,     24(%rsp)
 *     size_t count,          32(%rsp)
 *     uint8_t *out_hits)     40(%rsp)
 *
 * Swept moving-AABB broadphase filter over count static SoA AABBs for t in [0, 1].
 * 8-wide AVX2 YMM loop + 4-wide XMM step + scalar tail.
 * Writes 0/1 per box into out_hits if non-NULL; returns total hit count.
 */
.section .rodata
.p2align 4
.Lsweep_one:     .long 0x3f800000 /* 1.0f */
.Lsweep_allones: .long 0xffffffff
.Lsweep_inf:     .long 0x7f800000
.p2align 4
.Lsweep_lut4:
    .long 0x00000000, 0x00000001, 0x00000100, 0x00000101
    .long 0x00010000, 0x00010001, 0x00010100, 0x00010101
    .long 0x01000000, 0x01000001, 0x01000100, 0x01000101
    .long 0x01010000, 0x01010001, 0x01010100, 0x01010101
.Lsweep_pop4:
    .byte 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4
.text

.p2align 4
.globl kn_aabb_sweep_batch_avx2
.type kn_aabb_sweep_batch_avx2, @function
kn_aabb_sweep_batch_avx2:
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    /* After 5 pushes (+40 bytes): */
    movq 48(%rsp), %r12          /* maxx */
    movq 56(%rsp), %r13          /* maxy */
    movq 64(%rsp), %r14          /* maxz */
    movq 72(%rsp), %r10          /* count */
    movq 80(%rsp), %rbx          /* out_hits */

    xorq %r15, %r15              /* total hits */
    testq %r10, %r10
    jz    .Lsweep_ret

    testq %rdi, %rdi
    jz    .Lsweep_zero_all
    testq %rsi, %rsi
    jz    .Lsweep_zero_all
    testq %rdx, %rdx
    jz    .Lsweep_zero_all
    testq %rcx, %rcx
    jz    .Lsweep_zero_all
    testq %r8, %r8
    jz    .Lsweep_zero_all
    testq %r9, %r9
    jz    .Lsweep_zero_all
    testq %r12, %r12
    jz    .Lsweep_zero_all
    testq %r13, %r13
    jz    .Lsweep_zero_all
    testq %r14, %r14
    jz    .Lsweep_zero_all

    /* Guard against non-finite query bounds or delta. */
    vmovss .Lsweep_inf(%rip), %xmm0
    vmovss .Lsweep_allones(%rip), %xmm1
    vpsrld $1, %xmm1, %xmm1              /* 0x7fffffff abs mask */
    movl   $3, %eax
    xorl   %r11d, %r11d                  /* moving-axis bitmask: bit 0=X,1=Y,2=Z */
.Lsweep_chk_loop:
    decq   %rax
    vmovss (%rdi, %rax, 4), %xmm2
    vandps %xmm1, %xmm2, %xmm2
    vucomiss %xmm0, %xmm2
    jae    .Lsweep_zero_all
    jp     .Lsweep_zero_all
    vmovss (%rsi, %rax, 4), %xmm2
    vandps %xmm1, %xmm2, %xmm2
    vucomiss %xmm0, %xmm2
    jae    .Lsweep_zero_all
    jp     .Lsweep_zero_all
    vmovss (%rdx, %rax, 4), %xmm2
    vandps %xmm1, %xmm2, %xmm3
    vucomiss %xmm0, %xmm3
    jae    .Lsweep_zero_all
    jp     .Lsweep_zero_all
    vxorps %xmm4, %xmm4, %xmm4
    vucomiss %xmm4, %xmm2
    je     .Lsweep_chk_next
    btsl   %eax, %r11d
.Lsweep_chk_next:
    testq  %rax, %rax
    jnz    .Lsweep_chk_loop

    /* Stack scratch (36 bytes):
     *   0(%rsp): inv_dx, 4: inv_dy, 8: inv_dz
     *  12(%rsp): qmin_x, 16: qmin_y, 20: qmin_z
     *  24(%rsp): qmax_x, 28: qmax_y, 32: qmax_z
     *  36(%rsp): moving_mask (uint32_t)
     * Use subq $48, %rsp (keeps 16-byte alignment).
     */
    subq   $48, %rsp
    movl   %r11d, 36(%rsp)
    vmovss .Lsweep_one(%rip), %xmm0

    vmovss 0(%rdi), %xmm1
    vmovss 4(%rdi), %xmm2
    vmovss 8(%rdi), %xmm3
    vmovss %xmm1, 12(%rsp)
    vmovss %xmm2, 16(%rsp)
    vmovss %xmm3, 20(%rsp)

    vmovss 0(%rsi), %xmm1
    vmovss 4(%rsi), %xmm2
    vmovss 8(%rsi), %xmm3
    vmovss %xmm1, 24(%rsp)
    vmovss %xmm2, 28(%rsp)
    vmovss %xmm3, 32(%rsp)

    vmovss 0(%rdx), %xmm1
    vdivss %xmm1, %xmm0, %xmm1
    vmovss %xmm1, 0(%rsp)
    vmovss 4(%rdx), %xmm1
    vdivss %xmm1, %xmm0, %xmm1
    vmovss %xmm1, 4(%rsp)
    vmovss 8(%rdx), %xmm1
    vdivss %xmm1, %xmm0, %xmm1
    vmovss %xmm1, 8(%rsp)

    cmpq   $8, %r10
    jb     .Lsweep_check4

    vbroadcastss .Lsweep_one(%rip), %ymm15

.p2align 4
.Lsweep_loop8:
    vxorps       %ymm0, %ymm0, %ymm0     /* tmin = 0 */
    vmovaps      %ymm15, %ymm1           /* tmax = 1 */
    vpcmpeqd     %ymm2, %ymm2, %ymm2     /* static_ok = all 1s */

    movl         36(%rsp), %r11d

    /* X axis */
    vmovups      (%rcx), %ymm3           /* minx */
    vmovups      (%r12), %ymm4           /* maxx */
    vbroadcastss 12(%rsp), %ymm5         /* qmin.x */
    vbroadcastss 24(%rsp), %ymm6         /* qmax.x */
    testb        $1, %r11b
    jz           .Lsweep8_x_static
    vbroadcastss 0(%rsp), %ymm7          /* inv_dx */
    vsubps       %ymm6, %ymm3, %ymm3     /* minx - qmax.x */
    vsubps       %ymm5, %ymm4, %ymm4     /* maxx - qmin.x */
    vmulps       %ymm7, %ymm3, %ymm3     /* t1 */
    vmulps       %ymm7, %ymm4, %ymm4     /* t2 */
    vminps       %ymm4, %ymm3, %ymm5     /* tlo */
    vmaxps       %ymm4, %ymm3, %ymm6     /* thi */
    vmaxps       %ymm0, %ymm5, %ymm0     /* tmin */
    vminps       %ymm1, %ymm6, %ymm1     /* tmax */
    jmp          .Lsweep8_y
.Lsweep8_x_static:
    vcmpleps     %ymm4, %ymm5, %ymm5     /* qmin.x <= maxx */
    vcmpleps     %ymm6, %ymm3, %ymm3     /* minx <= qmax.x */
    vandps       %ymm3, %ymm5, %ymm5
    vandps       %ymm5, %ymm2, %ymm2

.Lsweep8_y:
    vmovups      (%r8),  %ymm3           /* miny */
    vmovups      (%r13), %ymm4           /* maxy */
    vbroadcastss 16(%rsp), %ymm5         /* qmin.y */
    vbroadcastss 28(%rsp), %ymm6         /* qmax.y */
    testb        $2, %r11b
    jz           .Lsweep8_y_static
    vbroadcastss 4(%rsp), %ymm7          /* inv_dy */
    vsubps       %ymm6, %ymm3, %ymm3
    vsubps       %ymm5, %ymm4, %ymm4
    vmulps       %ymm7, %ymm3, %ymm3
    vmulps       %ymm7, %ymm4, %ymm4
    vminps       %ymm4, %ymm3, %ymm5
    vmaxps       %ymm4, %ymm3, %ymm6
    vmaxps       %ymm0, %ymm5, %ymm0
    vminps       %ymm1, %ymm6, %ymm1
    jmp          .Lsweep8_z
.Lsweep8_y_static:
    vcmpleps     %ymm4, %ymm5, %ymm5
    vcmpleps     %ymm6, %ymm3, %ymm3
    vandps       %ymm3, %ymm5, %ymm5
    vandps       %ymm5, %ymm2, %ymm2

.Lsweep8_z:
    vmovups      (%r9),  %ymm3           /* minz */
    vmovups      (%r14), %ymm4           /* maxz */
    vbroadcastss 20(%rsp), %ymm5         /* qmin.z */
    vbroadcastss 32(%rsp), %ymm6         /* qmax.z */
    testb        $4, %r11b
    jz           .Lsweep8_z_static
    vbroadcastss 8(%rsp), %ymm7          /* inv_dz */
    vsubps       %ymm6, %ymm3, %ymm3
    vsubps       %ymm5, %ymm4, %ymm4
    vmulps       %ymm7, %ymm3, %ymm3
    vmulps       %ymm7, %ymm4, %ymm4
    vminps       %ymm4, %ymm3, %ymm5
    vmaxps       %ymm4, %ymm3, %ymm6
    vmaxps       %ymm0, %ymm5, %ymm0
    vminps       %ymm1, %ymm6, %ymm1
    jmp          .Lsweep8_done_axes
.Lsweep8_z_static:
    vcmpleps     %ymm4, %ymm5, %ymm5
    vcmpleps     %ymm6, %ymm3, %ymm3
    vandps       %ymm3, %ymm5, %ymm5
    vandps       %ymm5, %ymm2, %ymm2

.Lsweep8_done_axes:
    vcmpleps     %ymm1, %ymm0, %ymm0     /* tmin <= tmax */
    vandps       %ymm2, %ymm0, %ymm0
    vmovmskps    %ymm0, %eax

    testl        %eax, %eax
    jz           .Lsweep8_zero

    movl         %eax, %edi
    andl         $0x0f, %edi
    shrl         $4, %eax
    leaq         .Lsweep_pop4(%rip), %rsi
    movzbl       (%rsi, %rdi, 1), %edx
    movzbl       (%rsi, %rax, 1), %esi
    addq         %rdx, %r15
    addq         %rsi, %r15

    testq        %rbx, %rbx
    jz           .Lsweep8_adv
    leaq         .Lsweep_lut4(%rip), %rsi
    movl         (%rsi, %rdi, 4), %edx
    movl         (%rsi, %rax, 4), %eax
    movl         %edx, 0(%rbx)
    movl         %eax, 4(%rbx)
    addq         $8, %rbx
    jmp          .Lsweep8_adv_nobx

.Lsweep8_zero:
    testq        %rbx, %rbx
    jz           .Lsweep8_adv_nobx
    movq         $0, (%rbx)
    addq         $8, %rbx
    jmp          .Lsweep8_adv_nobx

.Lsweep8_adv:
.Lsweep8_adv_nobx:
    addq         $32, %rcx
    addq         $32, %r8
    addq         $32, %r9
    addq         $32, %r12
    addq         $32, %r13
    addq         $32, %r14
    subq         $8, %r10
    cmpq         $8, %r10
    jae          .Lsweep_loop8

    vzeroupper
    testq        %r10, %r10
    jz           .Lsweep_free_ret

.Lsweep_check4:
    cmpq         $4, %r10
    jb           .Lsweep_tail1

    vxorps       %xmm0, %xmm0, %xmm0
    vbroadcastss .Lsweep_one(%rip), %xmm1
    vpcmpeqd     %xmm2, %xmm2, %xmm2
    movl         36(%rsp), %r11d

    vmovups      (%rcx), %xmm3
    vmovups      (%r12), %xmm4
    vbroadcastss 12(%rsp), %xmm5
    vbroadcastss 24(%rsp), %xmm6
    testb        $1, %r11b
    jz           .Lsweep4_x_static
    vbroadcastss 0(%rsp), %xmm7
    vsubps       %xmm6, %xmm3, %xmm3
    vsubps       %xmm5, %xmm4, %xmm4
    vmulps       %xmm7, %xmm3, %xmm3
    vmulps       %xmm7, %xmm4, %xmm4
    vminps       %xmm4, %xmm3, %xmm5
    vmaxps       %xmm4, %xmm3, %xmm6
    vmaxps       %xmm0, %xmm5, %xmm0
    vminps       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep4_y
.Lsweep4_x_static:
    vcmpleps     %xmm4, %xmm5, %xmm5
    vcmpleps     %xmm6, %xmm3, %xmm3
    vandps       %xmm3, %xmm5, %xmm5
    vandps       %xmm5, %xmm2, %xmm2

.Lsweep4_y:
    vmovups      (%r8),  %xmm3
    vmovups      (%r13), %xmm4
    vbroadcastss 16(%rsp), %xmm5
    vbroadcastss 28(%rsp), %xmm6
    testb        $2, %r11b
    jz           .Lsweep4_y_static
    vbroadcastss 4(%rsp), %xmm7
    vsubps       %xmm6, %xmm3, %xmm3
    vsubps       %xmm5, %xmm4, %xmm4
    vmulps       %xmm7, %xmm3, %xmm3
    vmulps       %xmm7, %xmm4, %xmm4
    vminps       %xmm4, %xmm3, %xmm5
    vmaxps       %xmm4, %xmm3, %xmm6
    vmaxps       %xmm0, %xmm5, %xmm0
    vminps       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep4_z
.Lsweep4_y_static:
    vcmpleps     %xmm4, %xmm5, %xmm5
    vcmpleps     %xmm6, %xmm3, %xmm3
    vandps       %xmm3, %xmm5, %xmm5
    vandps       %xmm5, %xmm2, %xmm2

.Lsweep4_z:
    vmovups      (%r9),  %xmm3
    vmovups      (%r14), %xmm4
    vbroadcastss 20(%rsp), %xmm5
    vbroadcastss 32(%rsp), %xmm6
    testb        $4, %r11b
    jz           .Lsweep4_z_static
    vbroadcastss 8(%rsp), %xmm7
    vsubps       %xmm6, %xmm3, %xmm3
    vsubps       %xmm5, %xmm4, %xmm4
    vmulps       %xmm7, %xmm3, %xmm3
    vmulps       %xmm7, %xmm4, %xmm4
    vminps       %xmm4, %xmm3, %xmm5
    vmaxps       %xmm4, %xmm3, %xmm6
    vmaxps       %xmm0, %xmm5, %xmm0
    vminps       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep4_done_axes
.Lsweep4_z_static:
    vcmpleps     %xmm4, %xmm5, %xmm5
    vcmpleps     %xmm6, %xmm3, %xmm3
    vandps       %xmm3, %xmm5, %xmm5
    vandps       %xmm5, %xmm2, %xmm2

.Lsweep4_done_axes:
    vcmpleps     %xmm1, %xmm0, %xmm0
    vandps       %xmm2, %xmm0, %xmm0
    vmovmskps    %xmm0, %eax

    leaq         .Lsweep_pop4(%rip), %rsi
    movzbl       (%rsi, %rax, 1), %edx
    addq         %rdx, %r15
    testq        %rbx, %rbx
    jz           .Lsweep4_adv
    leaq         .Lsweep_lut4(%rip), %rsi
    movl         (%rsi, %rax, 4), %edx
    movl         %edx, (%rbx)
    addq         $4, %rbx
.Lsweep4_adv:
    addq         $16, %rcx
    addq         $16, %r8
    addq         $16, %r9
    addq         $16, %r12
    addq         $16, %r13
    addq         $16, %r14
    subq         $4, %r10
    jz           .Lsweep_free_ret

.Lsweep_tail1:
    movl         36(%rsp), %r11d
.p2align 4
.Lsweep_t1_loop:
    vxorps       %xmm0, %xmm0, %xmm0
    vmovss       .Lsweep_one(%rip), %xmm1
    movl         $1, %eax

    vmovss       (%rcx), %xmm3
    vmovss       (%r12), %xmm4
    vmovss       12(%rsp), %xmm5
    vmovss       24(%rsp), %xmm6
    testb        $1, %r11b
    jz           .Lsweep1_x_static
    vmovss       0(%rsp), %xmm7
    vsubss       %xmm6, %xmm3, %xmm3
    vsubss       %xmm5, %xmm4, %xmm4
    vmulss       %xmm7, %xmm3, %xmm3
    vmulss       %xmm7, %xmm4, %xmm4
    vminss       %xmm4, %xmm3, %xmm5
    vmaxss       %xmm4, %xmm3, %xmm6
    vmaxss       %xmm0, %xmm5, %xmm0
    vminss       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep1_y
.Lsweep1_x_static:
    vucomiss     %xmm4, %xmm5
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss
    vucomiss     %xmm6, %xmm3
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss

.Lsweep1_y:
    vmovss       (%r8),  %xmm3
    vmovss       (%r13), %xmm4
    vmovss       16(%rsp), %xmm5
    vmovss       28(%rsp), %xmm6
    testb        $2, %r11b
    jz           .Lsweep1_y_static
    vmovss       4(%rsp), %xmm7
    vsubss       %xmm6, %xmm3, %xmm3
    vsubss       %xmm5, %xmm4, %xmm4
    vmulss       %xmm7, %xmm3, %xmm3
    vmulss       %xmm7, %xmm4, %xmm4
    vminss       %xmm4, %xmm3, %xmm5
    vmaxss       %xmm4, %xmm3, %xmm6
    vmaxss       %xmm0, %xmm5, %xmm0
    vminss       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep1_z
.Lsweep1_y_static:
    vucomiss     %xmm4, %xmm5
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss
    vucomiss     %xmm6, %xmm3
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss

.Lsweep1_z:
    vmovss       (%r9),  %xmm3
    vmovss       (%r14), %xmm4
    vmovss       20(%rsp), %xmm5
    vmovss       32(%rsp), %xmm6
    testb        $4, %r11b
    jz           .Lsweep1_z_static
    vmovss       8(%rsp), %xmm7
    vsubss       %xmm6, %xmm3, %xmm3
    vsubss       %xmm5, %xmm4, %xmm4
    vmulss       %xmm7, %xmm3, %xmm3
    vmulss       %xmm7, %xmm4, %xmm4
    vminss       %xmm4, %xmm3, %xmm5
    vmaxss       %xmm4, %xmm3, %xmm6
    vmaxss       %xmm0, %xmm5, %xmm0
    vminss       %xmm1, %xmm6, %xmm1
    jmp          .Lsweep1_cmp
.Lsweep1_z_static:
    vucomiss     %xmm4, %xmm5
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss
    vucomiss     %xmm6, %xmm3
    ja           .Lsweep1_miss
    jp           .Lsweep1_miss

.Lsweep1_cmp:
    vucomiss     %xmm1, %xmm0
    jbe          .Lsweep1_hit
.Lsweep1_miss:
    xorl         %eax, %eax
    jmp          .Lsweep1_store
.Lsweep1_hit:
    jp           .Lsweep1_miss
    incq         %r15
.Lsweep1_store:
    testq        %rbx, %rbx
    jz           .Lsweep1_adv
    movb         %al, (%rbx)
    incq         %rbx
.Lsweep1_adv:
    addq         $4, %rcx
    addq         $4, %r8
    addq         $4, %r9
    addq         $4, %r12
    addq         $4, %r13
    addq         $4, %r14
    decq         %r10
    jnz          .Lsweep_t1_loop

.Lsweep_free_ret:
    addq  $48, %rsp
.Lsweep_ret:
    movq  %r15, %rax
    popq  %r15
    popq  %r14
    popq  %r13
    popq  %r12
    popq  %rbx
    ret

.Lsweep_zero_all:
    testq %rbx, %rbx
    jz    .Lsweep_ret
.Lsweep_zero_loop:
    movb  $0, (%rbx)
    incq  %rbx
    decq  %r10
    jnz   .Lsweep_zero_loop
    jmp   .Lsweep_ret
.size kn_aabb_sweep_batch_avx2, .-kn_aabb_sweep_batch_avx2

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
