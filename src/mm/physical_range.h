// A range of physical memory.
#pragma once

#include <stdint.h>

struct PhysicalRange {
    uint64_t base;
    uint64_t size;
};

static inline bool physicalRangeHolds(const struct PhysicalRange *range, uint64_t physical) {
    return physical - range->base < range->size;
}
