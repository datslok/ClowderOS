// mprotect(2) (mm/mprotect.h) and the regions and pages under it (addressSpaceProtect), by Linux v6.12's
// do_mprotect_pkey, mprotect_fixup, vma_modify_flags and change_protection, and the man page mprotect(2).
#include "mm/mprotect.h"

#include "lib/errno.h"
#include "mm/mmap.h"
#include "region_pages_helpers.h"

// Charged once, as after RW was written to and made read-only.
static constexpr enum RegionFlags CHARGED_READ = REGION_READ | REGION_ACCOUNT;
static constexpr uint64_t READ_WRITE = PROT_READ | PROT_WRITE;
static constexpr uint64_t LEAF = PAGE_PRESENT | PAGE_USER | PAGE_ACCESSED | PAGE_DIRTY;

static int protect(struct AddressSpace *space, uint64_t first, uint64_t count, uint64_t prot) {
    return mprotectIgnoringFaults(space, page(first), count * PAGE_SIZE, prot);
}

TEST(mprotectRefusesInLinuxsOrder) {
    struct AddressSpace *space = spaceWith(2, RW);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, 0, PROT_GROWSDOWN | PROT_GROWSUP), -EINVAL);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE + 1, 0, PROT_READ), -EINVAL);
    // A length of 0 is fine before prot is looked at, even where nothing is mapped.
    CHECK_EQUAL(mprotectIgnoringFaults(space, 0, 0, 0x10), 0);
    // Wrapping comes before prot too: past 2^64, and a length that page-aligns to 0.
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, UINT64_MAX - HERE + 1, 0x10), -ENOMEM);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, UINT64_MAX, 0x10), -ENOMEM);
    CHECK_EQUAL(mprotectIgnoringFaults(space, 0, PAGE_SIZE, 0x10), -EINVAL);
    CHECK_EQUAL(mprotectIgnoringFaults(space, 0, PAGE_SIZE, PROT_READ), -ENOMEM);
    // Above the last region, and starting in the hole below the first.
    CHECK_EQUAL(protect(space, 2, 1, PROT_READ), -ENOMEM);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE - PAGE_SIZE, 2 * PAGE_SIZE, PROT_READ), -ENOMEM);
    CHECK_EQUAL(protect(space, 0, 1, PROT_READ | PROT_GROWSUP), -EINVAL);
    CHECK_EQUAL(protect(space, 0, 1, PROT_READ | PROT_GROWSDOWN), -EINVAL);
    checkPages(space, 0, 2, RW);
    // PROT_SEM is allowed and changes nothing; a length is rounded up to a page.
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, PAGE_SIZE + 1, READ_WRITE | PROT_SEM), 0);
    checkPages(space, 0, 2, RW);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, PAGE_SIZE + 1, PROT_READ), 0);
    checkPages(space, 0, 2, REGION_READ);
    finish(space);
}

// The man page: -ENOMEM for pages not mapped; Linux leaves what came before the hole changed.
TEST(mprotectStopsAtAHoleKeepingWhatCameBefore) {
    struct AddressSpace *space = spaceWith(2, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(3), PAGE_SIZE, RW), 0);
    CHECK_EQUAL(protect(space, 1, 3, PROT_READ), -ENOMEM);
    checkPages(space, 0, 1, RW);
    checkPages(space, 1, 2, REGION_READ);
    checkPages(space, 3, 4, RW);
    // Running past the last region is a hole too.
    CHECK_EQUAL(protect(space, 3, 2, PROT_READ), -ENOMEM);
    checkPages(space, 3, 4, REGION_READ);
    finish(space);
}

