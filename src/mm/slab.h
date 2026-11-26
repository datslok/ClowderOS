// The slab allocator and kmalloc: small sizes in slabs, blocks of 1-8 pages from the buddy cut into equal slots, as
// Bonwick's slab, Linux's SLUB, FreeBSD's UMA and Haiku (docs/research/MEMORY.md). Linux's classes: powers of two from
// 8 B to 8 KiB, and 96 and 192; anything bigger is a block of the buddy's, up to its 4 MiB. A free slot holds the
// address of the next free one, near its middle as Linux's; one bit a slot says whether it is handed out, so every
// bad or double free is caught (the user's choice, Nov 26, 2026). A request is a pop and a bit, a free a few checks,
// a push and a bit; idle costs nothing. One core until phase 3, which adds per-core magazines.
#pragma once

#include "mm/buddy.h"

#include <stddef.h>
#include <stdint.h>

// Linux's allocation flags: GFP_KERNEL, and __GFP_ZERO for zeroed memory.
typedef unsigned gfp_t;
enum : gfp_t {
    GFP_KERNEL = 0,
    __GFP_ZERO = BUDDY_ZERO,
};

static constexpr unsigned SLAB_CLASSES = 13;
// Linux's KMALLOC_MAX_CACHE_SIZE: the largest class; bigger goes to the buddy.
static constexpr size_t SLAB_LARGEST_CLASS = 8192;
// A slab's largest order: 8 pages, Linux's slub_max_order (PAGE_ALLOC_COSTLY_ORDER).
static constexpr unsigned SLAB_MAX_ORDER = 3;
// Linux's KMALLOC_MAX_SIZE: the buddy's largest block.
static constexpr size_t KMALLOC_MAX_SIZE = (size_t)PAGE_SIZE << PAGE_MAX_ORDER;
// Linux's ZERO_SIZE_PTR, what kmalloc(0) returns: any use faults, as nothing is mapped there; kfree takes it.
#define ZERO_SIZE_PTR ((void *)16)

// What was wrong with a free the slab refused.
enum SlabBadFree {
    // Not in a slab or a kmalloc block: memory that was never kmalloc's, or a block given back already.
    SLAB_NOT_KMALLOC,
    // In a slab or a kmalloc block, but not at a slot's or the block's start.
    SLAB_NOT_A_SLOT,
    SLAB_ALREADY_FREE,
};

// One class's slabs.
struct SlabCache {
    uint32_t size;
    // A slab's slots, its order, and where a free slot keeps the next's address: Linux's offset, the middle rounded
    // down to 8 bytes, so a small overflow from the slot before does not reach it.
    uint32_t slots;
    uint32_t linkOffset;
    uint8_t order;
    // The slabs with a free slot, linked through their first records.
    struct Page *partial;
    uint64_t slabs;
    uint64_t slotsUsed;
};

struct SlabSetup {
    struct Buddy *buddy;
    // A physical address's bytes, and back: the direct map, a buffer in the tests; physicalOf false for an address
    // not in it.
    void *(*reach)(void *context, uint64_t physical);
    bool (*physicalOf)(void *context, const void *address, uint64_t *physical);
    // Told of a bad free, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, const void *address, enum SlabBadFree why);
    void *context;
    // Linux's init_on_alloc: every slot zeroed as it is handed out.
    bool zeroEverything;
    // The cores, for Linux's slab sizes: room for 4 × (fls(cores) + 1) slots, or a slab of 8 pages (calculate_order).
    unsigned cores;
};

struct Slab {
    struct SlabSetup setup;
    struct SlabCache caches[SLAB_CLASSES];
    // Pages of kmalloc blocks too big for a class.
    uint64_t largePages;
};

// Empty caches, each class's slab order and slots by Linux's rule: the smallest order that holds the slots asked for
// and wastes at most a sixteenth.
void slabInit(struct Slab *slab, const struct SlabSetup *setup);

// size bytes, aligned to the class's size when a power of two (to 32 for 96, 64 for 192); a block of the buddy's,
// page-aligned, past 8 KiB. ZERO_SIZE_PTR for 0; nullptr past KMALLOC_MAX_SIZE, for an unknown flag or when memory
// runs out. Zeroed with __GFP_ZERO or zeroEverything.
void *slabAllocate(struct Slab *slab, size_t size, gfp_t flags);

// Gives back what slabAllocate handed out; nullptr and ZERO_SIZE_PTR are ignored, as Linux's. Anything else goes to
// setup's badFree and frees nothing. A slab whose last slot comes back goes back to the buddy.
void slabFree(struct Slab *slab, const void *address);

// What a bad free was, for a panic's message.
const char *slabBadFreeName(enum SlabBadFree why);

// The pages held in slabs and kmalloc blocks.
uint64_t slabPages(const struct Slab *slab);

// The kernel's heap, Linux's names, on the slab kmallocUse names: nullptr from kmalloc before it is named.
void kmallocUse(struct Slab *slab);
void *kmalloc(size_t size, gfp_t flags);
void *kzalloc(size_t size, gfp_t flags);
void kfree(const void *address);
