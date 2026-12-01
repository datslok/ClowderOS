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

static constexpr uint64_t READ_ONLY = PAGE_GLOBAL | PAGE_NO_EXECUTE;

// Every page of a repeated range, unaligned at both ends, reaches the one page, read-only.
TEST(everyPageOfARepeatedRangeReachesTheOnePage) {
    start(FAKE_PHYSICAL_PAGES);
    const uint64_t from = VIRTUAL + PAGE_SIZE_2M - PAGE_SIZE;
    const uint64_t size = PAGE_SIZE_1G + 2 * PAGE_SIZE_2M;
    REQUIRE_EQUAL(pageTableMapRepeated(&memory, root, from, size, PHYSICAL, READ_ONLY), 0);
    const uint64_t probes[] = {from, from + PAGE_SIZE, from + PAGE_SIZE_2M + 0x123, from + PAGE_SIZE_1G,
                               from + size - PAGE_SIZE};
    for (size_t index = 0; index < sizeof(probes) / sizeof(probes[0]); index++) {
        struct PageTranslation translation = translate(probes[index]);
        CHECK_EQUAL(translation.physical, PHYSICAL + (probes[index] & (PAGE_SIZE - 1)));
        CHECK_EQUAL(translation.pageSize, PAGE_SIZE);
        CHECK_EQUAL(translation.flags, READ_ONLY | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
    }
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, from - PAGE_SIZE, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, from + size, &translation), -EFAULT);
}

// Whole 2 MiB and 1 GiB pieces share one table a level, so 64 GiB costs the top table, one table of 1 GiB entries,
// the shared one of 2 MiB entries and the shared one of pages.
TEST(aRepeatedRangeCostsATableALevel) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, 64 * PAGE_SIZE_1G, PHYSICAL, READ_ONLY), 0);
    CHECK_EQUAL(fake.used, 4u);
    CHECK_EQUAL(translate(VIRTUAL + 63 * PAGE_SIZE_1G + 0x5000).physical, PHYSICAL);
}

// Mapping into a shared table would map at every address sharing it.
TEST(mappingBelowASharedTableIsEexist) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, 2 * PAGE_SIZE_2M, PHYSICAL, READ_ONLY), 0);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE),
                -EEXIST);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE_2M + PAGE_SIZE).physical, PHYSICAL);
}

TEST(aRepeatedRangeOverAMappedPageIsEexist) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, PAGE_SIZE_2M, PHYSICAL, READ_ONLY), -EEXIST);
}

// One page seen at many addresses is for reading only.
TEST(badRepeatedRangesAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    CHECK_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, PAGE_SIZE, PHYSICAL, READ_ONLY | PAGE_WRITE), -EINVAL);
    CHECK_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, PAGE_SIZE, PHYSICAL + 1, READ_ONLY), -EINVAL);
    CHECK_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL + 1, PAGE_SIZE, PHYSICAL, READ_ONLY), -EINVAL);
    CHECK_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, 0, PHYSICAL, READ_ONLY), -EINVAL);
}

static bool isMapped(uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&memory, root, virtual, &translation) == 0;
}

// Every page in the range cleared, the pages beside it kept.
TEST(unmappingClearsEveryPageOfTheRange) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 5 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL + PAGE_SIZE, 3 * PAGE_SIZE), 0);
    CHECK(isMapped(VIRTUAL));
    CHECK(!isMapped(VIRTUAL + PAGE_SIZE));
    CHECK(!isMapped(VIRTUAL + 3 * PAGE_SIZE + 0x123));
    CHECK(isMapped(VIRTUAL + 4 * PAGE_SIZE));
}

TEST(unmappingClearsHugePages) {
    start(FAKE_PHYSICAL_PAGES);
    const uint64_t size = PAGE_SIZE_1G + PAGE_SIZE_2M + PAGE_SIZE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, size, KERNEL_FLAGS, PAGE_SIZE_1G), 0);
    REQUIRE_EQUAL(translate(VIRTUAL).pageSize, PAGE_SIZE_1G);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, size), 0);
    CHECK(!isMapped(VIRTUAL));
    CHECK(!isMapped(VIRTUAL + PAGE_SIZE_1G));
    CHECK(!isMapped(VIRTUAL + PAGE_SIZE_1G + PAGE_SIZE_2M));
}

