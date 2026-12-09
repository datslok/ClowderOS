// Address spaces (mm/address_space.h): a root with the kernel half copied, zeroed user pages mapped, all of it given
// back at the last reference. Tables and pages come from one fake buffer, so a test counts every page handed out.
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/address_space.h"
#include "test.h"

#include <string.h>

// The user address Linux's static programs start at.
static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr uint64_t USER_RIGHTS = PAGE_WRITE | PAGE_NO_EXECUTE;

TEST(aNewSpaceSharesTheKernelHalfAndHasNoUserPages) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    CHECK(space->root != fakeSpaces.kernelRoot);
    CHECK_EQUAL(fakeSpaceTranslate(space, FAKE_SPACE_KERNEL_VIRTUAL).physical, 0x80000000ull);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&fakeSpaces.tables, space->root, USER_VIRTUAL, &translation), -EFAULT);
    // Only its root: the kernel's tables are shared, not copied.
    CHECK_EQUAL(fakeSpaces.physical.used, FAKE_SPACE_KERNEL_PAGES + 1);
}

// Each page its own, user code allowed, with the rights asked; three pages under one 2 MiB table: 3 tables, 3 pages.
TEST(zeroedPagesAreMappedForUserCode) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 3 * PAGE_SIZE, USER_RIGHTS), 0);
    CHECK_EQUAL(fakeSpaces.physical.used, FAKE_SPACE_KERNEL_PAGES + 1 + 3 + 3);
    uint64_t physicals[3] = {};
    for (size_t index = 0; index < 3; index++) {
        struct PageTranslation translation = fakeSpaceTranslate(space, USER_VIRTUAL + index * PAGE_SIZE);
        CHECK_EQUAL(translation.flags, USER_RIGHTS | PAGE_USER | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
        CHECK_EQUAL(translation.pageSize, PAGE_SIZE);
        physicals[index] = translation.physical;
    }
    CHECK(physicals[0] != physicals[1] && physicals[1] != physicals[2] && physicals[0] != physicals[2]);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&fakeSpaces.tables, fakeSpaces.kernelRoot, USER_VIRTUAL, &translation), -EFAULT);
}

// User pages only below USER_SPACE_END, page-aligned, with no right but writing and no-execute: refused before any
// page is taken.
TEST(mappingOutsideUserSpaceOrWithOtherBitsIsEinval) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    size_t used = fakeSpaces.physical.used;
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, 2 * PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, FAKE_SPACE_KERNEL_VIRTUAL, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, UINT64_MAX - PAGE_SIZE + 1, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL + 1, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE + 1, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 0, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, PAGE_GLOBAL), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, PAGE_USER | PAGE_CACHE_DISABLE), -EINVAL);
    CHECK_EQUAL(fakeSpaces.physical.used, used);
    // The last page below the end is user space's.
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, 0), 0);
}

// Across pages, from an address inside one, onto a page user code may only run: the kernel writes it all through its
// own view, the page's rights untouched.
TEST(bytesAreCopiedIntoAnyUserPage) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, 0), 0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL + PAGE_SIZE, 2 * PAGE_SIZE, USER_RIGHTS), 0);
    static unsigned char bytes[2 * PAGE_SIZE];
    for (size_t index = 0; index < sizeof bytes; index++) {
        bytes[index] = (unsigned char)(index * 7 + 1);
    }
    uint64_t at = USER_VIRTUAL + PAGE_SIZE - 100;
    REQUIRE_EQUAL(addressSpaceCopyIn(space, at, bytes, sizeof bytes), 0);
    for (size_t index = 0; index < sizeof bytes; index++) {
        if (*fakeSpaceByte(space, at + index) != bytes[index]) {
            CHECK_EQUAL(*fakeSpaceByte(space, at + index), bytes[index]);
            break;
        }
    }
    CHECK_EQUAL(*fakeSpaceByte(space, at - 1), 0u);
    CHECK_EQUAL(*fakeSpaceByte(space, at + sizeof bytes), 0u);
    CHECK_EQUAL(fakeSpaceTranslate(space, USER_VIRTUAL).flags, PAGE_USER | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
    CHECK_EQUAL(addressSpaceCopyIn(space, at, bytes, 0), 0);
}

