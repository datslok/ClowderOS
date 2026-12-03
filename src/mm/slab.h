// The slab allocator and kmalloc: small sizes in slabs, blocks of 1-8 pages from the buddy cut into equal slots, as
// Bonwick's slab, Linux's SLUB, FreeBSD's UMA and Haiku (docs/research/MEMORY.md). Linux's classes: powers of two from
// 8 B to 8 KiB, and 96 and 192; anything bigger is a block of the buddy's, up to its 4 MiB. A free slot holds the
// address of the next free one, near its middle as Linux's, encoded with a secret; one bit a slot says whether it is
// handed out, so every bad or double free is caught (the user's choice, Nov 26, 2026), and another whether it is on
// its slab's free list, so every link read is checked to lead to one.
//
// In front, per-core magazines, Bonwick's and Linux's sheaves: a core keeps a main and a spare stack of free slots a
// class, so most requests and frees touch only its own stacks. Behind them each class keeps a store of at most 10 full
// stacks and the empty ones, Bonwick's depot and Linux's barn, through which slots move between cores. A request is a
// pop and a bit, a free a few checks, a bit and a push.
//
// A class keeps Linux's min_partial of empty slabs for the next burst; past them an empty slab goes back to the buddy.
// Idle costs nothing, as nothing drains on a timer: running out, the slab or the buddy (whose reclaimer it is) drains
// every magazine and kept slab, and tries once more; each core empties its own magazines, asked by the others.
#pragma once

#include "lib/random.h"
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

// Linux's MAX_FULL_SHEAVES: the full stacks a class's store keeps. Linux's MAX_EMPTY_SHEAVES, also 10, is left out:
// an empty one comes to the store only for a full one taken, so the two together stay within 10.
static constexpr unsigned SLAB_STORE_FULL = 10;

// Linux's MIN_PARTIAL and MAX_PARTIAL: a class keeps max(5, min(10, log2(size) / 2)) empty slabs.
static constexpr unsigned SLAB_KEEP_EMPTY_LEAST = 5;
static constexpr unsigned SLAB_KEEP_EMPTY_MOST = 10;

// A free slot in a magazine, with its slab's first record, so a request sets its bit without looking the slab up.
struct SlabEntry {
    unsigned char *slot;
    struct Page *head;
};

// A magazine: a stack of free slots of one class, Linux's slab_sheaf, itself a slot of a class.
struct SlabSheaf {
    struct SlabSheaf *next;
    uint32_t count;
    struct SlabEntry entries[];
};

// One core's magazines, Linux's slub_percpu_sheaves: a main and a spare a class, nullptr until first used, the spare
// empty, full or nullptr. Touched by its own core only, with interrupts off, so no lock, as Linux's local lock and
// FreeBSD's and Haiku's: other cores are asked to empty theirs (slabDrain). With the slots this core
// handed out less those it took back, by class (negative when it frees more than it hands out): a count on every core
// would bounce one cache line between them on every request. 312 bytes.
// Cache-line aligned, as the buddy's caches, so neighbouring cores share no line.
struct SlabMagazines {
    alignas(64) struct SlabSheaf *main[SLAB_CLASSES];
    struct SlabSheaf *spare[SLAB_CLASSES];
    int64_t slotsUsed[SLAB_CLASSES];
};

// One class's slabs. Its lists, its slabs' free lists and counts, and its store are under lock, taken with interrupts
// off and held around one step (a slot, a magazine's fill, a magazine to or from the store), never with another
// class's: a magazine is a slot of another class, or of its own. Linux keeps two, the node's list_lock and the barn's;
// each is taken once a magazine's worth of requests, so one is not where cores wait. A slot's handed-out bit is
// outside it, set and cleared atomically.
struct SlabCache {
    struct SpinLock lock;
    uint32_t size;
    // A slab's slots, its order, and where a free slot keeps the next's address: Linux's offset, the middle rounded
    // down to 8 bytes, so a small overflow from the slot before does not reach it.
    uint32_t slots;
    uint32_t linkOffset;
    uint8_t order;
    // Linux's s->random: a link is stored XORed with it and its own address, byte-swapped, so an overflow cannot
    // write a usable one.
    uint64_t secret;
    // The slabs with a slot handed out and a free one, then those with none handed out, linked through their first
    // records. Requests take from the first, so the empty stay whole to give back.
    struct Page *partial;
    struct Page *emptySlabs;
    uint32_t emptySlabCount;
    // Linux's min_partial, but of empty slabs only: Linux counts the partly used too, so a busy cache keeps none and
    // goes back and forth to the buddy at a slab's edge.
    uint32_t keepEmpty;
    uint64_t slabs;
    // Slots handed out by slabAllocate (the magazines' own included), their bit set; in magazines, theirs clear. Only
    // without magazines; with them each core counts its own (slabSlotsUsed sums them).
    uint64_t slotsUsed;
    // A magazine's slots: Linux's calculate_sheaf_capacity, rounded up so a magazine fills a class.
    uint32_t sheafCapacity;
    // The class's store, linked through the magazines' next: shared by every core, under lock.
    struct SlabSheaf *fullSheaves;
    struct SlabSheaf *emptySheaves;
    uint32_t fullCount;
    uint32_t emptyCount;
};

