// madvise(2) (mm/madvise.h) and the pages dropped under it (addressSpaceDropPages), by Linux v6.12's do_madvise,
// madvise_walk_vmas, madvise_vma_behavior and madvise_populate, and the man page madvise(2).
#include "mm/madvise.h"

#include "lib/errno.h"
#include "mm/mmap.h"
#include "region_pages_helpers.h"

static constexpr enum RegionFlags SHARED = REGION_READ | REGION_WRITE | REGION_SHARED;

static int advise(struct AddressSpace *space, uint64_t first, uint64_t count, int advice) {
    return adviseRange(space, page(first), count * PAGE_SIZE, advice);
}

static size_t pagesHeld(void) {
    return fakePhysicalHeld(&fakeSpaces.physical);
}

TEST(madviseRefusesInLinuxsOrder) {
    struct AddressSpace *space = spaceWith(2, RW);
    writePage(space, 0, 1);
    // The advice comes first, even for a length of 0. Huge pages and KSM are refused as by a Linux without them, the
    // hwpoison test calls too, and 102 (6.13's MADV_GUARD_INSTALL).
    static const int UNKNOWN[] = {-1, 5, 7, 12, 13, 14, 15, 25, 100, 101, 102};
    for (size_t index = 0; index < sizeof UNKNOWN / sizeof UNKNOWN[0]; index++) {
        CHECK_EQUAL(adviseRange(space, HERE, 0, UNKNOWN[index]), -EINVAL);
    }
    CHECK_EQUAL(adviseRange(space, HERE + 1, 0, MADV_DONTNEED), -EINVAL);
    // A length that page-aligns to 0, and a range past 2^64: -EINVAL, where mprotect says -ENOMEM.
    CHECK_EQUAL(adviseRange(space, HERE, UINT64_MAX, MADV_DONTNEED), -EINVAL);
    CHECK_EQUAL(adviseRange(space, HERE, 0 - HERE + PAGE_SIZE, MADV_DONTNEED), -EINVAL);
    CHECK_EQUAL(adviseRange(space, 0, 0, MADV_DONTNEED), 0);
    CHECK_EQUAL(advise(space, 2, 1, MADV_DONTNEED), -ENOMEM);
    CHECK_EQUAL(adviseRange(space, HERE - PAGE_SIZE, PAGE_SIZE, MADV_DONTNEED), -ENOMEM);
    CHECK(isMapped(space, 0));
    finish(space);
}

// The walk of regions changes nothing under the read lock; what changes flags needs the write lock.
TEST(madviseTakesTheWriteLockOnlyForFlags) {
    static const int READS[] = {MADV_WILLNEED, MADV_DONTNEED,      MADV_FREE,           MADV_REMOVE,         MADV_COLD,
                                MADV_PAGEOUT,  MADV_POPULATE_READ, MADV_POPULATE_WRITE, MADV_DONTNEED_LOCKED};
    for (size_t index = 0; index < sizeof READS / sizeof READS[0]; index++) {
        CHECK(!madviseNeedsWriteLock(READS[index]));
    }
    static const int WRITES[] = {MADV_NORMAL,   MADV_RANDOM, MADV_SEQUENTIAL, MADV_DONTFORK,  MADV_DOFORK,
                                 MADV_DONTDUMP, MADV_DODUMP, MADV_WIPEONFORK, MADV_KEEPONFORK};
    for (size_t index = 0; index < sizeof WRITES / sizeof WRITES[0]; index++) {
        CHECK(madviseNeedsWriteLock(WRITES[index]));
    }
}

