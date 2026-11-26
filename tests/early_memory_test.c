#include "arch/page.h"
#include "lib/errno.h"
#include "mm/early.h"
#include "test.h"

static constexpr uint64_t MIB = 1024 * 1024;

// Static: about 10 KB each.
static struct EarlyMemory early;

static void initWith(const struct BootMemoryRegion *regions, size_t count) {
    earlyMemoryInit(&early, regions, count);
}

// One usable region, [base, base + size).
static void initOne(uint64_t base, uint64_t size) {
    const struct BootMemoryRegion regions[] = {{.base = base, .length = size, .type = BOOT_MEMORY_USABLE}};
    initWith(regions, 1);
}

static uint64_t allocate(uint64_t size, uint64_t alignment) {
    uint64_t address = 0;
    REQUIRE_EQUAL(earlyMemoryAllocate(&early, size, alignment, &address), 0);
    return address;
}

TEST(onlyUsableMemoryAboveTheFirstMibIsKept) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9e000, .type = BOOT_MEMORY_USABLE},
        {.base = 0xf0000, .length = 0x10000, .type = BOOT_MEMORY_RESERVED},
        {.base = 0x100000, .length = 0x100000, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = 0x200000, .length = 0x300000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x500000, .length = 0x100000, .type = BOOT_MEMORY_ACPI_NVS},
        {.base = 0x600000, .length = 0x200000, .type = BOOT_MEMORY_USABLE},
    };
    initWith(regions, sizeof(regions) / sizeof(regions[0]));
    REQUIRE_EQUAL(early.memoryCount, 2u);
    CHECK_EQUAL(early.memory[0].base, 0x200000u);
    CHECK_EQUAL(early.memory[0].size, 0x300000u);
    CHECK_EQUAL(early.memory[1].base, 0x600000u);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 0x500000u);
}

TEST(aRegionAcrossTheFirstMibIsCutThere) {
    initOne(0x80000, 0x100000);
    REQUIRE_EQUAL(early.memoryCount, 1u);
    CHECK_EQUAL(early.memory[0].base, MIB);
    CHECK_EQUAL(early.memory[0].size, 0x80000u);
}

TEST(pagesComeFromTheTopDownward) {
    const struct BootMemoryRegion regions[] = {
        {.base = 2 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 8 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    initWith(regions, 2);
    CHECK_EQUAL(allocate(PAGE_SIZE, PAGE_SIZE), 10 * MIB - PAGE_SIZE);
    CHECK_EQUAL(allocate(2 * PAGE_SIZE, PAGE_SIZE), 10 * MIB - 3 * PAGE_SIZE);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 4 * MIB - 3 * PAGE_SIZE);
    // Next to each other, so one range is taken.
    CHECK_EQUAL(early.takenCount, 1u);
}

TEST(aRegionTooSmallIsPassedForALowerOne) {
    const struct BootMemoryRegion regions[] = {
        {.base = 2 * MIB, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 8 * MIB, .length = PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    initWith(regions, 2);
    CHECK_EQUAL(allocate(2 * PAGE_SIZE, PAGE_SIZE), 4 * MIB - 2 * PAGE_SIZE);
    CHECK_EQUAL(allocate(PAGE_SIZE, PAGE_SIZE), 8 * MIB);
}

TEST(theAlignmentIsKept) {
    initOne(2 * MIB, 6 * MIB - PAGE_SIZE);
    CHECK_EQUAL(allocate(2 * MIB, 2 * MIB), 4 * MIB);
}

// The pages an alignment skipped are not lost: a later allocation fits in them.
TEST(theGapAnAlignmentLeftIsUsedLater) {
    initOne(2 * MIB, 4 * MIB);
    CHECK_EQUAL(allocate(PAGE_SIZE, PAGE_SIZE), 6 * MIB - PAGE_SIZE);
    CHECK_EQUAL(allocate(2 * MIB, 2 * MIB), 2 * MIB);
    CHECK_EQUAL(allocate(PAGE_SIZE, PAGE_SIZE), 6 * MIB - 2 * PAGE_SIZE);
    CHECK_EQUAL(early.takenCount, 2u);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 2 * MIB - 2 * PAGE_SIZE);
}

TEST(everyPageCanBeTakenAndThenNoMore) {
    initOne(2 * MIB, 4 * PAGE_SIZE);
    for (int page = 0; page < 4; page++) {
        allocate(PAGE_SIZE, PAGE_SIZE);
    }
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 0u);
    uint64_t address = 7;
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, PAGE_SIZE, &address), -ENOMEM);
    CHECK_EQUAL(address, 7u);
}

TEST(moreThanAnyRegionHoldsIsEnomem) {
    const struct BootMemoryRegion regions[] = {
        {.base = 2 * MIB, .length = MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 4 * MIB, .length = MIB, .type = BOOT_MEMORY_USABLE},
    };
    initWith(regions, 2);
    uint64_t address = 0;
    CHECK_EQUAL(earlyMemoryAllocate(&early, 2 * MIB, PAGE_SIZE, &address), -ENOMEM);
    CHECK_EQUAL(earlyMemoryAllocate(&early, UINT64_MAX & ~(PAGE_SIZE - 1), PAGE_SIZE, &address), -ENOMEM);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 2 * MIB);
}

TEST(badSizesAndAlignmentsAreEinval) {
    initOne(2 * MIB, 2 * MIB);
    uint64_t address = 0;
    CHECK_EQUAL(earlyMemoryAllocate(&early, 0, PAGE_SIZE, &address), -EINVAL);
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE + 1, PAGE_SIZE, &address), -EINVAL);
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, 0, &address), -EINVAL);
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, PAGE_SIZE / 2, &address), -EINVAL);
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, 3 * PAGE_SIZE, &address), -EINVAL);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 2 * MIB);
}

