#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/io_map.h"
#include "mm/layout.h"
#include "page_table_helpers.h"
#include "test.h"

#include <stdlib.h>

// A framebuffer's usual place, 2 MiB-aligned, and a size not of whole pages.
static constexpr uint64_t FRAMEBUFFER = 0x80000000;
static constexpr uint64_t SCREEN_BYTES = 3 * PAGE_SIZE_2M + 100;

static struct FakePhysical fake;
static struct PageTableMemory memory;
static uint64_t root;
static struct IoMap map;

static void start(uint64_t areaSize) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    ioMapInit(&map, VMALLOC_START, areaSize);
}

static uint64_t mapDevice(uint64_t physical, uint64_t size, uint64_t type) {
    void *address = nullptr;
    REQUIRE_EQUAL(ioMap(&map, &memory, root, physical, size, type, &address), 0);
    return (uint64_t)(uintptr_t)address;
}

static struct PageTranslation translate(uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, virtual, &translation), 0);
    return translation;
}

TEST(aFramebufferIsWriteCombiningInHugePages) {
    start(VMALLOC_SIZE);
    uint64_t virtual = mapDevice(FRAMEBUFFER, SCREEN_BYTES, PAGE_TYPE_WRITE_COMBINING);
    CHECK_EQUAL(virtual, VMALLOC_START);
    struct PageTranslation translation = translate(virtual);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(translation.physical, FRAMEBUFFER);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE_THROUGH | PAGE_CACHE_DISABLE), PAGE_TYPE_WRITE_COMBINING);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE), PAGE_WRITE | PAGE_NO_EXECUTE);
    // The last bytes, past the 2 MiB pages, in a small page of the same type.
    struct PageTranslation last = translate(virtual + SCREEN_BYTES - 1);
    CHECK_EQUAL(last.pageSize, PAGE_SIZE);
    CHECK_EQUAL(last.physical, FRAMEBUFFER + SCREEN_BYTES - 1);
    CHECK_EQUAL(last.flags & (PAGE_WRITE_THROUGH | PAGE_CACHE_DISABLE), PAGE_TYPE_WRITE_COMBINING);
}

// Registers inside a page: the address returned points at them, the whole page around them mapped uncached.
TEST(anUnalignedRangeKeepsItsOffset) {
    start(VMALLOC_SIZE);
    uint64_t virtual = mapDevice(0xfee00020, 8, PAGE_TYPE_UNCACHED);
    CHECK_EQUAL(virtual % PAGE_SIZE, 0x20u);
    CHECK_EQUAL(translate(virtual).physical, 0xfee00020u);
    CHECK_EQUAL(translate(virtual).flags & (PAGE_WRITE_THROUGH | PAGE_CACHE_DISABLE), PAGE_TYPE_UNCACHED);
}

// Each mapping starts past the last one's guard page: a small one at the next page.
TEST(mappingsDoNotTouch) {
    start(VMALLOC_SIZE);
    uint64_t first = mapDevice(FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    uint64_t second = mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    CHECK_EQUAL(second, first + PAGE_SIZE_2M + PAGE_SIZE);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, first + PAGE_SIZE_2M, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, second + PAGE_SIZE, &translation), -EFAULT);
}

// A mapping of 2 MiB or more keeps its physical address's place within 2 MiB, so its middle takes huge pages.
TEST(aLargeMappingKeepsItsPlaceWithinTwoMib) {
    start(VMALLOC_SIZE);
    mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    uint64_t physical = FRAMEBUFFER + 3 * PAGE_SIZE;
    uint64_t virtual = mapDevice(physical, 2 * PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    CHECK_EQUAL(virtual % PAGE_SIZE_2M, 3 * PAGE_SIZE);
    CHECK_EQUAL(translate(virtual + PAGE_SIZE_2M - 3 * PAGE_SIZE).pageSize, PAGE_SIZE_2M);
}

TEST(aFullAreaIsEnomem) {
    start(2 * PAGE_SIZE_2M);
    mapDevice(FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    void *address = nullptr;
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_UNCACHED, &address), -ENOMEM);
    // What is left holds a page and its guard, not more.
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER, PAGE_SIZE_2M - 2 * PAGE_SIZE, PAGE_TYPE_UNCACHED, &address), 0);
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER, PAGE_SIZE, PAGE_TYPE_UNCACHED, &address), -ENOMEM);
}

TEST(badRequestsAreEinval) {
    start(VMALLOC_SIZE);
    void *address = nullptr;
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER, 0, PAGE_TYPE_UNCACHED, &address), -EINVAL);
    CHECK_EQUAL(ioMap(&map, &memory, root, UINT64_MAX - 10, 20, PAGE_TYPE_UNCACHED, &address), -EINVAL);
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER, PAGE_SIZE, PAGE_HUGE, &address), -EINVAL);
    CHECK_EQUAL(map.next, VMALLOC_START);
}

