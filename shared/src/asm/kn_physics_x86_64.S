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

#endif /* __x86_64__ */

.section .note.GNU-stack,"",@progbits