// Only into user pages mapped: a page not mapped, the kernel's half (whose tables every space shares), past the user
// end, a range wrapping. Pages before a missing one keep what was copied.
TEST(copyingOutsideMappedUserPagesIsEfault) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, USER_RIGHTS), 0);
    const unsigned char bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_EQUAL(addressSpaceCopyIn(space, USER_VIRTUAL + PAGE_SIZE, bytes, 8), -EFAULT);
    CHECK_EQUAL(addressSpaceCopyIn(space, USER_VIRTUAL + PAGE_SIZE - 4, bytes, 8), -EFAULT);
    CHECK_EQUAL(*fakeSpaceByte(space, USER_VIRTUAL + PAGE_SIZE - 4), 1u);
    CHECK_EQUAL(addressSpaceCopyIn(space, FAKE_SPACE_KERNEL_VIRTUAL, bytes, 8), -EFAULT);
    // A page in the user half the kernel mapped for itself.
    REQUIRE_EQUAL(pageTableMap(&fakeSpaces.tables, space->root, USER_VIRTUAL + 0x10000, 0x90000000, PAGE_SIZE,
                               PAGE_WRITE, PAGE_SIZE),
                  0);
    CHECK_EQUAL(addressSpaceCopyIn(space, USER_VIRTUAL + 0x10000, bytes, 8), -EFAULT);
    // Past the end, refused before anything is copied, though the last user page is mapped.
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, USER_RIGHTS), 0);
    CHECK_EQUAL(addressSpaceCopyIn(space, USER_SPACE_END - 4, bytes, 8), -EFAULT);
    CHECK_EQUAL(*fakeSpaceByte(space, USER_SPACE_END - 4), 0u);
    CHECK_EQUAL(addressSpaceCopyIn(space, USER_VIRTUAL, bytes, UINT64_MAX), -EFAULT);
}

// Room for the space's root, its 3 tables and 2 pages: the third page fails, the two mapped stay, freed with the rest.
TEST(runningOutIsEnomemAndTheLastPutFreesWhatWasMapped) {
    fakeSpacesStart(FAKE_SPACE_KERNEL_PAGES + 1 + 3 + 2);
    struct AddressSpace *space = fakeSpaceCreate();
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 3 * PAGE_SIZE, USER_RIGHTS), -ENOMEM);
    CHECK_EQUAL(fakeSpaceTranslate(space, USER_VIRTUAL + PAGE_SIZE).pageSize, PAGE_SIZE);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, 1u + 3 + 2);
    CHECK_EQUAL(fakeSpaces.freed, 1u);
}

// Held twice, freed at the second put: its pages, its tables, its root and the struct, never the kernel's tables.
TEST(theLastPutFreesEverythingTheSpaceTook) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 2 * PAGE_SIZE, USER_RIGHTS), 0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, USER_RIGHTS), 0);
    size_t taken = fakeSpaces.physical.used - FAKE_SPACE_KERNEL_PAGES;
    addressSpaceGet(space);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, 0u);
    CHECK_EQUAL(fakeSpaces.freed, 0u);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, taken);
    CHECK_EQUAL(fakeSpaces.freed, 1u);
    CHECK_EQUAL(fakeSpaces.problem, (const char *)nullptr);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&fakeSpaces.tables, fakeSpaces.kernelRoot, FAKE_SPACE_KERNEL_VIRTUAL, &translation),
                0);
}

static constexpr enum RegionFlags READ_WRITE = REGION_READ | REGION_WRITE;

// Linux's mmput and mmdrop: the last user's put frees the pages, tables and regions, while a core's grab keeps the root
// and the struct; its drop frees those.
TEST(theLastUserFreesTheMemoryAndTheLastDropTheStruct) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 2 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 2 * PAGE_SIZE, USER_RIGHTS), 0);
    size_t taken = fakeSpaces.physical.used - FAKE_SPACE_KERNEL_PAGES;
    addressSpaceGrab(space);
    addressSpacePut(space);
    // All but the root.
    CHECK_EQUAL(fakeSpaces.physical.freedCount, taken - 1);
    CHECK_EQUAL(fakeSpaces.regionsFreed, 1u);
    CHECK_EQUAL(fakeSpaces.freed, 0u);
    addressSpaceDrop(space);
    CHECK_EQUAL(fakeSpaces.physical.freedCount, taken);
    CHECK_EQUAL(fakeSpaces.freed, 1u);
    CHECK_EQUAL(fakeSpaces.problem, (const char *)nullptr);
}

