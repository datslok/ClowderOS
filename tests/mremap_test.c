// mremap(2) (mm/mremap.h) and the move under it (addressSpaceMove, pageTableMove), by Linux v6.12's sys_mremap,
// mremap_to, vma_to_resize, move_vma and move_page_tables, and the man page mremap(2).
#include "mm/mremap.h"

#include "lib/errno.h"
#include "mm/mmap.h"
#include "region_pages_helpers.h"

// HERE's pages moved by a multiple of 2 MiB: 256 MiB up, in the same 1 GiB.
static constexpr uint64_t THERE = 0x20000000;
static constexpr uint64_t BASE = 0x30000000;
static constexpr uint64_t TABLE_PAGES = PAGE_TABLE_ENTRIES;
static constexpr uint64_t FIXED = MREMAP_MAYMOVE | MREMAP_FIXED;
static constexpr uint64_t DONTUNMAP = MREMAP_MAYMOVE | MREMAP_DONTUNMAP;

static struct AddressSpace *movingSpace(uint64_t count, enum RegionFlags flags) {
    struct AddressSpace *space = spaceWith(count, flags);
    space->mmapBase = BASE;
    space->mmapLegacyBase = BASE;
    return space;
}

static int64_t remapTo(struct AddressSpace *space, uint64_t first, uint64_t oldCount, uint64_t newCount, uint64_t flags,
                       uint64_t to) {
    const struct MremapRequest request = {
        .address = page(first),
        .oldLength = oldCount * PAGE_SIZE,
        .newLength = newCount * PAGE_SIZE,
        .flags = flags,
        .newAddress = to,
    };
    return mremapIgnoringPopulate(space, &request);
}

static int64_t remap(struct AddressSpace *space, uint64_t first, uint64_t oldCount, uint64_t newCount, uint64_t flags) {
    return remapTo(space, first, oldCount, newCount, flags, 0);
}

static size_t pagesHeld(void) {
    return fakePhysicalHeld(&fakeSpaces.physical);
}

static bool isMappedAt(const struct AddressSpace *space, uint64_t address) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, address, &translation) == 0;
}

// The physical address of the table of 4 KiB entries for address, 0 for none.
static uint64_t leafTable(const struct AddressSpace *space, uint64_t address) {
    uint64_t table = space->root;
    for (unsigned level = 0; level < 3 && table != 0; level++) {
        size_t index = (address >> PAGE_LEVEL_SHIFTS[level]) % PAGE_TABLE_ENTRIES;
        table = fakeEntry(&fakeSpaces.physical, table, index) & PAGE_ADDRESS_MASK;
    }
    return table;
}

TEST(mremapRefusesBadRequestsInLinuxsOrder) {
    struct AddressSpace *space = movingSpace(4, RW);
    writePage(space, 0, 1);
    static const uint64_t BAD_FLAGS[] = {8, 1ull << 32, MREMAP_FIXED, MREMAP_DONTUNMAP};
    for (size_t index = 0; index < sizeof BAD_FLAGS / sizeof BAD_FLAGS[0]; index++) {
        CHECK_EQUAL(remapTo(space, 0, 1, 1, BAD_FLAGS[index], THERE), -EINVAL);
    }
    // MREMAP_DONTUNMAP compares the lengths before they are page-aligned.
    const struct MremapRequest uneven = {
        .address = HERE, .oldLength = PAGE_SIZE, .newLength = PAGE_SIZE - 1, .flags = DONTUNMAP};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &uneven), -EINVAL);
    const struct MremapRequest offPage = {.address = HERE + 1, .oldLength = PAGE_SIZE, .newLength = PAGE_SIZE};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &offPage), -EINVAL);
    // A new length of 0 before the missing region; one wrapping to 0 too.
    CHECK_EQUAL(remap(space, 9, 1, 0, 0), -EINVAL);
    const struct MremapRequest wrapping = {.address = HERE, .oldLength = PAGE_SIZE, .newLength = UINT64_MAX};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &wrapping), -EINVAL);
    CHECK_EQUAL(remap(space, 4, 1, 1, 0), -EFAULT);
    CHECK_EQUAL(remap(space, 4, 1, 2, MREMAP_MAYMOVE), -EFAULT);
    const struct MremapRequest below = {.address = HERE - PAGE_SIZE, .oldLength = PAGE_SIZE, .newLength = PAGE_SIZE};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &below), -EFAULT);
    // Private memory is not duplicated; a block ends in its region.
    CHECK_EQUAL(remap(space, 0, 0, 1, MREMAP_MAYMOVE), -EINVAL);
    CHECK_EQUAL(remap(space, 2, 3, 5, MREMAP_MAYMOVE), -EFAULT);
    // A length past user space.
    CHECK_EQUAL(remap(space, 0, 4, (MMAP_TASK_SIZE / PAGE_SIZE) + 1, MREMAP_MAYMOVE), -ENOMEM);
    checkPages(space, 0, 4, RW);
    CHECK(isMapped(space, 0));
    finish(space);
}

