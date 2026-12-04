#include "mm/buddy.h"

#include "lib/errno.h"
#include "lib/memory.h"
#include "mm/layout.h"

static bool initOnAlloc = true;
static int cacheBatch;
static int cacheHigh;

// A batch up to 4 MiB, a whole block; a cache's high mark up to 256 MiB; 0 for Linux's.
static const struct Setting BUDDY_SETTINGS[] = {
    {.name = "init_on_alloc", .type = SETTING_BOOL, .variable = &initOnAlloc},
    {.name = "pcp_batch", .type = SETTING_INTEGER, .variable = &cacheBatch, .minimum = 0, .maximum = PAGE_BLOCK_PAGES},
    {.name = "pcp_high",
     .type = SETTING_INTEGER,
     .variable = &cacheHigh,
     .minimum = 0,
     .maximum = 64 * PAGE_BLOCK_PAGES},
};
const struct SettingsTable buddySettings = SETTINGS_TABLE(BUDDY_SETTINGS);

bool buddyInitOnAlloc(void) {
    return initOnAlloc;
}

unsigned buddyCacheBatch(void) {
    return (unsigned)cacheBatch;
}

unsigned buddyCacheHigh(void) {
    return (unsigned)cacheHigh;
}

unsigned buddyLinuxBatch(uint64_t poolPages) {
    uint64_t batch = poolPages >> 12;
    if (batch > 64) {
        batch = 64;
    }
    if (batch <= 1) {
        return 1;
    }
    batch += batch / 2;
    uint64_t power = 1;
    while (power * 2 <= batch) {
        power *= 2;
    }
    return (unsigned)(power - 1);
}

// Linux's int_sqrt: the largest root whose square is at most value, a bit at a time.
static uint64_t intSqrt(uint64_t value) {
    uint64_t root = 0;
    for (uint64_t bit = 1ull << 31; bit != 0; bit >>= 1) {
        uint64_t trial = root | bit;
        if (trial * trial <= value) {
            root = trial;
        }
    }
    return root;
}

// Linux's min_free_kbytes limits, KiB.
static constexpr uint64_t MIN_FREE_LEAST_KIB = 128;
static constexpr uint64_t MIN_FREE_MOST_KIB = 262144;
// Linux's watermark_scale_factor: the gap between watermarks, in ten-thousandths of the pool.
static constexpr uint64_t WATERMARK_SCALE_FACTOR = 10;

uint64_t buddyLinuxLowWatermark(uint64_t poolPages, uint64_t totalPages) {
    if (totalPages == 0) {
        return 0;
    }
    uint64_t pageKib = PAGE_SIZE / 1024;
    uint64_t minFreeKib = intSqrt(totalPages * pageKib * 16);
    minFreeKib = minFreeKib < MIN_FREE_LEAST_KIB ? MIN_FREE_LEAST_KIB : minFreeKib;
    minFreeKib = minFreeKib > MIN_FREE_MOST_KIB ? MIN_FREE_MOST_KIB : minFreeKib;
    uint64_t least = minFreeKib / pageKib * poolPages / totalPages;
    uint64_t gap = poolPages * WATERMARK_SCALE_FACTOR / 10000;
    return least + (least / 4 > gap ? least / 4 : gap);
}

unsigned buddyLinuxHigh(uint64_t lowWatermark, unsigned cores, unsigned batch) {
    uint64_t high = lowWatermark / (cores == 0 ? 1 : cores);
    uint64_t least = 4ull * batch;
    high = high < least ? least : high;
    return high > UINT32_MAX ? UINT32_MAX : (unsigned)high;
}

// Each pool's batch and high mark from setup's, else Linux's from its pages now. Under the buddy's lock.
static void sizeCaches(struct Buddy *buddy) {
    uint64_t total = buddy->managedPages[BUDDY_POOL_HIGH] + buddy->managedPages[BUDDY_POOL_LOW];
    for (unsigned pool = 0; pool < BUDDY_POOLS; pool++) {
        uint64_t pages = buddy->managedPages[pool];
        unsigned batch = buddy->setup.cacheBatch != 0 ? buddy->setup.cacheBatch : buddyLinuxBatch(pages);
        unsigned high = buddy->setup.cacheHigh != 0
                            ? buddy->setup.cacheHigh
                            : buddyLinuxHigh(buddyLinuxLowWatermark(pages, total), buddy->setup.cores, batch);
        __atomic_store_n(&buddy->cacheBatch[pool], batch, __ATOMIC_RELAXED);
        __atomic_store_n(&buddy->cacheHigh[pool], high, __ATOMIC_RELAXED);
    }
}

