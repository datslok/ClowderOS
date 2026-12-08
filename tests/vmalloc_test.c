#include "arch/paging.h"
#include "boot/boot.h"
#include "lib/errno.h"
#include "lib/random.h"
#include "mm/layout.h"
#include "mm/page_array.h"
#include "mm/vmalloc.h"
#include "page_table_helpers.h"
#include "stress_helpers.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static constexpr uint64_t MIB = 1024 * 1024;
// RAM [RAM_BASE, + 16 MiB): 2 MiB blocks in it, its bytes at ram. The page tables' pages come from another buffer.
static constexpr uint64_t RAM_BASE = 4 * MIB;
static constexpr uint64_t RAM_SIZE = 16 * MIB;
static constexpr uint64_t RAM_PAGES = RAM_SIZE / PAGE_SIZE;
static constexpr uint64_t AREA_SIZE = 64 * MIB;
static constexpr uint64_t KERNEL_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;

static unsigned char ram[RAM_SIZE];
static struct Page pages[(RAM_BASE + RAM_SIZE) / PAGE_SIZE];
static struct Buddy buddy;
static struct FakePhysical fake;
static struct PageTableMemory tables;
static uint64_t root;
static struct VmallocArea area;
static struct Vmalloc vm;

// Lists handed out and not back; lists still to hand out before running out (-1 for no end).
static int liveLists;
static int listsLeft;
static unsigned badFrees;
static const void *badFreeAddress;
// Flush calls, the bytes they covered (UINT64_MAX after a whole flush), and the buddy's free pages at the last one.
static unsigned flushes;
static uint64_t flushedBytes;
static uint64_t freeAtFlush;
// The tables freed at the last flush.
static size_t tablesFreedAtFlush;

static void *reach(void *, uint64_t physical) {
    REQUIRE(physical >= RAM_BASE && physical - RAM_BASE < RAM_SIZE);
    return ram + (physical - RAM_BASE);
}

static void buddyBadFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    REQUIRE(!"vmalloc gave the buddy a bad free");
}

static struct VmallocRange *allocateRecord(void *) {
    return testGrow(nullptr, sizeof(struct VmallocRange));
}

static void freeRecord(void *, struct VmallocRange *record) {
    free(record);
}

static void areaBadFree(void *, uint64_t) {
    REQUIRE(!"vmalloc gave the area a bad free");
}

static void *allocateList(void *, size_t bytes) {
    if (listsLeft == 0) {
        return nullptr;
    }
    listsLeft = listsLeft > 0 ? listsLeft - 1 : listsLeft;
    liveLists++;
    return testGrow(nullptr, bytes);
}

static void freeList(void *, void *list) {
    liveLists--;
    free(list);
}

static void recordBadFree(void *, const void *address) {
    badFrees++;
    badFreeAddress = address;
}

static void flushPage(void *, uint64_t) {
    flushes++;
    flushedBytes += PAGE_SIZE;
    freeAtFlush = buddyFreePages(&buddy);
    tablesFreedAtFlush = fake.freedCount;
}

static void flushAll(void *) {
    flushes++;
    flushedBytes = UINT64_MAX;
    freeAtFlush = buddyFreePages(&buddy);
    tablesFreedAtFlush = fake.freedCount;
}

static const struct TlbOps tlb = {.flushPage = flushPage, .flushAll = flushAll};

// The kernel's wiring: a purge gives a buffer's pages back through vmalloc, and the buddy running out purges.
static uint64_t giveBack(void *, enum VmallocUse use, void *owner) {
    REQUIRE_EQUAL((unsigned)use, (unsigned)VMALLOC_USE_PAGES);
    return vmallocGiveBack(&vm, owner);
}

static uint64_t waitingMost;

static uint64_t mostWaiting(void *) {
    return waitingMost;
}

static uint64_t purgeArea(void *) {
    return vmallocAreaPurge(&area);
}

static struct BuddyReclaimer purger = {.reclaim = purgeArea};

