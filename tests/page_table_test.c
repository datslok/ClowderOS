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

// A user address 2 MiB-aligned (Linux's old 4 MiB program start), and the user half's last page.
static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr uint64_t USER_TOP_PAGE = USER_SPACE_END - PAGE_SIZE;
static constexpr uint64_t USER_FLAGS = PAGE_USER | PAGE_WRITE | PAGE_NO_EXECUTE;
// One top-level entry's reach, 512 GiB.
static constexpr uint64_t TOP_SLOT = 1ull << 39;

static size_t topIndex(uint64_t virtual) {
    return (virtual >> 39) & (PAGE_TABLE_ENTRIES - 1);
}

// Each table entry on the way to a user page carries the user bit, as Linux's _PAGE_TABLE: the CPU lets user code
// through only when every level allows it. The kernel half's tables keep it clear (_KERNPG_TABLE).
TEST(tablesOfTheUserHalfLetUserCodeThrough) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL, PHYSICAL, PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    uint64_t userTable = root;
    uint64_t kernelTable = root;
    for (unsigned level = 0; level < PAGE_LEVELS - 1; level++) {
        uint64_t user = fakeEntry(&fake, userTable, (USER_VIRTUAL >> PAGE_LEVEL_SHIFTS[level]) & 511);
        uint64_t kernel = fakeEntry(&fake, kernelTable, (VIRTUAL >> PAGE_LEVEL_SHIFTS[level]) & 511);
        CHECK_EQUAL(user & (PAGE_USER | PAGE_WRITE | PAGE_PRESENT), PAGE_USER | PAGE_WRITE | PAGE_PRESENT);
        CHECK_EQUAL(kernel & PAGE_USER, 0ull);
        userTable = user & PAGE_ADDRESS_MASK;
        kernelTable = kernel & PAGE_ADDRESS_MASK;
    }
    CHECK_EQUAL(translate(USER_VIRTUAL).flags, USER_FLAGS | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY);
}

// Linux's preallocate_vmalloc_pages: a table under every top-level slot the range touches, so the kernel half's top
// entries never change after boot and an address space's copy of them never goes stale. From 4 KiB before a slot's
// end, two slots long: three slots, three tables beside the root.
TEST(everyTopSlotOfARangeGetsATable) {
    start(FAKE_PHYSICAL_PAGES);
    uint64_t first = VIRTUAL - VIRTUAL % TOP_SLOT + TOP_SLOT - PAGE_SIZE;
    REQUIRE_EQUAL(pageTablePrepareTop(&memory, root, first, 2 * TOP_SLOT), 0);
    CHECK_EQUAL(fake.used, 4u);
    for (uint64_t slot = 0; slot < 3; slot++) {
        uint64_t entry = fakeEntry(&fake, root, topIndex(first) + slot);
        CHECK_EQUAL(entry & (PAGE_PRESENT | PAGE_WRITE | PAGE_USER), PAGE_PRESENT | PAGE_WRITE);
    }
    CHECK_EQUAL(fakeEntry(&fake, root, topIndex(first) + 3), 0ull);
}

// A slot already holding a table keeps it, and what is mapped under it.
TEST(preparingKeepsATableAlreadyThere) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    uint64_t before = fakeEntry(&fake, root, topIndex(VIRTUAL));
    REQUIRE_EQUAL(pageTablePrepareTop(&memory, root, VIRTUAL, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeEntry(&fake, root, topIndex(VIRTUAL)), before);
    CHECK_EQUAL(fake.used, 4u);
    CHECK_EQUAL(translate(VIRTUAL).physical, PHYSICAL);
}