// The sizes in use; setup's read again, so a test may set them once the buddy has its RAM.
static unsigned batchOf(const struct Buddy *buddy, enum BuddyPool pool) {
    unsigned batch = buddy->setup.cacheBatch;
    return batch != 0 ? batch : __atomic_load_n(&buddy->cacheBatch[pool], __ATOMIC_RELAXED);
}

static unsigned highOf(const struct Buddy *buddy, enum BuddyPool pool) {
    unsigned high = buddy->setup.cacheHigh;
    return high != 0 ? high : __atomic_load_n(&buddy->cacheHigh[pool], __ATOMIC_RELAXED);
}

static enum BuddyPool poolOf(uint64_t page) {
    return page * PAGE_SIZE < BUDDY_LOW_END ? BUDDY_POOL_LOW : BUDDY_POOL_HIGH;
}

// The block at page goes first on its order's list: the most recently freed is reused first, likeliest in the caches.
static void push(struct Buddy *buddy, enum BuddyPool pool, uint64_t page, unsigned order) {
    struct Page *record = &buddy->setup.pages[page];
    struct Page *first = buddy->free[pool][order];
    *record = (struct Page){.next = first, .previous = nullptr, .state = PAGE_FREE, .order = (uint8_t)order};
    if (first != nullptr) {
        first->previous = record;
    }
    buddy->free[pool][order] = record;
    buddy->freeBlocks[pool][order]++;
}

static void unlink(struct Buddy *buddy, enum BuddyPool pool, struct Page *record) {
    buddy->freeBlocks[pool][record->order]--;
    if (record->previous != nullptr) {
        record->previous->next = record->next;
    } else {
        buddy->free[pool][record->order] = record->next;
    }
    if (record->next != nullptr) {
        record->next->previous = record->previous;
    }
}

// Frees the block of 2^order pages at page, merged with its buddy while that is a free block of the same order; the
// upper half's first page is then inside the merged block. The buddy's record is always mapped: the per-page array
// holds whole 4 MiB blocks (mm/page_array.h), and a hole's or a reserved page's record never says free.
static void freeBlock(struct Buddy *buddy, uint64_t page, unsigned order) {
    enum BuddyPool pool = poolOf(page);
    buddy->freePages[pool] += 1ull << order;
    while (order < PAGE_MAX_ORDER) {
        struct Page *other = &buddy->setup.pages[page ^ (1ull << order)];
        if (other->state != PAGE_FREE || other->order != order) {
            break;
        }
        unlink(buddy, pool, other);
        buddy->setup.pages[page | (1ull << order)].state = PAGE_INSIDE;
        page &= ~(1ull << order);
        order++;
    }
    push(buddy, pool, page, order);
}

// The smallest free block of at least 2^order pages in pool, split down to that size, the upper halves freed.
static int take(struct Buddy *buddy, enum BuddyPool pool, unsigned order, uint64_t *physical) {
    unsigned found = order;
    while (found <= PAGE_MAX_ORDER && buddy->free[pool][found] == nullptr) {
        found++;
    }
    if (found > PAGE_MAX_ORDER) {
        return -ENOMEM;
    }
    struct Page *record = buddy->free[pool][found];
    unlink(buddy, pool, record);
    uint64_t page = (uint64_t)(record - buddy->setup.pages);
    while (found > order) {
        found--;
        push(buddy, pool, page + (1ull << found), found);
    }
    record->state = PAGE_USED;
    record->order = (uint8_t)order;
    buddy->freePages[pool] -= 1ull << order;
    *physical = page * PAGE_SIZE;
    return 0;
}

// The running core's cache; nullptr without caches.
static struct BuddyCache *cacheNow(const struct Buddy *buddy) {
    if (buddy->setup.cacheCount == 0) {
        return nullptr;
    }
    return &buddy->setup.caches[buddy->setup.core(buddy->setup.context)];
}

static void cachePush(struct BuddyCache *cache, enum BuddyPool pool, struct Page *record, unsigned order) {
    struct Page *newest = cache->newest[pool][order];
    *record = (struct Page){.next = newest, .previous = nullptr, .state = PAGE_CACHED, .order = (uint8_t)order};
    if (newest != nullptr) {
        newest->previous = record;
    } else {
        cache->oldest[pool][order] = record;
    }
    cache->newest[pool][order] = record;
    cache->pages[pool] += 1u << order;
}

