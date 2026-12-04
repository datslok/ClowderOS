#include "lib/errno.h"
#include "lib/random.h"
#include "mm/buddy.h"
#include "stress_helpers.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t GIB = 1024 * MIB;

// The per-page array for RAM up to 4 GiB + 8 MiB, in a buffer: about 25 MB.
static constexpr uint64_t ARRAY_PAGES = (4 * GIB + 8 * MIB) / PAGE_SIZE;
static struct Page pages[ARRAY_PAGES];
static struct Buddy buddy;

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

// RAM [ZEROING_BASE, + 4 MiB) has bytes, for the zeroing tests; reaching any other page fails the test.
static constexpr uint64_t ZEROING_BASE = 4 * MIB;
static alignas(PAGE_SIZE) unsigned char ram[PAGE_BLOCK_PAGES * PAGE_SIZE];

static void *reach(void *, uint64_t physical) {
    REQUIRE(physical >= ZEROING_BASE && physical - ZEROING_BASE < sizeof(ram));
    return ram + (physical - ZEROING_BASE);
}

// The bad frees told, the last one's reason kept.
static unsigned badFrees;
static enum BuddyBadFree lastBadFree;

static void recordBadFree(void *, uint64_t, unsigned, enum BuddyBadFree why) {
    badFrees++;
    lastBadFree = why;
}

// The array filled for the map, as at boot, and an empty buddy over it, zeroing only when asked.
static void start(const struct BootMemoryRegion *regions, size_t count) {
    memset(pages, 0, sizeof(pages));
    pageArrayInit(pages, regions, count);
    const struct BuddySetup setup = {
        .pages = pages, .records = pageArrayRecords(regions, count), .reach = reach, .badFree = recordBadFree};
    buddyInit(&buddy, &setup);
    badFrees = 0;
}

// One usable region, handed to the buddy whole.
static void startWith(uint64_t base, uint64_t end) {
    const struct BootMemoryRegion regions[] = {{.base = base, .length = end - base, .type = BOOT_MEMORY_USABLE}};
    start(regions, 1);
    buddyAdd(&buddy, base, end);
}

static uint64_t allocate(unsigned order, unsigned flags) {
    uint64_t physical = 0;
    REQUIRE_EQUAL(buddyAllocate(&buddy, order, flags, &physical), 0);
    return physical;
}

static bool fails(unsigned order, unsigned flags) {
    uint64_t physical = 0;
    return buddyAllocate(&buddy, order, flags, &physical) == -ENOMEM;
}

TEST(addedMemoryIsFree) {
    startWith(4 * MIB, 12 * MIB);
    CHECK_EQUAL(buddyFreePages(&buddy), 2 * PAGE_BLOCK_PAGES);
    CHECK_EQUAL(buddyFreeLowPages(&buddy), 2 * PAGE_BLOCK_PAGES);
}

// Linux never hands out the first 1 MiB: some firmware writes there.
TEST(theFirstMibIsNeverHandedOut) {
    startWith(0, 2 * MIB);
    CHECK_EQUAL(buddyFreePages(&buddy), MIB / PAGE_SIZE);
    for (uint64_t page = 0; page < MIB / PAGE_SIZE; page++) {
        CHECK(allocate(0, 0) >= MIB);
    }
    CHECK(fails(0, 0));
}

TEST(aBlockStartsAtAMultipleOfItsSize) {
    startWith(4 * MIB, 8 * MIB);
    allocate(0, 0);
    uint64_t physical = allocate(3, 0);
    CHECK_EQUAL(physical % (8 * PAGE_SIZE), 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES - 1 - 8);
}

// One 4 MiB block split for a page leaves one free block of each order below 10.
TEST(splittingLeavesOneBlockOfEachSmallerOrder) {
    startWith(4 * MIB, 8 * MIB);
    allocate(0, 0);
    for (unsigned order = PAGE_MAX_ORDER; order-- > 0;) {
        allocate(order, 0);
    }
    CHECK_EQUAL(buddyFreePages(&buddy), 0u);
    CHECK(fails(0, 0));
}

// Every page handed out and given back in a scattered order merges back into whole 4 MiB blocks.
TEST(freeingEverythingMergesBackIntoWholeBlocks) {
    startWith(4 * MIB, 12 * MIB);
    static uint64_t handedOut[2 * PAGE_BLOCK_PAGES];
    for (uint64_t index = 0; index < COUNT(handedOut); index++) {
        handedOut[index] = allocate(0, 0);
    }
    CHECK(fails(0, 0));
    // 997 is prime, so stepping by it visits every index once.
    for (uint64_t step = 0, index = 0; step < COUNT(handedOut); step++, index = (index + 997) % COUNT(handedOut)) {
        buddyFree(&buddy, handedOut[index], 0);
    }
    CHECK_EQUAL(buddyFreePages(&buddy), 2 * PAGE_BLOCK_PAGES);
    allocate(PAGE_MAX_ORDER, 0);
    allocate(PAGE_MAX_ORDER, 0);
    CHECK(fails(0, 0));
}