// Linux's freed_tables: every core that had the space loaded is sent off it once, before a table or page is freed,
// as one still pointing at them could read a reused page as a table while speculating. Not while a user is left.
TEST(theCoresLeaveBeforeTheLastUserFreesAnything) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, USER_RIGHTS), 0);
    addressSpaceGet(space);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.leaveCalls, 0u);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.leaveCalls, 1u);
    CHECK_EQUAL(fakeSpaces.left, space);
    CHECK_EQUAL(fakeSpaces.freedAtLeave, 0u);
    CHECK_EQUAL(fakeSpaces.regionsFreedAtLeave, 0u);
}

static void checkRegion(const struct Region *region, uint64_t start, uint64_t end, enum RegionFlags flags) {
    REQUIRE(region != nullptr);
    CHECK_EQUAL(region->start, start);
    CHECK_EQUAL(region->end, end);
    CHECK_EQUAL((uint64_t)region->flags, (uint64_t)flags);
}

// The records in the space's tree, walked in address order, each above the last.
static size_t regionsInOrder(const struct AddressSpace *space) {
    size_t count = 0;
    uint64_t lastEnd = 0;
    for (const struct RbNode *node = rbFirst(&space->regions); node != nullptr; node = rbNext(node)) {
        const struct Region *region = RB_ENTRY(node, const struct Region, node);
        CHECK(region->start >= lastEnd && region->end > region->start);
        lastEnd = region->end;
        count++;
    }
    return count;
}

// Linux's find_vma: the region holding the address, its first and last bytes included, else the lowest above it,
// none past the last. A region maps nothing and takes no table.
TEST(aRegionIsFoundAsLinuxsFindVma) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    size_t used = fakeSpaces.physical.used;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x500000, PAGE_SIZE, REGION_READ | REGION_GROWS_DOWN), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 2 * PAGE_SIZE, READ_WRITE), 0);
    checkRegion(addressSpaceFindRegion(space, 0), USER_VIRTUAL, USER_VIRTUAL + 2 * PAGE_SIZE, READ_WRITE);
    checkRegion(addressSpaceFindRegion(space, USER_VIRTUAL), USER_VIRTUAL, USER_VIRTUAL + 2 * PAGE_SIZE, READ_WRITE);
    checkRegion(addressSpaceFindRegion(space, USER_VIRTUAL + 2 * PAGE_SIZE - 1), USER_VIRTUAL,
                USER_VIRTUAL + 2 * PAGE_SIZE, READ_WRITE);
    checkRegion(addressSpaceFindRegion(space, USER_VIRTUAL + 2 * PAGE_SIZE), 0x500000, 0x501000,
                REGION_READ | REGION_GROWS_DOWN);
    checkRegion(addressSpaceFindRegion(space, 0x500fff), 0x500000, 0x501000, REGION_READ | REGION_GROWS_DOWN);
    CHECK(addressSpaceFindRegion(space, 0x501000) == nullptr);
    CHECK(addressSpaceFindRegion(space, UINT64_MAX) == nullptr);
    CHECK_EQUAL(fakeSpaces.physical.used, used);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&fakeSpaces.tables, space->root, USER_VIRTUAL, &translation), -EFAULT);
}

// 200 regions added out of order, a page apart: each found at its start, the page after it finds the next, and the
// tree walks them in order.
TEST(manyRegionsAreKeptInOrder) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    constexpr uint64_t count = 200;
    constexpr uint64_t base = 0x10000000;
    for (uint64_t index = 0; index < count; index++) {
        uint64_t scrambled = index * 7 % count;
        REQUIRE_EQUAL(addressSpaceAddRegion(space, base + scrambled * 2 * PAGE_SIZE, PAGE_SIZE, REGION_READ), 0);
    }
    for (uint64_t index = 0; index < count; index++) {
        uint64_t start = base + index * 2 * PAGE_SIZE;
        checkRegion(addressSpaceFindRegion(space, start), start, start + PAGE_SIZE, REGION_READ);
        const struct Region *next = addressSpaceFindRegion(space, start + PAGE_SIZE);
        if (index + 1 < count) {
            checkRegion(next, start + 2 * PAGE_SIZE, start + 3 * PAGE_SIZE, REGION_READ);
        } else {
            CHECK(next == nullptr);
        }
    }
    CHECK_EQUAL(regionsInOrder(space), (size_t)count);
}

