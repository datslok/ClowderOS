#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/layout.h"
#include "mm/page_array.h"
#include "page_table_helpers.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t GIB = 1024 * MIB;
static constexpr uint64_t RECORD = sizeof(struct Page);
// The RAM whose records fill one 2 MiB page of the array: 8 GiB at a byte a record, 128 MiB at 64.
static constexpr uint64_t CHUNK_RAM = PAGE_SIZE_2M / RECORD * PAGE_SIZE;
// The records one array page holds.
static constexpr uint64_t RECORDS_PER_PAGE = PAGE_SIZE / RECORD;

// The array's own pages, at made-up addresses far from the tables' (FAKE_PHYSICAL_BASE): never written by the map.
struct FakeBacking {
    uint64_t next;
    uint64_t used;
    uint64_t most;
    bool refuseHuge;
};

static int allocateBacking(void *context, uint64_t size, uint64_t *physical) {
    struct FakeBacking *backing = context;
    if ((backing->refuseHuge && size != PAGE_SIZE) || backing->used + size > backing->most) {
        return -ENOMEM;
    }
    backing->next = (backing->next + size - 1) & ~(size - 1);
    *physical = backing->next;
    backing->next += size;
    backing->used += size;
    return 0;
}

// Static: 512 KiB.
static struct FakePhysical fake;
static struct PageTableMemory tables;
static struct FakeBacking backing;
static struct PageArrayMemory arrayMemory;
static uint64_t root;
static uint64_t mappedBytes;

static void start(void) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    tables = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&tables, &root), 0);
    backing = (struct FakeBacking){.next = 0x40000000000, .most = UINT64_MAX};
    arrayMemory = (struct PageArrayMemory){.allocate = allocateBacking, .context = &backing};
}

static int map(const struct BootMemoryRegion *regions, size_t count) {
    return pageArrayMap(&tables, root, &arrayMemory, PAGE_ARRAY_START, regions, count, &mappedBytes);
}

// The translation of the array's byte holding physical's record; pageSize 0 when unmapped.
static struct PageTranslation recordOf(uint64_t physical) {
    struct PageTranslation translation = {};
    pageTableTranslate(&tables, root, PAGE_ARRAY_START + physical / PAGE_SIZE * RECORD, &translation);
    return translation;
}

static bool hasRecord(uint64_t physical) {
    return recordOf(physical).pageSize != 0;
}

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

TEST(eachRamPageHasARecordAndOtherMemoryNone) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9f000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_KERNEL_AND_MODULES},
        {.base = 0x300000, .length = 0x1000, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = 0x80000000, .length = 0x1000000, .type = BOOT_MEMORY_FRAMEBUFFER},
        {.base = 0xfee00000, .length = 0x1000, .type = BOOT_MEMORY_RESERVED},
        {.base = 4 * GIB, .length = 16 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 64 * GIB, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK(hasRecord(0x1000));
    CHECK(hasRecord(0x9f000));
    CHECK(hasRecord(0x1ff000));
    CHECK(hasRecord(0x300000));
    CHECK(hasRecord(4 * GIB));
    CHECK(hasRecord(4 * GIB + 16 * MIB - PAGE_SIZE));
    CHECK(hasRecord(64 * GIB));
    CHECK(!hasRecord(0x80000000));
    CHECK(!hasRecord(0xfee00000));
    CHECK(!hasRecord(32 * GIB));
    CHECK(!hasRecord(64 * GIB + 16 * MIB));
}

// Records of RAM only: what is mapped is the array pages holding them, each counted once.
TEST(theBytesMappedAreTheRecordsRoundedToPages) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * GIB, .length = 16 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 64 * GIB, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    uint64_t first = (16 * MIB / PAGE_SIZE * RECORD + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
    CHECK_EQUAL(mappedBytes, first + PAGE_SIZE);
    CHECK_EQUAL(backing.used, mappedBytes);
}