TEST(mremapRefusesBadNewAddresses) {
    struct AddressSpace *space = movingSpace(4, RW);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, FIXED, THERE + 1), -EINVAL);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, FIXED, MMAP_TASK_SIZE), -EINVAL);
    CHECK_EQUAL(remapTo(space, 0, 1, (MMAP_TASK_SIZE / PAGE_SIZE) + 1, FIXED, 0), -EINVAL);
    // Overlapping from below, from above, and in the tail a shrink unmaps; side by side is allowed.
    CHECK_EQUAL(remapTo(space, 1, 2, 2, FIXED, page(0)), -EINVAL);
    CHECK_EQUAL(remapTo(space, 1, 2, 2, FIXED, page(2)), -EINVAL);
    CHECK_EQUAL(remapTo(space, 0, 4, 1, FIXED, page(3)), -EINVAL);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, FIXED, FAKE_SPACE_MMAP_MIN - PAGE_SIZE), -EPERM);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, DONTUNMAP, FAKE_SPACE_MMAP_MIN - PAGE_SIZE), -EPERM);
    // The block is checked before the new address, and a tail past user space before the block.
    CHECK_EQUAL(remapTo(space, 2, 3, 3, FIXED, FAKE_SPACE_MMAP_MIN - 3 * PAGE_SIZE), -EFAULT);
    CHECK_EQUAL(remapTo(space, 0, 0, 1, FIXED, THERE), -EINVAL);
    CHECK_EQUAL(remapTo(space, 2, MMAP_TASK_SIZE / PAGE_SIZE, 3, FIXED, HERE - 4 * PAGE_SIZE), -EINVAL);
    checkPages(space, 0, 4, RW);
    CHECK_EQUAL(space->regionCount, 1u);
    // An overlap before the region limit.
    fakeSpaces.memory.maxMapCount = 0;
    CHECK_EQUAL(remapTo(space, 0, 4, 1, FIXED, page(3)), -EINVAL);
    finish(space);
}

TEST(mremapShrinksByUnmappingTheTail) {
    struct AddressSpace *space = movingSpace(4, RW);
    writePage(space, 0, 1);
    writePage(space, 3, 1);
    size_t held = pagesHeld();
    // The same length, page-aligned, changes nothing, past the region's end too, as Linux never looks.
    const struct MremapRequest same = {.address = HERE, .oldLength = 4 * PAGE_SIZE, .newLength = 4 * PAGE_SIZE - 1};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &same), (int64_t)HERE);
    CHECK_EQUAL(remap(space, 0, 9, 9, 0), (int64_t)HERE);
    checkPages(space, 0, 4, RW);
    CHECK_EQUAL(remap(space, 0, 4, 2, 0), (int64_t)HERE);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(pagesHeld(), held - 1);
    CHECK_EQUAL(*fakeSpaceByte(space, HERE), 1);
    // The tail is munmap's: refused past user space.
    CHECK_EQUAL(remap(space, 0, MMAP_TASK_SIZE / PAGE_SIZE, 1, 0), -EINVAL);
    checkPages(space, 0, 2, RW);
    finish(space);
}

// In place even without MREMAP_MAYMOVE, right up to a stack (no guard gap, as Linux), joining a like region.
TEST(mremapGrowsInPlace) {
    struct AddressSpace *space = movingSpace(2, RW);
    writePage(space, 1, 7);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(8), PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(9), PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(remap(space, 1, 1, 3, 0), (int64_t)page(1));
    checkPages(space, 0, 4, RW);
    CHECK_EQUAL(remap(space, 0, 4, 9, 0), -ENOMEM);
    CHECK_EQUAL(remap(space, 0, 4, 8, 0), (int64_t)HERE);
    checkPages(space, 0, 9, RW);
    CHECK_EQUAL(space->regionCount, 2u);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 7);
    CHECK(!isMapped(space, 2));
    // Not from the middle of its region, though nothing is above.
    CHECK_EQUAL(remap(space, 0, 1, 2, 0), -ENOMEM);
    finish(space);

    space = movingSpace(2, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(4), PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(remap(space, 0, 2, 4, 0), (int64_t)HERE);
    checkPages(space, 0, 4, RW);
    finish(space);
}

// No region more, so no limit, as Linux's vma_merge_extend.
TEST(mremapGrowsInPlaceAtTheRegionLimit) {
    struct AddressSpace *space = movingSpace(1, RW);
    fakeSpaces.memory.maxMapCount = 0;
    CHECK_EQUAL(remap(space, 0, 1, 2, 0), (int64_t)HERE);
    checkPages(space, 0, 2, RW);
    finish(space);
}

// The last block of user space has no room to grow.
TEST(mremapGrowsInPlaceOnlyInUserSpace) {
    struct AddressSpace *space = movingSpace(1, RW);
    uint64_t last = MMAP_TASK_SIZE - PAGE_SIZE;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, last, PAGE_SIZE, RW), 0);
    const struct MremapRequest request = {.address = last, .oldLength = PAGE_SIZE, .newLength = 2 * PAGE_SIZE};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &request), -ENOMEM);
    finish(space);
}