// Any shared byte is -EEXIST, as Linux's MAP_FIXED_NOREPLACE: the same range, one inside, one over either edge, one
// covering it, one reaching a region above the one it starts after. Touching either edge is no overlap.
TEST(anOverlappingRegionIsEexist) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x400000, 3 * PAGE_SIZE, READ_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 0x408000, PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x400000, 3 * PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x401000, PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x3ff000, 2 * PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x402000, 2 * PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x3ff000, 5 * PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x404000, 5 * PAGE_SIZE, READ_WRITE), -EEXIST);
    CHECK_EQUAL(fakeSpaces.regionsMade - fakeSpaces.regionsFreed, 2u);
    CHECK_EQUAL(regionsInOrder(space), 2u);
    // Both touch regions with their flags, so they merge (Linux's vma_merge): the second fills the gap between two.
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x3ff000, PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(addressSpaceAddRegion(space, 0x403000, 5 * PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(regionsInOrder(space), 1u);
}

// Only page-aligned ranges of user space, with Linux's four flags or none (PROT_NONE): refused before a record is
// taken. The last page below USER_SPACE_END is user space's.
TEST(aRegionOutsideUserSpaceOrWithOtherFlagsIsEinval) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + 1, PAGE_SIZE, READ_WRITE), -EINVAL);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE + 1, READ_WRITE), -EINVAL);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, 0, READ_WRITE), -EINVAL);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_SPACE_END - PAGE_SIZE, 2 * PAGE_SIZE, READ_WRITE), -EINVAL);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_SPACE_END, PAGE_SIZE, READ_WRITE), -EINVAL);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, UINT64_MAX - PAGE_SIZE + 1, READ_WRITE), -EINVAL);
    // Linux's VM_MAYREAD: not a flag a region takes.
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, (enum RegionFlags)0x10), -EINVAL);
    CHECK_EQUAL(fakeSpaces.regionsMade, 0u);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, REGION_READ | REGION_EXEC), 0);
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, (enum RegionFlags)0), 0);
    CHECK_EQUAL(regionsInOrder(space), 2u);
}

TEST(aRegionWithoutARecordIsEnomem) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    fakeSpaces.regionsMost = 0;
    CHECK_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL, PAGE_SIZE, READ_WRITE), -ENOMEM);
    CHECK(addressSpaceFindRegion(space, 0) == nullptr);
}

// The last put gives back every region's record once, the earlier ones none; freed records are poisoned (the fake),
// so a walk reading one would miss the rest or free one twice.
TEST(theLastPutFreesTheRegions) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    for (uint64_t index = 0; index < 40; index++) {
        REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + index * 0x10000, PAGE_SIZE, READ_WRITE), 0);
    }
    addressSpaceGet(space);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.regionsFreed, 0u);
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.regionsFreed, 40u);
}

TEST(creatingWithoutMemoryIsEnomemAndLeavesNothing) {
    fakeSpacesStart(FAKE_SPACE_KERNEL_PAGES);
    struct AddressSpace *space = nullptr;
    CHECK_EQUAL(addressSpaceCreate(&fakeSpaces.memory, &space), -ENOMEM);
    CHECK_EQUAL(fakeSpaces.freed, fakeSpaces.made);
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    fakeSpaces.failing = true;
    CHECK_EQUAL(addressSpaceCreate(&fakeSpaces.memory, &space), -ENOMEM);
    CHECK_EQUAL(fakeSpaces.physical.used, FAKE_SPACE_KERNEL_PAGES);
}

// A put past the last, Linux's refcount warning: reported, nothing freed twice.
TEST(aPutPastTheLastIsReported) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    addressSpacePut(space);
    size_t freed = fakeSpaces.physical.freedCount;
    addressSpacePut(space);
    CHECK_EQUAL(fakeSpaces.problem, "underflow; use-after-free");
    CHECK_EQUAL(fakeSpaces.physical.freedCount, freed);
    CHECK_EQUAL(fakeSpaces.freed, 1u);
}
