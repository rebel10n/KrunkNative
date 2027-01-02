/*
 * kn_k2b2_x86_64.S: x86-64 AVX2/BMI2 kernels for the K2B2 compression codec.
 *
 * Exported symbols (System V AMD64 ABI):
 *   kn_k2b2_match_len_avx2(rdi=a, rsi=b, rdx=max_len) -> rax
 *   kn_k2b2_match_len_back_avx2(rdi=a, rsi=b, rdx=max_back) -> rax
 *   kn_k2b2_crc32_s8_x86_64(edi=init, rsi=buf, rdx=len, rcx=tables8x256) -> eax
 *   kn_k2b2_tans4_encode_bmi2(rdi=tbl, rsi=in, rdx=in_len, rcx=out, r8=out_cap) -> rax
 *   kn_k2b2_tans4_decode_bmi2(rdi=tbl, rsi=in, rdx=in_len, rcx=out, r8=out_len) -> eax
 *
 * Layout of kn_k2b2_tans_enc_table_t (must match shared/include/kn_k2b2.h):
 *   +0x0000: uint16_t freq[256]      (512 B)
 *   +0x0200: uint16_t state_tbl[1024](2048 B)
 *   +0x0a00: uint16_t sym_start[256] (512 B)
 *   +0x0c00: uint8_t  sym_nb[256]    (256 B)
 *   +0x0d00: uint32_t sym_delta[256] (1024 B)
 *
 * Layout of kn_k2b2_tans_dec_table_t:
 *   +0x0000: 1024 x { uint16_t next_base; uint8_t sym; uint8_t nb_bits; } (4096 B)
 */

    .text

/* --------------------------------------------------------------------------
 * size_t kn_k2b2_match_len_avx2(const uint8_t *a, const uint8_t *b, size_t max_len)
 *
 * Scans forward in 32-byte AVX2 chunks (vpcmpeqb + vpmovmskb + notl + tzcntl),
 * followed by 8-byte XOR+tzcnt and 1-byte tail. Zero stack usage.
 * -------------------------------------------------------------------------- */
    .globl kn_k2b2_match_len_avx2
    .type kn_k2b2_match_len_avx2, @function
    .p2align 4
kn_k2b2_match_len_avx2:
    xorq    %rax, %rax
    testq   %rdx, %rdx
    jz      .Lml_done

.Lml_loop32:
    cmpq    $32, %rdx
    jb      .Lml_tail8
    vmovdqu (%rdi,%rax), %ymm0
    vpcmpeqb (%rsi,%rax), %ymm0, %ymm0
    vpmovmskb %ymm0, %r8d
    notl    %r8d
    testl   %r8d, %r8d
    jnz     .Lml_found32
    addq    $32, %rax
    subq    $32, %rdx
    jmp     .Lml_loop32

.Lml_found32:
    tzcntl  %r8d, %r8d
    addq    %r8, %rax
    vzeroupper
    ret

.Lml_tail8:
    vzeroupper
    cmpq    $8, %rdx
    jb      .Lml_tail1
    movq    (%rdi,%rax), %r8
    xorq    (%rsi,%rax), %r8
    testq   %r8, %r8
    jnz     .Lml_found8
    addq    $8, %rax
    subq    $8, %rdx
    cmpq    $8, %rdx
    jae     .Lml_tail8

.Lml_tail1:
    testq   %rdx, %rdx
    jz      .Lml_done
    movzbl  (%rdi,%rax), %r8d
    movzbl  (%rsi,%rax), %r9d
    cmpl    %r9d, %r8d
    jne     .Lml_done
    incq    %rax
    decq    %rdx
    jmp     .Lml_tail1

.Lml_found8:
    tzcntq  %r8, %r8
    shrq    $3, %r8
    addq    %r8, %rax
    ret

.Lml_done:
    ret
    .size kn_k2b2_match_len_avx2, .-kn_k2b2_match_len_avx2


