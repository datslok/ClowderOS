// Device memory (the framebuffer, ACPI's tables, the APIC's, IOAPICs' and HPET's registers) mapped into the vmalloc
// area with its memory type, as Linux's ioremap: never in the direct map, which holds only RAM (mm/direct_map.h).
// ioUnmap takes a mapping back as Linux's iounmap: unmapped, and its addresses given back only after the area's purge
// has flushed every core, as vfree's (mm/vmalloc.h); the device's memory was never the buddy's, so no page goes back.
//
// Before the slab exists the vmalloc area has no records, so the boot's mappings come from a cursor that only moves
// up, each one recorded; ioMapUseArea hands them to the area, as Linux's vm_area_register_early, and from then on
// every address comes from the area (mm/vmalloc_area.h). A mapping costs a record and its tables; nothing runs when
// idle.
#pragma once

#include "mm/page_table.h"
#include "mm/tlb.h"
#include "mm/vmalloc_area.h"

#include <stdint.h>

// The cursor's mappings at most: the screen now, a few more for phase 3.
static constexpr unsigned IO_MAP_EARLY_MOST = 8;

// One mapping of the cursor's, its guard page not counted.
struct IoMapRange {
    uint64_t start;
    uint64_t size;
};

struct IoMapSetup {
    // The cursor's span of the vmalloc area (mm/layout.h for the kernel's).
    uint64_t start;
    uint64_t size;
    // The kernel's tables, where their pages come from until ioMapUseArea names the next, and the TLB's flush.
    const struct PageTableMemory *tables;
    uint64_t root;
    const struct TlbOps *tlb;
    // Told of an ioUnmap of anything ioMap did not hand out, which then unmaps nothing: the kernel panics.
    void (*badUnmap)(void *context, const void *address);
    void *context;
};

struct IoMap {
    struct IoMapSetup setup;
    uint64_t next;
    struct IoMapRange early[IO_MAP_EARLY_MOST];
    unsigned earlyCount;
    // nullptr until ioMapUseArea.
    struct VmallocArea *area;
};

void ioMapInit(struct IoMap *map, const struct IoMapSetup *setup);

// Hands every mapping the cursor made to area, which then gives every address, and takes table pages from tables
// from then on: 0 or vmallocAreaTake's error.
int ioMapUseArea(struct IoMap *map, struct VmallocArea *area, const struct PageTableMemory *tables);

// Maps size bytes of device memory at physical with flags, as Linux's ioremap_prot: a memory type (arch/paging.h's
// PAGE_TYPE_*), and PAGE_WRITE only where the kernel writes (not firmware's tables); never executable. The whole
// pages around it; 0 and the virtual address of physical. A mapping of 2 MiB or more keeps the physical address's
// place within 2 MiB, so huge pages fit where the device's memory allows, as Linux aligns large ioremaps; a smaller one
// takes the lowest page free. An unmapped guard page follows each mapping, as Linux's vmalloc. -EINVAL for a size of
// 0, a range wrapping, or flags other than a type and PAGE_WRITE; -ENOMEM when the area is used up or the cursor has
// made IO_MAP_EARLY_MOST; pageTableMap's errors, after which what was mapped is unmapped and flushed and the range
// given back.
int ioMap(struct IoMap *map, uint64_t physical, uint64_t size, uint64_t flags, void **address);

// Unmaps the mapping ioMap handed out at address (anywhere in its first page, as Linux's). On the area its range waits
// for the area's purge, which flushes every core and then gives it back (mm/vmalloc_area.h); on the cursor, where one
// core runs, it is flushed and dropped at once, the last mapping moving the cursor back. nullptr is ignored, as
// Linux's; anything else goes to badUnmap.
void ioUnmap(struct IoMap *map, const void *address);