TEST(preparingABadRangeIsEinvalAndRunningOutEnomem) {
    start(1);
    CHECK_EQUAL(pageTablePrepareTop(&memory, root, VIRTUAL + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTablePrepareTop(&memory, root, VIRTUAL, 0), -EINVAL);
    CHECK_EQUAL(pageTablePrepareTop(&memory, root, 0x0000800000000000, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(pageTablePrepareTop(&memory, root, VIRTUAL, PAGE_SIZE), -ENOMEM);
}

// Linux's pgd_ctor: the 256 entries of the kernel half copied, the user half left empty.
TEST(theKernelHalfIsCopiedAndTheUserHalfNot) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0xffffff8000000000, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL, PHYSICAL, PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    uint64_t copy = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &copy), 0);
    pageTableCopyKernelHalf(&memory, root, copy);
    for (size_t index = 0; index < PAGE_TABLE_ENTRIES; index++) {
        uint64_t expected = index < PAGE_TABLE_ENTRIES / 2 ? 0 : fakeEntry(&fake, root, index);
        CHECK_EQUAL(fakeEntry(&fake, copy, index), expected);
    }
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, copy, VIRTUAL, &translation), 0);
    CHECK_EQUAL(pageTableTranslate(&memory, copy, 0xffffff8000000000, &translation), 0);
    CHECK_EQUAL(pageTableTranslate(&memory, copy, USER_VIRTUAL, &translation), -EFAULT);
}

// What freeing the user half handed back as pages, in order.
static constexpr size_t LEAVES_MOST = 8;
static uint64_t leaves[LEAVES_MOST];
static uint64_t leafSizes[LEAVES_MOST];
static size_t leafCount;

static void freeLeaf(void *context, uint64_t physical, uint64_t size) {
    (void)context;
    REQUIRE(leafCount < LEAVES_MOST);
    leaves[leafCount] = physical;
    leafSizes[leafCount++] = size;
}

// Linux's free_pgtables with its pages unmapped: each page mapped in the user half handed to the caller, every table
// below the root given back, the root's user entries cleared, the kernel half untouched. 0x400000 takes 3 tables;
// 1 GiB on shares the top slot's and takes 2; a 2 MiB page at 2 GiB shares that too and takes 1 (its 2 MiB table);
// the last user page, in the last user slot, 3: 9.
TEST(freeingTheUserHalfGivesBackItsPagesAndTables) {
    start(FAKE_PHYSICAL_PAGES);
    leafCount = 0;
    REQUIRE_EQUAL(pageTableMap(&memory, root, VIRTUAL, PHYSICAL, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE), 0);
    size_t kernelTables = fake.used;
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL, PHYSICAL, PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL + PAGE_SIZE_1G, PHYSICAL + PAGE_SIZE, PAGE_SIZE, USER_FLAGS,
                               PAGE_SIZE),
                  0);
    REQUIRE_EQUAL(
        pageTableMap(&memory, root, 2 * PAGE_SIZE_1G, PHYSICAL + PAGE_SIZE_2M, PAGE_SIZE_2M, USER_FLAGS, PAGE_SIZE_2M),
        0);
    REQUIRE_EQUAL(
        pageTableMap(&memory, root, USER_TOP_PAGE, PHYSICAL + 2 * PAGE_SIZE, PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    CHECK_EQUAL(fake.used - kernelTables, 9u);
    pageTableFreeUserHalf(&memory, root, freeLeaf, nullptr);
    CHECK_EQUAL(fake.freedCount, 9u);
    REQUIRE_EQUAL(leafCount, 4u);
    CHECK_EQUAL(leaves[0], PHYSICAL);
    CHECK_EQUAL(leafSizes[0], PAGE_SIZE);
    CHECK_EQUAL(leaves[1], PHYSICAL + PAGE_SIZE);
    CHECK_EQUAL(leaves[2], PHYSICAL + PAGE_SIZE_2M);
    CHECK_EQUAL(leafSizes[2], PAGE_SIZE_2M);
    CHECK_EQUAL(leaves[3], PHYSICAL + 2 * PAGE_SIZE);
    for (size_t index = 0; index < PAGE_TABLE_ENTRIES / 2; index++) {
        CHECK_EQUAL(fakeEntry(&fake, root, index), 0ull);
    }
    CHECK_EQUAL(translate(VIRTUAL).physical, PHYSICAL);
}

// What a release handed over, in order: pages with where they were mapped, and tables.
static constexpr size_t RELEASED_MOST = 16;
static struct {
    uint64_t virtual;
    uint64_t physical;
    uint64_t size;
} released[RELEASED_MOST];
static size_t releasedCount;
static size_t tablesReleased;

static void releasePage(void *context, uint64_t virtual, uint64_t physical, uint64_t size) {
    (void)context;
    REQUIRE(releasedCount < RELEASED_MOST);
    released[releasedCount].virtual = virtual;
    released[releasedCount].physical = physical;
    released[releasedCount++].size = size;
}

// Freed at once: nothing in these tests has the tables loaded.
static void releaseTable(void *context, uint64_t virtual, uint64_t physical) {
    (void)context;
    (void)virtual;
    memory.free(memory.context, physical);
    tablesReleased++;
}

static const struct PageRelease release = {.page = releasePage, .table = releaseTable};

static int releaseRange(uint64_t start, uint64_t end, uint64_t floor, uint64_t ceiling) {
    releasedCount = 0;
    tablesReleased = 0;
    return pageTableRelease(&memory, root, start, end, floor, ceiling, &release);
}

// Linux's unmap_page_range: the pages of the range handed over with their addresses, those beside it kept; no table
// goes while the floor and ceiling say others may use it.
TEST(releasingHandsOverThePagesOfTheRange) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL, PHYSICAL, 4 * PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    size_t used = fake.used;
    REQUIRE_EQUAL(releaseRange(USER_VIRTUAL + PAGE_SIZE, USER_VIRTUAL + 3 * PAGE_SIZE, USER_VIRTUAL + PAGE_SIZE,
                               USER_VIRTUAL + 3 * PAGE_SIZE),
                  0);
    REQUIRE_EQUAL(releasedCount, 2u);
    CHECK_EQUAL(released[0].virtual, USER_VIRTUAL + PAGE_SIZE);
    CHECK_EQUAL(released[0].physical, PHYSICAL + PAGE_SIZE);
    CHECK_EQUAL(released[0].size, PAGE_SIZE);
    CHECK_EQUAL(released[1].physical, PHYSICAL + 2 * PAGE_SIZE);
    CHECK_EQUAL(tablesReleased, 0u);
    CHECK(!isMapped(USER_VIRTUAL + PAGE_SIZE) && !isMapped(USER_VIRTUAL + 2 * PAGE_SIZE));
    CHECK(isMapped(USER_VIRTUAL) && isMapped(USER_VIRTUAL + 3 * PAGE_SIZE));
    CHECK_EQUAL(fake.used, used);
}

