#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/direct_map.h"
#include "mm/layout.h"
#include "page_table_helpers.h"
#include "test.h"

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t GIB = 1024 * MIB;

// Static: 512 KiB.
static struct FakePhysical fake;
static struct PageTableMemory memory;
static uint64_t root;
static uint64_t mappedBytes;
// Kept in pages of its own; none unless a test sets it, and puts it back.
static struct DirectMapApart apart;
// Where the map starts: the fixed place, unless a test moves it as KASLR does.
static uint64_t start;

static int buildAt(uint64_t at, const struct BootMemoryRegion *regions, size_t count, uint64_t largestPage) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    start = at;
    return directMapBuild(&memory, root, start, regions, count, largestPage, apart, &mappedBytes);
}

static int build(const struct BootMemoryRegion *regions, size_t count, uint64_t largestPage) {
    return buildAt(DIRECT_MAP_FIXED_START, regions, count, largestPage);
}

static bool mapped(uint64_t physical) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&memory, root, start + physical, &translation) == 0 && translation.physical == physical;
}

static struct PageTranslation translate(uint64_t physical) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, start + physical, &translation), 0);
    return translation;
}

// KASLR moves the map in 1 GiB steps, so 1 GiB pages still fit; nothing is left at the fixed place.
TEST(theDirectMapStartsWhereItIsPut) {
    const struct BootMemoryRegion regions[] = {{.base = GIB, .length = GIB, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(buildAt(DIRECT_MAP_FIXED_START + 37 * GIB, regions, 1, PAGE_SIZE_1G), 0);
    CHECK(mapped(GIB));
    CHECK_EQUAL(translate(GIB).pageSize, PAGE_SIZE_1G);
    start = DIRECT_MAP_FIXED_START;
    CHECK(!mapped(GIB));
}

// The top of RAM sizes the map under KASLR: the end of the last RAM run, past reserved and device memory above it.
TEST(theRamTopIsTheLastRamRunsEnd) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9f000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_KERNEL_AND_MODULES},
        {.base = GIB, .length = 3 * GIB, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = 4 * GIB, .length = GIB, .type = BOOT_MEMORY_RESERVED},
        {.base = 8 * GIB, .length = 0x10000, .type = BOOT_MEMORY_FRAMEBUFFER},
    };
    CHECK_EQUAL(directMapRamTop(regions, 5), 4 * GIB);
    CHECK_EQUAL(directMapRamTop(regions, 2), (uint64_t)0x200000);
    CHECK_EQUAL(directMapRamTop(&regions[3], 2), (uint64_t)0);
}

TEST(onlyRamIsDirectMapped) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9f000, .type = BOOT_MEMORY_USABLE},
        {.base = 0xf0000, .length = 0x10000, .type = BOOT_MEMORY_RESERVED},
        {.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_KERNEL_AND_MODULES},
        {.base = 0x300000, .length = 0x1000, .type = BOOT_MEMORY_ACPI_RECLAIMABLE},
        {.base = 0x301000, .length = 0x1000, .type = BOOT_MEMORY_ACPI_NVS},
        {.base = 0x302000, .length = 0x1000, .type = BOOT_MEMORY_BAD},
        {.base = 0x303000, .length = 0x1000, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = 0x304000, .length = 0x1000, .type = BOOT_MEMORY_RESERVED_MAPPED},
        {.base = 0x80000000, .length = 0x400000, .type = BOOT_MEMORY_FRAMEBUFFER},
    };
    REQUIRE_EQUAL(build(regions, sizeof(regions) / sizeof(regions[0]), PAGE_SIZE_1G), 0);
    CHECK(mapped(0x1000));
    CHECK(mapped(0x9f000));
    CHECK(!mapped(0xa0000));
    CHECK(!mapped(0xf0000));
    CHECK(mapped(0x1ff000));
    CHECK(!mapped(0x200000));
    CHECK(!mapped(0x300000));
    CHECK(!mapped(0x301000));
    CHECK(!mapped(0x302000));
    CHECK(mapped(0x303000));
    CHECK(!mapped(0x304000));
    CHECK(!mapped(0x80000000));
    CHECK(!mapped(0));
    CHECK_EQUAL(mappedBytes, 0x9f000u + 0x100000u + 0x1000u);
}

