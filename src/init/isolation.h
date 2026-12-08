// Page-table isolation brought up at boot (docs/architecture/pti.md), where the CPU has Meltdown or pti=on asks.
#pragma once

#include "init/memory.h"

// Once memoryStartPages is done, before the IST stacks: the table programs' own tables copy, with the entry code, and
// address spaces given a second table each. Panics without memory. Nothing where this boot does not isolate.
void isolationStart(struct KernelMemory *memory);

// Once every core is woken: a new space's second table must hold its user page, the doorway and not a page more of the
// kernel. Panics otherwise.
void isolationCheck(struct KernelMemory *memory);
