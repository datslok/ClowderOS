// Regions merged, the gap search and unmapping (mm/address_space.h), as Linux's vma_merge, its unmapped_area and
// unmapped_area_topdown from before the maple tree, and do_vmi_munmap with free_pgtables.
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/address_space.h"
#include "test.h"

static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr enum RegionFlags READ_WRITE = REGION_READ | REGION_WRITE;
static constexpr enum RegionFlags STACK = REGION_READ | REGION_WRITE | REGION_GROWS_DOWN;
static constexpr uint64_t READ = 0;
static constexpr uint64_t WRITE = PAGE_FAULT_WRITE | PAGE_FAULT_USER;

static struct AddressSpace *emptySpace(void) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    return space;
}

static void checkRegion(const struct Region *region, uint64_t start, uint64_t end, enum RegionFlags flags) {
    REQUIRE(region != nullptr);
    CHECK_EQUAL(region->start, start);
    CHECK_EQUAL(region->end, end);
    CHECK_EQUAL((uint64_t)region->flags, (uint64_t)flags);
}

static const struct Region *regionOf(const struct RbNode *node) {
    return RB_ENTRY(node, const struct Region, node);
}

// The search done by walking every gap: what the tree's search must find.
static int slowGap(const struct AddressSpace *space, uint64_t length, uint64_t low, uint64_t high, bool topDown,
                   uint64_t *found) {
    low = low < FAKE_SPACE_MMAP_MIN ? FAKE_SPACE_MMAP_MIN : low;
    bool any = false;
    uint64_t gapStart = 0;
    const struct RbNode *node = rbFirst(&space->regions);
    for (;;) {
        uint64_t gapEnd = UINT64_MAX;
        if (node != nullptr) {
            gapEnd = gapStart + fakeSpaceGapBefore(regionOf(node));
        }
        uint64_t from = gapStart > low ? gapStart : low;
        uint64_t to = gapEnd < high ? gapEnd : high;
        if (to > from && to - from >= length) {
            uint64_t candidate = topDown ? to - length : from;
            if (!any || (topDown ? candidate > *found : candidate < *found)) {
                *found = candidate;
            }
            any = true;
        }
        if (node == nullptr) {
            break;
        }
        gapStart = regionOf(node)->end;
        node = rbNext(node);
    }
    return any ? 0 : -ENOMEM;
}

static void checkSearch(const struct AddressSpace *space, uint64_t length, uint64_t low, uint64_t high) {
    for (int topDown = 0; topDown < 2; topDown++) {
        uint64_t expected = 0;
        uint64_t found = 0;
        int expectedError = slowGap(space, length, low, high, topDown, &expected);
        int error = addressSpaceFindGap(space, length, low, high, topDown, &found);
        CHECK_EQUAL(error, expectedError);
        if (error == 0 && expectedError == 0) {
            CHECK_EQUAL(found, expected);
        }
    }
}

static bool mapped(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0;
}

static bool pageFreed(uint64_t physical) {
    return fakeSpaces.physical.freed[(physical - fakeSpaces.physical.base) / PAGE_SIZE];
}

// Linux's vma_merge: a region touching one with the same flags joins it, from either side, and one filling the gap
// between two joins both, the upper's record given back; other flags stay apart.
TEST(aRegionJoinsNeighboursWithTheSameFlags) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 2u);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 1u);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL, USER_VIRTUAL + 3 * PAGE_SIZE, READ_WRITE);
    CHECK_EQUAL(fakeSpaces.regionsMade - fakeSpaces.regionsFreed, 1u);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL - PAGE_SIZE, PAGE_SIZE, READ_WRITE), 0);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL - PAGE_SIZE, USER_VIRTUAL + 3 * PAGE_SIZE, READ_WRITE);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + 3 * PAGE_SIZE, PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL - 2 * PAGE_SIZE, PAGE_SIZE, STACK), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 3u);
    checkRegion(addressSpaceFindRegion(space, USER_VIRTUAL + 3 * PAGE_SIZE), USER_VIRTUAL + 3 * PAGE_SIZE,
                USER_VIRTUAL + 4 * PAGE_SIZE, REGION_READ);
}