static void start(void) {
    const struct BootMemoryRegion regions[] = {{.base = RAM_BASE, .length = RAM_SIZE, .type = BOOT_MEMORY_USABLE}};
    memset(pages, 0, sizeof(pages));
    pageArrayInit(pages, regions, COUNT(regions));
    const struct BuddySetup buddySetup = {
        .pages = pages, .records = pageArrayRecords(regions, COUNT(regions)), .reach = reach, .badFree = buddyBadFree};
    buddyInit(&buddy, &buddySetup);
    buddyAdd(&buddy, RAM_BASE, RAM_BASE + RAM_SIZE);
    buddyAddReclaimer(&buddy, &purger);
    waitingMost = UINT64_MAX;
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    tables = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&tables, &root), 0);
    const struct VmallocSetup areaSetup = {
        .start = VMALLOC_FIXED_START,
        .size = AREA_SIZE,
        .allocateRecord = allocateRecord,
        .freeRecord = freeRecord,
        .badFree = areaBadFree,
        .tlb = &tlb,
        .giveBack = giveBack,
        .waitingMost = mostWaiting,
    };
    REQUIRE_EQUAL(vmallocAreaInit(&area, &areaSetup), 0);
    vm = (struct Vmalloc){
        .area = &area,
        .buddy = &buddy,
        .tables = &tables,
        .root = root,
        .allocateList = allocateList,
        .freeList = freeList,
        .badFree = recordBadFree,
    };
    liveLists = 0;
    listsLeft = -1;
    badFrees = 0;
    flushes = 0;
    flushedBytes = 0;
}

static uint64_t addressOf(const void *pointer) {
    return (uint64_t)(uintptr_t)pointer;
}

static struct PageTranslation translate(uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&tables, root, virtual, &translation), 0);
    return translation;
}

static bool isMapped(uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&tables, root, virtual, &translation) == 0;
}

static void *allocate(size_t size, bool zero) {
    void *buffer = vmallocAllocate(&vm, size, zero);
    REQUIRE(buffer != nullptr);
    return buffer;
}

// Every page of [virtual, + size) mapped writable, never executable, global, into RAM, by pages of pageSize; no two
// pages reach the same RAM.
static void checkMapped(uint64_t virtual, uint64_t size, uint64_t pageSize) {
    for (uint64_t at = virtual; at < virtual + size; at += pageSize) {
        struct PageTranslation translation = translate(at);
        CHECK_EQUAL(translation.pageSize, pageSize);
        CHECK_EQUAL(translation.flags & (KERNEL_FLAGS | PAGE_PRESENT), KERNEL_FLAGS | PAGE_PRESENT);
        REQUIRE(translation.physical >= RAM_BASE && translation.physical - RAM_BASE < RAM_SIZE);
        for (uint64_t other = virtual; other < at; other += pageSize) {
            REQUIRE(translate(other).physical != translation.physical);
        }
    }
}

TEST(aSmallBufferIsMappedPageByPage) {
    start();
    uint64_t free = buddyFreePages(&buddy);
    uint64_t virtual = addressOf(allocate(3 * PAGE_SIZE + 1, false));
    CHECK_EQUAL(virtual % PAGE_SIZE, 0u);
    checkMapped(virtual, 4 * PAGE_SIZE, PAGE_SIZE);
    CHECK(!isMapped(virtual + 4 * PAGE_SIZE));
    CHECK_EQUAL(buddyFreePages(&buddy), free - 4);
    CHECK_EQUAL(liveLists, 1);
    CHECK_EQUAL(flushes, 0u);
}

// Whole 2 MiB pieces in huge pages at a 2 MiB-aligned address, past a small buffer, the rest in small pages.
TEST(twoMibPiecesAreHugePages) {
    start();
    allocate(PAGE_SIZE, false);
    uint64_t free = buddyFreePages(&buddy);
    uint64_t virtual = addressOf(allocate(2 * PAGE_SIZE_2M + 3 * PAGE_SIZE, false));
    CHECK_EQUAL(virtual % PAGE_SIZE_2M, 0u);
    checkMapped(virtual, 2 * PAGE_SIZE_2M, PAGE_SIZE_2M);
    checkMapped(virtual + 2 * PAGE_SIZE_2M, 3 * PAGE_SIZE, PAGE_SIZE);
    CHECK(!isMapped(virtual + 2 * PAGE_SIZE_2M + 3 * PAGE_SIZE));
    CHECK_EQUAL(buddyFreePages(&buddy), free - 1024 - 3);
}

