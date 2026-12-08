// Page-table isolation brought up at boot (docs/architecture/pti.md), where the CPU has Meltdown or pti=on asks.
#pragma once

#include "arch/cpu_flaws.h"
#include "init/memory.h"

// Once the settings are read, before memoryStart: whether this boot isolates, in memory, with Linux's lines.
void isolationDecide(struct KernelMemory *memory, const struct CpuIdentity *cpu);

// Once memoryStartPages is done, before the IST stacks: the table programs' own tables copy, with the entry code, and
// address spaces given a second table each. Panics without memory. Nothing where this boot does not isolate.
void isolationStart(struct KernelMemory *memory);

// Once every core is woken: a new space's second table must hold its user page, the doorway and not a page more of the
// kernel, and no page of the kernel's may be global. Panics otherwise.
void isolationCheck(struct KernelMemory *memory);