// The tree's answer is the slow walk's, highest or lowest, for lengths that fit some gaps and not others, limits
// cutting gaps and regions, and a stack's guard gap kept clear.
TEST(theGapSearchFindsWhatAWalkOfEveryGapFinds) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x1000000, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x1003000, PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x1010000, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x1400000, PAGE_SIZE, STACK), 0);
    fakeSpaceCheckRegions(space);
    uint64_t found = 0;
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0, 0x2000000, true, &found), 0);
    CHECK_EQUAL(found, 0x2000000 - PAGE_SIZE);
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0, 0x1010000, true, &found), 0);
    CHECK_EQUAL(found, 0x100f000u);
    // Under the stack only below its guard gap.
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0, 0x1400000, true, &found), 0);
    CHECK_EQUAL(found, 0x1400000 - FAKE_SPACE_GUARD_GAP - PAGE_SIZE);
    // Too long for the gaps between the first three: below the first.
    CHECK_EQUAL(addressSpaceFindGap(space, 0xd000, 0, 0x1010000, true, &found), 0);
    CHECK_EQUAL(found, 0x1000000u - 0xd000);
    CHECK_EQUAL(addressSpaceFindGap(space, 2 * PAGE_SIZE, 0x1000000, 0x2000000, false, &found), 0);
    CHECK_EQUAL(found, 0x1001000u);
    CHECK_EQUAL(addressSpaceFindGap(space, 3 * PAGE_SIZE, 0x1000000, 0x2000000, false, &found), 0);
    CHECK_EQUAL(found, 0x1004000u);
    // Never below mmap_min_addr.
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0, 0x2000000, false, &found), 0);
    CHECK_EQUAL(found, FAKE_SPACE_MMAP_MIN);
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0x1003000, 0x1004000, true, &found), -ENOMEM);
    CHECK_EQUAL(addressSpaceFindGap(space, 0x2000000, 0, 0x1000000, false, &found), -ENOMEM);
    for (uint64_t length = PAGE_SIZE; length <= 0x20000; length += PAGE_SIZE) {
        checkSearch(space, length, 0, USER_SPACE_END);
        checkSearch(space, length, 0x1001000, 0x1010000);
        checkSearch(space, length, 0x1002000, 0x1400000);
    }
}

// Regions added and unmapped in a scrambled order, merging and splitting: after each step the tree's gaps, the count
// and the search agree with a walk.
TEST(gapsStayRightThroughAddsAndUnmaps) {
    struct AddressSpace *space = emptySpace();
    constexpr uint64_t base = 0x10000000;
    uint64_t seed = 12345;
    for (int step = 0; step < 400 && fakeSpaces.regionsMade + 2 < FAKE_SPACE_REGIONS; step++) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        uint64_t start = base + (seed >> 33) % 256 * PAGE_SIZE;
        uint64_t size = ((seed >> 20) % 6 + 1) * PAGE_SIZE;
        if ((seed >> 10) % 3 == 0) {
            REQUIRE_EQUAL(addressSpaceUnmap(space, start, size), 0);
        } else {
            enum RegionFlags flags = (seed >> 12) % 4 == 0 ? STACK : (seed >> 12) % 2 == 0 ? READ_WRITE : REGION_READ;
            int error = addressSpaceAddRegion(space, start, size, flags);
            CHECK(error == 0 || error == -EEXIST);
        }
        fakeSpaceCheckRegions(space);
        checkSearch(space, ((seed >> 40) % 4 + 1) * PAGE_SIZE, 0, USER_SPACE_END);
        checkSearch(space, ((seed >> 44) % 4 + 1) * PAGE_SIZE, base + 0x40000, base + 0x80000);
    }
}

// A stack grown down moves its gap: the search sees the room below it shrink.
TEST(aStackGrownKeepsTheGapsRight) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x1000000, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x2000000, PAGE_SIZE, STACK), 0);
    REQUIRE(addressSpaceGrowStack(space, 0x1f00000));
    checkRegion(addressSpaceFindRegion(space, 0x1001000), 0x1f00000, 0x2001000, STACK);
    fakeSpaceCheckRegions(space);
    uint64_t found = 0;
    CHECK_EQUAL(addressSpaceFindGap(space, PAGE_SIZE, 0x1001000, 0x2000000, true, &found), 0);
    CHECK_EQUAL(found, 0x1f00000 - FAKE_SPACE_GUARD_GAP - PAGE_SIZE);
}

