// A core idling, as Linux's __cpuidle functions: the halt lives in a section of its own (.cpuidle.text, between
// cpuidleTextStart and cpuidleTextEnd in src/arch/kernel.ld), so an NMI's RIP tells an idle core from a busy one, as
// Linux's cpu_in_idle. Kernel-only: the Windows tests have no such section.
#pragma once

#include <stdint.h>

// Idle until an interrupt: sti holds interrupts off for one more instruction, so none comes between a check made with
// them off and the hlt, and none is missed. Interrupts are off again on return. Not inlined, so the halt stays in the
// section.
void cpuWaitForInterrupt(void);

// Linux's cpu_buf_idle_clear: VERW before the halt, as a core's other thread takes over the halted one's share of its
// buffers. Set by the boot (init/speculation.c), read-only after init. Tested, not patched in: nothing beside a halt.
extern bool cpuIdleClearsBuffers;

// Whether rip is in the idle section: a core halted there, or about to.
bool cpuInIdle(uintptr_t rip);
