// Zen 1 and 2's returns (arch/zen2_return.h): the same bytes read in two ways. No alignment between the labels, as the
// distances are the trick.
#include "arch/asm.h"
#include "arch/zen2_return.h"

    .text

// From retbleedUntrain: test $0xcc, %bl, the ret and int3 its last two bytes. The CPU finds no branch where a program
// planted one and drops the guess. Back one byte in, the ret is guessed as a ret again; until then int3 stops a CPU
// running straight on.
    .balign 64, 0xcc
    .skip 64 - 1, 0xcc
FUNCTION retbleedUntrain
    .byte 0xf6
FUNCTION retbleedReturn
    ret
    int3
END retbleedReturn
    lfence
    jmp retbleedReturn
    int3
END retbleedUntrain

// From zen2Untrain: movabs into rax, the next 8 bytes its number. From zen2SafeReturn: the thunk's return address, the
// one the CPU guesses, dropped, and the return; changed, FIX_SAFE_RETURN (arch/asm.h) must follow.
    .balign 64, 0xcc
    .skip 64 - 2, 0xcc
FUNCTION zen2Untrain
    .byte 0x48, 0xb8
FUNCTION zen2SafeReturn
    leaq 8(%rsp), %rsp
    ret
    int3
    int3
END zen2SafeReturn
    lfence
    call zen2SafeReturn
    ud2
END zen2Untrain

    .balign 16, 0xcc
FUNCTION zen2ReturnThunk
    call zen2SafeReturn
    ud2
END zen2ReturnThunk