// Only a free block's first page says free: a buddy merged into a bigger block no longer does, so a later free of
// that page cannot take it for a free block of its own.
TEST(aMergedBuddyNoLongerSaysFree) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t physical = allocate(0, 0);
    CHECK_EQUAL(pages[physical / PAGE_SIZE + 1].state, PAGE_FREE);
    buddyFree(&buddy, physical, 0);
    CHECK_EQUAL(pages[physical / PAGE_SIZE].state, PAGE_FREE);
    CHECK_EQUAL(pages[physical / PAGE_SIZE].order, PAGE_MAX_ORDER);
    CHECK(pages[physical / PAGE_SIZE + 1].state != PAGE_FREE);
    CHECK(pages[physical / PAGE_SIZE + 2].state != PAGE_FREE);
}

// A block's buddy across a hole is not free memory: no merging over it.
TEST(noMergingAcrossAHole) {
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 6 * MIB + PAGE_SIZE, .length = 2 * MIB - PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    start(regions, COUNT(regions));
    buddyAdd(&buddy, 4 * MIB, 6 * MIB);
    buddyAdd(&buddy, 6 * MIB + PAGE_SIZE, 8 * MIB);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES - 1);
    CHECK(fails(PAGE_MAX_ORDER, 0));
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER - 1, 0), 4 * MIB);
}

// Nor over RAM the buddy does not own, such as the kernel's.
TEST(noMergingIntoReservedRam) {
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 6 * MIB, .length = PAGE_SIZE, .type = BOOT_MEMORY_KERNEL_AND_MODULES},
        {.base = 6 * MIB + PAGE_SIZE, .length = 2 * MIB - PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    start(regions, COUNT(regions));
    buddyAdd(&buddy, 4 * MIB, 6 * MIB);
    buddyAdd(&buddy, 6 * MIB + PAGE_SIZE, 8 * MIB);
    CHECK(fails(PAGE_MAX_ORDER, 0));
    CHECK_EQUAL(pages[6 * MIB / PAGE_SIZE].state, PAGE_RESERVED);
}

static void startLowAndHigh(void) {
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * MIB, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 4 * GIB, .length = 8 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    start(regions, COUNT(regions));
    buddyAdd(&buddy, 4 * MIB, 8 * MIB);
    buddyAdd(&buddy, 4 * GIB, 4 * GIB + 8 * MIB);
}

// Memory below 4 GiB is kept for devices that cannot reach higher.
TEST(memoryAbove4GibGoesFirst) {
    startLowAndHigh();
    CHECK_EQUAL(buddyFreeLowPages(&buddy), PAGE_BLOCK_PAGES);
    CHECK(allocate(0, 0) >= 4 * GIB);
    CHECK(allocate(PAGE_MAX_ORDER, 0) >= 4 * GIB);
    CHECK_EQUAL(buddyFreeLowPages(&buddy), PAGE_BLOCK_PAGES);
}

TEST(theLowFlagStaysBelow4Gib) {
    startLowAndHigh();
    CHECK(allocate(0, BUDDY_LOW) < 4 * GIB);
    CHECK_EQUAL(buddyFreeLowPages(&buddy), PAGE_BLOCK_PAGES - 1);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER - 1, BUDDY_LOW), 4 * MIB + 2 * MIB);
    CHECK(fails(PAGE_MAX_ORDER - 1, BUDDY_LOW));
}

TEST(lowMemoryIsUsedWhenHighRunsOut) {
    startLowAndHigh();
    allocate(PAGE_MAX_ORDER, 0);
    allocate(PAGE_MAX_ORDER, 0);
    CHECK(allocate(PAGE_MAX_ORDER, 0) < 4 * GIB);
    CHECK(fails(0, 0));
}

TEST(aFreedLowBlockReturnsToTheLowPool) {
    startLowAndHigh();
    uint64_t physical = allocate(2, BUDDY_LOW);
    buddyFree(&buddy, physical, 2);
    CHECK_EQUAL(buddyFreeLowPages(&buddy), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER, BUDDY_LOW), 4 * MIB);
}

TEST(badOrdersAndFlagsAreEinval) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t physical = 0;
    CHECK_EQUAL(buddyAllocate(&buddy, PAGE_MAX_ORDER + 1, 0, &physical), -EINVAL);
    CHECK_EQUAL(buddyAllocate(&buddy, 0, 1u << 7, &physical), -EINVAL);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES);
}

