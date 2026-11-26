#include "lib/errno.h"
#include "mm/buddy.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t GIB = 1024 * MIB;

// The per-page array for RAM up to 4 GiB + 8 MiB, in a buffer: about 25 MB.
static constexpr uint64_t ARRAY_PAGES = (4 * GIB + 8 * MIB) / PAGE_SIZE;
static struct Page pages[ARRAY_PAGES];
static struct Buddy buddy;

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

// The array filled for the map, as at boot, and an empty buddy over it.
static void start(const struct BootMemoryRegion *regions, size_t count) {
    memset(pages, 0, sizeof(pages));
    pageArrayInit(pages, regions, count);
    buddyInit(&buddy, pages);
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

// Only a free block's first page says free: a buddy merged into a bigger block no longer does, so a later check of
// that page (a free of it, stage 3) cannot take it for a free block of its own.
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