// Blocked from above: the pages go to the highest room under mmapBase, the zero page's entry and the holes with them.
// Every old entry that was present is flushed, here one range of three pages.
TEST(mremapMovesPagesKeepingTheirBytes) {
    struct AddressSpace *space = movingSpace(4, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(4), PAGE_SIZE, REGION_READ), 0);
    writePage(space, 0, 5);
    REQUIRE_EQUAL(addressSpaceFault(space, page(2), READ_FAULT), FAULT_HANDLED);
    uint64_t physical = fakeSpaceTranslate(space, HERE).physical;
    uint64_t generation = space->tlbGeneration;
    size_t held = pagesHeld();
    fakeSpaces.flushCount = 0;
    uint64_t to = BASE - 6 * PAGE_SIZE;
    CHECK_EQUAL(remap(space, 0, 4, 6, MREMAP_MAYMOVE), (int64_t)to);
    fakeSpaceCheckRegion(space, HERE, page(4), page(5), REGION_READ);
    fakeSpaceCheckRegion(space, to, to, BASE, RW);
    CHECK_EQUAL(fakeSpaceTranslate(space, to).physical, physical);
    CHECK_EQUAL(*fakeSpaceByte(space, to), 5);
    CHECK_EQUAL(fakeSpaceTranslate(space, to + 2 * PAGE_SIZE).physical, fakeSpaces.memory.zeroPage);
    CHECK(!isMappedAt(space, to + PAGE_SIZE) && !isMappedAt(space, to + 3 * PAGE_SIZE));
    CHECK(!isMapped(space, 0) && !isMapped(space, 2));
    // A table more at the new place; the old one, shared with the region above, stays.
    CHECK_EQUAL(pagesHeld(), held + 1);
    CHECK_EQUAL(fakeSpaces.flushCount, 3u);
    CHECK_EQUAL(fakeSpaces.flushed[0], page(0));
    CHECK_EQUAL(fakeSpaces.flushed[2], page(2));
    CHECK_EQUAL(space->tlbGeneration, generation + 1);
    CHECK(addressSpaceFindRegion(space, to)->written);
    finish(space);
}

// A move out of the middle of a region cuts it in two.
TEST(mremapMovesTheMiddleOfARegion) {
    struct AddressSpace *space = movingSpace(5, RW);
    for (uint64_t index = 0; index < 5; index++) {
        writePage(space, index, (unsigned char)(index + 1));
    }
    uint64_t to = BASE - 2 * PAGE_SIZE;
    CHECK_EQUAL(remap(space, 2, 1, 2, MREMAP_MAYMOVE), (int64_t)to);
    checkPages(space, 0, 2, RW);
    checkPages(space, 3, 5, RW);
    CHECK_EQUAL(*fakeSpaceByte(space, to), 3);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 2);
    CHECK_EQUAL(*fakeSpaceByte(space, page(3)), 4);
    CHECK(!isMapped(space, 2));
    finish(space);
}

// PROT_NONE pages are in no TLB: moved, nothing flushed, their bytes back with the rights.
TEST(mremapMovesPagesOutOfReach) {
    struct AddressSpace *space = movingSpace(2, RW);
    writePage(space, 1, 9);
    REQUIRE_EQUAL(addressSpaceProtect(space, HERE, 2 * PAGE_SIZE, REGION_ACCOUNT), 0);
    uint64_t generation = space->tlbGeneration;
    CHECK_EQUAL(remapTo(space, 0, 2, 2, FIXED, THERE + PAGE_SIZE), (int64_t)(THERE + PAGE_SIZE));
    // Once for the old table freed, none for the pages.
    CHECK_EQUAL(space->tlbGeneration, generation + 1);
    CHECK(!isMappedAt(space, THERE + 2 * PAGE_SIZE));
    REQUIRE_EQUAL(addressSpaceProtect(space, THERE + PAGE_SIZE, 2 * PAGE_SIZE, RW), 0);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE + 2 * PAGE_SIZE), 9);
    finish(space);
}

// Two whole tables and an edge each side, at the same offset in 2 MiB: the whole ones change places by one entry, the
// same tables at the new address; a 2 MiB range without a table costs none there.
TEST(mremapMovesWholeTables) {
    struct AddressSpace *space = movingSpace(5 * TABLE_PAGES, RW);
    uint64_t first = TABLE_PAGES - 1;
    uint64_t count = 3 * TABLE_PAGES + 2;
    writePage(space, first - 1, 1);
    writePage(space, first, 2);
    writePage(space, first + 1, 3);
    writePage(space, 3 * TABLE_PAGES + 5, 4);
    writePage(space, 4 * TABLE_PAGES, 5);
    writePage(space, 4 * TABLE_PAGES + 1, 6);
    uint64_t second = leafTable(space, page(TABLE_PAGES));
    uint64_t fourth = leafTable(space, page(3 * TABLE_PAGES));
    size_t held = pagesHeld();
    fakeSpaces.flushAllCount = 0;
    uint64_t to = THERE + first * PAGE_SIZE;
    uint64_t moved = THERE - HERE;
    CHECK_EQUAL(remapTo(space, first, count, count, FIXED, to), (int64_t)to);
    CHECK_EQUAL(leafTable(space, page(TABLE_PAGES) + moved), second);
    CHECK_EQUAL(leafTable(space, page(3 * TABLE_PAGES) + moved), fourth);
    CHECK_EQUAL(leafTable(space, page(2 * TABLE_PAGES) + moved), 0u);
    CHECK_EQUAL(leafTable(space, page(TABLE_PAGES)), 0u);
    CHECK_EQUAL(*fakeSpaceByte(space, page(first) + moved), 2);
    CHECK_EQUAL(*fakeSpaceByte(space, page(first + 1) + moved), 3);
    CHECK_EQUAL(*fakeSpaceByte(space, page(3 * TABLE_PAGES + 5) + moved), 4);
    CHECK_EQUAL(*fakeSpaceByte(space, page(4 * TABLE_PAGES) + moved), 5);
    CHECK_EQUAL(*fakeSpaceByte(space, page(first - 1)), 1);
    CHECK_EQUAL(*fakeSpaceByte(space, page(4 * TABLE_PAGES + 1)), 6);
    // A table more for each edge.
    CHECK_EQUAL(pagesHeld(), held + 2);
    CHECK_EQUAL(fakeSpaces.flushAllCount, 1u);
    finish(space);
}