TEST(mprotectWithGrowsDownReachesAStacksStart) {
    struct AddressSpace *space = spaceWith(4, RW | REGION_GROWS_DOWN);
    CHECK_EQUAL(protect(space, 2, 1, READ_WRITE | PROT_EXEC | PROT_GROWSDOWN), 0);
    checkPages(space, 0, 3, RW | REGION_EXEC | REGION_GROWS_DOWN);
    checkPages(space, 3, 4, RW | REGION_GROWS_DOWN);
    // Starting in the hole below the stack, the range reaching it.
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE - PAGE_SIZE, 2 * PAGE_SIZE, READ_WRITE | PROT_GROWSDOWN), 0);
    checkPages(space, 0, 1, RW | REGION_GROWS_DOWN);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE - PAGE_SIZE, PAGE_SIZE, READ_WRITE | PROT_GROWSDOWN), -ENOMEM);
    finish(space);
}

// Cut out of the middle, then the start and the end joined to it, then all one again.
TEST(mprotectCutsRegionsAndJoinsLikeNeighbours) {
    struct AddressSpace *space = spaceWith(6, RW);
    writePage(space, 0, 1);
    CHECK_EQUAL(protect(space, 2, 2, PROT_READ), 0);
    CHECK_EQUAL(space->regionCount, 3);
    checkPages(space, 0, 2, RW);
    checkPages(space, 2, 4, CHARGED_READ);
    checkPages(space, 4, 6, RW);
    fakeSpaceCheckRegions(space);
    // The edge below moves down, the edge above up: no record more.
    size_t made = fakeSpaces.regionsMade;
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 4, 1, PROT_READ), 0);
    checkPages(space, 0, 1, RW);
    checkPages(space, 1, 5, CHARGED_READ);
    checkPages(space, 5, 6, RW);
    fakeSpaceCheckRegions(space);
    CHECK_EQUAL(fakeSpaces.regionsMade, made);
    // The whole middle back: joined on both sides.
    CHECK_EQUAL(protect(space, 1, 4, READ_WRITE), 0);
    CHECK_EQUAL(space->regionCount, 1);
    checkPages(space, 0, 6, RW);
    // One end cut off each way.
    CHECK_EQUAL(protect(space, 0, 1, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 5, 1, PROT_READ), 0);
    CHECK_EQUAL(space->regionCount, 3);
    checkPages(space, 0, 1, CHARGED_READ);
    checkPages(space, 1, 5, RW);
    checkPages(space, 5, 6, CHARGED_READ);
    // One call over all three.
    CHECK_EQUAL(protect(space, 0, 6, PROT_READ), 0);
    CHECK_EQUAL(space->regionCount, 1);
    checkPages(space, 0, 6, CHARGED_READ);
    finish(space);
}

// Like flags alone do not join: a neighbour must touch.
TEST(mprotectJoinsNoNeighbourAcrossAGap) {
    struct AddressSpace *space = spaceWith(1, REGION_READ);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(4), PAGE_SIZE, REGION_READ), 0);
    CHECK_EQUAL(protect(space, 2, 1, PROT_READ), 0);
    CHECK_EQUAL(space->regionCount, 3);
    checkPages(space, 2, 3, REGION_READ);
    finish(space);
}

// __split_vma refuses at max_map_count; a cut of the middle needs two.
TEST(mprotectPastTheRegionLimitChangesNothing) {
    struct AddressSpace *space = spaceWith(3, RW);
    fakeSpaces.memory.maxMapCount = 2;
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ), -ENOMEM);
    checkPages(space, 0, 3, RW);
    CHECK_EQUAL(protect(space, 0, 1, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 2, 1, PROT_READ), -ENOMEM);
    checkPages(space, 1, 3, RW);
    // Whole regions and moved edges need no room.
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 2, 1, PROT_READ), 0);
    checkPages(space, 0, 3, REGION_READ);
    finish(space);
}

TEST(mprotectWithoutARecordChangesNothing) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 1, 7);
    // One record of the two a cut needs, then none.
    fakeSpaces.regionsMost = fakeSpaces.regionsMade + 1;
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ), -ENOMEM);
    CHECK_EQUAL(protect(space, 0, 1, PROT_READ), -ENOMEM);
    checkPages(space, 0, 3, RW);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(1)).flags, LEAF | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(fakeSpaces.flushCount, (size_t)0);
    finish(space);
}