// The tables stay, so mapping the range again takes no page.
TEST(unmappingKeepsTheTables) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 3 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    size_t used = fake.used;
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, 3 * PAGE_SIZE), 0);
    CHECK_EQUAL(fake.used, used);
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 3 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(fake.used, used);
}

// Nothing mapped, or holes at every level between mapped pages: skipped.
TEST(unmappingSkipsWhatIsNotMapped) {
    start(FAKE_PHYSICAL_PAGES);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, 4 * PAGE_SIZE_1G), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    const uint64_t far = VIRTUAL + 2 * PAGE_SIZE_1G + PAGE_SIZE_2M;
    REQUIRE_EQUAL(pageTableMap(&memory, root, far, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, 4 * PAGE_SIZE_1G), 0);
    CHECK(!isMapped(VIRTUAL + PAGE_SIZE));
    CHECK(!isMapped(far));
}

// A huge page cut by either end: refused, nothing cleared, not even the pages before it.
TEST(unmappingPartOfAHugePageIsEinval) {
    start(FAKE_PHYSICAL_PAGES);
    const uint64_t from = VIRTUAL + PAGE_SIZE_2M - PAGE_SIZE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, from, PHYSICAL + PAGE_SIZE_2M - PAGE_SIZE, PAGE_SIZE + PAGE_SIZE_2M,
                               KERNEL_FLAGS, PAGE_SIZE_2M),
                  0);
    REQUIRE_EQUAL(translate(VIRTUAL + PAGE_SIZE_2M).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(pageTableUnmap(&memory, root, from, 2 * PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL + PAGE_SIZE_2M + PAGE_SIZE, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL + PAGE_SIZE_2M + PAGE_SIZE, PAGE_SIZE_2M - PAGE_SIZE), -EINVAL);
    CHECK(isMapped(from));
    CHECK(isMapped(VIRTUAL + PAGE_SIZE_2M));
}

// A page under a shared table is seen at every address sharing it.
TEST(unmappingARepeatedRangeIsEinval) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMapRepeated(&memory, root, VIRTUAL, 2 * PAGE_SIZE_2M, PHYSICAL, READ_ONLY), 0);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, PAGE_SIZE), -EINVAL);
    CHECK(isMapped(VIRTUAL));
}

TEST(badUnmapsAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, 100), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, VIRTUAL, 0), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, 0x0000800000000000, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTableUnmap(&memory, root, 0xfffffffffffff000, 2 * PAGE_SIZE), -EINVAL);
}

TEST(theTopPageOfTheAddressSpaceIsUnmapped) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0xfffffffffffff000, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableUnmap(&memory, root, 0xfffffffffffff000, PAGE_SIZE), 0);
    CHECK(!isMapped(0xfffffffffffff000));
}

// The page last handed out for a table: the 4 KiB-page table when a first mapping made the levels above it first.
static uint64_t lastTable(void) {
    return FAKE_PHYSICAL_BASE + (fake.used - 1) * PAGE_SIZE;
}

// A table emptied by an unmap comes off its 2 MiB entry, so a huge page fits there with no new table.
TEST(anEmptyTableIsUnhookedForAHugePage) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL + PAGE_SIZE, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    uint64_t made = lastTable();
    REQUIRE_EQUAL(pageTableUnmap(&memory, root, VIRTUAL + PAGE_SIZE, PAGE_SIZE), 0);
    uint64_t table = 0;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL, &table), 0);
    CHECK_EQUAL(table, made);
    size_t used = fake.used;
    CHECK_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(translate(VIRTUAL).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(fake.used, used);
}

// A page still mapped, at the table's last entry so a check stopping short shows: refused, the page kept.
TEST(aTableWithAPageMappedIsNotUnhooked) {
    start(FAKE_PHYSICAL_PAGES);
    const uint64_t last = VIRTUAL + PAGE_SIZE_2M - PAGE_SIZE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, last, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    uint64_t table = 0;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL, &table), -EEXIST);
    CHECK_EQUAL(translate(last).physical, PHYSICAL);
}

