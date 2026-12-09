// mlock(2), mlock2(2) and munlock(2) (mm/mlock.h) and the locked pages counted under them, by Linux v6.12's do_mlock,
// apply_vma_lock_flags, mlock_fixup and __mm_populate, and the man page mlock(2).
#include "mm/mlock.h"

#include "lib/errno.h"
#include "mm/mmap.h"
#include "region_pages_helpers.h"

static constexpr enum RegionFlags LOCKED = RW | REGION_LOCKED;
static constexpr enum RegionFlags ON_FAULT = REGION_LOCKED | REGION_LOCK_ON_FAULT;

static int lock(struct AddressSpace *space, uint64_t first, uint64_t count, enum RegionFlags lock) {
    return mlockChange(space, page(first), count * PAGE_SIZE, lock);
}

static uint64_t lockedPages(const struct AddressSpace *space) {
    return space->pageCounts.locked;
}

TEST(mlock2TakesOnlyMlockOnfault) {
    enum RegionFlags lock = 0;
    CHECK_EQUAL(mlockFlags(0, &lock), 0);
    CHECK_EQUAL((uint64_t)lock, (uint64_t)REGION_LOCKED);
    CHECK_EQUAL(mlockFlags(MLOCK_ONFAULT, &lock), 0);
    CHECK_EQUAL((uint64_t)lock, (uint64_t)ON_FAULT);
    CHECK_EQUAL(mlockFlags(2, &lock), -EINVAL);
    CHECK_EQUAL(mlockFlags(MLOCK_ONFAULT | 0x100, &lock), -EINVAL);
    CHECK_EQUAL(mlockFlags(-1, &lock), -EINVAL);
}

TEST(mlockRefusesInLinuxsOrder) {
    struct AddressSpace *space = spaceWith(2, RW);
    // Past 2^64 once rounded is -EINVAL; a length rounding to nothing is done, even where nothing is mapped.
    CHECK_EQUAL(mlockChange(space, HERE, 0 - HERE + PAGE_SIZE, REGION_LOCKED), -EINVAL);
    CHECK_EQUAL(mlockChange(space, HERE, UINT64_MAX, REGION_LOCKED), 0);
    CHECK_EQUAL(mlockChange(space, 0, 0, REGION_LOCKED), 0);
    CHECK_EQUAL(mlockChange(space, HERE, 0, REGION_LOCKED), 0);
    // No region at the start: in the hole below the first, above the last.
    CHECK_EQUAL(mlockChange(space, HERE - PAGE_SIZE, 2 * PAGE_SIZE, REGION_LOCKED), -ENOMEM);
    CHECK_EQUAL(lock(space, 2, 1, REGION_LOCKED), -ENOMEM);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(lockedPages(space), 0u);
    finish(space);
}

// apply_vma_lock_flags: a hole, or the range going past the last region, is -ENOMEM, what came before staying locked.
TEST(mlockStopsAtAHoleKeepingWhatCameBefore) {
    struct AddressSpace *space = spaceWith(2, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), PAGE_SIZE, RW), 0);
    CHECK_EQUAL(lock(space, 0, 4, REGION_LOCKED), -ENOMEM);
    checkPages(space, 0, 2, LOCKED);
    checkPages(space, 3, 4, RW);
    CHECK_EQUAL(lockedPages(space), 2u);
    CHECK_EQUAL(lock(space, 3, 2, REGION_LOCKED), -ENOMEM);
    checkPages(space, 3, 4, LOCKED);
    CHECK_EQUAL(lockedPages(space), 3u);
    finish(space);
}

// Regions cut and joined as by mprotect; locked_vm the pages of locked regions, a region locked twice counted once.
TEST(mlockCutsAndJoinsRegionsCountingLockedPages) {
    struct AddressSpace *space = spaceWith(4, RW);
    CHECK_EQUAL(lock(space, 1, 2, REGION_LOCKED), 0);
    checkPages(space, 0, 1, RW);
    checkPages(space, 1, 3, LOCKED);
    checkPages(space, 3, 4, RW);
    CHECK_EQUAL(lockedPages(space), 2u);
    CHECK_EQUAL(lock(space, 1, 2, REGION_LOCKED), 0);
    CHECK_EQUAL(lockedPages(space), 2u);
    // Locked on fault from locked: other flags, the same count (mlock_fixup's nr_pages of 0).
    CHECK_EQUAL(lock(space, 1, 1, ON_FAULT), 0);
    checkPages(space, 1, 2, RW | ON_FAULT);
    checkPages(space, 2, 3, LOCKED);
    CHECK_EQUAL(lockedPages(space), 2u);
    CHECK_EQUAL(lock(space, 0, 4, REGION_LOCKED), 0);
    checkPages(space, 0, 4, LOCKED);
    CHECK_EQUAL(space->regionCount, 1u);
    CHECK_EQUAL(lockedPages(space), 4u);
    // munlock's lock of 0, and an unmap, each take theirs off.
    CHECK_EQUAL(lock(space, 1, 1, 0), 0);
    checkPages(space, 1, 2, RW);
    CHECK_EQUAL(lockedPages(space), 3u);
    REQUIRE_EQUAL(addressSpaceUnmap(space, page(3), PAGE_SIZE), 0);
    CHECK_EQUAL(lockedPages(space), 2u);
    finish(space);
}