// free_pgtables: a table whose whole reach lies between floor and ceiling goes, after everything under it, even what
// lies outside the range; one reaching past either stays. The root stays.
TEST(releasingFreesTheTablesOnlyTheGapReaches) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL, PHYSICAL, PAGE_SIZE, USER_FLAGS, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, USER_VIRTUAL + PAGE_SIZE_2M, PHYSICAL + PAGE_SIZE, PAGE_SIZE, USER_FLAGS,
                               PAGE_SIZE),
                  0);
    // The first page's 4 KiB table reaches [4 MiB, 6 MiB): within the floor and ceiling, so it goes; the tables above
    // reach the second page's too, and stay.
    REQUIRE_EQUAL(releaseRange(USER_VIRTUAL, USER_VIRTUAL + PAGE_SIZE, 0, USER_VIRTUAL + PAGE_SIZE_2M), 0);
    CHECK_EQUAL(releasedCount, 1u);
    CHECK_EQUAL(tablesReleased, 1u);
    CHECK(isMapped(USER_VIRTUAL + PAGE_SIZE_2M));
    REQUIRE_EQUAL(releaseRange(USER_VIRTUAL + PAGE_SIZE_2M, USER_VIRTUAL + PAGE_SIZE_2M + PAGE_SIZE, 0, USER_HALF_END),
                  0);
    CHECK_EQUAL(releasedCount, 1u);
    CHECK_EQUAL(tablesReleased, 3u);
    for (size_t index = 0; index < PAGE_TABLE_ENTRIES / 2; index++) {
        CHECK_EQUAL(fakeEntry(&fake, root, index), 0ull);
    }
}

