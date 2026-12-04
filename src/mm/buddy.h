// The buddy allocator: physical memory in blocks of 2^order pages, orders 0-10 (4 KiB to 4 MiB), as Linux, FreeBSD's
// vm_phys, Asterinas and Haiku (docs/research/MEMORY.md). A free list per order, linked through the blocks' first
// records in the per-page array (mm/page_array.h); a block freed next to its free buddy merges with it, up to 4 MiB.
// Each allocation or free is at most 11 split or merge steps; idle costs nothing.
//
// No zones: memory below 4 GiB is a pool of its own, handed out last, kept for devices that cannot reach higher and
// asked for by BUDDY_LOW (Managarm's choice). No block straddles 4 GiB, a multiple of 4 MiB.
//
// In front, a cache per core and pool for orders 0-3, as Linux's per_cpu_pages: most allocations and frees touch only
// the core's own lists, never the shared ones (on 224 cores Linux's shared lock took 43.6% of cycles). A cache fills
// from the buddy a batch at a time and gives back a batch, its oldest blocks, past its high mark. No timer drains
// them, unlike Linux, so idle costs nothing: a request that finds no block asks the reclaimers (the slab) for pages,
// drains every cache and tries once more.
#pragma once

#include "arch/spinlock.h"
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
    // No reclaimer asked when no block is free: for a reclaimer's own requests, as asked inside one it could give back
    // what it is working on (ours; Linux's slab is never asked).
    BUDDY_NO_RECLAIM = 1u << 2,
};