TEST(runningOutIsEnomemAndTakesNothing) {
    startWith(4 * MIB, 6 * MIB);
    CHECK(fails(PAGE_MAX_ORDER, 0));
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES / 2);
}

// A range not on block boundaries is handed over in the largest blocks its pages' alignment allows.
TEST(anUnalignedRangeIsCutIntoAlignedBlocks) {
    startWith(4 * MIB + 3 * PAGE_SIZE, 8 * MIB);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES - 3);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER - 1, 0), 6 * MIB);
    CHECK_EQUAL(allocate(0, 0), 4 * MIB + 3 * PAGE_SIZE);
}

// A bad free is told why and frees nothing.
static void checkBadFree(uint64_t physical, unsigned order, enum BuddyBadFree why) {
    uint64_t freeBefore = buddyFreePages(&buddy);
    unsigned badBefore = badFrees;
    buddyFree(&buddy, physical, order);
    CHECK_EQUAL(badFrees, badBefore + 1);
    CHECK_EQUAL(lastBadFree, why);
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore);
}

TEST(aGoodFreeIsNotABadOne) {
    startWith(4 * MIB, 8 * MIB);
    buddyFree(&buddy, allocate(3, 0), 3);
    CHECK_EQUAL(badFrees, 0u);
}

TEST(freeingABlockTwiceIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t first = allocate(0, 0);
    allocate(0, 0);
    buddyFree(&buddy, first, 0);
    checkBadFree(first, 0, BUDDY_ALREADY_FREE);
}

// The page merged away stops being a block's first page: freeing it again is caught, not taken for a handed-out
// block.
TEST(freeingAPageMergedAwayIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t first = allocate(0, 0);
    uint64_t second = allocate(0, 0);
    REQUIRE_EQUAL(second, first + PAGE_SIZE);
    buddyFree(&buddy, second, 0);
    buddyFree(&buddy, first, 0);
    checkBadFree(second, 0, BUDDY_INSIDE_A_BLOCK);
    checkBadFree(first, 0, BUDDY_ALREADY_FREE);
}

TEST(freeingAPageInsideAHandedOutBlockIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t physical = allocate(3, 0);
    checkBadFree(physical + PAGE_SIZE, 0, BUDDY_INSIDE_A_BLOCK);
    checkBadFree(physical + 4 * PAGE_SIZE, 2, BUDDY_INSIDE_A_BLOCK);
}

TEST(freeingWithTheWrongOrderIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t physical = allocate(2, 0);
    checkBadFree(physical, 1, BUDDY_WRONG_ORDER);
    checkBadFree(physical, PAGE_MAX_ORDER + 1, BUDDY_BAD_ORDER);
    checkBadFree(physical + PAGE_SIZE, 1, BUDDY_MISALIGNED);
    checkBadFree(physical + 1, 0, BUDDY_MISALIGNED);
}

TEST(freeingMemoryNeverTheBuddysIsCaught) {
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 6 * MIB, .length = PAGE_SIZE, .type = BOOT_MEMORY_KERNEL_AND_MODULES},
    };
    start(regions, COUNT(regions));
    buddyAdd(&buddy, 4 * MIB, 6 * MIB);
    checkBadFree(6 * MIB, 0, BUDDY_RESERVED);
    checkBadFree(6 * MIB + PAGE_SIZE, 0, BUDDY_NOT_RAM);
    checkBadFree(MIB / 2, 0, BUDDY_NOT_RAM);
}

// Past the array's readable records nothing is read: in the kernel nothing is mapped there.
TEST(freeingPastTheRecordsIsCaughtWithoutReadingThem) {
    startWith(4 * MIB, 8 * MIB);
    pages[8 * MIB / PAGE_SIZE] = (struct Page){.state = PAGE_USED, .order = 0};
    checkBadFree(8 * MIB, 0, BUDDY_NOT_RAM);
}

static void fillRam(void) {
    memset(ram, 0xaa, sizeof(ram));
}

static bool zeroed(uint64_t physical, uint64_t size) {
    for (uint64_t index = 0; index < size; index++) {
        if (ram[physical - ZEROING_BASE + index] != 0) {
            return false;
        }
    }
    return true;
}

TEST(theZeroFlagZeroesTheWholeBlock) {
    startWith(ZEROING_BASE, ZEROING_BASE + sizeof(ram));
    fillRam();
    uint64_t physical = allocate(2, BUDDY_ZERO);
    CHECK(zeroed(physical, 4 * PAGE_SIZE));
    CHECK_EQUAL(ram[physical - ZEROING_BASE + 4 * PAGE_SIZE], 0xaa);
}