static void cacheUnlink(struct BuddyCache *cache, enum BuddyPool pool, struct Page *record) {
    unsigned order = record->order;
    if (record->previous != nullptr) {
        record->previous->next = record->next;
    } else {
        cache->newest[pool][order] = record->next;
    }
    if (record->next != nullptr) {
        record->next->previous = record->previous;
    } else {
        cache->oldest[pool][order] = record->previous;
    }
    cache->pages[pool] -= 1u << order;
}

// As Linux's rmqueue_bulk: max(batch >> order, 2) blocks from the pool's lists, fewer when they run out, under one
// hold of the shared lock. The cache's lock is held, so interrupts are already off.
static void cacheFill(struct Buddy *buddy, struct BuddyCache *cache, enum BuddyPool pool, unsigned order) {
    unsigned blocks = batchOf(buddy, pool) >> order;
    if (blocks < 2) {
        blocks = 2;
    }
    spinLock(&buddy->lock);
    for (unsigned block = 0; block < blocks; block++) {
        uint64_t physical = 0;
        if (take(buddy, pool, order, &physical) != 0) {
            break;
        }
        cachePush(cache, pool, &buddy->setup.pages[physical / PAGE_SIZE], order);
    }
    spinUnlock(&buddy->lock);
}

static int cacheTake(struct Buddy *buddy, struct BuddyCache *cache, enum BuddyPool pool, unsigned order,
                     uint64_t *physical) {
    if (cache->newest[pool][order] == nullptr) {
        cacheFill(buddy, cache, pool, order);
    }
    struct Page *record = cache->newest[pool][order];
    if (record == nullptr) {
        return -ENOMEM;
    }
    cacheUnlink(cache, pool, record);
    record->state = PAGE_USED;
    *physical = (uint64_t)(record - buddy->setup.pages) * PAGE_SIZE;
    return 0;
}

// Gives the cache's oldest blocks in pool back to the buddy, an order at a time in turn as Linux's
// free_pcppages_bulk, until it holds keep pages or fewer, under one hold of the shared lock. The cache's lock is
// held, so interrupts are already off.
static void cacheDrain(struct Buddy *buddy, struct BuddyCache *cache, enum BuddyPool pool, uint64_t keep) {
    spinLock(&buddy->lock);
    for (unsigned order = 0; cache->pages[pool] > keep; order = (order + 1) % BUDDY_CACHE_ORDERS) {
        struct Page *record = cache->oldest[pool][order];
        if (record != nullptr) {
            cacheUnlink(cache, pool, record);
            freeBlock(buddy, (uint64_t)(record - buddy->setup.pages), order);
        }
    }
    spinUnlock(&buddy->lock);
}

// Every core's caches back to the buddy, so their blocks can merge: whether any held a page. Another core's cache is
// drained from here under its lock, as Linux's drain_all_pages does since its caches have one.
static bool drainCaches(struct Buddy *buddy) {
    bool drained = false;
    for (unsigned core = 0; core < buddy->setup.cacheCount; core++) {
        struct BuddyCache *cache = &buddy->setup.caches[core];
        uint64_t flags = spinLockIrqSave(&cache->lock);
        for (unsigned pool = 0; pool < BUDDY_POOLS; pool++) {
            drained |= cache->pages[pool] != 0;
            cacheDrain(buddy, cache, pool, 0);
        }
        spinUnlockIrqRestore(&cache->lock, flags);
    }
    return drained;
}

// From pool, through the running core's cache for the orders it holds.
static int takeFrom(struct Buddy *buddy, enum BuddyPool pool, unsigned order, uint64_t *physical) {
    struct BuddyCache *cache = cacheNow(buddy);
    int error = 0;
    if (cache != nullptr && order < BUDDY_CACHE_ORDERS) {
        uint64_t flags = spinLockIrqSave(&cache->lock);
        error = cacheTake(buddy, cache, pool, order, physical);
        spinUnlockIrqRestore(&cache->lock, flags);
        return error;
    }
    uint64_t flags = spinLockIrqSave(&buddy->lock);
    error = take(buddy, pool, order, physical);
    spinUnlockIrqRestore(&buddy->lock, flags);
    return error;
}

// Above 4 GiB first, unless the flags ask for below.
static int takeAny(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical) {
    if ((flags & BUDDY_LOW) == 0 && takeFrom(buddy, BUDDY_POOL_HIGH, order, physical) == 0) {
        return 0;
    }
    return takeFrom(buddy, BUDDY_POOL_LOW, order, physical);
}

void buddyInit(struct Buddy *buddy, const struct BuddySetup *setup) {
    *buddy = (struct Buddy){.setup = *setup};
    sizeCaches(buddy);
}

