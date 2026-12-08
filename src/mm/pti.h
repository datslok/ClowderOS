// Page-table isolation against Meltdown (docs/architecture/pti.md): whether this boot needs it, as Linux decides.
#pragma once

#include "arch/cpu.h"
#include "log/log.h"
#include "settings/settings.h"

#include <stdint.h>

// What tells a CPU with Meltdown from one without: archCapabilities IA32_ARCH_CAPABILITIES, 0 where the CPU lacks it.
struct PtiCpu {
    enum CpuVendor vendor;
    unsigned family;
    unsigned model;
    uint64_t archCapabilities;
};

// Linux's X86_BUG_CPU_MELTDOWN: every CPU but AMD's and Hygon's, Intel's first Atoms, which do not speculate, and those
// saying RDCL_NO.
bool ptiCpuHasMeltdown(const struct PtiCpu *cpu);

// Linux's pti_check_boottime_disable: isolation on for a CPU with Meltdown, or as pti= and nopti say, with Linux's
// lines where they go against what the CPU needs.
bool ptiWanted(struct Log *log, const struct PtiCpu *cpu);

extern const struct SettingsTable ptiSettings;
