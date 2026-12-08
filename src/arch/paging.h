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
// With the PAT bit, an index into the PAT register's eight memory types (Intel SDM vol. 3, the PAT section).
static constexpr uint64_t PAGE_WRITE_THROUGH = 1ull << 3;
static constexpr uint64_t PAGE_CACHE_DISABLE = 1ull << 4;
static constexpr uint64_t PAGE_ACCESSED = 1ull << 5;
static constexpr uint64_t PAGE_DIRTY = 1ull << 6;
// In a level-3 or level-2 entry: the entry maps a 1 GiB or 2 MiB page itself instead of pointing to a table.
static constexpr uint64_t PAGE_HUGE = 1ull << 7;
// Kept in the TLB across address-space switches: for the kernel's half, which every address space shares.
static constexpr uint64_t PAGE_GLOBAL = 1ull << 8;
// Bit 9, which the CPU leaves to software: the table this entry points to is shared by other entries
// (mm/page_table.h's pageTableMapRepeated), so freeing tables must keep it.
static constexpr uint64_t PAGE_SHARED_TABLE = 1ull << 9;
// In a 4 KiB leaf that is not present: a user page kept for a PROT_NONE region, Linux's _PAGE_PROTNONE, the global bit
// when present. Its address bits are stored flipped, as Linux's pgtable-invert.h: a CPU with L1TF reads its cache
// through the address even in an entry not present, and flipped it lies past any RAM.
static constexpr uint64_t PAGE_NONE = 1ull << 8;
static constexpr uint64_t PAGE_NO_EXECUTE = 1ull << 63;
// Bits 12-51: the physical address of the page or table (52 bits, the most x86-64 allows).
static constexpr uint64_t PAGE_ADDRESS_MASK = 0x000ffffffffff000;

// The page fault's error code (SDM figure 7-11), Linux's X86_PF_* bits: what the access was and why it faulted.
enum : uint64_t {
    PAGE_FAULT_PROTECTION = 1 << 0,
    PAGE_FAULT_WRITE = 1 << 1,
    PAGE_FAULT_USER = 1 << 2,
    PAGE_FAULT_RESERVED = 1 << 3,
    PAGE_FAULT_FETCH = 1 << 4,
    PAGE_FAULT_KEY = 1 << 5,
    PAGE_FAULT_RMP = 1ull << 31,
};

// How far each level's index sits in a virtual address: bits 39-47, 30-38, 21-29, 12-20.
static constexpr unsigned PAGE_LEVEL_SHIFTS[] = {39, 30, 21, 12};
static constexpr unsigned PAGE_LEVELS = 4;

// With 4-level paging, bits 48-63 must copy bit 47: other addresses fault.
static inline bool pageIsCanonical(uint64_t address) {
    uint64_t top = address >> 47;
    return top == 0 || top == 0x1ffff;
}

// The lower half, user space's; the top-level table's first 256 entries.
static inline bool pageIsUserHalf(uint64_t address) {
    return address >> 63 == 0;
}

// The lower half's end: what the top-level table's first 256 entries reach.
static constexpr uint64_t USER_HALF_END = 1ull << 47;

// The end of what user code may map, Linux's TASK_SIZE_MAX with 4-level paging: the lower half less its last page, so
// no user page touches the non-canonical hole (a SYSRET to an address there faults in the kernel on Intel).
static constexpr uint64_t USER_SPACE_END = USER_HALF_END - PAGE_SIZE;

// Linux's PAT layout (arch/x86/mm/pat/memtype.c): 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT, WT in slot 7 so
// an erratum dropping the PAT bit lands on UC, slower but correct. One byte a slot, as the IA32_PAT register holds it.
static constexpr uint64_t PAT_LAYOUT = 0x0407050600070106;
// The four types the kernel uses sit in slots 0-3, picked by write-through and cache-disable alone, so the same bits
// work in 4 KiB and huge pages, whose PAT bits sit in different places.
static constexpr uint64_t PAGE_TYPE_WRITE_BACK = 0;
static constexpr uint64_t PAGE_TYPE_WRITE_COMBINING = PAGE_WRITE_THROUGH;
static constexpr uint64_t PAGE_TYPE_UNCACHED_MINUS = PAGE_CACHE_DISABLE;
static constexpr uint64_t PAGE_TYPE_UNCACHED = PAGE_CACHE_DISABLE | PAGE_WRITE_THROUGH;