// Each way of dropping pages: freed at once, the region and the tables kept, zeros on the next touch; the pages either
// side untouched; a length rounded up to a page.
TEST(madviseDropsPagesKeepingRegionAndTables) {
    static const int DROPS[] = {MADV_DONTNEED, MADV_DONTNEED_LOCKED, MADV_FREE};
    for (size_t index = 0; index < sizeof DROPS / sizeof DROPS[0]; index++) {
        struct AddressSpace *space = spaceWith(4, RW);
        for (uint64_t written = 0; written < 4; written++) {
            writePage(space, written, 7);
        }
        size_t held = pagesHeld();
        uint64_t generation = space->tlbGeneration;
        fakeSpaces.flushCount = 0;
        CHECK_EQUAL(adviseRange(space, page(1), PAGE_SIZE + 1, DROPS[index]), 0);
        CHECK_EQUAL(pagesHeld(), held - 2);
        CHECK(isMapped(space, 0) && !isMapped(space, 1) && !isMapped(space, 2) && isMapped(space, 3));
        CHECK_EQUAL(fakeSpaces.flushCount, 2u);
        CHECK_EQUAL(fakeSpaces.flushed[0], page(1));
        CHECK_EQUAL(fakeSpaces.flushed[1], page(2));
        CHECK_EQUAL(space->tlbGeneration, generation + 1);
        // No table freed, so no other core called: lazy ones flush at their next switch.
        CHECK_EQUAL(fakeSpaces.tableFlushes, 0u);
        checkPages(space, 0, 4, RW);
        // One page back, no table: the table stayed.
        CHECK_EQUAL(addressSpaceFault(space, page(1), WRITE_FAULT), FAULT_HANDLED);
        CHECK_EQUAL(pagesHeld(), held - 1);
        CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 0);
        CHECK_EQUAL(*fakeSpaceByte(space, page(3)), 7);
        finish(space);
    }
}

// A whole 2 MiB table's reach dropped, as a munmap would free the table; nothing there the second time, nothing
// flushed.
TEST(madviseKeepsATableItEmptied) {
    struct AddressSpace *space = spaceWith(2 * PAGE_TABLE_ENTRIES, RW);
    writePage(space, 0, 1);
    writePage(space, PAGE_TABLE_ENTRIES + 5, 1);
    size_t held = pagesHeld();
    CHECK_EQUAL(advise(space, 0, 2 * PAGE_TABLE_ENTRIES, MADV_DONTNEED), 0);
    CHECK_EQUAL(pagesHeld(), held - 2);
    // Spread over more pages than are flushed one by one.
    CHECK_EQUAL(fakeSpaces.flushAllCount, 1u);
    uint64_t generation = space->tlbGeneration;
    CHECK_EQUAL(advise(space, 0, 2 * PAGE_TABLE_ENTRIES, MADV_DONTNEED), 0);
    CHECK_EQUAL(space->tlbGeneration, generation);
    CHECK_EQUAL(pagesHeld(), held - 2);
    finish(space);
}

// The zero page is every space's, never freed; a page kept out of reach by PROT_NONE is dropped too.
TEST(madviseDropsTheZeroPagesEntryAndPagesOutOfReach) {
    struct AddressSpace *space = spaceWith(2, RW);
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    writePage(space, 1, 9);
    REQUIRE_EQUAL(addressSpaceProtect(space, page(1), PAGE_SIZE, REGION_ACCOUNT), 0);
    size_t held = pagesHeld();
    CHECK_EQUAL(advise(space, 0, 2, MADV_DONTNEED), 0);
    CHECK_EQUAL(pagesHeld(), held - 1);
    CHECK(!isMapped(space, 0));
    REQUIRE_EQUAL(addressSpaceProtect(space, page(1), PAGE_SIZE, RW), 0);
    CHECK(!isMapped(space, 1));
    finish(space);
}

