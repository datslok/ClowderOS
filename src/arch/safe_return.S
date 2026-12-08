// The safe return's page (arch/safe_return.h). Not code in the image, so only its own two mappings can run it.
#include "arch/safe_return.h"

#ifdef __ELF__
    .section .safe_return, "a", @progbits
#else
    .section .safe_return, "dr"
#endif
    .balign 4096, 0xcc
    .globl safeReturnPage
safeReturnPage:
    // As long as the safe return's lea, so the jump's place in the predictor is the ret's. The jump is to the other
    // mapping.
    .byte 0x66, 0x90
    lfence
    {disp32} jmp .Lthunk + SAFE_RETURN_SECOND_PAGE
    .skip SAFE_RETURN_AT - SAFE_RETURN_SECOND_PAGE - (. - safeReturnPage), 0xcc
    // Drops the thunk's return address, the one the CPU guesses; changed, FIX_SAFE_RETURN (arch/asm.h) must follow.
    .globl safeReturnSequence
safeReturnSequence:
    leaq 8(%rsp), %rsp
    ret
    int3
    .globl safeReturnThunk
safeReturnThunk:
.Lthunk:
    call safeReturnSequence
    ud2
    .balign 4096, 0xcc
