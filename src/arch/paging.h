// x86-64's 4-level page tables: each level a 4 KiB page of 512 entries; an entry holds a physical address and the
// bits below (Intel SDM vol. 3, 4.5; AMD APM vol. 2, 5.3).
#pragma once

#include "arch/page.h"

#include <stdint.h>

static constexpr uint64_t PAGE_TABLE_ENTRIES = 512;
static constexpr uint64_t PAGE_SIZE_2M = 2 * 1024 * 1024;
static constexpr uint64_t PAGE_SIZE_1G = 1024 * 1024 * 1024;

static constexpr uint64_t PAGE_PRESENT = 1ull << 0;
static constexpr uint64_t PAGE_WRITE = 1ull << 1;
static constexpr uint64_t PAGE_USER = 1ull << 2;
static constexpr uint64_t PAGE_ACCESSED = 1ull << 5;
static constexpr uint64_t PAGE_DIRTY = 1ull << 6;
// In a level-3 or level-2 entry: the entry maps a 1 GiB or 2 MiB page itself instead of pointing to a table.
static constexpr uint64_t PAGE_HUGE = 1ull << 7;
// Kept in the TLB across address-space switches: for the kernel's half, which every address space shares.
static constexpr uint64_t PAGE_GLOBAL = 1ull << 8;
static constexpr uint64_t PAGE_NO_EXECUTE = 1ull << 63;
// Bits 12-51: the physical address of the page or table (52 bits, the most x86-64 allows).
static constexpr uint64_t PAGE_ADDRESS_MASK = 0x000ffffffffff000;

// How far each level's index sits in a virtual address: bits 39-47, 30-38, 21-29, 12-20.
static constexpr unsigned PAGE_LEVEL_SHIFTS[] = {39, 30, 21, 12};
static constexpr unsigned PAGE_LEVELS = 4;

// With 4-level paging, bits 48-63 must copy bit 47: other addresses fault.
static inline bool pageIsCanonical(uint64_t address) {
    uint64_t top = address >> 47;
    return top == 0 || top == 0x1ffff;
}