// Each page's entry follows the region, and comes back writable at once, with no fault (can_change_pte_writable).
TEST(mprotectChangesThePagesAlreadyThere) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 0, 1);
    writePage(space, 1, 2);
    uint64_t generation = space->tlbGeneration;
    CHECK_EQUAL(protect(space, 1, 2, PROT_READ), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(0)).flags, LEAF | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(1)).flags, LEAF | PAGE_NO_EXECUTE);
    CHECK(!isMapped(space, 2));
    // Only the page changed is flushed, here and by the generation.
    REQUIRE_EQUAL(fakeSpaces.flushCount, (size_t)1);
    CHECK_EQUAL(fakeSpaces.flushed[0], page(1));
    CHECK_EQUAL(space->tlbGeneration, generation + 1);
    CHECK_EQUAL(addressSpaceFault(space, page(1), WRITE_FAULT | PAGE_FAULT_PROTECTION), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ | PROT_EXEC), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(1)).flags, LEAF);
    CHECK_EQUAL(fakeSpaces.flushCount, (size_t)2);
    CHECK_EQUAL(protect(space, 1, 1, READ_WRITE), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(1)).flags, LEAF | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(*fakeSpaceByte(space, page(1)), 2);
    finish(space);
}

// The zero page is every space's: never writable, replaced by the write's fault.
TEST(mprotectNeverMakesTheZeroPageWritable) {
    struct AddressSpace *space = spaceWith(1, REGION_READ);
    REQUIRE_EQUAL(addressSpaceFault(space, HERE, READ_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(protect(space, 0, 1, READ_WRITE), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).flags, LEAF | PAGE_NO_EXECUTE);
    // Out of reach and back, still the zero page, still read-only.
    CHECK_EQUAL(protect(space, 0, 1, PROT_NONE), 0);
    CHECK_EQUAL(protect(space, 0, 1, READ_WRITE), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).flags, LEAF | PAGE_NO_EXECUTE);
    CHECK_EQUAL(addressSpaceFault(space, HERE, WRITE_FAULT | PAGE_FAULT_PROTECTION), FAULT_HANDLED);
    CHECK(fakeSpaceTranslate(space, HERE).physical != fakeSpaces.memory.zeroPage);
    finish(space);
}

TEST(aPageOutOfReachKeepsItsBytes) {
    struct AddressSpace *space = spaceWith(2, RW);
    writePage(space, 0, 42);
    uint64_t physical = fakeSpaceTranslate(space, HERE).physical;
    CHECK_EQUAL(protect(space, 0, 2, PROT_NONE), 0);
    checkPages(space, 0, 2, REGION_ACCOUNT);
    CHECK(!isMapped(space, 0));
    CHECK_EQUAL(fakeSpaces.flushCount, (size_t)1);
    CHECK_EQUAL(addressSpaceFault(space, HERE, READ_FAULT), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, HERE, WRITE_FAULT), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(protect(space, 0, 2, READ_WRITE), 0);
    // An entry that was not present is in no TLB: no flush.
    CHECK_EQUAL(fakeSpaces.flushCount, (size_t)1);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).physical, physical);
    CHECK_EQUAL(fakeSpaceTranslate(space, HERE).flags, LEAF | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(*fakeSpaceByte(space, HERE), 42);
    finish(space);
}

// Unmapped, or left to the space's end: freed once, as finish checks.
TEST(pagesOutOfReachAreFreed) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 0, 1);
    writePage(space, 1, 2);
    CHECK_EQUAL(protect(space, 0, 3, PROT_NONE), 0);
    size_t freed = fakeSpaces.physical.freedCount;
    CHECK_EQUAL(addressSpaceUnmap(space, page(0), PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, freed + 1);
    CHECK_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_MAP_ERROR);
    finish(space);
}