// A huge page the range cuts stays whole; one the range covers goes as one leaf.
TEST(releasingKeepsAHugePageItCuts) {
    start(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 2 * PAGE_SIZE_1G, PHYSICAL, PAGE_SIZE_2M, USER_FLAGS, PAGE_SIZE_2M), 0);
    REQUIRE_EQUAL(
        releaseRange(2 * PAGE_SIZE_1G, 2 * PAGE_SIZE_1G + PAGE_SIZE, 2 * PAGE_SIZE_1G, 2 * PAGE_SIZE_1G + PAGE_SIZE),
        0);
    CHECK_EQUAL(releasedCount, 0u);
    CHECK(isMapped(2 * PAGE_SIZE_1G));
    REQUIRE_EQUAL(releaseRange(2 * PAGE_SIZE_1G, 2 * PAGE_SIZE_1G + PAGE_SIZE_2M, 2 * PAGE_SIZE_1G,
                               2 * PAGE_SIZE_1G + PAGE_SIZE_2M),
                  0);
    REQUIRE_EQUAL(releasedCount, 1u);
    CHECK_EQUAL(released[0].size, PAGE_SIZE_2M);
}

// Only page-aligned, non-empty ranges of the user half, within their floor and ceiling.
TEST(badReleasesAreEinval) {
    start(FAKE_PHYSICAL_PAGES);
    CHECK_EQUAL(releaseRange(USER_VIRTUAL + 1, USER_VIRTUAL + PAGE_SIZE, 0, USER_HALF_END), -EINVAL);
    CHECK_EQUAL(releaseRange(USER_VIRTUAL, USER_VIRTUAL, 0, USER_HALF_END), -EINVAL);
    CHECK_EQUAL(releaseRange(USER_VIRTUAL, USER_VIRTUAL + PAGE_SIZE, USER_VIRTUAL + PAGE_SIZE, USER_HALF_END), -EINVAL);
    CHECK_EQUAL(releaseRange(USER_VIRTUAL, USER_VIRTUAL + 2 * PAGE_SIZE, 0, USER_VIRTUAL + PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(releaseRange(USER_VIRTUAL, USER_VIRTUAL + PAGE_SIZE, 0, USER_HALF_END + PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(releaseRange(VIRTUAL, VIRTUAL + PAGE_SIZE, VIRTUAL, VIRTUAL + PAGE_SIZE), -EINVAL);
}

static uint64_t changedAt[4];
static size_t changedCount;

static void noteChanged(void *context, uint64_t virtual) {
    (void)context;
    REQUIRE(changedCount < sizeof(changedAt) / sizeof(changedAt[0]));
    changedAt[changedCount++] = virtual;
}

static int protectRange(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t end,
                        uint64_t rights) {
    changedCount = 0;
    const struct PageProtection protection = {.rights = rights, .readOnlyPage = 0x7000, .changed = noteChanged};
    return pageTableProtect(memory, root, start, end, &protection);
}

// The raw leaf for virtual, whatever it holds.
static uint64_t rawLeaf(struct FakePhysical *fake, uint64_t root, uint64_t virtual) {
    uint64_t table = root;
    for (unsigned level = 0; level < PAGE_LEVELS - 1; level++) {
        table = fakeEntry(fake, table, virtual >> PAGE_LEVEL_SHIFTS[level] & 511) & PAGE_ADDRESS_MASK;
    }
    return fakeEntry(fake, table, virtual >> PAGE_LEVEL_SHIFTS[PAGE_LEVELS - 1] & 511);
}

// Two pages either side of a 2 MiB line, so in two tables, and one past the range.
TEST(protectingKeepsAPageOutOfReachWithItsAddressFlipped) {
    static struct FakePhysical fake;
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    struct PageTableMemory memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    uint64_t start = 0x40000000 + PAGE_SIZE_2M - PAGE_SIZE;
    uint64_t flags = PAGE_USER | PAGE_WRITE | PAGE_WRITE_THROUGH;
    REQUIRE_EQUAL(pageTableMap(&memory, root, start, 0x123456000, 3 * PAGE_SIZE, flags, PAGE_SIZE), 0);
    CHECK_EQUAL(protectRange(&memory, root, start, start + 2 * PAGE_SIZE, PAGE_NONE), 0);
    REQUIRE_EQUAL(changedCount, (size_t)2);
    CHECK_EQUAL(changedAt[0], start);
    CHECK_EQUAL(changedAt[1], start + PAGE_SIZE);
    // Not present, marked, every address bit the other way; nothing of the real address left for L1TF.
    uint64_t leaf = rawLeaf(&fake, root, start);
    CHECK_EQUAL(leaf & (PAGE_PRESENT | PAGE_NONE), PAGE_NONE);
    CHECK_EQUAL(leaf & PAGE_ADDRESS_MASK, 0x123456000 ^ PAGE_ADDRESS_MASK);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, start, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, start + 2 * PAGE_SIZE, &translation), 0);
    // Its place is taken, and its table not empty.
    CHECK_EQUAL(pageTableMap(&memory, root, start, 0x9000, PAGE_SIZE, flags, PAGE_SIZE), -EEXIST);
    uint64_t table = 0;
    CHECK_EQUAL(pageTableUnhookEmptyTable(&memory, root, 0x40000000, &table), -EEXIST);
    // Protected so again, nothing changes; back with other rights, its memory type kept, nothing to flush.
    CHECK_EQUAL(protectRange(&memory, root, start, start + 2 * PAGE_SIZE, PAGE_NONE), 0);
    CHECK_EQUAL(rawLeaf(&fake, root, start), leaf);
    CHECK_EQUAL(protectRange(&memory, root, start, start + 2 * PAGE_SIZE, PAGE_NO_EXECUTE), 0);
    CHECK_EQUAL(changedCount, (size_t)0);
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, start + PAGE_SIZE, &translation), 0);
    CHECK_EQUAL(translation.physical, 0x123457000ull);
    CHECK_EQUAL(translation.flags,
                PAGE_PRESENT | PAGE_USER | PAGE_WRITE_THROUGH | PAGE_ACCESSED | PAGE_DIRTY | PAGE_NO_EXECUTE);
}