// A range inside a region cuts it in two with its flags; the pages there are freed and flushed one by one, the
// others kept, the tables kept for the pages left; the generation raised for cores that kept the space.
TEST(unmappingInsideARegionCutsItInTwo) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 8 * PAGE_SIZE, READ_WRITE), 0);
    for (uint64_t page = 0; page < 8; page++) {
        REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + page * PAGE_SIZE, WRITE), FAULT_HANDLED);
    }
    uint64_t cut = fakeSpaceTranslate(space, USER_VIRTUAL + 2 * PAGE_SIZE).physical;
    size_t freed = fakeSpaces.physical.freedCount;
    uint64_t generation = space->tlbGeneration;
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + 2 * PAGE_SIZE, 2 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 2u);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL, USER_VIRTUAL + 2 * PAGE_SIZE, READ_WRITE);
    checkRegion(addressSpaceFindRegion(space, USER_VIRTUAL + 2 * PAGE_SIZE), USER_VIRTUAL + 4 * PAGE_SIZE,
                USER_VIRTUAL + 8 * PAGE_SIZE, READ_WRITE);
    CHECK(!mapped(space, USER_VIRTUAL + 2 * PAGE_SIZE) && !mapped(space, USER_VIRTUAL + 3 * PAGE_SIZE));
    CHECK(mapped(space, USER_VIRTUAL + PAGE_SIZE) && mapped(space, USER_VIRTUAL + 4 * PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 2u);
    CHECK(pageFreed(cut));
    CHECK_EQUAL(fakeSpaces.flushCount, 2u);
    CHECK_EQUAL(fakeSpaces.flushed[0], USER_VIRTUAL + 2 * PAGE_SIZE);
    CHECK_EQUAL(fakeSpaces.flushed[1], USER_VIRTUAL + 3 * PAGE_SIZE);
    CHECK_EQUAL(fakeSpaces.flushAllCount, 0u);
    CHECK(space->tlbGeneration > generation);
    CHECK_EQUAL(fakeSpaces.tableFlushes, 0u);
    // A fault in the hole finds no region.
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + 2 * PAGE_SIZE, WRITE), FAULT_MAP_ERROR);
}

// free_pgtables: the last region gone takes its tables, all three levels, the root's entry cleared; the zero page,
// mapped where it was read, stays. Linux's freed_tables: the flush calls every core that had the space, before any
// of it is freed.
TEST(unmappingTheLastRegionFreesItsTables) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, WRITE), FAULT_HANDLED);
    size_t freed = fakeSpaces.physical.freedCount;
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, 4 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 0u);
    CHECK_EQUAL(fakeSpaces.tableFlushes, 1u);
    CHECK_EQUAL(fakeSpaces.freedAtTableFlush, freed);
    // The written page and three tables.
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 4u);
    CHECK(!pageFreed(fakeSpaces.memory.zeroPage));
    CHECK_EQUAL(fakeEntry(&fakeSpaces.physical, space->root, 0), 0u);
    CHECK_EQUAL(fakeSpaces.regionsFreed, fakeSpaces.regionsMade);
    addressSpacePut(space);
}

// A table a region below or above still reaches stays, until those regions go too. Three regions under one 4 KiB
// table, apart by their flags: the middle one goes with the others on both sides, then the top one with the lowest
// below it, then the lowest with nothing left.
TEST(aTableAnotherRegionUsesStays) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, READ), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + 2 * PAGE_SIZE, WRITE), FAULT_HANDLED);
    size_t freed = fakeSpaces.physical.freedCount;
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 0u);
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + 2 * PAGE_SIZE, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 1u);
    CHECK(mapped(space, USER_VIRTUAL));
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 5u);
}

// Past Linux's ceiling of 33 pages the whole TLB goes at once, not a page at a time; every page is freed. The batch
// holding them is a page borrowed for the unmap, as Linux's mmu_gather, given back after.
TEST(unmappingManyPagesFlushesTheWholeTlbOnce) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 64 * PAGE_SIZE, READ_WRITE), 0);
    for (uint64_t page = 0; page < 64; page++) {
        REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + page * PAGE_SIZE, WRITE), FAULT_HANDLED);
    }
    size_t freed = fakeSpaces.physical.freedCount;
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, 64 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 64u + 3 + 1);
    CHECK_EQUAL(fakeSpaces.flushAllCount, 1u);
    CHECK_EQUAL(fakeSpaces.flushCount, 0u);
}