TEST(aHugePageIsNotUnhooked) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    uint64_t table = 0;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL, &table), -EEXIST);
    CHECK_EQUAL(translate(VIRTUAL).pageSize, PAGE_SIZE_2M);
}

// No table there, nor tables above it: nothing to unhook, and no table made looking.
TEST(whereNoTableIsThereIsNothingToUnhook) {
    start(FAKE_PHYSICAL_PAGES);
    size_t used = fake.used;
    uint64_t table = 1;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL, &table), 0);
    CHECK_EQUAL(table, 0u);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    used = fake.used;
    table = 1;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL + PAGE_SIZE_2M, &table), 0);
    CHECK_EQUAL(table, 0u);
    CHECK_EQUAL(fake.used, used);
}

TEST(badUnhooksAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    uint64_t table = 0;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, VIRTUAL + PAGE_SIZE, &table), -EINVAL);
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, 0x0000800000000000, &table), -EINVAL);
}

// Linux's change_page_attr_set_clr: rights set and cleared on every page of a range, the rest of each entry kept.
TEST(changingRightsKeepsTheMapping) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, 3 * PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL + PAGE_SIZE, PAGE_SIZE, 0, PAGE_WRITE), 0);
    struct PageTranslation changed = translate(VIRTUAL + PAGE_SIZE + 0x10);
    CHECK_EQUAL(changed.physical, PHYSICAL + PAGE_SIZE + 0x10);
    CHECK_EQUAL(changed.flags & PAGE_WRITE, 0ull);
    CHECK((changed.flags & PAGE_GLOBAL) != 0);
    CHECK((changed.flags & PAGE_NO_EXECUTE) != 0);
    CHECK((translate(VIRTUAL).flags & PAGE_WRITE) != 0);
    CHECK((translate(VIRTUAL + 2 * PAGE_SIZE).flags & PAGE_WRITE) != 0);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, 3 * PAGE_SIZE, PAGE_WRITE, PAGE_NO_EXECUTE), 0);
    CHECK_EQUAL(translate(VIRTUAL + PAGE_SIZE).flags & (PAGE_WRITE | PAGE_NO_EXECUTE), PAGE_WRITE);
}

TEST(aWholeHugePageChangesInPlace) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, PAGE_SIZE_2M, 0, PAGE_WRITE), 0);
    struct PageTranslation changed = translate(VIRTUAL + 0x1234);
    CHECK_EQUAL(changed.pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(changed.physical, PHYSICAL + 0x1234);
    CHECK_EQUAL(changed.flags & PAGE_WRITE, 0ull);
}

// A huge page cut by the range would need splitting, and a hole has no rights to change: refused, nothing changed.
TEST(aCutHugePageOrAHoleChangesNothing) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    const uint64_t huge = VIRTUAL + PAGE_SIZE_2M;
    REQUIRE_EQUAL(pageTableMap(&memory, root, huge, PHYSICAL, PAGE_SIZE_2M, KERNEL_FLAGS, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(pageTableChange(&memory, root, huge, PAGE_SIZE, 0, PAGE_WRITE), -EINVAL);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, 2 * PAGE_SIZE, 0, PAGE_WRITE), -EFAULT);
    CHECK((translate(VIRTUAL).flags & PAGE_WRITE) != 0);
    CHECK((translate(huge).flags & PAGE_WRITE) != 0);
}

// Only the rights: anything else in an entry (its type, global, the address) is not this function's to change.
TEST(badChangesAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, PAGE_SIZE, PAGE_GLOBAL, 0), -EINVAL);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, PAGE_SIZE, 0, PAGE_PRESENT), -EINVAL);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL + 1, PAGE_SIZE, 0, PAGE_WRITE), -EINVAL);
    CHECK_EQUAL(pageTableChange(&memory, root, VIRTUAL, 0, 0, PAGE_WRITE), -EINVAL);
    CHECK((translate(VIRTUAL).flags & PAGE_WRITE) != 0);
}
