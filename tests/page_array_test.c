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
// A 4 MiB block's records: what each run of RAM is widened to.
static constexpr uint64_t BLOCK_BYTES = PAGE_BLOCK_PAGES * RECORD;
static constexpr uint64_t BLOCK_RAM = PAGE_BLOCK_PAGES * PAGE_SIZE;

// The tests below count array pages in whole blocks.
static_assert(BLOCK_BYTES % PAGE_SIZE == 0);
// 1 GiB of RAM: its records fill whole 2 MiB pieces of the array (6 MiB at 24 bytes a record).
static_assert(GIB / PAGE_SIZE * RECORD % PAGE_SIZE_2M == 0);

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
    return pageArrayMap(&tables, root, &arrayMemory, PAGE_ARRAY_FIXED_START, regions, count, &mappedBytes);
}

// The translation of the array's first byte of physical's record; pageSize 0 when unmapped.
static struct PageTranslation recordOf(uint64_t physical) {
    struct PageTranslation translation = {};
    pageTableTranslate(&tables, root, PAGE_ARRAY_FIXED_START + physical / PAGE_SIZE * RECORD, &translation);
    return translation;
}

// A record of its own: mapped writable, not the gaps' shared zero page.
static bool hasRecord(uint64_t physical) {
    return (recordOf(physical).flags & PAGE_WRITE) != 0;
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

// Below the last block every record can be read: the gaps' (first of all below the first run) all show one zeroed
// page, read-only, which says PAGE_ABSENT, so the buddy needs only an upper bound; past the last block nothing.
TEST(gapsShowOneZeroPageAndNothingIsMappedPastTheLastBlock) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 64 * MIB, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 64 * GIB, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    const uint64_t gaps[] = {0, 64 * MIB - PAGE_SIZE, 68 * MIB, GIB, 32 * GIB, 64 * GIB - PAGE_SIZE};
    const struct PageTranslation first = recordOf(0);
    REQUIRE_EQUAL(first.pageSize, PAGE_SIZE);
    for (size_t index = 0; index < COUNT(gaps); index++) {
        struct PageTranslation translation = recordOf(gaps[index]);
        CHECK_EQUAL(translation.physical & ~(PAGE_SIZE - 1), first.physical);
        CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE), PAGE_NO_EXECUTE);
    }
    const unsigned char *zero = tables.reach(tables.context, first.physical);
    for (size_t index = 0; index < PAGE_SIZE; index++) {
        REQUIRE_EQUAL(zero[index], 0);
    }
    CHECK_EQUAL(recordOf(64 * GIB + BLOCK_RAM).pageSize, 0u);
    CHECK_EQUAL(pageArrayRecords(regions, COUNT(regions)), (64 * GIB + BLOCK_RAM) / PAGE_SIZE);
}

// The 64 GiB gap's 384 MiB of records cost a few tables: whole 2 MiB pieces share one.
TEST(gapsCostAFewTables) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 64 * GIB, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK(fake.used <= 8u);
}

// A run's records are widened to whole 4 MiB blocks, so the buddy can read any block's buddy.
TEST(eachRunIsWidenedToWholeBlocks) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 64 * GIB + 0x5000, .length = 0x1000, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK(hasRecord(64 * GIB));
    CHECK(hasRecord(64 * GIB + BLOCK_RAM - PAGE_SIZE));
    CHECK(!hasRecord(64 * GIB - PAGE_SIZE * PAGE_SIZE / RECORD));
    CHECK(!hasRecord(64 * GIB + BLOCK_RAM + PAGE_SIZE * PAGE_SIZE / RECORD));
    CHECK_EQUAL(mappedBytes, BLOCK_BYTES);
}

// What is mapped is the blocks' records, each counted once.
TEST(theBytesMappedAreTheBlocksRecords) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * GIB, .length = 16 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 64 * GIB, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(mappedBytes, 16 * MIB / BLOCK_RAM * BLOCK_BYTES + BLOCK_BYTES);
    CHECK_EQUAL(backing.used, mappedBytes);
}

