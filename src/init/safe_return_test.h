// test-safe-return: an interrupt and then an NMI put at each of the safe return's two instructions, where the entries
// must finish the return themselves (arch/asm.h's FIX_SAFE_RETURN).
#pragma once

#include <stdint.h>

// On the boot core, interrupts off; stretch: where the safe return is mapped (arch/safe_return.h). Panics if a frame
// still points into it, or if there is none.
void safeReturnTest(uint64_t stretch);
