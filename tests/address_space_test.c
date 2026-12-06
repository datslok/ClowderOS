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
