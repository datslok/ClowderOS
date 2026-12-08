// The branch history overwritten at a system call (docs/architecture/speculation.md): newer Intel CPUs guess the
// kernel's jumps by the branches just taken, the program's among them (BHI). Intel's software sequence for CPUs without
// the bit that stops it, as Linux's clear_bhb_loop. And every guess dropped between two programs. Assembled into the
// Windows tests too, never run there.
#include "arch/asm.h"

    .text

// Five nested calls, each with five jumps taken: the calls keep the CPU from replaying the small loop from its loop
// buffer, which would leave the history as it was. Leaves rax and rcx 0 and every other register as it was. The .skips
// put both inner returns in a cache line's second half, where the ITS flaw does not reach, so they stay plain there.
FUNCTION clearBranchHistory
    pushq %rbp
    movq %rsp, %rbp
    movl $5, %ecx
    call 1f
    jmp 5f
    .balign 64, 0xcc
    .skip 32, 0xcc
1:
    call 2f
    RETURN
    .balign 64, 0xcc
    .skip 32, 0xcc
2:
    movl $5, %eax
3:
    jmp 4f
    nop
4:
    subl $1, %eax
    jnz 3b
    subl $1, %ecx
    jnz 1b
    RETURN
5:
    // Nothing after runs, even as a guess, until the loop is done.
    lfence
    popq %rbp
    RETURN
END clearBranchHistory

// archDropGuesses(command edi), between two programs (arch/safe_return.h).
FUNCTION archDropGuesses
    IBPB_BODY %edi
    RETURN
END archDropGuesses
