#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/random.h"
#include "mm/layout.h"
#include "mm/vmalloc_area.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static constexpr uint64_t START = VMALLOC_FIXED_START;
static constexpr uint64_t PAGES = 64;
static constexpr uint64_t SIZE = PAGES * PAGE_SIZE;

static struct VmallocArea area;
// Records handed out and not yet back; records still to hand out before running out (-1 for no end).
static int liveRecords;
static int recordsLeft;
static unsigned badFrees;
static uint64_t badFreeAddress;

// Never under the area's lock: a purge from the buddy's reclaim, inside this allocation, takes it.
static struct VmallocRange *allocateRecord(void *context) {
    (void)context;
    REQUIRE_EQUAL(area.lock.value, 0u);
    if (recordsLeft == 0) {
        return nullptr;
    }
    recordsLeft = recordsLeft > 0 ? recordsLeft - 1 : recordsLeft;
    liveRecords++;
    return testGrow(nullptr, sizeof(struct VmallocRange));
}

static void freeRecord(void *context, struct VmallocRange *record) {
    (void)context;
    liveRecords--;
    free(record);
}

static void badFree(void *context, uint64_t address) {
    (void)context;
    badFrees++;
    badFreeAddress = address;
}

// The purge's flushes: pages flushed one by one, whole flushes, and the flushes seen by the last giveBack.
static uint64_t flushedPages[PAGES];
static unsigned flushedPageCount;
static unsigned flushedAllCount;
static bool othersReachable;
// What giveBack was told, in order, and the flushes done when each came; the pages each gives back.
static constexpr unsigned MOST_GIVEN = 8;
static void *givenOwners[MOST_GIVEN];
static enum VmallocUse givenUses[MOST_GIVEN];
static unsigned flushesAtGiveBack[MOST_GIVEN];
static unsigned givenCount;
static uint64_t pagesEachGives;
static uint64_t waitingMost;

static void flushPage(void *context, uint64_t virtual) {
    (void)context;
    REQUIRE(flushedPageCount < PAGES);
    flushedPages[flushedPageCount++] = virtual;
}

static void flushAll(void *context) {
    (void)context;
    flushedAllCount++;
}

// The other cores flush nothing of their own here; whether they could be asked is what matters.
static bool runOnOthers(void *context, void (*run)(void *argument), void *argument) {
    (void)context;
    (void)run;
    (void)argument;
    return othersReachable;
}

static const struct TlbOps tlb = {.flushPage = flushPage, .flushAll = flushAll, .runOnOthers = runOnOthers};

static uint64_t giveBack(void *context, enum VmallocUse use, void *owner) {
    (void)context;
    REQUIRE(givenCount < MOST_GIVEN);
    givenOwners[givenCount] = owner;
    givenUses[givenCount] = use;
    flushesAtGiveBack[givenCount++] = flushedPageCount + flushedAllCount;
    return pagesEachGives;
}

static uint64_t mostWaiting(void *context) {
    (void)context;
    return waitingMost;
}

static void startArea(uint64_t pages) {
    liveRecords = 0;
    recordsLeft = -1;
    badFrees = 0;
    flushedPageCount = 0;
    flushedAllCount = 0;
    othersReachable = true;
    givenCount = 0;
    pagesEachGives = 0;
    waitingMost = UINT64_MAX;
    const struct VmallocSetup setup = {
        .start = START,
        .size = pages * PAGE_SIZE,
        .allocateRecord = allocateRecord,
        .freeRecord = freeRecord,
        .badFree = badFree,
        .tlb = &tlb,
        .giveBack = giveBack,
        .waitingMost = mostWaiting,
    };
    REQUIRE_EQUAL(vmallocAreaInit(&area, &setup), 0);
}

static const struct VmallocRange *rangeOf(const struct RbNode *node) {
    return RB_ENTRY(node, struct VmallocRange, node);
}

static uint64_t largestOf(const struct RbNode *node) {
    return node != nullptr ? rangeOf(node)->largestBelow : 0;
}