TEST(withoutTheFlagNothingIsZeroed) {
    startWith(ZEROING_BASE, ZEROING_BASE + sizeof(ram));
    fillRam();
    uint64_t physical = allocate(0, 0);
    CHECK_EQUAL(ram[physical - ZEROING_BASE], 0xaa);
}

// Linux's init_on_alloc: every block, flag or not.
TEST(zeroingEverythingZeroesEveryBlock) {
    startWith(ZEROING_BASE, ZEROING_BASE + sizeof(ram));
    buddy.setup.zeroEverything = true;
    fillRam();
    uint64_t physical = allocate(1, 0);
    CHECK(zeroed(physical, 2 * PAGE_SIZE));
}

TEST(badFreesHaveNames) {
    CHECK_EQUAL(buddyBadFreeName(BUDDY_ALREADY_FREE), "already free");
    CHECK_EQUAL(buddyBadFreeName(BUDDY_INSIDE_A_BLOCK), "not a block's first page");
    CHECK_EQUAL(buddyBadFreeName((enum BuddyBadFree)99), "unknown");
}

// Per-core caches: two cores, which one is running set by the test.
static struct BuddyCache caches[2];
static unsigned runningCore;

static unsigned coreNow(void *) {
    return runningCore;
}

// Caches in front of the buddy already started, with small numbers so a test sees them fill and empty.
static void useCaches(unsigned batch, unsigned high) {
    memset(caches, 0, sizeof(caches));
    runningCore = 0;
    buddy.setup.caches = caches;
    buddy.setup.cacheCount = COUNT(caches);
    buddy.setup.core = coreNow;
    buddy.setup.cacheBatch = batch;
    buddy.setup.cacheHigh = high;
}

TEST(aFreedPageWaitsInTheCoresCache) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    uint64_t physical = allocate(0, 0);
    buddyFree(&buddy, physical, 0);
    CHECK_EQUAL(pages[physical / PAGE_SIZE].state, PAGE_CACHED);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(allocate(0, 0), physical);
}

// As Linux's rmqueue_bulk: a batch of pages, at least two blocks, max(batch >> order, 2).
TEST(anEmptyCacheTakesABatch) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 16);
    allocate(0, 0);
    CHECK_EQUAL(buddyCachedPages(&buddy), 3u);
    allocate(2, 0);
    CHECK_EQUAL(buddyCachedPages(&buddy), 3u + 4);
    allocate(3, 0);
    CHECK_EQUAL(buddyCachedPages(&buddy), 3u + 4 + 8);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES - 1 - 4 - 8);
}

TEST(aFullCacheGivesItsOldestBack) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    uint64_t handedOut[16];
    for (unsigned index = 0; index < COUNT(handedOut); index++) {
        handedOut[index] = allocate(0, 0);
    }
    CHECK_EQUAL(buddyCachedPages(&buddy), 0u);
    for (unsigned index = 0; index < 8; index++) {
        buddyFree(&buddy, handedOut[index], 0);
    }
    CHECK_EQUAL(buddyCachedPages(&buddy), 4u);
    CHECK(pages[handedOut[0] / PAGE_SIZE].state != PAGE_CACHED);
    CHECK(pages[handedOut[3] / PAGE_SIZE].state != PAGE_CACHED);
    CHECK_EQUAL(pages[handedOut[4] / PAGE_SIZE].state, PAGE_CACHED);
    CHECK_EQUAL(pages[handedOut[7] / PAGE_SIZE].state, PAGE_CACHED);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES - 8);
}

TEST(eachCoreHasItsOwnCache) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    uint64_t physical = allocate(0, 0);
    buddyFree(&buddy, physical, 0);
    runningCore = 1;
    CHECK(allocate(0, 0) != physical);
    runningCore = 0;
    CHECK_EQUAL(allocate(0, 0), physical);
}

// No timer empties the caches: a request that finds nothing drains them all and tries again.
TEST(runningOutDrainsEveryCache) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    buddyFree(&buddy, allocate(0, 0), 0);
    runningCore = 1;
    buddyFree(&buddy, allocate(1, 0), 1);
    CHECK(buddyCachedPages(&buddy) > 0);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER, 0), 4 * MIB);
    CHECK_EQUAL(buddyCachedPages(&buddy), 0u);
    CHECK(fails(0, 0));
}

TEST(freeingACachedBlockTwiceIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    uint64_t physical = allocate(1, 0);
    buddyFree(&buddy, physical, 1);
    uint64_t cachedBefore = buddyCachedPages(&buddy);
    checkBadFree(physical, 1, BUDDY_ALREADY_FREE);
    checkBadFree(physical, 0, BUDDY_ALREADY_FREE);
    CHECK_EQUAL(buddyCachedPages(&buddy), cachedBefore);
}

