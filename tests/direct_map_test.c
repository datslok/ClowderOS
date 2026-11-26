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

static int build(const struct BootMemoryRegion *regions, size_t count, uint64_t largestPage) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    return directMapBuild(&memory, root, regions, count, largestPage, &mappedBytes);
}

static bool mapped(uint64_t physical) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&memory, root, DIRECT_MAP_START + physical, &translation) == 0 &&
           translation.physical == physical;
}

static struct PageTranslation translate(uint64_t physical) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, DIRECT_MAP_START + physical, &translation), 0);
    return translation;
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