void buddyAdd(struct Buddy *buddy, uint64_t base, uint64_t end) {
    if (base < LOWEST_USABLE_ADDRESS) {
        base = LOWEST_USABLE_ADDRESS;
    }
    uint64_t page = (base + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t endPage = end / PAGE_SIZE;
    uint64_t flags = spinLockIrqSave(&buddy->lock);
    while (page < endPage) {
        unsigned order = 0;
        while (order < PAGE_MAX_ORDER && page % (2ull << order) == 0 && page + (2ull << order) <= endPage) {
            order++;
        }
        for (uint64_t inside = page + 1; inside < page + (1ull << order); inside++) {
            buddy->setup.pages[inside].state = PAGE_INSIDE;
        }
        buddy->managedPages[poolOf(page)] += 1ull << order;
        freeBlock(buddy, page, order);
        page += 1ull << order;
    }
    sizeCaches(buddy);
    spinUnlockIrqRestore(&buddy->lock, flags);
}

// Released, so a core walking the list (reclaim, without the lock) sees the reclaimer whole.
void buddyAddReclaimer(struct Buddy *buddy, struct BuddyReclaimer *reclaimer) {
    uint64_t flags = spinLockIrqSave(&buddy->lock);
    reclaimer->next = buddy->reclaimers;
    __atomic_store_n(&buddy->reclaimers, reclaimer, __ATOMIC_RELEASE);
    spinUnlockIrqRestore(&buddy->lock, flags);
}

// Every reclaimer asked: whether any gave a page back.
static bool reclaim(struct Buddy *buddy) {
    uint64_t pages = 0;
    for (struct BuddyReclaimer *reclaimer = __atomic_load_n(&buddy->reclaimers, __ATOMIC_ACQUIRE); reclaimer != nullptr;
         reclaimer = reclaimer->next) {
        pages += reclaimer->reclaim(reclaimer->context);
    }
    return pages != 0;
}

// Out of blocks: the reclaimers first, as FreeBSD's and Haiku's low-memory handlers, whose pages may land in the
// caches; then the caches drained, so everything merges; then once more.
int buddyAllocate(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical) {
    if (order > PAGE_MAX_ORDER || (flags & ~(BUDDY_LOW | BUDDY_ZERO | BUDDY_NO_RECLAIM)) != 0) {
        return -EINVAL;
    }
    int error = takeAny(buddy, order, flags, physical);
    if (error != 0) {
        bool reclaimed = (flags & BUDDY_NO_RECLAIM) == 0 && reclaim(buddy);
        if (drainCaches(buddy) || reclaimed) {
            error = takeAny(buddy, order, flags, physical);
        }
    }
    if (error != 0) {
        return error;
    }
    if (buddy->setup.zeroEverything || (flags & BUDDY_ZERO) != 0) {
        memset(buddy->setup.reach(buddy->setup.context, *physical), 0, PAGE_SIZE << order);
    }
    return 0;
}

// Whether a free of the block at page of order is one buddyAllocate handed out; why not otherwise. Records past
// setup.records are never read: in the kernel nothing is mapped there.
static bool freeIsGood(const struct Buddy *buddy, uint64_t physical, unsigned order, enum BuddyBadFree *why) {
    if (order > PAGE_MAX_ORDER) {
        *why = BUDDY_BAD_ORDER;
        return false;
    }
    if (physical % (PAGE_SIZE << order) != 0) {
        *why = BUDDY_MISALIGNED;
        return false;
    }
    uint64_t page = physical / PAGE_SIZE;
    if (page >= buddy->setup.records) {
        *why = BUDDY_NOT_RAM;
        return false;
    }
    const struct Page *record = &buddy->setup.pages[page];
    if (record->state == PAGE_ABSENT) {
        *why = BUDDY_NOT_RAM;
    } else if (record->state == PAGE_RESERVED) {
        *why = BUDDY_RESERVED;
    } else if (record->state == PAGE_FREE || record->state == PAGE_CACHED) {
        *why = BUDDY_ALREADY_FREE;
    } else if (record->state == PAGE_INSIDE) {
        *why = BUDDY_INSIDE_A_BLOCK;
    } else if (record->order != order) {
        *why = BUDDY_WRONG_ORDER;
    } else {
        return true;
    }
    return false;
}

void buddyFree(struct Buddy *buddy, uint64_t physical, unsigned order) {
    enum BuddyBadFree why = BUDDY_BAD_ORDER;
    if (!freeIsGood(buddy, physical, order, &why)) {
        buddy->setup.badFree(buddy->setup.context, physical, order, why);
        return;
    }
    uint64_t page = physical / PAGE_SIZE;
    // Claimed in one atomic step: of two cores freeing the block at once, the second finds it no longer handed out
    // and is refused, as freeIsGood refuses a cached block. Until it is pushed, no merge takes it.
    enum PageState used = PAGE_USED;
    if (!__atomic_compare_exchange_n(&buddy->setup.pages[page].state, &used, PAGE_CACHED, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED)) {
        buddy->setup.badFree(buddy->setup.context, physical, order, BUDDY_ALREADY_FREE);
        return;
    }
    struct BuddyCache *cache = cacheNow(buddy);
    if (cache == nullptr || order >= BUDDY_CACHE_ORDERS) {
        uint64_t flags = spinLockIrqSave(&buddy->lock);
        freeBlock(buddy, page, order);
        spinUnlockIrqRestore(&buddy->lock, flags);
        return;
    }
    enum BuddyPool pool = poolOf(page);
    uint64_t flags = spinLockIrqSave(&cache->lock);
    cachePush(cache, pool, &buddy->setup.pages[page], order);
    uint64_t held = cache->pages[pool];
    unsigned batch = batchOf(buddy, pool);
    if (held >= highOf(buddy, pool)) {
        cacheDrain(buddy, cache, pool, held > batch ? held - batch : 0);
    }
    spinUnlockIrqRestore(&cache->lock, flags);
}

// A reserved record is trusted to be an early table's, as Linux's free_reserved_page trusts its callers: the kernel
// image and the loader's pages are reserved too, but no table lies in them.
bool buddyFreeTablePage(struct Buddy *buddy, uint64_t physical) {
    uint64_t page = physical / PAGE_SIZE;
    bool early =
        physical % PAGE_SIZE == 0 && page < buddy->setup.records && buddy->setup.pages[page].state == PAGE_RESERVED;
    if (early) {
        buddyAdd(buddy, physical, physical + PAGE_SIZE);
        return true;
    }
    buddyFree(buddy, physical, 0);
    return false;
}

struct Page *buddyPage(const struct Buddy *buddy, uint64_t physical) {
    uint64_t page = physical / PAGE_SIZE;
    return page < buddy->setup.records ? &buddy->setup.pages[page] : nullptr;
}

const char *buddyBadFreeName(enum BuddyBadFree why) {
    switch (why) {
    case BUDDY_BAD_ORDER:
        return "an order past 10";
    case BUDDY_MISALIGNED:
        return "not at a multiple of its size";
    case BUDDY_NOT_RAM:
        return "not RAM";
    case BUDDY_RESERVED:
        return "never the buddy's";
    case BUDDY_ALREADY_FREE:
        return "already free";
    case BUDDY_INSIDE_A_BLOCK:
        return "not a block's first page";
    case BUDDY_WRONG_ORDER:
        return "not the order it was handed out with";
    }
    return "unknown";
}

static uint64_t cachedIn(const struct Buddy *buddy, enum BuddyPool pool) {
    uint64_t pages = 0;
    for (unsigned core = 0; core < buddy->setup.cacheCount; core++) {
        pages += buddy->setup.caches[core].pages[pool];
    }
    return pages;
}

uint64_t buddyFreePages(const struct Buddy *buddy) {
    return buddyFreeLowPages(buddy) + buddy->freePages[BUDDY_POOL_HIGH] + cachedIn(buddy, BUDDY_POOL_HIGH);
}

uint64_t buddyFreeLowPages(const struct Buddy *buddy) {
    return buddy->freePages[BUDDY_POOL_LOW] + cachedIn(buddy, BUDDY_POOL_LOW);
}

uint64_t buddyCachedPages(const struct Buddy *buddy) {
    return cachedIn(buddy, BUDDY_POOL_HIGH) + cachedIn(buddy, BUDDY_POOL_LOW);
}

uint64_t buddyFreeBlocks(const struct Buddy *buddy, enum BuddyPool pool, unsigned order) {
    return buddy->freeBlocks[pool][order];
}

uint64_t buddyManagedPages(const struct Buddy *buddy, enum BuddyPool pool) {
    return buddy->managedPages[pool];
}

uint64_t buddyStatsBegin(struct Buddy *buddy) {
    return spinLockIrqSave(&buddy->lock);
}

void buddyStatsEnd(struct Buddy *buddy, uint64_t flags) {
    spinUnlockIrqRestore(&buddy->lock, flags);
}
