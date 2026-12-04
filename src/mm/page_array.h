// The per-page array: one record for each 4 KiB page of RAM, at the layout's pageArrayStart plus the page's number
// times the record's size, as Linux's vmemmap and Asterinas (docs/research/MEMORY.md). Only the parts holding RAM's
// records are mapped, so holes in the memory map cost nothing; a lookup is one multiply and add.
#pragma once

#include "arch/page.h"
#include "boot/boot.h"
#include "mm/layout.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

// The buddy allocator's largest block: 2^10 pages, 4 MiB, as Linux's MAX_PAGE_ORDER on x86-64.
static constexpr unsigned PAGE_MAX_ORDER = 10;
static constexpr uint64_t PAGE_BLOCK_PAGES = 1ull << PAGE_MAX_ORDER;

enum PageState : uint8_t {
    // Not RAM: a hole whose record shares a 4 MiB block with RAM's.
    PAGE_ABSENT = 0,
    // RAM the buddy allocator does not hand out: the kernel, the loader's, what the early allocator took.
    PAGE_RESERVED,
    // The first page of a free block of the buddy's, as Linux's PageBuddy: only it says so.
    PAGE_FREE,
    // The first page of a block the buddy handed out.
    PAGE_USED,
    // Any other page of the buddy's: inside a free or handed-out block, so a free of it is refused.
    PAGE_INSIDE,
    // The first page of a free block in a core's cache: free, so a second free is caught, but never merged.
    PAGE_CACHED,
};

// Who a handed-out block's first page says owns it, for kfree to check; nobody's once the buddy hands it out.
enum PageOwner : uint8_t {
    PAGE_OWNER_NONE = 0,
    // A slab of a kmalloc class's (mm/slab.h).
    PAGE_OWNER_SLAB,
    // A kmalloc too big for a class, straight from the buddy.
    PAGE_OWNER_KMALLOC,
};

struct SlabCache;

// What the kernel knows of one page. 64 bytes at most (the user's choice, Nov 26, 2026): 1.6% of RAM, as Linux and
// Asterinas.
struct Page {
    // A free block's neighbours on its order's list (the user's choice of full pointers, Nov 26, 2026); a slab's on
    // its cache's list of slabs with free slots.
    struct Page *next;
    struct Page *previous;
    enum PageState state;
    // A free or handed-out block's order.
    uint8_t order;
    enum PageOwner owner;
    // The rest is a slab's, on its first page: its slots off its free list, its cache, where its bytes are, its first
    // free slot, and when there are at most 64 slots (else at the slab's end) which are handed out and which are on
    // its free list.
    uint16_t slotsUsed;
    struct SlabCache *cache;
    unsigned char *start;
    void *freeSlot;
    uint64_t usedSlots;
    uint64_t listedSlots;
};

static_assert(sizeof(struct Page) <= 64);
// Every page of the direct map has room for its record.
static_assert(DIRECT_MAP_SIZE / PAGE_SIZE * sizeof(struct Page) <= PAGE_ARRAY_SIZE);

// Physical memory for the array's own pages, not zeroed: pageArrayInit clears what holds records.
struct PageArrayMemory {
    // size bytes (PAGE_SIZE or PAGE_SIZE_2M) at a multiple of size: 0 and the physical address, or -ENOMEM.
    int (*allocate)(void *context, uint64_t size, uint64_t *physical);
    void *context;
};

// Maps the array's pages holding the records of a checked memory map's RAM (mm/direct_map.h's kinds) at start in the
// tables at root, each run of RAM widened to whole 4 MiB blocks (PAGE_BLOCK_PAGES), so the buddy reads any block's
// buddy without a range check; writable, global, never executable. A 2 MiB page where the records fill one, as
// Linux's huge vmemmap, else 4 KiB pages; a 2 MiB page memory cannot give falls back to 4 KiB ones. The gaps between
// runs, and below the first, show one zeroed page from tables, read-only (pageTableMapRepeated): their records read
// PAGE_ABSENT, so any page below pageArrayRecords has a record to check, for a few tables whatever the gaps' size.
// 0 and the bytes mapped from memory; -ERANGE for RAM past the direct map's 64 TiB; -ENOMEM; pageTableMap's errors.
// On an error the pages mapped before it stay mapped.
int pageArrayMap(const struct PageTableMemory *tables, uint64_t root, const struct PageArrayMemory *memory,
                 uint64_t start, const struct BootMemoryRegion *regions, size_t regionCount, uint64_t *mappedBytes);

// Fills the array at pages, mapped by pageArrayMap for the same map: each of RAM's whole pages reserved, the other
// records in the same 4 MiB blocks absent; array pages holding no such record are never touched. Returns RAM's pages.
uint64_t pageArrayInit(struct Page *pages, const struct BootMemoryRegion *regions, size_t regionCount);

// How many records pageArrayMap makes readable for the same map: up to the end of the last run's last block.
uint64_t pageArrayRecords(const struct BootMemoryRegion *regions, size_t regionCount);