/* --------------------------------------------------------------------------
 * size_t kn_k2b2_match_len_back_avx2(const uint8_t *a, const uint8_t *b, size_t max_back)
 *
 * Counts matching bytes strictly BEFORE a and b: a[-1]==b[-1], a[-2]==b[-2], ...
 * up to max_back bytes. Used to extend long-range rolling-hash anchors backward.
 * -------------------------------------------------------------------------- */
    .globl kn_k2b2_match_len_back_avx2
    .type kn_k2b2_match_len_back_avx2, @function
    .p2align 4
kn_k2b2_match_len_back_avx2:
    xorq    %rax, %rax
    testq   %rdx, %rdx
    jz      .Lmlb_done

.Lmlb_loop32:
    cmpq    $32, %rdx
    jb      .Lmlb_tail1
    subq    $32, %rdi
    subq    $32, %rsi
    vmovdqu (%rdi), %ymm0
    vpcmpeqb (%rsi), %ymm0, %ymm0
    vpmovmskb %ymm0, %r8d
    notl    %r8d
    testl   %r8d, %r8d
    jnz     .Lmlb_found32
    addq    $32, %rax
    subq    $32, %rdx
    jmp     .Lmlb_loop32

.Lmlb_found32:
    lzcntl  %r8d, %r8d
    addq    %r8, %rax
    vzeroupper
    ret

.Lmlb_tail1:
    vzeroupper
.Lmlb_byte:
    testq   %rdx, %rdx
    jz      .Lmlb_done
    decq    %rdi
    decq    %rsi
    movzbl  (%rdi), %r8d
    movzbl  (%rsi), %r9d
    cmpl    %r9d, %r8d
    jne     .Lmlb_done
    incq    %rax
    decq    %rdx
    jmp     .Lmlb_byte

.Lmlb_done:
    ret
    .size kn_k2b2_match_len_back_avx2, .-kn_k2b2_match_len_back_avx2


/* --------------------------------------------------------------------------
 * uint32_t kn_k2b2_crc32_s8_x86_64(uint32_t init, const uint8_t *buf,
 *                                  size_t len, const uint32_t tables[8][256])
 *
 * Slicing-by-8 IEEE 802.3 CRC-32 (0xEDB88320).
 * Caller passes standard CRC state (pass ~crc_in, returns ~crc_out if desired;
 * here it accepts raw crc register value and returns updated raw crc value).
 * -------------------------------------------------------------------------- */
    .globl kn_k2b2_crc32_s8_x86_64
    .type kn_k2b2_crc32_s8_x86_64, @function
    .p2align 4
kn_k2b2_crc32_s8_x86_64:
    movl    %edi, %eax
    notl    %eax
    testq   %rdx, %rdx
    jz      .Lcrc_done

.Lcrc_loop8:
    cmpq    $8, %rdx
    jb      .Lcrc_tail
    xorl    (%rsi), %eax
    movl    4(%rsi), %r8d

    movzbl  %al, %r9d
    movl    7168(%rcx,%r9,4), %r10d
    movl    %eax, %r9d
    shrl    $8, %r9d
    movzbl  %r9b, %r9d
    xorl    6144(%rcx,%r9,4), %r10d
    movl    %eax, %r9d
    shrl    $16, %r9d
    movzbl  %r9b, %r11d
    xorl    5120(%rcx,%r11,4), %r10d
    shrl    $8, %r9d
    xorl    4096(%rcx,%r9,4), %r10d

    movzbl  %r8b, %r9d
    xorl    3072(%rcx,%r9,4), %r10d
    movl    %r8d, %r9d
    shrl    $8, %r9d
    movzbl  %r9b, %r11d
    xorl    2048(%rcx,%r11,4), %r10d
    shrl    $8, %r9d
    movzbl  %r9b, %r11d
    xorl    1024(%rcx,%r11,4), %r10d
    shrl    $8, %r9d
    xorl    (%rcx,%r9,4), %r10d

    movl    %r10d, %eax
    addq    $8, %rsi
    subq    $8, %rdx
    jmp     .Lcrc_loop8

.Lcrc_tail:
    testq   %rdx, %rdx
    jz      .Lcrc_done
    movzbl  (%rsi), %r8d
    xorl    %eax, %r8d
    movzbl  %r8b, %r8d
    shrl    $8, %eax
    xorl    (%rcx,%r8,4), %eax
    incq    %rsi
    decq    %rdx
    jmp     .Lcrc_tail