// Holes are skipped and answered at the end, what lies past them still done, flags too.
TEST(madviseSkipsHolesAndAnswersEnomem) {
    struct AddressSpace *space = spaceWith(2, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), 2 * PAGE_SIZE, RW), 0);
    writePage(space, 1, 1);
    writePage(space, 3, 1);
    writePage(space, 4, 1);
    CHECK_EQUAL(advise(space, 1, 3, MADV_DONTNEED), -ENOMEM);
    CHECK(!isMapped(space, 1) && !isMapped(space, 3) && isMapped(space, 4));
    CHECK_EQUAL(advise(space, 0, 9, MADV_DONTDUMP), -ENOMEM);
    checkPages(space, 0, 2, RW | REGION_DONT_DUMP);
    checkPages(space, 3, 5, RW | REGION_DONT_DUMP);
    // From a hole, and over two regions touching each other without one.
    CHECK_EQUAL(adviseRange(space, HERE - PAGE_SIZE, 2 * PAGE_SIZE, MADV_DODUMP), -ENOMEM);
    checkPages(space, 0, 1, RW);
    checkPages(space, 1, 2, RW | REGION_DONT_DUMP);
    CHECK_EQUAL(advise(space, 0, 2, MADV_DODUMP), 0);
    checkPages(space, 0, 2, RW);
    finish(space);
}

// Linux keeps shared memory's pages in a file of its own: DONTNEED unmaps them and loses nothing, REMOVE erases them,
// and FREE is for private memory.
TEST(madviseLosesSharedMemoryOnlyByRemove) {
    struct AddressSpace *space = spaceWith(1, SHARED);
    writePage(space, 0, 5);
    CHECK_EQUAL(advise(space, 0, 1, MADV_DONTNEED), 0);
    CHECK_EQUAL(advise(space, 0, 1, MADV_DONTNEED_LOCKED), 0);
    CHECK_EQUAL(advise(space, 0, 1, MADV_FREE), -EINVAL);
    CHECK_EQUAL(*fakeSpaceByte(space, page(0)), 5);
    CHECK_EQUAL(advise(space, 0, 1, MADV_REMOVE), 0);
    CHECK(!isMapped(space, 0));
    CHECK_EQUAL(advise(space, 0, 1, MADV_WIPEONFORK), -EINVAL);
    CHECK_EQUAL(advise(space, 0, 1, MADV_DONTFORK), 0);
    checkPages(space, 0, 1, SHARED | REGION_DONT_COPY);
    finish(space);
}

TEST(madviseRemoveIsRefusedForPrivateMemory) {
    struct AddressSpace *space = spaceWith(1, RW);
    writePage(space, 0, 5);
    CHECK_EQUAL(advise(space, 0, 1, MADV_REMOVE), -EINVAL);
    CHECK_EQUAL(*fakeSpaceByte(space, page(0)), 5);
    finish(space);
}

// Nothing is swapped, so there is nothing to bring in or push out; the pages stay.
TEST(madviseAcceptsAdviceOnSwap) {
    struct AddressSpace *space = spaceWith(1, RW);
    writePage(space, 0, 5);
    CHECK_EQUAL(advise(space, 0, 1, MADV_WILLNEED), 0);
    CHECK_EQUAL(advise(space, 0, 1, MADV_COLD), 0);
    CHECK_EQUAL(advise(space, 0, 1, MADV_PAGEOUT), 0);
    CHECK_EQUAL(advise(space, 0, 2, MADV_COLD), -ENOMEM);
    CHECK_EQUAL(*fakeSpaceByte(space, page(0)), 5);
    checkPages(space, 0, 1, RW);
    finish(space);
}