// With no page to hold a batch, the pages go a small batch at a time, each flushed before it is freed: all freed. The
// 64 pages fill the last batch, so the first table taken out flushes it: that flush is the table's and calls the
// other cores, as does the last, for the two tables above; the three are freed after it.
TEST(unmappingWithNoSparePageStillFreesEverything) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 64 * PAGE_SIZE, READ_WRITE), 0);
    for (uint64_t page = 0; page < 64; page++) {
        REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + page * PAGE_SIZE, WRITE), FAULT_HANDLED);
    }
    fakeSpaces.physical.most = fakeSpaces.physical.used;
    size_t freed = fakeSpaces.physical.freedCount;
    REQUIRE_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, 64 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 64u + 3);
    CHECK(!mapped(space, USER_VIRTUAL + 63 * PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.tableFlushes, 2u);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - fakeSpaces.freedAtTableFlush, 3u);
}

// A range across a 2 MiB line with no spare page: 32 pages under the first table, then 32 under the second. The first
// table taken out flushes the full batch, calling the other cores; the batches of pages after it flush this core
// alone, the table's call made; the last batch, with the second table and those above, calls them again.
TEST(pagesAfterAFreedTableAreFlushedWithoutCallingTheOtherCores) {
    struct AddressSpace *space = emptySpace();
    constexpr uint64_t start = USER_VIRTUAL + PAGE_SIZE_2M - 32 * PAGE_SIZE;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, start, 64 * PAGE_SIZE, READ_WRITE), 0);
    for (uint64_t page = 0; page < 64; page++) {
        REQUIRE_EQUAL(addressSpaceFault(space, start + page * PAGE_SIZE, WRITE), FAULT_HANDLED);
    }
    fakeSpaces.physical.most = fakeSpaces.physical.used;
    size_t freed = fakeSpaces.physical.freedCount;
    REQUIRE_EQUAL(addressSpaceUnmap(space, start, 64 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount - freed, 64u + 4);
    CHECK_EQUAL(fakeSpaces.tableFlushes, 2u);
}

// One range over three regions and the holes between: the first cut at its end, the second gone, the third cut at
// its start.
TEST(unmappingAcrossRegionsCutsAndRemoves) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x400000, 4 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x406000, 2 * PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x40a000, 4 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceUnmap(space, 0x402000, 0xa000), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 2u);
    checkRegion(addressSpaceFindRegion(space, 0), 0x400000, 0x402000, READ_WRITE);
    checkRegion(addressSpaceFindRegion(space, 0x402000), 0x40c000, 0x40e000, READ_WRITE);
    CHECK_EQUAL(fakeSpaces.regionsMade - fakeSpaces.regionsFreed, 2u);
}

// Linux's checks: not page-aligned, empty, past user space: -EINVAL; where nothing is mapped: 0, nothing flushed.
TEST(unmappingABadRangeIsEinvalAndNothingIsZero) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, 0), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_SPACE_END, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, UINT64_MAX - PAGE_SIZE + 1), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 1u);
    CHECK_EQUAL(fakeSpaces.flushCount + fakeSpaces.flushAllCount, 0u);
}

// Linux's max_map_count: a new region refused once the count is past it (one over is allowed, as do_mmap's >), a cut
// in two refused at it, while a cut at an edge, adding nothing, goes on.
TEST(maxMapCountLimitsRegions) {
    struct AddressSpace *space = emptySpace();
    fakeSpaces.memory.maxMapCount = 2;
    for (uint64_t index = 0; index < 3; index++) {
        REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + index * 0x10000, 4 * PAGE_SIZE, READ_WRITE), 0);
    }
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + 0x40000, PAGE_SIZE, READ_WRITE), -ENOMEM);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE), -ENOMEM);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 3u);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL, USER_VIRTUAL + 4 * PAGE_SIZE, READ_WRITE);
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL, PAGE_SIZE), 0);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL + PAGE_SIZE, USER_VIRTUAL + 4 * PAGE_SIZE, READ_WRITE);
}

// A cut in two needs a record: without one, -ENOMEM and the region and its pages untouched.
TEST(aCutWithoutARecordIsEnomem) {
    struct AddressSpace *space = emptySpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, WRITE), FAULT_HANDLED);
    fakeSpaces.regionsMost = fakeSpaces.regionsMade;
    CHECK_EQUAL(addressSpaceUnmap(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE), -ENOMEM);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL, USER_VIRTUAL + 4 * PAGE_SIZE, READ_WRITE);
    CHECK(mapped(space, USER_VIRTUAL + PAGE_SIZE));
}