.Lcrc_done:
    notl    %eax
    ret
    .size kn_k2b2_crc32_s8_x86_64, .-kn_k2b2_crc32_s8_x86_64


/* --------------------------------------------------------------------------
 * size_t kn_k2b2_tans4_encode_bmi2(const kn_k2b2_tans_enc_table_t *tbl,
 *                                  const uint8_t *in, size_t in_len,
 *                                  uint8_t *out, size_t out_cap)
 *
 * Encodes in[0..in_len) using 4-way interleaved 10-bit tANS (states in
 * [1024, 2047]). Writes stream FORWARD into out[0..out_cap) as:
 *   - 4 final states packed as 4 x uint16_le (8 bytes) at the end of payload
 *   - forward bit-packed stream preceding those 8 bytes
 *
 * Exact encoding order matches scalar reference:
 *   Initialize states s0=s1=s2=s3 = 1024.
 *   Iterate i from in_len-1 down to 0, lane = i & 3:
 *     nb = tbl->sym_nb[sym]
 *     if (state >= tbl->sym_delta[sym]) nb++
 *     emit low `nb` bits of `state` to bitstream (LSB-first)
 *     state = tbl->state_tbl[tbl->sym_start[sym] + (state >> nb)]
 *   (Note: state_tbl values are in [1024, 2047].)
 *   Wait: when nb=0, emit 0 bits and index sym_start[sym] + state.
 *   After loop, flush remaining bits (up to 7 bits) and append 4 x uint16_le states
 *   (s0, s1, s2, s3) so decoder reads states then pops bits LIFO from the end!
 *
 * Returns total bytes written (or 0 on overflow).
 * -------------------------------------------------------------------------- */
    .globl kn_k2b2_tans4_encode_bmi2
    .type kn_k2b2_tans4_encode_bmi2, @function
    .p2align 4
kn_k2b2_tans4_encode_bmi2:
    pushq   %rbp
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r14
    pushq   %r15
    subq    $40, %rsp

    /* Need at least 9 bytes (1 byte bitbuf margin + 8 bytes 4x u16 states). */
    cmpq    $9, %r8
    jb      .Lte_fail

    /* Reserve 8 bytes at end for final states? No, we write bytes forward
     * from out[0..out_cap-8], then append 8-byte final state trailer after! */
    subq    $8, %r8
    movq    %rcx, (%rsp)        /* out base */
    movq    %r8, 8(%rsp)        /* max bit-bytes */
    movq    %rdx, 16(%rsp)      /* in_len */

    /* States in 4 stack slots? Keep s0=r9d, s1=r10d, s2=r11d, s3=r12d.
     * bit_buf=r13, bit_cnt=r14d, out_ptr=r15, out_end=rcx+r8. */
    movl    $1024, %r9d
    movl    $1024, %r10d
    movl    $1024, %r11d
    movl    $1024, %r12d
    xorq    %r13, %r13          /* bit_buf */
    xorl    %r14d, %r14d        /* bit_cnt */
    movq    %rcx, %r15          /* out_ptr */
    leaq    (%rcx,%r8), %rbx    /* out_limit */

    /* Process backward from i = in_len - 1 down to 0. */
    movq    %rdx, %rbp          /* i_plus_1 = in_len */
    testq   %rbp, %rbp
    jz      .Lte_flush

    /* Fast aligned 4-symbol unrolled loop when i_plus_1 >= 4 and (i_plus_1 & 3) == 0.
     * First handle tail symbols so (rbp & 3) == 0. */
.Lte_head_tail:
    testq   $3, %rbp
    jz      .Lte_loop4_check
    decq    %rbp
    movzbl  (%rsi,%rbp), %eax   /* sym */
    movl    %ebp, %ecx
    andl    $3, %ecx            /* lane 0..3 */

    /* Load lane state into edx */
    cmpl    $1, %ecx
    je      .Lte_ht_s1
    cmpl    $2, %ecx
    je      .Lte_ht_s2
    cmpl    $3, %ecx
    je      .Lte_ht_s3
    movl    %r9d, %edx
    jmp     .Lte_ht_do
.Lte_ht_s1:
    movl    %r10d, %edx
    jmp     .Lte_ht_do
