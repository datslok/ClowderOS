// The direct map: every byte of RAM at the layout's directMapStart plus its physical address (mm/layout.h), so the
// kernel reaches any page without mapping it first.
#pragma once

#include "boot/boot.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

// Whether a memory map entry is RAM for the direct map: usable, the loader's reclaimable memory, the kernel and its
// modules. Not ACPI's, the framebuffer or other device memory, as Linux maps only RAM: a hole may be device memory,
// and the same page under two memory types is undefined (docs/research/MEMORY.md).
bool directMapHolds(enum BootMemoryType type);

// The next run of touching RAM regions of a checked memory map from *index on, as [*base, *end): false when none is
// left. *index moves past the run.
bool directMapNextRun(const struct BootMemoryRegion *regions, size_t regionCount, size_t *index, uint64_t *base,
                      uint64_t *end);

// The top of RAM: the last RAM run's end, cut to a page, or 0 with none; what KASLR sizes the direct map to.
uint64_t directMapRamTop(const struct BootMemoryRegion *regions, size_t regionCount);

// Physical memory [base, end), page-aligned; base == end for none.
struct DirectMapApart {
    uint64_t base;
    uint64_t end;
};

// Maps the RAM of a checked memory map (sorted, not overlapping) into the tables at root, physical p at start + p:
// writable, global, never executable, in pages up to largestPage. Touching RAM regions are joined first, so a huge
// page may span them; each region is cut inward to whole pages. No page holds both memory of apart and other memory,
// so apart's rights can be changed later (the kernel's read-only part). 0 and the bytes mapped; -ERANGE for RAM past
// the direct map's 64 TiB; pageTableMap's errors.
int directMapBuild(const struct PageTableMemory *memory, uint64_t root, uint64_t start,
                   const struct BootMemoryRegion *regions, size_t regionCount, uint64_t largestPage,
                   struct DirectMapApart apart, uint64_t *mappedBytes);