TEST(theArrayIsWritableGlobalAndNeverExecutable) {
    start();
    const struct BootMemoryRegion regions[] = {{.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    const uint64_t rights = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE | PAGE_USER;
    CHECK_EQUAL(recordOf(0x100000).flags & rights, PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE);
}

// Records filling 2 MiB pieces of the array get 2 MiB pages; a partly filled piece after them 4 KiB ones.
TEST(recordsFillingTwoMibGetHugePages) {
    start();
    const struct BootMemoryRegion regions[] = {{.base = 0, .length = GIB + BLOCK_RAM, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(0).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(recordOf(GIB - PAGE_SIZE).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(recordOf(GIB).pageSize, PAGE_SIZE);
    CHECK_EQUAL(mappedBytes, GIB / PAGE_SIZE * RECORD + BLOCK_BYTES);
}

// Touching RAM regions of different kinds are one run, so a 2 MiB piece across their edge is still filled.
TEST(touchingRegionsShareAHugePage) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0, .length = GIB / 2, .type = BOOT_MEMORY_USABLE},
        {.base = GIB / 2, .length = GIB / 2, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(GIB / 2).pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(mappedBytes, GIB / PAGE_SIZE * RECORD);
}

TEST(aHugePageMemoryCannotGiveFallsBackToSmallOnes) {
    start();
    backing.refuseHuge = true;
    const struct BootMemoryRegion regions[] = {{.base = 0, .length = GIB, .type = BOOT_MEMORY_USABLE}};
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK_EQUAL(recordOf(0).pageSize, PAGE_SIZE);
    CHECK_EQUAL(recordOf(GIB - PAGE_SIZE).pageSize, PAGE_SIZE);
    CHECK_EQUAL(mappedBytes, GIB / PAGE_SIZE * RECORD);
}

// Two runs in one block: its records are mapped once.
TEST(runsSharingABlockMapItOnce) {
    start();
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9e000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x9f000, .length = 0x1000, .type = BOOT_MEMORY_RESERVED},
        {.base = 0xa0000, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(map(regions, COUNT(regions)), 0);
    CHECK(hasRecord(0xa0000));
    CHECK_EQUAL(mappedBytes, BLOCK_BYTES);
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
    const struct BootMemoryRegion regions[] = {{.base = 0, .length = PAGE_SIZE, .type = BOOT_MEMORY_USABLE}};
    CHECK_EQUAL(map(regions, COUNT(regions)), -ENOMEM);
}

// The array filled in a buffer of 4 blocks' records, set to 0xaa first so what is left untouched shows.
static alignas(PAGE_SIZE) unsigned char array[4 * BLOCK_BYTES];
static struct Page *const pages = (struct Page *)array;

static uint64_t fill(const struct BootMemoryRegion *regions, size_t count) {
    memset(array, 0xaa, sizeof(array));
    return pageArrayInit(pages, regions, count);
}

static uint64_t pageAt(uint64_t number) {
    return number * PAGE_SIZE;
}

static bool blockUntouched(uint64_t block) {
    for (uint64_t index = block * BLOCK_BYTES; index < (block + 1) * BLOCK_BYTES; index++) {
        if (array[index] != 0xaa) {
            return false;
        }
    }
    return true;
}

TEST(ramPagesAreReservedAndTheirBlocksOthersAbsent) {
    const uint64_t far = 2 * PAGE_BLOCK_PAGES;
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
    CHECK_EQUAL(pages[PAGE_BLOCK_PAGES - 1].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[far].state, PAGE_ABSENT);
    CHECK_EQUAL(pages[far + 1].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[far + 3].state, PAGE_RESERVED);
    CHECK_EQUAL(pages[far + PAGE_BLOCK_PAGES - 1].state, PAGE_ABSENT);
}

// In the kernel the blocks without RAM are not mapped: touching their records would fault.
TEST(blocksWithoutRamAreNeverTouched) {
    const struct BootMemoryRegion regions[] = {
        {.base = pageAt(2), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
        {.base = pageAt(2 * PAGE_BLOCK_PAGES + 1), .length = pageAt(3), .type = BOOT_MEMORY_USABLE},
    };
    fill(regions, COUNT(regions));
    CHECK(blockUntouched(1));
    CHECK(blockUntouched(3));
}

// A run whose records share a block with an earlier run's must not clear them.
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