// Records handed out and not yet back, for a test that every range came back.
static int liveRecords;

static struct VmallocRange *allocateRecord(void *context) {
    (void)context;
    liveRecords++;
    return testGrow(nullptr, sizeof(struct VmallocRange));
}

static void freeRecord(void *context, struct VmallocRange *record) {
    (void)context;
    liveRecords--;
    free(record);
}

static void badFree(void *context, uint64_t address) {
    (void)context;
    (void)address;
    CHECK(false);
}

static struct VmallocArea area;

static void startArea(uint64_t size) {
    const struct VmallocSetup setup = {
        .start = VMALLOC_START,
        .size = size,
        .allocateRecord = allocateRecord,
        .freeRecord = freeRecord,
        .badFree = badFree,
    };
    REQUIRE_EQUAL(vmallocAreaInit(&area, &setup), 0);
}

// The cursor's mappings, guard pages and all, handed out by the area once it takes over; given back as its own.
TEST(theCursorsMappingsAreHandedToTheArea) {
    start(VMALLOC_SIZE);
    uint64_t screen = mapDevice(FRAMEBUFFER, SCREEN_BYTES, PAGE_TYPE_WRITE_COMBINING);
    uint64_t registers = mapDevice(0xfee00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    startArea(64 * PAGE_SIZE_2M);
    REQUIRE_EQUAL(ioMapUseArea(&map, &area), 0);
    CHECK_EQUAL(area.busyRanges, 2u);
    CHECK_EQUAL(area.freeBytes, 64 * PAGE_SIZE_2M - (registers + 2 * PAGE_SIZE - screen));
    CHECK_EQUAL(vmallocAreaRelease(&area, registers), PAGE_SIZE);
    CHECK_EQUAL(vmallocAreaRelease(&area, screen), SCREEN_BYTES + PAGE_SIZE - 100);
    CHECK_EQUAL(area.freeBytes, 64 * PAGE_SIZE_2M);
    CHECK_EQUAL(liveRecords, 1);
}

// From the area: the lowest free page, or a large mapping's place within 2 MiB.
TEST(afterTheSwitchAddressesComeFromTheArea) {
    start(VMALLOC_SIZE);
    uint64_t screen = mapDevice(FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    startArea(64 * PAGE_SIZE_2M);
    REQUIRE_EQUAL(ioMapUseArea(&map, &area), 0);
    uint64_t small = mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    CHECK_EQUAL(small, screen + PAGE_SIZE_2M + PAGE_SIZE);
    uint64_t large = mapDevice(FRAMEBUFFER + 3 * PAGE_SIZE, 2 * PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    CHECK_EQUAL(large, VMALLOC_START + PAGE_SIZE_2M + 3 * PAGE_SIZE);
    CHECK_EQUAL(area.busyRanges, 3u);
    CHECK_EQUAL(map.next, screen + PAGE_SIZE_2M + PAGE_SIZE);
}

TEST(theCursorRecordsAtMostItsMappings) {
    start(VMALLOC_SIZE);
    for (unsigned index = 0; index < IO_MAP_EARLY_MOST; index++) {
        mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    }
    void *address = nullptr;
    CHECK_EQUAL(ioMap(&map, &memory, root, 0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED, &address), -ENOMEM);
    CHECK_EQUAL(map.earlyCount, IO_MAP_EARLY_MOST);
}

// Out of table pages part way: the range stays used, as what was mapped stays mapped.
TEST(aFailedMappingKeepsItsRange) {
    start(VMALLOC_SIZE);
    fake.most = fake.used + 1;
    void *address = nullptr;
    CHECK_EQUAL(ioMap(&map, &memory, root, 0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED, &address), -ENOMEM);
    fake.most = FAKE_PHYSICAL_PAGES;
    CHECK_EQUAL(mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED), VMALLOC_START + 2 * PAGE_SIZE);
    startArea(64 * PAGE_SIZE_2M);
    REQUIRE_EQUAL(ioMapUseArea(&map, &area), 0);
    CHECK_EQUAL(area.busyRanges, 2u);
    fake.most = fake.used;
    CHECK_EQUAL(ioMap(&map, &memory, root, FRAMEBUFFER + 3 * PAGE_SIZE, PAGE_SIZE_2M, PAGE_TYPE_UNCACHED, &address),
                -ENOMEM);
    CHECK_EQUAL(area.busyRanges, 3u);
}