// 1 MiB of RAM: a region made writable is charged then, as a whole.
TEST(mprotectChargesARegionMadeWritable) {
    struct AddressSpace *space = spaceWith(300, 0);
    fakeSpaces.ramPages = 256;
    CHECK_EQUAL(protect(space, 0, 300, READ_WRITE), -ENOMEM);
    checkPages(space, 0, 300, 0);
    CHECK_EQUAL(protect(space, 0, 257, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 0, 256, READ_WRITE), 0);
    checkPages(space, 0, 256, RW);
    finish(space);
}

// Charged before and written to, it is not charged again; never written, the charge was dropped.
TEST(mprotectKeepsTheChargeOfARegionWrittenTo) {
    struct AddressSpace *space = spaceWith(300, RW);
    fakeSpaces.ramPages = 256;
    CHECK_EQUAL(protect(space, 0, 300, PROT_READ), 0);
    checkPages(space, 0, 300, REGION_READ);
    CHECK_EQUAL(protect(space, 0, 300, READ_WRITE), -ENOMEM);
    finish(space);
    space = spaceWith(300, RW);
    fakeSpaces.ramPages = 256;
    // A read maps the zero page, which is no page of its own.
    REQUIRE_EQUAL(addressSpaceFault(space, HERE, READ_FAULT), FAULT_HANDLED);
    CHECK(!addressSpaceFindRegion(space, HERE)->written);
    REQUIRE_EQUAL(addressSpaceFault(space, HERE, WRITE_FAULT | PAGE_FAULT_PROTECTION), FAULT_HANDLED);
    CHECK_EQUAL(protect(space, 0, 300, PROT_READ), 0);
    checkPages(space, 0, 300, CHARGED_READ);
    CHECK_EQUAL(protect(space, 0, 300, READ_WRITE), 0);
    finish(space);
}

TEST(mprotectNeverChargesMapNoReserve) {
    struct AddressSpace *space = spaceWith(300, REGION_NO_RESERVE);
    fakeSpaces.ramPages = 256;
    CHECK_EQUAL(protect(space, 0, 300, READ_WRITE), 0);
    checkPages(space, 0, 300, REGION_READ | REGION_WRITE | REGION_NO_RESERVE);
    finish(space);
}

// Every way regions are cut or joined carries the mark: a piece of a written region is written, a joined one too.
TEST(theWrittenMarkFollowsCutsAndJoins) {
    struct AddressSpace *space = spaceWith(7, RW);
    writePage(space, 3, 1);
    CHECK_EQUAL(protect(space, 2, 2, PROT_READ), 0);
    CHECK(addressSpaceFindRegion(space, page(0))->written);
    CHECK(addressSpaceFindRegion(space, page(2))->written);
    CHECK(addressSpaceFindRegion(space, page(4))->written);
    // munmap's cut in two: page 5 out, 6 left.
    CHECK_EQUAL(addressSpaceUnmap(space, page(5), PAGE_SIZE), 0);
    CHECK(addressSpaceFindRegion(space, page(6))->written);
    // A fresh region filling the hole joins both.
    CHECK_EQUAL(addressSpaceAddRegion(space, page(5), PAGE_SIZE, RW), 0);
    CHECK(addressSpaceFindRegion(space, page(5))->written);
    finish(space);

    // A fresh region between two, joined with a written one above; then edges moved into fresh neighbours.
    space = spaceWith(1, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, RW), 0);
    writePage(space, 2, 1);
    CHECK_EQUAL(addressSpaceAddRegion(space, page(1), PAGE_SIZE, RW), 0);
    CHECK(addressSpaceFindRegion(space, page(0))->written);
    finish(space);
    space = spaceWith(1, CHARGED_READ);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(1), 3 * PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(4), PAGE_SIZE, CHARGED_READ), 0);
    writePage(space, 2, 1);
    CHECK_EQUAL(protect(space, 1, 1, PROT_READ), 0);
    CHECK_EQUAL(protect(space, 3, 1, PROT_READ), 0);
    checkPages(space, 0, 2, CHARGED_READ);
    checkPages(space, 3, 5, CHARGED_READ);
    CHECK(addressSpaceFindRegion(space, page(0))->written);
    CHECK(addressSpaceFindRegion(space, page(4))->written);
    finish(space);
}