TEST(theArrayIsWritableGlobalAndNeverExecutable) {
    start();
    const struct BootMemoryRegion regions[] = {{.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    const uint64_t rights = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE | PAGE_USER;
    CHECK_EQUAL(recordOf(0x100000).flags & rights, PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE);
}

// Records filling a 2 MiB piece of the array get one 2 MiB page; the partly filled piece after them 4 KiB ones.
TEST(recordsFillingTwoMibGetAHugePage) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0, .length = CHUNK_RAM + 16 * PAGE_SIZE, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(0).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(recordOf(CHUNK_RAM - PAGE_SIZE).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(recordOf(CHUNK_RAM).pageSize, PAGE_SIZE);
    CHECK_EQUAL(mappedBytes, PAGE_SIZE_2M + PAGE_SIZE);
}

// Touching RAM regions of different kinds are one run, so a 2 MiB piece across their edge is still filled.
TEST(touchingRegionsShareAHugePage) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0, .length = CHUNK_RAM / 2, .type = BOOT_MEMORY_USABLE},
        {.base = CHUNK_RAM / 2, .length = CHUNK_RAM / 2, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(CHUNK_RAM / 2).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(mappedBytes, PAGE_SIZE_2M);
}

TEST(aHugePageMemoryCannotGiveFallsBackToSmallOnes) {
    start();
    backing.refuseHuge = true;
    const struct BootMemoryRegion regions[] = {{.base = 0, .length = CHUNK_RAM, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(0).pageSize, PAGE_SIZE);
    CHECK_EQUAL(recordOf(CHUNK_RAM - PAGE_SIZE).pageSize, PAGE_SIZE);
    CHECK_EQUAL(mappedBytes, PAGE_SIZE_2M);
}

// Two runs a one-page hole apart: their records share an array page, mapped once.
TEST(runsSharingAnArrayPageMapItOnce) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9e000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x9f000, .length = 0x1000, .type = BOOT_MEMORY_RESERVED},
        {.base = 0xa0000, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK(hasRecord(0xa0000));
    CHECK_EQUAL(recordOf(0x9e000).physical / PAGE_SIZE, recordOf(0xa0000).physical / PAGE_SIZE);
}

// Linux's direct map stops at the same 64 TiB (mm/direct_map.h); the array has room for nothing past it.
TEST(ramPastTheDirectMapIsRefused) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = DIRECT_MAP_SIZE - PAGE_SIZE, .length = 2 * PAGE_SIZE, .type = BOOT_MEMORY_USABLE}};
    CHECK_EQUAL(map(regions, COUNT(regions)), -ERANGE);
}

TEST(runningOutOfMemoryIsAnError) {
    start();
    backing.most = PAGE_SIZE;
    const struct BootMemoryRegion regions[] = {
        {.base = 0, .length = 2 * RECORDS_PER_PAGE * PAGE_SIZE, .type = BOOT_MEMORY_USABLE}};
    CHECK_EQUAL(map(regions, COUNT(regions)), -ENOMEM);
}

// The array filled in a buffer: 5 array pages of records, set to 0xaa first so what is left untouched shows.
static alignas(PAGE_SIZE) unsigned char array[5 * PAGE_SIZE];
static struct Page *const pages = (struct Page *)array;

static uint64_t fill(const struct BootMemoryRegion *regions, size_t count) {
    memset(array, 0xaa, sizeof(array));
    return pageArrayInit(pages, regions, count);
}

static uint64_t pageAt(uint64_t number) {
    return number * PAGE_SIZE;
}

static bool untouched(uint64_t arrayPage) {
    for (uint64_t index = 0; index < PAGE_SIZE; index++) {
        if (array[arrayPage * PAGE_SIZE + index] != 0xaa) {
            return false;
        }
    }
    return true;
}

TEST(ramPagesAreReservedAndTheirNeighboursAbsent) {
    const uint64_t far = 3 * RECORDS_PER_PAGE;
    const struct BootMemoryRegion regions[] = {
        {.base = pageAt(2), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
        {.base = pageAt(5), .length = pageAt(1), .type = BOOT_MEMORY_ACPI_NVS},
        {.base = pageAt(far + 1), .length = pageAt(3), .type = BOOT_MEMORY_KERNEL_AND_MODULES},
    };
    CHECK_EQUAL(fill(regions, COUNT(regions)), 6u);
    CHECK_EQUAL(pages[1].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[2].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[4].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[5].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[RECORDS_PER_PAGE - 1].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[far].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[far + 1].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[far + 3].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[far + 4].state, PAGE_ABSENT);
}

// In the kernel the array pages without RAM's records are not mapped: touching them would fault.
TEST(arrayPagesWithoutRamRecordsAreNeverTouched) {
    const struct BootMemoryRegion regions[] = {
        {.base = pageAt(2), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
        {.base = pageAt(3 * RECORDS_PER_PAGE + 1), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
    };
    fill(regions, COUNT(regions));
    CHECK(untouched(1));
    CHECK(untouched(2));
    CHECK(untouched(4));
}

// A run whose records share an array page with an earlier run's must not clear them.
TEST(aLaterRunKeepsTheRecordsBeforeIt) {
    const struct BootMemoryRegion regions[] = {
        {.base = pageAt(2), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
        {.base = pageAt(7), .length = pageAt(2), .type = BOOT_MEMORY_USABLE},
    };
    CHECK_EQUAL(fill(regions, COUNT(regions)), 5u);
    CHECK_EQUAL(pages[2].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[4].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[6].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[8].state, PAGE_RESERVED);
}
