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
static constexpr uint64_t AREA_SIZE = 64 * PAGE_SIZE_2M;

static struct FakePhysical fake;
static struct PageTableMemory memory;
static uint64_t root;
static struct IoMap map;
static struct VmallocArea area;

// Records handed out and not yet back, for a test that every range came back.
static int liveRecords;
// Flush calls, the bytes they covered (UINT64_MAX after a whole flush), and the area's ranges in use at the last one.
static unsigned flushes;
static uint64_t flushedBytes;
static uint64_t busyAtFlush;
static unsigned badUnmaps;
static const void *badUnmapAddress;

static void flushPage(void *, uint64_t) {
    flushes++;
    flushedBytes += PAGE_SIZE;
    busyAtFlush = area.busyRanges;
}

static void flushAll(void *) {
    flushes++;
    flushedBytes = UINT64_MAX;
    busyAtFlush = area.busyRanges;
}

static const struct TlbOps tlb = {.flushPage = flushPage, .flushAll = flushAll};

static void recordBadUnmap(void *, const void *address) {
    badUnmaps++;
    badUnmapAddress = address;
}

static void start(uint64_t cursorSize) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    const struct IoMapSetup setup = {
        .start = VMALLOC_FIXED_START,
        .size = cursorSize,
        .tables = &memory,
        .root = root,
        .tlb = &tlb,
        .badUnmap = recordBadUnmap,
    };
    ioMapInit(&map, &setup);
    flushes = 0;
    flushedBytes = 0;
    badUnmaps = 0;
}

static uint64_t mapDevice(uint64_t physical, uint64_t size, uint64_t type) {
    void *address = nullptr;
    REQUIRE_EQUAL(ioMap(&map, physical, size, type, &address), 0);
    return (uint64_t)(uintptr_t)address;
}

static int tryMap(uint64_t physical, uint64_t size, uint64_t type) {
    void *address = nullptr;
    return ioMap(&map, physical, size, type, &address);
}

static void unmapDevice(uint64_t virtual) {
    ioUnmap(&map, (const void *)(uintptr_t)virtual);
}

static struct PageTranslation translate(uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, virtual, &translation), 0);
    return translation;
}

static bool isMapped(uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&memory, root, virtual, &translation) == 0;
}

TEST(aFramebufferIsWriteCombiningInHugePages) {
    start(VMALLOC_SIZE);
    uint64_t virtual = mapDevice(FRAMEBUFFER, SCREEN_BYTES, PAGE_TYPE_WRITE_COMBINING | PAGE_WRITE);
    CHECK_EQUAL(virtual, VMALLOC_FIXED_START);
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

// Firmware's tables, which the kernel only reads: without PAGE_WRITE the pages are read-only, and never executable.
TEST(withoutPageWriteAMappingIsReadOnly) {
    start(VMALLOC_SIZE);
    uint64_t virtual = mapDevice(0x7ffe0000, 36, PAGE_TYPE_WRITE_BACK);
    struct PageTranslation translation = translate(virtual);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE), PAGE_NO_EXECUTE);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE_THROUGH | PAGE_CACHE_DISABLE), PAGE_TYPE_WRITE_BACK);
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
    CHECK(!isMapped(first + PAGE_SIZE_2M));
    CHECK(!isMapped(second + PAGE_SIZE));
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
    CHECK_EQUAL(tryMap(FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_UNCACHED), -ENOMEM);
    // What is left holds a page and its guard, not more.
    CHECK_EQUAL(tryMap(FRAMEBUFFER, PAGE_SIZE_2M - 2 * PAGE_SIZE, PAGE_TYPE_UNCACHED), 0);
    CHECK_EQUAL(tryMap(FRAMEBUFFER, PAGE_SIZE, PAGE_TYPE_UNCACHED), -ENOMEM);
}

TEST(badRequestsAreEinval) {
    start(VMALLOC_SIZE);
    CHECK_EQUAL(tryMap(FRAMEBUFFER, 0, PAGE_TYPE_UNCACHED), -EINVAL);
    CHECK_EQUAL(tryMap(UINT64_MAX - 10, 20, PAGE_TYPE_UNCACHED), -EINVAL);
    CHECK_EQUAL(tryMap(FRAMEBUFFER, PAGE_SIZE, PAGE_HUGE), -EINVAL);
    CHECK_EQUAL(tryMap(FRAMEBUFFER, PAGE_SIZE, PAGE_TYPE_UNCACHED | PAGE_USER), -EINVAL);
    CHECK_EQUAL(map.next, VMALLOC_FIXED_START);
}

static struct VmallocRange *allocateRecord(void *) {
    liveRecords++;
    return testGrow(nullptr, sizeof(struct VmallocRange));
}

static void freeRecord(void *, struct VmallocRange *record) {
    liveRecords--;
    free(record);
}

