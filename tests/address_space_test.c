// Address spaces (mm/address_space.h): a root with the kernel half copied, zeroed user pages mapped, all of it given
// back at the last reference. Tables and pages come from one fake buffer, so a test counts every page handed out.
#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/address_space.h"
#include "page_table_helpers.h"
#include "test.h"

#include <string.h>

// A kernel address and the user one Linux's static programs start at.
static constexpr uint64_t KERNEL_VIRTUAL = 0xffff800040000000;
static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr uint64_t USER_RIGHTS = PAGE_WRITE | PAGE_NO_EXECUTE;

static struct FakePhysical fake;
static struct PageTableMemory tables;
static uint64_t kernelRoot;
// The structs handed out and freed, and the last misuse reported.
static struct AddressSpace spaces[2];
static size_t spacesMade;
static size_t spacesFreed;
static bool failSpace;
static const char *problem;
static struct AddressSpaceMemory memory;

static struct AddressSpace *allocateSpace(void *context) {
    (void)context;
    if (failSpace || spacesMade == sizeof(spaces) / sizeof(spaces[0])) {
        return nullptr;
    }
    memset(&spaces[spacesMade], 0, sizeof(spaces[0]));
    return &spaces[spacesMade++];
}

static void freeSpace(void *context, struct AddressSpace *space) {
    (void)context;
    (void)space;
    spacesFreed++;
}

static void referenceBroken(void *context, struct AddressSpace *space, const char *what) {
    (void)context;
    (void)space;
    problem = what;
}

// A kernel root with one page mapped, then room for most more pages.
static void start(size_t most) {
    fakePhysicalInit(&fake, most);
    tables = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&tables, &kernelRoot), 0);
    REQUIRE_EQUAL(pageTableMap(&tables, kernelRoot, KERNEL_VIRTUAL, 0x80000000, PAGE_SIZE, PAGE_WRITE, PAGE_SIZE), 0);
    spacesMade = 0;
    spacesFreed = 0;
    failSpace = false;
    problem = nullptr;
    memory = (struct AddressSpaceMemory){
        .tables = &tables,
        .pages = &tables,
        .kernelRoot = kernelRoot,
        .allocate = allocateSpace,
        .free = freeSpace,
        .referenceBroken = referenceBroken,
        .context = nullptr,
    };
}

// The kernel root and its three tables below.
static constexpr size_t KERNEL_PAGES = 4;

static struct AddressSpace *create(void) {
    struct AddressSpace *space = nullptr;
    REQUIRE_EQUAL(addressSpaceCreate(&memory, &space), 0);
    REQUIRE(space != nullptr);
    return space;
}

static struct PageTranslation translate(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&tables, space->root, virtual, &translation), 0);
    return translation;
}

TEST(aNewSpaceSharesTheKernelHalfAndHasNoUserPages) {
    start(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = create();
    CHECK(space->root != kernelRoot);
    CHECK_EQUAL(translate(space, KERNEL_VIRTUAL).physical, 0x80000000ull);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&tables, space->root, USER_VIRTUAL, &translation), -EFAULT);
    // Only its root: the kernel's tables are shared, not copied.
    CHECK_EQUAL(fake.used, KERNEL_PAGES + 1);
}

// Each page its own, user code allowed, with the rights asked; three pages under one 2 MiB table: 3 tables, 3 pages.
TEST(zeroedPagesAreMappedForUserCode) {
    start(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = create();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 3 * PAGE_SIZE, USER_RIGHTS), 0);
    CHECK_EQUAL(fake.used, KERNEL_PAGES + 1 + 3 + 3);
    uint64_t physicals[3] = {};
    for (size_t index = 0; index < 3; index++) {
        struct PageTranslation translation = translate(space, USER_VIRTUAL + index * PAGE_SIZE);
        CHECK_EQUAL(translation.flags, USER_RIGHTS | PAGE_USER | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
        CHECK_EQUAL(translation.pageSize, PAGE_SIZE);
        physicals[index] = translation.physical;
    }
    CHECK(physicals[0] != physicals[1] && physicals[1] != physicals[2] && physicals[0] != physicals[2]);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&tables, kernelRoot, USER_VIRTUAL, &translation), -EFAULT);
}

// User pages only below USER_SPACE_END, page-aligned, with no right but writing and no-execute: refused before any
// page is taken.
TEST(mappingOutsideUserSpaceOrWithOtherBitsIsEinval) {
    start(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = create();
    size_t used = fake.used;
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, 2 * PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, KERNEL_VIRTUAL, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, UINT64_MAX - PAGE_SIZE + 1, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL + 1, PAGE_SIZE, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE + 1, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 0, USER_RIGHTS), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, PAGE_GLOBAL), -EINVAL);
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, PAGE_SIZE, PAGE_USER | PAGE_CACHE_DISABLE), -EINVAL);
    CHECK_EQUAL(fake.used, used);
    // The last page below the end is user space's.
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, 0), 0);
}

// Room for the space's root, its 3 tables and 2 pages: the third page fails, the two mapped stay, freed with the rest.
TEST(runningOutIsEnomemAndTheLastPutFreesWhatWasMapped) {
    start(KERNEL_PAGES + 1 + 3 + 2);
    struct AddressSpace *space = create();
    CHECK_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 3 * PAGE_SIZE, USER_RIGHTS), -ENOMEM);
    CHECK_EQUAL(translate(space, USER_VIRTUAL + PAGE_SIZE).pageSize, PAGE_SIZE);
    addressSpacePut(space);
    CHECK_EQUAL(fake.freedCount, 1u + 3 + 2);
    CHECK_EQUAL(spacesFreed, 1u);
}

// Held twice, freed at the second put: its pages, its tables, its root and the struct, never the kernel's tables.
TEST(theLastPutFreesEverythingTheSpaceTook) {
    start(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = create();
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_VIRTUAL, 2 * PAGE_SIZE, USER_RIGHTS), 0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_SPACE_END - PAGE_SIZE, PAGE_SIZE, USER_RIGHTS), 0);
    size_t taken = fake.used - KERNEL_PAGES;
    addressSpaceGet(space);
    addressSpacePut(space);
    CHECK_EQUAL(fake.freedCount, 0u);
    CHECK_EQUAL(spacesFreed, 0u);
    addressSpacePut(space);
    CHECK_EQUAL(fake.freedCount, taken);
    CHECK_EQUAL(spacesFreed, 1u);
    CHECK_EQUAL(problem, (const char *)nullptr);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&tables, kernelRoot, KERNEL_VIRTUAL, &translation), 0);
}

TEST(creatingWithoutMemoryIsEnomemAndLeavesNothing) {
    start(KERNEL_PAGES);
    struct AddressSpace *space = nullptr;
    CHECK_EQUAL(addressSpaceCreate(&memory, &space), -ENOMEM);
    CHECK_EQUAL(spacesFreed, spacesMade);
    start(FAKE_PHYSICAL_PAGES);
    failSpace = true;
    CHECK_EQUAL(addressSpaceCreate(&memory, &space), -ENOMEM);
    CHECK_EQUAL(fake.used, KERNEL_PAGES);
}

// A put past the last, Linux's refcount warning: reported, nothing freed twice.
TEST(aPutPastTheLastIsReported) {
    start(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = create();
    addressSpacePut(space);
    size_t freed = fake.freedCount;
    addressSpacePut(space);
    CHECK_EQUAL(problem, "underflow; use-after-free");
    CHECK_EQUAL(fake.freedCount, freed);
    CHECK_EQUAL(spacesFreed, 1u);
}