TEST(blocksPastOrder3SkipTheCache) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 8);
    uint64_t physical = allocate(BUDDY_CACHE_ORDERS, 0);
    CHECK_EQUAL(buddyCachedPages(&buddy), 0u);
    buddyFree(&buddy, physical, BUDDY_CACHE_ORDERS);
    CHECK_EQUAL(buddyCachedPages(&buddy), 0u);
    CHECK_EQUAL(pages[physical / PAGE_SIZE].state, PAGE_FREE);
}

// A low page freed waits in the low pool's cache: ordinary requests still get memory above 4 GiB first.
TEST(theLowPoolHasItsOwnCache) {
    startLowAndHigh();
    useCaches(4, 8);
    uint64_t low = allocate(0, BUDDY_LOW);
    REQUIRE(low < 4 * GIB);
    buddyFree(&buddy, low, 0);
    CHECK_EQUAL(buddyFreeLowPages(&buddy), PAGE_BLOCK_PAGES);
    CHECK(allocate(0, 0) >= 4 * GIB);
    CHECK_EQUAL(allocate(0, BUDDY_LOW), low);
}

TEST(aBlockFromTheCacheIsZeroedToo) {
    startWith(ZEROING_BASE, ZEROING_BASE + sizeof(ram));
    useCaches(4, 8);
    buddy.setup.zeroEverything = true;
    uint64_t physical = allocate(0, 0);
    buddyFree(&buddy, physical, 0);
    fillRam();
    REQUIRE_EQUAL(allocate(0, 0), physical);
    CHECK(zeroed(physical, PAGE_SIZE));
}

// A reclaimer holding blocks of the buddy's, giving them all back when asked, and counting the times it was.
static uint64_t heldBlocks[PAGE_BLOCK_PAGES];
static unsigned heldOrders[PAGE_BLOCK_PAGES];
static unsigned heldCount;
static unsigned reclaimCalls;

static void hold(unsigned order) {
    heldOrders[heldCount] = order;
    heldBlocks[heldCount++] = allocate(order, 0);
}

static uint64_t giveHeldBack(void *) {
    reclaimCalls++;
    uint64_t pages = 0;
    while (heldCount > 0) {
        heldCount--;
        buddyFree(&buddy, heldBlocks[heldCount], heldOrders[heldCount]);
        pages += 1ull << heldOrders[heldCount];
    }
    return pages;
}

static uint64_t giveNothing(void *) {
    reclaimCalls++;
    return 0;
}

static struct BuddyReclaimer holder;
static struct BuddyReclaimer empty;

static void addReclaimers(bool withEmpty) {
    heldCount = 0;
    reclaimCalls = 0;
    holder = (struct BuddyReclaimer){.reclaim = giveHeldBack};
    empty = (struct BuddyReclaimer){.reclaim = giveNothing};
    buddyAddReclaimer(&buddy, &holder);
    if (withEmpty) {
        buddyAddReclaimer(&buddy, &empty);
    }
}

// As FreeBSD's and Haiku's low-memory handlers, not Linux's (which never reaches the slab): out of blocks, the buddy
// asks every reclaimer for pages back, then tries once more.
TEST(runningOutAsksEveryReclaimer) {
    startWith(4 * MIB, 8 * MIB);
    addReclaimers(true);
    hold(PAGE_MAX_ORDER);
    CHECK_EQUAL(allocate(0, 0), 4 * MIB);
    CHECK_EQUAL(reclaimCalls, 2u);
    CHECK_EQUAL(heldCount, 0u);
}

TEST(noReclaimerIsAskedWhileBlocksAreFree) {
    startWith(4 * MIB, 8 * MIB);
    addReclaimers(true);
    hold(0);
    allocate(0, 0);
    CHECK_EQUAL(reclaimCalls, 0u);
}

// Reclaimers giving nothing back leave -ENOMEM, asked once a request: no loop.
TEST(reclaimersWithNothingLeaveENOMEM) {
    startWith(4 * MIB, 8 * MIB);
    addReclaimers(true);
    allocate(PAGE_MAX_ORDER, 0);
    CHECK(fails(0, 0));
    CHECK_EQUAL(reclaimCalls, 2u);
}

// BUDDY_NO_RECLAIM, for a reclaimer's own requests: it could be asked to give back what it is working on.
TEST(theNoReclaimFlagAsksNoOne) {
    startWith(4 * MIB, 8 * MIB);
    addReclaimers(false);
    hold(PAGE_MAX_ORDER);
    CHECK(fails(0, BUDDY_NO_RECLAIM));
    CHECK_EQUAL(reclaimCalls, 0u);
    CHECK_EQUAL(heldCount, 1u);
}