.Lte_ht_s2:
    movl    %r11d, %edx
    jmp     .Lte_ht_do
.Lte_ht_s3:
    movl    %r12d, %edx

.Lte_ht_do:
    /* nb = tbl->sym_nb[sym]; if (edx >= tbl->sym_delta[sym]) nb++; */
    movzbl  0x0c00(%rdi,%rax), %r8d
    cmpl    0x0d00(%rdi,%rax,4), %edx
    sbbl    $-1, %r8d           /* if CF=0 (edx >= delta), subtract -1 => +1 */

    /* Extract low nb bits via BMI2 bzhi and shift into bit_buf */
    bzhil   %r8d, %edx, %ecx
    shlxq   %r14, %rcx, %rcx
    orq     %rcx, %r13
    addl    %r8d, %r14d

    /* Next state = state_tbl[sym_start[sym] + (edx >> nb)] */
    shrxq   %r8, %rdx, %rdx
    movswl  0x0a00(%rdi,%rax,2), %ecx
    addl    %edx, %ecx
    movzwl  0x0200(%rdi,%rcx,2), %edx

    /* Store back into lane */
    movl    %ebp, %ecx
    andl    $3, %ecx
    cmpl    $1, %ecx
    je      .Lte_ht_w1
    cmpl    $2, %ecx
    je      .Lte_ht_w2
    cmpl    $3, %ecx
    je      .Lte_ht_w3
    movl    %edx, %r9d
    jmp     .Lte_ht_flush
.Lte_ht_w1:
    movl    %edx, %r10d
    jmp     .Lte_ht_flush
.Lte_ht_w2:
    movl    %edx, %r11d
    jmp     .Lte_ht_flush
.Lte_ht_w3:
    movl    %edx, %r12d

.Lte_ht_flush:
    cmpl    $32, %r14d
    jb      .Lte_head_tail
    leaq    4(%r15), %rax
    cmpq    %rbx, %rax
    ja      .Lte_fail
    movl    %r13d, (%r15)
    addq    $4, %r15
    shrq    $32, %r13
    subl    $32, %r14d
    jmp     .Lte_head_tail

.Lte_loop4_check:
    testq   %rbp, %rbp
    jz      .Lte_flush

    .p2align 4