// Pages at every other page boundary never touch, so each takes an entry: the one past the list's room is refused
// and takes nothing, though memory is left.
TEST(aFullTakenListIsEnomem) {
    initOne(2 * MIB, 2 * EARLY_MAX_TAKEN * PAGE_SIZE + 2 * PAGE_SIZE);
    for (size_t index = 0; index < EARLY_MAX_TAKEN; index++) {
        allocate(PAGE_SIZE, 2 * PAGE_SIZE);
    }
    CHECK_EQUAL(early.takenCount, EARLY_MAX_TAKEN);
    uint64_t freeBefore = earlyMemoryFreeBytes(&early);
    uint64_t address = 0;
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, 2 * PAGE_SIZE, &address), -ENOMEM);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), freeBefore);
    // Next to a taken range, a page still fits: it merges instead of needing an entry.
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, PAGE_SIZE, &address), 0);
    CHECK_EQUAL(early.takenCount, EARLY_MAX_TAKEN);
}

// A page filling the hole between two taken ranges joins them into one.
TEST(aPageBetweenTwoTakenRangesJoinsThem) {
    initOne(2 * MIB, 3 * PAGE_SIZE);
    CHECK_EQUAL(allocate(PAGE_SIZE, 2 * PAGE_SIZE), 2 * MIB + 2 * PAGE_SIZE);
    CHECK_EQUAL(allocate(PAGE_SIZE, 2 * PAGE_SIZE), 2 * MIB);
    CHECK_EQUAL(early.takenCount, 2u);
    CHECK_EQUAL(allocate(PAGE_SIZE, PAGE_SIZE), 2 * MIB + PAGE_SIZE);
    REQUIRE_EQUAL(early.takenCount, 1u);
    CHECK_EQUAL(early.taken[0].base, 2 * MIB);
    CHECK_EQUAL(early.taken[0].size, 3 * PAGE_SIZE);
}

// Page-table pages from the early allocator: a buffer stands in for the direct map, the offset leading from each
// physical address to it.
TEST(tablePagesComeZeroedFromTheTop) {
    static alignas(PAGE_SIZE) unsigned char ram[4][PAGE_SIZE];
    for (size_t page = 0; page < 4; page++) {
        for (size_t index = 0; index < PAGE_SIZE; index++) {
            ram[page][index] = 0xff;
        }
    }
    initOne(2 * MIB, 4 * PAGE_SIZE);
    struct EarlyTables tables = {.early = &early, .directMapOffset = (uint64_t)(uintptr_t)ram - 2 * MIB};
    struct PageTableMemory memory = earlyPageTableMemory(&tables);
    uint64_t physical = 0;
    REQUIRE_EQUAL(memory.allocate(memory.context, &physical), 0);
    CHECK_EQUAL(physical, 2 * MIB + 3 * PAGE_SIZE);
    CHECK_EQUAL(memory.reach(memory.context, physical), (void *)ram[3]);
    CHECK_EQUAL(ram[3][0], 0);
    CHECK_EQUAL(ram[3][PAGE_SIZE - 1], 0);
    CHECK_EQUAL(ram[2][PAGE_SIZE - 1], 0xff);
}

static struct PhysicalRange nextFree(uint64_t from) {
    struct PhysicalRange range = {};
    REQUIRE(earlyMemoryNextFree(&early, from, &range));
    return range;
}

// What is left for the buddy: each region's gaps between taken ranges, lowest first, from an address on.
TEST(theFreeRangesAreTheGapsBetweenTakenOnes) {
    const struct BootMemoryRegion regions[] = {
        {.base = 2 * MIB, .length = 4 * PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
        {.base = 4 * MIB, .length = 8 * PAGE_SIZE, .type = BOOT_MEMORY_USABLE},
    };
    initWith(regions, 2);
    CHECK_EQUAL(allocate(2 * PAGE_SIZE, 8 * PAGE_SIZE), 4 * MIB);
    CHECK_EQUAL(allocate(4 * PAGE_SIZE, PAGE_SIZE), 4 * MIB + 4 * PAGE_SIZE);
    struct PhysicalRange range = nextFree(0);
    CHECK_EQUAL(range.base, 2 * MIB);
    CHECK_EQUAL(range.size, 4 * PAGE_SIZE);
    range = nextFree(2 * MIB + 4 * PAGE_SIZE);
    CHECK_EQUAL(range.base, 4 * MIB + 2 * PAGE_SIZE);
    CHECK_EQUAL(range.size, 2 * PAGE_SIZE);
    range = nextFree(2 * MIB + PAGE_SIZE);
    CHECK_EQUAL(range.base, 2 * MIB + PAGE_SIZE);
    struct PhysicalRange none = {};
    CHECK(!earlyMemoryNextFree(&early, 4 * MIB + 4 * PAGE_SIZE, &none));
}

TEST(aRegionTakenWholeHasNoFreeRange) {
    initOne(2 * MIB, 2 * PAGE_SIZE);
    allocate(2 * PAGE_SIZE, PAGE_SIZE);
    struct PhysicalRange none = {};
    CHECK(!earlyMemoryNextFree(&early, 0, &none));
}

// Once the buddy has the rest, nothing more is handed out: a page would be owned twice.
TEST(aClosedEarlyAllocatorHandsOutNothing) {
    initOne(2 * MIB, 4 * PAGE_SIZE);
    earlyMemoryClose(&early);
    uint64_t address = 0;
    CHECK_EQUAL(earlyMemoryAllocate(&early, PAGE_SIZE, PAGE_SIZE, &address), -ENOMEM);
    CHECK_EQUAL(earlyMemoryFreeBytes(&early), 0u);
}