// Locked pages stay (madvise_dontneed_free_valid_vma, madvise_remove, can_madv_lru_vma), shared ones too; only
// MADV_DONTNEED_LOCKED drops them.
TEST(madviseKeepsLockedPages) {
    static const int REFUSED[] = {MADV_DONTNEED, MADV_FREE, MADV_REMOVE, MADV_COLD, MADV_PAGEOUT};
    static const enum RegionFlags KINDS[] = {RW | REGION_LOCKED, SHARED | REGION_LOCKED};
    for (size_t kind = 0; kind < 2; kind++) {
        struct AddressSpace *space = spaceWith(1, KINDS[kind]);
        writePage(space, 0, 5);
        for (size_t index = 0; index < sizeof REFUSED / sizeof REFUSED[0]; index++) {
            CHECK_EQUAL(advise(space, 0, 1, REFUSED[index]), -EINVAL);
        }
        CHECK_EQUAL(advise(space, 0, 1, MADV_WILLNEED), 0);
        CHECK_EQUAL(*fakeSpaceByte(space, page(0)), 5);
        CHECK_EQUAL(advise(space, 0, 1, MADV_DONTNEED_LOCKED), 0);
        CHECK_EQUAL(isMapped(space, 0), kind == 1);
        finish(space);
    }
}

// Each kept as Linux's vm_flags bit, /proc/self/smaps's later.
TEST(madviseKeepsAdviceAsRegionFlags) {
    struct AddressSpace *space = spaceWith(1, RW);
    static const struct {
        int advice;
        uint64_t added;
    } STEPS[] = {
        {.advice = MADV_SEQUENTIAL, .added = 0x8000},    {.advice = MADV_RANDOM, .added = 0x10000},
        {.advice = MADV_SEQUENTIAL, .added = 0x8000},    {.advice = MADV_NORMAL, .added = 0},
        {.advice = MADV_RANDOM, .added = 0x10000},       {.advice = MADV_NORMAL, .added = 0},
        {.advice = MADV_DONTFORK, .added = 0x20000},     {.advice = MADV_WIPEONFORK, .added = 0x2020000},
        {.advice = MADV_DONTDUMP, .added = 0x6020000},   {.advice = MADV_DOFORK, .added = 0x6000000},
        {.advice = MADV_KEEPONFORK, .added = 0x4000000}, {.advice = MADV_DODUMP, .added = 0},
    };
    for (size_t index = 0; index < sizeof STEPS / sizeof STEPS[0]; index++) {
        CHECK_EQUAL(advise(space, 0, 1, STEPS[index].advice), 0);
        checkPages(space, 0, 1, RW | (enum RegionFlags)STEPS[index].added);
    }
    finish(space);
}

// Droppable memory is always wiped on fork and never dumped.
TEST(madviseKeepsDroppableMemoryVolatile) {
    struct AddressSpace *space = spaceWith(1, DROPPABLE);
    CHECK_EQUAL(advise(space, 0, 1, MADV_KEEPONFORK), -EINVAL);
    CHECK_EQUAL(advise(space, 0, 1, MADV_DODUMP), -EINVAL);
    CHECK_EQUAL(advise(space, 0, 1, MADV_REMOVE), -EINVAL);
    CHECK_EQUAL(advise(space, 0, 1, MADV_FREE), 0);
    checkPages(space, 0, 1, DROPPABLE);
    finish(space);
}

// Regions cut and joined as mprotect's; the pages and the TLB left alone.
TEST(madviseCutsAndJoinsRegionsWithoutTouchingPages) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 1, 3);
    uint64_t generation = space->tlbGeneration;
    CHECK_EQUAL(advise(space, 1, 1, MADV_DONTFORK), 0);
    CHECK_EQUAL(space->regionCount, 3);
    checkPages(space, 0, 1, RW);
    checkPages(space, 1, 2, RW | REGION_DONT_COPY);
    checkPages(space, 2, 3, RW);
    fakeSpaceCheckRegions(space);
    CHECK_EQUAL(advise(space, 0, 3, MADV_DOFORK), 0);
    checkPages(space, 0, 3, RW);
    CHECK_EQUAL(space->tlbGeneration, generation);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 3);
    finish(space);
}

