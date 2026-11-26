#include "mm/direct_map.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/layout.h"

static constexpr uint64_t DIRECT_MAP_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;

bool directMapHolds(enum BootMemoryType type) {
    return type == BOOT_MEMORY_USABLE || type == BOOT_MEMORY_LOADER_RECLAIMABLE ||
           type == BOOT_MEMORY_KERNEL_AND_MODULES;
}

// Maps [base, end) of RAM, cut inward to whole pages, adding the bytes mapped.
static int mapRam(const struct PageTableMemory *memory, uint64_t root, uint64_t base, uint64_t end,
                  uint64_t largestPage, uint64_t *mappedBytes) {
    base = (base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    end &= ~(PAGE_SIZE - 1);
    if (end <= base) {
        return 0;
    }
    if (end > DIRECT_MAP_SIZE) {
        return -ERANGE;
    }
    int error = pageTableMap(memory, root, DIRECT_MAP_START + base, base, end - base, DIRECT_MAP_FLAGS, largestPage);
    if (error == 0) {
        *mappedBytes += end - base;
    }
    return error;
}

int directMapBuild(const struct PageTableMemory *memory, uint64_t root, const struct BootMemoryRegion *regions,
                   size_t regionCount, uint64_t largestPage, uint64_t *mappedBytes) {
    *mappedBytes = 0;
    size_t index = 0;
    while (index < regionCount) {
        if (!directMapHolds(regions[index].type)) {
            index++;
            continue;
        }
        uint64_t base = regions[index].base;
        uint64_t end = base + regions[index].length;
        for (index++; index < regionCount && directMapHolds(regions[index].type) && regions[index].base == end;
             index++) {
            end += regions[index].length;
        }
        int error = mapRam(memory, root, base, end, largestPage, mappedBytes);
        if (error != 0) {
            return error;
        }
    }
    return 0;
}