struct SlabSetup {
    struct Buddy *buddy;
    // A physical address's bytes, and back: the direct map, a buffer in the tests; physicalOf false for an address
    // not in it.
    void *(*reach)(void *context, uint64_t physical);
    bool (*physicalOf)(void *context, const void *address, uint64_t *physical);
    // Told of a bad free, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, const void *address, enum SlabBadFree why);
    // Told of a free slot whose link leads to no slot on its slab's free list (an overflow or a use after free wrote
    // over it): the slot is handed out, the rest of the list dropped. The kernel panics.
    void (*corruptLink)(void *context, const void *slot, const void *link);
    // The running core's generator (lib/random.h), for the secrets.
    struct Random *(*random)(void *context);
    void *context;
    // Linux's init_on_alloc: every slot zeroed as it is handed out.
    bool zeroEverything;
    // The cores, for Linux's slab sizes: room for 4 × (fls(cores) + 1) slots, or a slab of 8 pages (calculate_order).
    unsigned cores;
    // Magazines a core, zeroed, and the core running now, an index into them. Without them every request and free
    // goes to the slabs.
    struct SlabMagazines *magazines;
    unsigned magazineCount;
    unsigned (*core)(void *context);
    // Every other core runs slabDrainThisCore, waited for: the kernel's call-function interrupt (smp/kernel_call.h),
    // which runs nowhere when interrupts are off here. nullptr while one core runs.
    void (*drainOthers)(void *context);
};

struct Slab {
    struct SlabSetup setup;
    // Registered with the buddy by slabInit: slabDrain when it runs out.
    struct BuddyReclaimer reclaimer;
    struct SlabCache caches[SLAB_CLASSES];
    // Pages of kmalloc blocks too big for a class.
    uint64_t largePages;
};

// Empty caches, each class's slab order and slots by Linux's rule: the smallest order that holds the slots asked for
// and wastes at most a sixteenth. The slab becomes one of its buddy's reclaimers: once a buddy, as it stays listed.
void slabInit(struct Slab *slab, const struct SlabSetup *setup);

// size bytes, from the running core's magazine, aligned to the class's size when a power of two (to 32 for 96, 64 for
// 192); a block of the buddy's, page-aligned, past 8 KiB. ZERO_SIZE_PTR for 0; nullptr past KMALLOC_MAX_SIZE, for an
// unknown flag or when memory runs out. Zeroed with __GFP_ZERO or zeroEverything.
void *slabAllocate(struct Slab *slab, size_t size, gfp_t flags);

// Gives back what slabAllocate handed out; nullptr and ZERO_SIZE_PTR are ignored, as Linux's. Anything else goes to
// setup's badFree and frees nothing. A slot goes to the running core's magazine; one coming back to its slab, the
// slab's last, leaves the slab empty, kept or past keepEmpty given back to the buddy.
void slabFree(struct Slab *slab, const void *address);

// What a bad free was, for a panic's message.
const char *slabBadFreeName(enum SlabBadFree why);

// This core's magazines, then every other core's, each by its own core (drainOthers), and every store back to the
// slabs, the magazines freed; then every empty slab, the kept ones too, back to the buddy: returns the pages given
// back. No core reaches into another's magazines, so their fast path keeps no lock, as FreeBSD's DRAIN_CPU binding
// itself to each core in turn. Cores that cannot be asked, as this one's interrupts are off, keep theirs.
uint64_t slabDrain(struct Slab *slab);

// This core's magazines back to their slabs and freed, with interrupts off: what drainOthers runs on each core.
void slabDrainThisCore(struct Slab *slab);

// The pages held in slabs and kmalloc blocks.
uint64_t slabPages(const struct Slab *slab);
// The free slots in magazines, every core's and the stores': for statistics, as it reads them all.
uint64_t slabCachedSlots(struct Slab *slab);
// The slots of class handed out and not yet freed, every core's counts summed: for statistics.
int64_t slabSlotsUsed(const struct Slab *slab, unsigned class);

// The kernel's heap, Linux's names, on the slab kmallocUse names: nullptr from kmalloc before it is named.
void kmallocUse(struct Slab *slab);
void *kmalloc(size_t size, gfp_t flags);
void *kzalloc(size_t size, gfp_t flags);
void kfree(const void *address);
