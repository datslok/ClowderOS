// The kernel's memory brought up at boot, in order (docs/architecture/memory.md): the early allocator, then the
// kernel's own page tables (the direct map, the kernel's image, the screen), each read back and logged.
#pragma once

#include "boot/boot.h"

#include <stdint.h>

struct KernelMemory {
    // The physical address of the kernel's own top-level table.
    uint64_t pageTable;
    // The top of the kernel's own boot stack, whose guard page below it the tables leave unmapped.
    uintptr_t bootStackTop;
    // The screen's pixels in the kernel's tables, write-combining; nullptr without a screen.
    void *framebuffer;
};

// Builds them, panicking on any failure: the kernel cannot run on without its tables.
void memoryStart(const struct BootInfo *info, struct KernelMemory *memory);
