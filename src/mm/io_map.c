#include "mm/io_map.h"

#include "arch/paging.h"
#include "lib/errno.h"

void ioMapInit(struct IoMap *map, uint64_t start, uint64_t size) {
    *map = (struct IoMap){.next = start, .end = start + size};
}

int ioMapUseArea(struct IoMap *map, struct VmallocArea *area) {
    for (unsigned index = 0; index < map->earlyCount; index++) {
        int error = vmallocAreaTake(area, map->early[index].start, map->early[index].size);
        if (error != 0) {
            return error;
        }
    }
    map->area = area;
    return 0;
}

static bool typeIsKnown(uint64_t type) {
    return type == PAGE_TYPE_WRITE_BACK || type == PAGE_TYPE_WRITE_COMBINING || type == PAGE_TYPE_UNCACHED_MINUS ||
           type == PAGE_TYPE_UNCACHED;
}

// The cursor's next address at phase modulo align with room for length and a guard page, recorded.
static int cursorReserve(struct IoMap *map, uint64_t length, uint64_t align, uint64_t phase, uint64_t *virtual) {
    uint64_t start = map->next + ((phase - map->next) & (align - 1));
    if (map->earlyCount == IO_MAP_EARLY_MOST || start < map->next || start > map->end || length > map->end - start ||
        map->end - start - length < PAGE_SIZE) {
        return -ENOMEM;
    }
    map->early[map->earlyCount++] = (struct IoMapRange){.start = start, .size = length};
    map->next = start + length + PAGE_SIZE;
    *virtual = start;
    return 0;
}

int ioMap(struct IoMap *map, const struct PageTableMemory *memory, uint64_t root, uint64_t physical, uint64_t size,
          uint64_t type, void **address) {
    if (size == 0 || physical + size < physical || !typeIsKnown(type)) {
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
    // On an error the range stays used: until the vmalloc area can unmap (the roadmap's next stage), the pages mapped
    // before it stay mapped.
    error = pageTableMap(memory, root, virtual, first, length, PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE | type,
                         PAGE_SIZE_2M);
    if (error != 0) {
        return error;
    }
    *address = (void *)(uintptr_t)(virtual + (physical - first));
    return 0;
}