// Every page taken, then every second one given back: no 2 MiB block anywhere, so all of it in small pages.
TEST(withoutATwoMibBlockAllIsSmallPages) {
    start();
    static uint64_t taken[RAM_PAGES];
    uint64_t count = 0;
    while (count < RAM_PAGES && buddyAllocate(&buddy, 0, 0, &taken[count]) == 0) {
        count++;
    }
    for (uint64_t index = 0; index < count; index += 2) {
        buddyFree(&buddy, taken[index], 0);
    }
    uint64_t free = buddyFreePages(&buddy);
    uint64_t virtual = addressOf(allocate(PAGE_SIZE_2M + PAGE_SIZE, false));
    checkMapped(virtual, PAGE_SIZE_2M + PAGE_SIZE, PAGE_SIZE);
    CHECK_EQUAL(buddyFreePages(&buddy), free - 513);
    CHECK_EQUAL(liveLists, 1);
}

TEST(vzallocZeroesEveryByte) {
    start();
    memset(ram, 0xa5, sizeof(ram));
    uint64_t virtual = addressOf(allocate(PAGE_SIZE_2M + 2 * PAGE_SIZE, true));
    for (uint64_t at = virtual; at < virtual + PAGE_SIZE_2M + 2 * PAGE_SIZE; at += PAGE_SIZE) {
        const unsigned char *bytes = reach(nullptr, translate(at).physical);
        for (uint64_t index = 0; index < PAGE_SIZE; index++) {
            REQUIRE_EQUAL(bytes[index], 0);
        }
    }
}

// A freed small buffer leaves its table, emptied; a 2 MiB buffer there takes a huge page over it, the table
// unhooked, flushed from every PCID's paging-structure caches, so the whole TLB, and only then freed (Linux's
// vmap_try_huge_pmd).
TEST(aHugePageReplacesATableAFreedBufferLeft) {
    start();
    void *small = allocate(PAGE_SIZE, false);
    REQUIRE_EQUAL(addressOf(small), VMALLOC_FIXED_START);
    vmallocFree(&vm, small);
    vmallocAreaPurge(&area);
    unsigned flushesBefore = flushes;
    flushedBytes = 0;
    uint64_t virtual = addressOf(allocate(PAGE_SIZE_2M, false));
    CHECK_EQUAL(virtual, VMALLOC_FIXED_START);
    checkMapped(virtual, PAGE_SIZE_2M, PAGE_SIZE_2M);
    CHECK_EQUAL(flushedBytes, UINT64_MAX);
    CHECK_EQUAL(flushes, flushesBefore + 1);
    CHECK_EQUAL(tablesFreedAtFlush, 0u);
    CHECK_EQUAL(fake.freedCount, 1u);
}

// Unmapped, then waiting with its pages still taken; the purge flushes, and only then pages, list and range are back.
TEST(vfreeWaitsForThePurgesFlushBeforeGivingAnythingBack) {
    start();
    uint64_t free = buddyFreePages(&buddy);
    uint64_t areaFree = area.freeBytes;
    void *buffer = allocate(5 * PAGE_SIZE, false);
    uint64_t taken = buddyFreePages(&buddy);
    vmallocFree(&vm, buffer);
    CHECK(!isMapped(addressOf(buffer)));
    CHECK_EQUAL(flushes, 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), taken);
    CHECK_EQUAL(liveLists, 1);
    CHECK_EQUAL(area.waitingPages, 5u);
    CHECK_EQUAL(vmallocAreaPurge(&area), 5u);
    CHECK_EQUAL(flushes, 6u);
    CHECK_EQUAL(flushedBytes, 6 * PAGE_SIZE);
    CHECK_EQUAL(freeAtFlush, taken);
    CHECK_EQUAL(buddyFreePages(&buddy), free);
    CHECK_EQUAL(area.freeBytes, areaFree);
    CHECK_EQUAL(liveLists, 0);
    CHECK(!isMapped(addressOf(buffer)));
    CHECK_EQUAL(badFrees, 0u);
}

TEST(vfreeOfHugePagesFlushesTheWholeTlb) {
    start();
    uint64_t free = buddyFreePages(&buddy);
    void *buffer = allocate(3 * PAGE_SIZE_2M, false);
    uint64_t taken = buddyFreePages(&buddy);
    vmallocFree(&vm, buffer);
    CHECK_EQUAL(vmallocAreaPurge(&area), 3 * PAGE_SIZE_2M / PAGE_SIZE);
    CHECK_EQUAL(flushes, 1u);
    CHECK_EQUAL(flushedBytes, UINT64_MAX);
    CHECK_EQUAL(freeAtFlush, taken);
    CHECK_EQUAL(buddyFreePages(&buddy), free);
    CHECK(!isMapped(addressOf(buffer) + PAGE_SIZE_2M));
}