// Pages given back land in the core's cache; the caches drained after the reclaimers, they merge into the block asked.
TEST(reclaimedPagesInTheCachesMerge) {
    startWith(4 * MIB, 8 * MIB);
    addReclaimers(false);
    for (unsigned page = 0; page < PAGE_BLOCK_PAGES; page++) {
        hold(0);
    }
    useCaches(4, 1024);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER, 0), 4 * MIB);
    CHECK_EQUAL(reclaimCalls, 1u);
    CHECK_EQUAL(buddyCachedPages(&buddy), 0u);
}

// Linux's /proc/buddyinfo counts: free blocks a pool and order, on the lists.
TEST(freeBlocksAreCountedByPoolAndOrder) {
    startWith(4 * MIB, 16 * MIB);
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, PAGE_MAX_ORDER), 3u);
    allocate(0, 0);
    for (unsigned order = 0; order < PAGE_MAX_ORDER; order++) {
        CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, order), 1u);
    }
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, PAGE_MAX_ORDER), 2u);
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_HIGH, PAGE_MAX_ORDER), 0u);
}

// Merging takes the halves off their counts: everything back is whole blocks again.
TEST(freeBlocksAfterMergingAreWholeBlocks) {
    startWith(4 * MIB, 12 * MIB);
    uint64_t first = allocate(3, 0);
    uint64_t second = allocate(0, 0);
    buddyFree(&buddy, first, 3);
    buddyFree(&buddy, second, 0);
    for (unsigned order = 0; order < PAGE_MAX_ORDER; order++) {
        CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, order), 0u);
    }
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, PAGE_MAX_ORDER), 2u);
}

// A block in a core's cache is not on the lists, as Linux's buddyinfo leaves out the per-cpu pages.
TEST(cachedBlocksAreNotCountedAsFreeBlocks) {
    startWith(4 * MIB, 8 * MIB);
    useCaches(4, 16);
    allocate(0, 0);
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, 0), 0u);
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, 1), 0u);
    CHECK_EQUAL(buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, 2), 1u);
}

// Linux's managed pages: what was handed to each pool, the first 1 MiB left out, kept whatever is allocated.
TEST(managedPagesAreWhatWasAdded) {
    startLowAndHigh();
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_LOW), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_HIGH), 2 * PAGE_BLOCK_PAGES);
    allocate(PAGE_MAX_ORDER, 0);
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_HIGH), 2 * PAGE_BLOCK_PAGES);
    startWith(0, 2 * MIB);
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_LOW), MIB / PAGE_SIZE);
}

// A page table's page the buddy handed out goes back as any block.
TEST(aTablePageTheBuddyHandedOutIsFreed) {
    startWith(4 * MIB, 8 * MIB);
    CHECK(!buddyFreeTablePage(&buddy, allocate(0, 0)));
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(badFrees, 0u);
}

// One the early allocator took from usable RAM before the buddy existed was never the buddy's: it is handed over as
// new RAM, counted as managed, and merges with its buddies.
TEST(anEarlyTablePageIsHandedOverAsNewRam) {
    const struct BootMemoryRegion regions[] = {{.base = 4 * MIB, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE}};
    start(regions, COUNT(regions));
    buddyAdd(&buddy, 4 * MIB, 6 * MIB);
    buddyAdd(&buddy, 6 * MIB + PAGE_SIZE, 8 * MIB);
    CHECK(buddyFreeTablePage(&buddy, 6 * MIB));
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_LOW), PAGE_BLOCK_PAGES);
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER, 0), 4 * MIB);
}

// Anything else is still a bad free: a page already free is not handed over a second time.
TEST(aTablePageFreedTwiceIsCaught) {
    startWith(4 * MIB, 8 * MIB);
    uint64_t physical = allocate(0, 0);
    buddyFreeTablePage(&buddy, physical);
    buddyFreeTablePage(&buddy, physical);
    CHECK_EQUAL(badFrees, 1u);
    CHECK_EQUAL(lastBadFree, BUDDY_ALREADY_FREE);
    CHECK_EQUAL(buddyManagedPages(&buddy, BUDDY_POOL_LOW), PAGE_BLOCK_PAGES);
}

// The stress test's model: the blocks handed out, and which of the RAM's pages they hold.
struct StressBlock {
    uint64_t physical;
    unsigned order;
    uint64_t key;
};

static struct StressBlock stressBlocks[PAGE_BLOCK_PAGES];
static unsigned stressBlockCount;
static bool stressPageHeld[PAGE_BLOCK_PAGES];

static uint64_t stressPageIndex(uint64_t physical) {
    return (physical - ZEROING_BASE) / PAGE_SIZE;
}

static void stressHold(uint64_t physical, unsigned order, bool held) {
    for (uint64_t page = 0; page < (1ull << order); page++) {
        stressPageHeld[stressPageIndex(physical) + page] = held;
    }
}

