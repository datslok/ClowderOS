#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/page_table.h"
#include "page_table_helpers.h"
#include "test.h"

// A top-half address 1 GiB-aligned, and a physical one, for mappings at each page size.
static constexpr uint64_t VIRTUAL = 0xffff800040000000;
static constexpr uint64_t PHYSICAL = 0x80000000;
static constexpr uint64_t KERNEL_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;

// Static: 512 KiB.
static struct FakePhysical fake;
static struct PageTableMemory memory;
static uint64_t root;

static void start(size_t mostPages) {
    fakePhysicalInit(&fake, mostPages);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
}

static struct PageTranslation translate(uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, virtual, &translation), 0);
    return translation;
}

TEST(aPageIsMappedAndReadBack) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE_1G), 0);
    struct PageTranslation translation = translate(VIRTUAL + 0x123);
    CHECK_EQUAL(translation.physical, PHYSICAL + 0x123);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE);
    CHECK_EQUAL(translation.flags, KERNEL_FLAGS | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
    // The top table, one per level below: four pages.
    CHECK_EQUAL(fake.used, 4u);
}

TEST(anUnmappedAddressIsEfault) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, VIRTUAL + PAGE_SIZE, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, VIRTUAL + PAGE_SIZE_1G, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, 0x0000800000000000, &translation), -EFAULT);
}

TEST(alignedRangesTakeHugePages) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 2 * PAGE_SIZE_1G, KERNEL_FLAGS, PAGE_SIZE_1G), 0);
    struct PageTranslation translation = translate(VIRTUAL + PAGE_SIZE_1G + 5);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE_1G);
    CHECK_EQUAL(translation.physical, PHYSICAL + PAGE_SIZE_1G + 5);
    CHECK_EQUAL(translation.flags & PAGE_HUGE, PAGE_HUGE);
    // The top table and one table of 1 GiB entries.
    CHECK_EQUAL(fake.used, 2u);
}

TEST(theLargestPageAllowedIsKept) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_1G, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(translate(VIRTUAL).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE_1G - 1).pageSize, PAGE_SIZE_2M);
}

// [2 MiB - 4 KiB, 4 MiB + 4 KiB) past the base: a small page at each edge, one 2 MiB page between.
TEST(theEdgesOfAnUnalignedRangeTakeSmallPages) {
    start(FAKE_PHYSICAL_PAGES);
    uint64_t offset = PAGE_SIZE_2M - PAGE_SIZE;
    uint64_t size = PAGE_SIZE_2M + 2 * PAGE_SIZE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL + offset, PHYSICAL + offset, size, KERNEL_FLAGS, PAGE_SIZE_1G),
                  0);
    CHECK_EQUAL(translate(VIRTUAL + offset).pageSize, PAGE_SIZE);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE_2M).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(translate(VIRTUAL + 2 * PAGE_SIZE_2M).pageSize, PAGE_SIZE);
    CHECK_EQUAL(translate(VIRTUAL + 2 * PAGE_SIZE_2M).physical, PHYSICAL + 2 * PAGE_SIZE_2M);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, VIRTUAL + offset - PAGE_SIZE, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, VIRTUAL + offset + size, &translation), -EFAULT);
}

// Huge pages need both addresses aligned: a physical address off by a page keeps every page small.
TEST(aMisalignedPhysicalAddressKeepsPagesSmall) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(
        pageTableMap(&memory, root, VIRTUAL, PHYSICAL + PAGE_SIZE, 2 * PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_1G), 0);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE_2M).pageSize, PAGE_SIZE);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE_2M).physical, PHYSICAL + PAGE_SIZE + PAGE_SIZE_2M);
}

// Neighbouring pages share their tables: a second page beside the first costs no new table.
TEST(neighboursShareTables) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(
        pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, PHYSICAL + PAGE_SIZE, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(fake.used, 4u);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE).physical, PHYSICAL + PAGE_SIZE);
}

// The tables above a leaf are present and writable, user-reachable bits off, never no-execute: the leaf decides.
TEST(tablesLeaveTheLeafToDecide) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    uint64_t entry = fakeEntry(&fake, root, (VIRTUAL >> 39) & 511);
    CHECK_EQUAL(entry & ~PAGE_ADDRESS_MASK, PAGE_PRESENT | PAGE_WRITE);
    CHECK_EQUAL(entry & PAGE_ADDRESS_MASK, FAKE_PHYSICAL_BASE + PAGE_SIZE);
}

TEST(mappingOverAMappedPageIsEexist) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, 0, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -EEXIST);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, 0, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), -EEXIST);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE_2M, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE_2M, 0, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M),
                -EEXIST);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE).physical, PHYSICAL + PAGE_SIZE);
}

TEST(badArgumentsAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL + 1, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL + 1, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE + 1, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 0, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, 3 * PAGE_SIZE), -EINVAL);
    // Not canonical, crossing the hole between the halves, past the top of the address space.
    CHECK_EQUAL(pageTableMap(&memory, root, 0x0000800000000000, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, 0x00007ffffffff000, PHYSICAL, 2 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE),
                -EINVAL);
    CHECK_EQUAL(pageTableMap(&memory, root, 0xfffffffffffff000, PHYSICAL, 2 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE),
                -EINVAL);
    // Past the 52 bits of physical address an entry holds.
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, 0x0010000000000000, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(fake.used, 1u);
}

TEST(noPageForATableIsEnomem) {
    start(3);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), -ENOMEM);
    fakePhysicalInit(&fake, 0);
    uint64_t another = 0;
    CHECK_EQUAL(pageTableCreate(&memory, &another), -ENOMEM);
}

// The last page of the address space, where an end computed as virtual + size wraps to zero.
TEST(theTopPageOfTheAddressSpaceIsMapped) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0xfffffffffffff000, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(translate(0xffffffffffffffff).physical, PHYSICAL + PAGE_SIZE - 1);
}