// The start rounded down to its page, the length up from the byte it was: do_mlock's PAGE_ALIGN(len + offset).
TEST(mlockRoundsTheRangeOutToPages) {
    struct AddressSpace *space = spaceWith(4, RW);
    CHECK_EQUAL(mlockChange(space, page(1) + 5, 1, REGION_LOCKED), 0);
    checkPages(space, 1, 2, LOCKED);
    CHECK_EQUAL(mlockChange(space, page(3) - 1, 2, REGION_LOCKED), 0);
    checkPages(space, 1, 4, LOCKED);
    CHECK_EQUAL(lockedPages(space), 3u);
    finish(space);
}

// mlock_fixup leaves special mappings (VM_SPECIAL, the vDSO's VM_DONTEXPAND) and droppable memory unlocked and
// uncounted, without an error.
TEST(mlockSkipsSpecialAndDroppableRegions) {
    static constexpr enum RegionFlags SPECIAL = REGION_READ | REGION_DONT_EXPAND;
    struct AddressSpace *space = spaceWith(1, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(1), PAGE_SIZE, SPECIAL), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, DROPPABLE), 0);
    CHECK_EQUAL(lock(space, 0, 3, REGION_LOCKED), 0);
    checkPages(space, 0, 1, LOCKED);
    checkPages(space, 1, 2, SPECIAL);
    checkPages(space, 2, 3, DROPPABLE);
    CHECK_EQUAL(lockedPages(space), 1u);
    CHECK_EQUAL(lock(space, 0, 3, 0), 0);
    CHECK_EQUAL(lockedPages(space), 0u);
    finish(space);
}

TEST(mlockallTakesLinuxsFlags) {
    CHECK_EQUAL(mlockAllFlags(MCL_CURRENT), 0);
    CHECK_EQUAL(mlockAllFlags(MCL_FUTURE), 0);
    CHECK_EQUAL(mlockAllFlags(MCL_CURRENT | MCL_ONFAULT), 0);
    CHECK_EQUAL(mlockAllFlags(MCL_FUTURE | MCL_ONFAULT), 0);
    CHECK_EQUAL(mlockAllFlags(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT), 0);
    // Nothing asked, MCL_ONFAULT alone, or any other bit.
    CHECK_EQUAL(mlockAllFlags(0), -EINVAL);
    CHECK_EQUAL(mlockAllFlags(MCL_ONFAULT), -EINVAL);
    CHECK_EQUAL(mlockAllFlags(8), -EINVAL);
    CHECK_EQUAL(mlockAllFlags(MCL_CURRENT | 0x100), -EINVAL);
    CHECK_EQUAL(mlockAllFlags(-1), -EINVAL);
}

// apply_mlockall_flags with MCL_CURRENT: every region locked whole and counted, joining neighbours locked alike,
// special and droppable ones skipped as by mlock; MCL_ONFAULT locks on fault; munlockall's 0 unlocks them all.
TEST(mlockallCurrentLocksEveryRegion) {
    static constexpr enum RegionFlags SPECIAL = REGION_READ | REGION_DONT_EXPAND;
    struct AddressSpace *space = spaceWith(2, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), PAGE_SIZE, REGION_READ), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(5), PAGE_SIZE, SPECIAL), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(6), PAGE_SIZE, DROPPABLE), 0);
    REQUIRE_EQUAL(lock(space, 1, 1, REGION_LOCKED), 0);
    REQUIRE_EQUAL(space->regionCount, 5u);
    mlockAll(space, MCL_CURRENT);
    checkPages(space, 0, 2, LOCKED);
    checkPages(space, 3, 4, REGION_READ | REGION_LOCKED);
    checkPages(space, 5, 6, SPECIAL);
    checkPages(space, 6, 7, DROPPABLE);
    CHECK_EQUAL(space->regionCount, 4u);
    CHECK_EQUAL(lockedPages(space), 3u);
    CHECK_EQUAL((uint64_t)space->defaultFlags, 0u);
    mlockAll(space, MCL_CURRENT | MCL_ONFAULT);
    checkPages(space, 0, 2, RW | ON_FAULT);
    checkPages(space, 3, 4, REGION_READ | ON_FAULT);
    CHECK_EQUAL(lockedPages(space), 3u);
    mlockAll(space, 0);
    checkPages(space, 0, 2, RW);
    checkPages(space, 3, 4, REGION_READ);
    CHECK_EQUAL(lockedPages(space), 0u);
    finish(space);
}