// An address never handed out, one inside a buffer, ranges of the area's not vmalloc's (a device's among them), a
// buffer freed twice: told, nothing changed. nullptr is ignored.
TEST(badVfreesAreRefused) {
    start();
    char *buffer = allocate(2 * PAGE_SIZE, false);
    uint64_t other = 0;
    REQUIRE_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &other), 0);
    uint64_t device = 0;
    REQUIRE_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &device), 0);
    vmallocAreaFind(&area, device)->use = VMALLOC_USE_IO;
    uint64_t free = buddyFreePages(&buddy);
    const void *bad[] = {(void *)(uintptr_t)(VMALLOC_FIXED_START + 32 * MIB), buffer + PAGE_SIZE, buffer + 1,
                         (void *)(uintptr_t)other, (void *)(uintptr_t)device};
    for (size_t index = 0; index < COUNT(bad); index++) {
        vmallocFree(&vm, bad[index]);
        CHECK_EQUAL(badFrees, index + 1);
        CHECK_EQUAL(badFreeAddress, bad[index]);
    }
    CHECK_EQUAL(buddyFreePages(&buddy), free);
    CHECK(isMapped(addressOf(buffer)));
    vmallocFree(&vm, nullptr);
    CHECK_EQUAL(badFrees, COUNT(bad));
    vmallocFree(&vm, buffer);
    vmallocFree(&vm, buffer);
    CHECK_EQUAL(badFrees, COUNT(bad) + 1);
    CHECK_EQUAL(area.waitingRanges, 1u);
    vmallocAreaPurge(&area);
    vmallocFree(&vm, buffer);
    CHECK_EQUAL(badFrees, COUNT(bad) + 2);
}

// The buddy out of blocks while freed buffers wait: its reclaim purges them, and the request is had.
TEST(theBuddyRunningOutPurgesTheWaitingBuffers) {
    start();
    void *buffer = allocate(RAM_SIZE - PAGE_SIZE_2M, false);
    vmallocFree(&vm, buffer);
    CHECK_EQUAL(area.waitingRanges, 1u);
    void *again = allocate(RAM_SIZE - PAGE_SIZE_2M, false);
    CHECK_EQUAL(area.waitingRanges, 0u);
    CHECK_EQUAL(flushes, 1u);
    vmallocFree(&vm, again);
}

// Out of lists, pages, addresses or table pages: nullptr, and every page, list and address taken given back.
TEST(runningOutGivesEverythingBack) {
    start();
    uint64_t free = buddyFreePages(&buddy);
    uint64_t areaFree = area.freeBytes;
    listsLeft = 0;
    CHECK_EQUAL(vmallocAllocate(&vm, PAGE_SIZE, false), nullptr);
    listsLeft = -1;
    CHECK_EQUAL(vmallocAllocate(&vm, RAM_SIZE + PAGE_SIZE, false), nullptr);
    CHECK_EQUAL(vmallocAllocate(&vm, AREA_SIZE, false), nullptr);
    fake.most = fake.used;
    CHECK_EQUAL(vmallocAllocate(&vm, PAGE_SIZE_2M + PAGE_SIZE, false), nullptr);
    CHECK_EQUAL(buddyFreePages(&buddy), free);
    CHECK_EQUAL(area.freeBytes, areaFree);
    CHECK_EQUAL(liveLists, 0);
    CHECK_EQUAL(vmallocAllocate(&vm, 0, false), nullptr);
}

// The kernel's names, on the vmalloc named.
TEST(vmallocAndVfreeUseTheNamedOne) {
    start();
    vmallocUse(&vm);
    memset(ram, 0xa5, sizeof(ram));
    void *buffer = vzalloc(PAGE_SIZE);
    REQUIRE(buffer != nullptr);
    CHECK_EQUAL(*(const unsigned char *)reach(nullptr, translate(addressOf(buffer)).physical), 0);
    void *other = vmalloc(PAGE_SIZE);
    REQUIRE(other != nullptr);
    vfree(buffer);
    vfree(other);
    CHECK_EQUAL(liveLists, 2);
    vmallocAreaPurge(&area);
    CHECK_EQUAL(liveLists, 0);
    vmallocUse(nullptr);
    CHECK_EQUAL(vmalloc(PAGE_SIZE), nullptr);
}