// Every free node's largest range below, checked from the leaves up.
static void checkLargest(const struct RbNode *node) {
    if (node == nullptr) {
        return;
    }
    checkLargest(node->left);
    checkLargest(node->right);
    const struct VmallocRange *range = rangeOf(node);
    uint64_t largest = range->end - range->start;
    largest = largestOf(node->left) > largest ? largestOf(node->left) : largest;
    largest = largestOf(node->right) > largest ? largestOf(node->right) : largest;
    REQUIRE_EQUAL(range->largestBelow, largest);
}

// The free and busy ranges in order: each non-empty and page-aligned, free ones never touching, and together the
// whole area with no gap or overlap; the counts and records agree.
static void check(void) {
    checkLargest(area.free.root);
    const struct RbNode *free = rbFirst(&area.free);
    const struct RbNode *busy = rbFirst(&area.busy);
    uint64_t at = area.setup.start;
    uint64_t freeBytes = 0;
    uint64_t busyRanges = 0;
    int records = 0;
    bool lastWasFree = false;
    while (free != nullptr || busy != nullptr) {
        bool takeFree = busy == nullptr || (free != nullptr && rangeOf(free)->start < rangeOf(busy)->start);
        const struct VmallocRange *range = rangeOf(takeFree ? free : busy);
        REQUIRE_EQUAL(range->start, at);
        REQUIRE(range->end > range->start);
        REQUIRE_EQUAL(range->end % PAGE_SIZE, 0u);
        if (takeFree) {
            REQUIRE(!lastWasFree);
            freeBytes += range->end - range->start;
            free = rbNext(free);
        } else {
            busyRanges++;
            busy = rbNext(busy);
        }
        lastWasFree = takeFree;
        at = range->end;
        records++;
    }
    REQUIRE_EQUAL(at, area.setup.start + area.setup.size);
    REQUIRE_EQUAL(area.freeBytes, freeBytes);
    REQUIRE_EQUAL(area.busyRanges, busyRanges);
    REQUIRE_EQUAL(liveRecords, records);
}

static uint64_t reserve(uint64_t size, uint64_t align, uint64_t phase) {
    uint64_t address = 0;
    REQUIRE_EQUAL(vmallocAreaReserve(&area, size, align, phase, &address), 0);
    check();
    return address;
}

TEST(aNewAreaIsOneFreeRange) {
    startArea(PAGES);
    check();
    CHECK_EQUAL(area.freeBytes, SIZE);
    CHECK_EQUAL(liveRecords, 1);
}

// Each range from the lowest free address, a guard page after it.
TEST(rangesGoLowestFirstWithAGuardPage) {
    startArea(PAGES);
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), START);
    CHECK_EQUAL(reserve(2 * PAGE_SIZE, PAGE_SIZE, 0), START + 2 * PAGE_SIZE);
    CHECK_EQUAL(reserve(100, PAGE_SIZE, 0), START + 5 * PAGE_SIZE);
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), START + 7 * PAGE_SIZE);
    CHECK_EQUAL(area.freeBytes, SIZE - 9 * PAGE_SIZE);
}

// An address at phase modulo align, the lowest there is.
TEST(alignmentAndPhaseAreKept) {
    startArea(PAGES);
    reserve(PAGE_SIZE, PAGE_SIZE, 0);
    CHECK_EQUAL(reserve(PAGE_SIZE, 16 * PAGE_SIZE, 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    CHECK_EQUAL(reserve(PAGE_SIZE, 16 * PAGE_SIZE, 0), START + 16 * PAGE_SIZE);
    // The gaps the alignment left are still free for small ranges.
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), START + 5 * PAGE_SIZE);
}