.Lte_loop4:
    /* Branchless 4-lane backward encode: rbp-1 (lane 3), rbp-2 (2), rbp-3 (1), rbp-4 (0). */
    subq    $4, %rbp

    /* Check output room for up to 8 bytes (max 4 * 10 = 40 bits emitted). */
    leaq    8(%r15), %rax
    cmpq    %rbx, %rax
    ja      .Lte_fail

    /* Lane 3: sym = in[rbp+3], state = r12d */
    movzbl  3(%rsi,%rbp), %eax
    movzbl  0x0c00(%rdi,%rax), %r8d
    cmpl    0x0d00(%rdi,%rax,4), %r12d
    sbbl    $-1, %r8d
    bzhil   %r8d, %r12d, %ecx
    shlxq   %r14, %rcx, %rcx
    orq     %rcx, %r13
    addl    %r8d, %r14d
    shrxl   %r8d, %r12d, %r12d
    movswl  0x0a00(%rdi,%rax,2), %ecx
    addl    %r12d, %ecx
    movzwl  0x0200(%rdi,%rcx,2), %r12d

    /* Lane 2: sym = in[rbp+2], state = r11d */
    movzbl  2(%rsi,%rbp), %eax
    movzbl  0x0c00(%rdi,%rax), %r8d
    cmpl    0x0d00(%rdi,%rax,4), %r11d
    sbbl    $-1, %r8d
    bzhil   %r8d, %r11d, %ecx
    shlxq   %r14, %rcx, %rcx
    orq     %rcx, %r13
    addl    %r8d, %r14d
    shrxl   %r8d, %r11d, %r11d
    movswl  0x0a00(%rdi,%rax,2), %ecx
    addl    %r11d, %ecx
    movzwl  0x0200(%rdi,%rcx,2), %r11d

    /* Flush 32 bits branchlessly when bit_cnt >= 32 */
    movl    %r14d, %eax
    shrl    $5, %eax            /* 0 or 1 (max bits here < 52) */
    movl    %r13d, (%r15)
    leaq    (%r15,%rax,4), %r15
    movl    %eax, %ecx
    shll    $5, %ecx            /* 0 or 32 */
    shrxq   %rcx, %r13, %r13
    subl    %ecx, %r14d

    /* Lane 1: sym = in[rbp+1], state = r10d */
    movzbl  1(%rsi,%rbp), %eax
    movzbl  0x0c00(%rdi,%rax), %r8d
    cmpl    0x0d00(%rdi,%rax,4), %r10d
    sbbl    $-1, %r8d
    bzhil   %r8d, %r10d, %ecx
    shlxq   %r14, %rcx, %rcx
    orq     %rcx, %r13
    addl    %r8d, %r14d
    shrxl   %r8d, %r10d, %r10d
    movswl  0x0a00(%rdi,%rax,2), %ecx
    addl    %r10d, %ecx
    movzwl  0x0200(%rdi,%rcx,2), %r10d

    /* Lane 0: sym = in[rbp+0], state = r9d */
    movzbl  (%rsi,%rbp), %eax
    movzbl  0x0c00(%rdi,%rax), %r8d
    cmpl    0x0d00(%rdi,%rax,4), %r9d
    sbbl    $-1, %r8d
    bzhil   %r8d, %r9d, %ecx
    shlxq   %r14, %rcx, %rcx
    orq     %rcx, %r13
    addl    %r8d, %r14d
    shrxl   %r8d, %r9d, %r9d
    movswl  0x0a00(%rdi,%rax,2), %ecx
    addl    %r9d, %ecx
    movzwl  0x0200(%rdi,%rcx,2), %r9d

    /* Flush 32 bits branchlessly when bit_cnt >= 32 */
    movl    %r14d, %eax
    shrl    $5, %eax
    movl    %r13d, (%r15)
    leaq    (%r15,%rax,4), %r15
    movl    %eax, %ecx
    shll    $5, %ecx
    shrxq   %rcx, %r13, %r13
    subl    %ecx, %r14d

    testq   %rbp, %rbp
    jnz     .Lte_loop4

.Lte_flush:
    /* Write remaining whole/partial bytes from bit_buf (LSB-first). */
    testl   %r14d, %r14d
    jz      .Lte_write_states
    cmpq    %rbx, %r15
    jae     .Lte_fail
    movb    %r13b, (%r15)
    incq    %r15
    shrq    $8, %r13
    subl    $8, %r14d
    jg      .Lte_flush

.Lte_write_states:
    /* Write final bit_cnt_rem byte? No: encoder wrote LSB-first whole bytes +
     * partial final byte padded with 0 in upper bits, wait: decoder needs exact
     * total bits or we write a 1-byte bit_rem (bits valid in last byte: 1..8)
     * plus 4 x uint16_le states (total 9-byte trailer? Wait: let's encode with
     * exact marker or store bit_rem in top 4 bits of final state!).
     *
     * States are strictly in [1024, 2047] (11 bits -> 0x0400..0x07FF), so each
     * uint16_t has 5 unused top bits! Store (bit_cnt_mod8) in top 4 bits of s0!
     * That keeps trailer strictly 8 bytes with zero extra overhead! */
    /* Recompute exact final valid bits in last written byte:
     * Actually we looped subl $8, %r14d until <= 0, so valid_bits = r14d + 8
     * (in 1..8). Wait: if original r14d was 0, valid_bits = 0! Handle cleanly: */
    movl    %r14d, %eax
    testl   %eax, %eax
    jge     .Lte_rem_ok
    addl    $8, %eax            /* now in 1..7 */
    jmp     .Lte_rem_pack
.Lte_rem_ok:
    /* Wait: if orig r14d was 0 -> jumped straight here with eax==0 (means 0 partial bits).
     * If orig r14d was 8 -> subtracted 8 -> eax==0 (means 8 full bits, equivalent to 0 partial!). */
    xorl    %eax, %eax