TEST(releasingHandsOverAPageOutOfReachByItsRealAddress) {
    static struct FakePhysical fake;
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    struct PageTableMemory memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0x400000, 0x123456000, PAGE_SIZE, PAGE_USER, PAGE_SIZE), 0);
    REQUIRE_EQUAL(protectRange(&memory, root, 0x400000, 0x401000, PAGE_NONE), 0);
    leafCount = 0;
    pageTableFreeUserHalf(&memory, root, freeLeaf, nullptr);
    REQUIRE_EQUAL(leafCount, (size_t)1);
    CHECK_EQUAL(leaves[0], 0x123456000ull);
}

TEST(protectingMakesTheReadOnlyPageNeverWritable) {
    static struct FakePhysical fake;
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    struct PageTableMemory memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0x400000, 0x6000, 2 * PAGE_SIZE, PAGE_USER, PAGE_SIZE), 0);
    CHECK_EQUAL(protectRange(&memory, root, 0x400000, 0x402000, PAGE_WRITE), 0);
    // Only the first changed.
    CHECK_EQUAL(changedCount, (size_t)1);
    CHECK_EQUAL(rawLeaf(&fake, root, 0x400000) & PAGE_WRITE, PAGE_WRITE);
    CHECK_EQUAL(rawLeaf(&fake, root, 0x401000) & PAGE_WRITE, 0ull);
}

TEST(badProtectionsAreEinval) {
    static struct FakePhysical fake;
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    struct PageTableMemory memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    CHECK_EQUAL(protectRange(&memory, root, 0x1000, 0x1000, 0), -EINVAL);
    CHECK_EQUAL(protectRange(&memory, root, 0x1001, 0x3000, 0), -EINVAL);
    CHECK_EQUAL(protectRange(&memory, root, 0x1000, USER_HALF_END + PAGE_SIZE, 0), -EINVAL);
    CHECK_EQUAL(protectRange(&memory, root, 0x1000, 0x2000, PAGE_USER), -EINVAL);
    CHECK_EQUAL(protectRange(&memory, root, 0x1000, 0x2000, PAGE_NONE | PAGE_WRITE), -EINVAL);
    CHECK_EQUAL(protectRange(&memory, root, 0, USER_HALF_END, PAGE_NONE), 0);
}