TEST(aReleaseMergesWithBothNeighbours) {
    startArea(PAGES);
    uint64_t first = reserve(PAGE_SIZE, PAGE_SIZE, 0);
    uint64_t second = reserve(3 * PAGE_SIZE, PAGE_SIZE, 0);
    uint64_t third = reserve(PAGE_SIZE, PAGE_SIZE, 0);
    CHECK_EQUAL(vmallocAreaRelease(&area, first), PAGE_SIZE);
    check();
    CHECK_EQUAL(vmallocAreaRelease(&area, third), PAGE_SIZE);
    check();
    CHECK_EQUAL(vmallocAreaRelease(&area, second), 3 * PAGE_SIZE);
    check();
    CHECK_EQUAL(area.freeBytes, SIZE);
    CHECK_EQUAL(liveRecords, 1);
    CHECK_EQUAL(badFrees, 0u);
}

TEST(aHoleIsUsedBeforeHigherAddresses) {
    startArea(PAGES);
    reserve(PAGE_SIZE, PAGE_SIZE, 0);
    uint64_t hole = reserve(2 * PAGE_SIZE, PAGE_SIZE, 0);
    reserve(PAGE_SIZE, PAGE_SIZE, 0);
    vmallocAreaRelease(&area, hole);
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), hole);
    CHECK_EQUAL(reserve(4 * PAGE_SIZE, PAGE_SIZE, 0), START + 7 * PAGE_SIZE);
}

// An address never handed out, one inside a range, and a range given back twice: told, nothing changed.
TEST(badFreesAreRefused) {
    startArea(PAGES);
    uint64_t range = reserve(2 * PAGE_SIZE, PAGE_SIZE, 0);
    const uint64_t bad[] = {START + 10 * PAGE_SIZE, range + PAGE_SIZE, START - PAGE_SIZE, range + 1};
    for (size_t index = 0; index < sizeof(bad) / sizeof(bad[0]); index++) {
        CHECK_EQUAL(vmallocAreaRelease(&area, bad[index]), 0u);
        CHECK_EQUAL(badFrees, index + 1);
        CHECK_EQUAL(badFreeAddress, bad[index]);
        check();
    }
    CHECK_EQUAL(vmallocAreaRelease(&area, range), 2 * PAGE_SIZE);
    CHECK_EQUAL(vmallocAreaRelease(&area, range), 0u);
    CHECK_EQUAL(badFrees, 5u);
    check();
}

TEST(aFullAreaIsEnomem) {
    startArea(PAGES);
    uint64_t address = 0;
    // The guard page must fit too.
    CHECK_EQUAL(vmallocAreaReserve(&area, SIZE, PAGE_SIZE, 0, &address), -ENOMEM);
    CHECK_EQUAL(reserve(SIZE - PAGE_SIZE, PAGE_SIZE, 0), START);
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &address), -ENOMEM);
    CHECK_EQUAL(vmallocAreaReserve(&area, UINT64_MAX - PAGE_SIZE, PAGE_SIZE, 0, &address), -ENOMEM);
    check();
}

// Too little room for its alignment: the range sure to fit is sought, so it is refused though one exists.
TEST(anAlignedRangeNeedsRoomForItsAlignment) {
    startArea(PAGES);
    uint64_t address = 0;
    CHECK_EQUAL(vmallocAreaReserve(&area, SIZE - PAGE_SIZE, 2 * PAGE_SIZE, 0, &address), -ENOMEM);
    check();
}

// With no record for the range handed out, or for a free range split in two, nothing changes.
TEST(noRecordLeavesTheAreaAsItWas) {
    startArea(PAGES);
    uint64_t address = 0;
    recordsLeft = 0;
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &address), -ENOMEM);
    check();
    recordsLeft = 1;
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, 16 * PAGE_SIZE, 3 * PAGE_SIZE, &address), -ENOMEM);
    check();
    CHECK_EQUAL(vmallocAreaTake(&area, START + 3 * PAGE_SIZE, PAGE_SIZE), -ENOMEM);
    check();
    CHECK_EQUAL(area.freeBytes, SIZE);
}

