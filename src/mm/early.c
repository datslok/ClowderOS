#include "mm/early.h"

#include "arch/page.h"
#include "lib/errno.h"
#include "lib/memory.h"

void earlyMemoryInit(struct EarlyMemory *early, const struct BootMemoryRegion *regions, size_t regionCount) {
    early->memoryCount = 0;
    early->takenCount = 0;
    for (size_t index = 0; index < regionCount; index++) {
        const struct BootMemoryRegion *region = &regions[index];
        uint64_t end = region->base + region->length;
        if (region->type != BOOT_MEMORY_USABLE || end <= LOWEST_USABLE_ADDRESS) {
            continue;
        }
        uint64_t base = region->base < LOWEST_USABLE_ADDRESS ? LOWEST_USABLE_ADDRESS : region->base;
        early->memory[early->memoryCount++] = (struct PhysicalRange){.base = base, .size = end - base};
    }
}

static uint64_t rangeEnd(const struct PhysicalRange *range) {
    return range->base + range->size;
}

// The highest multiple of alignment in [low, high) with size bytes after it still below high.
static bool fitBelow(uint64_t low, uint64_t high, uint64_t size, uint64_t alignment, uint64_t *address) {
    if (high < low || high - low < size) {
        return false;
    }
    uint64_t candidate = (high - size) & ~(alignment - 1);
    if (candidate < low) {
        return false;
    }
    *address = candidate;
    return true;
}

// The highest fit in one usable range, between the taken ranges inside it, scanned from the top.
static bool fitInRange(const struct EarlyMemory *early, const struct PhysicalRange *range, uint64_t size,
                       uint64_t alignment, uint64_t *address) {
    uint64_t low = range->base;
    uint64_t high = rangeEnd(range);
    for (size_t index = early->takenCount; index-- > 0;) {
        const struct PhysicalRange *taken = &early->taken[index];
        if (taken->base >= high) {
            continue;
        }
        if (rangeEnd(taken) <= low) {
            break;
        }
        if (fitBelow(rangeEnd(taken), high, size, alignment, address)) {
            return true;
        }
        high = taken->base;
    }
    return fitBelow(low, high, size, alignment, address);
}

// Adds [base, base + size), free until now, to the sorted taken list, joining the neighbours it touches; -ENOMEM when
// it needs an entry and none is left.
static int take(struct EarlyMemory *early, uint64_t base, uint64_t size) {
    size_t after = 0;
    while (after < early->takenCount && early->taken[after].base < base) {
        after++;
    }
    struct PhysicalRange *below = after > 0 ? &early->taken[after - 1] : nullptr;
    struct PhysicalRange *above = after < early->takenCount ? &early->taken[after] : nullptr;
    bool joinsBelow = below != nullptr && rangeEnd(below) == base;
    bool joinsAbove = above != nullptr && above->base == base + size;
    if (joinsBelow && joinsAbove) {
        below->size += size + above->size;
        for (size_t index = after; index + 1 < early->takenCount; index++) {
            early->taken[index] = early->taken[index + 1];
        }
        early->takenCount--;
    } else if (joinsBelow) {
        below->size += size;
    } else if (joinsAbove) {
        above->base = base;
        above->size += size;
    } else {
        if (early->takenCount == EARLY_MAX_TAKEN) {
            return -ENOMEM;
        }
        for (size_t index = early->takenCount; index > after; index--) {
            early->taken[index] = early->taken[index - 1];
        }
        early->taken[after] = (struct PhysicalRange){.base = base, .size = size};
        early->takenCount++;
    }
    return 0;
}

int earlyMemoryAllocate(struct EarlyMemory *early, uint64_t size, uint64_t alignment, uint64_t *address) {
    bool powerOfTwo = alignment != 0 && (alignment & (alignment - 1)) == 0;
    if (size == 0 || size % PAGE_SIZE != 0 || !powerOfTwo || alignment < PAGE_SIZE) {
        return -EINVAL;
    }
    for (size_t index = early->memoryCount; index-- > 0;) {
        uint64_t found = 0;
        if (fitInRange(early, &early->memory[index], size, alignment, &found)) {
            int error = take(early, found, size);
            if (error != 0) {
                return error;
            }
            *address = found;
            return 0;
        }
    }
    return -ENOMEM;
}

static void *reachTable(void *context, uint64_t physical) {
    const struct EarlyTables *tables = context;
    return (void *)(uintptr_t)(tables->directMapOffset + physical);
}

static int allocateTable(void *context, uint64_t *physical) {
    struct EarlyTables *tables = context;
    int error = earlyMemoryAllocate(tables->early, PAGE_SIZE, PAGE_SIZE, physical);
    if (error != 0) {
        return error;
    }
    memset(reachTable(context, *physical), 0, PAGE_SIZE);
    return 0;
}

struct PageTableMemory earlyPageTableMemory(struct EarlyTables *tables) {
    return (struct PageTableMemory){.allocate = allocateTable, .reach = reachTable, .context = tables};
}

uint64_t earlyMemoryFreeBytes(const struct EarlyMemory *early) {
    uint64_t bytes = 0;
    for (size_t index = 0; index < early->memoryCount; index++) {
        bytes += early->memory[index].size;
    }
    for (size_t index = 0; index < early->takenCount; index++) {
        bytes -= early->taken[index].size;
    }
    return bytes;
}

bool earlyMemoryNextFree(const struct EarlyMemory *early, uint64_t from, struct PhysicalRange *range) {
    for (size_t index = 0; index < early->memoryCount; index++) {
        const struct PhysicalRange *memory = &early->memory[index];
        uint64_t low = memory->base > from ? memory->base : from;
        uint64_t high = rangeEnd(memory);
        // The taken list is sorted and its ranges never touch: the first one inside [low, high) ends the gap.
        for (size_t takenIndex = 0; takenIndex < early->takenCount && low < high; takenIndex++) {
            const struct PhysicalRange *taken = &early->taken[takenIndex];
            if (rangeEnd(taken) <= low || taken->base >= high) {
                continue;
            }
            if (taken->base > low) {
                high = taken->base;
                break;
            }
            low = rangeEnd(taken);
        }
        if (low < high) {
            *range = (struct PhysicalRange){.base = low, .size = high - low};
            return true;
        }
    }
    return false;
}

void earlyMemoryClose(struct EarlyMemory *early) {
    early->memoryCount = 0;
    early->takenCount = 0;
}
