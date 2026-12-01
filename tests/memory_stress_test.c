#include "lib/errno.h"
#include "lib/random.h"
#include "mm/memory_stress.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;

// RAM [RAM_BASE, + 16 MiB) has bytes; the usable region leaves out 3 pages at the start and 5 at the end, so each
// round leaves pieces too small for its order, which the next round takes.
static constexpr uint64_t RAM_BASE = 4 * MIB;
static constexpr uint64_t RAM_SIZE = 16 * MIB;
static constexpr uint64_t REGION_BASE = RAM_BASE + 3 * PAGE_SIZE;
static constexpr uint64_t REGION_END = RAM_BASE + RAM_SIZE - 5 * PAGE_SIZE;
static constexpr uint64_t REGION_PAGES = (REGION_END - REGION_BASE) / PAGE_SIZE;

static alignas(PAGE_SIZE) unsigned char ram[RAM_SIZE];
static struct Page pages[(RAM_BASE + RAM_SIZE) / PAGE_SIZE];
static struct Buddy buddy;
static struct BuddyCache caches[2];
static struct Random random;

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static void *reach(void *, uint64_t physical) {
    REQUIRE(physical >= RAM_BASE && physical - RAM_BASE < RAM_SIZE);
    return ram + (physical - RAM_BASE);
}

static void badFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    REQUIRE(!"the stress test gave the buddy a bad free");
}

static unsigned coreZero(void *) {
    return 0;
}

// The region handed to a buddy with Linux's cache sizes, zeroing everything as the kernel's does.
static void start(void) {
    const struct BootMemoryRegion regions[] = {
        {.base = REGION_BASE, .length = REGION_END - REGION_BASE, .type = BOOT_MEMORY_USABLE}};
    memset(pages, 0, sizeof(pages));
    memset(caches, 0, sizeof(caches));
    memset(ram, 0x5a, sizeof(ram));
    pageArrayInit(pages, regions, COUNT(regions));
    const struct BuddySetup setup = {
        .pages = pages,
        .records = pageArrayRecords(regions, COUNT(regions)),
        .reach = reach,
        .badFree = badFree,
        .zeroEverything = true,
        .caches = caches,
        .cacheCount = COUNT(caches),
        .core = coreZero,
        .cacheBatch = buddyCacheBatch(),
        .cacheHigh = buddyCacheHigh(),
    };
    buddyInit(&buddy, &setup);
    buddyAdd(&buddy, REGION_BASE, REGION_END);
    const uint8_t seed[RANDOM_SEED_SIZE] = {7};
    randomSeed(&random, seed);
}

// The blocks of order a round takes: its aligned blocks inside the region, as every free page merges.
static uint64_t alignedBlocks(unsigned order) {
    uint64_t size = PAGE_SIZE << order;
    uint64_t first = (REGION_BASE + size - 1) / size;
    uint64_t end = REGION_END / size;
    return end > first ? end - first : 0;
}

TEST(everyRoundTakesEveryBlockOfItsOrderAndGivesItBack) {
    start();
    struct MemoryStressPages result;
    REQUIRE_EQUAL(memoryStressPages(&buddy, &random, &result), 0);
    CHECK(result.problem == nullptr);
    for (unsigned index = 0; index < MEMORY_STRESS_ROUNDS; index++) {
        unsigned order = index <= PAGE_MAX_ORDER ? PAGE_MAX_ORDER - index : PAGE_MAX_ORDER;
        CHECK_EQUAL(result.rounds[index].order, order);
        CHECK_EQUAL(result.rounds[index].blocks, alignedBlocks(order));
    }
    CHECK_EQUAL(result.rounds[0].blocks, 2u);
    CHECK_EQUAL(result.rounds[PAGE_MAX_ORDER].blocks, REGION_PAGES);
    CHECK_EQUAL(result.freeBefore, REGION_PAGES);
    CHECK_EQUAL(result.freeAfter, REGION_PAGES);
}

// The reclaimer, asked as memory runs out with every block held, changes the last byte of a held order-10 block's
// third page, where every block is checked.
static constexpr size_t SCRIBBLE_OFFSET = 3 * PAGE_SIZE - 1;
static unsigned scribbles;

static uint64_t scribble(void *) {
    if (scribbles++ == 0) {
        ram[8 * MIB - RAM_BASE + SCRIBBLE_OFFSET] ^= 0xff;
    }
    return 0;
}

TEST(aByteChangedInAHeldBlockIsFound) {
    start();
    scribbles = 0;
    struct BuddyReclaimer reclaimer = {.reclaim = scribble};
    buddyAddReclaimer(&buddy, &reclaimer);
    struct MemoryStressPages result;
    REQUIRE_EQUAL(memoryStressPages(&buddy, &random, &result), -EIO);
    CHECK_EQUAL(result.problem, "changed while held");
    CHECK_EQUAL(result.physical, 8 * MIB);
    CHECK_EQUAL(result.order, (unsigned)PAGE_MAX_ORDER);
    CHECK_EQUAL(result.offset, SCRIBBLE_OFFSET);
}

// A reclaimer giving back a page the run never saw: it counts as free after, more than before, which is allowed.
static uint64_t extraPage;

static uint64_t giveExtraPage(void *) {
    if (extraPage == 0) {
        return 0;
    }
    buddyFree(&buddy, extraPage, 0);
    extraPage = 0;
    return 1;
}

TEST(pagesAReclaimerGivesBackCountAsFree) {
    start();
    REQUIRE_EQUAL(buddyAllocate(&buddy, 0, 0, &extraPage), 0);
    struct BuddyReclaimer reclaimer = {.reclaim = giveExtraPage};
    buddyAddReclaimer(&buddy, &reclaimer);
    struct MemoryStressPages result;
    REQUIRE_EQUAL(memoryStressPages(&buddy, &random, &result), 0);
    CHECK_EQUAL(result.freeBefore, REGION_PAGES - 1);
    CHECK_EQUAL(result.freeAfter, REGION_PAGES);
}
