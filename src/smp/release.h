// The other cores moved off the loader's memory onto the kernel's, before that memory is reclaimed
// (docs/architecture/smp.md). Each core to start gets its per-core copy, its GDT and TSS there, its IST stacks and
// a kernel stack, then waits for go; the others are parked on the kernel's tables on no stack.
#pragma once

#include "boot/boot.h"

#include <stddef.h>
#include <stdint.h>

struct SmpReleaseSetup {
    // The kernel's top page table, physical, and the CR4 protections the boot core turned on beside the loader's.
    uint64_t pageTable;
    uint64_t cr4;
    // The clock, in ns, for the wait's timeout: Linux's 10 s.
    uint64_t (*now)(void);
};

// Releases every core the loader started but the boot core and waits for each to arrive on the kernel's memory,
// logging the count; a core that reached another's per-core copy panics. Returns how many never arrived: then the
// loader's memory, which they still run in, must be kept.
size_t smpReleaseCores(const struct BootInfo *info, const struct SmpReleaseSetup *setup);