TEST(badRequestsAreEinval) {
    startArea(PAGES);
    uint64_t address = 0;
    CHECK_EQUAL(vmallocAreaReserve(&area, 0, PAGE_SIZE, 0, &address), -EINVAL);
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, 3 * PAGE_SIZE, 0, &address), -EINVAL);
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE / 2, 0, &address), -EINVAL);
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, 4 * PAGE_SIZE, 1, &address), -EINVAL);
    CHECK_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, 4 * PAGE_SIZE, 4 * PAGE_SIZE, &address), -EINVAL);
    CHECK_EQUAL(vmallocAreaTake(&area, START + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(vmallocAreaTake(&area, START, 0), -EINVAL);
    CHECK_EQUAL(vmallocAreaTake(&area, START - PAGE_SIZE, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(vmallocAreaTake(&area, START + SIZE - PAGE_SIZE, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(vmallocAreaTake(&area, START, UINT64_MAX - PAGE_SIZE), -EINVAL);
    check();
    CHECK_EQUAL(area.freeBytes, SIZE);

    struct VmallocArea other;
    struct VmallocSetup setup = {.start = START + 1, .size = SIZE, .allocateRecord = allocateRecord};
    CHECK_EQUAL(vmallocAreaInit(&other, &setup), -EINVAL);
    setup = (struct VmallocSetup){.start = START, .size = 0, .allocateRecord = allocateRecord};
    CHECK_EQUAL(vmallocAreaInit(&other, &setup), -EINVAL);
    setup = (struct VmallocSetup){.start = UINT64_MAX - PAGE_SIZE + 1, .size = SIZE, .allocateRecord = allocateRecord};
    CHECK_EQUAL(vmallocAreaInit(&other, &setup), -EINVAL);
}

// A mapping made before the area: its range and guard handed out where it is, and given back as any other.
TEST(aTakenRangeIsHandedOutWhereItIs) {
    startArea(PAGES);
    CHECK_EQUAL(vmallocAreaTake(&area, START + 4 * PAGE_SIZE, PAGE_SIZE), 0);
    check();
    // Starting free, its guard page on the taken range.
    CHECK_EQUAL(vmallocAreaTake(&area, START + 3 * PAGE_SIZE, PAGE_SIZE), -EBUSY);
    // Below it, room for three pages and a guard, not four.
    CHECK_EQUAL(reserve(3 * PAGE_SIZE, PAGE_SIZE, 0), START);
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), START + 6 * PAGE_SIZE);
    CHECK_EQUAL(vmallocAreaTake(&area, START + 5 * PAGE_SIZE, PAGE_SIZE), -EBUSY);
    CHECK_EQUAL(vmallocAreaTake(&area, START + 7 * PAGE_SIZE, 2 * PAGE_SIZE), -EBUSY);
    CHECK_EQUAL(vmallocAreaTake(&area, START + SIZE - 2 * PAGE_SIZE, PAGE_SIZE), 0);
    check();
    CHECK_EQUAL(vmallocAreaRelease(&area, START + 4 * PAGE_SIZE), PAGE_SIZE);
    check();
}

// The lowest page index from which pages pages are all free, or -1.
static int64_t lowestFit(const bool *used, uint64_t pageCount, uint64_t pages) {
    for (uint64_t first = 0; first + pages <= pageCount; first++) {
        uint64_t page = first;
        while (page < first + pages && !used[page]) {
            page++;
        }
        if (page == first + pages) {
            return (int64_t)first;
        }
    }
    return -1;
}

// 20000 random requests and releases over 256 pages, against a page-by-page model: a range of a page's alignment at
// the model's lowest fit, an aligned one at its alignment and only over free pages; every rule checked after each.
TEST(randomRequestsAndReleasesMatchAPageModel) {
    static constexpr uint64_t RANDOM_PAGES = 256;
    static constexpr unsigned MOST_RANGES = 64;
    startArea(RANDOM_PAGES);
    static bool used[RANDOM_PAGES];
    memset(used, 0, sizeof(used));
    uint64_t starts[MOST_RANGES] = {};
    uint64_t sizes[MOST_RANGES] = {};
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {7};
    randomSeed(&random, seed);
    for (unsigned step = 0; step < 20000; step++) {
        unsigned slot = randomBelow(&random, MOST_RANGES);
        if (sizes[slot] != 0) {
            REQUIRE_EQUAL(vmallocAreaRelease(&area, starts[slot]), sizes[slot]);
            uint64_t first = (starts[slot] - START) / PAGE_SIZE;
            memset(&used[first], 0, sizes[slot] / PAGE_SIZE + 1);
            sizes[slot] = 0;
            check();
            continue;
        }
        uint64_t pages = 1 + randomBelow(&random, 8);
        uint64_t align = PAGE_SIZE << randomBelow(&random, 4);
        uint64_t phase = align > PAGE_SIZE ? randomBelow(&random, (uint32_t)(align / PAGE_SIZE)) * PAGE_SIZE : 0;
        uint64_t address = 0;
        int error = vmallocAreaReserve(&area, pages * PAGE_SIZE, align, phase, &address);
        int64_t fit = lowestFit(used, RANDOM_PAGES, pages + 1);
        if (align == PAGE_SIZE) {
            REQUIRE_EQUAL(error, fit < 0 ? -ENOMEM : 0);
            if (fit >= 0) {
                REQUIRE_EQUAL(address, START + (uint64_t)fit * PAGE_SIZE);
            }
        } else if (lowestFit(used, RANDOM_PAGES, pages + align / PAGE_SIZE) >= 0) {
            REQUIRE_EQUAL(error, 0);
        }
        if (error == 0) {
            REQUIRE_EQUAL(address % align, phase);
            uint64_t first = (address - START) / PAGE_SIZE;
            for (uint64_t page = first; page <= first + pages; page++) {
                REQUIRE(!used[page]);
                used[page] = true;
            }
            starts[slot] = address;
            sizes[slot] = pages * PAGE_SIZE;
        } else {
            REQUIRE_EQUAL(error, -ENOMEM);
        }
        check();
    }
}

// Found by its start only, holding nothing until its owner says; gone once released.
TEST(aRangeIsFoundByItsStart) {
    startArea(PAGES);
    uint64_t first = reserve(2 * PAGE_SIZE, PAGE_SIZE, 0);
    uint64_t second = reserve(PAGE_SIZE, PAGE_SIZE, 0);
    struct VmallocRange *range = vmallocAreaFind(&area, second);
    REQUIRE(range != nullptr);
    CHECK_EQUAL(range->start, second);
    CHECK_EQUAL((unsigned)range->use, (unsigned)VMALLOC_USE_NONE);
    CHECK_EQUAL(range->owner, nullptr);
    CHECK_EQUAL(vmallocAreaFind(&area, first)->start, first);
    CHECK_EQUAL(vmallocAreaFind(&area, first + PAGE_SIZE), nullptr);
    CHECK_EQUAL(vmallocAreaFind(&area, second + 2 * PAGE_SIZE), nullptr);
    CHECK_EQUAL(vmallocAreaFind(&area, START - PAGE_SIZE), nullptr);
    vmallocAreaRelease(&area, second);
    CHECK_EQUAL(vmallocAreaFind(&area, second), nullptr);
}

// A range reserved, owned and claimed: ready to wait.
static struct VmallocRange *claimed(uint64_t size, void *owner) {
    uint64_t address = reserve(size, PAGE_SIZE, 0);
    vmallocAreaSetUse(&area, address, VMALLOC_USE_PAGES, owner);
    struct VmallocRange *range = vmallocAreaClaim(&area, address, VMALLOC_USE_PAGES);
    REQUIRE(range != nullptr);
    return range;
}

// A claimed range keeps its use and owner, and is not claimed twice.
TEST(aRangeIsClaimedOnce) {
    startArea(PAGES);
    int owner = 0;
    struct VmallocRange *range = claimed(PAGE_SIZE, &owner);
    CHECK_EQUAL((unsigned)range->use, (unsigned)VMALLOC_USE_PAGES);
    CHECK_EQUAL(range->owner, &owner);
    CHECK_EQUAL(vmallocAreaClaim(&area, range->start, VMALLOC_USE_PAGES), nullptr);
}

// A waiting range is not handed out again, nor flushed, nor its owner told, until the purge: one flush, then the
// owner, then the range free.
TEST(aWaitingRangeComesBackOnlyAfterThePurgesFlush) {
    startArea(PAGES);
    int owner = 0;
    struct VmallocRange *range = claimed(2 * PAGE_SIZE, &owner);
    uint64_t start = range->start;
    uint64_t freeBytes = area.freeBytes;
    vmallocAreaWait(&area, range);
    CHECK_EQUAL(area.waitingPages, 2u);
    CHECK_EQUAL(area.waitingRanges, 1u);
    CHECK_EQUAL(area.freeBytes, freeBytes);
    CHECK_EQUAL(flushedPageCount + flushedAllCount + givenCount, 0u);
    CHECK(reserve(2 * PAGE_SIZE, PAGE_SIZE, 0) != start);
    pagesEachGives = 2;
    CHECK_EQUAL(vmallocAreaPurge(&area), 2u);
    REQUIRE_EQUAL(givenCount, 1u);
    CHECK_EQUAL(givenOwners[0], &owner);
    CHECK_EQUAL((unsigned)givenUses[0], (unsigned)VMALLOC_USE_PAGES);
    CHECK_EQUAL(flushesAtGiveBack[0], 3u);
    CHECK_EQUAL(flushedPages[0], start);
    CHECK_EQUAL(area.waitingPages + area.waitingRanges, 0u);
    CHECK_EQUAL(vmallocAreaFind(&area, start), nullptr);
    check();
    CHECK_EQUAL(reserve(2 * PAGE_SIZE, PAGE_SIZE, 0), start);
}

// One flush over the span of every waiting range, from the lowest to the highest: page by page within the ceiling,
// all past it; every owner told after it.
TEST(onePurgeFlushesTheSpanOfAll) {
    startArea(PAGES);
    int owners[3] = {};
    struct VmallocRange *first = claimed(PAGE_SIZE, &owners[0]);
    reserve(3 * PAGE_SIZE, PAGE_SIZE, 0);
    struct VmallocRange *last = claimed(PAGE_SIZE, &owners[1]);
    uint64_t span = last->end - first->start;
    vmallocAreaWait(&area, last);
    vmallocAreaWait(&area, first);
    vmallocAreaPurge(&area);
    REQUIRE_EQUAL(flushedPageCount, span / PAGE_SIZE);
    for (unsigned index = 0; index < flushedPageCount; index++) {
        CHECK_EQUAL(flushedPages[index], first->start + index * PAGE_SIZE);
    }
    REQUIRE_EQUAL(givenCount, 2u);
    CHECK_EQUAL(flushesAtGiveBack[0], flushedPageCount);
    CHECK_EQUAL(flushesAtGiveBack[1], flushedPageCount);
    check();
    startArea(PAGES);
    first = claimed(PAGE_SIZE, &owners[0]);
    reserve((TLB_SINGLE_PAGE_FLUSH_CEILING + 1) * PAGE_SIZE, PAGE_SIZE, 0);
    last = claimed(PAGE_SIZE, &owners[2]);
    vmallocAreaWait(&area, first);
    vmallocAreaWait(&area, last);
    vmallocAreaPurge(&area);
    CHECK_EQUAL(flushedAllCount, 1u);
    CHECK_EQUAL(flushedPageCount, 0u);
    CHECK_EQUAL(givenCount, 2u);
}

// Past the most pages waiting, the free that passes it purges.
TEST(pastTheMostWaitingAFreePurges) {
    startArea(PAGES);
    waitingMost = 3;
    int owner = 0;
    vmallocAreaWait(&area, claimed(2 * PAGE_SIZE, &owner));
    CHECK_EQUAL(givenCount, 0u);
    vmallocAreaWait(&area, claimed(PAGE_SIZE, &owner));
    CHECK_EQUAL(givenCount, 0u);
    vmallocAreaWait(&area, claimed(PAGE_SIZE, &owner));
    CHECK_EQUAL(givenCount, 3u);
    CHECK_EQUAL(area.waitingRanges, 0u);
    check();
}

// A flush that cannot reach the other cores leaves everything waiting, nothing given back; a later one purges.
TEST(aPurgeThatCannotReachTheOthersLeavesAllWaiting) {
    startArea(PAGES);
    int owner = 0;
    uint64_t freeBytes = area.freeBytes;
    vmallocAreaWait(&area, claimed(2 * PAGE_SIZE, &owner));
    vmallocAreaWait(&area, claimed(PAGE_SIZE, &owner));
    othersReachable = false;
    pagesEachGives = 1;
    CHECK_EQUAL(vmallocAreaPurge(&area), 0u);
    CHECK_EQUAL(givenCount, 0u);
    CHECK_EQUAL(area.waitingRanges, 2u);
    CHECK_EQUAL(area.waitingPages, 3u);
    check();
    othersReachable = true;
    CHECK_EQUAL(vmallocAreaPurge(&area), 2u);
    CHECK_EQUAL(area.freeBytes, freeBytes);
    check();
}

// With nothing waiting, a purge flushes nothing.
TEST(aPurgeOfNothingFlushesNothing) {
    startArea(PAGES);
    CHECK_EQUAL(vmallocAreaPurge(&area), 0u);
    CHECK_EQUAL(flushedPageCount + flushedAllCount, 0u);
}

// Out of addresses with ranges waiting: they are purged and the request tried once more.
TEST(runningOutOfAddressesPurgesFirst) {
    startArea(8);
    int owner = 0;
    struct VmallocRange *range = claimed(7 * PAGE_SIZE, &owner);
    vmallocAreaWait(&area, range);
    CHECK_EQUAL(reserve(PAGE_SIZE, PAGE_SIZE, 0), START);
    CHECK_EQUAL(givenCount, 1u);
    othersReachable = false;
    vmallocAreaWait(&area, claimed(PAGE_SIZE, &owner));
    uint64_t address = 0;
    CHECK_EQUAL(vmallocAreaReserve(&area, 7 * PAGE_SIZE, PAGE_SIZE, 0, &address), -ENOMEM);
    check();
}

// Linux's fls(cores) × 32 MiB of pages.
TEST(theMostWaitingGrowsWithTheLogOfTheCores) {
    const uint64_t pages = 32 * 1024 * 1024 / PAGE_SIZE;
    CHECK_EQUAL(vmallocWaitingMost(1), pages);
    CHECK_EQUAL(vmallocWaitingMost(2), 2 * pages);
    CHECK_EQUAL(vmallocWaitingMost(3), 2 * pages);
    CHECK_EQUAL(vmallocWaitingMost(4), 3 * pages);
    CHECK_EQUAL(vmallocWaitingMost(16), 5 * pages);
    CHECK_EQUAL(vmallocWaitingMost(17), 5 * pages);
}

// A free with interrupts off and other cores online, as in an interrupt handler: past the most waiting its purge
// cannot flush, so the range only queues, never told as unreached (this fake has none to tell); a purge with
// interrupts on gives it back.
TEST(aFreeThatCannotReachTheOthersOnlyQueues) {
    startArea(PAGES);
    waitingMost = 1;
    othersReachable = false;
    int owner = 0;
    vmallocAreaWait(&area, claimed(2 * PAGE_SIZE, &owner));
    CHECK_EQUAL(area.waitingRanges, 1u);
    CHECK_EQUAL(givenCount, 0u);
    CHECK_EQUAL(flushedPageCount, 3u);
    othersReachable = true;
    pagesEachGives = 2;
    CHECK_EQUAL(vmallocAreaPurge(&area), 2u);
    check();
}