// The man page's -EAGAIN: a kernel resource was temporarily unavailable.
TEST(madviseWithoutARecordIsEagain) {
    struct AddressSpace *space = spaceWith(3, RW);
    fakeSpaces.memory.maxMapCount = 2;
    CHECK_EQUAL(advise(space, 1, 1, MADV_DONTFORK), -EAGAIN);
    fakeSpaces.memory.maxMapCount = FAKE_SPACE_MAX_MAP_COUNT;
    fakeSpaces.regionsMost = fakeSpaces.regionsMade;
    CHECK_EQUAL(advise(space, 1, 1, MADV_DONTFORK), -EAGAIN);
    checkPages(space, 0, 3, RW);
    // Advice already followed needs none, nor does dropping pages.
    CHECK_EQUAL(advise(space, 1, 1, MADV_DOFORK), 0);
    CHECK_EQUAL(advise(space, 1, 1, MADV_DONTNEED), 0);
    finish(space);
}

TEST(madvisePopulatesForReadingOrWriting) {
    struct AddressSpace *space = spaceWith(4, RW);
    writePage(space, 1, 8);
    CHECK_EQUAL(advise(space, 0, 2, MADV_POPULATE_READ), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(0)).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 8);
    CHECK(!isMapped(space, 2));
    CHECK_EQUAL(advise(space, 0, 3, MADV_POPULATE_WRITE), 0);
    CHECK(fakeSpaceTranslate(space, page(0)).physical != fakeSpaces.memory.zeroPage);
    CHECK((fakeSpaceTranslate(space, page(2)).flags & PAGE_WRITE) != 0);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 8);
    CHECK(!isMapped(space, 3));
    finish(space);
}

// The first page that cannot be had ends it, those before staying: a hole -ENOMEM (a stack above it not grown), rights
// missing -EINVAL. Reading needs PROT_READ itself (check_vma_flags), though x86 could read a write-only page.
TEST(madvisePopulateStopsAtTheFirstRefusal) {
    struct AddressSpace *space = spaceWith(1, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(1), PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, REGION_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), PAGE_SIZE, REGION_EXEC), 0);
    CHECK_EQUAL(advise(space, 0, 3, MADV_POPULATE_WRITE), -EINVAL);
    CHECK(isMapped(space, 0) && !isMapped(space, 1) && !isMapped(space, 2));
    CHECK_EQUAL(advise(space, 1, 2, MADV_POPULATE_READ), -EINVAL);
    CHECK(isMapped(space, 1) && !isMapped(space, 2));
    CHECK_EQUAL(advise(space, 3, 1, MADV_POPULATE_READ), -EINVAL);
    CHECK_EQUAL(advise(space, 2, 1, MADV_POPULATE_WRITE), 0);
    CHECK_EQUAL(advise(space, 4, 1, MADV_POPULATE_READ), -ENOMEM);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(600), PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(advise(space, 599, 2, MADV_POPULATE_WRITE), -ENOMEM);
    CHECK(!isMapped(space, 600));
    checkPages(space, 600, 601, RW | REGION_GROWS_DOWN);
    // A hole is told before the rights of the region above it.
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(700), PAGE_SIZE, REGION_READ), 0);
    CHECK_EQUAL(advise(space, 699, 2, MADV_POPULATE_WRITE), -ENOMEM);
    finish(space);
}

TEST(madvisePopulateOutOfMemoryIsEnomem) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 0, 1);
    fakeSpaces.physical.most = fakeSpaces.physical.used + 1;
    CHECK_EQUAL(advise(space, 0, 3, MADV_POPULATE_WRITE), -ENOMEM);
    CHECK(isMapped(space, 1) && !isMapped(space, 2));
    finish(space);
}

TEST(droppingPagesOutsideUserSpaceIsEinval) {
    struct AddressSpace *space = spaceWith(1, RW);
    CHECK_EQUAL(addressSpaceDropPages(space, HERE + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceDropPages(space, HERE, 0), -EINVAL);
    CHECK_EQUAL(addressSpaceDropPages(space, USER_SPACE_END - PAGE_SIZE, 2 * PAGE_SIZE), -EINVAL);
    finish(space);
}
