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
static int mapRam(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t base, uint64_t end,
                  uint64_t largestPage, uint64_t *mappedBytes) {
    base = (base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    end &= ~(PAGE_SIZE - 1);
    if (end <= base) {
        return 0;
    }
    if (end > DIRECT_MAP_SIZE) {
        return -ERANGE;
    }
    int error = pageTableMap(memory, root, start + base, base, end - base, DIRECT_MAP_FLAGS, largestPage);
    if (error == 0) {
        *mappedBytes += end - base;
    }
    return error;
}

static uint64_t clamp(uint64_t value, uint64_t low, uint64_t high) {
    return value < low ? low : value > high ? high : value;
}

bool directMapNextRun(const struct BootMemoryRegion *regions, size_t regionCount, size_t *index, uint64_t *base,
                      uint64_t *end) {
    while (*index < regionCount && !directMapHolds(regions[*index].type)) {
        (*index)++;
    }
    if (*index == regionCount) {
        return false;
    }
    *base = regions[*index].base;
    *end = *base + regions[*index].length;
    for ((*index)++; *index < regionCount && directMapHolds(regions[*index].type) && regions[*index].base == *end;
         (*index)++) {
        *end += regions[*index].length;
    }
    return true;
}

uint64_t directMapRamTop(const struct BootMemoryRegion *regions, size_t regionCount) {
    size_t index = 0;
    uint64_t base = 0;
    uint64_t end = 0;
    uint64_t top = 0;
    while (directMapNextRun(regions, regionCount, &index, &base, &end)) {
        top = end & ~(PAGE_SIZE - 1);
    }
    return top;
}

int directMapBuild(const struct PageTableMemory *memory, uint64_t root, uint64_t start,
                   const struct BootMemoryRegion *regions, size_t regionCount, uint64_t largestPage,
                   struct DirectMapApart apart, uint64_t *mappedBytes) {
    *mappedBytes = 0;
    size_t index = 0;
    uint64_t base = 0;
    uint64_t end = 0;
    while (directMapNextRun(regions, regionCount, &index, &base, &end)) {
        // Before apart, apart, after it; a run it does not touch is one piece, the others empty.
        const uint64_t cuts[] = {base, clamp(apart.base, base, end), clamp(apart.end, base, end), end};
        for (size_t piece = 0; piece < 3; piece++) {
            int error = mapRam(memory, root, start, cuts[piece], cuts[piece + 1], largestPage, mappedBytes);
            if (error != 0) {
                return error;
            }
        }
    }
    return 0;
}