static bool stressAnyHeld(uint64_t physical, unsigned order) {
    for (uint64_t page = 0; page < (1ull << order); page++) {
        if (stressPageHeld[stressPageIndex(physical) + page]) {
            return true;
        }
    }
    return false;
}

// Whether a block of order fits among the pages not handed out: then the buddy, draining its caches when out, must
// find it, as every free page merges with its buddies.
static bool stressFits(unsigned order) {
    for (uint64_t physical = ZEROING_BASE; physical < ZEROING_BASE + sizeof(ram); physical += PAGE_SIZE << order) {
        if (!stressAnyHeld(physical, order)) {
            return true;
        }
    }
    return false;
}

static uint64_t stressHeldPages(void) {
    uint64_t held = 0;
    for (unsigned index = 0; index < stressBlockCount; index++) {
        held += 1ull << stressBlocks[index].order;
    }
    return held;
}

// The pages on the free lists, from their counts of blocks (Linux's nr_free).
static uint64_t stressListedPages(void) {
    uint64_t listed = 0;
    for (unsigned order = 0; order <= PAGE_MAX_ORDER; order++) {
        listed += buddyFreeBlocks(&buddy, BUDDY_POOL_LOW, order) << order;
    }
    return listed;
}

// Order k with chance 2^-(k+1), as small blocks are most of what the kernel asks for; order 10 takes the rest.
static unsigned stressOrder(struct Random *random) {
    unsigned order = 0;
    while (order < PAGE_MAX_ORDER && randomBelow(random, 2) == 0) {
        order++;
    }
    return order;
}

static void stressAllocate(struct Random *random) {
    unsigned order = stressOrder(random);
    unsigned flags = randomBelow(random, 4) == 0 ? BUDDY_ZERO : 0;
    uint64_t physical = 0;
    int error = buddyAllocate(&buddy, order, flags, &physical);
    if (error != 0) {
        REQUIRE_EQUAL(error, -ENOMEM);
        REQUIRE(!stressFits(order));
        return;
    }
    REQUIRE(physical >= ZEROING_BASE && physical + (PAGE_SIZE << order) <= ZEROING_BASE + sizeof(ram));
    REQUIRE_EQUAL(physical % (PAGE_SIZE << order), 0u);
    REQUIRE(!stressAnyHeld(physical, order));
    unsigned char *bytes = reach(nullptr, physical);
    if ((flags & BUDDY_ZERO) != 0) {
        REQUIRE_EQUAL(patternCheckZero(bytes, PAGE_SIZE << order), PATTERN_INTACT);
    }
    uint64_t key = randomU64(random);
    patternFill(bytes, PAGE_SIZE << order, physical, key);
    stressHold(physical, order, true);
    stressBlocks[stressBlockCount++] = (struct StressBlock){.physical = physical, .order = order, .key = key};
}

static void stressFree(unsigned index) {
    struct StressBlock block = stressBlocks[index];
    REQUIRE_EQUAL(patternCheck(reach(nullptr, block.physical), PAGE_SIZE << block.order, block.physical, block.key),
                  PATTERN_INTACT);
    buddyFree(&buddy, block.physical, block.order);
    stressHold(block.physical, block.order, false);
    stressBlocks[index] = stressBlocks[--stressBlockCount];
}

// 100,000 random requests and frees on two cores with Linux's cache sizes, against a model of the pages handed out:
// each block inside the RAM, aligned, holding no page already out, zeroed when asked, its pattern intact when freed;
// a request fails only when no block of its order is left; free and handed-out pages always add up, and so do the
// lists' block counts and the caches.
TEST(randomBuddyRequestsAndFreesMatchAModel) {
    startWith(ZEROING_BASE, ZEROING_BASE + sizeof(ram));
    useCaches(buddyCacheBatch(), buddyCacheHigh());
    memset(stressPageHeld, 0, sizeof(stressPageHeld));
    stressBlockCount = 0;
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {11};
    randomSeed(&random, seed);
    for (unsigned step = 0; step < STRESS_STEPS; step++) {
        runningCore = randomBelow(&random, COUNT(caches));
        if (stressBlockCount == 0 || randomBelow(&random, 2) == 0) {
            stressAllocate(&random);
        } else {
            stressFree(randomBelow(&random, stressBlockCount));
        }
        REQUIRE_EQUAL(buddyFreePages(&buddy) + stressHeldPages(), PAGE_BLOCK_PAGES);
        REQUIRE_EQUAL(stressListedPages() + buddyCachedPages(&buddy), buddyFreePages(&buddy));
        REQUIRE_EQUAL(badFrees, 0u);
    }
    while (stressBlockCount > 0) {
        stressFree(stressBlockCount - 1);
    }
    CHECK_EQUAL(allocate(PAGE_MAX_ORDER, 0), ZEROING_BASE);
}

