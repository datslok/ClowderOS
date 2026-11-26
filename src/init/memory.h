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
    // What the switch turned on beside no-execute and write protection, which it requires: what the CPU has.
    bool globalPages;
    bool smep;
    bool smap;
    bool umip;
};

// Builds them, panicking on any failure: the kernel cannot run on without its tables.
void memoryStart(const struct BootInfo *info, struct KernelMemory *memory);

// Switches to the kernel's tables, on the kernel's own stack (the loader's may be gone with the loader's tables):
// no-execute on (a panic without it, as every entry uses the bit), Linux's PAT, the tables, write protection, then
// global pages, SMEP, SMAP and UMIP where the CPU has them. info's framebuffer and direct map then point into the
// kernel's tables. Draws and logs nothing: until the console is moved (consoleMoveScreen), the screen's old address
// is unmapped.
void memorySwitch(struct BootInfo *info, struct KernelMemory *memory);

// Logs what the switch turned on, once the console draws at the screen's new address.
void memoryLogSwitch(const struct KernelMemory *memory);

// On the kernel's tables: maps the per-page array (mm/page_array.h) from the early allocator and fills it, every RAM
// page reserved until the buddy allocator takes over; reads one record back and logs the array's size.
void memoryStartPages(const struct BootInfo *info, const struct KernelMemory *memory);
