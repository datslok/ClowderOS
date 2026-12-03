// A core idling, as Linux's __cpuidle functions: the halt lives in a section of its own (.cpuidle.text, between
// cpuidleTextStart and cpuidleTextEnd in src/arch/kernel.ld), so an NMI's RIP tells an idle core from a busy one, as
// Linux's cpu_in_idle. Kernel-only: the Windows tests have no such section.
#pragma once

#include <stdint.h>

// Idle until an interrupt: sti holds interrupts off for one more instruction, so none comes between a check made with
// them off and the hlt, and none is missed. Interrupts are off again on return. Not inlined, so the halt stays in the
// section.
void cpuWaitForInterrupt(void);

// Whether rip is in the idle section: a core halted there, or about to.
bool cpuInIdle(uintptr_t rip);