// Linux's zone_batchsize: a 4096th of the pool, at most 64 pages, rounded to 2^k - 1: 63 from 1 GiB, 31 at 512 MiB,
// 1 for a pool too small to make one.
TEST(theBatchIsLinuxsForThePoolsSize) {
    CHECK_EQUAL(buddyLinuxBatch(GIB / PAGE_SIZE), 63u);
    CHECK_EQUAL(buddyLinuxBatch(64 * GIB / PAGE_SIZE), 63u);
    CHECK_EQUAL(buddyLinuxBatch(512 * MIB / PAGE_SIZE), 31u);
    CHECK_EQUAL(buddyLinuxBatch(4 * MIB / PAGE_SIZE), 1u);
}

// Linux's min_free_kbytes, sqrt(16 × KiB), from its own table: 512 KiB at 16 MiB, 11585 at 8 GiB (the table rounds
// to 11584); then low = min + max(min / 4, a thousandth of the pool).
TEST(theLowWatermarkIsLinuxs) {
    CHECK_EQUAL(buddyLinuxLowWatermark(16 * MIB / PAGE_SIZE, 16 * MIB / PAGE_SIZE), 128u + 32);
    CHECK_EQUAL(buddyLinuxLowWatermark(8 * GIB / PAGE_SIZE, 8 * GIB / PAGE_SIZE), 2896u + 2097);
}

// The minimum is split over the pools by their pages; each pool's gap is its own.
TEST(theWatermarkIsSplitOverThePools) {
    uint64_t low = 3 * GIB / PAGE_SIZE;
    uint64_t total = 8 * GIB / PAGE_SIZE;
    CHECK_EQUAL(buddyLinuxLowWatermark(low, total), 1086u + 786);
    CHECK_EQUAL(buddyLinuxLowWatermark(total - low, total), 1810u + 1310);
}

// Linux's clamps: 128 KiB at least, 256 MiB at most.
TEST(theMinimumIsClamped) {
    CHECK_EQUAL(buddyLinuxLowWatermark(64, 64), 32u + 8);
    uint64_t huge = 8ull * 1024 * GIB / PAGE_SIZE;
    CHECK_EQUAL(buddyLinuxLowWatermark(huge, huge), 65536u + huge * 10 / 10000);
}

// Linux's zone_highsize: the low watermark over the cores, at least 4 batches.
TEST(theHighMarkIsTheWatermarkOverTheCores) {
    CHECK_EQUAL(buddyLinuxHigh(1872, 4, 63), 468u);
    CHECK_EQUAL(buddyLinuxHigh(3120, 4, 63), 780u);
    CHECK_EQUAL(buddyLinuxHigh(100, 16, 63), 252u);
    CHECK_EQUAL(buddyLinuxHigh(100, 0, 1), 100u);
}

// Batch and high of 0: Linux's sizes from the pool's pages and the cores, set as RAM is added. 4 MiB on 2 cores: a
// batch of 1; min_free_kbytes 256, so a minimum of 64 pages, low 80, high 40.
TEST(zeroMeansLinuxsSizesForThePool) {
    const struct BootMemoryRegion regions[] = {{.base = 4 * MIB, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE}};
    start(regions, 1);
    useCaches(0, 0);
    buddy.setup.cores = 2;
    buddyAdd(&buddy, 4 * MIB, 8 * MIB);
    CHECK_EQUAL(buddy.cacheBatch[BUDDY_POOL_LOW], 1u);
    CHECK_EQUAL(buddy.cacheHigh[BUDDY_POOL_LOW], 40u);
    uint64_t handedOut[60];
    for (unsigned index = 0; index < COUNT(handedOut); index++) {
        handedOut[index] = allocate(0, 0);
    }
    for (unsigned index = 0; index < COUNT(handedOut); index++) {
        buddyFree(&buddy, handedOut[index], 0);
        CHECK(buddyCachedPages(&buddy) < 40);
    }
    CHECK_EQUAL(buddyCachedPages(&buddy), 39u);
}

// A reader of several counts holds the shared lock with interrupts off, as Linux's /proc/buddyinfo holds zone->lock.
TEST(statsHoldTheSharedLockWithInterruptsOff) {
    startWith(16 * MIB, 32 * MIB);
    uint64_t flags = buddyStatsBegin(&buddy);
    CHECK(!fakeInterruptsOn);
    CHECK(!spinTryLock(&buddy.lock));
    buddyStatsEnd(&buddy, flags);
    CHECK(fakeInterruptsOn);
    CHECK(spinTryLock(&buddy.lock));
    spinUnlock(&buddy.lock);
}