// Out of table pages after the huge page is mapped: it is unmapped and flushed before its block goes back.
TEST(aMappingFailingPartWayIsUndone) {
    start();
    uint64_t free = buddyFreePages(&buddy);
    // The huge page takes a table of 1 GiB entries and one of 2 MiB entries; the small page's table is one too many.
    fake.most = fake.used + 2;
    CHECK_EQUAL(vmallocAllocate(&vm, PAGE_SIZE_2M + PAGE_SIZE, false), nullptr);
    CHECK(!isMapped(VMALLOC_FIXED_START));
    CHECK_EQUAL(flushedBytes, UINT64_MAX);
    CHECK_EQUAL(freeAtFlush, free - 513);
    CHECK_EQUAL(buddyFreePages(&buddy), free);
    CHECK_EQUAL(area.freeBytes, AREA_SIZE);
    CHECK_EQUAL(liveLists, 0);
}

// The stress test's model: the buffers handed out, the area's pages they and their guard pages hold, and the RAM's
// pages mapped for them.
struct StressBuffer {
    uint64_t virtual;
    uint64_t pages;
    uint64_t key;
};

static constexpr unsigned STRESS_MOST_BUFFERS = 1024;
static struct StressBuffer stressBuffers[STRESS_MOST_BUFFERS];
static unsigned stressBufferCount;
static uint64_t stressHeldPages;
static bool stressAreaHeld[AREA_SIZE / PAGE_SIZE];
static bool stressRamHeld[RAM_PAGES];

static uint64_t stressPhysical(uint64_t virtual) {
    return translate(virtual).physical;
}

// Whether any page of the buffer, its guard page included, was held in the area, after setting each to held.
static bool stressHoldArea(uint64_t virtual, uint64_t pages, bool held) {
    bool anyWas = false;
    for (uint64_t page = (virtual - VMALLOC_FIXED_START) / PAGE_SIZE;
         page <= (virtual - VMALLOC_FIXED_START) / PAGE_SIZE + pages; page++) {
        anyWas |= stressAreaHeld[page];
        stressAreaHeld[page] = held;
    }
    return anyWas;
}

// A page's first and last 8 bytes, patterned or checked: vmalloc maps whole pages and never writes inside one, so a
// page shared, lost or given back early shows in them as well as in every byte, at a 500th of the cost.
static void patternFillPage(uint64_t virtual, uint64_t key) {
    for (uint64_t at = virtual; at < virtual + PAGE_SIZE; at += PAGE_SIZE - 8) {
        patternFill(reach(nullptr, stressPhysical(at)), 8, at, key);
    }
}

static bool stressPageIntact(uint64_t virtual, uint64_t key) {
    for (uint64_t at = virtual; at < virtual + PAGE_SIZE; at += PAGE_SIZE - 8) {
        if (patternCheck(reach(nullptr, stressPhysical(at)), 8, at, key) != PATTERN_INTACT) {
            return false;
        }
    }
    return true;
}

static bool stressPageZero(uint64_t virtual) {
    for (uint64_t at = virtual; at < virtual + PAGE_SIZE; at += PAGE_SIZE - 8) {
        if (patternCheckZero(reach(nullptr, stressPhysical(at)), 8) != PATTERN_INTACT) {
            return false;
        }
    }
    return true;
}

// 1 B to 4 MiB, as many of each power of two as of any other, so 2 MiB pieces and their fallback come up often.
static size_t stressSize(struct Random *random) {
    return 1 + randomBelow(random, 1u << (1 + randomBelow(random, 22)));
}

static uint64_t stressPagesOf(size_t size) {
    return (size + PAGE_SIZE - 1) / PAGE_SIZE;
}

