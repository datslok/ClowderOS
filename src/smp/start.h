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
    uint32_t apicId;
    // Written by the core, release ordering: how far it got (SMP_STEP_*); first the number its GS gives.
    uint32_t step;
    uint32_t seenNumber;
    // Written by the boot core, release ordering: start your systems.
    uint32_t go;
};

// A core's steps, in order. The entry's assembly writes SMP_STEP_ARRIVED for a parked core.
enum : uint32_t {
    SMP_STEP_ARRIVED = 1,
    SMP_STEP_ONLINE = 2,
};

// Waits until every start's core has reached step or timeout_ns has passed on now: how many never did.
size_t smpWaitForStep(struct SmpCoreStart *const starts[], size_t count, uint32_t step, uint64_t (*now)(void),
                      uint64_t timeout_ns);
