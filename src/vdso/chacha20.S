// vdso/chacha20.h's two blocks at once, in SSE2, which every x86-64 CPU has. A block's 16 words are 4 rows of 4, a
// register each, so one instruction does a step of all 4 quarter rounds (RFC 8439, section 2.3). Two blocks, as a refill
// of the generator is two: the second fills the cycles the first's chain of steps leaves idle.
//
// Block one in xmm0-3, block two in xmm4-7, xmm8-9 scratch; xmm10-11 the key's rows, xmm12-13 each block's counter row,
// xmm14 the constants' row, xmm15 what the counters grow by.

// Each word of row rotated left by bits.
.macro ROTATE row, scratch, bits
    movdqa \row, \scratch
    pslld $\bits, \row
    psrld $(32 - \bits), \scratch
    por \scratch, \row
.endm

// By 16: the halves of each word changed over.
.macro ROTATE_16 row
    pshuflw $0xb1, \row, \row
    pshufhw $0xb1, \row, \row
.endm

// The quarter round's step on both blocks: sum += addend, then row = row ^ sum, which the rotation after it turns.
.macro MIX sum, addend, row, sum2, addend2, row2
    paddd \addend, \sum
    paddd \addend2, \sum2
    pxor \sum, \row
    pxor \sum2, \row2
.endm

.macro QUARTER_ROUNDS
    MIX %xmm0, %xmm1, %xmm3, %xmm4, %xmm5, %xmm7
    ROTATE_16 %xmm3
    ROTATE_16 %xmm7
    MIX %xmm2, %xmm3, %xmm1, %xmm6, %xmm7, %xmm5
    ROTATE %xmm1, %xmm8, 12
    ROTATE %xmm5, %xmm9, 12
    MIX %xmm0, %xmm1, %xmm3, %xmm4, %xmm5, %xmm7
    ROTATE %xmm3, %xmm8, 8
    ROTATE %xmm7, %xmm9, 8
    MIX %xmm2, %xmm3, %xmm1, %xmm6, %xmm7, %xmm5
    ROTATE %xmm1, %xmm8, 7
    ROTATE %xmm5, %xmm9, 7
.endm

// Rows 1 to 3 turned by the words given, so the diagonals stand in columns, or back.
.macro TURN_ROWS first, second, third
    pshufd $\first, %xmm1, %xmm1
    pshufd $\first, %xmm5, %xmm5
    pshufd $\second, %xmm2, %xmm2
    pshufd $\second, %xmm6, %xmm6
    pshufd $\third, %xmm3, %xmm3
    pshufd $\third, %xmm7, %xmm7
.endm

    .text
    .balign 16
    .globl vdsoChacha20Pairs
#ifdef __ELF__
    .type vdsoChacha20Pairs, @function
    .hidden vdsoChacha20Pairs
    .cfi_startproc
#endif
vdsoChacha20Pairs:
    // "expand 32-byte k", from immediates: nothing to load.
    movabsq $0x3320646e61707865, %rax
    movq %rax, %xmm14
    movabsq $0x6b20657479622d32, %rax
    movq %rax, %xmm8
    punpcklqdq %xmm8, %xmm14
    movdqu (%rsi), %xmm10
    movdqu 16(%rsi), %xmm11
    movq (%rdx), %xmm12
    movl $1, %eax
    movq %rax, %xmm15
    movdqa %xmm12, %xmm13
    paddq %xmm15, %xmm13
    paddq %xmm15, %xmm15
1:
    movdqa %xmm14, %xmm0
    movdqa %xmm10, %xmm1
    movdqa %xmm11, %xmm2
    movdqa %xmm12, %xmm3
    movdqa %xmm14, %xmm4
    movdqa %xmm10, %xmm5
    movdqa %xmm11, %xmm6
    movdqa %xmm13, %xmm7
    movl $10, %eax
2:
    QUARTER_ROUNDS
    TURN_ROWS 0x39, 0x4e, 0x93
    QUARTER_ROUNDS
    TURN_ROWS 0x93, 0x4e, 0x39
    decl %eax
    jnz 2b
    paddd %xmm14, %xmm0
    paddd %xmm10, %xmm1
    paddd %xmm11, %xmm2
    paddd %xmm12, %xmm3
    paddd %xmm14, %xmm4
    paddd %xmm10, %xmm5
    paddd %xmm11, %xmm6
    paddd %xmm13, %xmm7
    movdqu %xmm0, (%rdi)
    movdqu %xmm1, 16(%rdi)
    movdqu %xmm2, 32(%rdi)
    movdqu %xmm3, 48(%rdi)
    movdqu %xmm4, 64(%rdi)
    movdqu %xmm5, 80(%rdi)
    movdqu %xmm6, 96(%rdi)
    movdqu %xmm7, 112(%rdi)
    paddq %xmm15, %xmm12
    paddq %xmm15, %xmm13
    addq $128, %rdi
    decq %rcx
    jnz 1b
    movq %xmm12, (%rdx)
    .irp register, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11
    pxor %xmm\register, %xmm\register
    .endr
    ret
#ifdef __ELF__
    .cfi_endproc
    .size vdsoChacha20Pairs, . - vdsoChacha20Pairs
#endif