TEST(theDirectMapIsWritableGlobalAndNeverExecutable) {
    const struct BootMemoryRegion regions[] = {{.base = 0x100000, .length = 0x1000, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(build(regions, 1, PAGE_SIZE_1G), 0);
    uint64_t flags = translate(0x100000).flags;
    CHECK_EQUAL(flags & (PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE | PAGE_USER),
                PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE);
}

// The kernel's read-only part inside a gigabyte that would be one page: its rights change alone, to the byte, and
// nothing is left out or mapped past a run's end. Another run, which it does not touch, keeps its huge page.
TEST(theStretchKeptApartSharesNoPageWithOtherMemory) {
    const struct BootMemoryRegion regions[] = {
        {.base = MIB, .length = MIB, .type = BOOT_MEMORY_USABLE},
        {.base = GIB, .length = GIB, .type = BOOT_MEMORY_USABLE},
        {.base = 3 * GIB, .length = GIB, .type = BOOT_MEMORY_USABLE},
    };
    apart = (struct DirectMapApart){.base = GIB + 5 * MIB + 0x3000, .end = GIB + 9 * MIB + 0x1000};
    int error = build(regions, 3, PAGE_SIZE_1G);
    struct DirectMapApart stretch = apart;
    apart = (struct DirectMapApart){};
    REQUIRE_EQUAL(error, 0);
    CHECK_EQUAL(mappedBytes, 2 * GIB + MIB);
    CHECK_EQUAL(translate(3 * GIB).pageSize, PAGE_SIZE_1G);
    CHECK_EQUAL(translate(GIB + 6 * MIB).pageSize, PAGE_SIZE_2M);
    REQUIRE_EQUAL(pageTableChange(&memory, root, start + stretch.base, stretch.end - stretch.base, 0, PAGE_WRITE), 0);
    CHECK_EQUAL(translate(stretch.base).flags & PAGE_WRITE, (uint64_t)0);
    CHECK_EQUAL(translate(stretch.end - PAGE_SIZE).flags & PAGE_WRITE, (uint64_t)0);
    CHECK_EQUAL(translate(stretch.base - PAGE_SIZE).flags & PAGE_WRITE, PAGE_WRITE);
    CHECK_EQUAL(translate(stretch.end).flags & PAGE_WRITE, PAGE_WRITE);
}

// A gigabyte of RAM split across three touching regions of different types still takes one 1 GiB page.
TEST(touchingRamRegionsShareAHugePage) {
    const struct BootMemoryRegion regions[] = {
        {.base = GIB, .length = 256 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = GIB + 256 * MIB, .length = 256 * MIB, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = GIB + 512 * MIB, .length = 512 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(build(regions, 3, PAGE_SIZE_1G), 0);
    CHECK_EQUAL(translate(GIB + 300 * MIB).pageSize, PAGE_SIZE_1G);
    CHECK_EQUAL(fake.used, 2u);
}

// A hole of device memory inside: RAM on either side, but the 1 GiB around it is not all RAM, so smaller pages.
TEST(aHoleKeepsHugePagesOffIt) {
    const struct BootMemoryRegion regions[] = {
        {.base = GIB, .length = 512 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = GIB + 512 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_RESERVED},
        {.base = GIB + 514 * MIB, .length = 510 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(build(regions, 3, PAGE_SIZE_1G), 0);
    CHECK_EQUAL(translate(GIB).pageSize, PAGE_SIZE_2M);
    CHECK(!mapped(GIB + 512 * MIB));
    CHECK(mapped(GIB + 514 * MIB));
}

// A region that does not start or end on a page is cut inward: the partial pages are left out.
TEST(partialPagesAreLeftOut) {
    const struct BootMemoryRegion regions[] = {{.base = 0x100800, .length = 0x2000, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(build(regions, 1, PAGE_SIZE_1G), 0);
    CHECK(!mapped(0x100000));
    CHECK(mapped(0x101000));
    CHECK(!mapped(0x102000));
    CHECK_EQUAL(mappedBytes, PAGE_SIZE);
}

TEST(theLargestPageIsTheCallersChoice) {
    const struct BootMemoryRegion regions[] = {{.base = GIB, .length = GIB, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(build(regions, 1, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(translate(GIB).pageSize, PAGE_SIZE_2M);
}

TEST(ramPastTheDirectMapIsErange) {
    const struct BootMemoryRegion regions[] = {
        {.base = DIRECT_MAP_SIZE - PAGE_SIZE, .length = 2 * PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    CHECK_EQUAL(build(regions, 1, PAGE_SIZE_1G), -ERANGE);
    const struct BootMemoryRegion last[] = {
        {.base = DIRECT_MAP_SIZE - PAGE_SIZE, .length = PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    CHECK_EQUAL(build(last, 1, PAGE_SIZE_1G), 0);
    CHECK(mapped(DIRECT_MAP_SIZE - PAGE_SIZE));
}
