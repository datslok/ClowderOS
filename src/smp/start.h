// What the boot core hands each core it releases, and the wait for them to arrive (docs/architecture/smp.md). Pure:
// the release itself is smp/release.c's.
#pragma once

#include <stddef.h>
#include <stdint.h>

struct CpuTables;

// In kernel memory, one a released core. The core reads it only once on the kernel's page tables.
struct SmpCoreStart {
    // Its kernel stack, [bottom, top); a top of 0 parks the core, on no stack. First: the entry's assembly reads it.
    uintptr_t stackTop;
    uintptr_t stackBottom;
    // Its per-core copy's distance from the template (arch/per_core.h) and its tables there.
    uintptr_t perCoreOffset;
    struct CpuTables *tables;
    unsigned number;
    // Written by the core, release ordering: 1 once off the loader's memory; then the number its GS gives.
    uint32_t arrived;
    uint32_t seenNumber;
    // Written by the boot core, release ordering: start your systems.
    uint32_t go;
};

// Waits until every start's core has arrived or timeout_ns has passed on now: how many never arrived.
size_t smpWaitForArrivals(struct SmpCoreStart *const starts[], size_t count, uint64_t (*now)(void),
                          uint64_t timeout_ns);
