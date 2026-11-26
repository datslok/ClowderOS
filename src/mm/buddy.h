// The buddy allocator: physical memory in blocks of 2^order pages, orders 0-10 (4 KiB to 4 MiB), as Linux, FreeBSD's
// vm_phys, Asterinas and Haiku (docs/research/MEMORY.md). A free list per order, linked through the blocks' first
// records in the per-page array (mm/page_array.h); a block freed next to its free buddy merges with it, up to 4 MiB.
// Each allocation or free is at most 11 split or merge steps; idle costs nothing.
//
// No zones: memory below 4 GiB is a pool of its own, handed out last, kept for devices that cannot reach higher and
// asked for by BUDDY_LOW (Managarm's choice). No block straddles 4 GiB, a multiple of 4 MiB.
#pragma once

#include "mm/page_array.h"
#include "settings/settings.h"

#include <stdint.h>

static constexpr uint64_t BUDDY_LOW_END = 4ull << 30;

enum BuddyPool { BUDDY_POOL_HIGH, BUDDY_POOL_LOW, BUDDY_POOLS };

// Allocation flags.
enum : unsigned {
    // Below 4 GiB, for devices that address only 32 bits (Linux's GFP_DMA32).
    BUDDY_LOW = 1u << 0,
    // Zeroed, whatever zeroEverything says (Linux's __GFP_ZERO).
    BUDDY_ZERO = 1u << 1,
};

// What was wrong with a free the buddy refused.
enum BuddyBadFree {
    BUDDY_BAD_ORDER,
    BUDDY_MISALIGNED,
    BUDDY_NOT_RAM,
    BUDDY_RESERVED,
    BUDDY_ALREADY_FREE,
    BUDDY_INSIDE_A_BLOCK,
    BUDDY_WRONG_ORDER,
};

struct BuddySetup {
    // The per-page array: PAGE_ARRAY_START in the kernel, a buffer in the tests.
    struct Page *pages;
    // Records [0, records) can be read (pageArrayRecords); a free past them is not RAM.
    uint64_t records;
    // Where a block's bytes are reached to zero them: the direct map, a buffer in the tests.
    void *(*reach)(void *context, uint64_t physical);
    // Told of a bad free, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, uint64_t physical, unsigned order, enum BuddyBadFree why);
    void *context;
    // Linux's init_on_alloc: every block zeroed as it is handed out, so no data leaks from its last owner.
    bool zeroEverything;
};

struct Buddy {
    struct BuddySetup setup;
    // The first free block of each order, nullptr for none.
    struct Page *free[BUDDY_POOLS][PAGE_MAX_ORDER + 1];
    uint64_t freePages[BUDDY_POOLS];
};

// Empty, over the array setup names.
void buddyInit(struct Buddy *buddy, const struct BuddySetup *setup);

// Hands RAM [base, end) to the allocator: its whole pages, whose records are reserved, in the largest blocks their
// alignment allows, each merging with free buddies. Pages below the first 1 MiB are never handed out (Linux reserves
// them: some firmware writes there).
void buddyAdd(struct Buddy *buddy, uint64_t base, uint64_t end);

// A block of 2^order pages at a multiple of its size, from above 4 GiB first, or only below it with BUDDY_LOW; zeroed
// with BUDDY_ZERO or zeroEverything: 0 and its physical address; -EINVAL for an order past 10 or an unknown flag;
// -ENOMEM when no block is free.
int buddyAllocate(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical);

// Gives back a block buddyAllocate handed out, with the same order. Anything else (a double free, a page inside a
// block, the wrong order, memory never the buddy's) goes to setup's badFree and frees nothing, as Haiku and Asterinas
// refuse it: a few compares, always on.
void buddyFree(struct Buddy *buddy, uint64_t physical, unsigned order);

// What a bad free was, for a panic's message.
const char *buddyBadFreeName(enum BuddyBadFree why);

// Linux's init_on_alloc=, a boolean, on by default: whether the kernel's buddy sets zeroEverything. Linux measured
// "<1%, some synthetic up to 7%" (docs/research/MEMORY.md).
bool buddyInitOnAlloc(void);
extern const struct SettingsTable buddySettings;

uint64_t buddyFreePages(const struct Buddy *buddy);
uint64_t buddyFreeLowPages(const struct Buddy *buddy);