// Linux's shrinker at its simplest: asked, when no block is free, to give back what it can; returns the pages it gave
// back. Linked through itself, so registering takes no memory.
struct BuddyReclaimer {
    uint64_t (*reclaim)(void *context);
    void *context;
    struct BuddyReclaimer *next;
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

// The orders a core's cache holds: 0-3, as Linux's PAGE_ALLOC_COSTLY_ORDER; bigger blocks are rare.
static constexpr unsigned BUDDY_CACHE_ORDERS = 4;

// Linux's per_cpu_pages sizes, a pool standing for a zone: blocks move between a cache and the buddy a batch at a time
// (63 pages from 1 GiB); a cache past its high mark gives a batch back. The mark is Linux's high_min, the pool's low
// watermark over the cores, at least 4 batches; Linux's tuning up to an eighth of the pool comes with reclaim.

// Linux's zone_batchsize: a 4096th of the pool's pages, at most 64, rounded down to 2^k - 1; 1 at least.
unsigned buddyLinuxBatch(uint64_t poolPages);

// Linux's low watermark for a pool of the buddy's totalPages: min_free_kbytes = sqrt(16 × KiB of all), 128 KiB to
// 256 MiB (calculate_min_free_kbytes), its pages split over the pools by size, plus the larger of a quarter of that
// and a thousandth of the pool (watermark_scale_factor 10; __setup_per_zone_wmarks).
uint64_t buddyLinuxLowWatermark(uint64_t poolPages, uint64_t totalPages);

// Linux's zone_highsize: lowWatermark over the cores (0 counts as 1), at least 4 batches.
unsigned buddyLinuxHigh(uint64_t lowWatermark, unsigned cores, unsigned batch);

// One core's cache: for each pool and order a list, linked through the blocks' first records (PAGE_CACHED), newest
// first, so the oldest go back. Its lock, as Linux's per_cpu_pages since 5.19, is uncontended but when another core
// drains it as memory runs out, so the line stays in its own core's cache; 140 bytes.
// Cache-line aligned, so neighbouring cores' caches in one array share no line (Linux's are per-CPU data).
struct BuddyCache {
    alignas(64) struct SpinLock lock;
    struct Page *newest[BUDDY_POOLS][BUDDY_CACHE_ORDERS];
    struct Page *oldest[BUDDY_POOLS][BUDDY_CACHE_ORDERS];
    uint32_t pages[BUDDY_POOLS];
};

struct BuddySetup {
    // The per-page array: the layout's pageArrayStart in the kernel (mm/layout.h), a buffer in the tests.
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
    // One cache per core, zeroed, and the core running now, an index into them. Without caches every request goes to
    // the shared lists.
    struct BuddyCache *caches;
    unsigned cacheCount;
    unsigned (*core)(void *context);
    // Pages moved at a time, and the pages a cache's pool may hold before a batch goes back; 0 for Linux's sizes from
    // the pool's pages and the cores (buddyLinuxBatch, buddyLinuxHigh).
    unsigned cacheBatch;
    unsigned cacheHigh;
    // The cores the caches' pages are split over: those that run.
    unsigned cores;
};

// The shared lists and counts are under lock, Linux's zone->lock, taken with interrupts off; a cache's lock comes
// first when both are held. A cache moves a batch under one hold, so the shared lock is taken once a batch, not a page.
struct Buddy {
    struct BuddySetup setup;
    struct SpinLock lock;
    // The first free block of each order, nullptr for none.
    struct Page *free[BUDDY_POOLS][PAGE_MAX_ORDER + 1];
    uint64_t freePages[BUDDY_POOLS];
    // The blocks on each list, and the pages buddyAdd handed to each pool: Linux's nr_free and managed pages.
    uint64_t freeBlocks[BUDDY_POOLS][PAGE_MAX_ORDER + 1];
    uint64_t managedPages[BUDDY_POOLS];
    // Each pool's batch and high mark in use: setup's, or Linux's, set again as RAM is added, as Linux's
    // setup_per_zone_wmarks on memory added. Written under lock, read without it.
    unsigned cacheBatch[BUDDY_POOLS];
    unsigned cacheHigh[BUDDY_POOLS];
    struct BuddyReclaimer *reclaimers;
};

// Empty, over the array setup names.
void buddyInit(struct Buddy *buddy, const struct BuddySetup *setup);

// Hands RAM [base, end) to the allocator: its whole pages, whose records are reserved, in the largest blocks their
// alignment allows, each merging with free buddies. Pages below the first 1 MiB are never handed out (Linux reserves
// them: some firmware writes there).
void buddyAdd(struct Buddy *buddy, uint64_t base, uint64_t end);

// A page table's page given back: one buddyAllocate handed out is freed; one the early allocator made before the
// buddy existed, its record reserved, is handed over as new RAM, as Linux's free_reserved_page: then true.
bool buddyFreeTablePage(struct Buddy *buddy, uint64_t physical);

// A block of 2^order pages at a multiple of its size, from above 4 GiB first, or only below it with BUDDY_LOW; zeroed
// with BUDDY_ZERO or zeroEverything: 0 and its physical address; -EINVAL for an order past 10 or an unknown flag;
// -ENOMEM when no block is free, every reclaimer asked (unless BUDDY_NO_RECLAIM) and the caches drained.
int buddyAllocate(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical);

// Asked, once a request that finds no free block, before the caches are drained; once each.
void buddyAddReclaimer(struct Buddy *buddy, struct BuddyReclaimer *reclaimer);

// Gives back a block buddyAllocate handed out, with the same order. Anything else (a double free, a page inside a
// block, the wrong order, memory never the buddy's) goes to setup's badFree and frees nothing, as Haiku and Asterinas
// refuse it: a few compares, always on.
void buddyFree(struct Buddy *buddy, uint64_t physical, unsigned order);

// The record of the page holding physical; nullptr past setup's records, where nothing may be read.
struct Page *buddyPage(const struct Buddy *buddy, uint64_t physical);

// What a bad free was, for a panic's message.
const char *buddyBadFreeName(enum BuddyBadFree why);

// Linux's init_on_alloc=, a boolean, on by default: whether the kernel's buddy sets zeroEverything. Linux measured
// "<1%, some synthetic up to 7%" (docs/research/MEMORY.md).
bool buddyInitOnAlloc(void);
// pcp_batch= and pcp_high= (Linux's names inside, not its command line): the kernel's cacheBatch and cacheHigh; 0, the
// default, for Linux's sizes, as Linux's percpu_pagelist_high_fraction=0.
unsigned buddyCacheBatch(void);
unsigned buddyCacheHigh(void);
extern const struct SettingsTable buddySettings;

// Free pages, the caches' included: for statistics, as it reads every core's cache.
uint64_t buddyFreePages(const struct Buddy *buddy);
uint64_t buddyFreeLowPages(const struct Buddy *buddy);
// The pages held in every core's caches.
uint64_t buddyCachedPages(const struct Buddy *buddy);
// The free blocks of 2^order pages on pool's lists, the caches' left out, as Linux's /proc/buddyinfo.
uint64_t buddyFreeBlocks(const struct Buddy *buddy, enum BuddyPool pool, unsigned order);

// The shared lock held while a reader takes several counts, so they agree, as Linux holds zone->lock for
// /proc/buddyinfo; interrupts off until buddyStatsEnd. Not from a cache's lock, which comes first.
uint64_t buddyStatsBegin(struct Buddy *buddy);
void buddyStatsEnd(struct Buddy *buddy, uint64_t flags);

// The pages buddyAdd handed to pool, used or free: Linux's managed pages, which MemTotal sums.
uint64_t buddyManagedPages(const struct Buddy *buddy, enum BuddyPool pool);
