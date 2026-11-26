#include "mm/io_map.h"

#include "arch/paging.h"
#include "lib/errno.h"

void ioMapInit(struct IoMap *map, uint64_t start, uint64_t size) {
    map->next = start;
    map->end = start + size;
}

static bool typeIsKnown(uint64_t type) {
    return type == PAGE_TYPE_WRITE_BACK || type == PAGE_TYPE_WRITE_COMBINING || type == PAGE_TYPE_UNCACHED_MINUS ||
           type == PAGE_TYPE_UNCACHED;
}

int ioMap(struct IoMap *map, const struct PageTableMemory *memory, uint64_t root, uint64_t physical, uint64_t size,
          uint64_t type, void **address) {
    if (size == 0 || physical + size < physical || !typeIsKnown(type)) {
        return -EINVAL;
    }
    uint64_t first = physical & ~(PAGE_SIZE - 1);
    uint64_t last = (physical + size - 1) & ~(PAGE_SIZE - 1);
    uint64_t length = last - first + PAGE_SIZE;
    // A mapping big enough for a huge page goes at the next 2 MiB boundary plus the physical address's place within
    // 2 MiB; a smaller one at the next page, so small mappings do not each spend 2 MiB of the area.
    uint64_t virtual = map->next;
    if (length >= PAGE_SIZE_2M) {
        virtual = ((map->next + PAGE_SIZE_2M - 1) & ~(PAGE_SIZE_2M - 1)) + first % PAGE_SIZE_2M;
    }
    if (virtual < map->next || virtual > map->end || length > map->end - virtual ||
        map->end - virtual - length < PAGE_SIZE) {
        return -ENOMEM;
    }
    int error = pageTableMap(memory, root, virtual, first, length, PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE | type,
                             PAGE_SIZE_2M);
    if (error != 0) {
        return error;
    }
    map->next = virtual + length + PAGE_SIZE;
    *address = (void *)(uintptr_t)(virtual + (physical - first));
    return 0;
}
