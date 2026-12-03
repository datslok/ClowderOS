// The kernel's trampoline: its pages taken and its table built once, kept for every wake (smp/trampoline.h).
#pragma once

#include "boot/boot.h"
#include "mm/page_table.h"

#include <stdint.h>

struct KernelTrampolineSetup {
    // The memory map, still the loader's: only usable pages are taken.
    const struct BootInfo *info;
    // Table pages below 4 GiB, and the kernel's own top table, whose half is copied in.
    const struct PageTableMemory *lowTables;
    uint64_t kernelPageTable;
    // The code page's direct-map alias made read-only once filled.
    void (*writeProtect)(uintptr_t start, uint64_t size, const char *what);
};

// Takes the pages and builds the table, logging where: 0; -ENOMEM with no two pages below 1 MiB or no table, logged
// as Linux's "No memory below ... for the real-mode trampoline", and then no core can be woken.
int kernelTrampolineStart(const struct KernelTrampolineSetup *setup);
