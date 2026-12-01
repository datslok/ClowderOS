// The kernel's own stress test on real pages (docs/research/STRESS.md), run by the boot test's test-stress switch,
// never in a normal boot. Every free page taken in blocks of each order, 10 down to 0 and 10 once more, each block
// patterned from its address (lib/pattern.h), checked and given back: one block in 64 whole, the rest in each page's
// first and last words, for speed. Then random kmalloc and vmalloc requests, each patterned whole and checked on free.
// Its cost grows with RAM: each round touches every free page once.
#pragma once

#include "lib/random.h"
#include "mm/buddy.h"

#include <stddef.h>
#include <stdint.h>

// The rounds over every free page: orders 10 to 0, then 10 again, which finds pages the rounds before left unmerged.
static constexpr unsigned MEMORY_STRESS_ROUNDS = PAGE_MAX_ORDER + 2;

struct MemoryStressRound {
    unsigned order;
    uint64_t blocks;
};

struct MemoryStressPages {
    struct MemoryStressRound rounds[MEMORY_STRESS_ROUNDS];
    // buddyFreePages before the first round and after the last.
    uint64_t freeBefore;
    uint64_t freeAfter;
    // What went wrong, nullptr when nothing did; and where, for a block whose bytes changed.
    const char *problem;
    uint64_t physical;
    unsigned order;
    size_t offset;
};

// The rounds over buddy's free pages, reached through its setup's reach, each block's key from random: 0, or -EIO with
// result's problem set. Every block handed out must be zeroed when the buddy zeroes everything; each round must end
// with no block of its order or above on the lists, everything given back must count as free again, and the last
// round must take every page the first did.
int memoryStressPages(struct Buddy *buddy, struct Random *random, struct MemoryStressPages *result);

struct MemoryStressHeap {
    uint64_t kmallocs;
    uint64_t vmallocs;
    // As MemoryStressPages's: the block whose bytes changed, and its size.
    const char *problem;
    const void *address;
    size_t size;
    size_t offset;
};

// Steps random kmalloc and vmalloc requests and frees, as kmallocUse and vmallocUse set them up, each block patterned
// and checked when freed, every block freed at the end: 0, or -EIO with result's problem set.
int memoryStressHeap(struct Random *random, unsigned steps, struct MemoryStressHeap *result);
