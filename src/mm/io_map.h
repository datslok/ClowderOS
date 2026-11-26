// Device memory (the framebuffer now; MMIO and ACPI's tables in phase 3) mapped into the vmalloc area with its memory
// type, as Linux's ioremap: never in the direct map, which holds only RAM (mm/direct_map.h).
//
// For now a cursor that only moves up, as the boot needs a few mappings that last; the roadmap's vmalloc area
// replaces it with allocating and freeing (phase 2).
#pragma once

#include "mm/page_table.h"

#include <stdint.h>

struct IoMap {
    uint64_t next;
    uint64_t end;
};

// Hands out [start, start + size) of the vmalloc area (mm/layout.h for the kernel's).
void ioMapInit(struct IoMap *map, uint64_t start, uint64_t size);

// Maps size bytes of device memory at physical with a memory type (arch/paging.h's PAGE_TYPE_*), writable and never
// executable, the whole pages around it; 0 and the virtual address of physical. A mapping of 2 MiB or more keeps the
// physical address's place within 2 MiB, so huge pages fit where the device's memory allows, as Linux aligns large
// ioremaps; a smaller one takes the next page. An unmapped guard page follows each mapping, as Linux's vmalloc. -EINVAL
// for a size of 0, a range wrapping or a type other than those four; -ENOMEM when the area is used up; pageTableMap's
// errors.
int ioMap(struct IoMap *map, const struct PageTableMemory *memory, uint64_t root, uint64_t physical, uint64_t size,
          uint64_t type, void **address);
