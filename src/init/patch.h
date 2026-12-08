// The kernel's code patched for this CPU at boot (arch/patch.h).
#pragma once

#include "arch/patch.h"
#include "arch/retpoline.h"
#include "arch/returns.h"
#include "boot/boot.h"
#include "lib/symbols.h"

#include <stdint.h>

struct KernelPatches {
    // A bit for each PATCH_*, but those that untrain returns, which follow returnForm.
    uint32_t features;
    // What each call and jump by pointer becomes.
    enum IndirectForm form;
    // They and the returns kept out of cache lines' first halves, against ITS.
    bool avoidFirstHalf;
    // What each return becomes.
    enum ReturnForm returnForm;
    // With RETURN_SAFE_ZEN4: where the safe return's stretch is mapped (arch/safe_return.h).
    uint64_t safeReturn;
};

// On the kernel's tables, the boot core alone, before any user code and before the direct map's view of the code is
// read-only. Panics on a bad row or a place not holding what it should after.
void patchKernelCode(const struct BootInfo *info, const struct KernelPatches *patches);

// What was patched in, logged. Apart from the patching: the screen tests need the early lines to fit.
void patchReport(const struct SymbolTable *symbols);