.Lte_rem_pack:
    shll    $12, %eax
    orl     %eax, %r9d
    movw    %r9w, (%r15)
    movw    %r10w, 2(%r15)
    movw    %r11w, 4(%r15)
    movw    %r12w, 6(%r15)
    addq    $8, %r15

    movq    %r15, %rax
    subq    (%rsp), %rax
    addq    $40, %rsp
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret

.Lte_fail:
    xorq    %rax, %rax
    addq    $40, %rsp
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret
    .size kn_k2b2_tans4_encode_bmi2, .-kn_k2b2_tans4_encode_bmi2


/* --------------------------------------------------------------------------
 * int kn_k2b2_tans4_decode_bmi2(const kn_k2b2_tans_dec_table_t *tbl,
 *                               const uint8_t *in, size_t in_len,
 *                               uint8_t *out, size_t out_len)
 *
 * Exact inverse of kn_k2b2_tans4_encode_bmi2.
 * Reads 8-byte trailer (s0|rem<<12, s1, s2, s3), verifies all states in
 * [1024, 2047], then consumes bitstream backward LIFO using a 64-bit MSB-first
 * bit reservoir (4 symbols per iteration in main loop, BMI2 bzhi + shlx).
 *
 * Returns 0 on success, -3 on malformed stream.
 * -------------------------------------------------------------------------- */
    .globl kn_k2b2_tans4_decode_bmi2
    .type kn_k2b2_tans4_decode_bmi2, @function
    .p2align 4
kn_k2b2_tans4_decode_bmi2:
    pushq   %rbp
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r14
    pushq   %r15

    cmpq    $8, %rdx
    jb      .Ltd_err

    /* Parse trailer at in + in_len - 8 */
    leaq    -8(%rsi,%rdx), %rax
    movzwl  (%rax), %r9d        /* s0 | (rem << 12) */
    movzwl  2(%rax), %r10d      /* s1 */
    movzwl  4(%rax), %r11d      /* s2 */
    movzwl  6(%rax), %r12d      /* s3 */

    movl    %r9d, %r14d
    shrl    $12, %r14d          /* rem in 0..7 */
    andl    $0x0FFF, %r9d

    /* Validate states in [1024, 2047] */
    subl    $1024, %r9d
    cmpl    $1024, %r9d
    jae     .Ltd_err
    subl    $1024, %r10d
    cmpl    $1024, %r10d
    jae     .Ltd_err
    subl    $1024, %r11d
    cmpl    $1024, %r11d
    jae     .Ltd_err
    subl    $1024, %r12d
    cmpl    $1024, %r12d
    jae     .Ltd_err

    /* Bitstream occupies [rsi .. ptr), where ptr = in + in_len - 8 */
    movq    %rax, %r15          /* ptr (one past last byte) */
    xorq    %r13, %r13          /* bit_buf (bits aligned to MSB? No, LSB-top!) */
    /* Maintain bit_buf holding `bit_cnt` unread bits in the LOW `bit_cnt` positions,
     * with the MOST recently written bit (next to pop) at bit position (bit_cnt - 1)! */
    testl   %r14d, %r14d
    jz      .Ltd_rem_zero
    cmpq    %rsi, %r15
    jbe     .Ltd_err
    decq    %r15
    movzbl  (%r15), %r13d       /* partial byte: top `rem`? Wait: encoder wrote bits LSB-first */
    /* Encoder packed bits LSB-first: oldest bit at bit 0, newest bit at bit (rem-1).
     * So in the partial byte, valid bits are already at positions [0 .. rem-1]! */
    bzhil   %r14d, %r13d, %r13d
    jmp     .Ltd_refill_init
.Ltd_rem_zero:
    xorl    %r14d, %r14d

.Ltd_refill_init:
    /* Refill up to 56 bits from ptr backwards. */
.Ltd_ri_loop:
    cmpl    $56, %r14d
    jae     .Ltd_ri_done
    cmpq    %rsi, %r15
    jbe     .Ltd_ri_done
    decq    %r15
    movzbl  (%r15), %eax
    shlq    $8, %r13
    orq     %rax, %r13
    addl    $8, %r14d
    jmp     .Ltd_ri_loop
.Ltd_ri_done:

    /* Main 4-symbol unrolled decode loop (forward i = 0, 1, 2, 3, ...). */
    xorq    %rbp, %rbp          /* i */
    movq    %r8, %rbx           /* out_len */

    .p2align 4