static void areaBadFree(void *, uint64_t) {
    CHECK(false);
}

// A device's mapping holds no page of the buddy's: nothing to give back.
static uint64_t giveBack(void *, enum VmallocUse use, void *owner) {
    CHECK_EQUAL((unsigned)use, (unsigned)VMALLOC_USE_IO);
    CHECK_EQUAL(owner, nullptr);
    return 0;
}

static uint64_t mostWaiting(void *) {
    return UINT64_MAX;
}

// The area takes over, with the same tables.
static void useArea(void) {
    const struct VmallocSetup setup = {
        .start = VMALLOC_FIXED_START,
        .size = AREA_SIZE,
        .allocateRecord = allocateRecord,
        .freeRecord = freeRecord,
        .badFree = areaBadFree,
        .tlb = &tlb,
        .giveBack = giveBack,
        .waitingMost = mostWaiting,
    };
    liveRecords = 0;
    REQUIRE_EQUAL(vmallocAreaInit(&area, &setup), 0);
    REQUIRE_EQUAL(ioMapUseArea(&map, &area, &memory), 0);
}

// The cursor's mappings, guard pages and all, handed out by the area once it takes over; given back as its own.
TEST(theCursorsMappingsAreHandedToTheArea) {
    start(VMALLOC_SIZE);
    uint64_t screen = mapDevice(FRAMEBUFFER, SCREEN_BYTES, PAGE_TYPE_WRITE_COMBINING);
    uint64_t registers = mapDevice(0xfee00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    useArea();
    CHECK_EQUAL(area.busyRanges, 2u);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE - (registers + 2 * PAGE_SIZE - screen));
    unmapDevice(registers);
    unmapDevice(screen);
    CHECK_EQUAL(vmallocAreaPurge(&area), 0u);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE);
    CHECK_EQUAL(liveRecords, 1);
    CHECK_EQUAL(badUnmaps, 0u);
}

// From the area: the lowest free page, or a large mapping's place within 2 MiB.
TEST(afterTheSwitchAddressesComeFromTheArea) {
    start(VMALLOC_SIZE);
    uint64_t screen = mapDevice(FRAMEBUFFER, PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    useArea();
    uint64_t small = mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    CHECK_EQUAL(small, screen + PAGE_SIZE_2M + PAGE_SIZE);
    uint64_t large = mapDevice(FRAMEBUFFER + 3 * PAGE_SIZE, 2 * PAGE_SIZE_2M, PAGE_TYPE_WRITE_COMBINING);
    CHECK_EQUAL(large, VMALLOC_FIXED_START + PAGE_SIZE_2M + 3 * PAGE_SIZE);
    CHECK_EQUAL(area.busyRanges, 3u);
    CHECK_EQUAL(map.next, screen + PAGE_SIZE_2M + PAGE_SIZE);
}

TEST(theCursorRecordsAtMostItsMappings) {
    start(VMALLOC_SIZE);
    for (unsigned index = 0; index < IO_MAP_EARLY_MOST; index++) {
        mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    }
    CHECK_EQUAL(tryMap(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED), -ENOMEM);
    CHECK_EQUAL(map.earlyCount, IO_MAP_EARLY_MOST);
}

// 2 MiB of small pages across a 2 MiB line: four tables, the last one more than there is. Mapped first: the pages
// below the line.
static constexpr uint64_t ACROSS_THE_LINE = FRAMEBUFFER + 3 * PAGE_SIZE;

// Out of table pages part way on the cursor: what was mapped is unmapped and flushed, the cursor where it was.
TEST(aFailedMappingIsUndoneOnTheCursor) {
    start(VMALLOC_SIZE);
    fake.most = fake.used + 3;
    CHECK_EQUAL(tryMap(ACROSS_THE_LINE, PAGE_SIZE_2M, PAGE_TYPE_UNCACHED), -ENOMEM);
    CHECK(!isMapped(VMALLOC_FIXED_START + 3 * PAGE_SIZE));
    CHECK_EQUAL(flushedBytes, UINT64_MAX);
    CHECK_EQUAL(map.earlyCount, 0u);
    CHECK_EQUAL(map.next, VMALLOC_FIXED_START);
    fake.most = FAKE_PHYSICAL_PAGES;
    CHECK_EQUAL(mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED), VMALLOC_FIXED_START);
}

// The same on the area: flushed while the range is still in use, then the range given back.
TEST(aFailedMappingIsUndoneOnTheArea) {
    start(VMALLOC_SIZE);
    useArea();
    fake.most = fake.used + 3;
    CHECK_EQUAL(tryMap(ACROSS_THE_LINE, PAGE_SIZE_2M, PAGE_TYPE_UNCACHED), -ENOMEM);
    CHECK(!isMapped(VMALLOC_FIXED_START + 3 * PAGE_SIZE));
    CHECK_EQUAL(flushedBytes, UINT64_MAX);
    CHECK_EQUAL(busyAtFlush, 1u);
    CHECK_EQUAL(area.busyRanges, 0u);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE);
    CHECK_EQUAL(liveRecords, 1);
}

