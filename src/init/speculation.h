// The speculation defences at boot (docs/architecture/speculation.md): this CPU read, each defence chosen.
#pragma once

#include "arch/cpu_flaws.h"

#include <stdint.h>

// The boot core's, its features corrected. Once the exception table is set, as it tries an MSR the CPU may lack.
struct CpuIdentity speculationReadCpu(void);

// Chosen once page-table isolation is decided.
void speculationDecide(const struct CpuIdentity *cpu, bool isolated);

// The instructions the defences want patched in, a bit for each PATCH_* (arch/patch.h).
uint32_t speculationPatches(void);

// Linux's line for each flaw of this CPU. Apart from the choice: the screen tests need the early lines to fit.
void speculationReport(void);