// More pages than Linux's ceiling of 33 flushed one by one: the whole TLB once.
TEST(aLongMprotectFlushesOnce) {
    struct AddressSpace *space = spaceWith(40, RW);
    for (uint64_t index = 0; index < 40; index++) {
        writePage(space, index, 1);
    }
    CHECK_EQUAL(protect(space, 0, 40, PROT_READ), 0);
    CHECK_EQUAL(fakeSpaces.flushCount, (size_t)0);
    CHECK_EQUAL(fakeSpaces.flushAllCount, (size_t)1);
    finish(space);
}

TEST(protectingOutsideOneRegionIsEinval) {
    struct AddressSpace *space = spaceWith(1, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(1), PAGE_SIZE, REGION_READ), 0);
    CHECK_EQUAL(addressSpaceProtect(space, HERE, 2 * PAGE_SIZE, REGION_READ), -EINVAL);
    CHECK_EQUAL(addressSpaceProtect(space, HERE - PAGE_SIZE, PAGE_SIZE, REGION_READ), -EINVAL);
    CHECK_EQUAL(addressSpaceProtect(space, page(2), PAGE_SIZE, REGION_READ), -EINVAL);
    CHECK_EQUAL(addressSpaceProtect(space, HERE + 1, PAGE_SIZE, REGION_READ), -EINVAL);
    CHECK_EQUAL(addressSpaceProtect(space, HERE, PAGE_SIZE, (enum RegionFlags)0x10), -EINVAL);
    checkPages(space, 0, 1, RW);
    finish(space);
}

// Linux charges shared memory to its file: opened for writing it passes no guess again.
TEST(mprotectChargesNoSharedMemory) {
    struct AddressSpace *space = spaceWith(4, REGION_READ | REGION_SHARED);
    fakeSpaces.ramPages = 3;
    CHECK_EQUAL(protect(space, 0, 4, READ_WRITE), 0);
    checkPages(space, 0, 4, REGION_READ | REGION_WRITE | REGION_SHARED);
    finish(space);
}

// mprotect_fixup: a locked private region made writable is populated for writing (its zero pages replaced), as a
// write fault would later; not a region locked on fault, nor shared or already writable memory.
TEST(mprotectPopulatesALockedRegionMadeWritable) {
    static constexpr enum RegionFlags LOCKED_READ = REGION_READ | REGION_LOCKED;
    struct AddressSpace *space = spaceWith(3, LOCKED_READ);
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    uint64_t faults = 4;
    CHECK_EQUAL(mprotectChange(space, HERE, 2 * PAGE_SIZE, READ_WRITE, &faults), 0);
    CHECK_EQUAL(faults, 6u);
    CHECK(fakeSpaceTranslate(space, page(0)).physical != fakeSpaces.memory.zeroPage);
    CHECK((fakeSpaceTranslate(space, page(1)).flags & PAGE_WRITE) != 0);
    CHECK(!isMapped(space, 2));
    // Pages writable already are left; the third is populated.
    CHECK_EQUAL(mprotectChange(space, HERE, 3 * PAGE_SIZE, READ_WRITE, &faults), 0);
    CHECK_EQUAL(faults, 7u);
    finish(space);
    static const enum RegionFlags LEFT[] = {LOCKED_READ | REGION_LOCK_ON_FAULT, LOCKED_READ | REGION_SHARED};
    for (size_t index = 0; index < 2; index++) {
        space = spaceWith(1, LEFT[index]);
        CHECK_EQUAL(mprotectChange(space, HERE, PAGE_SIZE, READ_WRITE, &faults), 0);
        CHECK(!isMapped(space, 0));
        finish(space);
    }
    CHECK_EQUAL(faults, 7u);
}