// Off by a page, no table can move whole: entry by entry, across the tables' ends on either side.
TEST(mremapMovesEntriesWhereAlignmentsDiffer) {
    struct AddressSpace *space = movingSpace(2 * TABLE_PAGES, RW);
    static const uint64_t WRITTEN[] = {0, TABLE_PAGES - 2, TABLE_PAGES - 1, TABLE_PAGES, 2 * TABLE_PAGES - 1};
    for (size_t index = 0; index < sizeof WRITTEN / sizeof WRITTEN[0]; index++) {
        writePage(space, WRITTEN[index], (unsigned char)(index + 1));
    }
    uint64_t to = THERE + PAGE_SIZE;
    CHECK_EQUAL(remapTo(space, 0, 2 * TABLE_PAGES, 2 * TABLE_PAGES, FIXED, to), (int64_t)to);
    for (size_t index = 0; index < sizeof WRITTEN / sizeof WRITTEN[0]; index++) {
        CHECK_EQUAL(*fakeSpaceByte(space, to + WRITTEN[index] * PAGE_SIZE), (unsigned char)(index + 1));
        CHECK(!isMapped(space, WRITTEN[index]));
    }
    CHECK_EQUAL(leafTable(space, HERE), 0u);
    finish(space);
}

// 1 GiB, both ends aligned to it: one entry, the 2 MiB entries' table and all below it moved along.
TEST(mremapMovesAWholeGibibyte) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    uint64_t from = PAGE_SIZE_1G;
    uint64_t to = 5 * PAGE_SIZE_1G;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, from, PAGE_SIZE_1G, RW), 0);
    uint64_t last = PAGE_SIZE_1G - PAGE_SIZE;
    REQUIRE_EQUAL(addressSpaceFault(space, from, WRITE_FAULT), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, from + last, WRITE_FAULT), FAULT_HANDLED);
    *fakeSpaceByte(space, from + last) = 8;
    uint64_t table = leafTable(space, from + last);
    size_t used = fakeSpaces.physical.freedCount;
    const struct MremapRequest request = {
        .address = from, .oldLength = PAGE_SIZE_1G, .newLength = PAGE_SIZE_1G, .flags = FIXED, .newAddress = to};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &request), (int64_t)to);
    CHECK_EQUAL(*fakeSpaceByte(space, to + last), 8);
    CHECK_EQUAL(leafTable(space, to + last), table);
    CHECK(!isMappedAt(space, from));
    // Nothing made or freed but the release's borrowed page.
    CHECK_EQUAL(fakeSpaces.physical.freedCount, used + 1);
    CHECK_EQUAL(fakeSpaces.flushAllCount, 1u);
    CHECK_EQUAL(space->tlbGeneration, 1u);
    finish(space);
}

// A block holding a whole table goes where its tables can move whole, leaving up to 2 MiB above it free.
TEST(mremapPicksAnAddressWhereTablesMoveWhole) {
    struct AddressSpace *space = movingSpace(2 * TABLE_PAGES + 4, RW);
    writePage(space, TABLE_PAGES, 3);
    uint64_t table = leafTable(space, page(TABLE_PAGES));
    // From 3 pages into a table: the highest such address with room below BASE.
    uint64_t oldCount = 2 * TABLE_PAGES - 3;
    uint64_t newCount = 2 * TABLE_PAGES;
    uint64_t to = BASE - 3 * PAGE_SIZE_2M + 3 * PAGE_SIZE;
    CHECK_EQUAL(remap(space, 3, oldCount, newCount, MREMAP_MAYMOVE), (int64_t)to);
    CHECK_EQUAL(leafTable(space, to + (TABLE_PAGES - 3) * PAGE_SIZE), table);
    fakeSpaceCheckRegion(space, to, to, to + newCount * PAGE_SIZE, RW);
    finish(space);

    // One page short of a whole table: as any mapping.
    space = movingSpace(2 * TABLE_PAGES, RW);
    to = BASE - newCount * PAGE_SIZE;
    CHECK_EQUAL(remap(space, 3, 2 * TABLE_PAGES - 4, newCount, MREMAP_MAYMOVE), (int64_t)to);
    finish(space);
}

// Exactly one table from its start is enough.
TEST(mremapPicksAnAddressForASingleTable) {
    struct AddressSpace *space = movingSpace(TABLE_PAGES + 1, RW);
    CHECK_EQUAL(remap(space, 0, TABLE_PAGES, TABLE_PAGES + 1, MREMAP_MAYMOVE), (int64_t)(BASE - 2 * PAGE_SIZE_2M));
    finish(space);
}

// A length that wraps with the 2 MiB searched for on top, in memory never charged.
TEST(mremapRefusesALengthNearTheTopOfTheAddresses) {
    struct AddressSpace *space = movingSpace(TABLE_PAGES + 1, REGION_READ | REGION_NO_RESERVE);
    uint64_t newCount = (0 - PAGE_SIZE_2M) / PAGE_SIZE + 1;
    CHECK_EQUAL(remap(space, 0, TABLE_PAGES, newCount, MREMAP_MAYMOVE), -ENOMEM);
    finish(space);
}

