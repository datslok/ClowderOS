// Device memory (the framebuffer now; MMIO and ACPI's tables in phase 3) mapped into the vmalloc area with its memory
// type, as Linux's ioremap: never in the direct map, which holds only RAM (mm/direct_map.h).
//
// Before the slab exists the vmalloc area has no records, so the boot's mappings come from a cursor that only moves
// up, each one recorded; ioMapUseArea hands them to the area, as Linux's vm_area_register_early, and from then on
// every address comes from the area (mm/vmalloc_area.h).
#pragma once

#include "mm/page_table.h"
#include "mm/vmalloc_area.h"

#include <stdint.h>

// The cursor's mappings at most: the screen now, a few more for phase 3.
static constexpr unsigned IO_MAP_EARLY_MOST = 8;

// One mapping of the cursor's, its guard page not counted.
struct IoMapRange {
    uint64_t start;
    uint64_t size;
};

struct IoMap {
    uint64_t next;
    uint64_t end;
    struct IoMapRange early[IO_MAP_EARLY_MOST];
    unsigned earlyCount;
    // nullptr until ioMapUseArea.
    struct VmallocArea *area;
};

// The cursor over [start, start + size) of the vmalloc area (mm/layout.h for the kernel's).
void ioMapInit(struct IoMap *map, uint64_t start, uint64_t size);

// Hands every mapping the cursor made to area, which then gives every address: 0 or vmallocAreaTake's error.
int ioMapUseArea(struct IoMap *map, struct VmallocArea *area);

// Maps size bytes of device memory at physical with a memory type (arch/paging.h's PAGE_TYPE_*), writable and never
// executable, the whole pages around it; 0 and the virtual address of physical. A mapping of 2 MiB or more keeps the
// physical address's place within 2 MiB, so huge pages fit where the device's memory allows, as Linux aligns large
// ioremaps; a smaller one takes the lowest page free. An unmapped guard page follows each mapping, as Linux's vmalloc.
// -EINVAL for a size of 0, a range wrapping or a type other than those four; -ENOMEM when the area is used up or the
// cursor has made IO_MAP_EARLY_MOST; pageTableMap's errors, after which the range stays used, as the pages mapped
// before the error stay mapped.
int ioMap(struct IoMap *map, const struct PageTableMemory *memory, uint64_t root, uint64_t physical, uint64_t size,
          uint64_t type, void **address);
