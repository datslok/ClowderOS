// x86-64's page: the smallest piece of memory the page tables map.
#pragma once

#include <stdint.h>

static constexpr uint64_t PAGE_SIZE = 4096;

static inline uint64_t pageDown(uint64_t address) {
    return address & ~(PAGE_SIZE - 1);
}

// Linux's PAGE_ALIGN: 0 when it wraps.
static inline uint64_t pageUp(uint64_t address) {
    return pageDown(address + PAGE_SIZE - 1);
}

// The lowest address of the top half with 4-level paging, the kernel's half: addresses between the halves do not
// exist (they are not canonical).
static constexpr uint64_t TOP_HALF_START = 0xffff800000000000;
