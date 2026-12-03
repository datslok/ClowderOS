// The kernel's trampoline: its pages taken and its table built once, kept for every wake (smp/trampoline.h); the
// climb copied in (arch/trampoline.h).
#pragma once

#include "arch/trampoline.h"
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

// Takes the pages, builds the table and copies the climb in, logging where: 0; -ENOMEM with no two pages below 1 MiB
// or no table, logged as Linux's "No memory below ... for the real-mode trampoline", and then no core can be woken.
int kernelTrampolineStart(const struct KernelTrampolineSetup *setup);

// Before a wake, once kernelTrampolineStart succeeded: the kernel's half copied in again, the data page filled from
// the boot core's registers for cores, which then call entry(argument) on their own stacks, still on the
// trampoline's table. Returns the STARTUP IPI's vector. cores stays read until every woken core has arrived.
uint8_t kernelTrampolineArm(const struct TrampolineCore *cores, uint32_t count, void (*entry)(void *argument));

// The kernel's own top table, which entry loads first.
uint64_t kernelTrampolinePageTable(void);
