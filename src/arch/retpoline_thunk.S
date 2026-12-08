// The retpoline (arch/retpoline.h): a jump to r11 made as a return. The CPU guesses a return from the calls it
// remembers, the last being the one here, so a wrong guess runs into int3, never where a program trained it to go.
// Linux's RETPOLINE macro. Assembled into the Windows tests too, which run it under archThreadStart.
#include "arch/asm.h"

    .text
    // Linux's RETPOLINE_THUNK_SIZE: the thunk within one cache line.
    .balign 32
FUNCTION __x86_indirect_thunk_r11
    call 1f
    int3
1:
    movq %r11, (%rsp)
    ret
    // A CPU running straight on past the return stops here.
    int3
END __x86_indirect_thunk_r11