static void stressAllocate(size_t size, bool zero, uint64_t key) {
    uint64_t virtual = addressOf(vmallocAllocate(&vm, size, zero));
    REQUIRE(virtual != 0);
    uint64_t pages = stressPagesOf(size);
    REQUIRE_EQUAL(virtual % PAGE_SIZE, 0u);
    REQUIRE(virtual >= VMALLOC_FIXED_START && virtual + (pages + 1) * PAGE_SIZE <= VMALLOC_FIXED_START + AREA_SIZE);
    REQUIRE(!stressHoldArea(virtual, pages, true));
    for (uint64_t at = virtual; at < virtual + pages * PAGE_SIZE; at += PAGE_SIZE) {
        struct PageTranslation translation = translate(at);
        REQUIRE_EQUAL(translation.flags & (KERNEL_FLAGS | PAGE_PRESENT), KERNEL_FLAGS | PAGE_PRESENT);
        uint64_t physical = stressPhysical(at);
        REQUIRE(physical >= RAM_BASE && physical - RAM_BASE < RAM_SIZE);
        REQUIRE(!stressRamHeld[(physical - RAM_BASE) / PAGE_SIZE]);
        stressRamHeld[(physical - RAM_BASE) / PAGE_SIZE] = true;
        if (zero) {
            REQUIRE(stressPageZero(at));
        }
        patternFillPage(at, key);
    }
    REQUIRE(!isMapped(virtual + pages * PAGE_SIZE));
    REQUIRE(stressBufferCount < STRESS_MOST_BUFFERS);
    stressBuffers[stressBufferCount++] = (struct StressBuffer){.virtual = virtual, .pages = pages, .key = key};
    stressHeldPages += pages;
}

static void stressFree(unsigned index) {
    struct StressBuffer buffer = stressBuffers[index];
    for (uint64_t at = buffer.virtual; at < buffer.virtual + buffer.pages * PAGE_SIZE; at += PAGE_SIZE) {
        REQUIRE(stressPageIntact(at, buffer.key));
        stressRamHeld[(stressPhysical(at) - RAM_BASE) / PAGE_SIZE] = false;
    }
    vmallocFree(&vm, (const void *)(uintptr_t)buffer.virtual);
    for (uint64_t at = buffer.virtual; at < buffer.virtual + buffer.pages * PAGE_SIZE; at += PAGE_SIZE) {
        REQUIRE(!isMapped(at));
    }
    stressHoldArea(buffer.virtual, buffer.pages, false);
    stressHeldPages -= buffer.pages;
    stressBuffers[index] = stressBuffers[--stressBufferCount];
}

// 100,000 random requests and frees against a model of the area and the RAM: each buffer page-aligned in the area,
// its guard page unmapped, overlapping no other buffer or guard page; each page mapped writable, never executable,
// into RAM no other buffer holds; zeroed when asked, its pattern intact when freed, unmapped after. A request never
// fails while the buffers hold at most half the RAM; past that a buffer is freed instead. Freed buffers wait, at
// most 64 pages, or until the buddy runs out. Pages and lists always add up, waiting ones counted, and everything
// freed and purged leaves the buddy whole.
TEST(randomVmallocsAndFreesMatchAModel) {
    start();
    waitingMost = 64;
    memset(stressAreaHeld, 0, sizeof(stressAreaHeld));
    memset(stressRamHeld, 0, sizeof(stressRamHeld));
    stressBufferCount = 0;
    stressHeldPages = 0;
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {17};
    randomSeed(&random, seed);
    for (unsigned step = 0; step < STRESS_STEPS; step++) {
        size_t size = stressSize(&random);
        bool zero = randomBelow(&random, 4) == 0;
        uint64_t key = randomU64(&random);
        bool roomy = stressHeldPages + stressPagesOf(size) <= RAM_PAGES / 2;
        if (stressBufferCount == 0 || (roomy && randomBelow(&random, 2) == 0)) {
            if (roomy) {
                stressAllocate(size, zero, key);
            }
        } else {
            stressFree(randomBelow(&random, stressBufferCount));
        }
        REQUIRE(area.waitingPages <= waitingMost);
        REQUIRE_EQUAL(buddyFreePages(&buddy) + stressHeldPages + area.waitingPages, RAM_PAGES);
        REQUIRE_EQUAL(liveLists, (int)(stressBufferCount + area.waitingRanges));
        REQUIRE_EQUAL(badFrees, 0u);
    }
    while (stressBufferCount > 0) {
        stressFree(stressBufferCount - 1);
    }
    vmallocAreaPurge(&area);
    CHECK_EQUAL(buddyFreePages(&buddy), RAM_PAGES);
    CHECK_EQUAL(liveLists, 0);
}
