// The kernel's code patched for this CPU at boot (arch/patch.h).
#pragma once

#include "arch/patch.h"
#include "arch/retpoline.h"
#include "boot/boot.h"

#include <stdint.h>

// features: a bit for each PATCH_*; form: what each call and jump by pointer becomes; avoidFirstHalf: they and the
// returns kept out of cache lines' first halves, against ITS. On the kernel's tables, the boot core alone, before any
// user code and before the direct map's view of the code is read-only. Panics on a bad row or a place not holding what
// it should after.
void patchKernelCode(const struct BootInfo *info, uint32_t features, enum IndirectForm form, bool avoidFirstHalf);

// What was patched in, logged. Apart from the patching: the screen tests need the early lines to fit.
void patchReport(void);
