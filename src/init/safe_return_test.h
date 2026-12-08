// test-safe-return: an interrupt and then an NMI put at each of the safe return's two instructions, where the entries
// must finish the return themselves (arch/asm.h's FIX_SAFE_RETURN).
#pragma once

#include "arch/returns.h"

#include <stdint.h>

// On the boot core, interrupts off; stretch: where Zen 3 and 4's is mapped (arch/safe_return.h). Panics if a frame
// still points into the safe return, or if the form has none.
void safeReturnTest(enum ReturnForm form, uint64_t stretch);
