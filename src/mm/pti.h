// Page-table isolation against Meltdown (docs/architecture/pti.md): whether this boot needs it, as Linux decides.
#pragma once

#include "log/log.h"
#include "settings/settings.h"

// Linux's pti_check_boottime_disable: isolation on for a CPU with Meltdown (arch/cpu_flaws.h), or as pti= and nopti
// say, with Linux's lines where they go against what the CPU needs. Auto is off where the kernel is not defended from
// programs (mitigations=off).
bool ptiWanted(struct Log *log, bool meltdown, bool kernelDefended);

extern const struct SettingsTable ptiSettings;