// Unmapped and waiting, not flushed, the range not handed out; the purge flushes by page while the range is in use,
// then the range is back, the next mapping reusing it.
TEST(ioUnmapGivesTheRangeBackAfterThePurgesFlush) {
    start(VMALLOC_SIZE);
    useArea();
    uint64_t virtual = mapDevice(0xfee00020, 3 * PAGE_SIZE, PAGE_TYPE_UNCACHED);
    unmapDevice(virtual);
    CHECK(!isMapped(virtual));
    CHECK_EQUAL(flushes, 0u);
    CHECK_EQUAL(area.waitingPages, 4u);
    vmallocAreaPurge(&area);
    CHECK_EQUAL(flushes, 5u);
    CHECK_EQUAL(flushedBytes, 5 * PAGE_SIZE);
    CHECK_EQUAL(busyAtFlush, 1u);
    CHECK_EQUAL(area.busyRanges, 0u);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE);
    CHECK(!isMapped(virtual));
    CHECK_EQUAL(mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED), VMALLOC_FIXED_START);
    CHECK_EQUAL(badUnmaps, 0u);
}

// On the cursor: the last mapping moves it back; one before is dropped, so the area does not take it.
TEST(ioUnmapOnTheCursorDropsItsRecord) {
    start(VMALLOC_SIZE);
    uint64_t first = mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    uint64_t second = mapDevice(0xfee00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    uint64_t third = mapDevice(0xfec00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    unmapDevice(third);
    CHECK_EQUAL(map.next, third);
    unmapDevice(first);
    CHECK(!isMapped(first));
    CHECK(isMapped(second));
    CHECK_EQUAL(map.earlyCount, 1u);
    CHECK_EQUAL(map.next, third);
    useArea();
    CHECK_EQUAL(area.busyRanges, 1u);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE - 2 * PAGE_SIZE);
    CHECK_EQUAL(badUnmaps, 0u);
}

// An address never handed out, one past a mapping's first page, a range of the area's not ioMap's, a mapping unmapped
// twice: told, nothing changed.
TEST(badUnmapsAreRefused) {
    start(VMALLOC_SIZE);
    uint64_t early = mapDevice(0xfed00000, 2 * PAGE_SIZE, PAGE_TYPE_UNCACHED);
    unmapDevice(early + PAGE_SIZE);
    CHECK_EQUAL(badUnmaps, 1u);
    useArea();
    uint64_t virtual = mapDevice(FRAMEBUFFER, 2 * PAGE_SIZE, PAGE_TYPE_WRITE_COMBINING);
    uint64_t other = 0;
    REQUIRE_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &other), 0);
    const uint64_t bad[] = {VMALLOC_FIXED_START + 32 * PAGE_SIZE_2M, virtual + PAGE_SIZE, other};
    for (size_t index = 0; index < sizeof(bad) / sizeof(bad[0]); index++) {
        unmapDevice(bad[index]);
        CHECK_EQUAL(badUnmaps, index + 2);
        CHECK_EQUAL(badUnmapAddress, (const void *)(uintptr_t)bad[index]);
    }
    CHECK(isMapped(virtual));
    CHECK(isMapped(early));
    CHECK_EQUAL(flushes, 0u);
    unmapDevice(virtual);
    unmapDevice(virtual);
    ioUnmap(&map, nullptr);
    CHECK_EQUAL(badUnmaps, 5u);
    CHECK_EQUAL(area.waitingRanges, 1u);
    vmallocAreaPurge(&area);
    unmapDevice(virtual);
    CHECK_EQUAL(badUnmaps, 6u);
}

// The tables named at the hand-over map from then on.
static int otherTablePages;

static int allocateOtherTable(void *context, uint64_t *physical) {
    otherTablePages++;
    return memory.allocate(context, physical);
}

TEST(theAreasTablesMapAfterTheHandOver) {
    start(VMALLOC_SIZE);
    const struct VmallocSetup setup = {
        .start = VMALLOC_FIXED_START,
        .size = AREA_SIZE,
        .allocateRecord = allocateRecord,
        .freeRecord = freeRecord,
        .badFree = areaBadFree,
    };
    REQUIRE_EQUAL(vmallocAreaInit(&area, &setup), 0);
    struct PageTableMemory other = memory;
    other.allocate = allocateOtherTable;
    otherTablePages = 0;
    REQUIRE_EQUAL(ioMapUseArea(&map, &area, &other), 0);
    mapDevice(0xfed00000, PAGE_SIZE, PAGE_TYPE_UNCACHED);
    CHECK_EQUAL(otherTablePages, 3);
}
