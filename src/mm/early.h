// The early allocator: physical pages straight from the memory map, for the page tables and the per-page array before
// the buddy allocator exists, as Linux's memblock (docs/research/MEMORY.md). It keeps the usable memory and a sorted
// list of what was taken; the buddy later takes over the rest.
#pragma once

#include "boot/boot.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

// Never handed out: Linux reserves the whole first 1 MiB ("some BIOSes corrupt low memory"; docs/research/BOOT.md).
static constexpr uint64_t EARLY_LOWEST_ADDRESS = 1024 * 1024;

// The most separate ranges taken: neighbours merge, so top-down allocations mostly grow one range; Linux's memblock
// starts with 128 [unverified].
static constexpr size_t EARLY_MAX_TAKEN = 128;

struct PhysicalRange {
    uint64_t base;
    uint64_t size;
};

struct EarlyMemory {
    size_t memoryCount;
    struct PhysicalRange memory[BOOT_MAX_MEMORY_REGIONS];
    // Sorted by base, none touching another.
    size_t takenCount;
    struct PhysicalRange taken[EARLY_MAX_TAKEN];
};

// Keeps the usable regions of a checked memory map (sorted, page-aligned, not overlapping; boot/check.h), less
// everything below EARLY_LOWEST_ADDRESS.
void earlyMemoryInit(struct EarlyMemory *early, const struct BootMemoryRegion *regions, size_t regionCount);

// Takes size bytes (whole pages) at a multiple of alignment (a power of two, at least a page), as high as they fit, so
// memory below 4 GiB stays for devices that need it. 0 and the physical address, -EINVAL for a bad size or alignment,
// -ENOMEM when nothing fits or the taken list is full; on an error nothing is taken.
int earlyMemoryAllocate(struct EarlyMemory *early, uint64_t size, uint64_t alignment, uint64_t *address);

// The usable bytes not taken.
uint64_t earlyMemoryFreeBytes(const struct EarlyMemory *early);

// Page-table pages from the early allocator, reached and zeroed at directMapOffset plus their physical address: the
// loader's direct map while the kernel builds its own.
struct EarlyTables {
    struct EarlyMemory *early;
    uint64_t directMapOffset;
};

struct PageTableMemory earlyPageTableMemory(struct EarlyTables *tables);