// No room for 2 MiB more: the plain search, its exact fit off by a page.
TEST(mremapFallsBackToAnyAddress) {
    struct AddressSpace *space = movingSpace(TABLE_PAGES + 1, RW);
    writePage(space, 7, 3);
    uint64_t to = THERE + PAGE_SIZE;
    uint64_t newCount = TABLE_PAGES + 1;
    space->mmapBase = to + newCount * PAGE_SIZE;
    uint64_t blocked = page(TABLE_PAGES + 1);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, blocked, to - blocked, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, FAKE_SPACE_MMAP_MIN, HERE - FAKE_SPACE_MMAP_MIN, REGION_READ), 0);
    CHECK_EQUAL(remap(space, 0, TABLE_PAGES, newCount, MREMAP_MAYMOVE), (int64_t)to);
    CHECK_EQUAL(*fakeSpaceByte(space, to + 7 * PAGE_SIZE), 3);
    finish(space);
}

// What was at the new address goes: its pages freed, its region cut in two; the growth past the old length reads zeros.
TEST(mremapFixedReplacesWhatWasThere) {
    struct AddressSpace *space = movingSpace(1, RW);
    writePage(space, 0, 5);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, THERE, 4 * PAGE_SIZE, REGION_READ | REGION_WRITE), 0);
    for (uint64_t index = 0; index < 4; index++) {
        REQUIRE_EQUAL(addressSpaceFault(space, THERE + index * PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
        *fakeSpaceByte(space, THERE + index * PAGE_SIZE) = 6;
    }
    size_t held = pagesHeld();
    uint64_t to = THERE + PAGE_SIZE;
    CHECK_EQUAL(remapTo(space, 0, 1, 2, FIXED, to), (int64_t)to);
    // Two pages replaced, and the old table.
    CHECK_EQUAL(pagesHeld(), held - 3);
    CHECK_EQUAL(*fakeSpaceByte(space, to), 5);
    CHECK(!isMappedAt(space, to + PAGE_SIZE));
    CHECK_EQUAL(*fakeSpaceByte(space, THERE), 6);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE + 3 * PAGE_SIZE), 6);
    fakeSpaceCheckRegion(space, to, to, to + 2 * PAGE_SIZE, RW);
    CHECK_EQUAL(space->regionCount, 3u);
    finish(space);
}

// A whole table moved onto a range whose own table stayed: the empty one changes places and is freed with the old
// range.
TEST(mremapFixedSwapsTheTableItReplaces) {
    struct AddressSpace *space = movingSpace(TABLE_PAGES, RW);
    writePage(space, 9, 5);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, THERE, TABLE_PAGES * PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, THERE, WRITE_FAULT), FAULT_HANDLED);
    uint64_t table = leafTable(space, HERE);
    size_t held = pagesHeld();
    CHECK_EQUAL(remapTo(space, 0, TABLE_PAGES, TABLE_PAGES, FIXED, THERE), (int64_t)THERE);
    CHECK_EQUAL(leafTable(space, THERE), table);
    CHECK_EQUAL(leafTable(space, HERE), 0u);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE + 9 * PAGE_SIZE), 5);
    CHECK(!isMappedAt(space, THERE));
    CHECK_EQUAL(pagesHeld(), held - 2);
    finish(space);
}

// Moved by entries onto a range whose table stays for them, never freed: the replaced page goes, and the two pages the
// releases borrow.
TEST(mremapFixedKeepsTheTableItMovesInto) {
    struct AddressSpace *space = movingSpace(TABLE_PAGES + 1, RW);
    writePage(space, 1, 5);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, THERE, TABLE_PAGES * PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, THERE, WRITE_FAULT), FAULT_HANDLED);
    size_t freed = fakeSpaces.physical.freedCount;
    CHECK_EQUAL(remapTo(space, 1, TABLE_PAGES, TABLE_PAGES, FIXED, THERE), (int64_t)THERE);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE), 5);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, freed + 3);
    finish(space);
}

// Both ranges inside one region: side by side (one cut does for both) and apart.
TEST(mremapFixedMovesWithinARegion) {
    struct AddressSpace *space = movingSpace(8, RW);
    for (uint64_t index = 0; index < 8; index++) {
        writePage(space, index, (unsigned char)(index + 1));
    }
    CHECK_EQUAL(remapTo(space, 2, 1, 1, FIXED, page(3)), (int64_t)page(3));
    CHECK_EQUAL(*fakeSpaceByte(space, page(3)), 3);
    checkPages(space, 0, 2, RW);
    checkPages(space, 3, 8, RW);
    CHECK_EQUAL(remapTo(space, 4, 1, 1, FIXED, page(6)), (int64_t)page(6));
    CHECK_EQUAL(*fakeSpaceByte(space, page(6)), 5);
    CHECK_EQUAL(*fakeSpaceByte(space, page(7)), 8);
    checkPages(space, 3, 4, RW);
    checkPages(space, 5, 8, RW);
    // The last page of a region up by one, the new region joining what is left only after the old range went.
    CHECK_EQUAL(remapTo(space, 7, 1, 1, FIXED, page(8)), (int64_t)page(8));
    checkPages(space, 5, 7, RW);
    checkPages(space, 8, 9, RW);
    CHECK_EQUAL(*fakeSpaceByte(space, page(8)), 8);
    finish(space);
}