.Ltd_loop4:
    leaq    4(%rbp), %rax
    cmpq    %rbx, %rax
    ja      .Ltd_tail

    /* Refill >= 40 bits before decoding 4 symbols: fast 32-bit bswap when >= 4 B remain. */
    cmpl    $40, %r14d
    jae     .Ltd_have_bits
    leaq    4(%rsi), %rax
    cmpq    %rax, %r15
    jb      .Ltd_rf
    cmpl    $31, %r14d
    ja      .Ltd_rf
    subq    $4, %r15
    movl    (%r15), %eax        /* LE: [B3<<24 | B2<<16 | B1<<8 | B0], newest at MSB */
    shlq    $32, %r13
    orq     %rax, %r13
    addl    $32, %r14d
    cmpl    $40, %r14d
    jae     .Ltd_have_bits
    /* Fast byte refill */
.Ltd_rf:
    cmpq    %rsi, %r15
    jbe     .Ltd_have_bits
    decq    %r15
    movzbl  (%r15), %eax
    shlq    $8, %r13
    orq     %rax, %r13
    addl    $8, %r14d
    cmpl    $56, %r14d
    jb      .Ltd_rf

.Ltd_have_bits:
    /* Lane 0: entry = tbl[r9] */
    movl    (%rdi,%r9,4), %eax  /* [next_base:16 | sym:8 | nb:8] */
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, (%rcx,%rbp)    /* out[i+0] = sym */
    shrl    $24, %eax           /* nb */
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d    /* bits */
    movzwl  (%rdi,%r9,4), %r9d
    addl    %r8d, %r9d          /* new state (0..1023) */

    /* Lane 1: entry = tbl[r10] */
    movl    (%rdi,%r10,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, 1(%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r10,4), %r10d
    addl    %r8d, %r10d

    /* Lane 2: entry = tbl[r11] */
    movl    (%rdi,%r11,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, 2(%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r11,4), %r11d
    addl    %r8d, %r11d

    /* Lane 3: entry = tbl[r12] */
    movl    (%rdi,%r12,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, 3(%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r12,4), %r12d
    addl    %r8d, %r12d

    addq    $4, %rbp
    jmp     .Ltd_loop4

.Ltd_tail:
    cmpq    %rbx, %rbp
    jae     .Ltd_ok

    /* Refill before tail symbol */
.Ltd_trf:
    cmpl    $16, %r14d
    jae     .Ltd_tdo
    cmpq    %rsi, %r15
    jbe     .Ltd_tdo
    decq    %r15
    movzbl  (%r15), %eax
    shlq    $8, %r13
    orq     %rax, %r13
    addl    $8, %r14d
    jmp     .Ltd_trf

.Ltd_tdo:
    movl    %ebp, %eax
    andl    $3, %eax
    cmpl    $1, %eax
    je      .Ltd_t1
    cmpl    $2, %eax
    je      .Ltd_t2
    movl    (%rdi,%r9,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, (%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r9,4), %r9d
    addl    %r8d, %r9d
    incq    %rbp
    jmp     .Ltd_tail

.Ltd_t1:
    movl    (%rdi,%r10,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, (%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r10,4), %r10d
    addl    %r8d, %r10d
    incq    %rbp
    jmp     .Ltd_tail

.Ltd_t2:
    movl    (%rdi,%r11,4), %eax
    movl    %eax, %edx
    shrl    $16, %edx
    movb    %dl, (%rcx,%rbp)
    shrl    $24, %eax
    subl    %eax, %r14d
    js      .Ltd_err
    shrxq   %r14, %r13, %r8
    bzhil   %eax, %r8d, %r8d
    movzwl  (%rdi,%r11,4), %r11d
    addl    %r8d, %r11d
    incq    %rbp
    jmp     .Ltd_tail

.Ltd_ok:
    xorl    %eax, %eax
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret

.Ltd_err:
    movl    $-3, %eax
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret
    .size kn_k2b2_tans4_decode_bmi2, .-kn_k2b2_tans4_decode_bmi2

    .section .note.GNU-stack,"",@progbits