// MCL_FUTURE sets mm->def_flags, for mmap and brk to give new regions; alone it leaves the regions as they are. The
// flags do not stack: each call clears the default unless it asks again, MCL_CURRENT alone included.
TEST(mlockallFutureSetsTheSpacesDefault) {
    struct AddressSpace *space = spaceWith(2, RW);
    mlockAll(space, MCL_FUTURE);
    CHECK_EQUAL((uint64_t)space->defaultFlags, (uint64_t)REGION_LOCKED);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(lockedPages(space), 0u);
    mlockAll(space, MCL_FUTURE | MCL_ONFAULT);
    CHECK_EQUAL((uint64_t)space->defaultFlags, (uint64_t)ON_FAULT);
    checkPages(space, 0, 2, RW);
    mlockAll(space, MCL_CURRENT | MCL_FUTURE);
    CHECK_EQUAL((uint64_t)space->defaultFlags, (uint64_t)REGION_LOCKED);
    checkPages(space, 0, 2, LOCKED);
    mlockAll(space, MCL_CURRENT);
    CHECK_EQUAL((uint64_t)space->defaultFlags, 0u);
    mlockAll(space, MCL_FUTURE);
    checkPages(space, 0, 2, LOCKED);
    CHECK_EQUAL(lockedPages(space), 2u);
    mlockAll(space, 0);
    CHECK_EQUAL((uint64_t)space->defaultFlags, 0u);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(lockedPages(space), 0u);
    finish(space);
}

// __mm_populate: each page written in a private writable region, read (the zero page) in another, the range rounded
// as the lock's; faults counted only where a page was missing.
TEST(mlockPopulateFaultsEveryPageIn) {
    struct AddressSpace *space = spaceWith(2, LOCKED);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), 2 * PAGE_SIZE, REGION_READ | REGION_LOCKED), 0);
    writePage(space, 0, 1);
    uint64_t faults = 5;
    // Two bytes across pages 0 and 1, in one region: both pages.
    CHECK_EQUAL(mlockPopulate(space, page(1) - 1, 2, &faults), 0);
    CHECK_EQUAL(faults, 6u);
    CHECK(isMapped(space, 1) && !isMapped(space, 2));
    CHECK_EQUAL(mlockPopulate(space, HERE, 4 * PAGE_SIZE, &faults), 0);
    CHECK_EQUAL(faults, 8u);
    CHECK(fakeSpaceTranslate(space, page(1)).physical != fakeSpaces.memory.zeroPage);
    CHECK((fakeSpaceTranslate(space, page(1)).flags & PAGE_WRITE) != 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(2)).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(3)).physical, fakeSpaces.memory.zeroPage);
    finish(space);
}

// populate_vma_page_range leaves a region locked on fault alone, for mlock and mmap's populate alike.
TEST(lockedOnFaultRegionsAreNotPopulated) {
    struct AddressSpace *space = spaceWith(2, RW | ON_FAULT);
    uint64_t faults = 0;
    CHECK_EQUAL(mlockPopulate(space, HERE, 2 * PAGE_SIZE, &faults), 0);
    CHECK_EQUAL(mmapPopulate(space, HERE, 2 * PAGE_SIZE), 0u);
    CHECK_EQUAL(faults, 0u);
    CHECK(!isMapped(space, 0) && !isMapped(space, 1));
    finish(space);
}

// mlock(2)'s answers from the populate (__mlock_posix_error_return): a region without access is gup's -EFAULT, told as
// -ENOMEM, and ends it; holes are skipped, as find_vma_intersection does.
TEST(mlockPopulateTellsARegionWithoutAccess) {
    struct AddressSpace *space = spaceWith(1, REGION_LOCKED);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, LOCKED), 0);
    uint64_t faults = 0;
    CHECK_EQUAL(mlockPopulate(space, HERE, 3 * PAGE_SIZE, &faults), -ENOMEM);
    CHECK(!isMapped(space, 2));
    CHECK_EQUAL(mlockPopulate(space, page(1), 2 * PAGE_SIZE, &faults), 0);
    CHECK(isMapped(space, 2));
    CHECK_EQUAL(faults, 1u);
    finish(space);
}

// Memory running out is gup's -ENOMEM, told as -EAGAIN.
TEST(mlockPopulateOutOfMemoryIsEagain) {
    struct AddressSpace *space = spaceWith(FAKE_PHYSICAL_PAGES, LOCKED);
    uint64_t faults = 0;
    CHECK_EQUAL(mlockPopulate(space, HERE, FAKE_PHYSICAL_PAGES * PAGE_SIZE, &faults), -EAGAIN);
    CHECK(faults > 32);
    finish(space);
}