// The tail past the new length goes too, across other regions and holes, as Linux's munmap of it.
TEST(mremapFixedShrinksAsItMoves) {
    struct AddressSpace *space = movingSpace(3, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(4), 2 * PAGE_SIZE, REGION_READ | REGION_WRITE), 0);
    writePage(space, 0, 5);
    writePage(space, 2, 6);
    writePage(space, 4, 7);
    writePage(space, 5, 8);
    size_t held = pagesHeld();
    CHECK_EQUAL(remapTo(space, 0, 5, 1, FIXED, THERE), (int64_t)THERE);
    fakeSpaceCheckRegion(space, HERE, page(5), page(6), REGION_READ | REGION_WRITE);
    fakeSpaceCheckRegion(space, THERE, THERE, THERE + PAGE_SIZE, RW);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE), 5);
    CHECK_EQUAL(*fakeSpaceByte(space, page(5)), 8);
    CHECK_EQUAL(pagesHeld(), held - 2 + 1);
    finish(space);
}

// The old region stays and reads zeros; its place picked as any, or the hint's.
TEST(mremapDontunmapLeavesTheRegionEmpty) {
    struct AddressSpace *space = movingSpace(2, RW);
    writePage(space, 0, 5);
    uint64_t to = BASE - 2 * PAGE_SIZE;
    CHECK_EQUAL(remap(space, 0, 2, 2, DONTUNMAP), (int64_t)to);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(*fakeSpaceByte(space, to), 5);
    CHECK(!isMapped(space, 0));
    CHECK(!addressSpaceFindRegion(space, HERE)->written);
    CHECK(addressSpaceFindRegion(space, to)->written);
    writePage(space, 0, 0);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, DONTUNMAP, THERE), (int64_t)THERE);
    checkPages(space, 0, 2, RW);
    // Part of the region was left as it was.
    CHECK(addressSpaceFindRegion(space, HERE)->written);
    // The hint taken: the search instead. Fixed: replaced.
    writePage(space, 1, 9);
    CHECK_EQUAL(remapTo(space, 1, 1, 1, DONTUNMAP, THERE), (int64_t)(to - PAGE_SIZE));
    CHECK_EQUAL(*fakeSpaceByte(space, to - PAGE_SIZE), 9);
    CHECK_EQUAL(remapTo(space, 0, 1, 1, DONTUNMAP | MREMAP_FIXED, THERE), (int64_t)THERE);
    CHECK(!isMappedAt(space, THERE));
    finish(space);
}

// A locked block's growth is faulted in after, in place or moved (sys_mremap's mm_populate from new_addr + old_len);
// a shrink, a refusal or an unlocked block asks for nothing.
TEST(mremapPopulatesALockedBlocksGrowth) {
    struct AddressSpace *space = movingSpace(2, RW | REGION_LOCKED);
    struct PopulateRange populate = {.start = 1, .length = 1};
    const struct MremapRequest inPlace = {.address = HERE, .oldLength = 2 * PAGE_SIZE, .newLength = 3 * PAGE_SIZE};
    CHECK_EQUAL(mremapChange(space, &inPlace, &populate), (int64_t)HERE);
    CHECK_EQUAL(populate.start, page(2));
    CHECK_EQUAL(populate.length, PAGE_SIZE);
    CHECK_EQUAL(space->pageCounts.locked, 3u);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), PAGE_SIZE, RW), 0);
    uint64_t to = BASE - 5 * PAGE_SIZE;
    const struct MremapRequest moved = {
        .address = HERE, .oldLength = 3 * PAGE_SIZE, .newLength = 5 * PAGE_SIZE, .flags = MREMAP_MAYMOVE};
    CHECK_EQUAL(mremapChange(space, &moved, &populate), (int64_t)to);
    CHECK_EQUAL(populate.start, to + 3 * PAGE_SIZE);
    CHECK_EQUAL(populate.length, 2 * PAGE_SIZE);
    CHECK_EQUAL(space->pageCounts.locked, 5u);
    const struct MremapRequest shrunk = {.address = to, .oldLength = 5 * PAGE_SIZE, .newLength = PAGE_SIZE};
    CHECK_EQUAL(mremapChange(space, &shrunk, &populate), (int64_t)to);
    CHECK_EQUAL(populate.length, 0u);
    CHECK_EQUAL(space->pageCounts.locked, 1u);
    populate.length = 1;
    const struct MremapRequest refused = {.address = to, .oldLength = PAGE_SIZE, .newLength = 0};
    CHECK_EQUAL(mremapChange(space, &refused, &populate), -EINVAL);
    CHECK_EQUAL(populate.length, 0u);
    finish(space);

    space = movingSpace(1, RW);
    populate.length = 1;
    const struct MremapRequest unlocked = {.address = HERE, .oldLength = PAGE_SIZE, .newLength = 2 * PAGE_SIZE};
    CHECK_EQUAL(mremapChange(space, &unlocked, &populate), (int64_t)HERE);
    CHECK_EQUAL(populate.length, 0u);
    finish(space);
}

