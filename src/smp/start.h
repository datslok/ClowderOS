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
    // An order while the core waits for go (SMP_ORDER_*): the kind, then the order's number raised with release;
    // the core answers with that number once done.
    uint32_t orderKind;
    uint32_t order;
    uint32_t answered;
    // Its TSC_ADJUST: read by the core as it arrives, then what the boot core tells it to write.
    int64_t tscAdjust;
    // For a warp test's run: its length in TSC cycles, and the largest warp the core saw.
    uint64_t runCycles;
    uint64_t warp;
    // Its TSC disagrees with the boot core's past mending: parked, not started.
    bool tscFailed;
};

// What a waiting core is told to do: run its half of a warp test, or write tscAdjust to its TSC_ADJUST.
enum : uint32_t {
    SMP_ORDER_TSC_RUN = 1,
    SMP_ORDER_TSC_WRITE = 2,
};

// A core's steps, in order. The entry's assembly writes SMP_STEP_ARRIVED for a parked core.
enum : uint32_t {
    SMP_STEP_ARRIVED = 1,
    SMP_STEP_ONLINE = 2,
};

// Waits until every start's core has reached step or timeout_ns has passed on now: how many never did.
size_t smpWaitForStep(struct SmpCoreStart *const starts[], size_t count, uint32_t step, uint64_t (*now)(void),
                      uint64_t timeout_ns);
