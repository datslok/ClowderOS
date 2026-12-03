// Our own trampoline: where a core woken by INIT and a STARTUP IPI first runs, below 1 MiB, and the page table it
// climbs to 64-bit mode on (docs/research/TRAMPOLINE.md). Pure: the copying and the waking are
// smp/kernel_trampoline.c's and smp/wake.c's.
#pragma once

#include "boot/boot.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

// The code page the STARTUP IPI names, and the data page after it, which the climb reads.
struct TrampolinePages {
    uint64_t code;
    uint64_t data;
};

// The highest two touching usable pages below 1 MiB, never page 0, as Linux's memblock takes its trampoline from the
// top: 0, or -ENOMEM. The buddy never hands out that range (mm/layout.h), so they stay the trampoline's.
int trampolinePickPages(const struct BootMemoryRegion *regions, size_t regionCount, struct TrampolinePages *pages);

// The STARTUP IPI's vector: the code page's number.
static inline uint8_t trampolineVector(const struct TrampolinePages *pages) {
    return (uint8_t)(pages->code >> 12);
}

// A new top table mapping only the two pages, each at its own address: the code read and executed, never written;
// the data read alone. Not global, so the kernel's CR3 drops them. 0 and its physical address; -ERANGE for a top
// table above 4 GiB, which a 32-bit CR3 cannot name; -ENOMEM.
int trampolineBuildTable(const struct PageTableMemory *memory, const struct TrampolinePages *pages, uint64_t *root);

// The kernel's half of kernelRoot's top table copied into root's, before each wake: the climb jumps into the kernel
// through it, and a top entry the kernel added since is then there too.
void trampolineCopyKernelHalf(const struct PageTableMemory *memory, uint64_t root, uint64_t kernelRoot);
