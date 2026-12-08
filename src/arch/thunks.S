// What the compiler branches to instead of calling by pointer or returning. Assembled into the Windows tests too, which
// run both: tests/switch_test.c.
#include "arch/asm.h"

    .text

// The retpoline (arch/retpoline.h): a jump to r11 made as a return. The CPU guesses a return from the calls it
// remembers, the last being the one here, so a wrong guess runs into int3, never where a program trained it to go.
// Linux's RETPOLINE macro: its return is rewritten with all the others, as Zen 3 needs a safe one here too.
    // Linux's RETPOLINE_THUNK_SIZE: the thunk within one cache line.
    .balign 32
FUNCTION __x86_indirect_thunk_r11
    call 1f
    int3
1:
    movq %r11, (%rsp)
    RETURN
END __x86_indirect_thunk_r11

// The return all others jump to until the boot rewrites them, and after it those ITS would reach (arch/returns.h): in
// a cache line's second half, as Linux's its_return_thunk.
    .balign 64, 0xcc
    .skip 32, 0xcc
FUNCTION __x86_return_thunk
    ret
    int3
END __x86_return_thunk
