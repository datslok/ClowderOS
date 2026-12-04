#include "mm/io_map.h"

#include "arch/paging.h"
#include "lib/errno.h"

void ioMapInit(struct IoMap *map, const struct IoMapSetup *setup) {
    *map = (struct IoMap){.setup = *setup, .next = setup->start};
}

int ioMapUseArea(struct IoMap *map, struct VmallocArea *area, const struct PageTableMemory *tables) {
    for (unsigned index = 0; index < map->earlyCount; index++) {
        int error = vmallocAreaTake(area, map->early[index].start, map->early[index].size);
        if (error != 0) {
            return error;
        }
        vmallocAreaSetUse(area, map->early[index].start, VMALLOC_USE_IO, nullptr);
    }
    map->area = area;
    map->setup.tables = tables;
    return 0;
}

// One of the four memory types, and PAGE_WRITE or not: nothing else.
static bool flagsAreKnown(uint64_t flags) {
    uint64_t type = flags & ~PAGE_WRITE;
    return type == PAGE_TYPE_WRITE_BACK || type == PAGE_TYPE_WRITE_COMBINING || type == PAGE_TYPE_UNCACHED_MINUS ||
           type == PAGE_TYPE_UNCACHED;
}

// The cursor's next address at phase modulo align with room for length and a guard page, recorded.
static int cursorReserve(struct IoMap *map, uint64_t length, uint64_t align, uint64_t phase, uint64_t *virtual) {
    uint64_t end = map->setup.start + map->setup.size;
    uint64_t start = map->next + ((phase - map->next) & (align - 1));
    if (map->earlyCount == IO_MAP_EARLY_MOST || start < map->next || start > end || length > end - start ||
        end - start - length < PAGE_SIZE) {
        return -ENOMEM;
    }
    map->early[map->earlyCount++] = (struct IoMapRange){.start = start, .size = length};
    map->next = start + length + PAGE_SIZE;
    *virtual = start;
    return 0;
}

// The cursor's record of the mapping at start, or -1.
static int cursorFind(const struct IoMap *map, uint64_t start) {
    for (unsigned index = 0; index < map->earlyCount; index++) {
        if (map->early[index].start == start) {
            return (int)index;
        }
    }
    return -1;
}

// The record dropped, so the area never takes it; for the last one the cursor goes back past the one before it.
static void cursorDrop(struct IoMap *map, unsigned index) {
    if (index == map->earlyCount - 1) {
        const struct IoMapRange *before = index > 0 ? &map->early[index - 1] : nullptr;
        map->next = before != nullptr ? before->start + before->size + PAGE_SIZE : map->setup.start;
    }
    for (unsigned at = index + 1; at < map->earlyCount; at++) {
        map->early[at - 1] = map->early[at];
    }
    map->earlyCount--;
}

// Can fail only for a range cutting a huge page or reaching a shared table: never one ioMap made in the vmalloc area.
static void unmapAndFlush(const struct IoMap *map, uint64_t start, uint64_t length) {
    pageTableUnmap(map->setup.tables, map->setup.root, start, length);
    tlbFlushKernelRange(map->setup.tlb, start, length);
}

// The range at start, a mapping's own, given back after its flush.
static void releaseRange(struct IoMap *map, uint64_t start) {
    if (map->area != nullptr) {
        vmallocAreaRelease(map->area, start);
    } else {
        cursorDrop(map, (unsigned)cursorFind(map, start));
    }
}

int ioMap(struct IoMap *map, uint64_t physical, uint64_t size, uint64_t flags, void **address) {
    if (size == 0 || physical + size < physical || !flagsAreKnown(flags)) {
        return -EINVAL;
    }
    uint64_t first = physical & ~(PAGE_SIZE - 1);
    uint64_t last = (physical + size - 1) & ~(PAGE_SIZE - 1);
    uint64_t length = last - first + PAGE_SIZE;
    // A mapping big enough for a huge page keeps the physical address's place within 2 MiB; a smaller one only a
    // page's alignment, so small mappings do not each spend 2 MiB of the area.
    uint64_t align = length >= PAGE_SIZE_2M ? PAGE_SIZE_2M : PAGE_SIZE;
    uint64_t phase = first & (align - 1);
    uint64_t virtual = 0;
    int error = map->area != nullptr ? vmallocAreaReserve(map->area, length, align, phase, &virtual)
                                     : cursorReserve(map, length, align, phase, &virtual);
    if (error != 0) {
        return error;
    }
    error = pageTableMap(map->setup.tables, map->setup.root, virtual, first, length,
                         PAGE_GLOBAL | PAGE_NO_EXECUTE | flags, PAGE_SIZE_2M);
    if (error != 0) {
        unmapAndFlush(map, virtual, length);
        releaseRange(map, virtual);
        return error;
    }
    if (map->area != nullptr) {
        vmallocAreaSetUse(map->area, virtual, VMALLOC_USE_IO, nullptr);
    }
    *address = (void *)(uintptr_t)(virtual + (physical - first));
    return 0;
}

// On the area: claimed, so a second unmap of it at once finds nothing; unmapped, and waiting for the area's purge.
// false for no mapping of ioMap's at start.
static bool unmapFromArea(struct IoMap *map, uint64_t start) {
    struct VmallocRange *range = vmallocAreaClaim(map->area, start, VMALLOC_USE_IO);
    if (range == nullptr) {
        return false;
    }
    pageTableUnmap(map->setup.tables, map->setup.root, start, range->end - range->start - PAGE_SIZE);
    vmallocAreaWait(map->area, range);
    return true;
}

// On the cursor, before the area: one core runs, so the flush is at once.
static bool unmapFromCursor(struct IoMap *map, uint64_t start) {
    int index = cursorFind(map, start);
    if (index < 0) {
        return false;
    }
    unmapAndFlush(map, start, map->early[index].size);
    cursorDrop(map, (unsigned)index);
    return true;
}

void ioUnmap(struct IoMap *map, const void *address) {
    if (address == nullptr) {
        return;
    }
    uint64_t start = (uint64_t)(uintptr_t)address & ~(PAGE_SIZE - 1);
    bool unmapped = map->area != nullptr ? unmapFromArea(map, start) : unmapFromCursor(map, start);
    if (!unmapped) {
        map->setup.badUnmap(map->setup.context, address);
    }
}