// MREMAP_DONTUNMAP unlocks the block it leaves, and only it: Linux's master (Dec 2026) splits the old region first
// (needs_pre_split), where 6.12 unlocked the whole region. The new block stays locked, so the count stays.
TEST(mremapDontunmapUnlocksWhatItLeaves) {
    struct AddressSpace *space = movingSpace(3, RW | REGION_LOCKED);
    writePage(space, 1, 5);
    struct PopulateRange populate = {};
    const struct MremapRequest request = {
        .address = page(1), .oldLength = PAGE_SIZE, .newLength = PAGE_SIZE, .flags = DONTUNMAP};
    uint64_t to = BASE - PAGE_SIZE;
    CHECK_EQUAL(mremapChange(space, &request, &populate), (int64_t)to);
    checkPages(space, 0, 1, RW | REGION_LOCKED);
    checkPages(space, 1, 2, RW);
    checkPages(space, 2, 3, RW | REGION_LOCKED);
    fakeSpaceCheckRegion(space, to, to, BASE, RW | REGION_LOCKED);
    CHECK_EQUAL(space->pageCounts.locked, 3u);
    CHECK_EQUAL(populate.length, 0u);
    CHECK(!addressSpaceFindRegion(space, page(1))->written);
    CHECK_EQUAL(*fakeSpaceByte(space, to), 5);
    finish(space);
}

// Shared memory moves and grows; the two calls that need its pages at two addresses wait for fork.
TEST(mremapMovesSharedMemoryButNeverDuplicatesIt) {
    static constexpr enum RegionFlags SHARED = REGION_READ | REGION_WRITE | REGION_SHARED;
    struct AddressSpace *space = movingSpace(1, SHARED);
    writePage(space, 0, 5);
    CHECK_EQUAL(remap(space, 0, 0, 1, MREMAP_MAYMOVE), -EINVAL);
    CHECK_EQUAL(remap(space, 0, 1, 1, DONTUNMAP), -EINVAL);
    CHECK_EQUAL(remapTo(space, 0, 1, 2, FIXED, THERE), (int64_t)THERE);
    fakeSpaceCheckRegion(space, THERE, THERE, THERE + 2 * PAGE_SIZE, SHARED);
    CHECK_EQUAL(*fakeSpaceByte(space, THERE), 5);
    finish(space);
}

// Linux's margins: a move needs 4 regions below the limit, MREMAP_FIXED and MREMAP_DONTUNMAP 6.
TEST(mremapMovesOnlyWellBelowTheRegionLimit) {
    struct AddressSpace *space = movingSpace(2, RW);
    fakeSpaces.memory.maxMapCount = 4;
    CHECK_EQUAL(remap(space, 0, 1, 2, MREMAP_MAYMOVE), -ENOMEM);
    fakeSpaces.memory.maxMapCount = 5;
    CHECK_EQUAL(remap(space, 0, 1, 2, MREMAP_MAYMOVE), (int64_t)(BASE - 2 * PAGE_SIZE));
    // Two regions now.
    fakeSpaces.memory.maxMapCount = 7;
    CHECK_EQUAL(remapTo(space, 1, 1, 1, FIXED, THERE), -ENOMEM);
    CHECK_EQUAL(remap(space, 1, 1, 1, DONTUNMAP), -ENOMEM);
    fakeSpaces.memory.maxMapCount = 8;
    CHECK_EQUAL(remapTo(space, 1, 1, 1, FIXED, THERE), (int64_t)THERE);
    finish(space);
}

// The overcommit guess sees the growth alone, or all of it when the old region stays; memory never charged, nothing.
TEST(mremapChargesWhatIsAdded) {
    struct AddressSpace *space = movingSpace(4, RW);
    fakeSpaces.ramPages = 2;
    CHECK_EQUAL(remap(space, 0, 4, 7, 0), -ENOMEM);
    CHECK_EQUAL(remap(space, 0, 4, 6, 0), (int64_t)HERE);
    CHECK_EQUAL(remap(space, 0, 3, 6, MREMAP_MAYMOVE), -ENOMEM);
    CHECK_EQUAL(remapTo(space, 0, 3, 6, FIXED, THERE), -ENOMEM);
    CHECK_EQUAL(remap(space, 0, 3, 3, DONTUNMAP), -ENOMEM);
    checkPages(space, 0, 6, RW);
    CHECK_EQUAL(remapTo(space, 0, 3, 5, FIXED, THERE), (int64_t)THERE);
    CHECK_EQUAL(remapTo(space, 3, 3, 1, FIXED, page(0)), (int64_t)page(0));
    finish(space);

    space = movingSpace(1, REGION_READ | REGION_WRITE | REGION_NO_RESERVE);
    fakeSpaces.ramPages = 2;
    CHECK_EQUAL(remap(space, 0, 1, 9, 0), (int64_t)HERE);
    CHECK_EQUAL(remap(space, 0, 9, 9, DONTUNMAP), (int64_t)(BASE - 9 * PAGE_SIZE));
    finish(space);
}

// A move cutting the old region and the replaced one, across two tables at the new place.
static int64_t moveNeedingMost(struct AddressSpace *space, uint64_t to) {
    return remapTo(space, 1, 2, 2, FIXED, to);
}

// Out of records at each of the three: refused, nothing changed, the records had given back.
TEST(mremapOutOfRecordsChangesNothing) {
    for (size_t room = 0; room <= 3; room++) {
        struct AddressSpace *space = movingSpace(4, RW);
        REQUIRE_EQUAL(addressSpaceAddRegion(space, THERE, 4 * PAGE_SIZE, REGION_READ | REGION_WRITE), 0);
        writePage(space, 1, 5);
        REQUIRE_EQUAL(addressSpaceFault(space, THERE + PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
        *fakeSpaceByte(space, THERE + PAGE_SIZE) = 6;
        fakeSpaces.regionsMost = fakeSpaces.regionsMade + room;
        int64_t result = moveNeedingMost(space, THERE + PAGE_SIZE);
        CHECK_EQUAL(result, room == 3 ? (int64_t)(THERE + PAGE_SIZE) : -ENOMEM);
        CHECK_EQUAL(space->regionCount, room == 3 ? 5u : 2u);
        CHECK_EQUAL(*fakeSpaceByte(space, THERE + PAGE_SIZE), room == 3 ? 5 : 6);
        CHECK_EQUAL(isMapped(space, 1), room != 3);
        finish(space);
    }
}

// Out of tables at each of the three the new place needs (one of 2 MiB entries, two of 4 KiB): refused, nothing
// changed, the tables made given back.
TEST(mremapOutOfTablesChangesNothing) {
    for (size_t room = 0; room <= 3; room++) {
        struct AddressSpace *space = movingSpace(4, RW);
        writePage(space, 1, 5);
        writePage(space, 2, 6);
        size_t held = pagesHeld();
        fakeSpaces.physical.most = fakeSpaces.physical.used + room;
        uint64_t to = 2 * PAGE_SIZE_1G + PAGE_SIZE_2M - PAGE_SIZE;
        CHECK_EQUAL(moveNeedingMost(space, to), room == 3 ? (int64_t)to : -ENOMEM);
        if (room == 3) {
            CHECK_EQUAL(*fakeSpaceByte(space, to), 5);
            CHECK_EQUAL(*fakeSpaceByte(space, to + PAGE_SIZE), 6);
        } else {
            CHECK_EQUAL(pagesHeld(), held);
            checkPages(space, 0, 4, RW);
            CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 5);
        }
        finish(space);
    }
}

// The replaced range keeps its pages when the move cannot be made.
TEST(mremapOutOfTablesKeepsWhatItWouldReplace) {
    struct AddressSpace *space = movingSpace(1, RW);
    writePage(space, 0, 5);
    uint64_t to = THERE + PAGE_SIZE_2M - PAGE_SIZE;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, to, 2 * PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, to + PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
    *fakeSpaceByte(space, to + PAGE_SIZE) = 6;
    fakeSpaces.physical.most = fakeSpaces.physical.used;
    CHECK_EQUAL(remapTo(space, 0, 1, 2, FIXED, to), -ENOMEM);
    CHECK_EQUAL(*fakeSpaceByte(space, to + PAGE_SIZE), 6);
    CHECK_EQUAL(*fakeSpaceByte(space, HERE), 5);
    fakeSpaceCheckRegion(space, to, to, to + 2 * PAGE_SIZE, RW);
    finish(space);
}

// What no mremap asks, refused all the same.
TEST(addressSpaceMoveAndExtendRefuseBadRanges) {
    struct AddressSpace *space = spaceWith(4, RW);
    static const struct RegionMove BAD[] = {
        {.from = HERE + 1, .oldSize = PAGE_SIZE, .to = THERE, .newSize = PAGE_SIZE},
        {.from = HERE, .oldSize = 0, .to = THERE, .newSize = PAGE_SIZE},
        {.from = HERE, .oldSize = PAGE_SIZE, .to = USER_SPACE_END, .newSize = PAGE_SIZE},
        {.from = HERE, .oldSize = 2 * PAGE_SIZE, .to = HERE + PAGE_SIZE, .newSize = 2 * PAGE_SIZE},
        {.from = HERE, .oldSize = PAGE_SIZE, .to = THERE, .newSize = 2 * PAGE_SIZE, .keepOld = true},
        {.from = HERE, .oldSize = 5 * PAGE_SIZE, .to = THERE, .newSize = 5 * PAGE_SIZE},
        {.from = HERE - PAGE_SIZE, .oldSize = PAGE_SIZE, .to = THERE, .newSize = PAGE_SIZE},
    };
    for (size_t index = 0; index < sizeof BAD / sizeof BAD[0]; index++) {
        CHECK_EQUAL(addressSpaceMove(space, &BAD[index]), -EINVAL);
    }
    CHECK_EQUAL(addressSpaceExtend(space, page(3), PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceExtend(space, page(5), PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceExtend(space, page(4), 1), -EINVAL);
    CHECK_EQUAL(addressSpaceExtend(space, 0, PAGE_SIZE), -EINVAL);
    const struct PageTableMemory *tables = &fakeSpaces.tables;
    CHECK_EQUAL(pageTablePrepareMove(tables, space->root, HERE, THERE, 0), -EINVAL);
    CHECK_EQUAL(pageTablePrepareMove(tables, space->root, HERE, THERE + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTablePrepareMove(tables, space->root, HERE, USER_HALF_END, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTablePrepareMove(tables, space->root, HERE, HERE + PAGE_SIZE, 2 * PAGE_SIZE), -EINVAL);
    checkPages(space, 0, 4, RW);
    finish(space);
}
